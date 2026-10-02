"""Bounds for the guitar-bleed metric (dev / evaluation only). See README.md, "Guitar bleed".

    python bleed_bounds.py <our guitar-set output dir>

1. Oracle masks: the ideal ratio / Wiener mask built from the TRUE stems, applied to the mixture.
2. Oracle static EQ: the best per-track, per-frequency gain on our guitar stem, knowing the true bleed.
3. Metric calibration: the true guitar stem through random per-bin gain jitter (no bleed at all).
"""
import sys, pathlib, numpy as np
sys.path.insert(0, r"C:\dev\deps\riffmaster\bar\stems"); import score
from bleed_lab import rd, STEMS, MEDIA, stft, istft
from concurrent.futures import ProcessPoolExecutor
EST = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(r"C:\dev\deps\riffmaster\_eval\native_std\guitar")


def decomp_spectrum(g, refs):
    names = list(refs); E = score.stft(g); S = np.stack([score.stft(refs[k]) for k in names], -1)
    C, T, F, J = S.shape; spec = np.zeros((F, J))
    for t0 in range(0, T, 43):
        Sb = S[:, t0:t0 + 43]; Eb = E[:, t0:t0 + 43]
        A = np.einsum("ctfj,ctfk->cfjk", Sb.conj(), Sb); b = np.einsum("ctfj,ctf->cfj", Sb.conj(), Eb)
        tr = np.real(np.trace(A, axis1=-2, axis2=-1))[..., None, None] / J; A = A + (1e-6 * tr + 1e-12) * np.eye(J)
        gg = np.linalg.solve(A, b[..., None])[..., 0]; spec += np.sum(np.abs(Sb * gg[:, None]) ** 2, axis=(0, 1))
    return names, spec


def one(td):
    rng = np.random.default_rng(0)
    refs = {k: rd(td / f"{k}.wav") for k in STEMS if (td / f"{k}.wav").exists()}
    mix = rd(td / "mixture.wav"); g = rd(EST / td.name / "guitar.wav")
    n = min(mix.shape[0], g.shape[0], *(v.shape[0] for v in refs.values()))
    refs = {k: v[:n] for k, v in refs.items()}; mix = mix[:n]; g = g[:n]
    pres = {k: v for k, v in refs.items() if score.rms_db(v) > score.SILENT_DB}
    def bleed(x):
        e, _, _ = score.decompose(x, pres); return score.db(sum(v for k, v in e.items() if k != "guitar"), e["guitar"])
    out = {"ours": bleed(g)}
    for N in (2048, 4096):
        X = stft(mix, N, N // 4); P = {k: np.abs(stft(v, N, N // 4)) for k, v in refs.items()}
        for p in (1, 2):
            tot = sum(x ** p for x in P.values()) + 1e-12
            out[f"oracle mask STFT {N}, |S|^{p}"] = bleed(istft(X * P["guitar"] ** p / tot, n, N, N // 4))
    names, spec = decomp_spectrum(g, pres)
    T = spec[:, names.index("guitar")]; B = spec.sum(1) - T; w = T / (T + B + 1e-20)
    out["oracle static EQ on ours"] = 10 * np.log10((w ** 2 * B).sum() / (w ** 2 * T).sum())
    G = stft(refs["guitar"], 2048, 512)
    for sd in (1, 3):
        m = 10 ** (rng.standard_normal(G.shape[1:]).astype(np.float32) * sd / 20)
        out[f"true guitar, {sd} dB random mask jitter"] = bleed(istft(G * m[None], n, 2048, 512))
    return out


if __name__ == "__main__":
    tr = sorted(p for p in MEDIA.iterdir() if p.is_dir())
    with ProcessPoolExecutor(13) as ex: res = list(ex.map(one, tr))
    for k in res[0]:
        print(f"{k:45s} guitar bleed in, median over tracks: {np.median([r[k] for r in res]):7.2f} dB")
