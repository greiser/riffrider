"""Mix features of the learned guitar share (dev-only; never shipped). 1:1 with src/isolate/GuitarShare.cpp
(clamped windows everywhere; verified with --isolate-share-dump). STFT: 2048-point periodic Hann, hop 1024, bins 1..NB-1."""
import numpy as np
from scipy.ndimage import uniform_filter, median_filter, uniform_filter1d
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
def features(Z):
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
    return X[1:], pm[1:]     # bins 1..NB-1
