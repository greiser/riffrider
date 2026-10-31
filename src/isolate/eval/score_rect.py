"""Score one region (band x stereo window) on one excerpt of the guitar eval set with the TRUE stems (dev-only).

The region goes through the app's own mask (--isolate-batch: the mask computed from the mixture, applied to the
true guitar stem and to the rest = mixture - guitar), scored like fit_eval.py: GRR gain (guitar-to-rest of the
output minus that of the plain mix, dB; higher = more isolation), retention (guitar energy kept, dB) and SI-SDR
(processed mix against the true guitar, dB); rest level -40 dB, first and last second skipped.

  python score_rect.py --exe <riffrider.exe> --track "<excerpt folder name>" --low <Hz> --high <Hz> --pan-left <-1..1> --pan-right <-1..1>
         [--cache <private RIFFRIDER_CACHE>] [--json out.json]

--pan-left -1 --pan-right 1 = the whole stereo width (no stereo window). Prints one JSON object.
"""
import argparse, json, os, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe   # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--track", required=True, help="folder name under %s" % fe.SET)
    ap.add_argument("--low", type=float, required=True)
    ap.add_argument("--high", type=float, required=True)
    ap.add_argument("--pan-left", type=float, default=-1.0)
    ap.add_argument("--pan-right", type=float, default=1.0)
    ap.add_argument("--cache", default="", help="private RIFFRIDER_CACHE (default: a new empty temp folder)")
    ap.add_argument("--json", default="")
    a = ap.parse_args()
    if not (0 < a.low < a.high) or not (-1 <= a.pan_left < a.pan_right <= 1):
        raise SystemExit("want 0 < low < high and -1 <= pan-left < pan-right <= 1")
    work = tempfile.mkdtemp(prefix="score_rect_")
    cache = a.cache or os.path.join(work, "cache")
    os.makedirs(os.path.join(cache, "models"), exist_ok=True)
    try:
        app = fe.App(a.exe, cache)
        tr = fe.Track(a.track, work)
        sp = fe.rect_spec(a.low, a.high, a.pan_left, a.pan_right)
        r = fe.batch(app, tr, [sp])[sp]
        out = dict(track=a.track, lowHz=a.low, highHz=a.high, panLeft=a.pan_left, panRight=a.pan_right, spec=sp,
                   grr_gain_db=round(float(r["grr_gain"]), 3), retention_db=round(float(r["keep"]), 3), sisdr_db=round(float(r["sisdr"]), 3))
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print(json.dumps(out, indent=1))
    if a.json:
        json.dump(out, open(a.json, "w", encoding="utf-8"), indent=1)


if __name__ == "__main__":
    main()
