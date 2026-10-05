"""Blind judge evidence for Isolate solo (dev-only).

  judge_evidence.py --ours <dir with our 1600x900 shots> --eval <isolate_eval.json> --out <judge dir> [--ours-side B]

Side A = the bar (the reference app screenshots from bar/the reference app/real, title bar with the app name and
logo cropped off; falls back to its web images if the real folder is missing), side B = ours (logo painted
over). Panel close-ups on both sides. The numeric table labels the two apps the same way (A / B).
"""
import argparse, glob, json, os, shutil
import numpy as np
from PIL import Image, ImageDraw

BAR = r"C:/dev/deps/riffmaster/bar/the reference app"


def crop_bar(src, dst, top=32, bottom=22):
    im = Image.open(src).convert("RGB")
    w, h = im.size
    im.crop((0, top, w, h - bottom)).save(dst)


def blank_logo(src, dst):
    im = Image.open(src).convert("RGB")
    d = ImageDraw.Draw(im)
    bg = im.getpixel((300, 6))
    d.rectangle((0, 0, 160, 63), fill=bg)   # logo + product name in the top bar
    im.save(dst)


def panel_crop(src, dst, box):
    im = Image.open(src).convert("RGB")
    im.crop(box).save(dst)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ours", required=True)
    ap.add_argument("--eval", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--panel-box", default="16,516,1208,800")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for f in glob.glob(os.path.join(a.out, "*")):
        if os.path.isfile(f):
            os.remove(f)
    A = []
    real = os.path.join(BAR, "real")
    if os.path.isdir(real):
        picks = [("badsign-03-playing-isolate-on-default", "isolate switched on at its defaults, 3:52 rock song, guitar-heavy outro (2:36)"),
                 ("badsign-04-playing-isolate-guitar-1x", "isolate set on the guitar (best of a 25-setting search), same passage"),
                 ("badsign-05-playing-isolate-guitar-slowed", "same setting, slowed to 0.82x"),
                 ("harkee-03-playing-isolate-on-default", "25 s eval excerpt (Harkee), isolate on at defaults"),
                 ("harkee-04-playing-isolate-guitar-1x", "same excerpt, isolate set on the guitar (best setting from the true-stem search)")]
        for i, (name, what) in enumerate(picks, 1):
            src = os.path.join(real, name + ".png")
            if os.path.exists(src):
                dst = "A_%02d_window.png" % i
                crop_bar(src, os.path.join(a.out, dst))
                A.append((dst, "full window (title bar cropped): " + what))
                c2 = os.path.join(real, "crop2x-" + name + ".png")
                if os.path.exists(c2):
                    dstc = "A_%02d_panel_closeup.png" % i
                    shutil.copy(c2, os.path.join(a.out, dstc))
                    A.append((dstc, "isolate panel close-up (2x) of A_%02d" % i))
    else:
        for i, src in enumerate(sorted(glob.glob(os.path.join(BAR, "crop2x-*.png"))), 1):
            dst = "A_%02d_web_panel.png" % i
            shutil.copy(src, os.path.join(a.out, dst))
            A.append((dst, "web image close-up of the isolate panel"))

    B = []
    box = tuple(int(v) for v in a.panel_box.split(","))
    for i, src in enumerate(sorted(glob.glob(os.path.join(a.ours, "*.png"))), 1):
        base = os.path.splitext(os.path.basename(src))[0]
        what = base.split("_", 1)[1].replace("-", " ") if "_" in base else base
        dst = "B_%02d_window.png" % i
        blank_logo(src, os.path.join(a.out, dst))
        B.append((dst, "1600x900 window (logo painted over): " + what))
        dstc = "B_%02d_panel_closeup.png" % i
        panel_crop(src, os.path.join(a.out, dstc), box)
        B.append((dstc, "isolate panel close-up (1x) of B_%02d" % i))

    rows = json.load(open(a.eval))
    L = ["Numeric comparison (A = side A's app, B = side B's app; same 13 excerpts, 25 s each, true isolated guitar stems).",
         "GRR gain = guitar-to-rest energy ratio of the output minus the plain mix's, dB (higher = the guitar stands out more).",
         "Retention = guitar energy kept, dB (0 = all of it; A's values are its own offline export, before any make-up gain).",
         "Flutter = mean frame-to-frame jump of the per-bin gain, dB (artifact measure, estimated from the processed mix the same",
         "way for both; 0 = a static EQ; musical noise / warbling grows with it).",
         "A: its best of ~26 settings per track, chosen with the true stems (position, width, separation, filter).",
         "B1: B with its frequency handles only, best of a grid of handle positions per track (true stems), keeping at least",
         "    as much guitar as A kept on that track (comparable retention).",
         "B2: B with its handles plus its optional stereo window, chosen the same way.",
         "B0: B's 'Lead guitar solo' preset as is.  C: fixed 200 Hz - 5 kHz band-pass EQ.  D: oracle frequency x stereo box (ceiling).",
         "",
         "| track | A gain / retention | B2 gain / retention | B1 gain / retention | B0 gain / retention | C | D |",
         "|---|---|---|---|---|---|---|"]
    f = lambda x: "%+.1f / %.1f" % (x["grr_gain"], x["keep"])
    for r in rows:
        L.append("| %s | %s | %s | %s | %s | %+.1f | %+.1f |" % (r["track"], f(r["e"]) if "e" in r else "-", f(r["b2"]), f(r["b"]),
                                                            f(r["a"]), r["c"]["grr_gain"], r["d"]["grr_gain"]))
    def mean(k, q):
        v = [r[k][q] for r in rows if k in r and q in r[k]]
        return np.mean(v) if v else float("nan")
    L.append("| **mean** | %+.1f / %.1f | %+.1f / %.1f | %+.1f / %.1f | %+.1f / %.1f | %+.1f | %+.1f |" % (
        mean("e", "grr_gain"), mean("e", "keep"), mean("b2", "grr_gain"), mean("b2", "keep"), mean("b", "grr_gain"), mean("b", "keep"),
        mean("a", "grr_gain"), mean("a", "keep"), mean("c", "grr_gain"), mean("d", "grr_gain")))
    L += ["", "| | A | B2 | B1 | B0 | C |", "|---|---|---|---|---|---|",
          "| mean flutter (dB) | %.2f | %.2f | %.2f | %.2f | %.2f |" % (mean("e", "flutter"), mean("b2", "flutter"), mean("b", "flutter"),
                                                                       mean("a", "flutter"), mean("c", "flutter")),
          "| mean unexplained-by-a-gain (dB) | %.1f | %.1f | %.1f | %.1f | %.1f |" % (mean("e", "fit_err"), mean("b2", "fit_err"), mean("b", "fit_err"),
                                                                              mean("a", "fit_err"), mean("c", "fit_err")),
          "| tracks where it beats A on GRR gain | - | %d / %d | %d / %d | %d / %d | %d / %d |" % tuple(
              x for k in ("b2", "b", "a", "c") for x in (sum(1 for r in rows if "e" in r and r[k]["grr_gain"] > r["e"]["grr_gain"]), sum(1 for r in rows if "e" in r)))]
    open(os.path.join(a.out, "AB_numeric.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")

    R = ["ISOLATE (keep one part of a song, e.g. a guitar solo, and turn the rest down) - blind comparison, round 5, iteration 1.",
         "App names and logos are cropped or painted over on both sides.", "",
         "Side A: screenshots of one application (driven by UI automation), window client ~1008x680 after cropping the title bar."]
    R += ["  %s  %s" % x for x in A]
    R += ["", "Side B: screenshots of the other application, 1600x900 (same 3:52 rock song, guitar-heavy outro at 2:36, and the same 25 s excerpt)."]
    R += ["  %s  %s" % x for x in B]
    R += ["", "AB_numeric.md  objective scores of both on the same 13 excerpts with true stems (see the file for definitions)."]
    open(os.path.join(a.out, "README.txt"), "w", encoding="utf-8").write("\n".join(R) + "\n")
    print("\n".join(R))


if __name__ == "__main__":
    main()
