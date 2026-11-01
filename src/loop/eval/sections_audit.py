"""Audit of the app's song sections beyond the mir_eval scores (dev-only, never shipped).

Reads the estimates sections_eval.py cached (<out>/est/<row>/<id>.json, with the bar lines the app
reported) and the SALAMI annotations, and reports for one row:
  * on the bar grid: share of our boundaries within 10 ms of one of the app's bar lines; the chips'
    bar counts that are not whole (what the lane shows as "7.2 bars")
  * count: correlation of our section count with the song length and with the annotated count
  * far / missed: share of our boundaries more than 3 s from any annotated change (and how many of those
    have the same letter on both sides), and of annotated changes with none of ours within 3 s
  * Solo: chips labeled Solo more than half inside an annotated solo; two Solo pieces side by side
  * noise ends: songs with more than one Intro or Outro piece; share of our Intro / Outro time that is
    annotated music (not "Silence" / "Z")
  * coverage: songs whose first section does not start at 0:00
  * section lengths (median, 10th / 90th percentile) and the longest annotated section's pieces in ours

usage: python -I sections_audit.py --media <media/sections[/holdout]> --out <sections_eval out dir> [--row s]
"""
import argparse
import csv
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sections_eval as SE  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--media", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--row", default="s")
    a = ap.parse_args()
    sal = os.path.join(a.media, "salami-data", "salami-data-public-master")
    if not os.path.isdir(sal):
        sal = os.path.join(os.path.dirname(os.path.abspath(a.media)), "salami-data", "salami-data-public-master")
    tracks = list(csv.DictReader(open(os.path.join(a.media, "tracks.csv"), encoding="utf-8")))
    onbar = total = frac = chips = far = nb = missed = nref = multi = notzero = 0
    farsame = same = solo_adj = solo_chips = solo_good = 0
    zt = zmus = 0.0
    cnt, dur, ref, lens, longest = [], [], [], [], []
    for t in tracks:
        sid = t["song_id"]
        f = os.path.join(a.out, "est", a.row, sid + ".json")
        if not os.path.exists(f):
            continue
        r = json.load(open(f))
        secs = r["sections"]
        bars = np.array(r.get("bars", []))
        iv, lab, end = SE.gt_upper(sal, sid)
        gb = iv[1:, 0]
        ours = np.array([s[0] for s in secs[1:]])
        for x in ours:
            total += 1
            onbar += len(bars) > 0 and np.min(np.abs(bars - x)) < 0.010
            far += len(gb) == 0 or np.min(np.abs(gb - x)) > 3.0
        for x, y in zip(secs[:-1], secs[1:]):
            if x[2] == y[2]:
                same += 1
                solo_adj += x[2] == "Solo"
                farsame += len(gb) == 0 or np.min(np.abs(gb - y[0])) > 3.0
        solos = SE.gt_solo(sal, sid)
        for s0, s1, l in secs:
            if l == "Solo":
                solo_chips += 1
                solo_good += SE.overlap(solos, [(s0, s1)]) > 0.5 * (s1 - s0)
        for x in gb:
            nref += 1
            missed += len(ours) == 0 or np.min(np.abs(ours - x)) > 3.0
        for s0, s1, _ in secs:
            if len(bars) > 1:
                pos = np.interp([s0, s1], bars, np.arange(len(bars)))
                n = pos[1] - pos[0]
                chips += 1
                # whole bars, except a lead-in before the first bar line / a tail after the last
                if s0 > bars[0] + 0.01 and s1 < end - 0.05 and abs(n - round(n)) >= 0.06:
                    frac += 1
            lens.append(s1 - s0)
        labs = [s[2] for s in secs]
        multi += sum(l == "Intro" for l in labs) > 1 or sum(l == "Outro" for l in labs) > 1
        music = [(x, y) for (x, y), l in zip(iv, lab) if l.lower() not in ("silence", "z")]
        z = [(s[0], s[1]) for s in secs if s[2] in ("Intro", "Outro")]
        zt += sum(y - x for x, y in z)
        zmus += SE.overlap(z, music)
        notzero += secs[0][0] > 0.001
        cnt.append(len(secs)); dur.append(end); ref.append(len(lab))
        k = int(np.argmax(iv[:, 1] - iv[:, 0]))
        longest.append(sum(1 for s in secs if s[1] > iv[k, 0] + 1 and s[0] < iv[k, 1] - 1))
    n = len(cnt)
    print("# Section audit: row %s, %d songs" % (a.row, n))
    print("")
    print("| measure | value |")
    print("|---|---|")
    print("| boundaries on a bar line | %d of %d (%.1f %%) |" % (onbar, total, 100.0 * onbar / max(1, total)))
    print("| chips with a fractional bar count (not counting a lead-in / tail) | %d of %d |" % (frac, chips))
    print("| corr(section count, song length) | %.2f |" % np.corrcoef(cnt, dur)[0, 1])
    print("| corr(section count, annotated count) | %.2f |" % np.corrcoef(cnt, ref)[0, 1])
    print("| corr(annotated count, song length) | %.2f |" % np.corrcoef(ref, dur)[0, 1])
    print("| our boundaries > 3 s from any annotated change | %.0f %% (%d of %d) |" % (100.0 * far / max(1, total), far, total))
    print("| ... of them with the same letter on both sides | %d of %d |" % (farsame, far))
    print("| neighbors with the same letter (all) / two Solo pieces side by side | %d / %d |" % (same, solo_adj))
    print("| annotated changes with none of ours within 3 s | %.0f %% (%d of %d) |" % (100.0 * missed / max(1, nref), missed, nref))
    print("| Solo chips more than half inside an annotated solo | %d of %d |" % (solo_good, solo_chips))
    print("| songs with more than one Intro or Outro piece | %d |" % multi)
    print("| Intro / Outro time that is annotated music | %.0f %% of %.0f s |" % (100.0 * zmus / max(1e-9, zt), zt))
    print("| songs whose first section starts after 0:00 | %d |" % notzero)
    print("| section length median / 10th / 90th pct (s) | %.1f / %.1f / %.1f |" % (np.median(lens), np.percentile(lens, 10), np.percentile(lens, 90)))
    print("| pieces of ours inside each song's longest annotated section (median / max) | %.0f / %d |" % (np.median(longest), max(longest)))


if __name__ == "__main__":
    main()
