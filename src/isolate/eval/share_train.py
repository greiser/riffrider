"""Fits the learned guitar share of "Fit to the solo" without a model (dev-only; never shipped).

The app (src/isolate/GuitarShare.cpp) maps 12 features of every cell of the loop's spectrum (share_features.py)
to the share of the cell's power that is guitar, with gradient-boosted regression trees compiled into the app
(GuitarShareTrees.inc, written by share_export.py). No neural network runs in the app and nothing is downloaded.

Training data (never the guitar eval set's songs): the MUSDB18 7 s previews (media/musdb18_7s, 144 tracks;
those that decode) labeled by the guitar listener's network (the stems piece's BS-RoFormer SW, run once by
`riffrider --stems-batch`): label = teacher guitar power / mix power per cell. Previews that were separated
glued together in groups of 10 (to fill the network's 13 s chunks) are cut apart again, 1 s around each join
dropped.

Band rule (dev set, NOT the eval excerpts): 13 s windows of the 12 full eval songs (AlbumDB, Surplus) outside
their eval excerpts, scored with their TRUE stems: the weight of the learned estimate against the stereo
proxy and the band choice's slack are picked there (results/share_train.md), then frozen in SoloFit.h.

Usage:
  python share_train.py --teach-set <dir of <track>/mixture.wav> --teach-out <stems-batch out> [--cat <dir> --cat-out <dir>
         --cat-json <json>] --model <out.pkl> [--dev <out dir for share_train.md>]
"""
import argparse, glob, json, os, pickle, sys   # pickles: our own models and caches (trusted, local)
import numpy as np
import soundfile as sf

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import share_features as sfx   # noqa: E402

RAW = r"C:/dev/deps/riffrider/media/stemseval/_raw"
SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
SR = 44100


NF = 12          # features (share_features.features(Z, NF)); set from --nf


def rows(mix, guitar, rng, keep=0.5):
    X, pm = sfx.features(sfx.stft(mix), NF)
    pg = (np.abs(sfx.stft(guitar)) ** 2).sum(0)[1:]
    fr = rng.choice(X.shape[1], max(1, int(X.shape[1] * keep)), replace=False)
    return (X[:, fr].reshape(-1, X.shape[-1]), np.clip(pg[:, fr] / pm[:, fr], 0, 1).ravel().astype(np.float32),
            (pm[:, fr] / pm.mean() / X.shape[0]).ravel().astype(np.float32))


def teacher_rows(a):
    rng = np.random.default_rng(1)
    out = []
    for d in sorted(glob.glob(os.path.join(a.teach_out, "*"))):
        n = os.path.basename(d)
        if not os.path.exists(os.path.join(d, "guitar.wav")):
            continue
        m, _ = sf.read(os.path.join(a.teach_set, n, "mixture.wav"), dtype="float64")
        g, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float64")
        k = min(len(m), len(g))
        out.append(rows(m[:k], g[:k], rng))
    if a.cat_json:
        for grp, items in json.load(open(a.cat_json, encoding="utf-8")):
            gd = os.path.join(a.cat_out, grp)
            if not os.path.exists(os.path.join(gd, "guitar.wav")):
                continue
            m, _ = sf.read(os.path.join(a.cat, grp, "mixture.wav"), dtype="float64")
            g, _ = sf.read(os.path.join(gd, "guitar.wav"), dtype="float64")
            for _, off, ln in items:
                a0, b0 = off + SR // 2, off + ln - SR // 2      # 0.5 s inside each join (1 s around it)
                if b0 - a0 > 2 * SR:
                    out.append(rows(m[a0:b0], g[a0:b0], rng))
    if a.synth:      # share_synth.py: windows with the TRUE guitar (features of all 35 columns, float16)
        for f in sorted(glob.glob(os.path.join(a.synth, "*.npz"))):
            z = np.load(f)
            out.append((z["X"][:, :NF].astype(np.float32), z["y"].astype(np.float32), z["w"] * a.synth_weight))
    X = np.concatenate([r[0] for r in out])
    return X, np.concatenate([r[1] for r in out]), np.concatenate([r[2] for r in out]), len(out)


def fit(X, y, w, iters=300, leaves=31):
    from sklearn.ensemble import HistGradientBoostingRegressor
    return HistGradientBoostingRegressor(max_iter=iters, learning_rate=0.1, max_leaf_nodes=leaves, min_samples_leaf=200,
                                         random_state=0).fit(X, y, sample_weight=w)


# ---- dev windows (the eval songs OUTSIDE the eval excerpts, true stems) ----
def songs():
    s = {}
    for k in sorted(os.listdir(RAW + "/albumdb_grouped")):
        d = RAW + "/albumdb_grouped/" + k
        s[k] = ([d + "/%s.flac" % x for x in ["vocals", "drums", "bass", "guitar", "other", "ukulele"] if os.path.exists(d + "/%s.flac" % x)], d + "/guitar.flac")
    s["Harkee"] = (glob.glob(RAW + "/surplus/HARKEE*"), glob.glob(RAW + "/surplus/HARKEE - GUITAR*")[0])
    s["Lunar"] = (glob.glob(RAW + "/surplus/LUNAR*"), glob.glob(RAW + "/surplus/LUNAR YANK - GUITARS*")[0])
    return s


def excerpt_start(song):
    for n in os.listdir(SET):
        m = json.load(open(os.path.join(SET, n, "meta.json"), encoding="utf-8"))
        tag = str(m.get("song", n))
        if song in tag or (song == "Harkee" and "harkee" in n.lower()) or (song == "Lunar" and "lunar" in n.lower()):
            return m["excerpt_start_s"]
    return None


def dev_windows(model):
    out = []
    for s, (files, gf) in songs().items():
        xs = [sf.read(f, dtype="float64")[0] for f in files]
        n = min(len(x) for x in xs)
        mix, g = sum(x[:n] for x in xs), sf.read(gf, dtype="float64")[0][:n]
        st, W = excerpt_start(s), 13 * SR
        for a in range(0, n - W, W):
            if st is not None and a < (st + 25) * SR and a + W > st * SR:
                continue        # overlaps the eval excerpt
            Zm, Zg = sfx.stft(mix[a:a + W]), sfx.stft(g[a:a + W])
            pg, pr = (np.abs(Zg) ** 2).sum((0, 2)), (np.abs(Zm - Zg) ** 2).sum((0, 2))
            if pg.sum() < 0.02 * (pg.sum() + pr.sum()) or pr.sum() < 0.05 * (pg.sum() + pr.sum()):
                continue        # (almost) no guitar or nothing else: nothing to isolate
            X, pm = sfx.features(Zm, NF)
            sh = np.clip(model.predict(X.reshape(-1, X.shape[-1])), 0, 1).reshape(pm.shape)
            i3 = np.maximum(1 - X[:, :, 1], np.minimum(1, X[:, :, 3] / 0.4))
            def lt(w):
                ge, re = np.zeros(1025), np.zeros(1025)
                ge[1:600], re[1:600] = (w * pm).sum(1), ((1 - w) * pm).sum(1)
                return ge, re + 1e-12
            tg, tr = np.zeros(1025), np.zeros(1025)
            tg[:600], tr[:600] = pg, pr
            out.append(dict(song=s, a=a / SR, pg=tg, pr=tr, learned=lt(sh), proxy=lt(i3)))
        print("dev", s, len(out), flush=True)
    return out


def note_hz(m):
    return 440.0 * 2 ** ((np.asarray(m, float) - 69) / 12)


FREQ = np.arange(1025) * SR / 2048


def band_w(lo, hi, e=1 / 6):
    lf = np.log2(np.maximum(FREQ, 1e-9))
    a = np.clip((lf - (np.log2(lo) - e / 2)) / e, 0, 1)
    b = np.clip(((np.log2(hi) + e / 2) - lf) / e, 0, 1)
    return np.where(FREQ > 0, 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b)), 0.0)


BANDS = np.array([(lo, hi) for lo in range(31, 100) for hi in range(lo, min(99, lo + 36) + 1)])   # the app's mix-only bands
_G = 10 ** (-40 / 20)
H1 = _G + (1 - _G) * np.array([band_w(note_hz(lo), note_hz(hi)) for lo, hi in BANDS])
H2 = H1 ** 2


def scores(pg, pr):
    sg, sr, s1, gt = H2 @ pg, H2 @ pr, H1 @ pg, pg.sum()
    al = s1 / gt
    err = np.maximum(sg - 2 * al * s1 + al * al * gt + sr, 1e-30)
    return 10 * np.log10(sg / sr) - 10 * np.log10(gt / pr.sum()), 10 * np.log10(sg / gt), 10 * np.log10(al * al * gt / err)


def grid(win, out):
    pre = [(scores(*r["learned"]), scores(*r["proxy"]), scores(r["pg"], r["pr"])) for r in win]
    names = sorted(set(r["song"] for r in win))

    def run(al, slack, kw):
        res = []
        for l, c, t in pre:
            g, k, d = (al * l[i] + (1 - al) * c[i] for i in range(3))
            j = int(np.argmax(np.where(g >= g.max() - slack, g + kw * k + kw * d, -1e18)))
            res.append((t[0][j], t[1][j], t[2][j]))
        o = np.array(res)
        ps = np.array([o[[i for i, r in enumerate(win) if r["song"] == s]].mean(0) for s in names])
        return ps[:, 0].mean(), ps[:, 0].min(), ps[:, 1].mean(), ps[:, 2].mean()
    L = ["# Learned guitar share: band rule on the dev windows", "",
         "13 s windows of the %d eval songs OUTSIDE their eval excerpts (%d windows), true stems, rest -40 dB; mean over "
         "songs of the per-song mean guitar-to-rest gain of the chosen band. Learned = the shipped trees; proxy = the "
         "stereo-coherence proxy of round 6 iteration 3. Written by share_train.py." % (len(names), len(win)), "",
         "| learned weight | slack dB | keep + SI-SDR weight | mean gain | worst song | guitar kept | SI-SDR |", "|---|---|---|---|---|---|---|"]
    rs = []
    for al in (0.0, 0.5, 0.7, 0.85, 1.0):
        for slack in (0.0, 0.5, 1.0, 2.0):
            for kw in (0.0, 0.5):
                rs.append((al, slack, kw) + run(al, slack, kw))
    rs.sort(key=lambda r: -r[3])
    for r in rs:
        L.append("| %.2f | %.1f | %.1f | %+.2f | %+.2f | %.1f | %.1f |" % r)
    open(os.path.join(out, "share_train.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L[:12]))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--teach-set", required=True)
    ap.add_argument("--teach-out", required=True)
    ap.add_argument("--cat", default="")
    ap.add_argument("--cat-out", default="")
    ap.add_argument("--cat-json", default="")
    ap.add_argument("--model", required=True)
    ap.add_argument("--dev", default="")
    ap.add_argument("--nf", type=int, default=12, help="features: 12 (iteration 5), 23 or 35 (iteration 6)")
    ap.add_argument("--synth", default="", help="share_synth.py output: windows with the true guitar")
    ap.add_argument("--synth-weight", type=float, default=1.0)
    ap.add_argument("--iters", type=int, default=300)
    ap.add_argument("--leaves", type=int, default=31)
    a = ap.parse_args()
    global NF
    NF = a.nf
    if os.path.exists(a.model):
        m = pickle.load(open(a.model, "rb"))
        print("model", a.model, "(existing)")
    else:
        X, y, w, n = teacher_rows(a)
        print("training rows", len(y), "from", n, "pieces", flush=True)
        m = fit(X, y, w, a.iters, a.leaves)
        pickle.dump(m, open(a.model, "wb"))
        print("trees", m.n_iter_)
    if a.dev:
        os.makedirs(a.dev, exist_ok=True)
        grid(dev_windows(m), a.dev)


if __name__ == "__main__":
    main()
