"""Blind evidence helper (dev-only): paint over the app logo and name in a screenshot.

usage: mask_logo.py <png> [top_offset_px] [max_x_px]
The logo + name sit in the top bar's left corner (x 0..150, y 0..64 at 100 % scale); top_offset moves
the box down (menu-bar screenshots), max_x stops it short of an open menu that starts left of 150 px.
"""
import sys

from PIL import Image, ImageDraw

path = sys.argv[1]
top = int(sys.argv[2]) if len(sys.argv) > 2 else 0
max_x = int(sys.argv[3]) if len(sys.argv) > 3 else 150
im = Image.open(path).convert("RGB")
bg = im.getpixel((2, top + 2))   # top bar ground, left of the logo
ImageDraw.Draw(im).rectangle([0, top, max_x - 1, top + 63], fill=bg)
im.save(path)
