"""Round 12 ("iso-refine"), dev-only: the text contrast of a screen capture of the separation's progress control (WCAG 2
relative luminance). The background colors are the two most common colors (the bar's fill and its track); the text color is
the brightest color that covers at least 0.3 % of the pixels (the glyph cores; antialiased edges are mixtures). Prints the
contrast of the text against each background and the smaller one.

  python -I contrast_check.py <control.png> [--json out.json]
"""
import json, sys
import numpy as np
from PIL import Image


def lum(c):
    c = np.asarray(c, float) / 255.0
    c = np.where(c <= 0.03928, c / 12.92, ((c + 0.055) / 1.055) ** 2.4)
    return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]


def main():
    img = np.asarray(Image.open(sys.argv[1]).convert("RGB"))
    h, w, _ = img.shape
    inner = img[3:h - 3, 3:w - 3].reshape(-1, 3)
    cols, counts = np.unique(inner, axis=0, return_counts=True)
    order = np.argsort(-counts)
    bgs = [tuple(int(v) for v in cols[i]) for i in order[:2]]
    lums = np.array([lum(c) for c in cols])
    ok = counts >= 0.003 * len(inner)
    text = tuple(int(v) for v in cols[np.where(ok)[0][np.argmax(lums[ok])]])
    ratios = {str(b): float((max(lum(text), lum(b)) + 0.05) / (min(lum(text), lum(b)) + 0.05)) for b in bgs}
    out = {"image": sys.argv[1], "text": text, "backgrounds": bgs, "contrast": ratios, "min": float(min(ratios.values())), "pass45": bool(min(ratios.values()) >= 4.5)}
    print(json.dumps(out, indent=1))
    if "--json" in sys.argv:
        json.dump(out, open(sys.argv[sys.argv.index("--json") + 1], "w"), indent=1)


if __name__ == "__main__":
    main()
