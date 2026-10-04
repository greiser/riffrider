"""Level control evidence helper (dev-only, never shipped).

usage:
  level_evidence.py mask <png>               paint over the app logo + name (top bar, x 0..150, y 0..63)
  level_evidence.py strip <png> <out.png>    crop the status strip under the waveform (+ the bottom of the
                                             waveform above it for context) and enlarge it 2x
  level_evidence.py bar <img>                paint over product names / logos in a bar image (by file name)
"""
import os
import sys

from PIL import Image, ImageDraw

# Product names visible in bar images: file name -> boxes (x0, y0, x1, y1) to paint over
BAR_MASKS = {
    # Media Browser rows naming the product ("... Audition 2019", "... Audition CC 2019")
    "waveform_editor_full_ui": [(97, 494, 425, 546)],
}


def mask(path):
    im = Image.open(path).convert("RGB")
    bg = im.getpixel((2, 2))
    ImageDraw.Draw(im).rectangle([0, 0, 149, 63], fill=bg)
    im.save(path)


def strip(path, out):
    # Practice layout (both window sizes): the strip ends 103 px above the window bottom and is
    # 58 px tall; the side panel takes the right 392 px.
    im = Image.open(path).convert("RGB")
    w, h = im.size
    box = (0, h - 200, w - 380, h - 96)
    c = im.crop(box)
    c = c.resize((c.width * 2, c.height * 2), Image.LANCZOS)
    c.save(out)


def bar(path):
    name = os.path.basename(path)
    boxes = [b for k, v in BAR_MASKS.items() if k in name for b in v]
    if not boxes:
        return
    im = Image.open(path).convert("RGB")
    d = ImageDraw.Draw(im)
    for x0, y0, x1, y1 in boxes:
        d.rectangle([x0, y0, x1, y1], fill=im.getpixel((x0 - 2, y0 + 2)))
    im.save(path)


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "mask":
        mask(sys.argv[2])
    elif cmd == "strip":
        strip(sys.argv[2], sys.argv[3])
    elif cmd == "bar":
        bar(sys.argv[2])
    else:
        sys.exit("unknown command " + cmd)
