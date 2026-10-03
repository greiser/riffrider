"""Loop seam analysis for RiffMaster's loop piece.

Measures, on a rendered loop (N passes of [A, B) starting at A):
  * loop-length accuracy: where each pass really starts (cross-correlation
    against the source region) and the length of every pass, in samples;
  * bit-exactness: outside the first `--skip` samples of each pass, is every
    sample identical to the source region?
  * clicks at the seams. A click is energy the loop ADDS that the song itself
    does not have, so each seam is compared with the natural (unlooped) song
    around A and around B:
      - hf_excess_dB: 8 kHz+ energy in a 1.5 ms window centered on the seam,
        relative to the louder of the same windows centered on A and on B in the
        source. A splice discontinuity is broadband and shows up here. A seam
        is flagged as a CLICK when hf_excess_dB > 3 dB.
      - step_LSB / step_ratio: the sample jump across the seam, relative to
        the largest sample-to-sample jump the song itself makes within 20 ms
        of A and of B. A seam is also a CLICK when step_ratio > 1.5 (a
        discontinuity bigger than anything the music does there, even if a
        drum attack masks its high-frequency energy).
      - lpc_dB: LPC prediction-residual peak around the seam (classic
        declicker detector), relative to the residual before it.
    The same detectors run at 150 random non-seam positions ("controls").

Subcommands
  reference  build the ideal loop with ffmpeg: sample-exact atrim of [A, B)
             concatenated N times (aloop) - what a naive perfect player does
  analyze    metrics for one render
  compare    analyze ours + reference, print a table, write JSON + PNG

Usage (shared venv: C:\\dev\\deps\\riffmaster\\venv\\Scripts\\python.exe):
  loop_seams.py reference --src song.wav --a 1590222 --b 1782658 --passes 8 --out ref.wav
  loop_seams.py compare --ours ours.wav --ref ref.wav --src song.wav --a A --b B --out-dir dir
"""
import argparse
import json
import os
import subprocess
import sys

import numpy as np
import soundfile as sf
from scipy.linalg import solve_toeplitz
from scipy.signal import butter, sosfiltfilt

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import minipng as mp  # noqa: E402

WIN = 400          # seam window (samples either side) - covers an 8 ms crossfade
LPC_ORDER = 24


def load_i16(path):
    x, sr = sf.read(path, dtype="int16", always_2d=True)
    return x.astype(np.float64) / 32768.0, sr


def make_reference(src, a, b, passes, out):
    L = b - a
    af = f"atrim=start_sample={a}:end_sample={b},asetpts=PTS-STARTPTS,aloop=loop={passes - 1}:size={L}"
    cmd = ["ffmpeg", "-y", "-v", "error", "-i", src, "-af", af, "-ac", "2", "-ar", "44100", "-c:a", "pcm_s16le", out]
    subprocess.run(cmd, check=True)
    return cmd


def lpc_score(y, s):
    """Peak LPC residual in [s-16, s+WIN] relative to residual RMS before s (dB), max over channels."""
    best = -1e9
    for ch in range(y.shape[1]):
        x = y[:, ch]
        lo = s - WIN - 3000
        if lo < LPC_ORDER or s + WIN + 16 >= len(x):
            return None
        fit = x[lo:s - WIN - 100]
        r = np.correlate(fit, fit, "full")[len(fit) - 1:len(fit) + LPC_ORDER]
        if r[0] <= 1e-12:
            continue
        r[0] *= 1.0 + 1e-9
        a = solve_toeplitz(r[:LPC_ORDER], r[1:LPC_ORDER + 1])
        seg = x[lo:s + WIN + 16]
        pred = np.zeros_like(seg)
        for k in range(1, LPC_ORDER + 1):
            pred[LPC_ORDER:] += a[k - 1] * seg[LPC_ORDER - k:len(seg) - k]
        res = (seg - pred)[LPC_ORDER:]
        off = lo + LPC_ORDER
        base = res[(s - WIN - 2800) - off:(s - WIN - 100) - off]
        sig = np.sqrt(np.mean(base ** 2)) + 1e-12
        peak = np.max(np.abs(res[(s - WIN) - off:(s + WIN) - off]))
        best = max(best, 20 * np.log10(peak / sig))
    return best


def hf_score(y, s):
    """8 kHz+ energy of [s-32, s+WIN] vs median of equal windows around it (dB)."""
    n = WIN + 32
    if s - 4410 < 0 or s + 4410 + n >= len(y):
        return None
    seg, i = local_hp(y, s, 4410 + n + 64)
    e = seg[:, 0] ** 2 + seg[:, 1] ** 2
    c = np.sum(e[i - 32:i - 32 + n])
    refs = [np.sum(e[p:p + n]) for p in list(range(i - 4410, i - 500, n)) + list(range(i + 900, i + 4410, n))]
    return 10 * np.log10((c + 1e-15) / (np.median(refs) + 1e-15))


def step_lsb(y, s):
    return float(np.max(np.abs(y[s] - y[s - 1])) * 32768)


_SOS = butter(4, 8000, "hp", fs=44100, output="sos")


def local_hp(y, c, r=4096):
    """8 kHz high-pass of y[c-r : c+r] (zero-phase); returns (segment, center index)."""
    lo, hi = max(0, c - r), min(len(y), c + r)
    return sosfiltfilt(_SOS, y[lo:hi], axis=0), c - lo


def hf_energy(y, c, h=32):
    seg, i = local_hp(y, c)
    return float(np.sum(seg[i - h:i + h] ** 2)) + 1e-15


def hf_excess(y, s, src, naturals):
    """8k+ energy at the seam vs the louder natural window in the source (dB)."""
    return 10 * np.log10(hf_energy(y, s) / max(hf_energy(src, n) for n in naturals))


def quantize(src_region, model):
    if model == "copy":
        return np.rint(src_region * 32768)
    # app: miniaudio decodes s16 -> f32 as s/32768, the WAV writer stores
    # lrint(v * 32767.0f) in float32 arithmetic.
    return np.rint(src_region.astype(np.float32) * np.float32(32767.0)).astype(np.float64)


def writer_model(y, src_region):
    """The app's 16-bit writer stores lrint(x * 32767); ffmpeg copies samples.
    Pick whichever quantization of the source matches the render."""
    yi = np.rint(y * 32768)
    miss = {m: int(np.count_nonzero(yi != quantize(src_region, m))) for m in ("copy", "app")}
    return min(miss, key=miss.get)


def natural_step(src, c, r=882):
    d = np.abs(np.diff(src[c - r:c + r], axis=0)).max()
    return float(d * 32768)


def locate_passes(y, src, a, L, passes, skip):
    """Start offset (samples) of each pass found by cross-correlation with the source region."""
    n = min(16384, L - skip - 64)
    D = 2000
    ref = src[a + skip - D:a + skip + n + D, 0]
    offs = []
    for k in range(passes):
        p = k * L + skip
        if p + n > len(y):
            break
        seg = y[p:p + n, 0]
        # correlation of seg against ref at lags -D..D
        c = np.correlate(ref, seg, "valid")
        lag = int(np.argmax(c)) - D
        offs.append(-lag)      # pass k starts at k*L + (-lag)... sign: positive = late
    return offs


def analyze(path, src_path, a, b, label, skip=512, seed=1):
    y, sr = load_i16(path)
    src, _ = load_i16(src_path)
    L = b - a
    passes = len(y) // L
    seams = [k * L for k in range(1, passes + 1) if k * L + 4500 < len(y)]
    nat_step = max(natural_step(src, a), natural_step(src, b), 1.0)

    # --- loop length / position accuracy ---
    offs = locate_passes(y, src, a, L, passes, skip)
    lengths = [L + offs[k + 1] - offs[k] for k in range(len(offs) - 1)]
    exact = []
    wname = writer_model(y[skip:L - skip], src[a + skip:b - skip])
    for k in range(passes):
        seg = y[k * L + skip:(k + 1) * L - skip]
        ref = src[a + skip:a + skip + len(seg)]
        d = np.abs(np.rint(seg * 32768) - quantize(ref, wname))
        exact.append({"pass": k + 1, "maxDiffLSB": float(d.max()), "differing": int(np.count_nonzero(d > 0.5))})

    # --- seams ---
    seam_rows = []
    for k, s in enumerate(seams, start=1):
        st = step_lsb(y, s)
        seam_rows.append({"seam": k, "frame": s, "hf_excess_dB": hf_excess(y, s, src, (a, b)),
                          "step_LSB": st, "step_ratio": st / nat_step,
                          "lpc_dB": lpc_score(y, s), "hf_dB": hf_score(y, s)})

    # --- controls: random non-seam positions of the same file ---
    rng = np.random.default_rng(seed)
    ctrl = []
    tries = 0
    while len(ctrl) < 150 and tries < 5000:
        tries += 1
        p = int(rng.integers(5000, len(y) - 5000))
        if min(abs(p - s) for s in seams + [0]) < 5000:
            continue
        l, h = lpc_score(y, p), hf_score(y, p)
        o = p % L                       # same musical position in the source
        if l is not None and h is not None and 5000 < o < L - 5000:
            ex = 10 * np.log10(hf_energy(y, p) / hf_energy(src, a + o))
            ctrl.append((l, h, step_lsb(y, p), ex))
    ctrl = np.array(ctrl)
    thr = float(np.percentile(ctrl[:, 0], 99))
    hthr = float(np.percentile(ctrl[:, 1], 99))
    for r in seam_rows:
        r["click"] = bool(r["hf_excess_dB"] > 3.0 or r["step_ratio"] > 1.5)
    lp = [r["lpc_dB"] for r in seam_rows if r["lpc_dB"] is not None]
    hf = [r["hf_dB"] for r in seam_rows if r["hf_dB"] is not None]
    return {
        "label": label, "file": os.path.abspath(path), "frames": len(y), "loopA": a, "loopB": b, "loopFrames": L,
        "passesRendered": passes, "passStartOffsets": offs, "passLengths": lengths,
        "passLengthMaxErr": int(max((abs(x - L) for x in lengths), default=0)),
        "bitExactAfterSkip": all(e["differing"] == 0 for e in exact), "skip": skip, "sampleModel": wname, "exact": exact,
        "seams": seam_rows,
        "clicks": int(sum(r["click"] for r in seam_rows)),
        "seamLpcMean_dB": float(np.mean(lp)) if lp else None, "seamLpcMax_dB": float(np.max(lp)) if lp else None,
        "seamHfMean_dB": float(np.mean(hf)) if hf else None, "seamHfMax_dB": float(np.max(hf)) if hf else None,
        "seamStepMax_LSB": float(max(r["step_LSB"] for r in seam_rows)) if seam_rows else None,
        "seamStepRatioMax": float(max(r["step_ratio"] for r in seam_rows)) if seam_rows else None,
        "seamHfExcessMean_dB": float(np.mean([r["hf_excess_dB"] for r in seam_rows])) if seam_rows else None,
        "seamHfExcessMax_dB": float(max(r["hf_excess_dB"] for r in seam_rows)) if seam_rows else None,
        "naturalMaxStepNearAorB_LSB": nat_step,
        "control": {"n": int(len(ctrl)), "lpc_p50": float(np.percentile(ctrl[:, 0], 50)), "lpc_p99": thr,
                    "lpc_max": float(ctrl[:, 0].max()), "hf_p50": float(np.percentile(ctrl[:, 1], 50)), "hf_p99": hthr,
                    "step_p50_LSB": float(np.percentile(ctrl[:, 2], 50)), "step_p99_LSB": float(np.percentile(ctrl[:, 2], 99)),
                    "hfExcess_p99_dB": float(np.percentile(ctrl[:, 3], 99)), "hfExcess_max_dB": float(ctrl[:, 3].max())},
    }


def plot(ours, ref, out_png, zoom=260):
    yo, _ = load_i16(ours["file"])
    yr, _ = load_i16(ref["file"])
    W, H = 1400, 900
    img = mp.canvas(W, H)
    s = ours["seams"][0]["frame"]
    panels = [(yr, ref["label"] + " - seam 1 (ffmpeg sample-exact concat)", (255, 110, 110), 60),
              (yo, ours["label"] + " - seam 1 (RiffMaster render)", (90, 200, 250), 350)]
    for y, title, col, top in panels:
        mp.text(img, 20, top - 36, title, scale=2)
        ph = 230
        mp.hline(img, top + ph // 2, 20, W - 20, (60, 66, 78))
        seg = y[s - zoom:s + zoom]
        peak = max(1e-3, np.abs(seg).max())
        for ch, c in ((0, col), (1, tuple(int(v * 0.55) for v in col))):
            xs = 20 + np.arange(len(seg)) * (W - 40) / len(seg)
            ys = top + ph // 2 - seg[:, ch] / peak * (ph // 2 - 6)
            mp.polyline(img, xs, ys, c)
        sx = 20 + zoom * (W - 40) // (2 * zoom)
        for yy in range(top, top + ph, 6):
            mp.vline(img, sx, yy, yy + 3, (255, 200, 60))
        mp.text(img, sx + 6, top + 4, "SEAM", col=(255, 200, 60), scale=2)
        mp.text(img, 20, top + ph + 6, f"-{zoom / 44.1:.1f} MS", scale=1)
        mp.text(img, W - 90, top + ph + 6, f"+{zoom / 44.1:.1f} MS", scale=1)
    # per-seam LPC scores
    top = 640
    mp.text(img, 20, top - 36, "8 KHZ+ ENERGY ADDED AT EACH SEAM VS THE SONG ITSELF (DB). DASHED = 3 DB CLICK THRESHOLD", scale=2)
    ph = 200
    vals = [(r["hf_excess_dB"], o["hf_excess_dB"]) for r, o in zip(ref["seams"], ours["seams"])]
    vmax = max(20.0, max(max(v) for v in vals) + 3)
    vmin = min(-10.0, min(min(v) for v in vals) - 1)
    bw = (W - 40) // max(1, len(vals))
    def ypos(v):
        return top + int((vmax - v) / (vmax - vmin) * ph)
    base = ypos(0)
    mp.hline(img, base, 20, W - 20, (120, 120, 120))
    for i, (vr, vo) in enumerate(vals):
        x0 = 20 + i * bw + 10
        for v, xa, xb, c in ((vr, x0, x0 + bw // 2 - 12, (255, 110, 110)), (vo, x0 + bw // 2 - 8, x0 + bw - 20, (90, 200, 250))):
            y0, y1 = sorted((base, ypos(v)))
            img[y0:y1 + 1, xa:xb] = c
            mp.text(img, xa, min(y0, base) - 12, f"{v:+.1f}", col=c, scale=1)
        mp.text(img, x0, top + ph + 8, f"S{i + 1}", scale=1)
    yy = ypos(3.0)
    for xx in range(20, W - 20, 10):
        mp.hline(img, yy, xx, xx + 5, (255, 200, 60))
    mp.text(img, 22, ypos(0) - 12, "0 DB", scale=1)
    mp.text(img, W - 420, top - 10, "RED = REFERENCE  BLUE = OURS", scale=2)
    mp.save_png(out_png, img)


def table(ours, ref):
    rows = [
        ("passes rendered", "passesRendered"), ("loop length (samples)", "loopFrames"),
        ("max pass-length error (samples)", "passLengthMaxErr"), ("sample-exact outside seam fades", "bitExactAfterSkip"),
        ("seams analyzed", None), ("seams flagged as clicks", "clicks"),
        ("seam 8k+ excess vs song mean/max (dB)", ("seamHfExcessMean_dB", "seamHfExcessMax_dB")),
        ("max sample step at seam (LSB)", "seamStepMax_LSB"),
        ("  song's own max step near A/B (LSB)", "naturalMaxStepNearAorB_LSB"),
        ("  seam step / song's max step", "seamStepRatioMax"),
        ("seam LPC residual mean / max (dB)", ("seamLpcMean_dB", "seamLpcMax_dB")),
        ("controls LPC p50 / p99 (dB)", None), ("controls 8k+ excess p99 (dB)", None),
    ]

    def cell(d, key, name):
        if name == "seams analyzed":
            return str(len(d["seams"]))
        if name.startswith("controls LPC"):
            return f"{d['control']['lpc_p50']:.1f} / {d['control']['lpc_p99']:.1f}"
        if name.startswith("controls 8k"):
            return f"{d['control']['hfExcess_p99_dB']:.1f}"
        if isinstance(key, tuple):
            return f"{d[key[0]]:.1f} / {d[key[1]]:.1f}"
        v = d[key]
        return f"{v:.1f}" if isinstance(v, float) else str(v)

    w = 40
    out = [f"{'metric':<{w}} {'reference (ffmpeg)':>20} {'RiffMaster':>14}", "-" * (w + 36)]
    for name, key in rows:
        out.append(f"{name:<{w}} {cell(ref, key, name):>20} {cell(ours, key, name):>14}")
    return "\n".join(out)


def countin(path, src_path, a, b, beat_frames, beats, every_pass=False):
    """Check a count-in render: clicks at k*beat, music from beats*beat exactly = source[A...]."""
    y, sr = load_i16(path)
    src, _ = load_i16(src_path)
    L = b - a
    ci = int(round(beats * beat_frames))
    m = np.abs(y[:ci, 0])
    onsets = []
    for k in range(beats):
        lo, hi = int(k * beat_frames) - 200, int(k * beat_frames) + 2000
        seg = m[max(0, lo):hi]
        idx = np.nonzero(seg > 0.02)[0]
        onsets.append(int(max(0, lo) + idx[0]) if len(idx) else None)
    peaks = [float(np.max(m[int(k * beat_frames):int(k * beat_frames) + 1500])) for k in range(beats)]
    silence_between = float(max(np.max(m[int(k * beat_frames) + 1800:int((k + 1) * beat_frames) - 10]) for k in range(beats)))
    # music after the count-in must be the source region (after the 2 ms fade-in)
    n = min(L - 1000, len(y) - ci) - 200
    wname = writer_model(y[ci + 200:ci + 200 + n], src[a + 200:a + 200 + n])
    d = np.abs(np.rint(y[ci + 200:ci + 200 + n] * 32768) - quantize(src[a + 200:a + 200 + n], wname))
    # then the loop wraps (no count-in on later passes unless every_pass)
    seam = ci + L
    res = {"file": os.path.abspath(path), "beatFrames": beat_frames, "beats": beats, "countInFrames": ci,
           "clickOnsets": onsets, "clickOnsetErrors": [None if o is None else o - int(k * beat_frames) for k, o in enumerate(onsets)],
           "clickPeaks": peaks, "accentFirst": bool(peaks[0] > max(peaks[1:]) if beats > 1 else True),
           "maxLevelBetweenClicks": silence_between, "musicStartsAtFrame": ci,
           "musicBitExactAfterFadeIn": bool(d.max() < 0.5), "musicMaxDiffLSB": float(d.max()),
           "firstSeamFrame": seam, "sampleModel": wname}
    if not every_pass and seam + 20000 < len(y):
        d2 = np.abs(np.rint(y[seam + 200:seam + 20000] * 32768) - quantize(src[a + 200:a + 20000], wname))
        res["secondPassBitExact"] = bool(d2.max() < 0.5)
    return res


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("reference")
    r.add_argument("--src", required=True); r.add_argument("--a", type=int, required=True)
    r.add_argument("--b", type=int, required=True); r.add_argument("--passes", type=int, required=True)
    r.add_argument("--out", required=True)
    an = sub.add_parser("analyze")
    an.add_argument("--wav", required=True); an.add_argument("--src", required=True)
    an.add_argument("--a", type=int, required=True); an.add_argument("--b", type=int, required=True)
    an.add_argument("--label", default="render"); an.add_argument("--json")
    c = sub.add_parser("compare")
    c.add_argument("--ours", required=True); c.add_argument("--ref", required=True); c.add_argument("--src", required=True)
    c.add_argument("--a", type=int, required=True); c.add_argument("--b", type=int, required=True)
    c.add_argument("--out-dir", required=True); c.add_argument("--name", default="loop")
    ci = sub.add_parser("countin")
    ci.add_argument("--wav", required=True); ci.add_argument("--src", required=True)
    ci.add_argument("--a", type=int, required=True); ci.add_argument("--b", type=int, required=True)
    ci.add_argument("--beat-frames", type=float, required=True); ci.add_argument("--beats", type=int, required=True)
    ci.add_argument("--json")
    args = ap.parse_args()

    if args.cmd == "countin":
        res = countin(args.wav, args.src, args.a, args.b, args.beat_frames, args.beats)
        s = json.dumps(res, indent=2)
        if args.json:
            open(args.json, "w").write(s)
        print(s)
    elif args.cmd == "reference":
        cmd = make_reference(args.src, args.a, args.b, args.passes, args.out)
        print("reference:", " ".join(cmd))
    elif args.cmd == "analyze":
        res = analyze(args.wav, args.src, args.a, args.b, args.label)
        s = json.dumps(res, indent=2)
        if args.json:
            open(args.json, "w").write(s)
        print(s)
    else:
        os.makedirs(args.out_dir, exist_ok=True)
        ours = analyze(args.ours, args.src, args.a, args.b, "RiffMaster")
        ref = analyze(args.ref, args.src, args.a, args.b, "Reference")
        t = table(ours, ref)
        print(t)
        with open(os.path.join(args.out_dir, f"{args.name}_seams.json"), "w") as f:
            json.dump({"ours": ours, "reference": ref}, f, indent=2)
        with open(os.path.join(args.out_dir, f"{args.name}_seams.txt"), "w") as f:
            f.write(t + "\n")
        plot(ours, ref, os.path.join(args.out_dir, f"{args.name}_seams.png"))
        print("per-seam 8k+ excess dB  ref :", [round(float(r["hf_excess_dB"]), 1) for r in ref["seams"]])
        print("per-seam 8k+ excess dB  ours:", [round(float(r["hf_excess_dB"]), 1) for r in ours["seams"]])
        print("pass start offsets ours:", ours["passStartOffsets"], " ref:", ref["passStartOffsets"])


if __name__ == "__main__":
    main()
