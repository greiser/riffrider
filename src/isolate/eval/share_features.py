"""Mix features of the learned guitar share (dev-only; never shipped). 1:1 with src/isolate/GuitarShare.cpp
(clamped windows everywhere; verified with --isolate-share-dump). STFT: 2048-point periodic Hann, hop 1024, bins 1..NB-1.

features(Z): the 12 cell features of round 6 iteration 5. features(Z, NF) with NF = 23 or 35 adds the loop context of
iteration 6 (FEATURES_EXT): per-bin means over the loop (coherence, harmonic share, |pan|, side share), the level against
the bins at f/2, f/3 and 2f, how long the level lasts (min over +-3 frames), the loop's power below 80 Hz, the whole
mix's coherence, the frame's level against the loop; NF = 35 also: the bin's level spread and mean change over the
loop, the level against 3 and 33 frames and against 33 neighbor bins, log frequency against the frame's centroid and
DCT coefficients 1..6 of the frame's log spectrum on 24 bands (40 Hz .. 12 kHz)."""
import numpy as np
from scipy.ndimage import uniform_filter, median_filter, uniform_filter1d, minimum_filter1d, maximum_filter1d
from scipy.fft import dct
SR, N, HOP = 44100, 2048, 1024
NB = 600
WIN = (0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)).astype(np.float64)
def stft(x):
    """x: frames x 2 float -> Z (2, NB, F) of windows starting at 0, HOP, ... (full windows only)"""
    F = (len(x) - N) // HOP + 1
    idx = np.arange(N)[None, :] + HOP * np.arange(F)[:, None]
    Z = np.fft.rfft(x[idx].transpose(2, 0, 1) * WIN, axis=-1)[..., :NB]   # 2, F, NB
    return Z.transpose(0, 2, 1)
def coh(L, R, kf, kb=3):
    c = L * np.conj(R)
    cr = uniform_filter(c.real, (kb, kf), mode="nearest"); ci = uniform_filter(c.imag, (kb, kf), mode="nearest")
    el = uniform_filter(np.abs(L)**2, (kb, kf), mode="nearest"); er = uniform_filter(np.abs(R)**2, (kb, kf), mode="nearest")
    return np.minimum(1, np.sqrt(cr**2 + ci**2) / np.sqrt(np.maximum(el, 0) * np.maximum(er, 0) + 1e-30))
NAMES = ["lf", "coh9", "coh41", "apan", "harm", "rel_frame", "rel_time", "peak", "flux", "side", "rel_long", "coh3"]
FEATURES_EXT = ["bin_coh9", "bin_harm", "bin_apan", "bin_side", "rel_half", "rel_third", "rel_double", "sustain", "low_db", "mix_coh9",
                "frame_rel", "bin_std", "bin_flux", "rel3", "rel33", "env33", "lf_centroid", "timbre1", "timbre2", "timbre3", "timbre4",
                "timbre5", "timbre6"]
def features(Z, NF=12):
    L, R = Z[0], Z[1]
    al, ar = np.abs(L), np.abs(R); pm = al**2 + ar**2 + 1e-14
    mag = np.sqrt(pm)
    Hm = median_filter(mag, size=(1, 9), mode="nearest"); Pm = median_filter(mag, size=(17, 1), mode="nearest")
    harm = Hm**2 / (Hm**2 + Pm**2 + 1e-20)
    Ld = 10*np.log10(pm)
    B, F = pm.shape
    lf = np.log2(np.maximum(np.arange(B), 1) * SR / N)[:, None] * np.ones((1, F))
    rel_frame = Ld - Ld[1:].max(0, keepdims=True)
    rel_time = Ld - uniform_filter1d(Ld, 129, axis=1, mode="nearest")
    peak = Ld - uniform_filter1d(Ld, 9, axis=0, mode="nearest")
    flux = np.diff(Ld, axis=1, prepend=Ld[:, :1])
    side = np.abs(L - R)**2 / (np.abs(L - R)**2 + np.abs(L + R)**2 + 1e-14)
    rel_long = Ld - 10*np.log10(pm.mean(1, keepdims=True))
    X = np.stack([lf, coh(L, R, 9), coh(L, R, 41), np.abs(ar - al) / (ar + al + 1e-20), harm, rel_frame, rel_time, peak, flux, side,
                  rel_long, coh(L, R, 3)], -1).astype(np.float32)
    X, pm = X[1:], pm[1:]     # bins 1..NB-1
    if NF <= 12:
        return X, pm
    B, F = pm.shape
    Ld = 10 * np.log10(pm)
    coh9, hm, apan, sd = X[:, :, 1], X[:, :, 4], X[:, :, 3], X[:, :, 9]
    w = pm / pm.sum(1, keepdims=True)
    loopb = [np.repeat((v * w).sum(1, keepdims=True), F, 1) for v in (coh9, hm, apan, sd)]
    Lmax = maximum_filter1d(Ld, 3, axis=0, mode="nearest")
    b = np.arange(1, B + 1)
    def at(ratio):
        k = np.clip(np.round(b * ratio).astype(int) - 1, 0, B - 1)
        return Lmax[k]
    freq = b * SR / N
    tot = pm.sum()
    fl = 10 * np.log10(pm.sum(0))
    ext = [*loopb, Ld - at(0.5), Ld - at(1 / 3), Ld - at(2.0), minimum_filter1d(Ld, 7, axis=1, mode="nearest") - Ld,
           np.full((B, F), 10 * np.log10(pm[freq < 80].sum() / tot + 1e-9)), np.full((B, F), float((coh9 * pm).sum() / tot)),
           np.repeat((fl - fl.mean())[None, :], B, 0)]
    if NF > 23:
        lfq = np.log2(freq)
        cen = ((pm / pm.sum(0, keepdims=True)) * lfq[:, None]).sum(0)
        edges = np.geomspace(40, 12000, 25)
        idx = np.clip(np.searchsorted(edges, freq) - 1, 0, 23)
        bandp = np.zeros((24, F))
        np.add.at(bandp, idx, pm)
        cc = dct(10 * np.log10(bandp + 1e-12), type=2, axis=0, norm="ortho")[1:7]
        ext += [np.repeat(Ld.std(1, keepdims=True), F, 1),
                np.repeat(np.abs(np.diff(Ld, axis=1, prepend=Ld[:, :1])).mean(1, keepdims=True), F, 1),
                Ld - uniform_filter1d(Ld, 3, axis=1, mode="nearest"), Ld - uniform_filter1d(Ld, 33, axis=1, mode="nearest"),
                Ld - uniform_filter1d(Ld, 33, axis=0, mode="nearest"), lfq[:, None] - cen[None, :]] + [np.repeat(c[None, :], B, 0) for c in cc]
    return np.concatenate([X, np.stack(ext, -1).astype(np.float32)], -1), pm
