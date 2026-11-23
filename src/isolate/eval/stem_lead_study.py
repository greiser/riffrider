"""Round 10 iteration 2 ("iso-stem"): spot 1 of the stem view as the likely LEAD of two guitars (dev-only).

The i1 verifier found spot 1 (the stem's part with the most power) taking in both guitars of the two-guitar mixes
(two_guitar_mixes.py): lead over (rhythm + rest) +2.7 / +0.3 / +1.3 dB over the stem-only state on the three "apart" mixes,
bar +6. This study, with the TRUE parts through the static model of the filter (stem_static.py):

  1. the ceiling: the best box of a grid on each apart mix, keeping >= -6 dB of the lead, for the in-box share S, S^2, S^3
     and the null steering on / off (what any rule for spot 1 can reach with the filter's tools);
  2. the rule (SoloMap.cpp FindLeadSplit, written here the same way) over its knobs: the edge margin, the band candidates,
     the keep floor, the in-box power; the worst margin over the three apart mixes picks them.

Nothing in the rule reads a true part: only the app's stem-view map (--isolate-map-dump with the stems cached).

Usage (STEM_WORK holds cache/ with the app's stems, twoguitar/ from two_guitar_mixes.py, parts/ with the map dumps):
  evalvenv\\Scripts\\python.exe -I stem_lead_study.py [ceiling|rule]
"""
import itertools, json, os, sys
import numpy as np
from scipy.ndimage import gaussian_filter1d

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se       # noqa: E402
import stem_static as st     # noqa: E402

W = os.environ.get("STEM_WORK", ".")
APART = ["A1-stereo-left", "A2-stereo-right", "A3-register"]


def load_map(name):
    mp = json.load(open(os.path.join(W, "parts", "map_%s.json" % "".join(ch if ch.isalnum() else "_" for ch in name))))
    R, C = mp["rows"], mp["cols"]
    E = np.array(mp["energy"]).reshape(R, C)
    mp["E"] = np.where(10 * np.log10(np.maximum(E, 1e-30)) >= mp["maxDb"] - 50, E, 0)
    Q, B = mp["spotQ"], mp["spotBins"]
    mp["G"] = np.array(mp["spotG"]).reshape(Q, B + 1)
    mp["Rr"] = np.array(mp["spotR"]).reshape(Q, B + 1)
    return mp


def est(mp, lo, hi, pl, ph):
    Q, B = mp["spotQ"], mp["spotBins"]
    b0, b1 = int(np.clip(round(lo / (44100 / 2048)), 1, B)), int(np.clip(round(hi / (44100 / 2048)), 1, B))
    q0, q1 = int(np.clip(round((pl + 1) / 2 * Q), 0, Q)), int(np.clip(round((ph + 1) / 2 * Q), 0, Q))
    return (mp["G"][q0:q1, b1] - mp["G"][q0:q1, b0]).sum(), (mp["Rr"][q0:q1, b1] - mp["Rr"][q0:q1, b0]).sum()


def lead_rule(mp, margin=0.88, keep_floor=-3.0, los=(20, 150, 200, 300, 400, 500), his=(20000, 5000)):
    """FindLeadSplit (SoloMap.cpp): (lo, hi, panLo, panHi) of spot 1 and why, or None."""
    E = mp["E"]
    R, C = E.shape
    tot, p = E.sum(), E.sum(1)
    eL, aL, eR, aR = p[0] + p[1], p[2] + p[3], p[R - 1] + p[R - 2], p[R - 3] + p[R - 4]
    edge = -1 if (eL >= 0.03 * tot and eL >= 1.3 * aL and eL >= eR) else (1 if (eR >= 0.03 * tot and eR >= 1.3 * aR) else 0)
    if edge:
        pl, ph = (-margin, 1.0) if edge < 0 else (-1.0, margin)
        gw, _ = est(mp, 20, 20000, pl, ph)
        best = None
        for lo in los:
            for hi in his:
                g, r = est(mp, lo, hi, pl, ph)
                if g > 0 and r > 0 and 10 * np.log10(g / gw) >= keep_floor and (best is None or 10 * np.log10(g / r) > best[0]):
                    best = (10 * np.log10(g / r), lo, hi)
        lo, hi = (best[1], best[2]) if best else (20, 20000)
        return (lo, hi, pl, ph), "edge %s" % ("L" if edge < 0 else "R")
    fd = 10 * np.log10(np.maximum(gaussian_filter1d(E.sum(0), 3.0), 1e-30))
    pk = [c for c in range(1, C - 1) if fd[c] >= fd[c - 1] and fd[c] >= fd[c + 1] and fd[c] > fd.max() - 12]
    best = None
    for i in range(len(pk)):
        for j in range(i + 1, len(pk)):
            a, b = pk[i], pk[j]
            if b - a < 12:
                continue
            v = a + int(np.argmin(fd[a:b + 1]))
            depth = min(fd[a], fd[b]) - fd[v]
            if depth >= 3.0 and (best is None or depth > best[0]):
                best = (depth, v)
    if best:
        lo = mp["loHz"] * (mp["hiHz"] / mp["loHz"]) ** (best[1] / C)
        return (lo, 20000, -1.0, 1.0), "register %.1f dB" % best[0]
    return None, "none"


def items(names):
    stems = st.stems_in(os.path.join(W, "cache"))
    out = []
    for rid in names:
        d = os.path.join(W, "twoguitar", rid)
        mix = os.path.join(d, "mixture.wav")
        truth = {k: se.read(os.path.join(d, k + ".wav")) for k in ("lead", "rhythm", "rest")}
        it = st.Item(mix, st.stem_for(stems, mix), truth, "lead")
        out.append((rid, it, it.score(it.S)))
        print("loaded", rid, "stem only %+.2f / %.2f" % out[-1][2], flush=True)
    return out


def ceiling():
    for rid, it, base in items(APART):
        best = {}
        for pl, ph in ((-1, 1), (-1, 0.6), (-0.6, 1), (-1, 0.8), (-0.8, 1), (-0.4, 0.4)):
            for lo in (20, 200, 300, 500, 800, 1000):
                for hi in (20000, 5000, 3000):
                    for pw in (1, 2, 3):
                        for steer in (False, True):
                            g, k = it.score_box((lo, hi, pl, ph), pw, steer)
                            key = ("S^%d" % pw, "steer" if steer else "-")
                            if k >= -6 and g - base[0] > best.get(key, (-99,))[0]:
                                best[key] = (round(g - base[0], 2), round(k, 2), pl, ph, lo, hi)
        print(rid)
        for key, v in sorted(best.items(), key=lambda x: -x[1][0]):
            print("   ", key, v, flush=True)


def rule():
    data = [(rid, it, base, load_map(rid)) for rid, it, base in items(APART)]
    rows = []
    for margin, keep_floor, pw in itertools.product((0.5, 0.6, 0.7, 0.8, 0.85, 0.88), (-2, -3, -4), (1.5, 1.7, 2, 3)):
        r = []
        for rid, it, base, mp in data:
            box, why = lead_rule(mp, margin, keep_floor)
            g, k = it.score_box(box, pw) if box else base
            r.append((rid, why, box, g - base[0], k))
        worst = min(min(g - 6, (k + 6) * 2) for _, _, _, g, k in r)
        rows.append((worst, margin, keep_floor, pw, r))
    rows.sort(key=lambda x: -x[0])
    for worst, margin, keep_floor, pw, r in rows[:20]:
        print("worst margin %+.2f  edge margin %.2f keep floor %d power %.1f: %s" % (worst, margin, keep_floor, pw, " | ".join(
            "%s %s %+.2f/%.2f [%s]" % (rid[:2], why, g, k, "%.0f-%.0f %.2f..%.2f" % box if box else "-") for rid, why, box, g, k in r)), flush=True)


if __name__ == "__main__":
    {"ceiling": ceiling, "rule": rule}[(sys.argv[1:] or ["rule"])[0]]()
