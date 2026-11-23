"""Quick choice study: the guitar from the app's own stem, as the stem itself vs a mask from it (filter STFT)."""
import os, sys, numpy as np, soundfile as sf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe
SEP = r"C:/dev/deps/riffrider/_eval/native_std/guitar"
G = fe.G
lg = lambda x: np.log(np.clip(x, 1e-6, 1 - 1e-6) / (1 - np.clip(x, 1e-6, 1 - 1e-6)))
sgm = lambda x: 1 / (1 + np.exp(-x))
res = {}
for name in sorted(os.listdir(fe.SET)):
    d = os.path.join(fe.SET, name)
    m, _ = sf.read(os.path.join(d, "mixture.wav"), dtype="float32")
    g, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float32")
    s, _ = sf.read(os.path.join(SEP, name, "guitar.wav"), dtype="float32")
    n = min(len(m), len(g), len(s)); m, g, s = m[:n], g[:n], s[:n]
    r = m - g
    Zm, Zg, Zr, Zs = fe.filt_stft(m), fe.filt_stft(g), fe.filt_stft(r), fe.filt_stft(s)
    Tg, Tr = (np.abs(Zg) ** 2).sum(), (np.abs(Zr) ** 2).sum()
    def score(W):
        og, orr = (np.abs(W * Zg) ** 2).sum(), (np.abs(W * Zr) ** 2).sum()
        return 10 * np.log10(og / orr) - 10 * np.log10(Tg / Tr), 10 * np.log10(og / Tg)
    out = {}
    ratio = Zs / np.where(np.abs(Zm) > 1e-12, Zm, 1e-12)
    out["stem itself"] = score(G + (1 - G) * ratio)
    out["stem itself |W|<=2"] = score(G + (1 - G) * np.where(np.abs(ratio) > 2, ratio / np.abs(ratio) * 2, ratio))
    pm = (np.abs(Zm) ** 2).sum(-1); ps = (np.abs(Zs) ** 2).sum(-1)
    S = np.clip(ps / np.maximum(pm, 1e-30), 0, 1)
    for p in (0.5, 1.0):
        out["mask share^%.1f" % p] = score((G + (1 - G) * S ** p)[..., None])
    for A, b in ((1, 0), (2, 0), (2, 0.5), (2, 1), (3, 0.5), (4.5, 0.5), (4.5, 1)):
        out["mask sig A%g b%g" % (A, b)] = score((G + (1 - G) * sgm(A * (lg(S) + b)))[..., None])
    Sc = np.clip(np.abs(Zs) / np.maximum(np.abs(Zm), 1e-15), 0, 1)
    out["mask per-ch amp"] = score(G + (1 - G) * Sc)
    res[name] = out
keys = list(next(iter(res.values())).keys())
print("| method | mean gain | mean keep | pass (+8, -6) | min gain |")
for k in keys:
    v = np.array([res[n][k] for n in res])
    print("| %-20s | %+.2f | %.2f | %d of %d | %+.1f |" % (k, v[:, 0].mean(), v[:, 1].mean(), ((v[:, 0] >= 8) & (v[:, 1] >= -6)).sum(), len(v), v[:, 0].min()))
for n in res:
    print("  %-42s itself %+.1f/%.1f   share %+.1f/%.1f" % (n, *res[n]["stem itself"], *res[n]["mask share^1.0"]))
