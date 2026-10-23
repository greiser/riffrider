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
  (e)  the previous build (--ref-exe, 943ec2c) with its Lead guitar solo preset (250 Hz - 3.15 kHz)
  (f)  plain 200 Hz - 5 kHz band-pass (4th-order Butterworth, zero phase)

True played notes: multi-pitch analysis of the TRUE guitar stem (CQT, 8 harmonics, up to 5 notes per frame by
iterative harmonic subtraction); a note counts when it is one of the frame's notes in at least 8 % of the active
frames. "In band" = its fundamental lies between the handles; "named" = the readout lists it as a loop note in the band.

Usage:  evalvenv\\Scripts\\python.exe src\\isolate\\eval\\fit_eval.py --exe build\\riffrider.exe --ref-exe <943ec2c riffrider.exe>
            --cache <private RIFFRIDER_CACHE with the models junction> --out src\\isolate\\eval\\results
"""
import argparse, json, os, shutil, subprocess, tempfile, time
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default="build/riffrider.exe")
    ap.add_argument("--ref-exe", required=True)
    ap.add_argument("--prev-exe", default="", help="the previous build for row (a0p) (its no-model fit)")
    ap.add_argument("--cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--tracks", default="")
    ap.add_argument("--resume", action="store_true", help="keep the tracks already in <out>/fit_eval.json")
    ap.add_argument("--fast", action="store_true", help="only the no-model rows (a0, a0e, a0h), (d), (df), (e), (f)")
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
    names = sorted(os.listdir(SET)) if not a.tracks else a.tracks.split(";")
    rows = []
    jp = os.path.join(a.out, "fit_eval.json")
    if a.resume and os.path.exists(jp):
        rows = [r for r in json.load(open(jp, encoding="utf-8")) if r["track"] in names]
    done = {r["track"] for r in rows}
    try:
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
            row["e"] = batch(ref, tr, ["preset=lead,amount=%g" % AMOUNT])["preset=lead,amount=%g" % AMOUNT]
            row["f"] = eq_baseline(tr)
            rows.append(row)
            rows.sort(key=lambda r: names.index(r["track"]))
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
        ("e", "(e) previous build, Lead guitar solo preset"), ("f", "(f) plain 200 Hz - 5 kHz band-pass")]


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
    if have("a"):
        L += ["", "## With the guitar listener per track (GRR gain dB / retention dB / SI-SDR dB)", "",
              "| track | fit band | (a) | (a1) | (ah) | (c) | first / final (s) | pieces | notes in the band |", "|---|---|---|---|---|---|---|---|---|"]
        for r in rows:
            L.append("| %s | %s (%.0f-%.0f Hz) | %s | %s | %s | %s | %.1f / %.1f | %d | %s |" % (
                r["track"], r["fit"]["band"].replace("Band ", ""), r["fit"]["lowHz"], r["fit"]["highHz"], f3(r["a"]), f3(r["a1"]),
                f3(r["a_harm"]), f3(r["c"]), r["fit"]["firstSeconds"], r["fit"]["seconds"], r["fit"]["pieces"], r["fit"]["notesInBand"]))
    open(os.path.join(out, "fit_eval.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")
    print("\n".join(L))


if __name__ == "__main__":
    import sys
    if len(sys.argv) == 3 and sys.argv[1] == "--table-only":
        write_table(json.load(open(sys.argv[2], encoding="utf-8")), os.path.dirname(os.path.abspath(sys.argv[2])))
    else:
        main()
