"""Apples to apples: SI-SDR (STFT domain) against the TRUE guitar of the stem itself vs the masks from it."""
import os, sys, numpy as np, soundfile as sf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe
SEP = r"C:/dev/deps/riffrider/_eval/native_std/guitar"
G = fe.G
lg = lambda x: np.log(np.clip(x, 1e-6, 1 - 1e-6) / (1 - np.clip(x, 1e-6, 1 - 1e-6)))
sgm = lambda x: 1 / (1 + np.exp(-x))
def sdr(O, T):
    a = np.vdot(T, O).real / np.vdot(T, T).real
    e = O - a * T
    return 10 * np.log10(np.vdot(a * T, a * T).real / np.vdot(e, e).real)
rows = {}
for name in sorted(os.listdir(fe.SET)):
    d = os.path.join(fe.SET, name)
    m, _ = sf.read(os.path.join(d, "mixture.wav"), dtype="float32")
    g, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float32")
    s, _ = sf.read(os.path.join(SEP, name, "guitar.wav"), dtype="float32")
    n = min(len(m), len(g), len(s)); m, g, s = m[:n], g[:n], s[:n]
    Zm, Zg, Zs = fe.filt_stft(m), fe.filt_stft(g), fe.filt_stft(s)
    pm = (np.abs(Zm) ** 2).sum(-1); ps = (np.abs(Zs) ** 2).sum(-1)
    S = np.clip(ps / np.maximum(pm, 1e-30), 0, 1)
    r = {}
    r["mix"] = sdr(Zm, Zg)
    r["stem itself"] = sdr(G * Zm + (1 - G) * Zs, Zg)
    r["mask share"] = sdr((G + (1 - G) * S)[..., None] * Zm, Zg)
    r["mask sig A2"] = sdr((G + (1 - G) * sgm(2 * lg(S)))[..., None] * Zm, Zg)
    r["mask sqrt share"] = sdr((G + (1 - G) * np.sqrt(S))[..., None] * Zm, Zg)
    rows[name] = r
for k in next(iter(rows.values())):
    v = np.array([rows[n][k] for n in rows])
    print("%-16s mean SI-SDR %+.2f  min %+.2f" % (k, v.mean(), v.min()))
