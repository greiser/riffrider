"""Round 10 iteration 2 ("iso-stem"): our 1600x900 whole-window screenshots for the blind visual comparison (dev-only).

  stems-open      a song whose stems exist, right after opening Isolate (the guided state: the whole guitar from its stem)
  stems-box       the same song with a box drawn on the map (through the map's mouse handlers) narrowing the guitar, its
                  measured share in the readout (round 11: the two-guitar shot is gone with the two-guitar guess)
  nomodel-open    no model, no stems: the honest line and the one separation control
  separating      the model on the computer, no stems yet, after a click on the separation control (9 s in)
The switched guided state after the separation is the N2 run's own screen copy (iso-stem-n2.ps1, n2-3-switched.png).

Every run: a private settings file, a private cache, --exit-after.
  python -I stem_judge_shots.py --exe <exe> --stems-cache <cache with stems> --model-cache <cache with only the model> --out <dir>
"""
import argparse, os, sys, tempfile, shutil

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--model-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--track", default="AlbumDB - Magistrates")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="stem_judge_")
    empty = os.path.join(work, "emptydeps")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    mix = os.path.join(se.SET, a.track, "mixture.wav")
    base = ["--loop", "0:25", "--window-frame", "1600x900", "--screenshot-frame", "--isolate-panel", "open"]
    shots = [
        ("stems-open", se.App(a.exe, a.stems_cache), ["--load", mix] + base),
        ("stems-box", se.App(a.exe, a.stems_cache), ["--load", mix] + base + ["--isolate-map-drag", "240@-0.45>1100@0.75!", "--isolate-map-readout", "on"]),
        ("nomodel-open", se.App(a.exe, os.path.join(work, "cache-empty"), deps=empty), ["--load", mix] + base),
        ("separating", se.App(a.exe, a.model_cache, deps=r"C:\dev\deps\riffrider"), ["--load", mix] + base + ["--isolate-separate", "--screenshot-delay", "9000"]),
    ]
    try:
        for name, app, args in shots:
            app.run(args + ["--screenshot", os.path.join(a.out, name + ".png")])
            print(name, flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
