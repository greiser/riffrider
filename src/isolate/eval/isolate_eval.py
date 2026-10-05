"""Isolate solo: objective evaluation against the bar (dev-only; never shipped).

For every excerpt of the guitar eval set (true isolated guitar stems) it measures, with the TRUE stems
pushed through the same processing (guitar = guitar.wav, rest = mixture - guitar):
  GRR gain   guitar-to-rest energy ratio of the output minus that of the plain mix (dB)
  retention  guitar energy out / in (dB): how much of the guitar itself is kept
  flutter    artifact measure: how much the per-bin gain jumps from one 11.6 ms frame to the next
             (dB, power weighted, estimated from the processed MIX like the the reference app bar measured it;
             0 for a static EQ; musical noise / warbling grows with it)
  fit err    how much of the processed mix a per-bin gain does NOT explain (dB; added noise/distortion)

Methods
  (a) ours, "Lead guitar solo" preset (handles only)
  (b) ours, frequency handles tuned per track by a grid search over handle positions (what a user can
      reach with the two handles; pan window off)
  (b2) ours, handles + the optional stereo window, tuned per track the same way (user-reachable box)
  (c) baseline: fixed 200 Hz - 5 kHz band-pass EQ like Transcribe! (4th-order Butterworth)
  (d) oracle frequency + stereo box: the best box per track by a fine grid search with the true stems
      (python model of the same mask; the ceiling of the the reference app method)
  (e) the reference app Isolate (bar/the reference app/audio/<track>/isolated_export.wav, its best of
      ~26 settings found with the true stems), scored with the bar's own estimator (metric.py)

Ours is measured two ways: exactly (the app applies the mask computed from the mix to the stems:
--isolate-batch / --isolate-apply) and, for (a)/(b)/(b2), also from the app's real playback-path render
of the mix (--render-wav) with the same estimator as the reference app (columns *_est).

Usage:  evalvenv\\Scripts\\python.exe src\\isolate\\eval\\isolate_eval.py --exe build\\riffmaster.exe --out <dir>
"""
import argparse, json, os, shutil, subprocess, sys, tempfile, time
import numpy as np
import soundfile as sf
import scipy.signal as ss

SET = r"C:/dev/deps/riffmaster/media/stemseval/guitar"
RS = r"C:/dev/deps/riffmaster/bar/the reference app/audio"
sys.path.insert(0, r"C:/dev/deps/riffmaster/bar/the reference app/tools")
import metric  # noqa: E402  (the bar's estimator, same as used for the reference app)

SR = 44100
SKIP = SR  # first and last second skipped, as the bar did
LOWS = [80, 100, 125, 160, 200, 250, 315, 400, 500, 630, 800, 1000, 1250, 1600]
HIGHS = [1000, 1250, 1600, 2000, 2500, 3150, 4000, 5000, 6300, 8000, 10000, 16000]
MIN_KEEP = -12.0   # tuned settings keep at least as much guitar as the reference app did on that track (comparable
                   # retention; its own best setting keeps -10 .. -22 dB), and never less than -12 dB without a bar
TUNED_AMOUNT = "amount=-60"   # tuned settings use the deepest slider position (user-reachable)
db = lambda v: 10 * np.log10(max(v, 1e-30))


def rs_folder(track):
    return os.path.join(RS, track.replace(" - ", "_").replace(" ", "_").replace("(", "").replace(")", ""))


class App:
    def __init__(self, exe, work):
        self.exe = os.path.abspath(exe)
        self.env = dict(os.environ, RIFFMASTER_CACHE=os.path.join(work, "cache"))
        self.calls = 0

    def run(self, args, timeout=600):
        self.calls += 1
        p = subprocess.run([self.exe] + args, capture_output=True, text=True, env=self.env, timeout=timeout)
        if p.returncode != 0:
            raise RuntimeError("riffmaster %s -> %d\n%s" % (" ".join(args), p.returncode, p.stderr[-3000:]))
        return p.stderr


def energy(x):
    x = x[SKIP:len(x) - SKIP]
    return float((x.astype(np.float64) ** 2).sum())


class Track:
    def __init__(self, name, work):
        self.name = name
        d = os.path.join(SET, name)
        self.mix_path = os.path.join(d, "mixture.wav")
        self.m, _ = sf.read(self.mix_path, dtype="float32")
        self.g, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float32")
        self.r = self.m - self.g
        self.dir = os.path.join(work, "t_" + str(abs(hash(name)) % 10**8))
        os.makedirs(self.dir, exist_ok=True)
        self.gp = os.path.join(self.dir, "guitar.wav")
        self.rp = os.path.join(self.dir, "rest.wav")
        sf.write(self.gp, self.g, SR, subtype="FLOAT")
        sf.write(self.rp, self.r, SR, subtype="FLOAT")
        self.eg, self.er = energy(self.g), energy(self.r)
        self.grr_in = db(self.eg / self.er)

    def score(self, gout, rout):
        eg, er = energy(gout), energy(rout)
        return dict(grr_gain=db(eg / er) - self.grr_in, keep=db(eg / self.eg), rest_keep=db(er / self.er))


def batch(app, tr, specs):
    """Apply each spec's mask to the true guitar and rest through the app; return scores per spec."""
    out = {}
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


def best(scores, min_keep=MIN_KEEP):
    ok = {k: v for k, v in scores.items() if v["keep"] >= min_keep}
    pool = ok or scores
    k = max(pool, key=lambda s: pool[s]["grr_gain"])
    return k, pool[k]


def spec(lo, hi, pan=None, extra=TUNED_AMOUNT):
    s = "f=%g-%g,%s" % (lo, hi, extra)
    if pan:
        s += ",pan=%g..%g" % pan
    return s


def flutter_and_fit(y, tr):
    """Estimator from the processed MIX (as the the reference app bar was scored): per-bin mask M = Y X*/|X|^2."""
    n = min(len(y), len(tr.m))
    y, m = y[:n], tr.m[:n]
    s, e = SKIP, n - SKIP
    Y, X = metric.stft(y[s:e]), metric.stft(m[s:e])
    P = np.abs(X) ** 2
    Mk = Y * X.conj() / (P + 1e-3 * P.mean() + 1e-20)
    mag = np.abs(Mk)
    Mk = np.where(mag > 2, Mk * 2 / np.maximum(mag, 1e-20), Mk)
    ldb = 20 * np.log10(np.maximum(np.abs(Mk), 1e-3))  # floor -60 dB
    w = (np.abs(Y) ** 2)[..., 1:] + (np.abs(Y) ** 2)[..., :-1]
    fl = float((np.abs(np.diff(ldb, axis=-1)) * w).sum() / w.sum())
    resid = float((np.abs(Y - Mk * X) ** 2).sum())
    fit = db(resid / float((np.abs(Y) ** 2).sum()))
    return fl, fit


def est_scores(y, tr):
    """The bar's estimator (metric.scores) on a processed mix aligned to the mixture."""
    d = metric.scores(y, tr.m.astype(np.float64), tr.g.astype(np.float64))
    return dict(grr_gain=d["grr_mask"] - d["grr_in"], keep=d["guitar_keep_db"], rest_keep=d["rest_keep_db"],
                fit_err=d["mask_fit_err_db"])


def render_mix(app, tr, args, name):
    out = os.path.join(tr.dir, name + ".wav")
    app.run(["--load", tr.mix_path, "--no-audio", "--seek", "0", "--render-wav", out, "--render-float"] + args)
    y, _ = sf.read(out, dtype="float64")
    os.remove(out)
    n = len(tr.m)
    if len(y) < n:
        y = np.vstack([y, np.zeros((n - len(y), 2))])
    return y[:n]


# ---- python model of the same mask (fast grid evaluation with the true stems) ----
class Model:
    def __init__(self, tr, edge=1 / 6, g=0.001):
        from scipy.ndimage import uniform_filter
        G, R, X = metric.stft(tr.g[SKIP:-SKIP]), metric.stft(tr.r[SKIP:-SKIP]), metric.stft(tr.m[SKIP:-SKIP])
        self.PG = (np.abs(G) ** 2).sum(1)
        self.PR = (np.abs(R) ** 2).sum(1)  # (F, T)
        L2, R2 = np.abs(X[:, 0]) ** 2, np.abs(X[:, 1]) ** 2
        L2s, R2s = uniform_filter(L2, 3, mode="nearest"), uniform_filter(R2, 3, mode="nearest")
        pan = (np.sqrt(R2s) - np.sqrt(L2s)) / (np.sqrt(R2s) + np.sqrt(L2s) + 1e-20)
        self.f = np.fft.rfftfreq(2048, 1 / SR)
        self.NB = 80
        self.pb = np.clip(((pan + 1) / 2 * self.NB).astype(int), 0, self.NB - 1).ravel()
        self.centers = -1 + (np.arange(self.NB) + 0.5) * 2 / self.NB
        self.edge, self.g = edge, g
        self.egt, self.ert = self.PG.sum(), self.PR.sum()
        self.grr_in = db(self.egt / self.ert)

    def band(self, lo, hi):
        f, e = self.f, self.edge
        lf = np.log2(np.maximum(f, 1e-9))
        a = np.clip((lf - (np.log2(lo) - e / 2)) / e, 0, 1)
        b = np.clip(((np.log2(hi) + e / 2) - lf) / e, 0, 1)
        w = 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))
        w[f <= 0] = 0
        return w

    def panw(self, lo, hi, E=0.12):
        c = self.centers
        if lo is None:
            return np.ones_like(c)
        a = np.ones_like(c) if lo <= -1 else np.clip((c - (lo - E / 2)) / E, 0, 1)
        b = np.ones_like(c) if hi >= 1 else np.clip(((hi + E / 2) - c) / E, 0, 1)
        return 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))

    def scores(self, lo, hi, windows):
        """GRR gain and retention for one band and a list of pan windows ((None, None) = no window)."""
        g, NB, pb = self.g, self.NB, self.pb
        B = self.band(lo, hi)[:, None]
        hg1 = np.bincount(pb, (self.PG * B).ravel(), NB)
        hg2 = np.bincount(pb, (self.PG * B * B).ravel(), NB)
        hr1 = np.bincount(pb, (self.PR * B).ravel(), NB)
        hr2 = np.bincount(pb, (self.PR * B * B).ravel(), NB)
        PW = np.array([self.panw(a, b) for a, b in windows])
        eg = g * g * self.egt + 2 * g * (1 - g) * PW @ hg1 + (1 - g) ** 2 * (PW ** 2) @ hg2
        er = g * g * self.ert + 2 * g * (1 - g) * PW @ hr1 + (1 - g) ** 2 * (PW ** 2) @ hr2
        return 10 * np.log10(eg / er) - self.grr_in, 10 * np.log10(eg / self.egt)

    def search(self, pan_step, top=1, min_keep=MIN_KEEP):
        pans = [round(v, 2) for v in np.arange(-1, 1.001, pan_step)]
        windows = [(a, b) for a in pans for b in pans if b > a + 0.05]
        cand = []
        for lo in LOWS:
            for hi in HIGHS:
                if hi < lo * 1.25:
                    continue
                gain, keep = self.scores(lo, hi, windows)
                for i in np.argsort(-np.where(keep >= min_keep, gain, -99))[:top]:
                    if keep[i] >= min_keep:
                        cand.append((float(gain[i]), float(keep[i]), lo, hi, windows[i]))
        cand.sort(key=lambda c: -c[0])
        return cand[:top]


def eq_baseline(tr):
    sos = ss.butter(4, [200, 5000], btype="bandpass", fs=SR, output="sos")
    gf = ss.sosfilt(sos, tr.g.astype(np.float64), axis=0)
    rf = ss.sosfilt(sos, tr.r.astype(np.float64), axis=0)
    d = tr.score(gf, rf)
    y = gf + rf
    d["flutter"], d["fit_err"] = flutter_and_fit(y, tr)
    return d


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/riffmaster.exe")
    ap.add_argument("--out", required=True)
    ap.add_argument("--tracks", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="isoeval_")
    app = App(a.exe, work)
    tracks = sorted(os.listdir(SET)) if not a.tracks else a.tracks.split(";")
    rows = []
    t0 = time.time()
    try:
        for name in tracks:
            tr = Track(name, work)
            row = dict(track=name, grr_mix=tr.grr_in)
            # (e) the reference app first: its retention sets the tuned settings' retention floor
            rf = os.path.join(rs_folder(name), "isolated_export.wav")
            mk = MIN_KEEP
            if os.path.exists(rf):
                d, ya = metric.evaluate(rf, name)
                row["e"] = dict(grr_gain=d["grr_mask"] - d["grr_in"], keep=d["guitar_keep_db"], rest_keep=d["rest_keep_db"],
                                fit_err=d["mask_fit_err_db"])
                row["e"]["flutter"], _ = flutter_and_fit(ya, tr)
                try:
                    row["e"]["setting"] = json.load(open(os.path.join(rs_folder(name), "settings.json")))["the reference app"]
                except Exception:
                    pass
                mk = row["e"]["keep"]
            row["min_keep"] = mk
            # (a) preset
            pa = "preset=lead,amount=-40"
            row["a"] = batch(app, tr, [pa])[pa]
            # (b) handles only: grid
            specs = [spec(lo, hi) for lo in LOWS for hi in HIGHS if hi >= lo * 1.25]
            sb = batch(app, tr, specs)
            kb, row["b"] = best(sb, mk)
            row["b"]["spec"] = kb
            row["grid_b"] = {k: [v["grr_gain"], v["keep"]] for k, v in sb.items()}
            # (b2) handles + stereo window on the user grid (pan handles in 0.2 steps): the python model of the
            # mask ranks every box, the app measures the 32 best exactly, the best measured one is reported.
            model = Model(tr)
            cands = model.search(0.2, top=32, min_keep=mk)
            s2 = batch(app, tr, [spec(c[2], c[3], c[4]) for c in cands] + [row["b"]["spec"]])
            k2, row["b2"] = best(s2, mk)
            row["b2"]["spec"] = k2
            row["b2"]["model_vs_app"] = [(spec(c[2], c[3], c[4]), c[0], s2[spec(c[2], c[3], c[4])]["grr_gain"]) for c in cands[:4]]
            # (d) oracle box: fine pan grid (0.1), best by the model, then measured exactly by the app
            dc = model.search(0.1, top=1, min_keep=mk)[0]
            dspec = spec(dc[2], dc[3], dc[4])
            row["d"] = batch(app, tr, [dspec])[dspec]
            row["d"]["spec"] = dspec
            row["d"]["model"] = dc[0]
            # the same settings through the REAL playback path (mix render), scored like the reference app
            for key, sp in (("a", pa), ("b", row["b"]["spec"]), ("b2", row["b2"]["spec"])):
                y = render_mix(app, tr, ["--isolate", sp], key)
                row[key]["flutter"], row[key]["fit_err"] = flutter_and_fit(y, tr)
                row[key + "_est"] = est_scores(y, tr)
            # (c) EQ baseline, (d) oracle box
            row["c"] = eq_baseline(tr)
            rows.append(row)
            print("%-42s a %+5.1f  b %+5.1f  b2 %+5.1f  c %+5.1f  d %+5.1f  e %s   (%.0f s)" % (
                name, row["a"]["grr_gain"], row["b"]["grr_gain"], row["b2"]["grr_gain"], row["c"]["grr_gain"],
                row["d"]["grr_gain"], ("%+5.1f" % row["e"]["grr_gain"]) if "e" in row else "  -", time.time() - t0), flush=True)
            json.dump(rows, open(os.path.join(a.out, "isolate_eval.json"), "w"), indent=1)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    write_table(rows, a.out)


def write_table(rows, out):
    keys = [("a", "(a) ours, Lead guitar solo preset"), ("b", "(b) ours, handles tuned (frequency only)"),
            ("b2", "(b2) ours, handles + stereo window tuned"), ("c", "(c) 200 Hz-5 kHz band-pass EQ (Transcribe!-like)"),
            ("d", "(d) oracle frequency + stereo box (ceiling)"), ("e", "(e) the reference app Isolate")]
    L = ["# Isolate solo: guitar eval set (13 excerpts, true stems)", "",
         "GRR gain = guitar-to-rest energy ratio of the output minus the plain mix's (dB, higher = the guitar stands out more). "
         "Retention = guitar energy kept (dB, 0 = all of it). Flutter = mean frame-to-frame jump of the per-bin gain (dB, "
         "artifact measure; 0 = static EQ). Fit err = part of the output a per-bin gain does not explain (dB, lower = cleaner). "
         "Tuned settings (b, b2, d) keep at least as much guitar as the reference app's own best setting did on that track (column 'floor'), and use the deepest Rest level (-60 dB).", "",
         "| method | mean GRR gain | min | max | mean retention | mean flutter | mean fit err | beats (e) on |",
         "|---|---|---|---|---|---|---|---|"]
    for k, label in keys:
        v = [r[k] for r in rows if k in r]
        if not v:
            continue
        g = np.array([x["grr_gain"] for x in v])
        keep = np.mean([x["keep"] for x in v])
        fl = np.mean([x["flutter"] for x in v if "flutter" in x]) if any("flutter" in x for x in v) else float("nan")
        fe = np.mean([x["fit_err"] for x in v if "fit_err" in x]) if any("fit_err" in x for x in v) else float("nan")
        beats = sum(1 for r in rows if k in r and "e" in r and r[k]["grr_gain"] > r["e"]["grr_gain"]) if k != "e" else ""
        L.append("| %s | %+.1f | %+.1f | %+.1f | %.1f | %s | %s | %s |" % (label, g.mean(), g.min(), g.max(), keep,
                 "-" if np.isnan(fl) else "%.2f" % fl, "-" if np.isnan(fe) else "%.1f" % fe,
                 ("%d / %d" % (beats, len(v))) if beats != "" else ""))
    L += ["", "Same settings rendered through the app's playback path and scored with the bar's estimator (as the reference app was):", "",
          "| method | mean GRR gain (estimated) | mean retention (estimated) |", "|---|---|---|"]
    for k, label in (("a_est", "(a)"), ("b_est", "(b)"), ("b2_est", "(b2)")):
        v = [r[k] for r in rows if k in r]
        if v:
            L.append("| %s | %+.1f | %.1f |" % (label, np.mean([x["grr_gain"] for x in v]), np.mean([x["keep"] for x in v])))
    L += ["", "## Per track (GRR gain dB / retention dB)", "",
          "| track | mix GRR | floor | (a) | (b) | (b) handles | (b2) | (b2) box | (c) | (d) | (e) |", "|---|---|---|---|---|---|---|---|---|---|---|"]
    f = lambda x: "%+.1f / %.1f" % (x["grr_gain"], x["keep"])
    for r in rows:
        L.append("| %s | %.1f | %.1f | %s | %s | %s | %s | %s | %s | %s | %s |" % (
            r["track"], r["grr_mix"], r.get("min_keep", MIN_KEEP), f(r["a"]), f(r["b"]), r["b"]["spec"].split(",")[0][2:], f(r["b2"]),
            r["b2"]["spec"].replace("," + TUNED_AMOUNT, "").replace("f=", ""), f(r["c"]), f(r["d"]), f(r["e"]) if "e" in r else "-"))
    open(os.path.join(out, "isolate_eval.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L))


if __name__ == "__main__":
    main()
