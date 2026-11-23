"""Round 10 iteration 2 ("iso-stem"): a static model of IsolateFilter's stem mask for the studies (dev-only).

sqrt-Hann 2048 / 512 frames as the filter; per bin the guitar stem's share S of the mix (power, clipped to 1); a box's band
edge (1/6 octave) and stereo window (0.12 soft edge) by the STEM's position per bin (3 frames x 3 bins); the rest of the
mix at -40 dB. Iteration 2's narrowed box: the share raised to a power, and the null steering of a window that leaves out
one hard side (the box's sound from the other channel, placed at the window's center). The true parts are pushed through
the same per-bin operation (complex, so the steering is exact), and scored as stem_eval.py does: gain of the target over
the others against the plain mix, and the target kept.
"""
import os, sys, json
import numpy as np
from scipy.ndimage import uniform_filter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se             # noqa: E402
import stem_parts_study as sp      # noqa: E402

G = sp.G


def pan_of(Z, kt=3, kf=3):
    pl, pr = np.abs(Z[..., 0]) ** 2, np.abs(Z[..., 1]) ** 2
    if kt > 1 or kf > 1:
        pl, pr = uniform_filter(pl, size=(kt, kf), mode="nearest"), uniform_filter(pr, size=(kt, kf), mode="nearest")
    al, ar = np.sqrt(pl), np.sqrt(pr)
    return np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-30), 0.0)


def pan_w(p, lo, hi, e=0.12):
    a = np.ones_like(p) if lo <= -1 else np.clip((p - (lo - e / 2)) / e, 0, 1)
    b = np.ones_like(p) if hi >= 1 else np.clip(((hi + e / 2) - p) / e, 0, 1)
    return 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))


class Item:
    def __init__(self, mix, stem, truth, target):
        m, s = se.read(mix), se.read(stem)
        n = min(len(m), len(s), *(len(v) for v in truth.values()))
        Zm, Zs = sp.filt_stft(m[:n]), sp.filt_stft(s[:n])
        pm, ps = (np.abs(Zm) ** 2).sum(-1), (np.abs(Zs) ** 2).sum(-1)
        self.S = np.clip(ps / np.maximum(pm, 1e-30), 0, 1)
        self.pan3 = pan_of(Zs)
        self.f = np.arange(1025) * 44100 / 2048
        self.Z = {k: sp.filt_stft(v[:n]) for k, v in truth.items()}
        self.P = {k: (np.abs(z) ** 2).sum(-1) for k, z in self.Z.items()}
        self.target = target

    def mask(self, box, power=2.0):
        """The box's keep weight in the stem state (None = the whole guitar)."""
        if box is None:
            return self.S
        lo, hi, pl, ph = box
        return sp.band_w(self.f, lo, hi)[None, :] * pan_w(self.pan3, pl, ph) * self.S ** power

    def score(self, M, null=None, center=0.0):
        """null: +1 nulls the right side (the box from the left channel), -1 the left side, None no steering."""
        out = {}
        for k, z in self.Z.items():
            if null is None:
                out[k] = ((G + (1 - G) * M) ** 2 * self.P[k]).sum()
                continue
            th = (center + 1) * np.pi / 4
            s = z[..., 0] / max(np.cos(th), 0.2) if null > 0 else z[..., 1] / max(np.sin(th), 0.2)
            o = (1 - G) * M * s
            oL, oR = o * np.cos(th) + G * z[..., 0], o * np.sin(th) + G * z[..., 1]
            out[k] = (np.abs(oL) ** 2 + np.abs(oR) ** 2).sum()
        t = out[self.target]
        o = sum(v for k, v in out.items() if k != self.target)
        t_in = self.P[self.target].sum()
        o_in = sum(v.sum() for k, v in self.P.items() if k != self.target)
        return 10 * np.log10(t / o) - 10 * np.log10(t_in / o_in), 10 * np.log10(t / t_in)

    def score_box(self, box, power=2.0, steer=True):
        """A box as the app applies it in the stem state (IsolateFilter.h: narrowed share, null steering)."""
        if box is None:
            return self.score(self.S)
        lo, hi, pl, ph = box
        null = (1 if (pl <= -1 and ph < 0.9) else (-1 if (ph >= 1 and pl > -0.9) else None)) if steer else None
        return self.score(self.mask(box, power), null, 0.5 * (pl + ph))


def stems_in(cache):
    return se.cache_stems(cache)


def stem_for(stems, mix):
    k = os.path.normcase(os.path.abspath(mix))
    if k in stems:
        return os.path.join(stems[k], "guitar.wav")
    tail = os.path.normcase(os.path.join(os.path.basename(os.path.dirname(mix)), "mixture.wav"))
    hit = [v for kk, v in stems.items() if kk.endswith(tail)]
    if not hit:
        raise SystemExit("no cached stems for %s" % mix)
    return os.path.join(hit[0], "guitar.wav")
