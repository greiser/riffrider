"""Blind evidence helper (dev-only, never shipped): crop a bar image or blank our logo.

usage:
  judge_crop.py crop <src> <dst> <x0> <y0> <x1> <y1>     # keep only the box (drops product names / logos)
  judge_crop.py ours <src> <dst> [top_offset_px]          # paint over our logo + name (top bar, x 0..150)
"""
import sys

from PIL import Image, ImageDraw

mode, src, dst = sys.argv[1], sys.argv[2], sys.argv[3]
im = Image.open(src).convert("RGB")
if mode == "crop":
    x0, y0, x1, y1 = (int(v) for v in sys.argv[4:8])
    im = im.crop((x0, y0, min(x1, im.width), min(y1, im.height)))
else:
    top = int(sys.argv[4]) if len(sys.argv) > 4 else 0
    bg = im.getpixel((2, top + 2))
    ImageDraw.Draw(im).rectangle([0, top, 149, top + 63], fill=bg)
im.save(dst)
