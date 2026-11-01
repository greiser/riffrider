"""Fetch the section-evaluation set (dev-only, never shipped).

SALAMI (Smith et al., ISMIR 2011) public annotations + the freely downloadable
Internet Archive (Live Music Archive) subset of its audio. Picks songs of a
song-like length whose first annotator's parse exists, prefers items whose
archive.org metadata names a guitar genre (rock, blues, folk, pop, ...), and
downloads the MP3 (or Ogg) of the annotated recording into <media>/sections/audio/<SONG_ID>.mp3.
(The _vbr.mp3 derivatives SALAMI lists are gone; the item's current .mp3 / .ogg of the same
track is used and its length checked against the annotation by sections_eval.py.)

usage: python -I sections_fetch.py <media/sections dir> [--count 60] [--sal <salami-data-public-master>]
                                  [--exclude <tracks.csv>,<tracks.csv>,...]
(--exclude: skip the songs of other sets, e.g. the eval and held-out sets when fetching training songs.)
"""
import argparse
import concurrent.futures as cf
import csv
import json
import os
import sys
import urllib.request

GENRES = ("rock", "blues", "folk", "pop", "country", "americana", "bluegrass", "punk", "indie", "alt", "grunge",
          "jam", "funk", "soul", "reggae", "singer", "acoustic", "guitar")


def get(url, timeout=30):
    req = urllib.request.Request(url, headers={"User-Agent": "riffrider-eval/1.0"})
    with urllib.request.urlopen(req, timeout=timeout) as r:
        return r.read()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--count", type=int, default=60)
    ap.add_argument("--sal", default="")
    ap.add_argument("--exclude", default="")
    a = ap.parse_args()
    sal = a.sal or os.path.join(a.root, "salami-data", "salami-data-public-master")
    skip = set()
    for x in [x for x in a.exclude.split(",") if x]:
        skip |= {t["song_id"] for t in csv.DictReader(open(x, encoding="utf-8"))}
    rows = list(csv.DictReader(open(os.path.join(sal, "metadata", "id_index_internetarchive.csv"), encoding="utf-8", errors="replace")))
    cands = []
    for r in rows:
        sid = r["SONG_ID"]
        if sid in skip:
            continue
        try:
            dur = float(r["SONG_DURATION"])
        except ValueError:
            continue
        up = os.path.join(sal, "annotations", sid, "parsed", "textfile1_uppercase.txt")
        if not (150 <= dur <= 420 and os.path.exists(up)):
            continue
        n = sum(1 for line in open(up) if line.strip())
        if n < 5:
            continue
        ident = r["URL"].split("/download/")[1].split("/")[0]
        cands.append((sid, ident, r["URL"].replace("http://", "https://"), dur, r["ARTIST"], r["TITLE"]))

    def meta(c):
        try:
            m = json.loads(get("https://archive.org/metadata/" + c[1]))
            md = m.get("metadata", {})
            subj = md.get("subject", "")
            if isinstance(subj, list):
                subj = " ".join(subj)
            text = (str(subj) + " " + str(md.get("description", ""))[:2000]).lower()
            base = c[2].rsplit("/", 1)[1].rsplit(".", 1)[0]
            for suf in ("_vbr", "_64kb"):
                if base.endswith(suf):
                    base = base[: -len(suf)]
            url = ""
            for ext in (".mp3", ".ogg", "_vbr.mp3", "_64kb.mp3"):
                for f in m.get("files", []):
                    if f.get("name", "").rsplit("/", 1)[-1] == base + ext:
                        url = "https://archive.org/download/%s/%s" % (c[1], f["name"])
                        break
                if url:
                    break
            if not url:
                return c, -1, "", "no mp3/ogg"
            c = (c[0], c[1], url, c[3], c[4], c[5])
            return c, sum(1 for g in GENRES if g in text), str(md.get("licenseurl", "")), str(subj)[:120]
        except Exception as e:  # noqa: BLE001
            return c, -1, "", "ERR " + str(e)[:60]

    with cf.ThreadPoolExecutor(12) as ex:
        scored = list(ex.map(meta, cands))
    scored = [s for s in scored if s[1] >= 0]
    scored.sort(key=lambda s: (-min(s[1], 3), int(s[0][0])))
    out = os.path.join(a.root, "audio")
    os.makedirs(out, exist_ok=True)
    chosen = []

    def fetch(s):
        c = s[0]
        dst = os.path.join(out, c[0] + os.path.splitext(c[2])[1])
        if not os.path.exists(dst):
            try:
                data = get(c[2], timeout=120)
            except Exception as e:  # noqa: BLE001
                return s, "ERR " + str(e)[:60]
            if len(data) < 500_000:
                return s, "short"
            with open(dst + ".part", "wb") as f:
                f.write(data)
            os.replace(dst + ".part", dst)
        return s, "ok"

    with cf.ThreadPoolExecutor(6) as ex:
        for s, st in ex.map(fetch, scored[: a.count + 25]):
            if st == "ok" and len(chosen) < a.count:
                chosen.append(s)
            elif st == "ok":
                os.remove(os.path.join(out, s[0][0] + os.path.splitext(s[0][2])[1]))
            print(st, s[0][0], s[0][4], "-", s[0][5], "| genre", s[1], "|", s[3], file=sys.stderr)
    with open(os.path.join(a.root, "tracks.csv"), "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["song_id", "artist", "title", "duration", "ia_item", "url", "genre_hits", "license", "subject"])
        for s in sorted(chosen, key=lambda s: int(s[0][0])):
            c = s[0]
            w.writerow([c[0], c[4], c[5], c[3], c[1], c[2], s[1], s[2], s[3]])
    print("chosen", len(chosen))


if __name__ == "__main__":
    main()
