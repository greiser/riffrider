"""Round 10: spot 1 by a thresholded max-sum box on the stem view's cell power (studied, not kept; STEM_WORK set)."""
import sys, os, json, glob, numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se, stem_parts_study as sp
W = os.environ.get("STEM_WORK", ".")   # holds cache/ (the app's stems), twoguitar/ (two_guitar_mixes.py), parts/ (the map dumps)
stems = se.cache_stems(os.path.join(W, "cache"))
items = []
for name in sorted(os.listdir(se.SET)):
    d = os.path.join(se.SET, name); mix = os.path.join(d, "mixture.wav")
    g = se.read(os.path.join(d, "guitar.wav")); m = se.read(mix); n = min(len(g), len(m))
    items.append((name, False, mix, {"g": g[:n], "r": m[:n] - g[:n]}, "g"))
for r in json.load(open(os.path.join(W, "twoguitar", "two_guitar_recipe.json"))):
    d = os.path.join(W, "twoguitar", r["id"]); mix = os.path.join(d, "mixture.wav")
    items.append((r["id"], r["apart"], mix, {k: se.read(os.path.join(d, k + ".wav")) for k in ("lead", "rhythm", "rest")}, "lead"))
data = []
for name, apart, mix, truth, tgt in items:
    dump = os.path.join(W, "parts", "map_%s.json" % "".join(ch if ch.isalnum() else "_" for ch in name))
    mp = json.load(open(dump))
    E = np.array(mp["energy"]).reshape(mp["rows"], mp["cols"])
    E = np.where(10*np.log10(np.maximum(E, 1e-30)) >= mp["maxDb"] - 50, E, 0)
    it = sp.Item(mix, os.path.join(stems[os.path.normcase(os.path.abspath(mix))], "guitar.wav"), truth, tgt, [k for k in truth if k != tgt])
    data.append((name, apart, mp, E, it, it.score(None)))
    print("loaded", name, flush=True)
R, C = 25, 100
colHz = lambda c: 40.0 * (12901.59 / 40.0) ** (c / C)
rowPan = lambda r: r / R * 2 - 1
boxes = [(c0, c1, r0, r1) for c0 in range(0, 100, 3) for c1 in range(c0 + 6, 101, 3) for r0 in range(0, 25, 2) for r1 in range(r0 + 3, 26, 2)]
B = np.array(boxes)
def boxsum(P):
    S = np.zeros((R + 1, C + 1)); S[1:, 1:] = P.cumsum(0).cumsum(1)
    c0, c1, r0, r1 = B.T
    return S[r1, c1] - S[r0, c1] - S[r1, c0] + S[r0, c0]
res = {}
for crit in ["q50", "q70", "q85", "q90", "amp_q70", "amp_q85", "amp_q90"]:
    rows = []
    for name, apart, mp, E, it, base in data:
        V = np.sqrt(E) if crit.startswith("amp") else E
        q = float(crit.split("q")[1]) / 100
        tau = np.quantile(V[V > 0], q)
        sc = boxsum(V - tau * (V > -1))   # every cell costs tau
        b = boxes[int(np.argmax(sc))]
        box = (colHz(b[0]), colHz(b[1]), -1.0 if b[2] == 0 else rowPan(b[2]), 1.0 if b[3] == R else rowPan(b[3]))
        g, k = it.score(box)
        rows.append((name, apart, g - base[0], k))
    ap = [r for r in rows if r[1] is True]
    ex = [r for r in rows if r[1] is False and not r[0][:2] in ("O1", "O2", "O3")]
    print(crit, "apart:", " ".join("%+.1f/%.1f" % (r[2], r[3]) for r in ap), "| overlap:", " ".join("%+.1f/%.1f" % (r[2], r[3]) for r in rows if r[0][:1] == "O"),
          "| excerpts min %+.2f mean keep %.2f" % (min(r[2] for r in rows if r[1] is False and r[0][0] != "O"), np.mean([r[3] for r in rows if r[1] is False and r[0][0] != "O"])), flush=True)
