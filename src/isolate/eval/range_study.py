"""Round 12 ("iso-refine"), dev-only, never shipped: calibrate the no-stem readout's RANGE for the guitar's gain over the
rest in a box (SoloMap.h GainGuess, SoloMap.cpp NoStemGainGuess, constants in GuessCoef.inc).

Without the stems the readout's single estimate (EstimateRegionGain) was off by up to 7.75 dB on the 13 eval excerpts (RMS
3.97; round 10's verifier), so round 11 showed no number. Round 12 shows a range that holds the true gain. The range is
computed in the app from the estimate's OWN features (SoloMap.cpp BoxGuessFeatures: the readout's gain and keep, the
unsharpened share's gain and keep, the spot estimate's, the mix in the box, the box's size and place, the loop's estimated
guitar-to-rest, ...). Iteration 2 (SoloMap.cpp GuessFrom): lo / hi = estimate + two linear quantile regressions of the
estimate's error on the features (clamped to the dev range) and three bends of them, widened by a conformal margin (the
leave-one-song-out conformity scores on the dev windows); box 1 without the stems is the box whose range's low end is highest
(SoloMap.cpp VouchedBox) and carries its own margin, from the dev windows' own box 1 (box1 below).

Calibration uses the 29 DEV windows only (25 s of the AlbumDB songs outside the eval excerpts, spot_study.py --dev: the 3
windows per song where the true guitar is loudest against the rest); the 13 eval excerpts are only the check:

  collect   for every window / excerpt: the app (no model, private empty cache and settings) builds the map as on opening
            Isolate (--loop 0:25, --isolate-panel open, --isolate-map) and gives, for each box, the features and the
            current build's range (--isolate-box-features); the TRUE guitar and rest (mixture minus guitar) go through the
            app's own mask for each box (--isolate-batch, Rest -40 dB) and give the true gain (guitar-to-rest over the
            plain mix, first and last second skipped, as trim_eval.py scores it). Boxes: the default box on opening Isolate
            (spot 1), spots 2 and 3, the (p6) box (eval), 40 random boxes drawn from two random points on the map (as a
            mouse drag; log frequency x stereo position, at least 2 % x 5 % of the plot) and 12 boxes like the ones the
            blind players gave (a few hundred Hz to a few kHz, the whole width or a part of it).
  fit       on the dev rows only (random and player-like boxes): conformalized quantile regression; the candidate kept
            (bends, quantile level, conformal target) is the one with the highest leave-one-song-out coverage among those
            whose leave-one-song-out median width is at most 10 dB. Writes GuessCoef.inc (and results/r12/range_fit.json).
  box1      on the 29 dev windows only: box 1 as the current build puts it on, its range and true gain; the split-conformal
            margin (the ceil(0.9 (n + 1))-th smallest score max(lo - true, true - hi)) to add to box 1's margins. Rerun
            after each rebuild (the margin changes which box is box 1) until the margin to add is <= 0.
  check     the range the CURRENT build states (rounded outward, as shown) against the true gain: eval default boxes,
            p6, random and player-like boxes, and the dev windows; coverage, width, how many show no number (> 14 dB).

  python -I range_study.py --exe <riffrider.exe> --work <tmp dir> collect --set dev|eval --out <rows.json>
  python -I range_study.py fit --dev <dev rows.json> --inc <GuessCoef.inc> [--box1-lo L --box1-hi H]
  python -I range_study.py --exe <riffrider.exe> --work <tmp dir> box1 --out <box1.json> [--part k/N] | box1 --rows <part.json> ... --out <box1.json>
  python -I range_study.py --exe <riffrider.exe> --work <tmp dir> check --rows <rows.json> [--rows ...] --out <check.json>
"""
import argparse, json, os, re, shutil, subprocess, sys, tempfile, uuid, zlib
import numpy as np
import soundfile as sf

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

SR = 44100
SKIP = SR
SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
RAW = r"C:/dev/deps/riffrider/media/stemseval/_raw/albumdb_grouped"
HERE = os.path.dirname(os.path.abspath(__file__))
LO_HZ, HI_HZ = 40.0, 12901.59
NF = 21
FEATS = ["est", "keep", "spot", "spotKeep", "plain", "plainKeep", "mixDb", "oct", "panW", "g0", "g0plain", "logLo", "logHi", "shareDb",
         "halfDiff", "conf", "perturb", "isSpot", "spotEst", "estMinusPlain", "mixDb60"]


class App:
    def __init__(self, exe, work):
        self.exe = os.path.abspath(exe)
        self.empty = os.path.join(work, "emptydeps")
        os.makedirs(os.path.join(self.empty, "models"), exist_ok=True)
        self.cache = os.path.join(work, "cache-empty")
        os.makedirs(self.cache, exist_ok=True)
        self.env = dict(os.environ, RIFFRIDER_CACHE=self.cache, RIFFRIDER_DEPS=self.empty)
        for k in list(self.env):
            if k.upper() == "RIFFRIDER_MODEL_DIR":
                del self.env[k]
        self.tmp = os.path.join(work, "run")
        os.makedirs(self.tmp, exist_ok=True)

    def run(self, args, timeout=1200):
        ini = os.path.join(self.tmp, uuid.uuid4().hex + ".ini")
        log = os.path.join(self.tmp, uuid.uuid4().hex + ".log")
        a = list(args) + ["--settings", ini, "--log", log, "--exit-after", "0.1"]
        p = subprocess.run([self.exe] + a, capture_output=True, text=True, env=self.env, timeout=timeout, cwd=self.tmp)
        out = open(log, encoding="utf-8", errors="replace").read() if os.path.exists(log) else p.stderr
        for f in (ini, log):
            if os.path.exists(f):
                os.remove(f)
        if p.returncode != 0:
            raise RuntimeError("riffrider %s -> %d\n%s" % (" ".join(args), p.returncode, out[-3000:]))
        return out


def cut(x):
    return x[SKIP:len(x) - SKIP].astype(np.float64)


def db(v):
    return 10 * np.log10(max(v, 1e-30))


class Item:
    """A 25 s piece with its true guitar and rest on disk."""
    def __init__(self, name, m, g, d):
        self.name = name
        n = min(len(m), len(g))
        self.m, self.g = m[:n].astype(np.float32), g[:n].astype(np.float32)
        self.r = self.m - self.g
        self.dir = d
        os.makedirs(d, exist_ok=True)
        self.mix_path = os.path.join(d, "mix.wav")
        sf.write(self.mix_path, self.m, SR, subtype="FLOAT")
        self.gp, self.rp = os.path.join(d, "g.wav"), os.path.join(d, "r.wav")
        sf.write(self.gp, self.g, SR, subtype="FLOAT")
        sf.write(self.rp, self.r, SR, subtype="FLOAT")
        self.grr_in = db(float((cut(self.g) ** 2).sum()) / float((cut(self.r) ** 2).sum()))
        self.eg = float((cut(self.g) ** 2).sum())


def eval_items(work, want=lambda i: True):
    for i, name in enumerate(sorted(os.listdir(SET))):
        if not want(i):
            continue
        d = os.path.join(SET, name)
        m, _ = sf.read(os.path.join(d, "mixture.wav"), dtype="float32", always_2d=True)
        g, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float32", always_2d=True)
        it = Item(name, m, g, os.path.join(work, "item%d" % i))
        it.mix_path = os.path.join(d, "mixture.wav")   # the app loads the excerpt itself (what a player loads)
        yield it


def dev_items(work, want=lambda i: True):
    import fit_eval as fe
    n = 0
    for folder in sorted(os.listdir(RAW)):
        if not any(want(k) for k in range(n, n + 3)):
            n += 3
            continue
        fs = fe.FullSong(folder, work)
        cands = []
        for i in range(int(len(fs.m) / SR // 25)):
            s0 = i * 25 * SR
            if s0 + 25 * SR > len(fs.m) or (s0 < (fs.start + 25) * SR and s0 + 25 * SR > fs.start * SR):
                continue
            eg, er = (fs.g[s0:s0 + 25 * SR].astype(np.float64) ** 2).sum(), (fs.r[s0:s0 + 25 * SR].astype(np.float64) ** 2).sum()
            cands.append((10 * np.log10(eg / er), s0))
        for j, (_, s0) in enumerate(sorted(cands, reverse=True)[:3]):
            if want(n + j):
                yield Item("%s @%ds" % (fs.name, s0 // SR), fs.m[s0:s0 + 25 * SR], fs.g[s0:s0 + 25 * SR], os.path.join(work, "item%d" % (n + j)))
        n += 3
        shutil.rmtree(fs.dir, ignore_errors=True)


def random_boxes(rng, n):
    out = []
    while len(out) < n:
        x0, x1 = sorted(rng.uniform(0, 1, 2))
        y0, y1 = sorted(rng.uniform(0, 1, 2))
        if x1 - x0 < 0.02 or y1 - y0 < 0.05:
            continue
        lo, hi = LO_HZ * (HI_HZ / LO_HZ) ** x0, LO_HZ * (HI_HZ / LO_HZ) ** x1
        pl, ph = -1 + 2 * y0, -1 + 2 * y1
        if pl < -0.97:
            pl = -1.0
        if ph > 0.97:
            ph = 1.0
        out.append(("random", lo, hi, pl, ph))
    return out


def player_boxes(rng, n):
    out = []
    for _ in range(n):
        lo = float(rng.uniform(120, 320))
        hi = float(rng.choice([2000, 2500, 3000, 3000, 4000, 5000]))
        k = rng.integers(0, 4)
        if k == 0:
            pl, ph = -1.0, 1.0
        else:
            c = float(rng.uniform(-0.7, 0.7))
            w = float(rng.uniform(0.3, 1.2))
            pl, ph = max(-1.0, c - w / 2), min(1.0, c + w / 2)
        out.append(("player", lo, hi, pl, ph))
    return out


def spec_of(lo, hi, pl, ph):
    s = "f=%.4f-%.4f,amount=-40" % (lo, hi)
    if pl > -1.0 or ph < 1.0:
        s += ",pan=%.4f..%.4f" % (pl, ph)
    return s


def true_gains(app, it, boxes):
    out = []
    for i0 in range(0, len(boxes), 24):
        chunk = boxes[i0:i0 + 24]
        lines, files = [], []
        for j, (_, lo, hi, pl, ph) in enumerate(chunk):
            go, ro = os.path.join(it.dir, "o%d_g.wav" % j), os.path.join(it.dir, "o%d_r.wav" % j)
            lines.append("%s | %s=%s ; %s=%s" % (spec_of(lo, hi, pl, ph), it.gp, go, it.rp, ro))
            files.append((go, ro))
        bf = os.path.join(it.dir, "batch.txt")
        open(bf, "w", encoding="utf-8").write("\n".join(lines) + "\n")
        app.run(["--load", it.mix_path, "--no-audio", "--isolate-batch", bf])
        for go, ro in files:
            g, _ = sf.read(go, dtype="float32", always_2d=True)
            r, _ = sf.read(ro, dtype="float32", always_2d=True)
            eg, er = float((cut(g) ** 2).sum()), float((cut(r) ** 2).sum())
            out.append((db(eg / er) - it.grr_in, db(eg / it.eg)))
            os.remove(go)
            os.remove(ro)
    return out


def features(app, it, boxes):
    inp = os.path.join(it.dir, "boxes.txt")
    outp = os.path.join(it.dir, "feat.json")
    rep = os.path.join(it.dir, "rep.json")
    open(inp, "w", encoding="utf-8").write("".join("%.6f %.6f %.6f %.6f\n" % b[1:] for b in boxes))
    app.run(["--load", it.mix_path, "--loop", "0:25", "--window", "1600x900", "--isolate-panel", "open", "--isolate-map",
             "--isolate-report", rep, "--isolate-box-features", "%s=%s" % (inp, outp)])
    f = json.load(open(outp, encoding="utf-8"))
    r = json.load(open(rep, encoding="utf-8"))
    for x in (inp, outp, rep):
        os.remove(x)
    return f, r


def spots_and_default(app, it):
    """The default box on opening Isolate (box 1 put on by the guidance) and the spots, from the app's report."""
    rep = os.path.join(it.dir, "rep0.json")
    dump = os.path.join(it.dir, "dump0.json")
    app.run(["--load", it.mix_path, "--loop", "0:25", "--window", "1600x900", "--isolate-panel", "open", "--isolate-map",
             "--isolate-map-dump", dump, "--isolate-report", rep])
    r = json.load(open(rep, encoding="utf-8"))
    d = json.load(open(dump, encoding="utf-8"))
    os.remove(rep)
    os.remove(dump)
    p = r["params"]
    out = []
    if r.get("guide", {}).get("boxOn"):
        out.append(("default", p["lowHz"], p["highHz"], p["panLo"] if p["panOn"] else -1.0, p["panHi"] if p["panOn"] else 1.0))
    for i, s in enumerate(d.get("spots", [])[1:3]):
        out.append(("spot%d" % (i + 2), s["lowHz"], s["highHz"], s["panLo"], s["panHi"]))
    return out


def p6_box(name):
    try:
        fit = json.load(open(os.path.join(HERE, "results", "fit_eval.json"), encoding="utf-8"))
    except OSError:
        return []
    for row in fit:
        if row.get("track") == name and "p6" in row:
            sp = row["p6"]["spec"]
            mm = re.search(r"f=([\d.]+)-([\d.]+)", sp)
            pm = re.search(r"pan=([-\d.]+)\.\.([-\d.]+)", sp)
            pl, ph = (float(pm.group(1)), float(pm.group(2))) if pm else (-1.0, 1.0)
            return [("p6", float(mm.group(1)), float(mm.group(2)), pl, ph)]
    return []


def collect(a):
    app = App(a.exe, a.work)
    k, n = (int(x) for x in a.part.split("/"))
    want = lambda i: i % n == k
    items = dev_items(a.work, want) if a.set == "dev" else eval_items(a.work, want)
    rows = []
    for it in items:
        rng = np.random.default_rng(zlib.crc32((("1212" if a.set == "dev" else "4242") + it.name).encode("utf-8")))
        boxes = spots_and_default(app, it)
        if a.set == "eval":
            boxes += p6_box(it.name)
        boxes += random_boxes(rng, a.random) + player_boxes(rng, a.player)
        f, rep = features(app, it, boxes)
        tg = true_gains(app, it, boxes)
        for b, fb, (gain, keep) in zip(boxes, f["boxes"], tg):
            rows.append({"item": it.name, "kind": b[0], "box": list(b[1:]), "f": fb["f"], "fok": fb["ok"], "guess": fb["guess"],
                         "trueGain": gain, "trueKeep": keep})
        d = [r for r in rows if r["item"] == it.name and r["kind"] == "default"]
        print("%-50s %3d boxes; default: est %+.2f true %+.2f" % (it.name[:50], len(boxes), d[0]["f"][0] if d else float("nan"),
                                                                   d[0]["trueGain"] if d else float("nan")), flush=True)
        shutil.rmtree(it.dir, ignore_errors=True)
    json.dump({"set": a.set, "features": FEATS, "rows": rows}, open(a.out, "w", encoding="utf-8"), indent=0)
    shutil.rmtree(app.tmp, ignore_errors=True)


BENDS = ["|estMinusPlain|", "max(est, 0)", "max(-mixDb60 - 30, 0)"]
BASE = [i for i in range(NF) if i not in (6, 17, 18)]   # mixDb (raw, unfloored) and the spot flags are not read
# box 1 from the mix (SoloMap.cpp VouchedBox) is only chosen where these features of the box itself lie inside the dev range
BOX_FEATS = [0, 1, 2, 3, 4, 5, 7, 8, 11, 12, 13, 14, 15, 16, 19, 20]


def bends_of(Z):
    return np.stack([np.abs(Z[:, 19]), np.maximum(Z[:, 0], 0.0), np.maximum(-Z[:, 20] - 30.0, 0.0)], 1)


class Cqr:
    """Conformalized quantile regression (Romano et al. 2019) of the readout estimate's error, with leave-one-SONG-out
    residuals: lo / hi = estimate + linear quantile regressions at alpha / 2 and 1 - alpha / 2 on the features clamped to
    the dev range (and three bends of them), widened by `adj`, the `target` quantile of the out-of-song conformity scores
    max(lo - e, e - hi)."""

    def __init__(self, F, t, song, alpha, use_bends, lam=0.002):
        from sklearn.linear_model import QuantileRegressor
        self.fmin, self.fmax = F.min(axis=0), F.max(axis=0)
        self.use_bends, self.alpha = use_bends, alpha
        T = self.inputs(F)
        self.mu, self.sg = T.mean(axis=0), T.std(axis=0) + 1e-9
        N = (T - self.mu) / self.sg
        e = t - F[:, 0]
        fit = lambda n_, e_, q: QuantileRegressor(quantile=q, alpha=lam, solver="highs").fit(n_, e_)
        lo, hi = np.zeros(len(e)), np.zeros(len(e))
        for s in sorted(set(song)):
            tr, te = song != s, song == s
            lo[te] = fit(N[tr], e[tr], alpha / 2).predict(N[te])
            hi[te] = fit(N[tr], e[tr], 1 - alpha / 2).predict(N[te])
        self.score = np.maximum(lo - e, e - hi)
        self.oos_lo, self.oos_hi = F[:, 0] + lo, F[:, 0] + hi   # out of song, before the conformal margin
        self.ql, self.qh = fit(N, e, alpha / 2), fit(N, e, 1 - alpha / 2)
        self.set_target(0.9)

    def inputs(self, F):
        Z = np.clip(F, self.fmin, self.fmax)
        B = bends_of(Z) if self.use_bends else np.zeros((len(F), len(BENDS)))
        return np.hstack([Z[:, BASE], B])

    def set_target(self, target):
        self.target = target
        self.adj = float(np.quantile(self.score, target))

    def raw(self):
        """the two regressions on the raw inputs: (intercept, 21 feature weights, 3 bend weights)"""
        out = []
        for q in (self.ql, self.qh):
            w = q.coef_ / self.sg
            b = q.intercept_ - float(np.sum(q.coef_ * self.mu / self.sg))
            full = np.zeros(NF + len(BENDS))
            full[BASE] = w[:len(BASE)]
            if self.use_bends:
                full[NF:] = w[len(BASE):]
            out.append(np.concatenate([[b], full]))
        return out

    def range(self, F, box1=(0.0, 0.0), cls=None):
        """exactly as SoloMap.cpp GuessFrom computes it (cls: the whole-register boxes' own margins, lo / hi)"""
        lo_w, hi_w = self.raw()
        Z = np.clip(F, self.fmin, self.fmax)
        X = np.hstack([np.ones((len(F), 1)), Z, bends_of(Z)])
        c = in_class(F) if cls is not None else np.zeros(len(F), bool)
        ml = np.where(c, cls[0] if cls is not None else 0.0, self.adj)
        mh = np.where(c, cls[1] if cls is not None else 0.0, self.adj)
        lo = F[:, 0] + X @ lo_w - ml - box1[0]
        hi = F[:, 0] + X @ hi_w + mh + box1[1]
        mid = 0.5 * (lo + hi)
        return np.where(hi < lo, mid, lo), np.where(hi < lo, mid, hi)


# Round 12 iteration 3: the WHOLE-REGISTER boxes (a box like the ones players draw around the guitar: its low edge 100 - 400 Hz,
# its top 1.5 - 5.2 kHz, at least 0.24 of the stereo width; box 1 without the stems is one of them, SoloMap.cpp VouchedBox) get
# their own conformal margins (Mondrian / group-conditional conformal), at a higher level: the default box and the players'
# boxes are the ones a player hears first. Read from the features: logLo (11), logHi (12), panW (8).
CLASS_LO, CLASS_HI = (100.0, 400.0), (1500.0, 5200.0)
CLASS_PANW = 0.24
CLASS_COVER = 0.97   # the lowest out-of-song coverage kept for the class (0.97^13 = 0.67: 13 of 13 more likely than not)


def in_class(F):
    lo, hi = 200.0 * np.exp2(F[:, 11]), 2000.0 * np.exp2(F[:, 12])
    return (lo >= CLASS_LO[0]) & (lo <= CLASS_LO[1]) & (hi >= CLASS_HI[0]) & (hi <= CLASS_HI[1]) & (F[:, 8] >= CLASS_PANW - 1e-9)


def class_margins(m, F, t):
    """The class's own margins on the dev rows: for symmetric (one quantile of max(lo - e, e - hi)) and asymmetric (each
    end's own quantile at 1 - (1 - level) / 2) scores and levels 0.90 .. 0.98, the out-of-song coverage and median width of
    the class's boxes; kept: the narrowest (median width, then coverage) whose coverage is at least CLASS_COVER."""
    c = in_class(F)
    e = t - F[:, 0]
    best, log = None, []
    for asym in (False, True):
        for level in (0.90, 0.92, 0.95, 0.97, 0.98):
            dl, dh = (m.oos_lo - t)[c], (t - m.oos_hi)[c]
            if asym:
                ql, qh = float(np.quantile(dl, 1 - (1 - level) / 2)), float(np.quantile(dh, 1 - (1 - level) / 2))
            else:
                ql = qh = float(np.quantile(np.maximum(dl, dh), level))
            L, H, sh = shown((m.oos_lo - ql)[c], (m.oos_hi + qh)[c])
            cov = float(((t[c] >= L) & (t[c] <= H) & sh).sum() / max(sh.sum(), 1))
            medw = float(np.median((H - L)[sh])) if sh.any() else 99.0
            log.append({"asym": asym, "level": level, "lo": ql, "hi": qh, "shown": float(sh.mean()), "inside": cov, "medianWidth": medw})
            print("class: asym %-5s level %.2f margins -%.2f / +%.2f: dev out of song: shown %.3f, inside %.3f, median width %.1f" %
                  (asym, level, ql, qh, sh.mean(), cov, medw), flush=True)
            if cov >= CLASS_COVER and (best is None or (medw, -cov) < (best[0], -best[1])):
                best = (medw, cov, ql, qh, asym, level)
    print("class rows %d of %d; kept: asym %s level %.2f margins -%.3f / +%.3f" % (c.sum(), len(c), best[4], best[5], best[2], best[3]))
    return best[2], best[3], log, {"asym": best[4], "level": best[5], "lo": best[2], "hi": best[3], "rows": int(c.sum())}


def shown(lo, hi):
    L, H = np.floor(lo), np.ceil(hi)
    H = np.where(H <= L, L + 1, H)
    return L, H, (H - L) <= 14


def dev_rows(path):
    D = json.load(open(path, encoding="utf-8"))
    assert D["set"] == "dev", "the range is calibrated on the dev windows only"
    rows = [r for r in D["rows"] if r["fok"] and r["kind"] in ("random", "player")]
    F = np.array([r["f"] for r in rows])
    assert F.shape[1] == NF, "rows have %d features, the app %d: run refeat with the current build" % (F.shape[1], NF)
    return F, np.array([r["trueGain"] for r in rows]), np.array([r["item"].split(" @")[0] for r in rows])


def fit(a):
    """Round 12 iteration 2. On the dev rows only (the boxes a player draws: random and player-like): for each candidate
    (bends off / on, alpha 0.1 / 0.2 / 0.3, target 0.88 / 0.90 / 0.92) the leave-one-song-out coverage and median width of
    the boxes it shows (width <= 14 dB); kept: the highest out-of-song coverage among the candidates whose out-of-song median
    width is at most 10 dB (the requirement's width). Box 1's margins are fitted separately (box1)."""
    F, t, song = dev_rows(a.dev)
    best, log = None, []
    for use_bends in (False, True):
        for alpha in (0.1, 0.2, 0.3):
            m = Cqr(F, t, song, alpha, use_bends)
            for target in (0.88, 0.90, 0.92):
                m.set_target(target)
                L, H, sh = shown(m.oos_lo - m.adj, m.oos_hi + m.adj)
                cov = float(((t >= L) & (t <= H))[sh].mean())
                medw = float(np.median((H - L)[sh]))
                log.append({"bends": use_bends, "alpha": alpha, "target": target, "shown": float(sh.mean()), "inside": cov, "medianWidth": medw})
                print("bends %-5s alpha %.1f target %.2f: dev out of song: shown %.3f, inside %.3f, median width %.1f" %
                      (use_bends, alpha, target, sh.mean(), cov, medw), flush=True)
                if medw <= 10.0 and (best is None or cov > best[0]):
                    best = (cov, use_bends, alpha, target)
    _, use_bends, alpha, target = best
    m = Cqr(F, t, song, alpha, use_bends)
    m.set_target(target)
    print("kept: bends %s alpha %.1f target %.2f adj %.3f" % (use_bends, alpha, target, m.adj))
    cl, ch, clog, ckept = class_margins(m, F, t)
    write_inc(a.inc, m, (a.box1_lo, a.box1_hi), len(t), (cl, ch))
    json.dump({"scan": log, "kept": {"bends": use_bends, "alpha": alpha, "target": target, "adj": m.adj},
               "classScan": clog, "class": ckept,
               "box1": [a.box1_lo, a.box1_hi]}, open(os.path.join(HERE, "results", "r12", "range_fit.json"), "w", encoding="utf-8"), indent=1)


def write_inc(path, m, box1, n, cls):
    lo_w, hi_w = m.raw()
    fmt = lambda v: ", ".join("%.9g" % x for x in v)
    txt = ("// Round 12 (\"iso-refine\") iteration 3: written by src/isolate/eval/range_study.py fit from the 29 dev windows ONLY (%d\n"
           "// boxes a player could draw; box 1's margins by range_study.py box1 from the dev windows' own box 1); the 13 eval excerpts\n"
           "// are only the check. Order: 1, the features of BoxGuessFeatures (SoloMap.h), the bends of SoloMap.cpp GuessFrom. Linear\n"
           "// quantile regressions at %.2f / %.2f, widened by the %.2f quantile of the leave-one-song-out conformity scores; the\n"
           "// whole-register boxes (SoloMap.cpp InWholeRegister) by their own out-of-song margins instead (kGuessClassLo / Hi).\n"
           "constexpr double kGuessLo[kGuessFeatures + kGuessBends + 1] = {%s};\n"
           "constexpr double kGuessHi[kGuessFeatures + kGuessBends + 1] = {%s};\n"
           "constexpr double kGuessAdj = %.6f;\n"
           "constexpr double kGuessClassLo = %.6f, kGuessClassHi = %.6f;\n"
           "constexpr double kGuessBox1Lo = %.6f, kGuessBox1Hi = %.6f;\n"
           "constexpr double kGuessFMin[kGuessFeatures] = {%s};\n"
           "constexpr double kGuessFMax[kGuessFeatures] = {%s};\n") % (
        n, m.alpha / 2, 1 - m.alpha / 2, m.target, fmt(lo_w), fmt(hi_w), m.adj, cls[0], cls[1], box1[0], box1[1], fmt(m.fmin), fmt(m.fmax))
    open(path, "w", encoding="utf-8", newline="\n").write(txt)
    print(txt)


def box1_rows(app, items):
    """box 1 as the app puts it on when Isolate opens without stems, its stated range (the app's report) and its true gain"""
    out = []
    for it in items:
        rep = os.path.join(it.dir, "rep1.json")
        app.run(["--load", it.mix_path, "--loop", "0:25", "--window", "1600x900", "--isolate-panel", "open", "--isolate-map",
                 "--isolate-report", rep])
        r = json.load(open(rep, encoding="utf-8"))
        os.remove(rep)
        p, ns = r["params"], r.get("noStemRange") or {}
        box = ("box1", p["lowHz"], p["highHz"], p["panLo"] if p["panOn"] else -1.0, p["panHi"] if p["panOn"] else 1.0)
        (g, k), = true_gains(app, it, [box])
        row = {"item": it.name, "box": list(box[1:]), "boxOn": bool((r.get("guide") or {}).get("boxOn")), "range": ns, "trueGain": g, "trueKeep": k}
        out.append(row)
        print("%-50s box %s true %+6.2f range %s..%s (%.2f..%.2f) box1 %s" % (it.name[:50], ["%.4g" % x for x in box[1:]], g, ns.get("shownLo"),
              ns.get("shownHi"), ns.get("loDb", 0), ns.get("hiDb", 0), ns.get("box1")), flush=True)
        shutil.rmtree(it.dir, ignore_errors=True)
    return out


def box1(a):
    """Box 1's own margins, from the 29 dev windows: box 1 is the best of many boxes (VouchedBox), so its range is widened
    by split-conformal margins on the dev windows' own box 1: the score max(lo - true, true - hi) of each window's box 1 under
    the current build; the margin is the ceil((n + 1) * 0.9)-th smallest score (at least 90 % of new windows covered, if they
    are like the dev windows). The margin changes which box is box 1, so this is run again on the rebuilt app until it holds."""
    rows = []
    for path in a.rows or []:   # the parts of an earlier run (--part), merged
        rows += json.load(open(path, encoding="utf-8"))["rows"]
    if not a.rows:
        app = App(a.exe, a.work)
        k_, n_ = (int(x) for x in a.part.split("/"))
        rows = box1_rows(app, dev_items(a.work, lambda i: (i // 3) % n_ == k_))   # by song (each song is built once)
        shutil.rmtree(app.tmp, ignore_errors=True)
    sc = np.array([max(r["range"]["loDb"] - r["trueGain"], r["trueGain"] - r["range"]["hiDb"]) if r["range"].get("ok") else np.inf for r in rows])
    n = len(sc)
    k = int(np.ceil((n + 1) * 0.9))
    q = float(np.sort(sc)[min(k, n) - 1])
    shown_ = [r for r in rows if r["range"].get("shown")]
    inside = sum(r["range"]["shownLo"] <= r["trueGain"] <= r["range"]["shownHi"] for r in shown_)
    print("dev box 1: %d windows, range shown on %d, true gain inside %d; conformity scores sorted %s; margin to add %.3f" %
          (n, len(shown_), inside, ["%.2f" % x for x in np.sort(sc)], q))
    json.dump({"rows": rows, "scores": sc.tolist(), "k": k, "marginToAdd": q}, open(a.out, "w", encoding="utf-8"), indent=1)


def check(a):
    rows = []
    for p in a.rows:
        D = json.load(open(p, encoding="utf-8"))
        for r in D["rows"]:
            r["set"] = D["set"]
            rows.append(r)
    app = App(a.exe, a.work)
    # the current build's stated range for every stored box (the map is rebuilt from the same audio)
    by = {}
    for r in rows:
        by.setdefault((r["set"], r["item"]), []).append(r)
    work_item = os.path.join(a.work, "chk")
    os.makedirs(work_item, exist_ok=True)
    for (st, name), rs in by.items():
        if st == "eval":
            mix = os.path.join(SET, name, "mixture.wav")
        else:
            mix = None
        rs[0]["_mix"] = mix
    # dev windows need their audio again: rebuild from the full songs
    dev_audio = {}
    if any(st == "dev" for st, _ in by):
        for it in dev_items(a.work):
            p = os.path.join(work_item, "dev_%d.wav" % len(dev_audio))
            sf.write(p, it.m, SR, subtype="FLOAT")
            dev_audio[it.name] = p
            shutil.rmtree(it.dir, ignore_errors=True)
    out = []
    for (st, name), rs in by.items():
        mix = os.path.join(SET, name, "mixture.wav") if st == "eval" else dev_audio[name]
        inp, outp = os.path.join(work_item, "b.txt"), os.path.join(work_item, "f.json")
        open(inp, "w", encoding="utf-8").write("".join("%.6f %.6f %.6f %.6f\n" % tuple(r["box"]) for r in rs))
        app.run(["--load", mix, "--loop", "0:25", "--window", "1600x900", "--isolate-panel", "open", "--isolate-map",
                 "--isolate-box-features", "%s=%s" % (inp, outp)])
        f = json.load(open(outp, encoding="utf-8"))["boxes"]
        for r, fb in zip(rs, f):
            g = fb["guess"]
            out.append({"set": st, "item": name, "kind": r["kind"], "box": r["box"], "trueGain": r["trueGain"], "trueKeep": r["trueKeep"],
                        "est": g["estDb"], "lo": g["shownLo"], "hi": g["shownHi"], "useful": g["useful"],
                        "inside": bool(g["useful"] and g["shownLo"] <= r["trueGain"] <= g["shownHi"])})
    shutil.rmtree(work_item, ignore_errors=True)
    summ = {}
    for st in ("eval", "dev"):
        for kinds, label in ((("default",), "default"), (("p6",), "p6"), (("random",), "random"), (("player",), "player"),
                             (("spot2", "spot3"), "spots 2-3"), (None, "all")):
            sel = [o for o in out if o["set"] == st and (kinds is None or o["kind"] in kinds)]
            if not sel:
                continue
            use = [o for o in sel if o["useful"]]
            summ["%s %s" % (st, label)] = {
                "boxes": len(sel), "shown": len(use), "inside": sum(o["inside"] for o in use),
                "coverage": (sum(o["inside"] for o in use) / len(use)) if use else None,
                "medianWidth": float(np.median([o["hi"] - o["lo"] for o in use])) if use else None,
                "estErrRms": float(np.sqrt(np.mean([(o["trueGain"] - o["est"]) ** 2 for o in sel]))),
                "estErrMax": float(np.max([abs(o["trueGain"] - o["est"]) for o in sel]))}
    for k, v in summ.items():
        print("%-18s %4d boxes, %4d shown, inside %4d (%s), median width %s, single-estimate error RMS %.2f max %.2f" % (
            k, v["boxes"], v["shown"], v["inside"], "%.3f" % v["coverage"] if v["coverage"] is not None else "-",
            "%.1f" % v["medianWidth"] if v["medianWidth"] is not None else "-", v["estErrRms"], v["estErrMax"]))
    miss = [o for o in out if o["useful"] and not o["inside"] and o["kind"] in ("default", "p6", "player")]
    for o in miss:
        print("  OUT: %s %s %s box %s true %+.2f range %d..%d" % (o["set"], o["item"][:40], o["kind"], ["%.3g" % x for x in o["box"]], o["trueGain"], o["lo"], o["hi"]))
    json.dump({"summary": summ, "boxes": out}, open(a.out, "w", encoding="utf-8"), indent=0)
    shutil.rmtree(app.tmp, ignore_errors=True)


def refeat(a):
    """The current build's features (and range) for every stored box; the true gains are kept (same audio, same boxes)."""
    D = json.load(open(a.rows, encoding="utf-8"))
    app = App(a.exe, a.work)
    by = {}
    for r in D["rows"]:
        by.setdefault(r["item"], []).append(r)
    work_item = os.path.join(a.work, "rf")
    os.makedirs(work_item, exist_ok=True)
    if D["set"] == "dev":
        mixes = {}
        for it in dev_items(a.work, lambda i: True):
            if it.name in by:
                p = os.path.join(work_item, "dev_%d.wav" % len(mixes))
                sf.write(p, it.m, SR, subtype="FLOAT")
                mixes[it.name] = p
            shutil.rmtree(it.dir, ignore_errors=True)
    else:
        mixes = {n: os.path.join(SET, n, "mixture.wav") for n in by}
    for name, rs in by.items():
        inp, outp = os.path.join(work_item, "b.txt"), os.path.join(work_item, "f.json")
        open(inp, "w", encoding="utf-8").write("".join("%.6f %.6f %.6f %.6f\n" % tuple(r["box"]) for r in rs))
        app.run(["--load", mixes[name], "--loop", "0:25", "--window", "1600x900", "--isolate-panel", "open", "--isolate-map",
                 "--isolate-box-features", "%s=%s" % (inp, outp)])
        f = json.load(open(outp, encoding="utf-8"))["boxes"]
        for r, fb in zip(rs, f):
            r["f"], r["fok"], r["guess"] = fb["f"], fb["ok"], fb["guess"]
        print("%-50s %d boxes" % (name[:50], len(rs)), flush=True)
    D["features"] = FEATS
    json.dump(D, open(a.out, "w", encoding="utf-8"), indent=0)
    shutil.rmtree(work_item, ignore_errors=True)
    shutil.rmtree(app.tmp, ignore_errors=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe")
    ap.add_argument("--work")
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("collect")
    c.add_argument("--set", choices=["dev", "eval"], required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--random", type=int, default=40)
    c.add_argument("--player", type=int, default=12)
    c.add_argument("--part", default="0/1", help="k/N: only the items i with i %% N == k (run N of these side by side)")
    f = sub.add_parser("fit")
    f.add_argument("--dev", required=True)
    f.add_argument("--inc", required=True)
    f.add_argument("--box1-lo", type=float, default=0.0, help="box 1's margins (from box1)")
    f.add_argument("--box1-hi", type=float, default=0.0)
    b = sub.add_parser("box1")
    b.add_argument("--out", required=True)
    b.add_argument("--part", default="0/1", help="k/N: only the dev songs j (windows 3j .. 3j + 2) with j %% N == k")
    b.add_argument("--rows", action="append", help="merge the rows of earlier --part runs instead of running the app")
    r = sub.add_parser("refeat")
    r.add_argument("--rows", required=True)
    r.add_argument("--out", required=True)
    k = sub.add_parser("check")
    k.add_argument("--rows", action="append", required=True)
    k.add_argument("--out", required=True)
    a = ap.parse_args()
    if a.cmd in ("collect", "check", "refeat", "box1") and a.work:
        os.makedirs(a.work, exist_ok=True)
    {"collect": collect, "fit": fit, "check": check, "refeat": refeat, "box1": box1}[a.cmd](a)


if __name__ == "__main__":
    main()
