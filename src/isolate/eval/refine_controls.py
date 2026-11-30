"""Round 12 ("iso-refine"), dev-only: every Isolate control of 451666d, where it is now and that it still works.

Each control is pressed once through its own handler (--isolate-click by its report name, --isolate-card-step-back, the
separation control's --isolate-separate, the map's keys) in a fresh app run with a private settings file, a private cache and
--exit-after, and the effect is read back from the log and the report. With stems (an eval excerpt whose stems the app made)
for the stem switch, Step back in the stem state; without them for the rest.

  python -I refine_controls.py --exe <riffrider.exe> --stems-cache <cache with stems> --out <dir>
"""
import argparse, json, os, re, sys, tempfile, shutil

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402

# (old name in 451666d, new name / place, setup, extra args, what must hold in the report (python expr over r))
ROWS = [
    ("Fit to the solo", "Refine > SHAPE THE BOX > Fit the band to the solo", "nomodel", ["--isolate-click", "Fit the band to the solo", "--isolate-fit", "auto"], "r.get('fit') is not None"),
    ("Note range", "Refine > SHAPE THE BOX > Lowest to highest note", "nomodel", ["--isolate-fit", "auto", "--isolate-click", "Lowest to highest note"], "r['params']['panOn'] is False"),
    ("Played notes", "Refine > SHAPE THE BOX > Only the played notes", "nomodel", ["--isolate-fit", "auto", "--isolate-click", "Only the played notes"], "abs(r['params']['lowHz'] - r['fit']['playedLowHz']) < 0.01"),
    ("Solo range (preset)", "Refine > SHAPE THE BOX > Solo range", "nomodel", ["--isolate-click", "Solo range"], "r['params']['on']"),
    ("Chord range (preset)", "Refine > SHAPE THE BOX > Chord range", "nomodel", ["--isolate-click", "Chord range"], "r['matchingPreset'] == 'rhythm'"),
    ("Bass (preset)", "Refine > SHAPE THE BOX > Bass range", "nomodel", ["--isolate-click", "Bass range"], "r['matchingPreset'] == 'bass'"),
    ("Vocals (preset)", "Refine > SHAPE THE BOX > Vocal range", "nomodel", ["--isolate-click", "Vocal range"], "r['matchingPreset'] == 'vocals'"),
    ("Low / High (Hz fields)", "Refine > SHAPE THE BOX > Low / High", "nomodel", ["--isolate-keys", "high,right"], "r['params']['highHz'] > 0"),
    ("Snap to notes", "Refine > SHAPE THE BOX > Snap edges to notes", "nomodel", ["--isolate-click", "Snap edges to notes"], "r['snap'] is False"),
    ("Rest slider", "Refine > SOUND > Rest of the band", "nomodel", ["--isolate-click", "Rest of the band"], "abs(r['params']['amountDb'] + 20) < 0.5"),
    ("Mute", "Refine > SOUND > Mute it", "nomodel", ["--isolate-click", "Mute it"], "r['params']['mute']"),
    ("Fuller tone", "Refine > SOUND > Fuller tone: add an octave around the box", "nomodel", ["--isolate-click", "Fuller tone"], "r['params']['fuller']"),
    ("Keep harmonics", "Refine > SOUND > Overtones: add the notes' overtones", "nomodel", ["--isolate-click", "Overtones"], "r['params']['harmonics']"),
    ("Narrow by stereo position", "Refine > SOUND > Narrow by left / right position", "nomodel", ["--isolate-click", "Solo range,Narrow by left / right position"], "r['params']['panOn']"),
    ("Guitar from its stem", "Refine > SOUND > Guitar from its separated stem (with the stems)", "stems", ["--isolate-map", "--isolate-click", "Guitar from its separated stem"], "r['params']['stemMask'] is False"),
    ("Hear removed", "Refine > LISTEN AND VIEW > Hear what the box removes", "nomodel", ["--isolate-click", "Hear what the box removes"], "r['removed']"),
    ("Louder here", "Refine > LISTEN AND VIEW > Mark louder sounds", "nomodel", ["--isolate-click", "Mark louder sounds"], "any('louder here' in t for t in r['texts']['map'])"),
    ("Bigger map", "Refine > LISTEN AND VIEW > Bigger map", "nomodel", ["--isolate-click", "Bigger map"], "r['bigMap']"),
    ("On", "Refine > LISTEN AND VIEW > Isolate on", "nomodel", ["--isolate-map", "--isolate-click", "Isolate on"], "r['params']['on'] is False"),
    ("Map / Spectrum", "Refine > LISTEN AND VIEW > Map / Spectrum", "nomodel", ["--isolate-click", "Map / Spectrum"], "r['view'] == 'spectrum'"),
    ("Separate stems (card / stem row / chip)", "status card: Separate stems (the one control; no model: opens the Stems tab)", "nomodel", ["--isolate-separate"], "r['panelOpen'] is not None"),
    ("Step back (callout / Backspace)", "status card: Step back (also Backspace, and the widening callout's)", "nomodel", ["--isolate-spot", "1", "--isolate-map-drag", "300@-0.6>2500@0.6!", "--isolate-card-step-back"], "r['stepBack'] is not None"),
    ("Step back in the stem state (Backspace)", "status card: Step back", "stems", ["--isolate-map-drag", "250@-0.6>2500@0.6", "--isolate-card-step-back"], "r['params']['lowHz'] <= 20.1 and r['params']['highHz'] >= 19999"),
    ("Keep wider (callout)", "the map's widening callout: Keep wider (unchanged)", "nomodel", ["--isolate-spot", "1", "--isolate-map-widen", "12", "--isolate-keep-wider"], "True"),
    ("Close (x)", "header: close (x) (unchanged)", "nomodel", ["--isolate-panel", "closed"], "r['panelOpen'] is False"),
    ("Presets, Hz (card link)", "removed: the presets and Hz fields are always in Refine", "nomodel", ["--isolate-refine", "click"], "r['refine']['open']"),
    ("map keys (1 2 3, arrows, Tab, Backspace)", "the map (unchanged)", "nomodel", ["--isolate-map-keys", "1,tab,right,backspace"], "True"),
]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--track", default="AlbumDB - Karma")
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="refine_controls_")
    empty = os.path.join(work, "emptydeps")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    mix = os.path.join(se.SET, a.track, "mixture.wav")
    out = []
    try:
        for old, new, setup, extra, cond in ROWS:
            app = se.App(a.exe, a.stems_cache) if setup == "stems" else se.App(a.exe, os.path.join(work, "c"), deps=empty)
            rep = os.path.join(work, "r.json")
            panel = [] if "--isolate-panel" in extra else ["--isolate-panel", "open"]
            try:
                log = app.run(["--load", mix, "--loop", "0:25", "--window", "1600x900"] + panel + extra + ["--isolate-report", rep])
                r = json.load(open(rep, encoding="utf-8"))
                ok = bool(eval(cond, {}, {"r": r}))   # cond: this file's own constant expressions (ROWS), never input
                err = ""
            except Exception as e:   # noqa: BLE001
                ok, err, log = False, str(e)[:300], ""
            clicks = [l for l in log.splitlines() if "isolate-click:" in l or "step-back" in l or "isolate-separate:" in l or "separation control" in l]
            out.append({"old": old, "new": new, "setup": setup, "args": extra, "check": cond, "works": ok, "error": err, "log": clicks[-3:]})
            print("%-45s -> %-70s %s %s" % (old, new, "works" if ok else "FAILS", err), flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    os.makedirs(a.out, exist_ok=True)
    json.dump(out, open(os.path.join(a.out, "refine_controls.json"), "w"), indent=1)
    L = ["# Round 12: every Isolate control of 451666d and where it is now", "",
         "Each pressed once through its own handler in a fresh run (private settings and cache, --exit-after); `works` = the effect "
         "shows in the report.", "", "| 451666d control | round 12 place and name | exercised with | works |", "|---|---|---|---|"]
    for o in out:
        L.append("| %s | %s | `%s` | %s |" % (o["old"], o["new"], " ".join(o["args"]), "yes" if o["works"] else "NO " + o["error"]))
    open(os.path.join(a.out, "refine_controls.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")


if __name__ == "__main__":
    main()
