"""Addendum: (a) let the ear pick among the app's top-k boxes; (b) the share from the app's own guitar stem."""
import os, sys, re, glob, json
import numpy as np
import soundfile as sf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import soft_study as st     # noqa: E402
fe, ss = st.fe, st.ss
SEP = r"C:/dev/deps/riffrider/_eval/native_std/guitar"
work = sys.argv[1]
est = ss.Est()
lg, sg = st.lg, st.sg


def topk(eg, ek, K, k):
    return ss.spots_i6(est, eg, ek, K=K, n=k)


print("(a) the ear picks among the app's spots (spots_i6 rules); pass = gain >= +8 and keep >= -6")
print("| set | spot floor K | spots offered | spot 1 passes | any offered passes | best offered (mean gain / keep) |")
print("|---|---|---|---|---|---|")
for sname, pat in (("dev", "@"), ("eval", None)):
    files = sorted(glob.glob(os.path.join(work, "soft_*.npz")))
    files = [f for f in files if ("s.npz" in f) == (sname == "dev") or True]
    rows = {}
    for f in files:
        nm = os.path.basename(f)
        is_dev = re.search(r"_\d+s\.npz$", nm) is not None
        if is_dev != (sname == "dev"):
            continue
        z = dict(np.load(f))
        P, q, sh = z["P"].astype(np.float64), z["q"].astype(int), z["share"].astype(np.float64)
        eg, ek = est(P, q, sg(4.5 * lg(sh)))
        for K in (-7.5, -6.0, -5.0):
            for k in (1, 3, 5):
                sp = topk(eg, ek, K, k)
                v = [(z["tg"][x], z["tk"][x]) for x in sp]
                ok = [g >= 8 and kk >= -6 for g, kk in v]
                # the listener picks the passing one with the most gain, else the best keep-weighted one
                pick = max(v, key=lambda t: (t[0] >= 8 and t[1] >= -6, t[0] + 2 * min(t[1] + 6, 0)))
                rows.setdefault((K, k), []).append((bool(ok and ok[0]), any(ok), pick))
    for (K, k), v in sorted(rows.items()):
        p = np.array([x[2] for x in v])
        print("| %s | %g | %d | %d of %d | %d of %d | %+.2f / %.2f |" % (sname, K, k, sum(x[0] for x in v), len(v), sum(x[1] for x in v), len(v), p[:, 0].mean(), p[:, 1].mean()))

print()
print("(b) the share from the app's own guitar stem (eval excerpts only: the stems exist for those)")
res = {"box": [], "boxor": []}
soft = {}
for name in sorted(os.listdir(fe.SET)):
    f = os.path.join(work, "soft_%s.npz" % re.sub(r"[^A-Za-z0-9]+", "_", name))
    z = dict(np.load(f))
    m, _ = sf.read(os.path.join(fe.SET, name, "mixture.wav"), dtype="float32")
    s, _ = sf.read(os.path.join(SEP, name, "guitar.wav"), dtype="float32")
    if s.ndim == 1:
        s = np.stack([s, s], 1)
    n = min(len(m), len(s)); m, s = m[:n], s[:n]
    # box chosen with the stem share on the map's bin-frames
    mp_like = {"frames": z["P"].shape[0], "start": 0}
    win = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(2048) / 2048)
    F = z["P"].shape[0]
    idx = np.arange(2048)[None, :] + 1024 * np.arange(F)[:, None]
    Zs = np.fft.rfft(s[idx].astype(np.float64) * win[None, :, None], axis=1)[:, :600, :]
    Ps = (np.abs(Zs) ** 2).sum(-1)
    P, q = z["P"].astype(np.float64), z["q"].astype(int)
    S = np.clip(Ps / np.maximum(P, 1e-30), 0, 1); S[:, 0] = 0
    for K in (-7.5, -6.0):
        eg, ek = est(P, q, S)
        i = ss.spots_i6(est, eg, ek, K=K, n=1)[0]
        res.setdefault("box K%g" % K, []).append((z["tg"][i], z["tk"][i]))
    # soft mask in the filter domain
    Zm, Zs2 = fe.filt_stft(m), fe.filt_stft(s)
    pm, ps = (np.abs(Zm) ** 2).sum(-1)[:, :600], (np.abs(Zs2) ** 2).sum(-1)[:, :600]
    Sf = np.clip(ps / np.maximum(pm, 1e-30), 0, 1)
    nF = min(len(Sf), z["pg"].shape[0])
    zz = dict(z); zz["pg"], zz["pr"] = z["pg"][:nF], z["pr"][:nF]
    for A in (1.0, 2.0, 4.5):
        for b in (-0.5, 0.0, 0.5, 1.0):
            soft.setdefault("stem soft A%g b%+g" % (A, b), []).append(st.score_mask(zz, sg(A * (lg(Sf[:nF]) + b)), fe.G))
    sc = np.where(z["tk"] >= -6, z["tg"], -1e9); oi = np.unravel_index(int(np.argmax(sc)), sc.shape)
    res["boxor"].append((z["tg"][oi], z["tk"][oi]))
res.pop("box")
print("| method | eval gain | eval keep | pass (+8 & -6) | keep >= -6 |")
print("|---|---|---|---|---|")
for k, v in list(res.items()) + list(soft.items()):
    v = np.array(v)
    print("| %s | %+.2f | %.2f | %d of %d | %d |" % (k, v[:, 0].mean(), v[:, 1].mean(), ((v[:, 0] >= 8) & (v[:, 1] >= -6)).sum(), len(v), (v[:, 1] >= -6).sum()))
