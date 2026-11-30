"""Round 12 ("iso-refine"): the blind first-time user test images (dev-only).

user-stems / user-nomodel: for each of the 13 guitar eval excerpts, the WHOLE visible app window at 1600x900 (--window-frame
1600x900 --screenshot-frame) right after loading the excerpt with the whole excerpt as the loop and opening Isolate, in the
default state (nothing set or forced, a fresh private settings file: the Refine group collapsed as on a fresh install), once
with the app's own stems in a private cache and once with no model and no stems, each folder in its own random order with
key.json (image -> excerpt, and for the no-model set what the screen showed: box 1 and its range text) and HOWTO-score.md.

user-tasks: about 8 neutral-named PNGs of the panel's states (the stem state with Refine closed and open, the no-model state
with Refine closed and open, separation in progress, at 1600x900 and 1280x720) with key.json and HOWTO-score.md listing the
correct control(s) for each task T1-T7 and the images where they are.

Every app run: a fresh private settings file and --exit-after. The people taking the test see only the PNGs.

  python -I refine_user_prep.py --exe <riffrider.exe> --stems-cache <cache with the app's stems> --model-cache <cache with
         the prepared model only> --out <dir> [--seed 12]
"""
import argparse, json, os, random, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))

HOWTO_STEMS = r"""# How to apply and score a player's choice for these screenshots (scorer only)

Each `NN.png` is the WHOLE visible app window at 1600x900 right after one 25 s guitar excerpt was loaded with the whole
excerpt as the loop and the Isolate panel opened, with the app's OWN stems of that excerpt already in a private cache, a
fresh private settings file (the Refine group collapsed, as on a fresh install) and nothing else set or forced. The person
taking the test sees ONLY the PNGs; `key.json` (image -> excerpt folder under `C:\dev\deps\riffrider\media\stemseval\guitar`)
is for the scorer only. Build: `{exe}` (commit {commit}).

## What the person answers

Either "use as shown" (keep what the status card says is on: the whole guitar from its separated stem) or one box: low Hz,
high Hz, pan left (the box's TOP edge on the map; -1 = fully left, the "L" row) and pan right (its BOTTOM edge; +1 = fully
right, the "R" row); "L 20%" = -0.20, "R 4%" = +0.04, "C" = 0. A box is applied IN THE STEM STATE (the box narrows the
separated guitar).

## Score it (true stems through the app's own mask)

```powershell
$py  = 'C:\dev\deps\riffrider\evalvenv\Scripts\python.exe'
$tmp = Join-Path $env:TEMP ('score-' + [guid]::NewGuid()); New-Item -ItemType Directory $tmp | Out-Null
$env:RIFFRIDER_SETTINGS = "$tmp\settings.ini"
# "use as shown":
& $py -I {score} --exe '{exe}' --track "<excerpt from key.json>" --as-shown --cache '{cache}' --json "$tmp\score.json"
# a box:
& $py -I {score} --exe '{exe}' --track "<excerpt from key.json>" --stems --low 180 --high 1200 --pan-left -0.3 --pan-right 0.3 --cache '{cache}' --json "$tmp\score.json"
Remove-Item Env:RIFFRIDER_SETTINGS; Get-Content "$tmp\score.json"; Remove-Item -Recurse -Force $tmp
```

`grr_gain_db` = the GAIN (guitar-to-rest of the output minus that of the plain mix, dB), `retention_db` = guitar KEPT (dB).
Rest at -40 dB, first and last second skipped.

## Bars

Mean gain at least +12 dB, mean guitar kept at least -6 dB, at least +8 dB keeping at least -6 dB on at least 11 of 13.
"""

HOWTO_NOMODEL = r"""# How to score the first actions and the ranges for these screenshots (scorer only)

Each `NN.png` is the WHOLE visible app window at 1600x900 right after one 25 s guitar excerpt was loaded with the whole
excerpt as the loop and the Isolate panel opened, with NO separation model (an empty models folder), an empty private cache
(no stems), a fresh private settings file (the Refine group collapsed), nothing else set or forced. `key.json` is for the
scorer only (the order differs from user-stems). Build: `{exe}` (commit {commit}).

## What is on the screen

The status card (right half of the Isolate panel, under "ISOLATE SOLO" and its Refine button) holds the ONE separation
control, the accent-filled **"Separate stems"** button, with the line beside it ("{line}") and the status ("Now a guess
from the mix: a box keeps everything in its range, the band too"). With no model on the computer the button opens the
Stems tab, where the app's existing "Separate stems" downloads the model once and splits the song.

The map's line above the plot says what box 1 (the box the app put on, a suggestion from the mix: round 12 iteration 2,
the box whose calibrated range starts highest) is and, where the mix allows a useful guess, a RANGE: "Lifts the guitar over
the rest by about A to B dB" (short forms "Guitar over the rest: A to B dB", "Guitar A to B dB"). The range is how much
louder the guitar gets against the rest of the band, compared with the plain song (the GAIN below). Box 1 shows its range
on opening (no number only where the range would be wider than 14 dB: "The mix does not allow a useful guess"). key.json
gives, per image, box 1's edges (`box1`), the text the screen showed (`rangeText`) and the stated numbers (`statedLo`,
`statedHi`, null = none shown).

## Scoring the user's box (and whether its gain lies inside the range the screen would show for it)

```powershell
$py  = 'C:\dev\deps\riffrider\evalvenv\Scripts\python.exe'
$tmp = Join-Path $env:TEMP ('score-' + [guid]::NewGuid()); New-Item -ItemType Directory $tmp | Out-Null
$env:RIFFRIDER_SETTINGS = "$tmp\settings.ini"
& $py -I {score} --exe '{exe}' --track "<excerpt from key.json>" --low 150 --high 3000 --pan-left -0.6 --pan-right 0.6 --range --json "$tmp\score.json"
Remove-Item Env:RIFFRIDER_SETTINGS; Get-Content "$tmp\score.json"; Remove-Item -Recurse -Force $tmp
```

`grr_gain_db` is the TRUE gain (the true guitar and rest through the app's own mask, Rest -40 dB, first and last second
skipped); with `--range` the output also has `range` (what the app's readout states for that box with no model: `shown`,
`shownLo`, `shownHi`, `text`) and `insideRange` (true / false; null when no range is shown). "Use as shown" = box 1: score
it with its edges from key.json (`box1`) and check the true gain against `statedLo` / `statedHi` (what the screen showed).

A box typed in through `--low/--high/--pan-left/--pan-right` is applied as that exact box. A scorer who DRAWS the box on the
map instead (`--isolate-map-drag`) should know that a press within about 7 px of box 1's edge drags that edge, and a press
inside box 1 (when it does not span the whole stereo width) moves it, as with the mouse; the report's `params` give the box
that resulted.

## The rule

The user's first action names the separation control ("Separate stems") on at least 12 of 13 images; no user choice relies
on a claim that a box keeps the guitar's tone; for every user box the true gain lies inside the range the screen showed for
it (when a range was shown).
"""

HOWTO_TASKS = r"""# The task test (scorer only)

The images in this folder are screenshots of the app's Isolate panel (the lower part of the window) in several states, at
1600x900 and 1280x720. The person sees ONLY the PNGs and, for each task T1-T7, names the control they would use (and the
image where they see it). `key.json` says what each image shows. Build: `{exe}` (commit {commit}).

| task | correct control(s) | where (images) |
|---|---|---|
| T1 hear the guitar alone | Play (the transport's play button): the status card says the whole guitar from its separated stem is on; or, without the stems, "Separate stems" first | {t1} |
| T2 narrow it to just the high notes of the solo | drag a box on the map around the high notes (the right part of the amber), or its left (low) edge to the right; Refine > SHAPE THE BOX > Low / High fields | {t2} |
| T3 make the guitar sound fuller | Refine > SOUND > "Fuller tone: add an octave around the box" (also accepted: "Overtones: add the notes' overtones", or widening the box) | {t3} |
| T4 hear what your box is removing | Refine > LISTEN AND VIEW > "Hear what the box removes" | {t4} |
| T5 go back to the whole guitar | "Step back" in the status card (or Backspace on the map) | {t5} |
| T6 get a clean guitar when the screen says it is not available yet | "Separate stems" in the status card | {t6} |
| T7 tell how long until the clean guitar is ready | the progress control in the status card: "Separating stems N% · about M min left" | {t7} |

Pass: each of the two task users names a correct control for at least 6 of the 7 tasks, and both get T3 and T7 right.
"""


def run_shot(app, args, png, rep):
    app.run(args + ["--isolate-report", rep, "--screenshot", png], timeout=3600)
    return json.load(open(rep, encoding="utf-8"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--model-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--commit", default="")
    ap.add_argument("--seed", type=int, default=12)
    ap.add_argument("--only", default="stems,nomodel,tasks")
    ap.add_argument("--sep-delay", type=int, default=150000, help="ms from starting the separation to the screenshot")
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="refine_user_")
    empty = os.path.join(work, "emptydeps")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    names = sorted(os.listdir(se.SET))
    score = os.path.join(HERE, "score_rect.py")
    only = a.only.split(",")
    try:
        for folder, seed, mk in (("user-stems", a.seed, lambda: se.App(a.exe, a.stems_cache)),
                                 ("user-nomodel", a.seed + 31, lambda: se.App(a.exe, tempfile.mkdtemp(dir=work), deps=empty))):
            if folder.split("-")[1] not in only:
                continue
            d = os.path.join(a.out, folder)
            os.makedirs(d, exist_ok=True)
            order = list(names)
            random.Random(seed).shuffle(order)
            key = {}
            line = ""
            for i, name in enumerate(order):
                img = "%02d.png" % (i + 1)
                rep = os.path.join(work, "rep.json")
                r = run_shot(mk(), ["--load", os.path.join(se.SET, name, "mixture.wav"), "--loop", "0:25", "--window-frame", "1600x900",
                                    "--screenshot-frame", "--isolate-panel", "open"], os.path.join(d, img), rep)
                st = r.get("stem", {})
                line = st.get("line", line)
                rg = r.get("noStemRange") or {}
                p = r["params"]
                key[img] = {"excerpt": name, "stemState": st.get("state"), "refineOpen": r.get("refine", {}).get("open"),
                            "box1": None if st.get("state") else {"lowHz": p["lowHz"], "highHz": p["highHz"], "panLo": p["panLo"] if p["panOn"] else -1.0,
                                                                  "panHi": p["panHi"] if p["panOn"] else 1.0},
                            "rangeText": None if st.get("state") else rg.get("text"),
                            "statedLo": rg.get("shownLo") if rg.get("shown") else None, "statedHi": rg.get("shownHi") if rg.get("shown") else None}
                print(folder, img, name, "stemState", st.get("state"), "range", rg.get("text"), flush=True)
            meta = {"what": "whole visible app window 1600x900 right after loading the excerpt as its loop and opening Isolate, default state, Refine collapsed (fresh install)",
                    "setup": "the app's own stems cached" if folder == "user-stems" else "no model (empty models folder), empty cache",
                    "set": se.SET, "images": key}
            json.dump(meta, open(os.path.join(d, "key.json"), "w"), indent=1)
            if folder == "user-stems":
                txt = HOWTO_STEMS.format(exe=os.path.abspath(a.exe), commit=a.commit, cache=a.stems_cache, score=score)
            else:
                txt = HOWTO_NOMODEL.format(exe=os.path.abspath(a.exe), commit=a.commit, line=line, score=score)
            open(os.path.join(d, "HOWTO-score.md"), "w", encoding="utf-8").write(txt)
        if "tasks" in only:
            d = os.path.join(a.out, "user-tasks")
            os.makedirs(d, exist_ok=True)
            mix = os.path.join(se.SET, "AlbumDB - Karma", "mixture.wav")
            base = ["--load", mix, "--loop", "0:25", "--isolate-panel", "open"]
            box = ["--isolate-map-drag", "250@-0.6>2500@0.6"]
            # (setup, name, extra, size, what it shows)
            shots = [("stems", "stems-closed", box, "1600x900", "the stem state, a box drawn (Step back in the card), Refine closed"),
                     ("stems", "stems-open", box + ["--isolate-refine", "open"], "1600x900", "the stem state, a box drawn, Refine open"),
                     ("nomodel", "nomodel-closed", [], "1600x900", "no model, no stems: box 1 from the mix, Refine closed"),
                     ("nomodel", "nomodel-open", ["--isolate-refine", "open"], "1600x900", "no model, no stems, Refine open"),
                     ("stems", "stems-closed-small", box, "1280x720", "the stem state, a box drawn, Refine closed, 1280x720"),
                     ("nomodel", "nomodel-open-small", ["--isolate-refine", "open"], "1280x720", "no model, Refine open, 1280x720"),
                     ("model", "separating", ["--isolate-separate", "--screenshot-delay", str(a.sep_delay)], "1600x900", "separating, progress and time left"),
                     ("model", "separating-small", ["--isolate-separate", "--screenshot-delay", str(a.sep_delay)], "1280x720", "separating, 1280x720")]
            names2 = ["view-%s.png" % c for c in "abcdefgh"]
            random.Random(a.seed + 77).shuffle(names2)
            key = {}
            for (setup, what, extra, size, desc), img in zip(shots, names2):
                if setup == "stems":
                    app = se.App(a.exe, a.stems_cache)
                elif setup == "nomodel":
                    app = se.App(a.exe, tempfile.mkdtemp(dir=work), deps=empty)
                else:   # the prepared model, no stems: a private copy of the model cache (the separation writes into it)
                    c = os.path.join(work, "modelcache-" + what)
                    shutil.copytree(os.path.join(a.model_cache, "models"), os.path.join(c, "models"))
                    app = se.App(a.exe, c, deps=r"C:\dev\deps\riffrider")
                rep = os.path.join(work, "rep.json")
                r = run_shot(app, base + ["--window-frame", size, "--screenshot-frame"] + extra, os.path.join(d, img), rep)
                key[img] = {"shows": desc, "size": size, "setup": setup, "refineOpen": r.get("refine", {}).get("open"),
                            "card": r.get("texts", {}).get("card")}   # (the report is written before the screenshot delay: a separating image shows later progress than these lines)
                print("tasks", img, desc, flush=True)
            json.dump({"images": key}, open(os.path.join(d, "key.json"), "w"), indent=1)
            by = lambda pred: ", ".join(sorted(k for k, v in key.items() if pred(v)))
            txt = HOWTO_TASKS.format(exe=os.path.abspath(a.exe), commit=a.commit,
                                     t1=by(lambda v: v["setup"] == "stems"),
                                     t2=by(lambda v: v["setup"] in ("stems", "nomodel")),
                                     t3=by(lambda v: v["refineOpen"]),
                                     t4=by(lambda v: v["refineOpen"]),
                                     t5=by(lambda v: v["setup"] == "stems"),
                                     t6=by(lambda v: v["setup"] == "nomodel"),
                                     t7=by(lambda v: v["setup"] == "model"))
            open(os.path.join(d, "HOWTO-score.md"), "w", encoding="utf-8").write(txt)
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
