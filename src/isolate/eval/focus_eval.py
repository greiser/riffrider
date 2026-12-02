"""Round 13 ("focus-any"): Tune in on ANY target, measured through the app's own mask with the true stems. Dev-only.

Targets: the 13 guitar excerpts (target = the guitar stem) and musdb20 excerpts for bass, vocals, hi-hat / cymbals (the drum
stem above 4 kHz, a zero-phase FFT split of the true drum stem, so target + rest = the mixture exactly) and "keys / other" (the
musdb "other" stem). For each target:

  skilled box  the region the TRUE target stem shows on a map like the app's: the narrowest band holding 80 % of the target's
               energy (quarter-tone columns), then the narrowest stereo range holding 90 % of it inside that band (rows of
               0.05). This is how a player who can hear the part well would draw the box; it uses the target alone, as an ear
               would, and does not look at the rest.
  oracle box   the box with the highest target-over-rest gain among boxes that keep at least -9 dB of the target, searched on a
               numpy model of the app's mask (band x stereo weights, rest -40 dB) over 1/4-octave edges and 0.1 stereo steps;
               its top candidates are then measured through the app.
  measured     every box through the app's own mask (--isolate-batch on the loaded mixture, applied to target.wav and rest.wav):
               gain = 10 log10(Et'/Er') - 10 log10(Et/Er), kept = 10 log10(Et'/Et), 1 s skipped at both ends.

With --stems-cache (the app's own stems for these mixtures), also the whole range through each available part ("part=") for
the same target (V2).

Every app run: --settings <private file>, RIFFRIDER_CACHE private, --log, --exit-after.

  python -I focus_eval.py --exe build\\riffrider.exe --work <dir> --out results.json [--stems-cache <dir>] [--only NAME]
"""
import argparse, json, os, shutil, subprocess, sys, tempfile, uuid

import numpy as np
import soundfile as sf

MEDIA = r"C:\dev\deps\riffrider\media\stemseval"
SR = 44100
SKIP = SR
MIN_HZ, MAX_HZ = 20.0, 20000.0
EDGE_OCT = 1.0 / 6.0
PAN_EDGE = 0.08       # outside the stereo range (round 13 iteration 3), as IsolateFilter.h
REST_DB = -40.0
KEEP_FLOOR_DB = -9.0


# ---------------------------------------------------------------- targets
def musdb_pick(n_per=3):
    base = os.path.join(MEDIA, "musdb20")
    rows = []
    for name in sorted(os.listdir(base)):
        d = os.path.join(base, name)
        mix = read(os.path.join(d, "mixture.wav"))
        e = {}
        for stem in ("bass", "vocals", "other", "drums"):
            x = read(os.path.join(d, stem + ".wav"))[: len(mix)]
            if stem == "drums":
                x = highpass(x, 4000.0)
            e[stem] = db(energy(x) / max(energy(mix - x), 1e-20))
        rows.append((name, e))
    picks = []
    for stem, kind in (("bass", "bass"), ("vocals", "vocals"), ("drums", "hihat"), ("other", "keys")):
        best = sorted(rows, key=lambda r: -r[1][stem])[:n_per]
        for name, e in best:
            picks.append({"name": name, "set": "musdb20", "stem": stem, "kind": kind, "inDb": e[stem]})
    return picks


def guitar_targets():
    base = os.path.join(MEDIA, "guitar")
    return [{"name": n, "set": "guitar", "stem": "guitar", "kind": "guitar"} for n in sorted(os.listdir(base))]


def read(p):
    x, sr = sf.read(p, dtype="float32", always_2d=True)
    assert sr == SR
    if x.shape[1] == 1:
        x = np.repeat(x, 2, axis=1)
    return x.astype(np.float64)


def highpass(x, hz):
    """zero-phase brick split with a 1/3-octave raised-cosine edge (so hp + lp = x exactly)"""
    n = len(x)
    X = np.fft.rfft(x, axis=0)
    f = np.fft.rfftfreq(n, 1.0 / SR)
    l = np.log2(np.maximum(f, 1e-3) / hz)
    w = np.clip((l + 1 / 6) / (1 / 3), 0, 1)
    w = 0.5 - 0.5 * np.cos(np.pi * w)
    return np.fft.irfft(X * w[:, None], n=n, axis=0)


def energy(x):
    x = x[SKIP: len(x) - SKIP] if len(x) > 3 * SKIP else x
    return float((x ** 2).sum())


def db(v):
    return 10 * np.log10(max(v, 1e-30))


def load_target(t, work):
    d = os.path.join(MEDIA, t["set"], t["name"])
    mix = read(os.path.join(d, "mixture.wav"))
    tg = read(os.path.join(d, t["stem"] + ".wav"))[: len(mix)]
    if t["kind"] == "hihat":
        tg = highpass(tg, 4000.0)
    rest = mix - tg
    tp, rp = os.path.join(work, "t.wav"), os.path.join(work, "r.wav")
    sf.write(tp, tg.astype(np.float32), SR, subtype="FLOAT")
    sf.write(rp, rest.astype(np.float32), SR, subtype="FLOAT")
    return {"mix": os.path.join(d, "mixture.wav"), "t": tg, "r": rest, "tp": tp, "rp": rp, "m": mix}


# ---------------------------------------------------------------- the app's mask, modeled (for the search only)
N, HOP = 2048, 512
WIN = np.sqrt(0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N))


def stft2(x):
    n = len(x)
    frames = (n + N) // HOP
    pad = np.zeros((frames * HOP + N, 2))
    pad[N // 2: N // 2 + n] = x
    idx = np.arange(N)[None, :] + HOP * np.arange(frames)[:, None]
    L = np.fft.rfft(pad[idx, 0] * WIN, axis=1)
    R = np.fft.rfft(pad[idx, 1] * WIN, axis=1)
    return L, R


def pan_of(L, R):
    pl, pr = np.abs(L) ** 2, np.abs(R) ** 2
    # 3 frames x 3 bins, as the filter measures it
    def sm(a):
        a = a.copy()
        a[1:-1] = a[:-2] + a[1:-1] + a[2:]
        b = a.copy()
        b[:, 1:-1] = a[:, :-2] + a[:, 1:-1] + a[:, 2:]
        return b
    al, ar = np.sqrt(sm(pl)), np.sqrt(sm(pr))
    return np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-20), 0.0)


def band_w(f, lo, hi, outside=0.0):
    # round 14 i2: outside = 1 (a box narrowed by at least PAN_EDGE in stereo) puts the soft edges wholly outside the band,
    # 0 (the whole stereo width) centers them, as IsolateFilter does
    l = np.log2(np.maximum(f, 1e-3))
    o = (0.5 + 0.5 * outside) * EDGE_OCT
    a = np.clip((l - (np.log2(lo) - o)) / EDGE_OCT, 0, 1)
    b = np.clip(((np.log2(hi) + o) - l) / EDGE_OCT, 0, 1)
    return 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))


def pan_w(p, lo, hi):
    a = np.ones_like(p) if lo <= -1 else np.clip((p - (lo - PAN_EDGE)) / PAN_EDGE, 0, 1)
    b = np.ones_like(p) if hi >= 1 else np.clip(((hi + PAN_EDGE) - p) / PAN_EDGE, 0, 1)
    return 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))


class MaskModel:
    """Energy of target / rest through a box, from per (STFT bin, quantized mix stereo position) energy tables."""
    PQ = 101

    def __init__(self, mix, tg, rest):
        ML, MR = stft2(mix)
        TL, TR = stft2(tg)
        RL, RR = stft2(rest)
        cut = slice(SKIP // HOP, -(SKIP // HOP) if len(mix) > 3 * SKIP else None)
        p = pan_of(ML, MR)[cut]
        et = (np.abs(TL) ** 2 + np.abs(TR) ** 2)[cut]
        er = (np.abs(RL) ** 2 + np.abs(RR) ** 2)[cut]
        # the cross term matters (target and rest overlap per bin): out = w X, so energies are linear in w^2 per bin
        q = np.clip(np.round((p + 1) / 2 * (self.PQ - 1)).astype(int), 0, self.PQ - 1)
        bins = et.shape[1]
        self.Ht = np.zeros((bins, self.PQ))
        self.Hr = np.zeros((bins, self.PQ))
        for k in range(self.PQ):
            m = q == k
            self.Ht[:, k] = (et * m).sum(axis=0)
            self.Hr[:, k] = (er * m).sum(axis=0)
        self.f = np.arange(bins) * SR / N
        self.pq = np.linspace(-1, 1, self.PQ)
        self.Et, self.Er = self.Ht.sum(), self.Hr.sum()
        self.g = 10 ** (REST_DB / 20)

    def score(self, lo, hi, plo, phi):
        w = band_w(self.f, lo, hi, min(1.0, max(0.0, max(plo + 1, 1 - phi) / PAN_EDGE)))[:, None] * pan_w(self.pq, plo, phi)[None, :]
        gain = (self.g + (1 - self.g) * w) ** 2
        et, er = (self.Ht * gain).sum(), (self.Hr * gain).sum()
        return db(et / er) - db(self.Et / self.Er), db(et / self.Et)

    def search(self):
        edges = 30.0 * 2 ** (np.arange(0, 41) / 4.0)          # 30 Hz .. 30 kHz in quarter octaves
        edges = edges[edges <= 18000]
        pans = [(-1.0, 1.0)] + [(round(a, 2), round(b, 2)) for a in np.arange(-1, 1.01, 0.2) for b in np.arange(-1, 1.01, 0.2) if b - a >= 0.2 - 1e-9]
        G = {}
        for pr in pans:
            pw = pan_w(self.pq, *pr) if pr != (-1.0, 1.0) else np.ones(self.PQ)
            G[pr] = pw
        res = []
        F = self.f
        g = self.g
        # (g + (1-g) b p)^2 = g^2 + 2g(1-g) b p + (1-g)^2 b^2 p^2: separable in the band b(f) and the stereo weight p(pan)
        pre = {pr: (self.Ht @ pw, self.Ht @ pw ** 2, self.Hr @ pw, self.Hr @ pw ** 2) for pr, pw in G.items()}
        for i, lo in enumerate(edges):
            for hi in edges[i + 1:]:
                bws = {0.0: band_w(F, lo, hi, 0.0), 1.0: band_w(F, lo, hi, 1.0)}
                for pr, (t1, t2, r1, r2) in pre.items():
                    bw = bws[0.0 if pr == (-1.0, 1.0) else 1.0]
                    bw2 = bw * bw
                    et = g * g * self.Et + 2 * g * (1 - g) * (bw @ t1) + (1 - g) ** 2 * (bw2 @ t2)
                    if db(et / self.Et) < KEEP_FLOOR_DB:
                        continue
                    er = g * g * self.Er + 2 * g * (1 - g) * (bw @ r1) + (1 - g) ** 2 * (bw2 @ r2)
                    res.append((db(et / er) - db(self.Et / self.Er), db(et / self.Et), float(lo), float(hi), pr[0], pr[1]))
        res.sort(key=lambda r: -r[0])
        return res


def skilled_box(tg, fband=0.8, fpan=0.9):
    """the region the true target shows: fband of its energy across (narrowest band), fpan of that band's energy down"""
    TL, TR = stft2(tg)
    et = np.abs(TL) ** 2 + np.abs(TR) ** 2
    p = pan_of(TL, TR)
    f = np.arange(et.shape[1]) * SR / N
    cols = 240
    ci = np.clip((np.log(np.maximum(f, 1e-3) / MIN_HZ) / np.log(MAX_HZ / MIN_HZ) * cols).astype(int), -1, cols)
    colE = np.zeros(cols)
    for c in range(cols):
        colE[c] = et[:, ci == c].sum()
    tot = colE.sum()
    best = None
    cs = np.concatenate([[0], np.cumsum(colE)])
    for a in range(cols):
        # smallest b with cs[b] - cs[a] >= 0.8 tot
        need = cs[a] + fband * tot
        b = np.searchsorted(cs, need)
        if b > cols:
            break
        if best is None or b - a < best[1] - best[0]:
            best = (a, b)
    a, b = best
    lo = MIN_HZ * (MAX_HZ / MIN_HZ) ** (a / cols)
    hi = MIN_HZ * (MAX_HZ / MIN_HZ) ** (b / cols)
    inb = (f >= lo) & (f <= hi)
    rows = 40
    rq = np.clip(((p[:, inb] + 1) / 2 * rows).astype(int), 0, rows - 1)
    rowE = np.bincount(rq.ravel(), weights=et[:, inb].ravel(), minlength=rows)
    rs = np.concatenate([[0], np.cumsum(rowE)])
    tot2 = rs[-1]
    bestp = (0, rows)
    for i in range(rows):
        j = np.searchsorted(rs, rs[i] + fpan * tot2)
        if j > rows:
            break
        if j - i < bestp[1] - bestp[0]:
            bestp = (i, j)
    plo, phi = bestp[0] / rows * 2 - 1, bestp[1] / rows * 2 - 1
    if plo <= -0.95 and phi >= 0.95:
        plo, phi = -1.0, 1.0
    return lo, hi, round(plo, 3), round(phi, 3)


def heard_box(tg, rest, fband=0.8, fpan=0.9, floor_db=0.0):
    """where the target is heard clearly: the cells (quarter-tone x 0.05 stereo) in which the true target is at least as loud as
    everything else (floor_db), weighted by the target; the narrowest band holding fband of that energy, the narrowest stereo range
    holding fpan of it inside the band. Falls back to skilled_box when the target is nowhere that loud."""
    TL, TR = stft2(tg)
    RL, RR = stft2(rest)
    et = np.abs(TL) ** 2 + np.abs(TR) ** 2
    er = np.abs(RL) ** 2 + np.abs(RR) ** 2
    ML, MR = TL + RL, TR + RR
    p = pan_of(ML, MR)
    f = np.arange(et.shape[1]) * SR / N
    cols, rows = 240, 40
    ci = np.clip((np.log(np.maximum(f, 1e-3) / MIN_HZ) / np.log(MAX_HZ / MIN_HZ) * cols).astype(int), 0, cols - 1)
    ri = np.clip(((p + 1) / 2 * rows).astype(int), 0, rows - 1)
    cell = ci[None, :] * rows + ri
    valid = np.broadcast_to((f >= MIN_HZ) & (f <= MAX_HZ), et.shape)
    T = np.bincount(cell[valid], weights=et[valid], minlength=cols * rows).reshape(cols, rows)
    R = np.bincount(cell[valid], weights=er[valid], minlength=cols * rows).reshape(cols, rows)
    dom = T >= R * 10 ** (floor_db / 10)
    W = np.where(dom, T, 0.0)
    if W.sum() < 0.02 * T.sum():
        return skilled_box(tg, fband, fpan)
    colE = W.sum(axis=1)
    cs = np.concatenate([[0], np.cumsum(colE)])
    tot = cs[-1]
    best = None
    for a in range(cols):
        b = np.searchsorted(cs, cs[a] + fband * tot)
        if b > cols:
            break
        if best is None or b - a < best[1] - best[0]:
            best = (a, b)
    a, b = best
    lo = MIN_HZ * (MAX_HZ / MIN_HZ) ** (a / cols)
    hi = MIN_HZ * (MAX_HZ / MIN_HZ) ** (max(b, a + 1) / cols)
    rowE = W[a:b].sum(axis=0)
    rs = np.concatenate([[0], np.cumsum(rowE)])
    bestp = (0, rows)
    for i in range(rows):
        j = np.searchsorted(rs, rs[i] + fpan * rs[-1])
        if j > rows:
            break
        if j - i < bestp[1] - bestp[0]:
            bestp = (i, j)
    plo, phi = bestp[0] / rows * 2 - 1, max(bestp[1], bestp[0] + 1) / rows * 2 - 1
    if plo <= -0.95 and phi >= 0.95:
        plo, phi = -1.0, 1.0
    return lo, hi, round(plo, 3), round(phi, 3)


# ---------------------------------------------------------------- the app
class App:
    def __init__(self, exe, cache):
        self.exe = os.path.abspath(exe)
        self.env = dict(os.environ, RIFFRIDER_CACHE=cache, RIFFRIDER_DEPS=r"C:\dev\deps\riffrider")
        self.env.pop("RIFFRIDER_MODEL_DIR", None)
        self.tmp = tempfile.mkdtemp(prefix="focus_")

    def run(self, args, timeout=900):
        ini = os.path.join(self.tmp, uuid.uuid4().hex + ".ini")
        log = os.path.join(self.tmp, uuid.uuid4().hex + ".log")
        a = list(args) + ["--settings", ini, "--log", log, "--exit-after", "0.1"]
        si = subprocess.STARTUPINFO()
        si.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        si.wShowWindow = 4
        p = subprocess.run([self.exe] + a, startupinfo=si, capture_output=True, text=True, env=self.env, timeout=timeout, cwd=self.tmp)
        out = open(log, encoding="utf-8", errors="replace").read() if os.path.exists(log) else p.stderr
        for f in (ini, log):
            if os.path.exists(f):
                os.remove(f)
        if p.returncode != 0:
            raise RuntimeError("riffrider %s -> %d\n%s" % (" ".join(args), p.returncode, out[-3000:]))
        return out


def spec_of(lo, hi, plo, phi, part=None):
    s = "f=%.3f-%.3f" % (lo, hi)
    if not (plo <= -1 and phi >= 1):
        s += ",pan=%.3f..%.3f" % (plo, phi)
    if part:
        s += ",part=" + part
    return s


def measure(app, T, specs, work, extra=()):
    """specs: list of spec strings -> list of (gain, kept) through the app's own mask"""
    lines, outs = [], []
    for i, s in enumerate(specs):
        ot, orr = os.path.join(work, "ot%d.wav" % i), os.path.join(work, "or%d.wav" % i)
        lines.append("%s | %s=%s ; %s=%s" % (s, T["tp"], ot, T["rp"], orr))
        outs.append((ot, orr))
    bf = os.path.join(work, "batch.txt")
    open(bf, "w", encoding="utf-8").write("\n".join(lines) + "\n")
    app.run(["--load", T["mix"], "--isolate-batch", bf] + list(extra))
    Et, Er = energy(T["t"]), energy(T["r"])
    res = []
    for ot, orr in outs:
        yt, yr = read(ot), read(orr)
        et, er = energy(yt), energy(yr)
        res.append((db(et / er) - db(Et / Er), db(et / Et)))
        os.remove(ot)
        os.remove(orr)
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--cache", default=None, help="private cache for runs without stems (default: an empty one under --work)")
    ap.add_argument("--stems-cache", default=None, help="private cache holding the app's own stems of these mixtures (V2)")
    ap.add_argument("--only", default=None)
    ap.add_argument("--parts-only", action="store_true", help="V2 only: every available part over the whole range, its gain / kept and "
                    "the correlation of what plays with the app's own stem of that part")
    ap.add_argument("--heard", action="store_true", help="the skilled box from where the target is at least as loud as the rest (heard_box)")
    ap.add_argument("--fracs", default="0.8/0.9", help="the skilled box's energy shares, band/stereo, comma-separated (the first is the reported one)")
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    cache = a.cache or os.path.join(a.work, "cache-empty")
    os.makedirs(cache, exist_ok=True)
    app = App(a.exe, cache)
    sapp = App(a.exe, a.stems_cache) if a.stems_cache else None
    targets = guitar_targets() + musdb_pick()
    if a.only:
        targets = [t for t in targets if a.only.lower() in t["name"].lower()]
    out = []
    if a.parts_only:
        import hashlib
        for t in targets:
            T = load_target(t, a.work)
            h = hashlib.sha256(open(T["mix"], "rb").read()).hexdigest()
            sd = os.path.join(a.stems_cache, "stems", h, "bs_roformer_sw")
            row = dict(t)
            row["parts"] = {}
            for part in ("guitar", "bass", "drums", "vocals", "piano", "other"):
                stemp = os.path.join(sd, part + ".wav")
                if not os.path.exists(stemp):
                    continue
                spec = spec_of(MIN_HZ, MAX_HZ, -1, 1, part)
                try:
                    g, k = measure(sapp, T, [spec], a.work, extra=["--stems-wait"])[0]
                except RuntimeError:
                    row["parts"][part] = None
                    continue
                # what plays (the mixture through the part, Rest -40 dB) against the app's own stem of that part
                y = os.path.join(a.work, "play.wav")
                sapp.run(["--load", T["mix"], "--stems-wait", "--isolate", spec, "--isolate-apply", "%s=%s" % (T["mix"], y)])
                Y, S = read(y)[SKIP:-SKIP], read(stemp)[SKIP:-SKIP]
                n = min(len(Y), len(S))
                corr = float((Y[:n] * S[:n]).sum() / np.sqrt((Y[:n] ** 2).sum() * (S[:n] ** 2).sum() + 1e-30))
                os.remove(y)
                row["parts"][part] = {"gainDb": g, "keptDb": k, "corrWithStem": corr, "stemDbfs": db(energy(read(stemp)) / max(1, len(read(stemp)) * 2))}
            out.append(row)
            own = {"guitar": "guitar", "bass": "bass", "vocals": "vocals", "hihat": "drums", "keys": "other"}[t["kind"]]
            pr = row["parts"].get(own)
            print("%-40s %-6s own part %s: %s; correlations %s" % (t["name"][:40], t["kind"], own,
                  "%.2f / %.2f" % (pr["gainDb"], pr["keptDb"]) if pr else "-", {k: round(v["corrWithStem"], 4) for k, v in row["parts"].items() if v}), flush=True)
            json.dump(out, open(a.out, "w"), indent=1)
        return
    for t in targets:
        T = load_target(t, a.work)
        model = MaskModel(T["m"], T["t"], T["r"])
        fr = [tuple(map(float, x.split("/"))) for x in a.fracs.split(",")]
        sks = [(heard_box(T["t"], T["r"], x[0], x[1]) if a.heard else skilled_box(T["t"], *x)) for x in fr]
        cands = model.search()[:3]
        specs = [spec_of(c[2], c[3], c[4], c[5]) for c in cands] + [spec_of(*sk) for sk in sks]
        meas_all = measure(app, T, specs, a.work)
        nc = len(cands)
        oracle = max(range(nc), key=lambda i: meas_all[i][0] if meas_all[i][1] >= KEEP_FLOOR_DB else -99) + 1
        meas = [meas_all[nc]] + meas_all[:nc]
        sk = sks[0]
        variants = [{"frac": fr[i], "box": sks[i], "gainDb": meas_all[nc + i][0], "keptDb": meas_all[nc + i][1]} for i in range(len(fr))]
        row = dict(t)
        row.update({
            "skilledBox": {"lowHz": sk[0], "highHz": sk[1], "panLo": sk[2], "panHi": sk[3]},
            "skilled": {"gainDb": meas[0][0], "keptDb": meas[0][1], "modelGainDb": model.score(*sk)[0], "modelKeptDb": model.score(*sk)[1]},
            "oracleBox": {"lowHz": cands[oracle - 1][2], "highHz": cands[oracle - 1][3], "panLo": cands[oracle - 1][4], "panHi": cands[oracle - 1][5]},
            "oracle": {"gainDb": meas[oracle][0], "keptDb": meas[oracle][1], "modelGainDb": cands[oracle - 1][0]},
        })
        row["variants"] = variants
        row["ratio"] = row["skilled"]["gainDb"] / row["oracle"]["gainDb"] if row["oracle"]["gainDb"] > 0 else None
        row["pass70"] = bool(row["ratio"] is not None and row["ratio"] >= 0.7 and row["skilled"]["keptDb"] >= KEEP_FLOOR_DB)
        if sapp:
            parts = {}
            for part in ("guitar", "bass", "drums", "vocals", "piano", "other"):
                try:
                    parts[part] = measure(sapp, T, [spec_of(MIN_HZ, MAX_HZ, -1, 1, part)], a.work, extra=["--stems-wait"])[0]
                except RuntimeError as e:
                    parts[part] = None
            row["parts"] = {k: (None if v is None else {"gainDb": v[0], "keptDb": v[1]}) for k, v in parts.items()}
        out.append(row)
        print("%-48s %-6s skilled %6.2f dB kept %6.2f | oracle %6.2f kept %6.2f | ratio %s %s" % (
            t["name"][:48], t["kind"], row["skilled"]["gainDb"], row["skilled"]["keptDb"], row["oracle"]["gainDb"], row["oracle"]["keptDb"],
            "%.2f" % row["ratio"] if row["ratio"] is not None else "-", "PASS" if row["pass70"] else "fail"), flush=True)
        json.dump(out, open(a.out, "w"), indent=1)
    n = sum(r["pass70"] for r in out)
    print("tuned box at >= 70 %% of the oracle's gain with kept >= %g dB: %d of %d" % (KEEP_FLOOR_DB, n, len(out)))
    for f in ("t.wav", "r.wav", "batch.txt"):
        p = os.path.join(a.work, f)
        if os.path.exists(p):
            os.remove(p)


if __name__ == "__main__":
    main()
