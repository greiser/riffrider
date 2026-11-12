"""Blind comparison images for round 8 (dev-only): our whole-window screenshots (side A) next to the reference
images (side B), cropped so neither side can be identified: the title bar (window caption with the product name)
is cut off both sides, our logo and name in the top bar are painted over, and on the reference side menu items
naming the maker's other products are painted over. Files are named neutrally; README.md only says what each
pair shows.

usage: python judge_pairs.py --ours <dir with state-*.png> --ref <reference image dir> --out <judge dir>
"""
import argparse
import os

from PIL import Image, ImageDraw

PAIRS = [
    # (reference image, our image, what the pair shows)
    ("01_files_panel_six_songs_one_selected_waveform.png", "state-1-list.png",
     "A list of six songs at the left, one of them the current song, its waveform in the main area."),
    ("02_switched_by_files_panel_double_click_diva.png", "state-2-switched.png",
     "Right after switching to another song from the list: the new song's waveform, the list showing it as current."),
    ("05_file_menu_recent_files_list_no_clear_item.png", "state-3-open-recent.png",
     "The File menu with the recently opened files."),
    ("08d_workspace_reset_all_panels_back.png", "state-4-fresh-default.png",
     "The default window layout with one or more songs open."),
    ("08b_files_panel_brought_back_waveform_wide.png", "state-5-right-column-open.png",
     "A side panel opened on request next to the waveform."),
]
TITLE_BAR = 31   # both windows: the caption above the menu bar


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--ours", required=True)
    ap.add_argument("--ref", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    lines = ["# Pairs", ""]
    for n, (ref, ours, what) in enumerate(PAIRS, 1):
        ra = Image.open(os.path.join(a.ref, ref)).convert("RGB")
        ra = ra.crop((0, TITLE_BAR, ra.width, ra.height))
        if ref.startswith("05_"):
            # a grayed menu item that names another product of the same maker
            d = ImageDraw.Draw(ra)
            d.rectangle((40, 218 - TITLE_BAR, 200, 236 - TITLE_BAR), fill=ra.getpixel((30, 228 - TITLE_BAR)))
        rb = Image.open(os.path.join(a.ours, ours)).convert("RGB")
        rb = rb.crop((0, TITLE_BAR, rb.width, rb.height))
        d = ImageDraw.Draw(rb)
        # our logo + name at the left of the top bar (menu bar 20 px, then the 64 px top bar)
        d.rectangle((8, 20 + 6, 140, 20 + 58), fill=rb.getpixel((4, 20 + 32)))
        rb.save(os.path.join(a.out, f"A-{n}.png"))   # ours
        ra.save(os.path.join(a.out, f"B-{n}.png"))   # the reference
        lines.append(f"- A-{n}.png / B-{n}.png: {what}")
    lines.append("")
    with open(os.path.join(a.out, "README.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(lines))
    print("wrote", len(PAIRS), "pairs to", a.out)


if __name__ == "__main__":
    main()
