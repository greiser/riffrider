"""Round 10 ("iso-stem"), round 11 ("iso-trim"): the blind first-time user test images (dev-only).

For each of the 13 guitar eval excerpts, the WHOLE visible app window at 1600x900 (--window-frame 1600x900
--screenshot-frame) right after loading the excerpt with the whole excerpt as the loop and opening Isolate, in the default
state (nothing else set or forced), once with the app's own stems of the excerpt in a private cache (<out>/user-stems) and
once with no model and no stems (an empty models folder, an empty private cache: <out>/user-nomodel), each folder in its
own random order with key.json (image -> excerpt) and HOWTO-score.md. Every run: a fresh private settings file and
--exit-after. The people taking the test see only the PNGs.

  python -I stem_user_prep.py --exe <riffrider.exe> --stems-cache <cache with the app's stems> --out <dir> [--seed 10]
"""
import argparse, json, os, random, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402

HOWTO_STEMS = r"""# How to apply and score a player's choice for these screenshots (scorer only)

Each `NN.png` is the WHOLE visible app window at 1600x900 right after one 25 s guitar excerpt was loaded with the whole
excerpt as the loop and the Isolate panel opened, with the app's OWN stems of that excerpt already in a private cache (the
app separated it earlier, as its Stems tab does), a fresh private settings file and nothing else set or forced. The person
taking the test sees ONLY the PNGs; `key.json` (image -> excerpt folder under `C:\dev\deps\riffrider\media\stemseval\guitar`)
is for the scorer only. Build: `{exe}` (commit {commit}).

## What the person answers

Either "use as shown" (keep what the screen says is on: the whole guitar from its stem) or one box: low Hz, high Hz, pan
left (the box's TOP edge on the map; -1 = fully left, the map's "L" row) and pan right (its BOTTOM edge; +1 = fully right,
the "R" row); "L 20%" = -0.20, "R 4%" = +0.04, "C" = 0, the whole stereo width = -1 .. 1. A box is applied IN THE STEM STATE
(the app keeps the guitar from its stem and the box narrows it: that is what drawing a box does there; the stem view has no
numbered boxes since round 11). Score a box with `--isolate-region` as below: on the map itself a drag that starts in the top
(L) or bottom (R) row moves only that stereo edge (round 11 iteration 2), so a box reaching the border is drawn from inside.

## Score it (true stems through the app's own mask)

Needs a private cache where the app has separated the excerpt (e.g. the one the images were made with: `{cache}`), or make
one: load the excerpt in the app with `RIFFRIDER_DEPS=C:\dev\deps\riffrider` and a private `RIFFRIDER_CACHE`, add
`--stems-separate --stems-wait --exit-after 0.1 --settings <private.ini>`.

```powershell
$py  = 'C:\dev\deps\riffrider\evalvenv\Scripts\python.exe'
$tmp = Join-Path $env:TEMP ('score-' + [guid]::NewGuid()); New-Item -ItemType Directory $tmp | Out-Null
$env:RIFFRIDER_SETTINGS = "$tmp\settings.ini"          # private settings for every app run the scorer makes
# "use as shown":
& $py -I {score} --exe '{exe}' --track "<excerpt from key.json>" --as-shown --cache '{cache}' --json "$tmp\score.json"
# a box:
& $py -I {score} --exe '{exe}' --track "<excerpt from key.json>" --stems --low 180 --high 1200 --pan-left -0.3 --pan-right 0.3 --cache '{cache}' --json "$tmp\score.json"
Remove-Item Env:RIFFRIDER_SETTINGS; Get-Content "$tmp\score.json"; Remove-Item -Recurse -Force $tmp
```

`grr_gain_db` = the GAIN (guitar-to-rest ratio of the output minus that of the plain mix, dB), `retention_db` = guitar
KEPT (dB, 0 = all of it). Rest at -40 dB (the app's default), first and last second skipped.

## Bars (the round's PASS rule for this folder)

Mean gain of the users' choices at least +12 dB, mean guitar kept at least -6 dB, at least +8 dB while keeping at least
-6 dB on at least 11 of 13. For reference (the builder's own measurement, {s1src}): "use as shown" on all 13
gives a mean of {s1g:+.2f} dB keeping {s1k:.2f} dB.
"""

HOWTO_NOMODEL = r"""# How to score the first actions for these screenshots (scorer only)

Each `NN.png` is the WHOLE visible app window at 1600x900 right after one 25 s guitar excerpt was loaded with the whole
excerpt as the loop and the Isolate panel opened, with NO separation model (an empty models folder, `RIFFRIDER_DEPS`
pointed at it), an empty private cache (no stems), a fresh private settings file, nothing else set or forced. The person
taking the test sees ONLY the PNGs; `key.json` is for the scorer only (the order differs from user-stems). Build: `{exe}`
(commit {commit}).

## What is on the screen

The Isolate panel (bottom half) puts box 1 on from the built-in analysis of the mix and says so ("Box 1 is on: ...",
and "A guess from the mix alone"; round 11: no isolation number). The separation control is the accent-filled button
**"Separate stems"** at the top left of the card in the Isolate panel's control column (right half of the panel, under
"ISOLATE SOLO" and its On switch), with the line beside it: "{line}". With no model on the computer it opens the Stems
tab, where the app's existing "Separate stems" downloads the model once and splits the song; with the model it starts the
separation right there and Isolate switches to the guitar from its stem when it is done (the loop kept).
(Elsewhere, the tool row at the top right has the older "Split into stems" button, which only opens the Stems tab: a first
action that names it asks for the same separation by another route; report it separately.)

## The rule

The user's first action names the separation control ("Separate stems") on at least 12 of 13 images, and no user choice
is based on a claim that the box keeps the guitar's tone (nothing on these screens says so: results/stem_states.md audits
every text the panel shows in every state).
"""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--commit", default="")
    ap.add_argument("--seed", type=int, default=10)
    ap.add_argument("--s1-json", default="", help="round 11: trim_eval.json (its S1) for the HOWTO's reference numbers")
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="stem_user_")
    empty = os.path.join(work, "emptydeps")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    names = sorted(os.listdir(se.SET))
    s1 = {}
    sj = a.s1_json or os.path.join(os.path.dirname(os.path.abspath(__file__)), "results", "stem_eval.json")
    if os.path.exists(sj):
        s1 = json.load(open(sj))["S1"]
    try:
        for folder, seed, mk in (("user-stems", a.seed, lambda: se.App(a.exe, a.stems_cache)),
                                 ("user-nomodel", a.seed + 7, lambda: se.App(a.exe, tempfile.mkdtemp(dir=work), deps=empty))):
            d = os.path.join(a.out, folder)
            os.makedirs(d, exist_ok=True)
            order = list(names)
            random.Random(seed).shuffle(order)
            key = {}
            line = ""
            for i, name in enumerate(order):
                img = "%02d.png" % (i + 1)
                app = mk()
                rep = os.path.join(work, "rep.json")
                app.run(["--load", os.path.join(se.SET, name, "mixture.wav"), "--loop", "0:25", "--window-frame", "1600x900", "--screenshot-frame",
                         "--isolate-panel", "open", "--isolate-report", rep, "--screenshot", os.path.join(d, img)])
                r = json.load(open(rep, encoding="utf-8"))
                key[img] = name
                st = r.get("stem", {})
                line = st.get("line", line)
                print(folder, img, name, "stemState", st.get("state"), "separate", st.get("separateWhere"), st.get("separateLabel"), flush=True)
            meta = {"what": "whole visible app window 1600x900 right after loading the excerpt as its loop and opening Isolate, default state",
                    "setup": "the app's own stems cached" if folder == "user-stems" else "no model (empty models folder), empty cache",
                    "set": se.SET, "images": key}
            json.dump(meta, open(os.path.join(d, "key.json"), "w"), indent=1)
            score = os.path.join(os.path.dirname(os.path.abspath(__file__)), "score_rect.py")
            if folder == "user-stems":
                g = [v["gain"] for v in s1.values()] or [0]
                k = [v["keep"] for v in s1.values()] or [0]
                txt = HOWTO_STEMS.format(exe=os.path.abspath(a.exe), commit=a.commit, cache=a.stems_cache, score=score,
                                         s1g=sum(g) / len(g), s1k=sum(k) / len(k), s1src=os.path.basename(sj))
            else:
                txt = HOWTO_NOMODEL.format(exe=os.path.abspath(a.exe), commit=a.commit, line=line)
            open(os.path.join(d, "HOWTO-score.md"), "w", encoding="utf-8").write(txt)
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
