"""Isolate solo, frequency handles only: "Fit to the solo" against the frequency-only ceiling (dev-only; never shipped).

Every excerpt of the guitar eval set (25 s, true isolated guitar stem): the TRUE stems go through the app's
own mask (--isolate-batch: the mask the app computes, applied to guitar.wav and to rest = mixture - guitar).
Stereo window off, guitar stem off, rest level -40 dB (the default) in every row.

  GRR gain   guitar-to-rest energy ratio of the output minus that of the plain mix (dB; higher = more isolation)
  retention  guitar energy kept (dB; 0 = all of it)
  SI-SDR     scale-invariant SDR of the processed mix against the TRUE, unprocessed guitar (dB): rewards
             isolation AND keeping the whole guitar (a thin band scores low)
  (first and last second skipped)

Rows
  (a)  ours: "Fit to the solo", one click, the whole excerpt as the loop (--isolate-fit 0:25): the guitar
       listener (2 s pieces of the loop, no stem, no stereo window); its wall time to the first and the final result
  (a1) ours: the listener's first result (one 2 s piece, --isolate-pieces 1): what the handles show after ~3 s
  (a0) ours: Fit to the solo with NO model (--isolate-finder off: what a fresh install gets before any song was split;
       the learned guitar share of the mix, GuitarShare.cpp); (a0e) the same run with an EMPTY private models folder
       (must give the same band); (a0h) (a0) with its tone-keeping option, Keep harmonics (the kept notes' other partials,
       since round 6 iteration 6 weighted by that fit's guitar share per cell over time: harmshare=0:25, what the panel
       does after the fit)
  (a0n) ours: "Played notes" after the no-model fit (--isolate-played: the fit's best band that holds the loop's notes)
  (a0p) the previous no-model fit (--prev-exe, e.g. 3a106cc: the single learned share of round 6 iteration 5)
  (ah) ours: the fit with "Keep harmonics" on (the kept notes' other harmonics at -18 dB)
  (a+) ours: the fit with "Fuller tone" on (the fit then optimizes for that mask)
  (l)  ours: "Note range" after the fit (lowest to highest note the loop's guitar plays often)
  (b)  ours: "Lead guitar solo" preset with the excerpt looped (it fits, = (a)); (b0) the preset without a loop
  (c)  a simulated user from the fit with Snap on: at most 10 semitone nudges of the two handles (any split);
       the best reachable band (ranked with the true stems by a model of the mask, the 6 best measured by the app)
  (d)  frequency-only ORACLE: the best single band per track, fine grid (1/8 semitone, both handles free, up to
       three octaves wide) ranked with the true stems by the model, the 6 best measured exactly by the app
  (df) the oracle restricted to bands that contain at least one of the guitar's TRUE played fundamentals (below):
       the ceiling for a band "on the played notes"
  (e)  the reference build (--ref-exe) with its Lead guitar solo preset (250 Hz - 3.15 kHz; the preset has not changed
       since 943ec2c, so any reference build since then gives the same numbers)
  (f)  plain 200 Hz - 5 kHz band-pass (4th-order Butterworth, zero phase)
  (p)  frequency x stereo-position ORACLE (round 7): the best rectangle per track (band and stereo window, what a region
       on the solo map applies), ranked with the true stems by a model of the mask that includes the filter's own stereo
       position per bin (3 frames x 3 bins of the mix, sqrt-Hann 2048 / 512, the stereo window's soft edge), coarse grid
       (1/4 semitone, stereo edges every 0.05) then fine around the 20 best (1/16 semitone, 0.0125), the 6 best and (d)'s
       band measured exactly by the app; (p) >= (d) by construction (the whole width is one of the rectangles)
  (p6) round 7 iteration 5: the same oracle restricted to rectangles that keep at least -6 dB of the guitar (a box that
       keeps the guitar's tone; the bar the player's box is held to since iteration 5): the model's keep must be at least
       -5.8, -5.2, -4.6 or -4.0 dB on the coarse and the fine grid (the model reads about 0.5 dB more keep than the app's
       mask), the 6 best of each measured by the app, the best measured box with a measured keep of at least -6 dB counts

  (s1) the solo map's spot 1 (round 7 iteration 2, SoloMap.h): the box the map numbers 1 ("where the guitar sounds most
       alone", from the built-in learned share, NO model: an empty models folder), applied as the region (--isolate-spot 1):
       what a player gets by clicking the 1 on a fresh install. (s3) the best of the three numbered spots (a player who
       clicks each and keeps the one that sounds most like the solo). (ss1) spot 1 with the song split (the app's own
       guitar stem as the map's highlight, --isolate-map-stem). All with the whole excerpt as the loop.

Solo map legibility (round 7, rows "map"): the app's own map of the loop (--isolate-map-dump: frequency x stereo
position cells, the displayed guitar highlight), the loop = the whole excerpt (0:25). Per cell the truth is "the TRUE
guitar stem is louder than the rest there" (the cells recomputed here from the mix independently of the app: 2048 Hann /
1024, each bin's stereo position from 3 frames x 3 bins, one semitone x 0.08 per cell); cells within 50 dB of the
loudest (what the map shows) count. ROC AUC of the highlight against that truth, with NO model (an EMPTY models folder:
the built-in learned guitar share) and with the song split (the guitar stem the app's own separation made for this
excerpt, --stems-batch output in C:/dev/deps/riffrider/_eval/native_std/guitar, given by --isolate-map-stem); "ready" =
the first highlight the map shows (readySeconds), "final" = after the second pass. Also (info) a 13 s loop 6:19 of each
excerpt, where the contrast against the rest of the song outside the loop applies, with and without that contrast.
Iteration 3: how VISIBLE the highlight is, not only how it ranks (AUC is blind to a faint or an all-amber map): the share
of the guitar-dominant visible cells the map paints at least half amber (the view's smoothstep hue of (h - 0.15) / 0.45
at least 0.5, i.e. h >= 0.375) against the share of the other visible cells painted so, for the displayed highlight
(per-loop stretch of the no-model share) and for the share on the fixed scale the map used before (iteration 2, the
same as `guitarFrac` with the whole excerpt as the loop). And (info, --full-songs) the contrast against the rest of the
song on the 10 FULL AlbumDB songs behind the excerpts (their grouped stems in media/stemseval/_raw summed, scaled to
the excerpt; loop = the excerpt and a 13 s loop inside it, the rest of the song outside): ROC AUC of the share alone,
of the share weighted as iteration 2 did (x10^(clip(contrast, 0, 6) / 60)) and of the contrast alone.
--refresh-map: keep every row of an earlier <out>/fit_eval.json and re-measure only the map rows (map, s1, s3, ss1, and
since iteration 5 p6, the readout and the pixel AUC).

Iteration 5 rows: (p6) above; the live readout (the map's estimate of a box's gain, what the readout shows while a box is
drawn: EstimateRegionGain, from the --isolate-report regionEstimate of that box) against the true gain for the three
spots and the (p6) box of each excerpt; and the PIXEL AUC: the amber measured on a screenshot of the whole app window
at 1600x900 in the fresh-load state (map_pixels.py: --load, --loop 0:25, --isolate-panel open and nothing else; the map
as the real panel lays it out with its guidance), no model and with the app's guitar stem (--isolate-map-stem).
Iteration 6 checks: the map layout on every whole-window screenshot (map_pixels.layout_problems: no spot number over
another spot or number, spot 1's caption over neither, boxes at least 6 px apart), and every spot above the plain mix
keeping at least -12 dB of the guitar (strict; the spots now number one to three).
Iteration 7: the layout check also fails a caption that does not read as number 1's (more than 8 px from it, or another
number or box within 10 px of being as near) and a readout callout over a spot's box.
Iteration 8: the layout also in five more states per excerpt (layout_states: fresh load with the Bigger map; a box being
drawn with the live readout, as the drag leaves it and with its high edge selected (the key hint), normal and Bigger):
the key hint, the readout, the box, the spots, their numbers and the caption never share space.

True played notes: multi-pitch analysis of the TRUE guitar stem (CQT, 8 harmonics, up to 5 notes per frame by
iterative harmonic subtraction); a note counts when it is one of the frame's notes in at least 8 % of the active
frames. "In band" = its fundamental lies between the handles; "named" = the readout lists it as a loop note in the band.

Usage:  evalvenv\\Scripts\\python.exe src\\isolate\\eval\\fit_eval.py --exe build\\riffrider.exe --ref-exe <943ec2c riffrider.exe>
            --cache <private RIFFRIDER_CACHE with the models junction> --out src\\isolate\\eval\\results
"""
import argparse, json, os, shutil, subprocess, tempfile, time
import sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))   # map_pixels next to it, also under python -I
import librosa
import numpy as np
import soundfile as sf
import scipy.signal as ss

SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
SR = 44100
SKIP = SR
AMOUNT = -40.0
G = 10 ** (AMOUNT / 20)
EDGE = 1 / 6
db = lambda v: 10 * np.log10(max(v, 1e-30))


class App:
    def __init__(self, exe, cache):
        self.exe = os.path.abspath(exe)
        self.env = dict(os.environ, RIFFRIDER_CACHE=cache)
        self.env["RIFFMASTER_CACHE"] = cache   # names-check: legacy (the reference build reads its pre-rename variable)

    def run(self, args, timeout=900):
        p = subprocess.run([self.exe] + args, capture_output=True, text=True, env=self.env, timeout=timeout)
        if p.returncode != 0:
            raise RuntimeError("riffrider %s -> %d\n%s" % (" ".join(args), p.returncode, p.stderr[-3000:]))
        return p.stderr


def cut(x):
    return x[SKIP:len(x) - SKIP].astype(np.float64)


def sisdr(est, ref):
    e, r = cut(est).ravel(), cut(ref).ravel()
    a = np.dot(e, r) / max(np.dot(r, r), 1e-30)
    t = a * r
    return db(np.dot(t, t) / max(np.dot(e - t, e - t), 1e-30))


class Track:
    def __init__(self, name, work):
        self.name = name
        d = os.path.join(SET, name)
        self.mix_path = os.path.join(d, "mixture.wav")
        self.m, _ = sf.read(self.mix_path, dtype="float32")
        self.g, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float32")
        self.r = self.m - self.g
        self.dir = os.path.join(work, "t%d" % (abs(hash(name)) % 10 ** 8))
        os.makedirs(self.dir, exist_ok=True)
        self.gp, self.rp = os.path.join(self.dir, "guitar.wav"), os.path.join(self.dir, "rest.wav")
        sf.write(self.gp, self.g, SR, subtype="FLOAT")
        sf.write(self.rp, self.r, SR, subtype="FLOAT")
        self.eg, self.er = float((cut(self.g) ** 2).sum()), float((cut(self.r) ** 2).sum())
        self.grr_in = db(self.eg / self.er)
        # model of the mask: long-term power per STFT bin (2048 / 512, Hann) of guitar and rest
        f, _, Zg = ss.stft(cut(self.g).T, fs=SR, window="hann", nperseg=2048, noverlap=1536, boundary=None, padded=False)
        _, _, Zr = ss.stft(cut(self.r).T, fs=SR, window="hann", nperseg=2048, noverlap=1536, boundary=None, padded=False)
        self.f = f
        self.pg = (np.abs(Zg) ** 2).sum(axis=(0, 2))
        self.pr = (np.abs(Zr) ** 2).sum(axis=(0, 2))

    def score(self, gout, rout):
        eg, er = float((cut(gout) ** 2).sum()), float((cut(rout) ** 2).sum())
        if er <= 0 or eg <= 0:
            raise RuntimeError("silent output (%s): guitar %g, rest %g, lengths %d %d" % (self.name, eg, er, len(gout), len(rout)))
        return dict(grr_gain=db(eg / er) - self.grr_in, keep=db(eg / self.eg), sisdr=sisdr(gout + rout, self.g))


def batch(app, tr, specs):
    out = {}
    specs = list(dict.fromkeys(specs))
    for i0 in range(0, len(specs), 24):
        chunk = specs[i0:i0 + 24]
        lines, files = [], []
        for j, sp in enumerate(chunk):
            go, ro = os.path.join(tr.dir, "o%d_g.wav" % j), os.path.join(tr.dir, "o%d_r.wav" % j)
            lines.append("%s | %s=%s ; %s=%s" % (sp, tr.gp, go, tr.rp, ro))
            files.append((sp, go, ro))
        bf = os.path.join(tr.dir, "batch.txt")
        open(bf, "w", encoding="utf-8").write("\n".join(lines) + "\n")
        app.run(["--load", tr.mix_path, "--no-audio", "--isolate-batch", bf, "--exit-after", "0.1"])
        for sp, go, ro in files:
            g, _ = sf.read(go, dtype="float32")
            r, _ = sf.read(ro, dtype="float32")
            out[sp] = tr.score(g, r)
            os.remove(go)
            os.remove(ro)
    return out


def spec(lo, hi, extra=""):
    return "f=%.4f-%.4f,amount=%g%s" % (lo, hi, AMOUNT, extra)


def band_w(f, lo, hi, e=EDGE):
    lf = np.log2(np.maximum(f, 1e-9))
    a = np.clip((lf - (np.log2(lo)[..., None] - e / 2)) / e, 0, 1)
    b = np.clip(((np.log2(hi)[..., None] + e / 2) - lf) / e, 0, 1)
    w = 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))
    return np.where(f > 0, w, 0.0)


def model_scores(tr, lo, hi):
    """GRR gain (dB) of bands (arrays lo, hi) by the static-mask model."""
    H2 = (G + (1 - G) * band_w(tr.f, np.asarray(lo, float), np.asarray(hi, float))) ** 2
    return 10 * np.log10((H2 @ tr.pg) / (H2 @ tr.pr)) - db(tr.pg.sum() / tr.pr.sum())


def oracle_cands(tr, top=6):
    grid = 40.0 * 2 ** (np.arange(0, int(96 * np.log2(10000 / 40)) + 1) / 96)   # 1/8 semitone
    best = []
    for i, lo in enumerate(grid[:-1]):
        his = grid[i + 1:i + 8 * 36 + 1]   # at least 1/8 semitone wide (a zero-width band is not a valid spec)
        g = model_scores(tr, np.full(len(his), lo), his)
        j = int(np.argmax(g))
        best.append((float(g[j]), lo, float(his[j])))
        # keep a few runners-up from this lo too
    best.sort(key=lambda c: -c[0])
    return best[:top]


def true_notes(g, min_share=0.08):
    """The guitar's played notes (MIDI) from the TRUE stem: per frame up to 5 notes by iterative harmonic subtraction."""
    y = g.mean(axis=1)
    C = np.abs(librosa.cqt(y, sr=SR, hop_length=1024, fmin=librosa.note_to_hz("C2"), n_bins=12 * 8, bins_per_octave=12)) ** 2
    en = C.sum(0)
    act = np.where(en > en.max() * 1e-3)[0]
    nn = 36 + np.arange(12 * 5)          # C2 .. B6
    off = [int(round(12 * np.log2(h))) for h in range(1, 9)]
    cnt = np.zeros(len(nn))
    for t in act:
        c = C[:, t].copy()
        first = None
        for _ in range(5):
            sal = np.array([sum(0.85 ** h * c[k + o] for h, o in enumerate(off) if k + o < c.size) for k in range(len(nn))])
            sal *= c[:len(nn)] > 0.02 * c.max()
            k = int(np.argmax(sal))
            first = first or sal[k]
            if sal[k] < 0.15 * first:
                break
            cnt[k] += 1
            for o in off:
                if k + o < c.size:
                    c[k + o] *= 0.1
    share = cnt / max(len(act), 1)
    return [(int(nn[k]), float(share[k])) for k in range(len(nn)) if share[k] >= min_share]


def note_hz(m):
    return 440.0 * 2 ** ((m - 69) / 12)


def fund_oracle_cands(tr, notes, top=6):
    """Best bands (1/8 semitone grid) that contain at least one of `notes`' fundamentals."""
    grid = 40.0 * 2 ** (np.arange(0, int(96 * np.log2(10000 / 40)) + 1) / 96)
    fh = np.array([note_hz(m) for m, _ in notes])
    best = []
    for i, lo in enumerate(grid[:-1]):
        his = grid[i + 1:i + 8 * 36 + 1]   # at least 1/8 semitone wide (a zero-width band is not a valid spec)
        ok = ((lo <= fh[None, :]) & (his[:, None] >= fh[None, :])).any(1)
        if not ok.any():
            continue
        g = np.where(ok, model_scores(tr, np.full(len(his), lo), his), -1e9)
        j = int(np.argmax(g))
        best.append((float(g[j]), lo, float(his[j])))
    best.sort(key=lambda c: -c[0])
    return best[:top]


def named_notes(readout):
    """Loop notes the readout names as inside the band ("Loop notes in the band: D4 E4; overtones of ...")."""
    if not readout.startswith("Loop notes in the band:"):
        return []
    return readout.split(":", 1)[1].split(";")[0].replace("...", "").split()


def nudge_cands(tr, lo, hi, top=6, budget=10):
    m_lo, m_hi = 69 + 12 * np.log2(lo / 440), 69 + 12 * np.log2(hi / 440)
    c = []
    for dl in range(-budget, budget + 1):
        for dh in range(-(budget - abs(dl)), budget - abs(dl) + 1):
            a, b = round(m_lo) + dl, round(m_hi) + dh
            if b < a:
                continue
            c.append((440 * 2 ** ((a - 69) / 12), 440 * 2 ** ((b - 69) / 12), abs(dl) + abs(dh)))
    g = model_scores(tr, [x[0] for x in c], [x[1] for x in c])
    order = np.argsort(-g)[:top]
    return [(float(g[k]),) + c[k] for k in order]


def eq_baseline(tr):
    sos = ss.butter(4, [200, 5000], btype="bandpass", fs=SR, output="sos")
    # zero phase (forward-backward): a causal filter's phase shift alone would cost it ~20 dB of SI-SDR
    return tr.score(ss.sosfiltfilt(sos, tr.g.astype(np.float64), axis=0), ss.sosfiltfilt(sos, tr.r.astype(np.float64), axis=0))


def fit(app, tr, extra, more=()):
    rep = os.path.join(tr.dir, "fit.json")
    t0 = time.time()
    args = ["--load", tr.mix_path, "--no-audio", "--isolate-fit", "0:25"] + list(more) + ["--isolate-report", rep, "--exit-after", "0.1"]
    if extra:
        args[3:3] = ["--isolate", extra]
    for attempt in range(3):   # a report read back empty (seen once on Windows) is run again
        if os.path.exists(rep):
            os.remove(rep)
        t0 = time.time()
        app.run(args)
        try:
            j = json.load(open(rep, encoding="utf-8"))
            break
        except (OSError, ValueError):
            if attempt == 2:
                raise
    j["fit"]["wall"] = time.time() - t0
    return j


SEP = r"C:/dev/deps/riffrider/_eval/native_std/guitar"
PAN_EDGE = 0.12


def pan_w(p, lo, hi):
    """The filter's stereo window weight (IsolateFilter.cpp PanWeight), p any shape, lo / hi scalars."""
    a = np.ones_like(p) if lo <= -1 else np.clip((p - (lo - PAN_EDGE / 2)) / PAN_EDGE, 0, 1)
    b = np.ones_like(p) if hi >= 1 else np.clip(((hi + PAN_EDGE / 2) - p) / PAN_EDGE, 0, 1)
    return 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))


def filt_stft(x):
    """The filter's analysis: sqrt-Hann 2048, frame k centered on sample k x 512 (frames with k x 512 inside the scored part)."""
    N, H = 2048, 512
    w = np.sqrt(0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N))
    xp = np.concatenate([np.zeros((N, 2)), x.astype(np.float64), np.zeros((N, 2))])
    ks = np.arange((SKIP + H - 1) // H, (len(x) - SKIP) // H + 1)
    idx = (ks * H - N // 2 + N)[:, None] + np.arange(N)[None, :]
    return np.fft.rfft(xp[idx] * w[None, :, None], axis=1)        # K x 1025 x 2


def mix_pan(Zm):
    """Stereo position per bin and frame as the filter measures it: 3 frames x 3 bins of channel power."""
    from scipy.ndimage import uniform_filter
    pl, pr = np.abs(Zm[..., 0]) ** 2, np.abs(Zm[..., 1]) ** 2
    sl, sr = uniform_filter(pl, size=(3, 3), mode="nearest"), uniform_filter(pr, size=(3, 3), mode="nearest")
    al, ar = np.sqrt(sl), np.sqrt(sr)
    return np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-30), 0.0)


def rect_spec(lo, hi, pl, ph):
    if pl <= -1 and ph >= 1:
        return spec(lo, hi)
    return spec(lo, hi, ",pan=%.4f..%.4f" % (pl, ph))


def rect_oracle_cands(tr, top=6, Q=100, min_keep=None):
    """Best rectangles (band x stereo window) by the static-mask model with the filter's own stereo position per bin.
    min_keep (dB): only rectangles whose modeled guitar retention is at least that ((p6), iteration 5)."""
    Zm, Zg, Zr = filt_stft(tr.m), filt_stft(tr.g), filt_stft(tr.r)
    pan = mix_pan(Zm)
    q = np.clip(np.floor((pan + 1) / 2 * Q).astype(int), 0, Q - 1)
    pq = -1 + (np.arange(Q) + 0.5) * 2 / Q
    nb = Zm.shape[1]
    f = np.arange(nb) * SR / 2048
    use = f <= 11000
    fb = f[use]
    pg_t, pr_t = (np.abs(Zg) ** 2).sum(-1), (np.abs(Zr) ** 2).sum(-1)       # K x bins
    Pg = np.zeros((nb, Q)); Pr = np.zeros((nb, Q))
    for b in range(nb):
        Pg[b] = np.bincount(q[:, b], weights=pg_t[:, b], minlength=Q)
        Pr[b] = np.bincount(q[:, b], weights=pr_t[:, b], minlength=Q)
    Pg_tot, Pr_tot = Pg.sum(), Pr.sum()
    grr0 = db(Pg_tot / Pr_tot)
    Pgu, Pru = Pg[use], Pr[use]
    Pg_hi, Pr_hi = Pg[~use].sum(), Pr[~use].sum()   # above 11 kHz: always outside every band

    def scores(BW, PW):
        """BW: bands x used bins, PW: pairs x Q -> gain (bands x pairs); -inf where the modeled keep is below min_keep."""
        g1, g2 = 2 * G * (1 - G), (1 - G) ** 2
        A1g, A2g = Pgu @ PW.T, Pgu @ (PW ** 2).T
        A1r, A2r = Pru @ PW.T, Pru @ (PW ** 2).T
        Sg = G * G * Pg_tot + g1 * (BW @ A1g) + g2 * ((BW * BW) @ A2g)
        Sr = G * G * Pr_tot + g1 * (BW @ A1r) + g2 * ((BW * BW) @ A2r)
        out = 10 * np.log10(Sg / Sr) - grr0
        if min_keep is not None:
            out = np.where(10 * np.log10(Sg / Pg_tot) >= min_keep, out, -np.inf)
        return out

    # coarse: 1/4 semitone bands (up to three octaves) x stereo windows on a 0.05 grid
    grid = 40.0 * 2 ** (np.arange(0, int(48 * np.log2(10000 / 40)) + 1) / 48)
    bl, bh = [], []
    for i in range(len(grid) - 1):
        for j in range(i + 1, min(len(grid), i + 4 * 36 + 1)):
            bl.append(grid[i]); bh.append(grid[j])
    bl, bh = np.array(bl), np.array(bh)
    BW = band_w(fb, bl, bh).astype(np.float32)
    v = np.round(np.arange(-1, 1.0001, 0.05), 4)
    pairs = [(x, y) for x in v for y in v if y - x >= 0.1 - 1e-9]
    PW = np.array([pan_w(pq, x, y) for x, y in pairs], dtype=np.float32)
    cands = []
    for c0 in range(0, len(pairs), 64):
        S = scores(BW, PW[c0:c0 + 64])
        flat = np.argsort(-S, axis=None)[:40]
        for fi in flat:
            bi, pi = np.unravel_index(fi, S.shape)
            if np.isfinite(S[bi, pi]):
                cands.append((float(S[bi, pi]), bl[bi], bh[bi]) + pairs[c0 + pi])
    cands.sort(key=lambda c: -c[0])
    # fine: around the 20 best, 1/16 semitone and 0.0125 stereo steps
    fine = []
    seen = set()
    for c in cands[:20]:
        _, lo, hi, x, y = c
        dl = 2 ** (np.arange(-8, 9) / (12 * 16))
        fl, fh = [], []
        for a_ in lo * dl:
            for b_ in hi * dl:
                if b_ > a_ * 2 ** (1 / 96):
                    fl.append(a_); fh.append(b_)
        fl, fh = np.array(fl), np.array(fh)
        BWf = band_w(fb, fl, fh)
        dv = np.arange(-4, 5) * 0.0125
        fp = sorted({(round(max(-1.0, x + d1), 4), round(min(1.0, y + d2), 4)) for d1 in dv for d2 in dv if (y + d2) - (x + d1) >= 0.08})
        PWf = np.array([pan_w(pq, a_, b_) for a_, b_ in fp])
        S = scores(BWf, PWf)
        bi, pi = np.unravel_index(int(np.argmax(S)), S.shape)
        if not np.isfinite(S[bi, pi]):
            continue
        key = (round(fl[bi], 2), round(fh[bi], 2)) + fp[pi]
        if key not in seen:
            seen.add(key)
            fine.append((float(S[bi, pi]), float(fl[bi]), float(fh[bi])) + fp[pi])
    fine.sort(key=lambda c: -c[0])
    return fine[:top]


def map_cells(tr, mp):
    """The map's cells recomputed from the mix (independent of the app): per cell mix / true guitar / true rest power."""
    N, H, B = 2048, 1024, 600
    win = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N)
    F, st, C, R = mp["frames"], mp["start"], mp["cols"], mp["rows"]
    idx = st + np.arange(N)[None, :] + H * np.arange(F)[:, None]

    def stft(x):
        return np.fft.rfft(x[idx].astype(np.float64) * win[None, :, None], axis=1)[:, :B, :]
    Zm = stft(tr.m)
    pl, pr = np.abs(Zm[..., 0]) ** 2, np.abs(Zm[..., 1]) ** 2
    from scipy.ndimage import uniform_filter
    sl = uniform_filter(pl[:, 1:], size=(3, 3), mode="nearest")
    sr = uniform_filter(pr[:, 1:], size=(3, 3), mode="nearest")
    al, ar = np.sqrt(sl), np.sqrt(sr)
    pan = np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-30), 0.0)
    f = np.arange(1, B) * SR / N
    col = np.floor(np.log(f / mp["loHz"]) / np.log(mp["hiHz"] / mp["loHz"]) * C).astype(int)
    row = np.clip(np.floor((pan + 1) / 2 * R).astype(int), 0, R - 1)
    ok = np.broadcast_to(((col >= 0) & (col < C))[None, :], pan.shape)
    cell = np.where(ok, row * C + np.clip(col, 0, C - 1)[None, :], -1)
    m = cell >= 0
    acc = lambda v: np.bincount(cell[m], weights=v[m], minlength=C * R)
    pg = (np.abs(stft(tr.g)) ** 2).sum(-1)[:, 1:]
    prr = (np.abs(stft(tr.r)) ** 2).sum(-1)[:, 1:]
    return acc(pl[:, 1:] + pr[:, 1:]), acc(pg), acc(prr)


def map_dump(app, tr, loop, extra=()):
    j = os.path.join(tr.dir, "map.json")
    if os.path.exists(j):
        os.remove(j)
    app.run(["--load", tr.mix_path, "--no-audio", "--loop", loop, "--isolate-map-dump", j] + list(extra) + ["--exit-after", "0.1"])
    return json.load(open(j, encoding="utf-8"))


def amber(h):
    """The map view's hue for a highlight value (IsolateMapView.cpp buildImage: smoothstep of (h - 0.15) / 0.45)."""
    t = np.clip((np.asarray(h, dtype=np.float64) - 0.15) / 0.45, 0, 1)
    return t * t * (3 - 2 * t)


def map_amber(tr, mp, key="highlight", cells=None):
    """Share of the guitar-dominant visible cells painted at least half amber, and of the other visible cells."""
    E, EG, ER = cells if cells is not None else map_cells(tr, mp)
    vis = E > E.max() * 10 ** (-mp["visibleDb"] / 10)
    y = (EG > ER)[vis]
    a = amber(np.array(mp[key], dtype=np.float64)[vis]) >= 0.5
    return float(a[y].mean()) if y.any() else float("nan"), float(a[~y].mean()) if (~y).any() else float("nan")


def map_auc(tr, mp, key="highlight", cells=None):
    from sklearn.metrics import roc_auc_score
    E, EG, ER = cells if cells is not None else map_cells(tr, mp)
    vis = E > E.max() * 10 ** (-mp["visibleDb"] / 10)
    y = (EG > ER)[vis]
    h = np.array(mp[key], dtype=np.float64)[vis]
    ea = np.array(mp["energy"], dtype=np.float64)
    agree = float(np.max(np.abs(ea - E)) / max(E.max(), 1e-30))   # the app's cells against ours (relative to the loudest)
    auc = float(roc_auc_score(y, h)) if 0 < y.sum() < len(y) else float("nan")
    return auc, int(vis.sum()), int(y.sum()), agree


def map_rows(app_empty, app, tr, stems_dir):
    out = {}
    m0 = map_dump(app_empty, tr, "0:25")
    c0 = map_cells(tr, m0)
    out["auc_nomodel"], out["cells"], out["guitar_cells"], out["cell_agree"] = map_auc(tr, m0, cells=c0)
    # iteration 3: how much of the guitar the map paints amber (displayed) and on the fixed scale of iteration 2
    out["amber_g"], out["amber_o"] = map_amber(tr, m0, cells=c0)
    out["amber_fixed_g"], out["amber_fixed_o"] = map_amber(tr, m0, "guitarFrac", cells=c0)
    out["auc_nomodel_ready"] = map_auc(tr, m0, "readyHighlight")[0]
    out["source_nomodel"] = m0["source"]
    out["energy_s"], out["ready_s"], out["final_s"] = m0["firstSeconds"], m0["readySeconds"], m0["seconds"]
    stem = os.path.join(stems_dir, tr.name, "guitar.wav")
    m1 = map_dump(app, tr, "0:25", ["--isolate-map-stem", stem])
    c1 = map_cells(tr, m1)
    out["auc_stem"] = map_auc(tr, m1, cells=c1)[0]
    out["amber_stem_g"], out["amber_stem_o"] = map_amber(tr, m1, cells=c1)
    out["source_stem"] = m1["source"]
    out["stem_s"] = m1["seconds"]
    # info: a 13 s loop inside the excerpt (the rest of the excerpt is "outside the loop"), contrast on / off
    tr13 = tr   # the same files: the map's cells come from the dump's own start and frames
    m2 = map_dump(app_empty, tr13, "6:19")
    m3 = map_dump(app_empty, tr13, "6:19", ["--isolate-map-contrast", "off"])
    c2 = map_cells(tr13, m2)
    out["auc_13s"], out["auc_13s_nocontrast"] = map_auc(tr13, m2, cells=c2)[0], map_auc(tr13, m3)[0]
    out["amber_13s_g"], out["amber_13s_o"] = map_amber(tr13, m2, cells=c2)
    out["ready_13s"], out["final_13s"] = m2["readySeconds"], m2["seconds"]
    # iteration 2: the numbered spots (no model / with the stem) and the spot search's wall time
    out["spots_nomodel"], out["spots_stem"] = m0.get("spots", []), m1.get("spots", [])
    out["spot_s"] = m0.get("spotSeconds", 0.0)
    return out


RAW = r"C:/dev/deps/riffrider/media/stemseval/_raw/albumdb_grouped"


class FullSong:
    """A full AlbumDB song behind an excerpt: its grouped stems summed and scaled like the excerpt (checked against it)."""
    def __init__(self, folder, work):
        import glob
        title = folder[3:].replace("'", "")
        self.name = next(n for n in os.listdir(SET) if n.startswith("AlbumDB - ") and n[10:].replace("'", "")[:12] == title[:12])
        meta = json.load(open(os.path.join(SET, self.name, "meta.json"), encoding="utf-8"))
        sj = json.load(open(os.path.join(RAW, folder, "stems.json"), encoding="utf-8"))
        g = 10 ** (meta["gain_db"] / 20) / sj.get("gain", 1.0)
        mix, gt = None, None
        for f in sorted(glob.glob(os.path.join(RAW, folder, "*.flac"))):
            x, _ = sf.read(f, dtype="float32")
            if x.ndim == 1:
                x = np.stack([x, x], 1)
            if mix is None:
                mix = x.copy()
            else:
                k = min(len(mix), len(x))
                mix = mix[:k] + x[:k]
            if os.path.basename(f) == "guitar.flac":
                gt = x
        self.m = mix * g
        self.g = gt[:len(mix)] * g
        self.r = self.m - self.g
        self.start = float(meta["excerpt_start_s"])
        ex, _ = sf.read(os.path.join(SET, self.name, "mixture.wav"), dtype="float32")
        s0 = int(round(self.start * SR))
        self.err = float(np.abs(self.m[s0 + SR:s0 + len(ex) - SR] - ex[SR:-SR]).max())
        self.dir = os.path.join(work, "full%d" % (abs(hash(self.name)) % 10 ** 8))
        os.makedirs(self.dir, exist_ok=True)
        self.mix_path = os.path.join(self.dir, "mix.wav")
        sf.write(self.mix_path, self.m, SR, subtype="FLOAT")


def full_song_rows(app_empty, work):
    """Info: the contrast against the rest of the song on the full songs (see the module docstring)."""
    from sklearn.metrics import roc_auc_score
    out = []
    for folder in sorted(os.listdir(RAW)):
        fs = FullSong(folder, work)
        row = dict(track=fs.name, excerpt_err=fs.err, seconds=len(fs.m) / SR)
        for tag, a, b in (("25", fs.start, fs.start + 25), ("13", fs.start + 6, fs.start + 19)):
            mp = map_dump(app_empty, fs, "%g:%g" % (a, b))
            E, EG, ER = map_cells(fs, mp)
            vis = E > E.max() * 10 ** (-mp["visibleDb"] / 10)
            y = (EG > ER)[vis]
            gf = np.array(mp["guitarFrac"])[vis]
            con = np.array(mp["contrast"])[vis] if mp.get("contrast") else np.zeros(len(gf))
            lo = con >= 6.0
            row[tag] = dict(auc_share=float(roc_auc_score(y, gf)), auc_i2=float(roc_auc_score(y, gf * 10 ** (np.clip(con, 0, 6) / 60))),
                            auc_x2=float(roc_auc_score(y, gf * 10 ** (np.clip(con, 0, 9) / 30))), auc_contrast=float(roc_auc_score(y, con)),
                            auc_shown=float(roc_auc_score(y, np.array(mp["highlight"])[vis])), louder=float(lo.mean()),
                            louder_guitar=float(y[lo].mean()) if lo.any() else float("nan"), guitar=float(y.mean()), ready=mp["readySeconds"])
        print("%-40s full song %.0f s (excerpt match %.1e): AUC share %.3f, i2 weighting %.3f, contrast alone %.3f" % (
            fs.name, row["seconds"], fs.err, row["25"]["auc_share"], row["25"]["auc_i2"], row["25"]["auc_contrast"]), flush=True)
        shutil.rmtree(fs.dir, ignore_errors=True)
        out.append(row)
    return out


def region_estimate(app, tr, rect, extra=()):
    """The live readout's estimate for a rectangle: the map of 0:25 with that region, --isolate-report regionEstimate."""
    lo, hi, pl, ph = rect
    j = os.path.join(tr.dir, "region.json")
    app.run(["--load", tr.mix_path, "--no-audio", "--loop", "0:25", "--isolate-map", "--isolate-region=%.4f-%.4f@%.4f..%.4f" % (lo, hi, pl, ph),
             "--isolate-report", j] + list(extra) + ["--exit-after", "0.1"])
    return json.load(open(j, encoding="utf-8"))["regionEstimate"]


def spec_rect(sp):
    f = sp.split(",")[0][2:].split("-")
    pan = sp.split("pan=")[1].split("..") if "pan=" in sp else ("-1", "1")
    return float(f[0]), float(f[1]), float(pan[0]), float(pan[1])


def p6_row(app, tr):
    """(p6): the oracle among rectangles that keep at least -6 dB of the guitar. The model's keep runs about 0.5 dB above
    the app's measured one, so the candidates come from several model floors (-5.8 .. -4.0 dB) and the best MEASURED box
    with a measured keep of at least -6 dB counts."""
    pc = []
    for floor in (-5.8, -5.2, -4.6, -4.0):
        pc += rect_oracle_cands(tr, min_keep=floor)
    psc = batch(app, tr, [rect_spec(*c[1:]) for c in pc])
    ok = {k: v for k, v in psc.items() if v["keep"] >= -6.0}
    if not ok:
        return None
    k6 = max(ok, key=lambda k: ok[k]["grr_gain"])
    return dict(ok[k6], spec=k6)


def pixel_rows(app_empty, app, tr, stems_dir):
    """Pixel AUC on the whole app window in the fresh-load state (map_pixels.py), no model and with the guitar stem."""
    import map_pixels
    out = {}
    stem = os.path.join(stems_dir, tr.name, "guitar.wav")
    for tag, a_, extra in (("nomodel", app_empty, []), ("stem", app, ["--isolate-map-stem", stem])):
        shot, rep, dump = (os.path.join(tr.dir, "%s_%s" % (tag, x)) for x in ("shot.png", "report.json", "map.json"))
        a_.run(["--load", tr.mix_path, "--loop", "0:25", "--isolate-panel", "open", "--window", "1600x900", "--screenshot", shot,
                "--isolate-report", rep, "--no-audio"] + extra + ["--exit-after", "0.1"])
        a_.run(["--load", tr.mix_path, "--no-audio", "--loop", "0:25", "--isolate-map-dump", dump, "--exit-after", "0.1"] + extra)
        r = map_pixels.pixel_auc(tr.name, shot, rep, dump, work=tr.dir, tr=tr)
        out["auc_pixels_" + tag] = r["auc_pixels"]
        out["plot_" + tag] = r["plot"]
        out["guiding_" + tag] = r["guiding"]
        out["layout_" + tag] = r["layout_problems"]   # iteration 6: [] = no crowding
        out["spots_shown_" + tag] = r["spots_shown"]
        for f in (shot, rep, dump):
            os.remove(f)
    out.update(layout_states(app_empty, tr))
    return out


# Iteration 8: the map's layout in every state a player meets (no model, whole window at 1600x900): fresh load with the
# Bigger map, and a box being drawn with the live readout (the drag of the iteration 7 verifier's repro, 900 Hz at -0.35 to
# 2.4 kHz at +0.3 in 12 moves), as the drag leaves it and with its high edge selected for fine-adjust (the key hint shown),
# in the normal and the Bigger map. Each state's map_pixels.layout_problems ([] = nothing shares space).
LAYOUT_DRAG = "900@-0.35>2400@0.3:12"
LAYOUT_STATES = {
    "freshbig": ["--isolate-map-big", "on"],
    "drag": ["--isolate-map-drag", LAYOUT_DRAG, "--isolate-map-readout", "on"],
    "dragedge": ["--isolate-map-drag", LAYOUT_DRAG, "--isolate-map-readout", "on", "--isolate-map-keys", "high"],
    "dragbig": ["--isolate-map-big", "on", "--isolate-map-drag", LAYOUT_DRAG, "--isolate-map-readout", "on"],
    "dragedgebig": ["--isolate-map-big", "on", "--isolate-map-drag", LAYOUT_DRAG, "--isolate-map-readout", "on", "--isolate-map-keys", "high"],
}


def layout_states(app_empty, tr):
    import map_pixels
    out = {}
    for tag, extra in LAYOUT_STATES.items():
        shot, rep = (os.path.join(tr.dir, "L%s_%s" % (tag, x)) for x in ("shot.png", "report.json"))
        app_empty.run(["--load", tr.mix_path, "--loop", "0:25", "--isolate-panel", "open", "--window", "1600x900", "--screenshot", shot,
                       "--isolate-report", rep, "--no-audio"] + extra + ["--exit-after", "0.1"])
        lay = json.load(open(rep, encoding="utf-8"))["layout"]
        out["layout_" + tag] = map_pixels.layout_problems(lay)
        out["shown_" + tag] = {k: bool(lay.get(k)) for k in ("readout", "hint", "box", "caption")}
        for f in (shot, rep):
            if os.path.exists(f):
                os.remove(f)
    return out


def map_and_spot_rows(app_empty, app, tr, row, stems_dir):
    row["map"] = map_rows(app_empty, app, tr, stems_dir)
    # iteration 5: (p6), the pixel AUC, the live readout against the truth (spots and the (p6) box)
    # (p6) depends only on the mask (unchanged since round 6): an earlier run's box and scores are kept, its readout re-measured
    p6 = {k: v for k, v in row["p6"].items() if k != "est"} if "p6" in row and "spec" in row["p6"] else p6_row(app, tr)
    if p6:
        row["p6"] = p6
        row["p6"]["est"] = region_estimate(app_empty, tr, spec_rect(p6["spec"]))
    row["map"].update(pixel_rows(app_empty, app, tr, stems_dir))
    # (s1) / (s3) / (ss1): the map's numbered spots applied as the region
    sp0, sps = row["map"]["spots_nomodel"], row["map"]["spots_stem"]
    sspecs = [rect_spec(x["lowHz"], x["highHz"], x["panLo"], x["panHi"]) for x in sp0 + sps[:1]]
    if sspecs:
        ssc = batch(app, tr, sspecs)
        v = [dict(ssc[rect_spec(x["lowHz"], x["highHz"], x["panLo"], x["panHi"])], spec=rect_spec(x["lowHz"], x["highHz"], x["panLo"], x["panHi"]),
                  est=x["gainDb"], est_keep=x.get("keepDb")) for x in sp0]
        if v:
            row["s1"] = v[0]
            row["s3"] = max(v, key=lambda x: x["grr_gain"])
            row["spots"] = v
        if sps:
            k1 = rect_spec(sps[0]["lowHz"], sps[0]["highHz"], sps[0]["panLo"], sps[0]["panHi"])
            row["ss1"] = dict(ssc[k1], spec=k1, est=sps[0]["gainDb"])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/riffrider.exe")
    ap.add_argument("--ref-exe", required=True)
    ap.add_argument("--prev-exe", default="", help="the previous build for row (a0p) (its no-model fit)")
    ap.add_argument("--cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--tracks", default="")
    ap.add_argument("--resume", action="store_true", help="keep the tracks already in <out>/fit_eval.json")
    ap.add_argument("--fast", action="store_true", help="only the no-model rows (a0, a0e, a0h), (d), (df), (e), (f), (p), map")
    ap.add_argument("--carry", default="", help="with --fast: copy the listener rows (a, a1, ah, a+, l, b, c, a0p) of each track from "
                    "this earlier fit_eval.json (their code path did not change); the table marks them as carried")
    ap.add_argument("--stems-dir", default=SEP, help="the app's own guitar stems of the excerpts (<dir>/<track>/guitar.wav)")
    ap.add_argument("--refresh-map", action="store_true", help="keep the rows of <out>/fit_eval.json, re-measure only map, s1, s3, ss1")
    ap.add_argument("--full-songs", action="store_true", help="also the contrast study on the full AlbumDB songs (fullsong_contrast.json)")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="fiteval_")
    # A full drive once left header-only WAVs behind (the app now fails such a write and exits non-zero):
    # refuse to start without room for a batch of float WAVs (24 specs x 2 files x ~9 MB per track).
    free = shutil.disk_usage(work).free
    if free < 1 << 30:
        shutil.rmtree(work, ignore_errors=True)
        raise SystemExit("fit_eval: only %.0f MB free on the drive of %s; need at least 1 GB" % (free / 2 ** 20, work))
    app, ref = App(a.exe, a.cache), App(a.ref_exe, a.cache)
    prev = App(a.prev_exe, a.cache) if a.prev_exe else None
    empty = tempfile.mkdtemp(prefix="fiteval_empty_")    # a private cache with NO models folder content
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    app_empty = App(a.exe, empty)
    # a fresh install: no prepared models AND no local checkpoint to prepare them from (the dev deps folder has
    # one, which the app would otherwise convert into the empty folder)
    app_empty.env["RIFFRIDER_DEPS"] = empty
    app_empty.env.pop("RIFFRIDER_MODEL_DIR", None)
    # one untimed launch first: the first start of a freshly built exe (scanned by the antivirus, its pages cold) made
    # the first excerpt's map 2-3x slower than every later run (energy map 0.19 s instead of 0.05 s), and in the
    # --refresh-map order the first excerpt's map is the first thing timed
    app_empty.run(["--load", os.path.join(SET, sorted(os.listdir(SET))[0], "mixture.wav"), "--no-audio", "--loop", "0:25", "--isolate-map", "--exit-after", "0.1"])
    names = sorted(os.listdir(SET)) if not a.tracks else a.tracks.split(";")
    rows = []
    jp = os.path.join(a.out, "fit_eval.json")
    if a.resume and os.path.exists(jp):
        rows = [r for r in json.load(open(jp, encoding="utf-8")) if r["track"] in names]
    done = {r["track"] for r in rows}
    try:
        if a.refresh_map:
            rows = [r for r in json.load(open(jp, encoding="utf-8")) if r["track"] in names]
            for row in rows:
                tr = Track(row["track"], work)
                map_and_spot_rows(app_empty, app, tr, row, a.stems_dir)
                mp = row["map"]
                print("%-40s map AUC no model %.3f (ready %.3f, %.2f s), stems %.3f; half amber guitar %.2f other %.2f (fixed scale %.2f / %.2f); s1 %+.1f" % (
                    tr.name, mp["auc_nomodel"], mp["auc_nomodel_ready"], mp["ready_s"], mp["auc_stem"], mp["amber_g"], mp["amber_o"],
                    mp["amber_fixed_g"], mp["amber_fixed_o"], row["s1"]["grr_gain"] if "s1" in row else float("nan")), flush=True)
                row["map_refreshed"] = os.path.basename(os.path.dirname(os.path.abspath(a.exe)))
                json.dump(rows, open(jp, "w"), indent=1)
            done = set(names)
        if a.full_songs:
            fsr = full_song_rows(app_empty, work)
            json.dump(fsr, open(os.path.join(a.out, "fullsong_contrast.json"), "w"), indent=1)
        for name in names:
            if name in done:
                continue
            tr = Track(name, work)
            row = dict(track=name, grr_mix=tr.grr_in)
            tn = true_notes(tr.g)
            row["true_notes"] = tn
            # (a0) no model: the listener off, and the same run with an empty models folder
            fj0 = fit(app, tr, "", ["--isolate-finder", "off"])
            l0, h0 = fj0["fit"]["lowHz"], fj0["fit"]["highHz"]
            fje = fit(app_empty, tr, "")
            fjn = fit(app, tr, "", ["--isolate-finder", "off", "--isolate-played"])
            lpn, hpn = fjn["params"]["lowHz"], fjn["params"]["highHz"]
            row["played"] = dict(lowHz=lpn, highHz=hpn, band=fjn["band"], notesInBand=fjn["notesInBand"])
            innp = [m for m, _ in tn if lpn <= note_hz(m) <= hpn]
            namedp = named_notes(fjn["notesInBand"])
            row["fund_played"] = dict(in_band=innp, named=[librosa.midi_to_note(m, unicode=False) for m in innp if librosa.midi_to_note(m, unicode=False) in namedp])
            if prev:
                fjp = fit(prev, tr, "", ["--isolate-finder", "off"])
                row["fit_prev"] = dict(lowHz=fjp["fit"]["lowHz"], highHz=fjp["fit"]["highHz"])
            row["fit_spectrum"] = dict(lowHz=l0, highHz=h0, seconds=fj0["fit"]["seconds"], firstSeconds=fj0["fit"].get("firstSeconds", fj0["fit"]["seconds"]),
                                       wall=fj0["fit"]["wall"], source=fj0["fit"]["source"],
                                       band=fj0["band"], notesInBand=fj0["notesInBand"], harmNotes=fj0["params"]["harmNotes"],
                                       harmFollowsGuitar=bool(fj0.get("harmFollowsGuitar")))
            row["fit_empty"] = dict(lowHz=fje["fit"]["lowHz"], highHz=fje["fit"]["highHz"], source=fje["fit"]["source"], seconds=fje["fit"]["seconds"])
            inb = [m for m, _ in tn if l0 <= note_hz(m) <= h0]
            named = named_notes(fj0["notesInBand"])
            row["fund"] = dict(in_band=inb, named=[librosa.midi_to_note(m, unicode=False) for m in inb if librosa.midi_to_note(m, unicode=False) in named])
            hn0 = fj0["params"]["harmNotes"]
            # the panel after a no-model fit of 0:25: Keep harmonics weighted by that fit's guitar share over time
            h0spec = spec(l0, h0, ",harm=on" + (",notes=" + "+".join(str(n) for n in hn0) if hn0 else "") +
                          (",harmshare=0:25" if fj0.get("harmFollowsGuitar") else ""))
            oc = oracle_cands(tr)
            fc = fund_oracle_cands(tr, tn) if tn else []
            specs = [spec(l0, h0), spec(fje["fit"]["lowHz"], fje["fit"]["highHz"]), h0spec, "preset=lead,amount=%g" % AMOUNT, spec(lpn, hpn)]
            if prev:
                specs.append(spec(row["fit_prev"]["lowHz"], row["fit_prev"]["highHz"]))
            specs += [spec(c[1], c[2]) for c in oc] + [spec(c[1], c[2]) for c in fc]
            if not a.fast:
                fj = fit(app, tr, "")
                lo, hi = fj["fit"]["lowHz"], fj["fit"]["highHz"]
                lj = fit(app, tr, "", ["--isolate-line"])
                ll, lh = lj["params"]["lowHz"], lj["params"]["highHz"]
                row["fit"] = dict(lowHz=lo, highHz=hi, band=fj["band"], notesInBand=fj["notesInBand"], source=fj["fit"]["source"],
                                  seconds=fj["fit"]["seconds"], firstSeconds=fj["fit"]["firstSeconds"], pieces=fj["fit"]["pieces"],
                                  wall=fj["fit"]["wall"], estGainDb=fj["fit"]["estGainDb"], notes=[n["note"] for n in fj["fit"]["notes"]])
                fj1 = fit(app, tr, "", ["--isolate-pieces", "1"])
                l1, h1 = fj1["fit"]["lowHz"], fj1["fit"]["highHz"]
                row["fit_first"] = dict(lowHz=l1, highHz=h1, seconds=fj1["fit"]["seconds"])
                hn = fj["params"]["harmNotes"]
                hspec = spec(lo, hi, ",harm=on" + (",notes=" + "+".join(str(n) for n in hn) if hn else ""))
                row["fit_harm"] = dict(notes=hn)
                fj2 = fit(app, tr, "fuller=on,amount=%g" % AMOUNT)
                lo2, hi2 = fj2["fit"]["lowHz"], fj2["fit"]["highHz"]
                row["fit_fuller"] = dict(lowHz=lo2, highHz=hi2)
                pj = os.path.join(tr.dir, "preset.json")
                app.run(["--load", tr.mix_path, "--no-audio", "--loop", "0:25", "--isolate-preset", "lead", "--isolate-report", pj, "--exit-after", "0.1"])
                pp = json.load(open(pj, encoding="utf-8"))["params"]
                nc = nudge_cands(tr, lo, hi)
                specs += [spec(lo, hi), spec(lo2, hi2, ",fuller=on"), spec(pp["lowHz"], pp["highHz"]), spec(l1, h1), hspec, spec(ll, lh)]
                specs += [spec(c[1], c[2]) for c in nc]
            sc = batch(app, tr, specs)
            row["a0"] = sc[spec(l0, h0)]
            row["a0e"] = sc[spec(fje["fit"]["lowHz"], fje["fit"]["highHz"])]
            row["a0h"] = sc[h0spec]
            row["a0n"] = sc[spec(lpn, hpn)]
            if prev:
                row["a0p"] = sc[spec(row["fit_prev"]["lowHz"], row["fit_prev"]["highHz"])]
            row["b0"] = sc["preset=lead,amount=%g" % AMOUNT]
            ko = max((spec(c[1], c[2]) for c in oc), key=lambda k: sc[k]["grr_gain"])
            row["d"] = dict(sc[ko], spec=ko)
            if fc:
                kf = max((spec(c[1], c[2]) for c in fc), key=lambda k: sc[k]["grr_gain"])
                row["df"] = dict(sc[kf], spec=kf)
            else:
                row["df"] = dict(row["d"])
            if not a.fast:
                row["a"] = sc[spec(lo, hi)]
                row["a_fuller"] = sc[spec(lo2, hi2, ",fuller=on")]
                row["a1"] = sc[spec(l1, h1)]
                row["a_harm"] = sc[hspec]
                row["l"] = dict(sc[spec(ll, lh)], lowHz=ll, highHz=lh)
                row["b"] = dict(sc[spec(pp["lowHz"], pp["highHz"])], lowHz=pp["lowHz"], highHz=pp["highHz"])
                kn = max([spec(c[1], c[2]) for c in nc] + [spec(lo, hi)], key=lambda k: sc[k]["grr_gain"])
                nn = next((c[3] for c in nc if spec(c[1], c[2]) == kn), 0)
                row["c"] = dict(sc[kn], spec=kn, nudges=nn)
            # (p) frequency x stereo-position oracle: model candidates + (d)'s band, measured exactly
            pc = rect_oracle_cands(tr)
            pspecs = [rect_spec(*c[1:]) for c in pc]
            psc = batch(app, tr, pspecs)
            psc[row["d"]["spec"]] = {k: row["d"][k] for k in ("grr_gain", "keep", "sisdr")}
            kp = max(psc, key=lambda k: psc[k]["grr_gain"])
            row["p"] = dict(psc[kp], spec=kp)
            # the solo map: AUC of the highlight against true guitar dominance per cell, the spots applied
            map_and_spot_rows(app_empty, app, tr, row, a.stems_dir)
            row["e"] = batch(ref, tr, ["preset=lead,amount=%g" % AMOUNT])["preset=lead,amount=%g" % AMOUNT]
            row["f"] = eq_baseline(tr)
            if a.carry and a.fast:
                old = next((r for r in json.load(open(a.carry, encoding="utf-8")) if r["track"] == name), None)
                if old:
                    for k in ("a", "a1", "a_harm", "a_fuller", "l", "b", "c", "a0p", "fit", "fit_first", "fit_harm", "fit_fuller", "fit_prev"):
                        if k in old:
                            row[k] = old[k]
                    row["carried"] = os.path.basename(os.path.dirname(os.path.abspath(a.carry))) + "/" + os.path.basename(a.carry)
            rows.append(row)
            rows.sort(key=lambda r: names.index(r["track"]))
            mp = row["map"]
            print("%-40s map AUC no model %.3f (ready %.3f, %.2f s), stems %.3f; (p) %+5.1f %s" % (
                name, mp["auc_nomodel"], mp["auc_nomodel_ready"], mp["ready_s"], mp["auc_stem"], row["p"]["grr_gain"], row["p"]["spec"]), flush=True)
            print("%-40s a0 %+5.1f (%s, %.2f s; empty models %s) a0h %+5.1f  a %s  d %+5.1f  df %+5.1f  e %+5.1f  f %+5.1f  true in band %s" % (
                name, row["a0"]["grr_gain"], fj0["band"], fj0["fit"]["seconds"], fje["fit"]["source"], row["a0h"]["grr_gain"],
                "%+5.1f" % row["a"]["grr_gain"] if "a" in row else "-", row["d"]["grr_gain"], row["df"]["grr_gain"],
                row["e"]["grr_gain"], row["f"]["grr_gain"], row["fund"]), flush=True)
            json.dump(rows, open(os.path.join(a.out, "fit_eval.json"), "w"), indent=1)
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(empty, ignore_errors=True)
    write_table(rows, a.out)


ROWS = [("a0", "(a0) ours: Fit to the solo, NO model (listener off; a fresh install)"),
        ("a0e", "(a0e) ours: the same, models folder EMPTY"),
        ("a0h", "(a0h) ours: (a0) with its tone-keeping option (Keep harmonics)"),
        ("a0n", "(a0n) ours: Played notes after the no-model fit"),
        ("a0p", "(a0p) the previous no-model fit (one learned share, 3a106cc)"),
        ("a", "(a) ours: Fit to the solo, one click, with the guitar listener"), ("a1", "(a1) ours: its first result (one 2 s piece)"),
        ("a_harm", "(ah) ours: (a) with Keep harmonics"), ("a_fuller", "(a+) ours: Fit to the solo with Fuller tone"),
        ("l", "(l) ours: Note range after the fit"),
        ("b", "(b) ours: Lead guitar solo preset, excerpt looped"), ("b0", "(b0) ours: Lead guitar solo preset, no loop"),
        ("c", "(c) snap user, <= 10 semitone nudges from the fit"), ("d", "(d) frequency-only oracle (reference)"),
        ("df", "(df) frequency-only oracle, band must hold a true played fundamental"),
        ("e", "(e) reference build, Lead guitar solo preset"), ("f", "(f) plain 200 Hz - 5 kHz band-pass"),
        ("p", "(p) frequency x stereo-position oracle (best rectangle)"),
        ("p6", "(p6) the same oracle, boxes that keep at least -6 dB of the guitar"),
        ("s1", "(s1) ours: the map's spot 1 clicked, NO model (a fresh install)"),
        ("s3", "(s3) ours: the best of the map's spots (up to 3), NO model (a player who tries each)"),
        ("ss1", "(ss1) ours: the map's spot 1 with the song split (guitar stem)")]


def write_table(rows, out):
    have = lambda k: all(k in r for r in rows)
    m = lambda k, f: float(np.mean([r[k][f] for r in rows]))
    n = len(rows)
    a0, d = m("a0", "grr_gain"), m("d", "grr_gain")
    g0 = np.array([r["a0"]["grr_gain"] for r in rows])
    wide = 3.0
    beat0 = sum(1 for r in rows if r["a0"]["grr_gain"] >= r["e"]["grr_gain"] + wide and r["a0"]["grr_gain"] >= r["f"]["grr_gain"] + wide)
    fund = sum(1 for r in rows if r["fund"]["in_band"])
    named = sum(1 for r in rows if r["fund"]["named"])
    same_empty = sum(1 for r in rows if abs(r["fit_empty"]["lowHz"] - r["fit_spectrum"]["lowHz"]) < 1e-6
                     and abs(r["fit_empty"]["highHz"] - r["fit_spectrum"]["highHz"]) < 1e-6)
    tmax = max(r["fit_spectrum"]["seconds"] for r in rows)
    t1max = max(r["fit_spectrum"].get("firstSeconds", r["fit_spectrum"]["seconds"]) for r in rows)
    fundn = sum(1 for r in rows if r.get("fund_played", {}).get("in_band"))
    namedn = sum(1 for r in rows if r.get("fund_played", {}).get("named"))
    checks = [
        ("(a0) mean within 3 dB of (d)", d - a0 <= 3.0, "%+.2f vs %+.2f dB" % (a0, d)),
        ("(a0) mean at least +10 dB", a0 >= 10.0, "%+.2f dB" % a0),
        ("(a0) min above +5 dB", g0.min() > 5.0, "%+.2f dB" % g0.min()),
        ("(a0) beats (e) and (f) by >= 3 dB on >= 11 of %d" % n, beat0 >= 11, "%d of %d" % (beat0, n)),
        ("(a0) band holds a true played fundamental on >= 11 of %d" % n, fund >= 11, "%d of %d" % (fund, n)),
        ("(a0) readout names a true fundamental in the band on >= 11 of %d" % n, named >= 11, "%d of %d" % (named, n)),
        ("(a0) same band with the models folder empty", same_empty == n, "%d of %d" % (same_empty, n)),
        ("(a0h) mean retention >= (d)'s", m("a0h", "keep") >= m("d", "keep"), "%.2f vs %.2f dB" % (m("a0h", "keep"), m("d", "keep"))),
        ("(a0h) mean SI-SDR >= (d)'s", m("a0h", "sisdr") >= m("d", "sisdr"), "%.2f vs %.2f dB" % (m("a0h", "sisdr"), m("d", "sisdr"))),
        ("(a0h) mean gain at least +8 dB", m("a0h", "grr_gain") >= 8.0, "%+.2f dB" % m("a0h", "grr_gain")),
        ("no-model fit final under 3 s per excerpt", tmax < 3.0, "max %.2f s" % tmax),
        ("no-model fit first handles under 0.5 s per excerpt", t1max < 0.5, "max %.2f s" % t1max),
    ]
    info = []
    if have("a0n"):
        info = [("(a0n) Played notes: band holds a true played fundamental", "%d of %d" % (fundn, n)),
                ("(a0n) Played notes: readout names a true fundamental in the band", "%d of %d" % (namedn, n)),
                ("(a0n) Played notes: mean gain / retention / SI-SDR", "%+.2f / %.2f / %.2f dB" % (m("a0n", "grr_gain"), m("a0n", "keep"), m("a0n", "sisdr")))]
    if have("a0p"):
        info.append(("(a0) vs the previous no-model fit (a0p), mean gain", "%+.2f vs %+.2f dB" % (a0, m("a0p", "grr_gain"))))
    if have("a"):
        checks.append(("(a) mean at least +13.0 dB", m("a", "grr_gain") >= 13.0, "%+.2f dB" % m("a", "grr_gain")))
    if have("map"):
        am = np.array([r["map"]["auc_nomodel"] for r in rows])
        amr = np.array([r["map"]["auc_nomodel_ready"] for r in rows])
        ast = np.array([r["map"]["auc_stem"] for r in rows])
        rmax = max(r["map"]["ready_s"] for r in rows)
        checks += [("map: no-model mean AUC at least 0.80 (final highlight)", am.mean() >= 0.80, "%.3f" % am.mean()),
                   ("map: no-model AUC at least 0.75 on >= 11 of %d (final)" % n, (am >= 0.75).sum() >= 11, "%d of %d (min %.3f)" % ((am >= 0.75).sum(), n, am.min())),
                   ("map: no-model mean AUC at least 0.80 (first highlight, as shown when ready)", amr.mean() >= 0.80, "%.3f" % amr.mean()),
                   ("map: no-model AUC at least 0.75 on >= 11 of %d (first highlight)" % n, (amr >= 0.75).sum() >= 11, "%d of %d (min %.3f)" % ((amr >= 0.75).sum(), n, amr.min())),
                   ("map: with stems mean AUC at least 0.90", ast.mean() >= 0.90, "%.3f (min %.3f)" % (ast.mean(), ast.min())),
                   ("map: guitar highlight ready under 1 s per excerpt (25 s loop)", rmax < 1.0, "max %.2f s" % rmax)]
        info.append(("map: finished (second pass) per excerpt, max", "%.2f s" % max(r["map"]["final_s"] for r in rows)))
        if all("amber_g" in r["map"] for r in rows):
            ag = np.array([r["map"]["amber_g"] for r in rows])
            ao = np.array([r["map"]["amber_o"] for r in rows])
            checks += [("map visibility (no model): guitar-dominant cells painted at least half amber, mean at least 0.70", ag.mean() >= 0.70,
                        "%.2f (other cells %.2f)" % (ag.mean(), ao.mean())),
                       ("map visibility (no model): at least half of the guitar-dominant cells half amber on >= 12 of %d" % n, (ag >= 0.5).sum() >= 12,
                        "%d of %d (min %.2f)" % ((ag >= 0.5).sum(), n, ag.min())),
                       ("map visibility (no model): other cells half amber at most 0.60 on every excerpt (no all-amber map)", ao.max() <= 0.60,
                        "max %.2f" % ao.max())]
            info += [("map visibility, the fixed color scale of iteration 2 (no model): guitar / other cells half amber, mean",
                      "%.2f / %.2f (min guitar %.2f, max other %.2f)" % (np.mean([r["map"]["amber_fixed_g"] for r in rows]), np.mean([r["map"]["amber_fixed_o"] for r in rows]),
                                                                       min(r["map"]["amber_fixed_g"] for r in rows), max(r["map"]["amber_fixed_o"] for r in rows))),
                     ("map visibility with stems: guitar / other cells half amber, mean", "%.2f / %.2f" % (np.mean([r["map"]["amber_stem_g"] for r in rows]),
                                                                                              np.mean([r["map"]["amber_stem_o"] for r in rows]))),
                     ("map visibility, 13 s loop 6:19 (no model): guitar / other cells half amber, mean", "%.2f / %.2f" % (
                         np.mean([r["map"]["amber_13s_g"] for r in rows]), np.mean([r["map"]["amber_13s_o"] for r in rows])))]
        info.append(("map: 13 s loop 6:19, no model, mean AUC with / without the contrast measured against the rest of the excerpt (since iteration 3 it does not weigh the highlight)",
                     "%.3f / %.3f" % (np.mean([r["map"]["auc_13s"] for r in rows]), np.mean([r["map"]["auc_13s_nocontrast"] for r in rows]))))
        info.append(("map: 13 s loop, highlight ready / finished, max", "%.2f / %.2f s" % (max(r["map"]["ready_13s"] for r in rows), max(r["map"]["final_13s"] for r in rows))))
    if have("p"):
        info.append(("(p) frequency x stereo oracle vs (d) frequency-only oracle vs (a0), mean gain",
                     "%+.2f vs %+.2f vs %+.2f dB" % (m("p", "grr_gain"), d, a0)))
    if have("p6"):
        info.append(("(p6) oracle that keeps at least -6 dB vs (p) vs (d) vs (a0), mean gain (retention)",
                     "%+.2f (%.2f) vs %+.2f (%.2f) vs %+.2f vs %+.2f dB" % (m("p6", "grr_gain"), m("p6", "keep"), m("p", "grr_gain"), m("p", "keep"), d, a0)))
    if have("map") and all("auc_pixels_nomodel" in r["map"] for r in rows):
        px = np.array([r["map"]["auc_pixels_nomodel"] for r in rows])
        pxs = np.array([r["map"]["auc_pixels_stem"] for r in rows])
        checks.append(("map: no-model PIXEL AUC (amber measured on the whole-window screenshot, fresh load) mean at least 0.78", px.mean() >= 0.78,
                       "%.3f (>= 0.75 on %d of %d, min %.3f)" % (px.mean(), (px >= 0.75).sum(), n, px.min())))
        info.append(("map: PIXEL AUC with stems, mean", "%.3f (min %.3f)" % (pxs.mean(), pxs.min())))
    if have("map") and all("layout_dragedge" in r["map"] for r in rows):   # iteration 8
        st = ["layout_" + k for k in LAYOUT_STATES]
        bad = [(r["track"], k[7:], r["map"][k]) for r in rows for k in st if r["map"][k]]
        hint = sum(r["map"]["shown_" + k]["hint"] for r in rows for k in ("dragedge", "dragedgebig"))
        ro = sum(r["map"]["shown_" + k]["readout"] for r in rows for k in LAYOUT_STATES if k.startswith("drag"))
        checks.append(("map layout in every state (no model, 1600x900; iteration 8): fresh load with the Bigger map, a box being drawn with the "
                       "live readout, and with its edge selected (key hint), normal and Bigger: the hint, the readout, the box, the spots, "
                       "numbers and caption never share space", not bad and hint == 2 * n,
                       "%d of %d states clear; key hint shown in %d of %d edge-selected states, readout in %d of %d drawing states%s"
                       % (len(st) * n - len(bad), len(st) * n, hint, 2 * n, ro, 4 * n, "".join("; %s (%s): %s" % (t, k, ", ".join(p)) for t, k, p in bad))))
    if have("map") and all("layout_nomodel" in r["map"] for r in rows):   # iteration 6
        bad = [(r["track"], r["map"]["layout_nomodel"]) for r in rows if r["map"]["layout_nomodel"]]
        checks.append(("map layout (whole window at 1600x900, fresh load, no model): no number over another spot or number, the caption over "
                       "neither, boxes at least 6 px apart; iteration 7: the caption within 8 px of number 1 and no other number or box within "
                       "10 px of being as near, on every excerpt", not bad,
                       "%d of %d clear%s" % (n - len(bad), n, "".join("; %s: %s" % (t, ", ".join(p)) for t, p in bad))))
        info.append(("map: spots shown per excerpt (no model)", " ".join(str(r["map"]["spots_shown_nomodel"]) for r in rows)))
    if have("s1"):
        s1 = np.array([r["s1"]["grr_gain"] for r in rows])
        k1 = np.array([r["s1"]["keep"] for r in rows])
        s3 = np.array([r["s3"]["grr_gain"] for r in rows])
        checks += [("(s1) map spot 1, no model: mean at least +11.3 dB (the no-model Fit to the solo of 8d37abd)", s1.mean() >= 11.3, "%+.2f dB" % s1.mean()),
                   ("(s1) mean retention no worse than -9 dB (keeps the tone, iteration 5)", k1.mean() >= -9.0, "%.2f dB (min %.2f)" % (k1.mean(), k1.min())),
                   ("(s1) above +5 dB on >= 12 of %d" % n, (s1 > 5).sum() >= 12, "%d of %d (min %+.2f dB)" % ((s1 > 5).sum(), n, s1.min())),
                   ]
        if have("p6"):   # iteration 5: the bar is the oracle that keeps the tone, (p6); (p) is info
            checks.append(("(s1) mean within 3 dB of (p6), the oracle that keeps at least -6 dB", m("p6", "grr_gain") - s1.mean() <= 3.0,
                           "%+.2f vs %+.2f dB" % (s1.mean(), m("p6", "grr_gain"))))
        info.append(("(s1) vs (p), the unrestricted oracle (keeps %.1f dB)" % m("p", "keep"), "%+.2f vs %+.2f dB" % (s1.mean(), m("p", "grr_gain"))))
        if have("p6"):
            info.append(("(s1) vs (p6), the oracle that keeps at least -6 dB of the guitar", "%+.2f vs %+.2f dB (gap %.2f)" % (s1.mean(), m("p6", "grr_gain"), m("p6", "grr_gain") - s1.mean())))
            e_sp = [abs(x["est"] - x["grr_gain"]) for r in rows for x in r["spots"]]
            e_p6 = [abs(r["p6"]["est"]["gainDb"] - r["p6"]["grr_gain"]) for r in rows if r["p6"].get("est")]
            allv = e_sp + e_p6
            checks.append(("live readout: isolation estimate within 4 dB of the true gain on average (the spots and the (p6) boxes)", np.mean(allv) < 4.0,
                           "%.2f dB (spots %.2f over %d, (p6) %.2f over %d; spot 1 %.2f)" % (np.mean(allv), np.mean(e_sp), len(e_sp), np.mean(e_p6), len(e_p6),
                                                                                 np.mean([abs(r["s1"]["est"] - r["s1"]["grr_gain"]) for r in rows]))))
            sk = [abs(x["est_keep"] - x["keep"]) for r in rows for x in r["spots"] if x.get("est_keep") is not None]
            pk = [abs(r["p6"]["est"]["keepDb"] - r["p6"]["keep"]) for r in rows if r["p6"].get("est")]
            if sk:
                info.append(("live readout: guitar-kept estimate, mean error (spots / (p6) boxes)", "%.2f / %.2f dB" % (np.mean(sk), np.mean(pk))))
        allsp = [x for r in rows for x in r.get("spots", [])]
        checks.append(("every spot isolates (true gain above 0 dB) and none keeps less than -12 dB of the guitar (iteration 6)",
                       all(x["grr_gain"] > 0 and x["keep"] >= -12 for x in allsp),
                       "%d spots: %d below 0 dB, %d under -12 dB kept; spots 2 and 3 mean %+.2f dB" % (
                           len(allsp), sum(x["grr_gain"] <= 0 for x in allsp), sum(x["keep"] < -12 for x in allsp),
                           np.mean([x["grr_gain"] for r in rows for x in r.get("spots", [])[1:]] or [0]))))
        info += [("(s1) beats (a0) per excerpt", "%d of %d" % (sum(1 for r in rows if r["s1"]["grr_gain"] > r["a0"]["grr_gain"]), n)),
                 ("(s3) best of the spots: mean / above +5 dB / within 3 dB of (p)", "%+.2f dB / %d of %d / gap %.2f dB" % (s3.mean(), (s3 > 5).sum(), n, m("p", "grr_gain") - s3.mean())),
                 ("map: spot search, max per excerpt", "%.3f s" % max(r["map"].get("spot_s", 0) for r in rows))]
    if any("carried" in r for r in rows):
        info.append(("listener rows (a, a1, ah, a+, l, b, c, a0p)", "carried from " + next(r["carried"] for r in rows if "carried" in r) +
                     " (code path unchanged; run without --fast to re-measure)"))
    L = ["# Isolate solo, frequency handles only: guitar eval set (%d excerpts, true stems)" % n, "",
         "The true guitar and rest (mixture - guitar) through the app's own mask; stereo window off, guitar stem off, "
         "rest -40 dB. GRR gain = guitar-to-rest over the plain mix (dB). Retention = guitar energy kept (dB). SI-SDR = "
         "processed mix against the true, unprocessed guitar (dB). First and last second skipped. See fit_eval.py.", "",
         "| method | mean GRR gain | min | max | mean retention | mean SI-SDR |", "|---|---|---|---|---|---|"]
    for k, label in ROWS:
        if not have(k):
            continue
        g = np.array([r[k]["grr_gain"] for r in rows])
        L.append("| %s | %+.1f | %+.1f | %+.1f | %.1f | %.1f |" % (label, g.mean(), g.min(), g.max(), m(k, "keep"), m(k, "sisdr")))
    L += ["", "| check | result | value |", "|---|---|---|"]
    L += ["| %s | %s | %s |" % (c, "PASS" if ok else "FAIL", v) for c, ok, v in checks]
    L += ["| %s | info | %s |" % (c, v) for c, v in info]
    f3 = lambda x: "%+.1f / %.1f / %.1f" % (x["grr_gain"], x["keep"], x["sisdr"])
    band = lambda sp: "%.0f-%.0f Hz" % tuple(float(v) for v in sp.split(",")[0][2:].split("-"))
    nm = lambda ms: " ".join(librosa.midi_to_note(x, unicode=False) for x in ms) or "none"
    L += ["", "## No-model fit per track (GRR gain dB / retention dB / SI-SDR dB)", "",
          "| track | (a0) band | (a0) | (a0h) | (d) band | (d) | (df) band | (df) | (e) | (f) |", "|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        fs = r["fit_spectrum"]
        L.append("| %s | %.0f-%.0f Hz | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            r["track"], fs["lowHz"], fs["highHz"], f3(r["a0"]), f3(r["a0h"]), band(r["d"]["spec"]), f3(r["d"]),
            band(r["df"]["spec"]) if "spec" in r["df"] else "-", f3(r["df"]), f3(r["e"]), f3(r["f"])))
    L += ["", "## Played notes and the no-model band", "",
          "| track | true played fundamentals (share of frames) | in the (a0) band | named by the readout | readout | first / final result (s) | empty models: source |",
          "|---|---|---|---|---|---|---|"]
    for r in rows:
        fs = r["fit_spectrum"]
        tn = " ".join("%s %.0f%%" % (librosa.midi_to_note(x, unicode=False), 100 * s) for x, s in r["true_notes"])
        L.append("| %s | %s | %s | %s | %s | %.2f / %.2f | %s |" % (r["track"], tn, nm(r["fund"]["in_band"]), " ".join(r["fund"]["named"]) or "none",
                                                                fs["notesInBand"], fs.get("firstSeconds", fs["seconds"]), fs["seconds"], r["fit_empty"]["source"]))
    L += ["", "The no-model fit is progressive: the handles first jump to the stereo-coherence guess, then to the learned guitar "
          "share's band (first / final result, wall time of the analysis in the app)."]
    if have("a0n"):
        L += ["", "## Played notes after the no-model fit (the band on the loop's notes)", "",
              "| track | band | (a0n) | true fundamentals in the band | named by the readout | readout |", "|---|---|---|---|---|---|"]
        for r in rows:
            p = r["played"]
            L.append("| %s | %.0f-%.0f Hz | %s | %s | %s | %s |" % (r["track"], p["lowHz"], p["highHz"], f3(r["a0n"]), nm(r["fund_played"]["in_band"]),
                                                              " ".join(r["fund_played"]["named"]) or "none", p["notesInBand"]))
    if have("map"):
        L += ["", "## Solo map legibility per track (ROC AUC of the displayed guitar highlight vs true guitar dominance per cell)", "",
              "| track | cells shown | guitar-dominant | no model: final / first (ready s) | with stems | 13 s loop: contrast on / off | half amber: guitar / other (fixed scale of i2) | (p) rectangle | (p) | (d) |",
              "|---|---|---|---|---|---|---|---|---|---|"]
        for r in rows:
            mp = r["map"]
            ps = r["p"]["spec"]
            pan = ps.split("pan=")[1] if "pan=" in ps else "full width"
            amb = "%.2f / %.2f (%.2f / %.2f)" % (mp["amber_g"], mp["amber_o"], mp["amber_fixed_g"], mp["amber_fixed_o"]) if "amber_g" in mp else "-"
            L.append("| %s | %d | %d | %.3f / %.3f (%.2f s) | %.3f | %.3f / %.3f | %s | %s, %s | %s | %s |" % (
                r["track"], mp["cells"], mp["guitar_cells"], mp["auc_nomodel"], mp["auc_nomodel_ready"], mp["ready_s"], mp["auc_stem"],
                mp["auc_13s"], mp["auc_13s_nocontrast"], amb, band(ps), pan, f3(r["p"]), f3(r["d"])))
        L += ["", "The app's cells agree with the ones recomputed here to within %.1e of the loudest cell (largest difference over all tracks)."
              % max(r["map"]["cell_agree"] for r in rows)]
    if have("s1"):
        rr = lambda sp: "%s, %s" % (band(sp), sp.split("pan=")[1] if "pan=" in sp else "full width")
        L += ["", "## The map's numbered spots per track (GRR gain dB / retention dB / SI-SDR dB; est = the map's own estimate of the gain)", "",
              "| track | spot 1 | (s1) | spot 2 | spot 2 | spot 3 | spot 3 | (ss1) with stems | (p) | (p6) box (est = the readout) | (p6) |",
              "|---|---|---|---|---|---|---|---|---|---|---|"]
        for r in rows:
            v = r["spots"] + [None] * (3 - len(r["spots"]))
            cell = lambda x: ("%s (est %+.1f)" % (rr(x["spec"]), x["est"]), f3(x)) if x else ("-", "-")
            c1, c2, c3 = cell(v[0]), cell(v[1]), cell(v[2])
            p6c = ("%s (est %+.1f, keeps %.1f)" % (rr(r["p6"]["spec"]), r["p6"]["est"]["gainDb"], r["p6"]["est"]["keepDb"]) if r.get("p6", {}).get("est") else
                   (rr(r["p6"]["spec"]) if "p6" in r else "-"))
            L.append("| %s | %s | %s | %s | %s | %s | %s | %s: %s | %s | %s | %s |" % (r["track"], c1[0], c1[1], c2[0], c2[1], c3[0], c3[1],
                                                                          rr(r["ss1"]["spec"]) if "ss1" in r else "-", f3(r["ss1"]) if "ss1" in r else "-", f3(r["p"]),
                                                                          p6c, f3(r["p6"]) if "p6" in r else "-"))
    if have("a"):
        L += ["", "## With the guitar listener per track (GRR gain dB / retention dB / SI-SDR dB)", "",
              "| track | fit band | (a) | (a1) | (ah) | (c) | first / final (s) | pieces | notes in the band |", "|---|---|---|---|---|---|---|---|---|"]
        for r in rows:
            L.append("| %s | %s (%.0f-%.0f Hz) | %s | %s | %s | %s | %.1f / %.1f | %d | %s |" % (
                r["track"], r["fit"]["band"].replace("Band ", ""), r["fit"]["lowHz"], r["fit"]["highHz"], f3(r["a"]), f3(r["a1"]),
                f3(r["a_harm"]), f3(r["c"]), r["fit"]["firstSeconds"], r["fit"]["seconds"], r["fit"]["pieces"], r["fit"]["notesInBand"]))
    fsp = os.path.join(out, "fullsong_contrast.json")
    if os.path.exists(fsp):
        fsr = json.load(open(fsp, encoding="utf-8"))
        mm = lambda t, k: float(np.nanmean([r[t][k] for r in fsr]))
        L += ["", "## Contrast against the rest of the song, on the %d full AlbumDB songs (no model; ROC AUC vs true guitar dominance per cell)" % len(fsr), "",
              "Loop = the excerpt (25 s) or a 13 s loop inside it (6-19 s of the excerpt); outside = the rest of the full song. "
              "share = the learned share alone (what the map ranks by since iteration 3); i2 = the share weighted by the "
              "contrast as iteration 2 did (x10^(clip(c, 0, 6) / 60), at most x1.26); x2 = a stronger weight (clip 0..9 dB, /30, "
              "at most x2); contrast = the contrast alone; shown = the displayed highlight; louder = share of the visible cells at "
              "least 6 dB louder in the loop (what Louder here hatches), of them guitar = how many of those are guitar-dominant "
              "(against guitar = all visible cells).", "",
              "| song | loop | share | i2 | x2 | contrast alone | shown | louder cells | of them guitar | guitar |", "|---|---|---|---|---|---|---|---|---|---|"]
        for r in fsr:
            for t in ("25", "13"):
                x = r[t]
                L.append("| %s | %s s | %.3f | %.3f | %.3f | %.3f | %.3f | %.2f | %.2f | %.2f |" % (r["track"], t, x["auc_share"], x["auc_i2"], x["auc_x2"], x["auc_contrast"],
                                                                                         x["auc_shown"], x["louder"], x["louder_guitar"], x["guitar"]))
        for t in ("25", "13"):
            L.append("| **mean** | %s s | %.3f | %.3f | %.3f | %.3f | %.3f | %.2f | %.2f | %.2f |" % (t, mm(t, "auc_share"), mm(t, "auc_i2"), mm(t, "auc_x2"), mm(t, "auc_contrast"),
                                                                                       mm(t, "auc_shown"), mm(t, "louder"), mm(t, "louder_guitar"), mm(t, "guitar")))
    open(os.path.join(out, "fit_eval.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L))


if __name__ == "__main__":
    import sys
    if len(sys.argv) == 3 and sys.argv[1] == "--table-only":
        write_table(json.load(open(sys.argv[2], encoding="utf-8")), os.path.dirname(os.path.abspath(sys.argv[2])))
    else:
        main()
