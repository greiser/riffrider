"""How far can a frequency band chosen from the MIX ALONE get? (dev-only study; never shipped)

Round 6, iteration 4 of the isolate piece. "Fit to the solo" without a separation model must decide where the
guitar beats the rest from the mix itself. This study measures every mix-only cue we tried against the same
13 excerpts and the same band model as fit_eval.py, so the next round can see what is and is not reachable.

Band choice is the app's (FitFromSpectra: note-to-note bands up to three octaves, E2 .. D#7 for the mix-only
fit, 1 dB slack, + 0.5 x kept + 0.5 x SI-SDR); a band is scored with the TRUE stems by the static-mask model
of fit_eval.py (long-term power per bin, rest -40 dB, 1/6-octave edges). Python model numbers track the app's
measured ones within a few tenths of a dB on average (i3 proxy: +6.8 here, +7.4 measured by fit_eval.py).

Cues (G = estimated guitar power per bin, rest = mix - G):
  i3        the shipped proxy: max(1 - inter-channel coherence (3 bins x 9 frames), |pan| / 0.4)
  incL      1 - coherence over ~1 s (3 bins x 41 frames)
  i3+incL   the two estimates' band scores averaged
  calib     i3 with a per-frequency correction learned on the OTHER songs (leave one song out)
  learned   a per-bin, per-frame guitar share from 8 mix features (frequency, coherence, |pan|, side share,
            level, flux, peakiness, harmonic/percussive) by gradient-boosted trees, trained on the other songs'
            full-length stems (leave one song out; 3 seeds averaged)
  contrast  power in the loop above the same song outside the loop (full songs; x i3)
  nmf       32-part KL-NMF of the loop; each part's power counts as guitar by its mean i3 share
  notes     notes found in the mix (harmonic salience, 8192-point, up to 5 per frame); each note's partials count
            as guitar by their mean i3 share
Ceilings (TRUE stems): (d) best band; (df) best band holding a true played fundamental; (d11) the best mean
reachable when at least 11 of 13 bands hold one (df everywhere, (d) on the two tracks where it gains most).

Usage:  evalvenv\\Scripts\\python.exe src\\isolate\\eval\\mixcue_study.py --out src\\isolate\\eval\\results
        (about 30 minutes on 16 CPU threads; reads the full songs from C:/dev/deps/riffrider/media/stemseval/_raw)
"""
import argparse, glob, json, os, sys
import numpy as np
import soundfile as sf
import scipy.signal as ss
from scipy.ndimage import median_filter
from scipy.signal import convolve2d

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe   # noqa: E402  (true_notes)

SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
RAW = r"C:/dev/deps/riffrider/media/stemseval/_raw"
SR, N, HOP, NB = 44100, 2048, 1024, 600
G = 10 ** (-40 / 20)
EDGE = 1 / 6
FREQ = np.arange(N // 2 + 1) * SR / N
LO_MIDI, HI_MIDI = 31, 99      # the mix-only fit's handle range (G1 .. D#7)
ALBUM = ["01 Extraordinary", "02 No More Mr Nice Guy", "03 Karma", "04 Magistrates", "05 Diva", "06 Let The Light In",
         "07 Take On The Seas", "08 An Evening To Myself", "09 Great British Summer", "10 It Ain't Easy (To Mend A Heart)"]


def nhz(m):
    return 440.0 * 2 ** ((m - 69) / 12)


def band_w(lo, hi):
    lf = np.log2(np.maximum(FREQ, 1e-9))
    a = np.clip((lf - (np.log2(lo) - EDGE / 2)) / EDGE, 0, 1)
    b = np.clip(((np.log2(hi) + EDGE / 2) - lf) / EDGE, 0, 1)
    return np.where(FREQ > 0, 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b)), 0.0)


BANDS = np.array([(lo, hi) for lo in range(LO_MIDI, HI_MIDI + 1) for hi in range(lo, min(HI_MIDI, lo + 36) + 1)])
W = np.array([band_w(nhz(lo), nhz(hi)) for lo, hi in BANDS])
H1 = G + (1 - G) * W
H2 = H1 ** 2


def pad(x):
    y = np.zeros(N // 2 + 1)
    y[:len(x)] = x
    return y


def stats(pg, pr):
    pg, pr = pad(pg), pad(pr)
    sg, sr, s1, gt = H2 @ pg, H2 @ pr, H1 @ pg, pg.sum()
    al = s1 / gt
    err = np.maximum(sg - 2 * al * s1 + al * al * gt + sr, 1e-30)
    return 10 * np.log10(sg / sr) - 10 * np.log10(gt / pr.sum()), 10 * np.log10(sg / gt), 10 * np.log10(al * al * gt / err)


def choose(scores, slack=1.0, mask=None):
    g, k, s = scores
    if mask is not None:
        g = np.where(mask, g, -1e9)
    return int(np.argmax(np.where(g >= g.max() - slack, g + 0.5 * k + 0.5 * s, -1e18)))


def est_scores(gh, pm):
    gh = np.clip(gh, 1e-12, None)
    return stats(gh, np.clip(pm - gh, 1e-12, None))


def stft2(x):
    _, _, Z = ss.stft(x.T, fs=SR, window="hann", nperseg=N, noverlap=N - HOP, boundary=None, padded=False)
    return Z[:, :NB]


def coherence(L, R, kf):
    k = np.ones((3, kf)) / (3 * kf)
    cx = convolve2d(L * np.conj(R), k, mode="same")
    el = convolve2d(np.abs(L) ** 2, k, mode="same")
    er = convolve2d(np.abs(R) ** 2, k, mode="same")
    return np.minimum(1, np.abs(cx) / np.sqrt(el * er + 1e-30))


def features(Z):
    """Per bin and frame: the 8 mix features of the learned cue, plus the stereo shares and the power."""
    L, R = Z[0], Z[1]
    coh, cohL = coherence(L, R, 9), coherence(L, R, 41)
    al, ar = np.abs(L), np.abs(R)
    pan = np.abs(ar - al) / (ar + al + 1e-20)
    pw = al ** 2 + ar ** 2 + 1e-14
    side = np.abs(L - R) ** 2 / 2
    mono = np.abs(L + R) ** 2 / 2
    Ld = 10 * np.log10(pw)
    B, F = pw.shape
    lf = np.log2(np.maximum(np.arange(B), 1) * SR / N)[:, None] * np.ones((1, F))
    X = np.stack([lf, coh, pan, side / (mono + side + 1e-14), Ld - Ld.max(0, keepdims=True),
                  np.abs(np.diff(Ld, axis=1, prepend=Ld[:, :1])), Ld - median_filter(Ld, size=(9, 1)),
                  median_filter(Ld, size=(1, 9)) - median_filter(Ld, size=(9, 1))], -1).astype(np.float32)
    i3 = np.maximum(1 - coh, np.minimum(1, pan / 0.4))
    return X, pw, i3, 1 - cohL


def song_files(song):
    if song == "Harkee":
        return glob.glob(RAW + "/surplus/HARKEE*"), glob.glob(RAW + "/surplus/HARKEE - GUITAR*")[0]
    if song == "Lunar":
        return glob.glob(RAW + "/surplus/LUNAR*"), glob.glob(RAW + "/surplus/LUNAR YANK - GUITARS*")[0]
    d = os.path.join(RAW, "albumdb_grouped", song)
    return [os.path.join(d, s + ".flac") for s in ["vocals", "drums", "bass", "guitar", "other"] if os.path.exists(os.path.join(d, s + ".flac"))], os.path.join(d, "guitar.flac")


def song_of(track):
    if "Harkee" in track:
        return "Harkee"
    if "Lunar" in track:
        return "Lunar"
    if "Rainfall" in track:
        return None      # no other material from this song: always held out
    key = track.split(" - ", 1)[1].replace("Aint", "Ain't")
    return next(s for s in ALBUM if s[3:] == key)


def load_song(song):
    files, gf = song_files(song)
    xs = [sf.read(f, dtype="float32")[0] for f in files]
    n = min(len(x) for x in xs)
    return sum(x[:n] for x in xs), sf.read(gf, dtype="float32")[0][:n]


def nmf_guitar(pw, i3, K=32, it=150):
    rng = np.random.default_rng(0)
    V = np.sqrt(pw)
    B, F = V.shape
    Wm, Hm = rng.random((B, K)) + 0.1, rng.random((K, F)) + 0.1
    for _ in range(it):
        Hm *= (Wm.T @ (V / (Wm @ Hm + 1e-12))) / (Wm.sum(0)[:, None] + 1e-12)
        Wm *= ((V / (Wm @ Hm + 1e-12)) @ Hm.T) / (Hm.sum(1)[None, :] + 1e-12)
    WH = Wm @ Hm + 1e-12
    gh = np.zeros(B)
    for k in range(K):
        Pk = np.outer(Wm[:, k], Hm[k]) / WH * pw
        gh += ((Pk * i3).sum() / Pk.sum()) ** 2 * Pk.sum(1)
    return gh


def notes_guitar(m):
    """Notes found in the mix (8192-point), each note's partials count as guitar by their mean stereo share."""
    n8, h8 = 8192, 2048
    _, _, Z = ss.stft(m.T, fs=SR, window="hann", nperseg=n8, noverlap=n8 - h8, boundary=None, padded=False)
    L, R = Z[0, :2400], Z[1, :2400]
    k = np.ones((5, 5)) / 25
    coh = np.minimum(1, np.abs(convolve2d(L * np.conj(R), k, mode="same")) /
                     np.sqrt(convolve2d(np.abs(L) ** 2, k, mode="same") * convolve2d(np.abs(R) ** 2, k, mode="same") + 1e-30))
    al, ar = np.abs(L), np.abs(R)
    w = np.maximum(1 - coh, np.minimum(1, np.abs(ar - al) / (ar + al + 1e-20) / 0.4))
    pw = al ** 2 + ar ** 2
    mag = np.sqrt(pw)
    B, F = pw.shape
    bh = SR / n8
    notes = np.arange(40, 90)
    hb = [[int(round(h * nhz(m_) / bh)) for h in range(1, 11) if int(round(h * nhz(m_) / bh)) + 1 < B] for m_ in notes]
    gh = np.zeros(B)
    taken = np.zeros_like(pw, dtype=bool)
    for t in range(F):
        c = mag[:, t].copy()
        first = None
        for _ in range(5):
            sal = np.array([sum(0.85 ** j * c[b - 1:b + 2].max() for j, b in enumerate(hb[i][:8])) for i in range(len(notes))])
            i = int(np.argmax(sal))
            first = first or sal[i]
            if sal[i] < 0.15 * first:
                break
            bins = np.array([x for b in hb[i] for x in (b - 1, b, b + 1)])
            g = (w[bins, t] * pw[bins, t]).sum() / max(pw[bins, t].sum(), 1e-20)
            sel = bins[~taken[bins, t]]
            taken[sel, t] = True
            gh[sel] += g * pw[sel, t]
            c[bins] *= 0.1
    gh += (w * pw * ~taken).sum(1)
    # share of guitar per 2048-point bin (the two STFT sizes differ in scale), applied to the 2048-point power
    out, tot = np.zeros(NB), np.zeros(NB)
    j = np.minimum(NB - 1, np.round(np.arange(B) / 4).astype(int))
    np.add.at(out, j, gh)
    np.add.at(tot, j, pw.sum(1))
    return np.clip(out / np.maximum(tot, 1e-30), 0, 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--skip-learned", action="store_true")
    a = ap.parse_args()
    from sklearn.ensemble import HistGradientBoostingRegressor

    names = sorted(os.listdir(SET))
    songs = ALBUM + ["Harkee", "Lunar"]
    # --- the excerpts
    ex = {}
    for n in names:
        m, _ = sf.read(os.path.join(SET, n, "mixture.wav"), dtype="float32")
        g, _ = sf.read(os.path.join(SET, n, "guitar.wav"), dtype="float32")
        Zm, Zg = stft2(m[SR:-SR]), stft2(g[SR:-SR])
        Zr = Zm - Zg
        X, pw, i3, incL = features(Zm)
        tn = [mm for mm, _ in fe.true_notes(g)]
        fh = np.array([nhz(mm) for mm in tn])
        ex[n] = dict(m=m, X=X, pw=pw, i3=i3, incL=incL, pm=pw.sum(1), pg=(np.abs(Zg) ** 2).sum((0, 2)), pr=(np.abs(Zr) ** 2).sum((0, 2)),
                     tn=tn, hasf=np.array([((nhz(lo) <= fh) & (fh <= nhz(hi))).any() for lo, hi in BANDS]),
                     start=json.load(open(os.path.join(SET, n, "meta.json"), encoding="utf-8"))["excerpt_start_s"])
        print("excerpt", n, flush=True)
    # --- the full songs: training rows for the learned cue, per-frequency correction, loop contrast
    rng = np.random.default_rng(1)
    train, corr, contrast = {}, {}, {}
    seg = int(25 * SR / HOP)
    for s in songs:
        mix, g = load_song(s)
        Zm, Zg = stft2(mix), stft2(g)
        gpw = (np.abs(Zg) ** 2).sum(0)
        rpw = (np.abs(Zm - Zg) ** 2).sum(0)
        Xs, ys, ws, num, den = [], [], [], np.zeros(NB), np.zeros(NB)
        F = Zm.shape[2]
        for f0 in range(0, F - seg // 2, seg):
            f1 = min(F, f0 + seg)
            X, pw, i3, _ = features(Zm[:, :, f0:f1])
            fr = rng.choice(f1 - f0, (f1 - f0) // 8, replace=False)
            Xs.append(X[:, fr].reshape(-1, X.shape[-1]))
            ys.append(np.clip(gpw[:, f0:f1][:, fr] / pw[:, fr], 0, 1.5).ravel())
            ws.append((pw[:, fr] / pw.sum() * (f1 - f0)).ravel())
            gh = np.clip((i3 * pw).sum(1), 1e-12, None)
            rh = np.clip(pw.sum(1) - gh, 1e-12, None)
            pg, pr = gpw[:, f0:f1].sum(1), rpw[:, f0:f1].sum(1)
            if pg.sum() > 1e-2 * pr.sum() and pr.sum() > 1e-2 * pg.sum():
                d = np.clip(10 * np.log10((pg + 1e-12) / (pr + 1e-12)) - 10 * np.log10(gh / rh), -30, 30)
                wt = np.sqrt(pw.sum(1) / pw.sum())
                num += d * wt
                den += wt
        Xa, ya, wa = np.concatenate(Xs), np.concatenate(ys), np.concatenate(ws)
        k = rng.choice(len(ya), min(len(ya), 100000), replace=False)
        train[s] = (Xa[k], ya[k].astype(np.float32), wa[k].astype(np.float32))
        corr[s] = (num, den)
        # loop contrast for the excerpt(s) of this song
        for n in names:
            if song_of(n) != s:
                continue
            pwf = (np.abs(Zm) ** 2).sum(0)
            fa, fb = int((ex[n]["start"] + 1) * SR / HOP), int((ex[n]["start"] + 24) * SR / HOP)
            lp, om = pwf[:, fa:fb].mean(1), np.median(np.concatenate([pwf[:, :fa], pwf[:, fb:]], 1), 1)
            contrast[n] = ex[n]["pm"] * np.clip(1 - 0.5 * om / np.maximum(lp, 1e-12), 0, 1) * np.clip(2 * (ex[n]["i3"] * ex[n]["pw"]).sum(1) / ex[n]["pm"], 0, 1)
        print("song", s, flush=True)

    def correction(exclude):
        num = sum(v[0] for k, v in corr.items() if k != exclude)
        den = sum(v[1] for k, v in corr.items() if k != exclude)
        c = num / np.maximum(den, 1e-12)
        out = c.copy()
        for b in range(1, NB):
            out[b] = c[max(1, int(b / 2 ** (1 / 6))):int(np.ceil(b * 2 ** (1 / 6))) + 1].mean()
        return out

    models = {}

    def learned(n):
        s = song_of(n)
        acc = np.zeros(ex[n]["pw"].size)
        for seed in (0, 1, 2):
            if (s, seed) not in models:
                r = np.random.default_rng(seed)
                ks = [k for k in train if k != s]
                idx = {k: r.choice(len(train[k][1]), 80000, replace=False) for k in ks}
                Xt = np.concatenate([train[k][0][idx[k]] for k in ks])
                models[(s, seed)] = HistGradientBoostingRegressor(max_iter=200, learning_rate=0.1, max_leaf_nodes=31, min_samples_leaf=100,
                                                                  random_state=seed).fit(Xt, np.concatenate([train[k][1][idx[k]] for k in ks]),
                                                                                         sample_weight=np.concatenate([train[k][2][idx[k]] for k in ks]))
            acc += np.clip(models[(s, seed)].predict(ex[n]["X"].reshape(-1, ex[n]["X"].shape[-1])), 0, 1)
        return ((acc / 3).reshape(ex[n]["pw"].shape) * ex[n]["pw"]).sum(1)

    def i3_scores(e):
        return est_scores((e["i3"] * e["pw"]).sum(1), e["pm"])

    methods = [
        ("i3", "i3: the shipped stereo-coherence proxy", i3_scores),
        ("incL", "incL: incoherence over ~1 s", lambda e: est_scores((e["incL"] * e["pw"]).sum(1), e["pm"])),
        ("i3+incL", "i3 and incL band scores averaged",
         lambda e: tuple(np.mean([x, y], 0) for x, y in zip(i3_scores(e), est_scores((e["incL"] * e["pw"]).sum(1), e["pm"])))),
        ("calib", "i3 with a per-frequency correction (leave one song out)", None),
        ("learned", "learned per-bin guitar share, 8 mix features (leave one song out)", None),
        ("contrast", "loop vs the rest of the song (full song) x i3", None),
        ("nmf", "32-part NMF, parts weighted by their stereo share", lambda e: est_scores(nmf_guitar(e["pw"], e["i3"]), e["pm"])),
        ("notes", "notes found in the mix, weighted by their partials' stereo share", lambda e: est_scores(notes_guitar(e["m"][SR:-SR]) * e["pm"], e["pm"])),
    ]
    rows = {}
    for key, label, fn in methods:
        if key == "learned" and a.skip_learned:
            continue
        res = []
        for n in names:
            e = ex[n]
            if key == "calib":
                gh = np.clip((e["i3"] * e["pw"]).sum(1), 1e-12, None)
                rq = gh / np.clip(e["pm"] - gh, 1e-12, None) * 10 ** (correction(song_of(n)) / 10)
                sc = est_scores(e["pm"] * rq / (1 + rq), e["pm"])
            elif key == "learned":
                sc = est_scores(learned(n), e["pm"])
            elif key == "contrast":
                if n not in contrast:
                    res.append(None)
                    continue
                sc = est_scores(contrast[n], e["pm"])
            else:
                sc = fn(e)
            c = choose(sc)
            res.append((float(stats(e["pg"], e["pr"])[0][c]), bool(e["hasf"][c]), tuple(int(x) for x in BANDS[c])))
        rows[key] = (label, res)
        print(key, flush=True)
    true_g = {n: stats(ex[n]["pg"], ex[n]["pr"])[0] for n in names}
    d = [float(true_g[n].max()) for n in names]
    df = [float(np.where(ex[n]["hasf"], true_g[n], -1e9).max()) for n in names]
    gap = sorted(range(len(names)), key=lambda i: -(d[i] - df[i]))
    d11 = [d[i] if i in gap[:2] else df[i] for i in range(len(names))]

    L = ["# Isolate solo: how far a band chosen from the mix alone gets (13 excerpts, true stems)", "",
         "Generated by `mixcue_study.py` (dev-only). Every cue's band is chosen like the app's mix-only fit and scored with the true "
         "stems by the static-mask model of `fit_eval.py` (GRR gain over the plain mix, dB; semitone grid, handles G1..D#7). "
         "'fund' = bands holding a true played fundamental of the guitar. Leave-one-song-out: the excerpt's own song is never "
         "in the training or correction data (Rainfall has no other material and is always held out).", "",
         "| cue | mean | min | at least +5 dB | fund | per track |", "|---|---|---|---|---|---|"]
    for key, (label, res) in rows.items():
        v = [x for x in res if x is not None]
        g = np.array([x[0] for x in v])
        L.append("| %s | %+.1f | %+.1f | %d of %d | %d of %d | %s |" % (label, g.mean(), g.min(), int((g >= 5).sum()), len(v), sum(x[1] for x in v), len(v),
                                                                      " ".join("%+.0f" % x[0] if x else "-" for x in res)))
    for label, v in [("(d) ceiling: best band with the true stems", d), ("(df) ceiling: best band holding a true played fundamental", df),
                     ("(d11) ceiling: best mean with at least 11 of 13 bands on a true fundamental", d11)]:
        g = np.array(v)
        L.append("| %s | %+.1f | %+.1f | %d of 13 | - | %s |" % (label, g.mean(), g.min(), int((g >= 5).sum()), " ".join("%+.0f" % x for x in v)))
    L += ["", "Tracks (per-track columns, in order): " + "; ".join(names) + "."]
    os.makedirs(a.out, exist_ok=True)
    open(os.path.join(a.out, "mixcue_study.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    json.dump(dict(rows={k: v[1] for k, v in rows.items()}, d=d, df=df, d11=d11, tracks=names),
              open(os.path.join(a.out, "mixcue_study.json"), "w"), indent=1)
    print("\n".join(L))


if __name__ == "__main__":
    main()
