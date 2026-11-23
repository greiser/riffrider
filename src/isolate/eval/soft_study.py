"""Offline go/no-go study (dev-only, never shipped): a guitar-share soft mask vs the single box.

For each eval excerpt (13) and dev window (29, same AlbumDB songs, outside the excerpts):
  box1     the shipped spot 1 (share sharpened x4.5, best estimated gain with estimated keep >= -7.5 dB), true score
  boxor    oracle: the best box on the grid that truly keeps >= -6 dB (scored with the true stems)
  harm     box 1 plus copies of its band at 2x, 3x, 4x (same stereo window), true score
  soft     per filter bin-frame gain  g + (1 - g) * w,  w = sigmoid(A * (logit(S) + b)), S = the app's learned share
           (trees on every frame), smoothed over +-T share frames; scored with the true stems through the filter's
           analysis (sqrt-Hann 2048 / 512): gain = guitar-to-rest over the plain mix, keep = guitar kept
  irm      the same mapping with the TRUE share (ceiling of the mask approach)
Parameters are chosen on the dev windows only, then reported on the eval excerpts.
"""
import argparse, json, os, re, sys, shutil, tempfile, itertools
import numpy as np
import soundfile as sf

ISO_EVAL = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, ISO_EVAL)
import fit_eval as fe          # noqa: E402
import spot_study as ss        # noqa: E402

SR, KB = 44100, 600
lg = lambda x: np.log(np.clip(x, 1e-4, 1 - 1e-4) / (1 - np.clip(x, 1e-4, 1 - 1e-4)))
sg = lambda x: 1 / (1 + np.exp(-x))


def filt_frames(x):
    """fe.filt_stft without the SKIP cut: every frame k*512 inside [SKIP, len-SKIP]."""
    return fe.filt_stft(x)


def share_on_filter(sh, n_frames_filter, share_start=0):
    """Share frames (hop 1024, window 2048, centers start + f*1024 + 1024) onto filter frame centers k*512."""
    F = sh.shape[0]
    ks = np.arange((fe.SKIP + 511) // 512, (25 * SR - fe.SKIP) // 512 + 1)[:n_frames_filter]
    centers = ks * 512
    pos = (centers - share_start - 1024) / 1024.0
    pos = np.clip(pos, 0, F - 1)
    i0 = np.floor(pos).astype(int); i1 = np.minimum(i0 + 1, F - 1); t = (pos - i0)[:, None]
    return sh[i0] * (1 - t) + sh[i1] * t


def collect(exe, work, dev):
    a = argparse.Namespace(dev=dev, exe=exe, work=work)
    tmp = tempfile.mkdtemp(prefix="softst_", dir=work)
    empty = tempfile.mkdtemp(prefix="softst_empty_", dir=work)
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    app = fe.App(exe, empty)
    app.env["RIFFRIDER_DEPS"] = empty
    app.env["RIFFRIDER_SETTINGS"] = os.path.join(empty, "settings.ini")
    est = ss.Est()
    out = []
    try:
        for name, mk in ss.items(a, tmp):
            npz = os.path.join(work, "soft_%s.npz" % re.sub(r"[^A-Za-z0-9]+", "_", name))
            if not os.path.exists(npz):
                tr = mk()
                mp = fe.map_dump(app, tr, "0:25")
                P, q, cell = ss.map_frames(tr.m, mp)
                sh = ss.share_dump(app, tr.mix_path, 0, 25, tmp)
                tg, tk = ss.true_scores(tr, est.bl, est.bh, est.pans)
                Zm, Zg, Zr = fe.filt_stft(tr.m), fe.filt_stft(tr.g), fe.filt_stft(tr.r)
                pan = fe.mix_pan(Zm)
                pg, pr = (np.abs(Zg) ** 2).sum(-1), (np.abs(Zr) ** 2).sum(-1)
                np.savez_compressed(npz, P=P.astype(np.float32), q=q.astype(np.int8), share=sh.astype(np.float16),
                                    tg=tg.astype(np.float32), tk=tk.astype(np.float32),
                                    pg=pg[:, :KB].astype(np.float32), pr=pr[:, :KB].astype(np.float32),
                                    pgh=pg[:, KB:].sum(), prh=pr[:, KB:].sum(), pan=pan[:, :KB].astype(np.float16))
                print("collected", name, flush=True)
            out.append((name, npz))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
        shutil.rmtree(empty, ignore_errors=True)
    return out, est


def score_mask(z, M, g):
    """M: filter frames x KB in 0..1 (inside weight); bins >= KB get the floor g."""
    m2 = (g + (1 - g) * M) ** 2
    pg, pr = z["pg"], z["pr"]
    tg, trr = pg.sum() + z["pgh"], pr.sum() + z["prh"]
    sg_, sr_ = (m2 * pg).sum() + g * g * z["pgh"], (m2 * pr).sum() + g * g * z["prh"]
    return 10 * np.log10(sg_ / sr_) - 10 * np.log10(tg / trr), 10 * np.log10(sg_ / tg)


def smooth_t(S, T):
    if T == 0:
        return S
    from scipy.ndimage import uniform_filter1d
    return uniform_filter1d(S, size=2 * T + 1, axis=0, mode="nearest")


def box1(est, z):
    P, q, sh = z["P"].astype(np.float64), z["q"].astype(int), z["share"].astype(np.float64)
    eg, ek = est(P, q, sg(4.5 * lg(sh)))
    sp = ss.spots_i6(est, eg, ek)
    return sp[0]


def harm_mask(est, z, ij, ks=(1, 2, 3, 4)):
    i, j = ij
    lo, hi = est.bl[i], est.bh[i]
    pl, ph = est.pans[j]
    f = np.arange(KB) * SR / 2048
    B = np.zeros(KB)
    for k in ks:
        B = np.maximum(B, fe.band_w(f, np.array([lo * k]), np.array([hi * k]))[0])
    PW = fe.pan_w(z["pan"].astype(np.float64), pl, ph)
    return B[None, :] * PW


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--render", default="")
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    sets = {}
    for dev in (True, False):
        data, est = collect(a.exe, a.work, dev)
        sets["dev" if dev else "eval"] = data
    g = fe.G
    grid = list(itertools.product((1.0, 2.0, 3.0, 4.5), (-1.0, -0.5, 0.0, 0.5, 1.0), (0, 2, 4)))
    res = {}
    for sname, data in sets.items():
        for name, npz in data:
            z = dict(np.load(npz))
            nF = z["pg"].shape[0]
            S = share_on_filter(z["share"].astype(np.float64), nF)
            tgm, tkm = z["tg"], z["tk"]
            ij = box1(est, z)
            r = {"box1": (float(tgm[ij]), float(tkm[ij]))}
            sc = np.where(tkm >= -6, tgm, -1e9); oi = np.unravel_index(int(np.argmax(sc)), sc.shape)
            r["boxor"] = (float(tgm[oi]), float(tkm[oi]))
            r["harm"] = score_mask(z, harm_mask(est, z, ij), g)
            r["harm12"] = score_mask(z, harm_mask(est, z, ij, (1, 2)), g)
            for A, b, T in grid:
                r["soft A%g b%+g T%d" % (A, b, T)] = score_mask(z, sg(A * (lg(smooth_t(S, T)) + b)), g)
            ts = z["pg"] / np.maximum(z["pg"] + z["pr"], 1e-30)
            for A, b in ((1.0, 0.0), (2.0, 0.0), (4.5, 0.0)):
                r["irm A%g b%+g" % (A, b)] = score_mask(z, sg(A * (lg(ts) + b)), g)
            res.setdefault(sname, {})[name] = r
    json.dump(res, open(os.path.join(a.work, "soft_results.json"), "w"), indent=1)

    def summ(sname, key):
        v = np.array([res[sname][n][key] for n in res[sname]])
        ok = ((v[:, 1] >= -6) & (v[:, 0] >= 8)).sum()
        return v[:, 0].mean(), v[:, 1].mean(), int(ok), len(v), int((v[:, 1] >= -6).sum())

    keys = list(next(iter(res["dev"].values())).keys())
    # choose on dev: most windows passing (gain >= +8 and keep >= -6), then mean gain among those with mean keep >= -6
    soft = [k for k in keys if k.startswith("soft")]
    best = max(soft, key=lambda k: (summ("dev", k)[2], summ("dev", k)[1] >= -6, summ("dev", k)[0]))
    best_keep = max([k for k in soft if summ("dev", k)[1] >= -6] or soft, key=lambda k: summ("dev", k)[0])
    print("chosen on dev: most passing = %s; best gain with mean keep >= -6 = %s" % (best, best_keep))
    print("| method | dev gain | dev keep | dev pass (+8 & -6) | dev keep>=-6 | eval gain | eval keep | eval pass | eval keep>=-6 |")
    print("|---|---|---|---|---|---|---|---|---|")
    for k in ["box1", "boxor", "harm12", "harm", best, best_keep] + [k for k in keys if k.startswith("irm")]:
        d, e = summ("dev", k), summ("eval", k)
        print("| %s | %+.2f | %.2f | %d of %d | %d | %+.2f | %.2f | %d of %d | %d |" % (k, d[0], d[1], d[2], d[3], d[4], e[0], e[1], e[2], e[3], e[4]))
    print()
    print("all soft settings (dev / eval: gain, keep, pass):")
    for k in soft:
        d, e = summ("dev", k), summ("eval", k)
        print("  %-22s dev %+.2f %.2f %2d   eval %+.2f %.2f %2d" % (k, d[0], d[1], d[2], e[0], e[1], e[2]))
    print()
    print("per eval excerpt: box1 / boxor / %s (gain / keep)" % best)
    for n, r in res["eval"].items():
        print("  %-45s %+.1f/%.1f  %+.1f/%.1f  %+.1f/%.1f" % (n, *r["box1"], *r["boxor"], *r[best]))
    json.dump({"best": best, "best_keep": best_keep}, open(os.path.join(a.work, "soft_choice.json"), "w"))


if __name__ == "__main__":
    main()
