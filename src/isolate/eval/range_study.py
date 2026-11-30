"""Round 12 ("iso-refine"), dev-only, never shipped: calibrate the no-stem readout's RANGE for the guitar's gain over the
rest in a box (SoloMap.h GainGuess, SoloMap.cpp NoStemGainGuess, constants in GuessCoef.inc).

Without the stems the readout's single estimate (EstimateRegionGain) was off by up to 7.75 dB on the 13 eval excerpts (RMS
3.97; round 10's verifier), so round 11 showed no number. Round 12 shows a range that holds the true gain. The range is
computed in the app from the estimate's OWN features (SoloMap.cpp BoxGuessFeatures: the readout's gain and keep, the
unsharpened share's gain and keep, the spot estimate's, the mix in the box, the box's size and place, the loop's estimated
guitar-to-rest): center = estimate + bias . features, spread = exp(w . features), range = center + [qLo, qHi] x spread.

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
  fit       on the dev rows only: bias by least squares on the error (true - estimate), spread by least squares on the
            log of the absolute residual, then the quantiles of residual / spread with a margin so that the dev windows'
            default boxes are all inside and 97 % of every dev box. Writes GuessCoef.inc.
  check     the range the CURRENT build states (rounded outward, as shown) against the true gain: eval default boxes,
            p6, random and player-like boxes, and the dev windows; coverage, width, how many show no number (> 14 dB).

  python -I range_study.py --exe <riffrider.exe> --work <tmp dir> collect --set dev|eval --out <rows.json>
  python -I range_study.py fit --dev <dev rows.json> --inc <GuessCoef.inc>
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


def design(F):
    return np.hstack([np.ones((len(F), 1)), F])


def ridge(X, t, w, lam):
    A = (X * w[:, None]).T @ X + lam * np.eye(X.shape[1])
    A[0, 0] -= lam
    return np.linalg.solve(A, (X * w[:, None]).T @ t)


def model(X, e, w, lam, floor=0.7, smin=0.7, smax=30.0):
    """bias by ridge least squares on the estimate's error; spread by ridge least squares on log(|residual| + floor)"""
    b = ridge(X, e, w, lam)
    res = e - X @ b
    s = ridge(X, np.log(np.abs(res) + floor), w, lam)
    return b, s


def fit(a):
    D = json.load(open(a.dev, encoding="utf-8"))
    assert D["set"] == "dev", "the range is calibrated on the dev windows only"
    # Round 12 i1: the map's numbered spots (box 1 on opening Isolate, spots 2 and 3) never show a number: each is the best
    # ESTIMATE of thousands of boxes, and on the dev windows box 1's estimate was off by -31 .. +4.5 dB (mean -4.6: the best
    # of many reads high), more than any useful range. The range is calibrated on the boxes a player draws (random and
    # player-like boxes), the only ones that can show it; the spot features are left out (zero).
    allrows = [r for r in D["rows"] if r["fok"]]
    rows = [r for r in allrows if r["kind"] in ("random", "player")]
    F = np.array([r["f"] for r in rows])
    assert F.shape[1] == NF, "rows have %d features, the app %d: run refeat with the current build" % (F.shape[1], NF)
    F[:, 17] = 0.0
    F[:, 18] = 0.0
    e = np.array([r["trueGain"] - r["f"][0] for r in rows])   # the error of the readout's estimate
    kind = np.array([r["kind"] for r in rows])
    song = np.array([r["item"].split(" @")[0] for r in rows])
    isdef = kind == "default"
    w = np.where(isdef, a.wdefault, 1.0)
    # every feature is clamped to the range the dev windows cover (the app does the same): no extrapolation past them
    fmin, fmax = F.min(axis=0), F.max(axis=0)
    X = design(np.clip(F, fmin, fmax))
    smin, smax = 0.7, 30.0
    # the quantiles come from OUT-OF-SONG residuals (each dev song left out in turn, the model fitted on the other nine), so
    # the stated range holds on songs the model has not seen; the final model is then fitted on all 29 windows
    zcv = np.zeros(len(e))
    for s in sorted(set(song)):
        tr, te = song != s, song == s
        b, sw = model(X[tr], e[tr], w[tr], a.ridge)
        sp = np.clip(np.exp(X[te] @ sw), smin, smax)
        zcv[te] = (e[te] - X[te] @ b) / sp
    bias, sw = model(X, e, w, a.ridge)
    spread = np.clip(np.exp(X @ sw), smin, smax)
    center = X @ bias
    # the two quantiles: equal tails at a.cover of the out-of-song z, then widened by a.margin (z units)
    qlo = float(np.quantile(zcv, (1 - a.cover) / 2)) - a.margin
    qhi = float(np.quantile(zcv, 1 - (1 - a.cover) / 2)) + a.margin
    # what that gives out of song (the honest number) and in sample
    for tag, z in (("out of song", zcv), ("in sample", (e - center) / spread)):
        inside = (z >= qlo) & (z <= qhi)
        lo_, hi_ = F[:, 0] + center + qlo * spread, F[:, 0] + center + qhi * spread
        width = np.ceil(hi_) - np.floor(lo_)
        use = width <= 14
        parts = []
        for k in ("default", "random", "player"):
            m = (kind == k) & use
            parts.append("%s %d/%d shown, inside %.3f" % (k, m.sum(), (kind == k).sum(), inside[m].mean() if m.any() else float("nan")))
        print("%-12s %s; all shown %.2f inside %.3f, median width %.1f" % (tag, "; ".join(parts), use.mean(), inside[use].mean(), np.median(width[use])))
    print("dev boxes %d (defaults %d): error mean %+.2f RMS %.2f; quantiles %.3f .. %.3f (cover %.3f, margin %.2f)" %
          (len(e), isdef.sum(), e.mean(), np.sqrt((e ** 2).mean()), qlo, qhi, a.cover, a.margin))
    fmt = lambda v: ", ".join("%.6g" % x for x in v)
    txt = ("// Round 12 (\"iso-refine\"): written by src/isolate/eval/range_study.py fit from the 29 dev windows ONLY (%d boxes, %d of\n"
           "// them the default box on opening Isolate); the 13 eval excerpts are the check (results/r12/range_check.json).\n"
           "// Order: 1, then the features of BoxGuessFeatures (SoloMap.h). Quantiles from leave-one-song-out residuals, cover %.3f,\n"
           "// margin %.2f.\n"
           "constexpr double kGuessBias[kGuessFeatures + 1] = {%s};\n"
           "constexpr double kGuessSpread[kGuessFeatures + 1] = {%s};\n"
           "constexpr double kGuessQLo = %.6f, kGuessQHi = %.6f;\n"
           "constexpr double kGuessSpreadMin = %.3f, kGuessSpreadMax = %.3f;\n"
           "constexpr double kGuessFMin[kGuessFeatures] = {%s};\n"
           "constexpr double kGuessFMax[kGuessFeatures] = {%s};\n") % (len(e), isdef.sum(), a.cover, a.margin, fmt(bias), fmt(sw),
                                                                      qlo, qhi, smin, smax, fmt(fmin), fmt(fmax))
    open(a.inc, "w", encoding="utf-8", newline="\n").write(txt)
    print(txt)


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
    f.add_argument("--cover", type=float, default=0.95)
    f.add_argument("--margin", type=float, default=0.0)
    f.add_argument("--ridge", type=float, default=3.0)
    f.add_argument("--wdefault", type=float, default=3.0)
    r = sub.add_parser("refeat")
    r.add_argument("--rows", required=True)
    r.add_argument("--out", required=True)
    k = sub.add_parser("check")
    k.add_argument("--rows", action="append", required=True)
    k.add_argument("--out", required=True)
    a = ap.parse_args()
    if a.cmd in ("collect", "check", "refeat"):
        os.makedirs(a.work, exist_ok=True)
    {"collect": collect, "fit": fit, "check": check, "refeat": refeat}[a.cmd](a)


if __name__ == "__main__":
    main()
