"""Level control evidence helper (dev-only, never shipped).

usage:
  level_evidence.py mask <png>               paint over the app logo + name (top bar, x 0..150, y 0..63)
  level_evidence.py strip <png> <out.png>    crop the status strip under the waveform (+ the bottom of the
                                             waveform above it for context) and enlarge it 2x
"""
import sys

from PIL import Image, ImageDraw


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


if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "mask":
        mask(sys.argv[2])
    elif cmd == "strip":
        strip(sys.argv[2], sys.argv[3])
    else:
        sys.exit("unknown command " + cmd)
