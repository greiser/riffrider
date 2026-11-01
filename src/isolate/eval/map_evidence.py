"""Solo map evidence (round 7, dev-only): blind user-test images and side-by-side judge images.

  python map_evidence.py --exe <riffrider.exe> --user <dir> [--judge <dir>] [--seed 7]

--user <dir>: for each of the 13 guitar-set excerpts, with NO model (an empty private models folder and no
  local checkpoint: a fresh install), since iteration 5 a screenshot of the WHOLE app window at 1600x900 right after
  loading the excerpt with the whole excerpt as the loop and the Isolate panel opened, in the default fresh-install
  state: nothing else is set (no range forced, no region, no fit), so the map is as the real panel lays it out, with
  its fresh-load guidance (the lit numbered boxes, spot 1's "start here" caption and the readout line for box 1).
  The screenshot waits for the finished map like a player who looks after a second or two. Files <NN>.png in a
  shuffled order; the mapping image -> excerpt goes to key.json (for the scorer, not for the person taking the
  test); HOWTO-score.md says how to apply and score a rectangle.
--judge <dir> [--ours A|B, default B since iteration 3]: our side = our 1600x900 screenshots of the whole window on a guitar-solo
  loop (iteration 5: the fresh load with its guidance, a box being drawn with the live readout next to it, the box
  fine-adjusted with the keys, and the Bigger map with the box and its readout); the other side = spectral and region
  views of a reference audio editor (screenshots in the folders given by --ref-dir), cropped to the picture (no
  product names or logos) and placed on a 1600x900 canvas. Labels are neutral (A-<n>.png, B-<n>.png).
"""
import argparse, json, os, random, shutil, subprocess, tempfile

SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
# reference spectral views (found in the folders given by --ref-dir): file, crop box (left, top, right,
# bottom) in source pixels: title bars, menus, tool rows and anything carrying a product name cropped away
REF_CROPS = [
    ("helpx-cs-spectral-display-marquee-selection.png", (0, 86, 542, 366)),
    ("techradar-spectral-frequency-display-full-height.png", (1244, 602, 2546, 1484)),
    ("sos-cs55-spectral-editing-timecode-ruler.jpg", (0, 212, 620, 478)),
    ("helpx-cs-spectral-marquee-lasso-brush.png", (0, 0, 421, 126)),
    ("helpx-cs-hud-volume-change.png", (240, 0, 720, 296)),   # a selected time region with its level control
]


def run(exe, env, args, timeout=300):
    p = subprocess.run([exe] + args, capture_output=True, text=True, env=env, timeout=timeout)
    if p.returncode != 0:
        raise RuntimeError("%s -> %d\n%s" % (" ".join(args), p.returncode, p.stderr[-2000:]))
    return p.stderr


def private_env(root):
    env = dict(os.environ)
    os.makedirs(os.path.join(root, "models"), exist_ok=True)
    env["RIFFRIDER_CACHE"] = root
    env["RIFFRIDER_DEPS"] = root          # no local checkpoint either: a fresh install
    env.pop("RIFFRIDER_MODEL_DIR", None)
    return env


def user_test(exe, out, seed):
    os.makedirs(out, exist_ok=True)
    names = sorted(os.listdir(SET))
    order = names[:]
    random.Random(seed).shuffle(order)
    tmp = tempfile.mkdtemp(prefix="mapshots_")
    key = {}
    try:
        env = private_env(tmp)
        for i, name in enumerate(order, 1):
            png = os.path.join(out, "%02d.png" % i)
            run(exe, env, ["--load", os.path.join(SET, name, "mixture.wav"), "--no-audio", "--loop", "0:25", "--isolate-panel", "open",
                           "--window", "1600x900", "--screenshot", png])
            key["%02d.png" % i] = name
            print("user", png, flush=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    json.dump(dict(images=key, note="the loop is the whole excerpt (0:25); the Isolate panel opened in the fresh-install state "
                                    "(nothing else set); whole app window at 1600x900; no model"),
              open(os.path.join(out, "key.json"), "w", encoding="utf-8"), indent=1)
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(out, "HOWTO-score.md"), "w", encoding="utf-8") as f:
        f.write(HOWTO.replace("{EXE}", os.path.abspath(exe)).replace("{EVAL}", here))


HOWTO = r"""# How to apply and score a rectangle on a solo map

Each image `NN.png` is the whole app window (1600x900) right after one 25 s guitar excerpt was loaded with the whole
excerpt as the loop and the Isolate panel opened, as a fresh install shows it (no separation model, nothing else
set). The solo map is the picture in the lower left: frequency across on a log axis (note names, a tick per
semitone, Hz below), stereo position down (L at the top = -1, C in the middle = 0, R at the bottom = +1, ticks every
0.1, dotted lines at -0.5 / +0.5); bright = loud, amber = likely guitar (scaled per map). The numbered boxes (one to
three) are the app's own suggestions (1 = its best guess, labeled "start here"; the line above the map gives box 1's
edges in notes and Hz, its stereo range, its estimated isolation and how much of the guitar it keeps); while no box
is chosen the app lights them and dims the rest of the map a little. The faint dotted outline is the band the
handles hold before any box is chosen.
The person taking the test picks the rectangle they would keep for the guitar solo: low Hz, high Hz, and the stereo
range from the top edge (pan left, -1 = fully left) to the bottom edge (pan right, +1 = fully right); C is 0.

## Score a rectangle (true stems, through the app's own mask)

The excerpt behind each image is in `key.json` (for the scorer only). With the excerpt's folder name:

```powershell
C:\dev\deps\riffrider\evalvenv\Scripts\python.exe {EVAL}\score_rect.py --exe {EXE} `
    --track "<excerpt folder name>" --low 1500 --high 2600 --pan-left -0.4 --pan-right 0.2 --json score.json
```

It prints `grr_gain_db` (guitar-to-rest of the output minus that of the plain mix: higher = more isolation),
`retention_db` (guitar energy kept, 0 = all) and `sisdr_db` (the processed mix against the true guitar).
`--pan-left -1 --pan-right 1` is the whole stereo width (a plain band). The rest is turned down 40 dB.

## The same in the app directly

```powershell
# a numbered spot instead (as clicking its number on the map does): --isolate-spot 1   (1, 2 or 3)
# hear / render the rectangle (Isolate on, band 1500-2600 Hz, stereo -0.4..0.2):
{EXE} --load "C:\dev\deps\riffrider\media\stemseval\guitar\<excerpt>\mixture.wav" --loop 0:25 `
    --isolate-region=1500-2600@-0.4..0.2 --render-wav out.wav --render-float --exit-after 0.1
# the mask of that rectangle applied to the true stems (what score_rect.py measures), one line per setting:
#   batch.txt:  f=1500-2600,amount=-40,pan=-0.4..0.2 | <dir>\guitar.wav=g_out.wav ; <dir>\rest.wav=r_out.wav
{EXE} --load "...\mixture.wav" --no-audio --isolate-batch batch.txt --exit-after 0.1
```

(`rest.wav` = mixture minus guitar. Set `RIFFRIDER_CACHE` to a private empty folder for scripted runs.)
"""


def judge(exe, out, ref_dirs, ours="B"):
    from PIL import Image
    os.makedirs(out, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="mapjudge_")
    try:
        env = private_env(tmp)
        solo = os.path.join(SET, "AlbumDB - Take On The Seas", "mixture.wav")
        base = ["--load", solo, "--no-audio", "--window", "1600x900", "--loop", "0:25", "--isolate-panel", "open"]
        # iteration 6: a box drawn a little wider than the lit spot 1 (from the map's own spots), like a player who follows it
        dump = os.path.join(tmp, "map.json")
        run(exe, env, ["--load", solo, "--no-audio", "--loop", "0:25", "--isolate-map-dump", dump, "--exit-after", "0.1"])
        sp = json.load(open(dump, encoding="utf-8"))["spots"][0]
        pl, ph = max(-1.0, sp["panLo"] - 0.06), min(1.0, sp["panHi"] + 0.06)
        drag = ["--isolate-map-drag", "%.1f@%.3f>%.1f@%.3f:12" % (sp["lowHz"] / 1.04, pl, sp["highHz"] * 1.04, ph)]
        keys = ["--isolate-map-keys", "right-edge,down,shift+up,high,right,shift+left"]
        shots = [
            ("%s-1.png" % ours, [], "screenshot"),                                                      # fresh load: the guidance
            ("%s-2.png" % ours, drag + ["--isolate-map-readout", "on"], "screenshot"),                  # a box being drawn, its live readout
            ("%s-3.png" % ours, drag + keys + ["--isolate-map-readout", "on"], "screenshot"),           # fine-adjust with the keys
            ("%s-4.png" % ours, ["--isolate-map-big", "on"] + drag + ["--isolate-map-readout", "on"], "screenshot"),   # Bigger map
        ]
        for name, extra, kind in shots:
            if kind == "screenshot":
                run(exe, env, base + extra + ["--screenshot", os.path.join(out, name), "--screenshot-delay", "600"])
            else:
                run(exe, env, base + extra + ["--isolate-map-shot", os.path.join(out, name), "--isolate-map-shot-size", "1600x900", "--exit-after", "0.1"])
            print("judge", name, flush=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    other = "A" if ours == "B" else "B"
    for i, (rel, box) in enumerate(REF_CROPS, 1):
        src = next((os.path.join(d, rel) for d in ref_dirs if os.path.exists(os.path.join(d, rel))), None)
        if not src:
            raise SystemExit("reference image %s not found in --ref-dir" % rel)
        im = Image.open(src).convert("RGB")
        im = im.crop(box) if box else im
        canvas = Image.new("RGB", (1600, 900), (24, 24, 28))
        s = min(1560 / im.width, 860 / im.height)
        im = im.resize((max(1, int(im.width * s)), max(1, int(im.height * s))), Image.LANCZOS)
        canvas.paste(im, ((1600 - im.width) // 2, (900 - im.height) // 2))
        canvas.save(os.path.join(out, "%s-%d.png" % (other, i)))
        print("judge %s-%d.png" % (other, i), flush=True)
    with open(os.path.join(out, "README.md"), "w", encoding="utf-8") as f:
        f.write("# Side by side\n\nTwo ways of showing where the sounds of a recording sit, to choose a region to keep by eye.\n\n"
                "Side {o}: all 1600x900 screenshots of the whole window, one guitar-solo excerpt with the whole 25 s excerpt as the loop, no separation model.\n"
                "- {o}-1: right after loading, the panel opened: the suggested boxes lit, box 1's notes and estimate.\n"
                "- {o}-2: a box being drawn on the map, with the live readout next to it (isolation, how much of the guitar it keeps).\n"
                "- {o}-3: that box fine-adjusted with the keys (an edge selected, the key hint shown), the readout updated.\n"
                "- {o}-4: the same box with the bigger map (the map takes the waveform's room and the panel's width).\n\n"
                "Side {t}: {t}-1 .. {t}-{n}, spectral and region views with selections, cropped to the picture and placed on a 1600x900 canvas.\n"
                .format(o=ours, t=other, n=len(REF_CROPS)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--user", default="")
    ap.add_argument("--judge", default="")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--ours", default="B", choices=["A", "B"], help="the side our images go on (judge set)")
    ap.add_argument("--ref-dir", action="append", default=[], help="folder with the reference editor's screenshots (repeatable)")
    a = ap.parse_args()
    a.exe = os.path.abspath(a.exe)
    if a.user:
        user_test(a.exe, a.user, a.seed)
    if a.judge:
        judge(a.exe, a.judge, a.ref_dir, a.ours)


if __name__ == "__main__":
    main()
