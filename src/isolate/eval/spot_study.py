"""Spot study (round 7 iteration 5, dev-only; never shipped): which box should the map number 1, and how good is
the live readout's estimate? Results: results/spot_study.md.

For every excerpt of the guitar eval set (and, with --dev, 29 windows of 25 s of the same AlbumDB songs outside the
excerpts, the 3 per song where the true guitar is loudest against the rest) every box of the spot grid (SoloMap.cpp
FindSpots: band edges on half semitones from E1 to 11 kHz, 3 to 36 semitones wide; stereo windows on a 0.08 grid, at
least 0.24 wide) is scored twice:
  true   the TRUE stems through a static model of the filter's mask (fit_eval.py rect_oracle_cands: the filter's own
         analysis, sqrt-Hann 2048 / 512, its per-bin stereo position, the band's 1/6-octave and the stereo window's
         0.12 raised-cosine edges, rest -40 dB): gain (guitar-to-rest over the plain mix) and retention (guitar kept).
         Checked against the app's mask: spot 1 within 0.5 dB on most excerpts (the app's (s1) row)
  est    the app's estimate (the arithmetic of SoloMap.cpp EstimateRegionGain: inside 1, soft edges 0.375, rest
         -40 dB) from each bin-frame's guitar share x its power, accumulated per stereo step (0.04) and bin, the
         bin-frames as the map analyzes them (2048 Hann / 1024, stereo position from 3 frames x 3 bins), recomputed here
         from the mix (agrees with the app's dumped spotG to 1e-4). The share variants:
           pooled     the cell's share pooled over the loop (iterations 2 - 4; the map dump's guitarFrac)
           frame      each bin-frame's own learned share (--isolate-share-dump: the trees on every frame)
           frameA     that share sharpened: logistic(A x log-odds), A = 2, 3, 4, ...
           strideS    the trees on every S-th frame only, the frames between interpolated (what the map's quick passes do)
Selection rules for spot 1: the best estimated gain among the boxes whose estimated keep is at least K dB.
The per-track grids are cached in --work (spot_study_*.npz); delete it afterwards.

Usage: evalvenv\\Scripts\\python.exe src\\isolate\\eval\\spot_study.py --exe build\\riffrider.exe --work <tmp dir> [--dev]
"""
import argparse, glob, json, os, re, sys, tempfile, shutil
import numpy as np
import soundfile as sf

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe   # noqa: E402

SR, N, KB, Q = 44100, 2048, 600, 50
EDGE_POW, REST_POW = 0.375, 1e-4


def midi_hz(m):
    return 440.0 * 2 ** ((np.asarray(m, float) - 69) / 12)


def grid_boxes():
    hi_midi = 69 + 12 * np.log2(11000 / 440)
    n = int(np.floor((hi_midi - 28) * 2)) + 1
    bl, bh = [], []
    for i in range(n):
        for w in range(6, 73):
            if i + w >= n:
                break
            bl.append(midi_hz(28 + 0.5 * i)); bh.append(midi_hz(28 + 0.5 * (i + w)))
    pans = [(a * 2 / Q - 1, c * 2 / Q - 1) for a in range(0, Q + 1, 2) for c in range(a + 6, Q + 1, 2)]
    return np.array(bl), np.array(bh), pans


def bin_at(hz):
    return np.clip(np.ceil(np.asarray(hz) / (SR / N)).astype(int), 1, KB)


def est_band_w(bl, bh):
    """Per band the weight of bins 0..KB-1 as SoloMap.cpp BandOf / BandColumn (edges kEdgePow)."""
    e = 2 ** (1 / 12)
    b0, b1, b2, b3 = bin_at(bl / e), bin_at(bl * e), bin_at(bh / e), bin_at(bh * e)
    b1 = np.maximum(b1, b0); b2 = np.maximum(b2, b1); b3 = np.maximum(b3, b2)
    k = np.arange(KB)[None, :]
    W = np.where((k >= b1[:, None]) & (k < b2[:, None]), 1.0, 0.0)
    W += EDGE_POW * (((k >= b0[:, None]) & (k < b1[:, None])) | ((k >= b2[:, None]) & (k < b3[:, None])))
    return W


def est_pan_w(pans):
    h = 0.5 * 0.12 / (2 / Q)
    rq = lambda v: int(np.clip(np.floor(v + 0.5), 0, Q))
    out = np.zeros((len(pans), Q))
    for j, (pl, ph) in enumerate(pans):
        q0, q1 = (pl + 1) / 2 * Q, (ph + 1) / 2 * Q
        a0 = 0 if pl <= -1 else rq(q0 - h); a1 = 0 if pl <= -1 else rq(q0 + h)
        a2 = Q if ph >= 1 else rq(q1 - h); a3 = Q if ph >= 1 else rq(q1 + h)
        a1 = max(a1, a0); a2 = max(a2, a1); a3 = max(a3, a2)
        out[j, a0:a1] = EDGE_POW; out[j, a1:a2] = 1.0; out[j, a2:a3] = EDGE_POW
    return out


def true_scores(tr, bl, bh, pans, Qt=100):
    Zm, Zg, Zr = fe.filt_stft(tr.m), fe.filt_stft(tr.g), fe.filt_stft(tr.r)
    pan = fe.mix_pan(Zm)
    q = np.clip(np.floor((pan + 1) / 2 * Qt).astype(int), 0, Qt - 1)
    pq = -1 + (np.arange(Qt) + 0.5) * 2 / Qt
    nb = Zm.shape[1]
    f = np.arange(nb) * SR / N
    pg_t, pr_t = (np.abs(Zg) ** 2).sum(-1), (np.abs(Zr) ** 2).sum(-1)
    Pg = np.zeros((nb, Qt)); Pr = np.zeros((nb, Qt))
    for b in range(nb):
        Pg[b] = np.bincount(q[:, b], weights=pg_t[:, b], minlength=Qt)
        Pr[b] = np.bincount(q[:, b], weights=pr_t[:, b], minlength=Qt)
    G = fe.G
    tg, trr = Pg.sum(), Pr.sum()
    PW = np.array([fe.pan_w(pq, a, b) for a, b in pans])
    g1, g2 = 2 * G * (1 - G), (1 - G) ** 2
    gain = np.zeros((len(bl), len(pans))); keep = np.zeros_like(gain)
    for i0 in range(0, len(bl), 2000):
        BW = fe.band_w(f, bl[i0:i0 + 2000], bh[i0:i0 + 2000])
        Sg = G * G * tg + g1 * (BW @ (Pg @ PW.T)) + g2 * ((BW * BW) @ (Pg @ (PW ** 2).T))
        Sr = G * G * trr + g1 * (BW @ (Pr @ PW.T)) + g2 * ((BW * BW) @ (Pr @ (PW ** 2).T))
        gain[i0:i0 + 2000] = 10 * np.log10(Sg / Sr) - 10 * np.log10(tg / trr)
        keep[i0:i0 + 2000] = 10 * np.log10(Sg / tg)
    return gain, keep


def map_frames(m, mp):
    """The map's bin-frames from the mix: power, stereo step (kSpotQ), cell (-1 = none); as SoloMap.cpp BuildSoloMap."""
    win = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)
    F, st, C, R = mp["frames"], mp["start"], mp["cols"], mp["rows"]
    idx = st + np.arange(N)[None, :] + 1024 * np.arange(F)[:, None]
    Z = np.fft.rfft(m[idx].astype(np.float64) * win[None, :, None], axis=1)[:, :KB, :]
    pl, pr = np.abs(Z[..., 0]) ** 2, np.abs(Z[..., 1]) ** 2
    sl = np.zeros_like(pl); sr = np.zeros_like(pr)
    for df in (-1, 0, 1):
        ff = np.clip(np.arange(F) + df, 0, F - 1)
        for dk in (-1, 0, 1):
            kk = np.clip(np.arange(KB) + dk, 1, KB - 1)
            sl += pl[ff][:, kk]; sr += pr[ff][:, kk]
    al, ar = np.sqrt(sl), np.sqrt(sr)
    pan = np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-30), 0.0)
    q = np.clip(np.floor((pan + 1) / 2 * Q).astype(int), 0, Q - 1)
    row = np.clip(np.floor((pan + 1) / 2 * R).astype(int), 0, R - 1)
    f = np.arange(KB) * SR / N
    col = np.full(KB, -1)
    col[1:] = np.floor(np.log(f[1:] / mp["loHz"]) / np.log(mp["hiHz"] / mp["loHz"]) * C).astype(int)
    col[(col < 0) | (col >= C)] = -1
    cell = np.where(col[None, :] >= 0, row * C + np.maximum(col, 0)[None, :], -1)
    cell[:, 0] = -1
    return pl + pr, q, cell


class Est:
    def __init__(self):
        self.bl, self.bh, self.pans = grid_boxes()
        self.WB, self.WP = est_band_w(self.bl, self.bh), est_pan_w(self.pans)

    def __call__(self, P, q, S):
        """Estimated gain / keep (bands x pans) from per bin-frame shares S (frames x KB)."""
        k = np.broadcast_to(np.arange(KB)[None, :], P.shape)
        g = np.zeros((Q, KB)); r = np.zeros((Q, KB))
        np.add.at(g, (q[:, 1:], k[:, 1:]), (S * P)[:, 1:])
        np.add.at(r, (q[:, 1:], k[:, 1:]), ((1 - S) * P)[:, 1:])
        gt, rt = g.sum(), r.sum()
        sg = REST_POW * gt + (self.WB @ g.T) @ self.WP.T
        sr = REST_POW * rt + (self.WB @ r.T) @ self.WP.T
        return 10 * np.log10(sg / sr) - 10 * np.log10(gt / rt), 10 * np.log10(sg / gt)


def share_dump(app, path, a, b, tmp):
    f = os.path.join(tmp, "share.bin")
    app.run(["--load", path, "--no-audio", "--isolate-share-dump", "%g:%g=%s" % (a, b, f), "--exit-after", "0.1"])
    F, B, NF = np.fromfile(f, dtype=np.int32, count=3)
    s = np.fromfile(f, dtype=np.float32, offset=12 + 4 * int(F) * int(B) * int(NF))[:F * B].reshape(F, B).astype(np.float64)
    os.remove(f)
    s[:, 0] = 0
    return s


class Win:
    """A 25 s window of a full song as a Track (dev set)."""
    def __init__(self, name, m, g, d):
        self.name, self.m, self.g = name, m.astype(np.float32), g.astype(np.float32)
        self.r = self.m - self.g
        self.dir = d
        os.makedirs(d, exist_ok=True)
        self.mix_path = os.path.join(d, "mix.wav")
        sf.write(self.mix_path, self.m, SR, subtype="FLOAT")


def items(a, work):
    if not a.dev:
        for name in sorted(os.listdir(fe.SET)):
            yield name, lambda name=name: fe.Track(name, work)
        return
    for folder in sorted(os.listdir(fe.RAW)):
        fs = fe.FullSong(folder, work)
        cands = []
        for i in range(int(len(fs.m) / SR // 25)):
            s0 = i * 25 * SR
            if s0 + 25 * SR > len(fs.m) or (s0 < (fs.start + 25) * SR and s0 + 25 * SR > fs.start * SR):
                continue
            eg, er = (fs.g[s0:s0 + 25 * SR].astype(np.float64) ** 2).sum(), (fs.r[s0:s0 + 25 * SR].astype(np.float64) ** 2).sum()
            cands.append((10 * np.log10(eg / er), s0))
        for _, s0 in sorted(cands, reverse=True)[:3]:
            nm = "%s @%ds" % (fs.name, s0 // SR)
            yield nm, lambda nm=nm, s0=s0, fs=fs: Win(nm, fs.m[s0:s0 + 25 * SR], fs.g[s0:s0 + 25 * SR], os.path.join(work, "w"))
        shutil.rmtree(fs.dir, ignore_errors=True)


def collect(a, est):
    work = tempfile.mkdtemp(prefix="spotstudy_")
    empty = tempfile.mkdtemp(prefix="spotstudy_empty_")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    app = fe.App(a.exe, empty)
    app.env["RIFFRIDER_DEPS"] = empty
    out = []
    try:
        for name, mk in items(a, work):
            npz = os.path.join(a.work, "spot_study_%s.npz" % re.sub(r"[^A-Za-z0-9]+", "_", name))
            if not os.path.exists(npz):
                tr = mk()
                mp = fe.map_dump(app, tr, "0:25")
                P, q, cell = map_frames(tr.m, mp)
                sh = share_dump(app, tr.mix_path, 0, 25, work)
                tg, tk = true_scores(tr, est.bl, est.bh, est.pans)
                np.savez_compressed(npz, P=P.astype(np.float32), q=q.astype(np.int8), cell=cell.astype(np.int16), gf=np.array(mp["guitarFrac"]),
                                    share=sh.astype(np.float16), tg=tg.astype(np.float32), tk=tk.astype(np.float32))
                print("collected", name, flush=True)
            out.append((name, npz))
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(empty, ignore_errors=True)
    return out


def variants(z):
    lg = lambda x: np.log(np.clip(x, 1e-4, 1 - 1e-4) / (1 - np.clip(x, 1e-4, 1 - 1e-4)))
    sg = lambda x: 1 / (1 + np.exp(-x))
    cell = z["cell"].astype(int)
    sh = z["share"].astype(np.float64)
    V = {"pooled": np.where(cell >= 0, z["gf"][np.maximum(cell, 0)], 0.0), "frame": sh}
    for A in (2, 3, 4, 4.5, 5):
        V["frame%g" % A] = sg(A * lg(sh))
    F = sh.shape[0]
    for S in (2, 4):
        idx = np.arange(0, F, S)
        if idx[-1] != F - 1:
            idx = np.append(idx, F - 1)
        from scipy.interpolate import interp1d
        V["stride%d_frame4.5" % S] = sg(4.5 * lg(interp1d(idx, sh[idx], axis=0)(np.arange(F))))
    return V


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/riffrider.exe")
    ap.add_argument("--work", required=True)
    ap.add_argument("--dev", action="store_true", help="the dev windows of the full songs instead of the eval excerpts")
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    est = Est()
    data = collect(a, est)
    Ks = (-12, -10, -9, -8.5, -8, -7.5)
    res = {}
    p6 = []
    for name, npz in data:
        z = dict(np.load(npz))
        P, q = z["P"].astype(np.float64), z["q"].astype(int)
        p6.append(float(z["tg"][z["tk"] >= -6].max()))
        for vn, S in variants(z).items():
            eg, ek = est(P, q, S)
            for K in Ks:
                sc = np.where(ek >= K, eg, -1e9)
                i, j = np.unravel_index(int(np.argmax(sc)), sc.shape)
                res.setdefault((vn, K), []).append((z["tg"][i, j], z["tk"][i, j], eg[i, j], ek[i, j]))
    print("%d %s; (p6) on the spot grid %+.2f dB mean" % (len(data), "dev windows" if a.dev else "eval excerpts", np.mean(p6)))
    print("| share | K (dB) | spot 1 gain | spot 1 kept | above +5 dB | min | est gain | est kept | mean est error |")
    print("|---|---|---|---|---|---|---|---|---|")
    for (vn, K), v in sorted(res.items()):
        x = np.array(v)
        print("| %s | %g | %+.2f | %.2f | %d of %d | %+.1f | %+.2f | %.2f | %.2f |" % (vn, K, x[:, 0].mean(), x[:, 1].mean(), (x[:, 0] > 5).sum(), len(x), x[:, 0].min(),
                                                                                   x[:, 2].mean(), x[:, 3].mean(), np.abs(x[:, 2] - x[:, 0]).mean()))


if __name__ == "__main__":
    main()
