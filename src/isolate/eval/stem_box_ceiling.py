"""Round 10: the best single box (band x stereo window) in the stem state on the two-guitar mixes, by the TRUE parts
(an oracle: the ceiling any spot rule can reach), for four ways to measure each bin's stereo position. Run with STEM_WORK set."""
import sys, os, numpy as np
from scipy.ndimage import uniform_filter
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se, stem_parts_study as sp
W = os.environ.get("STEM_WORK", ".")   # holds cache/ (the app's stems), twoguitar/ (two_guitar_mixes.py), parts/ (the map dumps)
stems = se.cache_stems(os.path.join(W, "cache"))
G = sp.G
def panK(Z, kt, kf):
    pl, pr = np.abs(Z[..., 0]) ** 2, np.abs(Z[..., 1]) ** 2
    if kt > 1 or kf > 1:
        pl, pr = uniform_filter(pl, size=(kt, kf), mode="nearest"), uniform_filter(pr, size=(kt, kf), mode="nearest")
    al, ar = np.sqrt(pl), np.sqrt(pr)
    return np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-30), 0.0)
for rid in ("A1-stereo-left", "A2-stereo-right", "A3-register", "O1-overlap", "O2-overlap"):
    d = os.path.join(W, "twoguitar", rid); mix = os.path.join(d, "mixture.wav")
    truth = {k: se.read(os.path.join(d, k + ".wav")) for k in ("lead", "rhythm", "rest")}
    stem = os.path.join(stems[os.path.normcase(os.path.abspath(mix))], "guitar.wav")
    it = sp.Item(mix, stem, truth, "lead", ["rhythm", "rest"])
    m, s = se.read(mix), se.read(stem); n = min(len(m), len(s))
    Zs, Zm = sp.filt_stft(s[:n]), sp.filt_stft(m[:n])
    base = it.score(None)
    out = []
    for name, P in (("stem3x3", panK(Zs, 3, 3)), ("stem1x1", panK(Zs, 1, 1)), ("stem3x1", panK(Zs, 3, 1)), ("mix3x3", panK(Zm, 3, 3))):
        best = (-99,)
        for pl in np.arange(-1, 0.81, 0.1):
            for ph in np.arange(pl + 0.2, 1.01, 0.1):
                for lo in (20, 300, 500):
                    M = sp.pan_w(P, pl if pl > -0.99 else -1, ph if ph < 0.99 else 1) * sp.band_w(it.f, lo, 20000)[None, :]
                    H2 = (G + (1 - G) * M * it.S) ** 2
                    t_in, o_in = it.P["lead"].sum(), it.P["rhythm"].sum() + it.P["rest"].sum()
                    t, o = (H2 * it.P["lead"]).sum(), (H2 * it.P["rhythm"]).sum() + (H2 * it.P["rest"]).sum()
                    g, k = 10*np.log10(t/o) - 10*np.log10(t_in/o_in) - base[0], 10*np.log10(t/t_in)
                    if k >= -6 and g > best[0]: best = (round(g, 2), round(k, 2), round(pl, 1), round(ph, 1), lo)
        out.append((name, best))
    print(rid, out)
