"""Pixel AUC of the solo map as the player sees it (round 7 iteration 5; dev-only, never shipped).

The amber is measured from a screenshot of the WHOLE app window (--screenshot, the real Isolate panel at its own
size, whatever the map draws over it: the veil and the lit spots of the fresh-load guidance, the numbers, the
caption, grid lines), not from the app's cell values. The map's plot rectangle in the window comes from
--isolate-report (layout.plot, window client pixels = screenshot pixels). Each map cell (one semitone x 0.08 of
stereo position) is the block of plot pixels it covers; its amber is the median over the inner 60 % of the block of
(R - B) / (R + G + B) after taking off the plot's dark ground (10, 12, 16) (a hue measure: the veil darkens a pixel
but keeps its hue). Truth per cell, as in
fit_eval.py's map rows: the TRUE guitar stem louder than the rest there (cells recomputed from the mix independently
of the app, fit_eval.map_cells); cells within 50 dB of the loudest count. ROC AUC of the measured amber.

Usage (per excerpt; the dump and report from the same build and loop):
  python map_pixels.py --track "<excerpt folder>" --shot shot.png --report report.json --dump map.json [--json out.json]
"""
import argparse, json, os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe   # noqa: E402


def cell_amber(img, plot, cols, rows, inner=0.6):
    x0, y0, w, h = plot
    a = np.zeros(rows * cols)
    rgb = img[..., :3].astype(np.float64) - np.array([10.0, 12.0, 16.0])   # the plot's ground (IsolateMapView.cpp buildImage)
    hue = (rgb[..., 0] - rgb[..., 2]) / np.maximum(np.abs(rgb).sum(-1), 3.0)
    for r in range(rows):
        ya, yb = y0 + r * h / rows, y0 + (r + 1) * h / rows
        m = (yb - ya) * (1 - inner) / 2
        ys = slice(int(np.ceil(ya + m)), max(int(np.ceil(ya + m)) + 1, int(np.floor(yb - m))))
        for c in range(cols):
            xa, xb = x0 + c * w / cols, x0 + (c + 1) * w / cols
            mx = (xb - xa) * (1 - inner) / 2
            xs = slice(int(np.ceil(xa + mx)), max(int(np.ceil(xa + mx)) + 1, int(np.floor(xb - mx))))
            a[r * cols + c] = float(np.median(hue[ys, xs]))
    return a


def layout_problems(layout, min_gap=6, near=8, margin=10):
    """Iteration 6: what crowds on the map as laid out in the window (--isolate-report layout): a spot's number over another
    spot's box or number, spot 1's caption over another spot or a number, two boxes closer than min_gap pixels. Iteration 7:
    the caption more than near px from number 1 or another number / box within margin px of being as near as number 1 (it
    would read as that one's), a number about as near another box as its own (within 4 px), the readout's callout over a
    spot's box. Iteration 8: the key hint over anything (the readout, the box, the plot, the caption, a number, a spot) or
    outside the map; the readout over the drawn box, a number or the caption. [] = clear."""
    def inter(a, b):
        if not a or not b:
            return 0
        return max(0, min(a[0] + a[2], b[0] + b[2]) - max(a[0], b[0])) * max(0, min(a[1] + a[3], b[1] + b[3]) - max(a[1], b[1]))

    def gap(a, b):
        return max(b[0] - (a[0] + a[2]), a[0] - (b[0] + b[2]), b[1] - (a[1] + a[3]), a[1] - (b[1] + b[3]))
    B, S, C = layout.get("badges") or [], layout.get("spotBoxes") or [], layout.get("caption")
    out = []
    for i, b in enumerate(B):
        for j, s in enumerate(S):
            if i != j and inter(b, s):
                out.append("number %d over box %d" % (i + 1, j + 1))
            # iteration 7: a number reads as its own box's (another box not about as near)
            if b and s and i != j and i < len(S) and S[i] and max(0, gap(b, s)) < max(0, gap(b, S[i])) + 4:
                out.append("number %d as near box %d as its own" % (i + 1, j + 1))
        for j in range(i + 1, len(B)):
            if inter(b, B[j]):
                out.append("numbers %d and %d" % (i + 1, j + 1))
        if i > 0 and inter(C, b):
            out.append("caption over number %d" % (i + 1))
    # iteration 7: the caption reads as number 1's: it is within near px of number 1 and no other number or box is
    # within margin px of being as near (the verifier found "start here" 6 px from number 2 and 57 px from number 1)
    if C and B and B[0]:
        own = max(0, gap(C, B[0]))
        if own > near:
            out.append("caption %d px from number 1" % own)
        others = [("number %d" % (i + 1), b) for i, b in enumerate(B) if i > 0 and b] + [("box %d" % (j + 1), s) for j, s in enumerate(S) if j > 0 and s]
        for nm, o in others:
            d = max(0, gap(C, o))
            if d < own + margin:
                out.append("caption %d px from %s, %d px from number 1" % (d, nm, own))
    # iteration 7: the live readout's callout covers no spot's box
    R = layout.get("readout")
    for j, s in enumerate(S):
        if R and s and inter(R, s):
            out.append("readout over box %d" % (j + 1))
    # iteration 8: the fine-adjust key hint (an edge selected, the map focused) and the drawn box: the hint shares space with
    # nothing on the map (it lives in the title row, above the plot and its edge tags), the readout covers neither the
    # box, a number nor the caption (the verifier of iteration 7 found the hint painted over the readout's last line)
    H, X, P = layout.get("hint"), layout.get("box"), layout.get("plot")
    if H:
        for nm, o in [("readout", R), ("box", X), ("plot", P), ("caption", C)] + [("number %d" % (i + 1), b) for i, b in enumerate(B)] +                      [("box %d" % (j + 1), s) for j, s in enumerate(S)]:
            if o and inter(H, o):
                out.append("hint over %s" % nm)
        V = layout.get("view")
        if V and (H[0] < V[0] or H[1] < V[1] or H[0] + H[2] > V[0] + V[2] or H[1] + H[3] > V[1] + V[3]):
            out.append("hint outside the map")
    if R:
        if X and inter(R, X):
            out.append("readout over the box")
        for nm, o in [("caption", C)] + [("number %d" % (i + 1), b) for i, b in enumerate(B)]:
            if o and inter(R, o):
                out.append("readout over %s" % nm)
    # round 9: the widening warning's callout (after the gesture) and its buttons: inside the plot (or, with no free place
    # there, the map's title row), over neither the box, a spot, a number, the caption, the hint nor the readout; the buttons
    # inside the callout
    W = layout.get("warn")
    if W:
        for nm, o in [("box", X), ("caption", C), ("hint", H), ("readout", R)] + [("number %d" % (i + 1), b) for i, b in enumerate(B)] + \
                     [("box %d" % (j + 1), s) for j, s in enumerate(S)]:
            if o and inter(W, o):
                out.append("warning over %s" % nm)
        V = layout.get("view")
        in_plot = P and not (W[0] < P[0] or W[1] < P[1] or W[0] + W[2] > P[0] + P[2] or W[1] + W[3] > P[1] + P[3])
        # or, when the plot has no free place, the map's title row: inside the map, above the edge tags (plot top - 19)
        in_title = P and V and W[1] >= V[1] and W[1] + W[3] <= P[1] - 19 and W[0] >= V[0] and W[0] + W[2] <= V[0] + V[2]
        if not (in_plot or in_title):
            out.append("warning outside the plot and the title row")
        for nm in ("stepButton", "keepButton"):
            q = layout.get(nm)
            if not q or inter(W, q) < q[2] * q[3]:
                out.append("warning without its %s inside" % nm)
    for j, s in enumerate(S):
        if j > 0 and inter(C, s):
            out.append("caption over box %d" % (j + 1))
        for k in range(j + 1, len(S)):
            if s and S[k] and gap(s, S[k]) < min_gap:
                out.append("boxes %d and %d %d px apart" % (j + 1, k + 1, gap(s, S[k])))
    return out


def pixel_auc(track, shot, report, dump, work=None, tr=None):
    from PIL import Image
    from sklearn.metrics import roc_auc_score
    import tempfile
    rep = json.load(open(report, encoding="utf-8"))
    mp = json.load(open(dump, encoding="utf-8"))
    plot = rep["layout"]["plot"]
    img = np.asarray(Image.open(shot).convert("RGB"))
    tmp = work or tempfile.mkdtemp(prefix="mappix_")
    tr = tr or fe.Track(track, tmp)
    E, EG, ER = fe.map_cells(tr, mp)
    vis = E > E.max() * 10 ** (-mp["visibleDb"] / 10)
    y = (EG > ER)[vis]
    amb = cell_amber(img, plot, mp["cols"], mp["rows"])[vis]
    cell = np.array(mp["highlight"])[vis]
    out = dict(track=track, plot=plot, auc_pixels=float(roc_auc_score(y, amb)), auc_cells=float(roc_auc_score(y, cell)),
               visible=int(vis.sum()), guitar=int(y.sum()), guiding=rep.get("guiding"),
               layout_problems=layout_problems(rep["layout"]), spots_shown=len(rep["layout"].get("spotBoxes") or []))
    if not work:
        import shutil
        shutil.rmtree(tmp, ignore_errors=True)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--track", required=True)
    ap.add_argument("--shot", required=True)
    ap.add_argument("--report", required=True)
    ap.add_argument("--dump", required=True)
    ap.add_argument("--json", default="")
    a = ap.parse_args()
    r = pixel_auc(a.track, a.shot, a.report, a.dump)
    print(json.dumps(r))
    if a.json:
        json.dump(r, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    main()
