"""Round 10 iteration 2 ("iso-stem"): narrowing the guitar from its stem to the (p6) box never loses isolation (dev-only).

The i1 verifier found the stem state narrowed to the (p6) box (results/fit_eval.json: the oracle box that keeps -6 dB of
the guitar from the mix) losing up to 1.73 dB of guitar-over-rest against the stem-only state (Diva 1.73, Let The Light In
1.03, Extraordinary 0.64; bar 0.5). Here, with the TRUE stems through the static model (stem_static.py), the loss for the
in-box share S, S^2, S^3 and a Wiener-like share S^2 / (S^2 + (1 - S)^2), each with and without the null steering of a window
that leaves out one hard side. IsolateFilter.h takes S^2 with the steering (kStemNarrowPow, kNullPanMax).

Usage (STEM_WORK holds cache/ with the app's stems of the 13 excerpts): evalvenv\\Scripts\\python.exe -I stem_narrow_study.py
"""
import os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se       # noqa: E402
import stem_parts_study as sp  # noqa: E402
import stem_static as st     # noqa: E402

W = os.environ.get("STEM_WORK", ".")


def p6_boxes():
    import json
    fit = {r["track"]: r for r in json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "results", "fit_eval.json"), encoding="utf-8"))}
    out = {}
    for name, r in fit.items():
        spec = r["p6"]["spec"]   # f=LO-HI,amount=-40[,pan=A..B]
        f = spec.split("f=")[1].split(",")[0]
        lo, hi = (float(v) for v in f.split("-"))
        pl, ph = -1.0, 1.0
        if "pan=" in spec:
            a, b = spec.split("pan=")[1].split("..")
            pl, ph = float(a), float(b)
        out[name] = (lo, hi, pl, ph)
    return out


def main():
    stems = st.stems_in(os.path.join(W, "cache"))
    boxes = p6_boxes()
    worst = {}
    for name in sorted(os.listdir(se.SET)):
        d = os.path.join(se.SET, name)
        mix = os.path.join(d, "mixture.wav")
        g, m = se.read(os.path.join(d, "guitar.wav")), se.read(mix)
        n = min(len(g), len(m))
        it = st.Item(mix, st.stem_for(stems, mix), {"g": g[:n], "r": m[:n] - g[:n]}, "g")
        base = it.score(it.S)
        lo, hi, pl, ph = boxes[name]
        BW = sp.band_w(it.f, lo, hi)[None, :] * st.pan_w(it.pan3, pl, ph)
        r = np.clip(it.S, 1e-9, 1 - 1e-9)
        null = 1 if (pl <= -1 and ph < 0.9) else (-1 if (ph >= 1 and pl > -0.9) else None)
        res = []
        for mn, Mk in (("S", it.S), ("S^2", it.S ** 2), ("S^3", it.S ** 3), ("W2", r ** 2 / (r ** 2 + (1 - r) ** 2))):
            for steer in ((False, True) if null else (False,)):
                gg, kk = it.score(BW * Mk, null if steer else None, 0.5 * (pl + ph))
                key = mn + (" + steer" if steer else "")
                res.append("%s loss %.2f (kept %.2f)" % (key, base[0] - gg, kk))
                if steer or not null:
                    worst[key.replace(" + steer", "")] = max(worst.get(key.replace(" + steer", ""), -99), base[0] - gg)
        print("%-34s %s" % (name[:34], " | ".join(res)), flush=True)
    print("largest loss (with the steering where the box leaves out one hard side):", {k: round(v, 2) for k, v in worst.items()})


if __name__ == "__main__":
    main()
