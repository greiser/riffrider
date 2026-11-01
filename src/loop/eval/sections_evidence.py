"""Blind visual evidence for the song sections (dev-only, never shipped).

Per song: the human annotation on top and two candidate rows below, neutrally named A and B, drawn
with the same palette and style (labels rewritten as letters in order of appearance in every row, so
label wording does not tell the rows apart). --ours-side says which of A / B is ours (the other is the
reference segmenter given by --ref). Also crops the loop lane out of the app's 1600x900 screenshot (app_<id>.png, made by the app)
and writes a neutral table (A, B; the annotation as reference).

usage: python -I sections_evidence.py --media <media/sections> --eval <sections_eval out dir>
       --ours s --ref r-ai1 --ids 1023,1238,... --out <evidence dir>
"""
import argparse
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sections_eval as SE  # noqa: E402

PALETTE = ["#4C78A8", "#F58518", "#54A24B", "#E45756", "#72B7B2", "#EECA3B", "#B279A2", "#FF9DA6", "#9D755D", "#BAB0AC"]


def letters(labels):
    m = {}
    out = []
    for l in labels:
        if l not in m:
            m[l] = len(m)
        out.append(m[l])
    return out


def draw(path, title, rows, end):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig, ax = plt.subplots(figsize=(16, 3.6), dpi=100)
    names = [r[0] for r in rows]
    for k, (name, secs) in enumerate(rows):
        y = len(rows) - 1 - k
        ids = letters([l for _, _, l in secs])
        for (a, b, _), q in zip(secs, ids):
            ax.add_patch(plt.Rectangle((a, y + 0.1), b - a, 0.8, facecolor=PALETTE[q % len(PALETTE)], edgecolor="white", linewidth=1.2))
            if b - a > end / 60:
                ax.text((a + b) / 2, y + 0.5, chr(65 + q % 26), ha="center", va="center", fontsize=9, color="white", weight="bold")
    ax.set_xlim(0, end)
    ax.set_ylim(0, len(rows))
    ax.set_yticks([len(rows) - 1 - k + 0.5 for k in range(len(rows))])
    ax.set_yticklabels(names, fontsize=12)
    ax.set_xlabel("time (s)")
    ax.set_title(title, fontsize=12)
    for s in ("top", "right"):
        ax.spines[s].set_visible(False)
    fig.tight_layout()
    fig.savefig(path)
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--media", required=True)
    ap.add_argument("--eval", required=True, nargs="+", help="sections_eval out dirs (est/<row>/<id>.json are read)")
    ap.add_argument("--ours", default="s")
    ap.add_argument("--ref", required=True)
    ap.add_argument("--ids", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--ours-side", default="B", choices=("A", "B"))
    ap.add_argument("--lane-crop", default="0,118,1600,168", help="x0,y0,x1,y1 of the loop lane in the 1600x900 shot")
    a = ap.parse_args()
    sal = os.path.join(a.media, "salami-data", "salami-data-public-master")
    os.makedirs(a.out, exist_ok=True)

    def est(row, sid):
        for d in a.eval:
            f = os.path.join(d, "est", row, sid + ".json")
            if os.path.exists(f):
                return json.load(open(f))["sections"]
        raise FileNotFoundError(row + " " + sid)

    table = ["# Song sections: blind comparison", "",
             "Ground truth: human annotation (SALAMI, first annotator, large-scale level). A and B are two automatic "
             "segmenters. Boundary F at 0.5 s and 3 s (song start and end not counted), pairwise label F, NCE F; higher is better.", "",
             "| song | A F@0.5s | B F@0.5s | A F@3s | B F@3s | A pairwise F | B pairwise F | A NCE F | B NCE F | sections GT / A / B |",
             "|---|---|---|---|---|---|---|---|---|---|"]
    tot = {"A": [], "B": []}
    for k, sid in enumerate(a.ids.split(",")):
        gt_iv, gt_lab, end = SE.gt_upper(sal, sid)
        gt = [(float(x), float(y), l) for (x, y), l in zip(gt_iv, gt_lab)]
        A, B = (est(a.ours, sid), est(a.ref, sid)) if a.ours_side == "A" else (est(a.ref, sid), est(a.ours, sid))
        draw(os.path.join(a.out, "song%d_%s.png" % (k + 1, sid)), "Song %d" % (k + 1), [("ground truth", gt), ("A", A), ("B", B)], end)
        sa = SE.score(gt_iv, gt_lab, end, A, [])
        sb = SE.score(gt_iv, gt_lab, end, B, [])
        tot["A"].append(sa)
        tot["B"].append(sb)
        table.append("| %d (%s) | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %d / %d / %d |" % (
            k + 1, sid, sa["F05"], sb["F05"], sa["F3"], sb["F3"], sa["PF"], sb["PF"], sa["NCE"], sb["NCE"], len(gt), len(A), len(B)))
        shot = os.path.join(a.out, "app_%s.png" % sid)
        if os.path.exists(shot):
            from PIL import Image
            im = Image.open(shot)
            im.crop(tuple(int(v) for v in a.lane_crop.split(","))).save(os.path.join(a.out, "app_%s_lane.png" % sid))
    m = {r: {key: np.mean([x[key] for x in v]) for key in ("F05", "F3", "PF", "NCE")} for r, v in tot.items()}
    table.append("| mean | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | %.2f | |" % (
        m["A"]["F05"], m["B"]["F05"], m["A"]["F3"], m["B"]["F3"], m["A"]["PF"], m["B"]["PF"], m["A"]["NCE"], m["B"]["NCE"]))
    open(os.path.join(a.out, "table.md"), "w", encoding="utf-8").write("\n".join(table) + "\n")
    print("\n".join(table))


if __name__ == "__main__":
    main()
