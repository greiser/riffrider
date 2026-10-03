"""Blind A/B evidence for the stems-export judge (dev-only, never shipped).

python judge_evidence.py <export-evidence dir> <out dir> <round>

Ours on A when the round is even, on B when it is odd. Branding is cropped: the logo and app name in the top bar of our
screenshots, the logo sidebar of the Moises desktop image. Each image gets an "A" / "B" tag burned in.
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

ev, out, rnd = sys.argv[1], sys.argv[2], int(sys.argv[3])
bar = r"C:\dev\deps\riffmaster\bar\moises-export"
os.makedirs(out, exist_ok=True)
ours_label, theirs_label = ("A", "B") if rnd % 2 == 0 else ("B", "A")


def tag(img, label):
    img = img.convert("RGB")
    d = ImageDraw.Draw(img)
    try:
        f = ImageFont.truetype("arialbd.ttf", max(28, img.width // 40))
    except OSError:
        f = ImageFont.load_default()
    pad = 10
    box = d.textbbox((0, 0), label, font=f)
    w, h = box[2] - box[0], box[3] - box[1]
    d.rectangle([8, 8, 8 + w + 2 * pad, 8 + h + 2 * pad], fill=(255, 255, 255))
    d.text((8 + pad - box[0], 8 + pad - box[1]), label, fill=(0, 0, 0), font=f)
    return img


def ours(name, dst):
    im = Image.open(os.path.join(ev, name))
    im = im.convert("RGB")
    ImageDraw.Draw(im).rectangle([0, 0, 160, 63], fill=(17, 19, 24))   # logo + app name in the top bar
    tag(im, ours_label).save(os.path.join(out, f"{ours_label}-{dst}.png"))


def theirs(name, dst, crop=None):
    im = Image.open(os.path.join(bar, name))
    if crop:
        im = im.crop(crop(im))
    tag(im, theirs_label).save(os.path.join(out, f"{theirs_label}-{dst}.png"))


ours("export-dialog.png", "1-export")
ours("export-dialog-clip.png", "2-export-options")
ours("export-dialog-done.png", "3-export-finished")
ours("stems-tab.png", "4-stems")
theirs("help-desktop-export-popover-format-stems-mix-annotated.png", "1-export", lambda im: (130, 0, im.width, im.height))
theirs("help-ipad-export-separated-or-mix.png", "2-export-options")
theirs("help-mobile-export-save-or-share.jpg", "3-export-finished")
theirs("help-desktop-export-popover-format-stems-mix-annotated.png", "4-stems", lambda im: (130, 120, int(im.width * 0.75), int(im.height * 0.56)))
with open(os.path.join(out, "README.txt"), "w", encoding="utf-8") as f:
    f.write("Stem export, blind comparison. Two products, labeled A and B.\n"
            "1 = the export screen, 2 = export options, 3 = after / saving, 4 = the stems view behind it.\n"
            "Task: pick stems, export each as its own file and/or the combined mix of the chosen stems, choose a format.\n")
print(f"ours = {ours_label}; wrote {len(os.listdir(out))} files to {out}")
