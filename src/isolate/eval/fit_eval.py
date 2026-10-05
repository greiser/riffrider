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
  (a)  ours: "Fit to the solo", one click, the whole excerpt as the loop (--isolate-fit 0:25)
  (a+) ours: the same with "Fuller tone" on (the fit then optimizes for that mask)
  (b)  ours: "Lead guitar solo" preset with the excerpt looped (it fits, = (a)); (b0) the preset without a loop
  (c)  a simulated user from the fit with Snap on: at most 10 semitone nudges of the two handles (any split);
       the best reachable band (ranked with the true stems by a model of the mask, the 6 best measured by the app)
  (d)  frequency-only ORACLE: the best single band per track, fine grid (1/8 semitone, both handles free, up to
       three octaves wide) ranked with the true stems by the model, the 6 best measured exactly by the app
  (e)  the previous build (--ref-exe, 943ec2c) with its Lead guitar solo preset (250 Hz - 3.15 kHz)
  (f)  plain 200 Hz - 5 kHz band-pass (4th-order Butterworth)

Usage:  evalvenv\\Scripts\\python.exe src\\isolate\\eval\\fit_eval.py --exe build\\riffrider.exe --ref-exe <943ec2c riffrider.exe>
            --cache <private RIFFRIDER_CACHE with the models junction> --out src\\isolate\\eval\\results
"""
import argparse, json, os, shutil, subprocess, tempfile, time
import numpy as np
import soundfile as sf
import scipy.signal as ss

SET = r"C:/dev/deps/riffmaster/media/stemseval/guitar"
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
    for i, lo in enumerate(grid):
        his = grid[i:i + 8 * 36 + 1]
        g = model_scores(tr, np.full(len(his), lo), his)
        j = int(np.argmax(g))
        best.append((float(g[j]), lo, float(his[j])))
        # keep a few runners-up from this lo too
    best.sort(key=lambda c: -c[0])
    return best[:top]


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
    return tr.score(ss.sosfilt(sos, tr.g.astype(np.float64), axis=0), ss.sosfilt(sos, tr.r.astype(np.float64), axis=0))


def fit(app, tr, extra):
    rep = os.path.join(tr.dir, "fit.json")
    t0 = time.time()
    args = ["--load", tr.mix_path, "--no-audio", "--isolate-fit", "0:25", "--isolate-report", rep, "--exit-after", "0.1"]
    if extra:
        args[3:3] = ["--isolate", extra]
    app.run(args)
    j = json.load(open(rep, encoding="utf-8"))
    j["fit"]["wall"] = time.time() - t0
    return j


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/riffrider.exe")
    ap.add_argument("--ref-exe", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--tracks", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    work = tempfile.mkdtemp(prefix="fiteval_")
    app, ref = App(a.exe, a.cache), App(a.ref_exe, a.cache)
    names = sorted(os.listdir(SET)) if not a.tracks else a.tracks.split(";")
    rows = []
    try:
        for name in names:
            tr = Track(name, work)
            row = dict(track=name, grr_mix=tr.grr_in)
            fj = fit(app, tr, "")
            lo, hi = fj["fit"]["lowHz"], fj["fit"]["highHz"]
            row["fit"] = dict(lowHz=lo, highHz=hi, band=fj["band"], notesInBand=fj["notesInBand"], source=fj["fit"]["source"],
                              seconds=fj["fit"]["seconds"], estGainDb=fj["fit"]["estGainDb"])
            fj2 = fit(app, tr, "fuller=on,amount=%g" % AMOUNT)
            lo2, hi2 = fj2["fit"]["lowHz"], fj2["fit"]["highHz"]
            row["fit_fuller"] = dict(lowHz=lo2, highHz=hi2)
            # preset with the excerpt looped (fits) and without
            pj = os.path.join(tr.dir, "preset.json")
            app.run(["--load", tr.mix_path, "--no-audio", "--loop", "0:25", "--isolate-preset", "lead", "--isolate-report", pj, "--exit-after", "0.1"])
            pp = json.load(open(pj, encoding="utf-8"))["params"]
            oc = oracle_cands(tr)
            nc = nudge_cands(tr, lo, hi)
            specs = [spec(lo, hi), spec(lo2, hi2, ",fuller=on"), spec(pp["lowHz"], pp["highHz"]), "preset=lead,amount=%g" % AMOUNT]
            specs += [spec(c[1], c[2]) for c in oc] + [spec(c[1], c[2]) for c in nc]
            sc = batch(app, tr, specs)
            row["a"] = sc[spec(lo, hi)]
            row["a_fuller"] = sc[spec(lo2, hi2, ",fuller=on")]
            row["b"] = dict(sc[spec(pp["lowHz"], pp["highHz"])], lowHz=pp["lowHz"], highHz=pp["highHz"])
            row["b0"] = sc["preset=lead,amount=%g" % AMOUNT]
            ko = max((spec(c[1], c[2]) for c in oc), key=lambda k: sc[k]["grr_gain"])
            row["d"] = dict(sc[ko], spec=ko)
            kn = max([spec(c[1], c[2]) for c in nc] + [spec(lo, hi)], key=lambda k: sc[k]["grr_gain"])
            nn = next((c[3] for c in nc if spec(c[1], c[2]) == kn), 0)
            row["c"] = dict(sc[kn], spec=kn, nudges=nn)
            row["e"] = batch(ref, tr, ["preset=lead,amount=%g" % AMOUNT])["preset=lead,amount=%g" % AMOUNT]
            row["f"] = eq_baseline(tr)
            rows.append(row)
            print("%-40s a %+5.1f (%s)  c %+5.1f  d %+5.1f  e %+5.1f  f %+5.1f  fit %.0f s" % (
                name, row["a"]["grr_gain"], row["fit"]["band"], row["c"]["grr_gain"], row["d"]["grr_gain"],
                row["e"]["grr_gain"], row["f"]["grr_gain"], row["fit"]["seconds"]), flush=True)
            json.dump(rows, open(os.path.join(a.out, "fit_eval.json"), "w"), indent=1)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    write_table(rows, a.out)


ROWS = [("a", "(a) ours: Fit to the solo, one click"), ("a_fuller", "(a+) ours: Fit to the solo with Fuller tone"),
        ("b", "(b) ours: Lead guitar solo preset, excerpt looped"), ("b0", "(b0) ours: Lead guitar solo preset, no loop"),
        ("c", "(c) snap user, <= 10 semitone nudges from the fit"), ("d", "(d) frequency-only oracle (reference)"),
        ("e", "(e) previous build 943ec2c, Lead guitar solo preset"), ("f", "(f) plain 200 Hz - 5 kHz band-pass")]


def write_table(rows, out):
    m = lambda k, f: float(np.mean([r[k][f] for r in rows]))
    a, d = m("a", "grr_gain"), m("d", "grr_gain")
    wide = 3.0
    beat = sum(1 for r in rows if r["a"]["grr_gain"] >= r["e"]["grr_gain"] + wide and r["a"]["grr_gain"] >= r["f"]["grr_gain"] + wide)
    checks = [
        ("(a) mean within 3 dB of (d)", d - a <= 3.0, "%+.2f vs %+.2f dB" % (a, d)),
        ("(a) mean at least +10 dB", a >= 10.0, "%+.2f dB" % a),
        ("(a) beats (e) and (f) by >= %.0f dB on >= 11 of %d" % (wide, len(rows)), beat >= 11, "%d of %d" % (beat, len(rows))),
        ("(a) mean retention >= (d)'s", m("a", "keep") >= m("d", "keep"), "%.2f vs %.2f dB" % (m("a", "keep"), m("d", "keep"))),
        ("(a) mean SI-SDR >= (d)'s", m("a", "sisdr") >= m("d", "sisdr"), "%.2f vs %.2f dB" % (m("a", "sisdr"), m("d", "sisdr"))),
        ("(c) mean within 1.5 dB of (d)", d - m("c", "grr_gain") <= 1.5, "%+.2f vs %+.2f dB" % (m("c", "grr_gain"), d)),
    ]
    L = ["# Isolate solo, frequency handles only: guitar eval set (%d excerpts, true stems)" % len(rows), "",
         "The true guitar and rest (mixture - guitar) through the app's own mask; stereo window off, guitar stem off, "
         "rest -40 dB. GRR gain = guitar-to-rest over the plain mix (dB). Retention = guitar energy kept (dB). SI-SDR = "
         "processed mix against the true, unprocessed guitar (dB). First and last second skipped. See fit_eval.py.", "",
         "| method | mean GRR gain | min | max | mean retention | mean SI-SDR |", "|---|---|---|---|---|---|"]
    for k, label in ROWS:
        g = np.array([r[k]["grr_gain"] for r in rows])
        L.append("| %s | %+.1f | %+.1f | %+.1f | %.1f | %.1f |" % (label, g.mean(), g.min(), g.max(), m(k, "keep"), m(k, "sisdr")))
    L += ["", "| check | result | value |", "|---|---|---|"]
    L += ["| %s | %s | %s |" % (c, "PASS" if ok else "FAIL", v) for c, ok, v in checks]
    L += ["", "## Per track (GRR gain dB / retention dB / SI-SDR dB)", "",
          "| track | fit band | (a) | (a+) | (c) | (d) oracle band | (d) | (e) | (f) |", "|---|---|---|---|---|---|---|---|---|"]
    f3 = lambda x: "%+.1f / %.1f / %.1f" % (x["grr_gain"], x["keep"], x["sisdr"])
    for r in rows:
        ob = r["d"]["spec"].split(",")[0][2:].split("-")
        L.append("| %s | %s (%.0f-%.0f Hz) | %s | %s | %s | %.0f-%.0f Hz | %s | %s | %s |" % (
            r["track"], r["fit"]["band"].replace("Band ", ""), r["fit"]["lowHz"], r["fit"]["highHz"], f3(r["a"]), f3(r["a_fuller"]),
            f3(r["c"]), float(ob[0]), float(ob[1]), f3(r["d"]), f3(r["e"]), f3(r["f"])))
    L += ["", "Fit time per excerpt (guitar finder, one 13.4 s chunk, CPU): mean %.1f s." % np.mean([r["fit"]["seconds"] for r in rows])]
    open(os.path.join(out, "fit_eval.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L))


if __name__ == "__main__":
    import sys
    if len(sys.argv) == 3 and sys.argv[1] == "--table-only":
        write_table(json.load(open(sys.argv[2], encoding="utf-8")), os.path.dirname(os.path.abspath(sys.argv[2])))
    else:
        main()
