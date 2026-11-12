"""Blind comparison images for round 8 focus mode (dev-only): our whole-window screenshots (side A, from
focus_check.py --shots; iteration 2: ours are A, the reference images B), cropped so neither side can be identified: the title bar (the
window caption with the product name and icon) is cut off both sides and our logo and name in the top bar are
painted over. Files are named neutrally; README.md only says what each pair shows.

usage: python focus_pairs.py --ours <focus_check shots dir> --ref <reference image dir> --out <judge dir>
"""
import argparse
import os

from PIL import Image, ImageDraw

PAIRS = [
    # (reference image, our image, what the pair shows)
    ("01_files_panel_six_songs_one_selected_waveform.png", "normal-1600x900.png",
     "The normal window layout: a list of the open songs at the left, the current song's waveform and the other panels."),
    ("07_all_secondary_panels_hidden_waveform_full_window.png", "focus-1600x900.png",
     "The layout with the secondary panels put away, so the waveform gets the most room."),
    ("08b_files_panel_brought_back_waveform_wide.png", "focus-songs-1600x900.png",
     "From that layout, only the song list brought back next to the waveform."),
    ("08d_workspace_reset_all_panels_back.png", "after-focus-1600x900.png",
     "Right after bringing the full layout back."),
]
TITLE_BAR = 31   # both windows: the caption above the menu bar


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ours", required=True)
    ap.add_argument("--ref", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    lines = ["# Pairs", "",
             "Each pair shows the same situation in two applications, A and B, as whole-window screenshots at 1600x900 "
             "(window caption removed), several songs open.", ""]
    for n, (ref, ours, what) in enumerate(PAIRS, 1):
        ra = Image.open(os.path.join(a.ref, ref)).convert("RGB")
        ra = ra.crop((0, TITLE_BAR, ra.width, ra.height))
        rb = Image.open(os.path.join(a.ours, ours)).convert("RGB")
        rb = rb.crop((0, TITLE_BAR, rb.width, rb.height))
        d = ImageDraw.Draw(rb)
        # our logo + name at the left of the top bar (menu bar 20 px, then the 64 px top bar)
        d.rectangle((8, 20 + 6, 140, 20 + 58), fill=rb.getpixel((4, 20 + 32)))
        rb.save(os.path.join(a.out, f"A-{n}.png"))   # ours
        ra.save(os.path.join(a.out, f"B-{n}.png"))   # the reference
        lines.append(f"- `A-{n}.png` / `B-{n}.png`: {what}")
    lines.append("")
    with open(os.path.join(a.out, "README.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("wrote", len(PAIRS), "pairs to", a.out)


if __name__ == "__main__":
    main()
