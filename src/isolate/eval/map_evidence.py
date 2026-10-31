"""Solo map evidence (round 7, dev-only): blind user-test images and side-by-side judge images.

  python map_evidence.py --exe <riffrider.exe> --user <dir> [--judge <dir>] [--seed 7]

--user <dir>: for each of the 13 guitar-set excerpts, with NO model (an empty private models folder and no
  local checkpoint: a fresh install), the solo map alone (the app's own drawing, --isolate-map-shot, 1600x900)
  right after loading the excerpt with the whole excerpt as the loop and Isolate at full range (20 Hz - 20 kHz,
  the whole stereo width): no fit, no oracle marks, no scores. Files <NN>.png in a shuffled order; the mapping
  image -> excerpt goes to key.json (for the scorer, not for the person taking the test); HOWTO-score.md says
  how to apply and score a rectangle.
--judge <dir>: side B = our 1600x900 window screenshots (the map on a guitar-solo loop, a region being drawn,
  the fine-adjust state with a stereo edge selected); side A = spectral views of a reference audio editor
  (screenshots in the folders given by --ref-dir), cropped to the spectral area (no product names or logos) and
  placed on a 1600x900 canvas. Labels are neutral (A-<n>.png, B-<n>.png).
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
            run(exe, env, ["--load", os.path.join(SET, name, "mixture.wav"), "--no-audio", "--window", "1600x900", "--loop", "0:25",
                           "--isolate", "f=20-20000", "--isolate-map-shot", png, "--isolate-map-shot-size", "1600x900", "--exit-after", "0.1"])
            key["%02d.png" % i] = name
            print("user", png, flush=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    json.dump(dict(images=key, note="the loop is the whole excerpt (0:25); Isolate at full range; no model"),
              open(os.path.join(out, "key.json"), "w", encoding="utf-8"), indent=1)
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(out, "HOWTO-score.md"), "w", encoding="utf-8") as f:
        f.write(HOWTO.replace("{EXE}", os.path.abspath(exe)).replace("{EVAL}", here))


HOWTO = r"""# How to apply and score a rectangle on a solo map

Each image `NN.png` is the solo map of one excerpt (frequency across on a log axis with note and Hz labels,
stereo position down: L at the top, C in the middle, R at the bottom; bright = loud, amber = likely guitar).
Pick the rectangle you would drag around the guitar solo: low Hz, high Hz, and the stereo range from the
top edge (pan left, -1 = fully left) to the bottom edge (pan right, +1 = fully right); C is 0.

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
# hear / render the rectangle (Isolate on, band 1500-2600 Hz, stereo -0.4..0.2):
{EXE} --load "C:\dev\deps\riffrider\media\stemseval\guitar\<excerpt>\mixture.wav" --loop 0:25 `
    --isolate-region=1500-2600@-0.4..0.2 --render-wav out.wav --render-float --exit-after 0.1
# the mask of that rectangle applied to the true stems (what score_rect.py measures), one line per setting:
#   batch.txt:  f=1500-2600,amount=-40,pan=-0.4..0.2 | <dir>\guitar.wav=g_out.wav ; <dir>\rest.wav=r_out.wav
{EXE} --load "...\mixture.wav" --no-audio --isolate-batch batch.txt --exit-after 0.1
```

(`rest.wav` = mixture minus guitar. Set `RIFFRIDER_CACHE` to a private empty folder for scripted runs.)
"""


def judge(exe, out, ref_dirs):
    from PIL import Image
    os.makedirs(out, exist_ok=True)
    tmp = tempfile.mkdtemp(prefix="mapjudge_")
    try:
        env = private_env(tmp)
        solo = os.path.join(SET, "AlbumDB - No More Mr Nice Guy", "mixture.wav")
        shots = [
            ("B-1.png", ["--loop", "0:25", "--isolate", "f=20-20000", "--isolate-map"]),
            ("B-2.png", ["--loop", "0:25", "--isolate-map", "--isolate-map-drag", "300@-0.9>2600@0.5:12"]),
            ("B-3.png", ["--loop", "0:25", "--isolate-map", "--isolate-map-drag", "300@-0.9>2600@0.5:12", "--isolate-map-keys", "right-edge,up,up,shift+up,low,right"]),
        ]
        for name, extra in shots:
            run(exe, env, ["--load", solo, "--no-audio", "--window", "1600x900"] + extra + ["--screenshot", os.path.join(out, name), "--screenshot-delay", "600"])
            print("judge", name, flush=True)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    for i, (rel, box) in enumerate(REF_CROPS, 1):
        src = next((os.path.join(d, rel) for d in ref_dirs if os.path.exists(os.path.join(d, rel))), None)
        if not src:
            raise SystemExit("reference image %s not found in --ref-dir" % rel)
        im = Image.open(src).convert("RGB").crop(box)
        canvas = Image.new("RGB", (1600, 900), (24, 24, 28))
        s = min(1560 / im.width, 860 / im.height)
        im = im.resize((max(1, int(im.width * s)), max(1, int(im.height * s))), Image.LANCZOS)
        canvas.paste(im, ((1600 - im.width) // 2, (900 - im.height) // 2))
        canvas.save(os.path.join(out, "A-%d.png" % i))
        print("judge A-%d.png" % i, flush=True)
    with open(os.path.join(out, "README.md"), "w", encoding="utf-8") as f:
        f.write("# Side by side\n\nTwo ways of showing where sounds sit in a recording, to choose a region by eye. Side A: A-1 .. A-%d "
                "(spectral views with rectangular region selections). Side B: B-1 (a guitar-solo excerpt, whole excerpt as the "
                "loop), B-2 (a region dragged on it), B-3 (the region fine-adjusted with the keys, an edge selected). All 1600x900.\n"
                % len(REF_CROPS))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--user", default="")
    ap.add_argument("--judge", default="")
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--ref-dir", action="append", default=[], help="folder with the reference editor's screenshots (repeatable)")
    a = ap.parse_args()
    a.exe = os.path.abspath(a.exe)
    if a.user:
        user_test(a.exe, a.user, a.seed)
    if a.judge:
        judge(a.exe, a.judge, a.ref_dir)


if __name__ == "__main__":
    main()
