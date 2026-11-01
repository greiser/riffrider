"""Song-section evaluation (dev-only, never shipped).

Scores automatic song sections against human annotations with mir_eval:
  * boundary hit rate F at 0.5 s and 3 s (trim=True: the song's start and end are not counted)
  * pairwise frame-clustering F (labels: do two moments of the song carry the same label?)
  * NCE (normalized conditional entropy: over- / under-segmentation, F)
  * solo: share of the annotated guitar-solo time inside sections we label "Solo", and of our
    "Solo" time inside an annotated solo (SALAMI functional level, first annotator)

Eval set: SALAMI (public annotations, first annotator, uppercase = large-scale level) on its freely
downloadable Internet Archive subset; see media/SOURCES.md and sections_fetch.py.

Rows
  s    ours: the app's own CLI, --detect-sections + --loop-report (private cache dir)
  s0   the 8d37abd detector (a build of 8d37abd, same CLI)
  r    open reference segmenters run here:
       r-lsd   Laplacian structural decomposition (McFee & Ellis 2014), the librosa reference implementation
               (beat-synchronous CQT recurrence + MFCC path, k = 5 as published in the librosa example)
       r-ai1   a pretrained structure analyzer (all-in-one, MIT license), when installed in its own venv

usage:
  python -I sections_eval.py --media C:/dev/deps/riffrider/media/sections --out <results dir>
         --exe s=<riffrider.exe> --exe s0=<riffrider.exe> [--refs lsd,ai1] [--jobs 3] [--ids 956,1203]
         [--ai1-python <venv python>]
Results: <out>/sections_eval.md and .json; per-track estimates cached under <out>/est/<row>/<id>.json
(delete them to recompute; the s rows are always recomputed unless --keep).
"""
import argparse
import csv
import glob
import hashlib
import json
import os
import shutil
import subprocess
import sys
import time
from concurrent.futures import ThreadPoolExecutor

import numpy as np
import mir_eval

HERE = os.path.dirname(os.path.abspath(__file__))


# ---------------------------------------------------------------------------- annotations
def read_lab(path):
    rows = []
    for line in open(path, encoding="utf-8", errors="replace"):
        p = line.strip().split("\t")
        if len(p) >= 2:
            try:
                rows.append((float(p[0]), p[1].strip()))
            except ValueError:
                pass
    return rows


def gt_upper(sal, sid):
    rows = read_lab(os.path.join(sal, "annotations", sid, "parsed", "textfile1_uppercase.txt"))
    end = max(t for t, _ in rows)
    iv, lab = [], []
    for i, (t, l) in enumerate(rows):
        if l.lower() == "end":
            continue
        t1 = rows[i + 1][0] if i + 1 < len(rows) else end
        if t1 - t > 1e-3:
            iv.append((t, t1))
            lab.append(l)
    return np.array(iv), lab, end


def gt_solo(sal, sid):
    """Annotated solo time (functional level, first annotator): list of (a, b)."""
    path = os.path.join(sal, "annotations", sid, "parsed", "textfile1_functions.txt")
    if not os.path.exists(path):
        return []
    rows = read_lab(path)
    times = sorted(set(t for t, _ in rows))
    labs = {t: [l.lower() for tt, l in rows if tt == t] for t in times}
    out = []
    for i, t in enumerate(times):
        if "solo" in labs[t] and i + 1 < len(times):
            out.append((t, times[i + 1]))
    return out


# ---------------------------------------------------------------------------- estimates
def run_app(exe, audio, report, cache, timeout=180):
    env = dict(os.environ)
    env["RIFFRIDER_CACHE"] = cache
    if os.path.exists(report):
        os.remove(report)
    t0 = time.time()
    p = subprocess.run([exe, "--load", audio, "--no-audio", "--detect-sections", "--loop-report", report,
                        "--exit-after", "0.1"], env=env, capture_output=True, text=True, timeout=timeout)
    wall = time.time() - t0
    if p.returncode != 0 or not os.path.exists(report):
        raise RuntimeError("app failed (%d): %s" % (p.returncode, (p.stderr or "")[-400:]))
    r = json.load(open(report, encoding="utf-8"))
    secs = [(s["aSec"], s["bSec"], s["name"]) for s in r["sections"]]
    return {"sections": secs, "analysisSeconds": r["tempo"]["analysisSeconds"], "wall": wall,
            "trackSeconds": r["trackFrames"] / r["sampleRate"], "bars": [b / r["sampleRate"] for b in r["barStarts"]]}


def lsd_segment(audio, k=5):
    """McFee & Ellis 2014, as in the librosa example 'Laplacian segmentation' (unchanged parameters)."""
    import librosa
    import scipy
    import sklearn.cluster
    y, sr = librosa.load(audio, sr=22050, mono=True)
    BINS_PER_OCTAVE = 12 * 3
    N_OCTAVES = 7
    C = librosa.amplitude_to_db(np.abs(librosa.cqt(y=y, sr=sr, bins_per_octave=BINS_PER_OCTAVE,
                                                   n_bins=N_OCTAVES * BINS_PER_OCTAVE)), ref=np.max)
    tempo, beats = librosa.beat.beat_track(y=y, sr=sr, trim=False)
    Csync = librosa.util.sync(C, beats, aggregate=np.median)
    beat_times = librosa.frames_to_time(librosa.util.fix_frames(beats, x_min=0), sr=sr)
    R = librosa.segment.recurrence_matrix(Csync, width=3, mode="affinity", sym=True)
    df = librosa.segment.timelag_filter(scipy.ndimage.median_filter)
    Rf = df(R, size=(1, 7))
    mfcc = librosa.feature.mfcc(y=y, sr=sr)
    Msync = librosa.util.sync(mfcc, beats)
    path_distance = np.sum(np.diff(Msync, axis=1) ** 2, axis=0)
    sigma = np.median(path_distance)
    path_sim = np.exp(-path_distance / sigma)
    R_path = np.diag(path_sim, k=1) + np.diag(path_sim, k=-1)
    deg_path = np.sum(R_path, axis=1)
    deg_rec = np.sum(Rf, axis=1)
    mu = deg_path.dot(deg_path + deg_rec) / np.sum((deg_path + deg_rec) ** 2)
    A = mu * Rf + (1 - mu) * R_path
    L = scipy.sparse.csgraph.laplacian(A, normed=True)
    evals, evecs = scipy.linalg.eigh(L)
    evecs = scipy.ndimage.median_filter(evecs, size=(9, 1))
    Cnorm = np.cumsum(evecs ** 2, axis=1) ** 0.5
    X = evecs[:, :k] / Cnorm[:, k - 1:k]
    KM = sklearn.cluster.KMeans(n_clusters=k, n_init=10, random_state=0)
    seg_ids = KM.fit_predict(X)
    bound_beats = 1 + np.flatnonzero(seg_ids[:-1] != seg_ids[1:])
    bound_beats = librosa.util.fix_frames(bound_beats, x_min=0)
    bound_segs = list(seg_ids[bound_beats])
    bound_frames = beats[bound_beats]
    bound_frames = librosa.util.fix_frames(bound_frames, x_min=None, x_max=C.shape[1] - 1)
    bound_times = librosa.frames_to_time(bound_frames, sr=sr)
    dur = len(y) / sr
    secs = []
    for i in range(len(bound_segs)):
        a = bound_times[i]
        b = bound_times[i + 1] if i + 1 < len(bound_times) else dur
        if b > a:
            secs.append((float(a), float(b), "L%d" % bound_segs[i]))
    if secs:
        secs[0] = (0.0, secs[0][1], secs[0][2])
        secs[-1] = (secs[-1][0], dur, secs[-1][2])
    return {"sections": secs, "trackSeconds": dur}


AI1_SCRIPT = r"""
import json, sys, os
sys.path.insert(0, sys.argv[4])
import ai1_natten_shim
ai1_natten_shim.install()
import multiprocessing
multiprocessing.set_executable(sys.executable)
import allin1
if __name__ == "__main__":
    r = allin1.analyze(sys.argv[1], device="cpu", keep_byproducts=False, demix_dir=sys.argv[3], spec_dir=sys.argv[3])
    json.dump({"sections": [(s.start, s.end, s.label) for s in r.segments]}, open(sys.argv[2], "w"))
"""


def ai1_segment(audio, py, tmp):
    os.makedirs(tmp, exist_ok=True)
    script = os.path.join(tmp, "_ai1.py")
    open(script, "w").write(AI1_SCRIPT)
    out = os.path.join(tmp, "ai1.json")
    p = subprocess.run([py, "-I", script, audio, out, tmp, HERE], capture_output=True, text=True, timeout=1800)
    if p.returncode != 0:
        raise RuntimeError("allin1 failed: " + p.stderr[-600:])
    return json.load(open(out))


# ---------------------------------------------------------------------------- scoring
def to_intervals(secs, end):
    iv, lab = [], []
    for a, b, l in secs:
        a, b = max(0.0, a), min(end, b)
        if b - a > 1e-3:
            iv.append((a, b))
            lab.append(l)
    iv = np.array(iv) if iv else np.array([[0.0, end]])
    if not lab:
        lab = ["X"]
    iv, lab = mir_eval.util.adjust_intervals(iv, lab, t_min=0.0, t_max=end, start_label="__pad", end_label="__pad")
    return iv, lab


def overlap(xs, ys):
    t = 0.0
    for a, b in xs:
        for c, d in ys:
            t += max(0.0, min(b, d) - max(a, c))
    return t


def score(gt_iv, gt_lab, end, secs, solos):
    est_iv, est_lab = to_intervals(secs, end)
    ref_iv, ref_lab = mir_eval.util.adjust_intervals(gt_iv, gt_lab, t_min=0.0, t_max=end, start_label="__pad", end_label="__pad")
    p05, r05, f05 = mir_eval.segment.detection(ref_iv, est_iv, window=0.5, trim=True)
    p3, r3, f3 = mir_eval.segment.detection(ref_iv, est_iv, window=3.0, trim=True)
    pp, pr, pf = mir_eval.segment.pairwise(ref_iv, ref_lab, est_iv, est_lab)
    so, su, sf = mir_eval.segment.nce(ref_iv, ref_lab, est_iv, est_lab)
    ours_solo = [(a, b) for a, b, l in secs if l.lower().startswith("solo")]
    gt_solo_t = sum(b - a for a, b in solos)
    our_solo_t = sum(b - a for a, b in ours_solo)
    ov = overlap(solos, ours_solo)
    return {"F05": f05, "P05": p05, "R05": r05, "F3": f3, "P3": p3, "R3": r3, "PF": pf, "PP": pp, "PR": pr,
            "NCEo": so, "NCEu": su, "NCE": sf, "nEst": len(secs), "nRef": len(gt_lab),
            "soloRef": gt_solo_t, "soloOurs": our_solo_t, "soloHit": ov,
            # share of the boundaries with the same label on both sides (the annotation's own: sameRef)
            "same": sum(1 for x, y in zip(secs[:-1], secs[1:]) if x[2] == y[2]) / max(1, len(secs) - 1),
            "sameRef": sum(1 for x, y in zip(gt_lab[:-1], gt_lab[1:]) if x == y) / max(1, len(gt_lab) - 1)}


# ---------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--media", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--exe", action="append", default=[], help="row=path to riffrider.exe")
    ap.add_argument("--refs", default="lsd")
    ap.add_argument("--ai1-python", default="")
    ap.add_argument("--jobs", type=int, default=3)
    ap.add_argument("--ids", default="")
    ap.add_argument("--keep", action="store_true", help="reuse cached estimates of the app rows too")
    ap.add_argument("--cache", default="", help="private RIFFRIDER_CACHE root (default <out>/cache)")
    ap.add_argument("--cached-only", default="", help="rows (comma list, e.g. r-ai1) scored only where an estimate is cached")
    ap.add_argument("--shuffle", action="store_true", help="compute tracks in a fixed shuffled order (long rows)")
    ap.add_argument("--sal", default="", help="SALAMI data root (default <media>/salami-data/salami-data-public-master;"
                    " for media/sections/holdout or /train use the parent's)")
    a = ap.parse_args()

    sal = a.sal or os.path.join(a.media, "salami-data", "salami-data-public-master")
    if not os.path.isdir(sal):
        sal = os.path.join(os.path.dirname(os.path.abspath(a.media)), "salami-data", "salami-data-public-master")
    tracks = list(csv.DictReader(open(os.path.join(a.media, "tracks.csv"), encoding="utf-8")))
    if a.ids:
        want = set(a.ids.split(","))
        tracks = [t for t in tracks if t["song_id"] in want]
    os.makedirs(a.out, exist_ok=True)
    cache_root = a.cache or os.path.join(a.out, "cache")
    rows = []
    for e in a.exe:
        name, path = e.split("=", 1)
        rows.append((name, "app", path))
    for r in [x for x in a.refs.split(",") if x]:
        rows.append(("r-" + r, r, None))

    def audio_of(sid):
        return sorted(glob.glob(os.path.join(a.media, "audio", sid + ".*")))[0]

    est = {}
    for name, kind, path in rows:
        d = os.path.join(a.out, "est", name)
        os.makedirs(d, exist_ok=True)
        cache = os.path.join(cache_root, name)
        if kind == "app" and not a.keep and os.path.isdir(cache):
            shutil.rmtree(cache, ignore_errors=True)
        os.makedirs(cache, exist_ok=True)

        def one(t, name=name, kind=kind, path=path, d=d, cache=cache):
            sid = t["song_id"]
            f = os.path.join(d, sid + ".json")
            if os.path.exists(f) and (kind != "app" or a.keep):
                return sid, json.load(open(f))
            if name in a.cached_only.split(","):
                return sid, None
            au = audio_of(sid)
            t0 = time.time()
            try:
                if kind == "app":
                    r = run_app(path, au, os.path.join(d, sid + ".report.json"), cache)
                    os.remove(os.path.join(d, sid + ".report.json"))
                elif kind == "lsd":
                    r = lsd_segment(au)
                elif kind == "ai1":
                    tmpd = os.path.join(a.out, "tmp", sid)
                    r = ai1_segment(au, a.ai1_python, tmpd)
                    shutil.rmtree(tmpd, ignore_errors=True)
                else:
                    raise RuntimeError("unknown row " + kind)
            except Exception as ex:  # noqa: BLE001
                print("FAIL", name, sid, ex, file=sys.stderr)
                return sid, None
            r["seconds"] = time.time() - t0
            json.dump(r, open(f, "w"))
            return sid, r

        jobs = a.jobs if kind != "ai1" else 1
        order = list(tracks)
        if a.shuffle:
            import random
            random.Random(7).shuffle(order)
        with ThreadPoolExecutor(jobs) as ex:
            res = dict(ex.map(one, order))
        est[name] = res
        print("row", name, "done", sum(1 for v in res.values() if v), "of", len(tracks), file=sys.stderr)

    per = {}
    for t in tracks:
        sid = t["song_id"]
        gt_iv, gt_lab, end = gt_upper(sal, sid)
        solos = gt_solo(sal, sid)
        per[sid] = {"artist": t["artist"], "title": t["title"], "end": end, "solo": solos, "rows": {}}
        for name, _, _ in rows:
            r = est[name].get(sid)
            if r:
                if abs(r.get("trackSeconds", end) - end) > 3.0:
                    print("WARN length", sid, name, r.get("trackSeconds"), end, file=sys.stderr)
                per[sid]["rows"][name] = score(gt_iv, gt_lab, end, r["sections"], solos)
                per[sid]["rows"][name]["analysisSeconds"] = r.get("analysisSeconds", r.get("seconds"))

    keys = ["F05", "F3", "PF", "NCE", "NCEo", "NCEu", "P3", "R3", "nEst", "same"]
    ids = [t["song_id"] for t in tracks if all(n in per[t["song_id"]]["rows"] for n, _, _ in rows)]
    print("tracks with every row:", len(ids), file=sys.stderr)
    summ = {}
    for name, _, _ in rows:
        m = {k: float(np.mean([per[s]["rows"][name][k] for s in ids])) for k in keys}
        m["analysisSecondsMax"] = float(np.max([per[s]["rows"][name]["analysisSeconds"] for s in ids]))
        sr = sum(per[s]["rows"][name]["soloRef"] for s in ids)
        so = sum(per[s]["rows"][name]["soloOurs"] for s in ids)
        sh = sum(per[s]["rows"][name]["soloHit"] for s in ids)
        m["soloRecall"] = sh / sr if sr else 0.0
        m["soloPrecision"] = sh / so if so else 0.0
        m["soloSeconds"] = so
        summ[name] = m
    nref = float(np.mean([per[s]["rows"][rows[0][0]]["nRef"] for s in ids])) if ids else 0
    same_ref = float(np.mean([per[s]["rows"][rows[0][0]]["sameRef"] for s in ids])) if ids else 0
    json.dump({"tracks": len(ids), "summary": summ, "per": per}, open(os.path.join(a.out, "sections_eval.json"), "w"), indent=1)

    L = ["# Song sections: evaluation", "",
         "SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; %d tracks "
         "(mean %.1f annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), "
         "pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional "
         "level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision). "
         "same label: share of the boundaries with the same label on both sides (the annotation: %.2f)." % (len(ids), nref, same_ref), "",
         "| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | same label | solo recall | solo precision | analysis max (s) |",
         "|---|---|---|---|---|---|---|---|---|---|---|---|---|---|"]
    for name, _, _ in rows:
        m = summ[name]
        L.append("| %s | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f | %.1f | %.2f | %.2f | %.2f | %.2f |" % (
            name, m["F05"], m["F3"], m["P3"], m["R3"], m["PF"], m["NCE"], m["NCEo"], m["NCEu"], m["nEst"], m["same"],
            m["soloRecall"], m["soloPrecision"], m["analysisSecondsMax"]))
    L += ["", "## Per track", "", "| id | song | " + " | ".join("%s F@0.5 / F@3 / PF" % n for n, _, _ in rows) + " |",
          "|---|---|" + "---|" * len(rows)]
    for s in ids:
        L.append("| %s | %s - %s | " % (s, per[s]["artist"], per[s]["title"]) + " | ".join(
            "%.2f / %.2f / %.2f" % (per[s]["rows"][n]["F05"], per[s]["rows"][n]["F3"], per[s]["rows"][n]["PF"]) for n, _, _ in rows) + " |")
    open(os.path.join(a.out, "sections_eval.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L[:6 + len(rows)]))


if __name__ == "__main__":
    main()
