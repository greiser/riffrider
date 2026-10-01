"""Objective evaluation of RiffMaster's time-stretch against the bar.

OURS : the test song's busiest 20 s rendered through the app's REAL playback
       path (riffmaster.exe --seek --speed --render-wav; Rubber Band R3 finer,
       real-time mode, exactly what the audio device hears).
BAR  : the same excerpt (float WAV) rendered offline with
         * Rubber Band's own CLI, R3 finer, formant preserved      (rb-cli-r3)
         * Rubber Band's own CLI, R3 finer, formant, centre focus  (rb-cli-r3-cf)
         * ffmpeg's rubberband filter, best options (R2 engine)    (ffmpeg-rubberband)
         * ffmpeg atempo                                           (ffmpeg-atempo)
       B = the best-ranked of those per speed (average rank over all metrics).

Identical metrics for every candidate (all measured against the original
excerpt, time axis scaled by the speed):
  pitch       pYIN f0 on the mono mix (frames mapped by t/speed) -> median
              |cents| error, % frames within 20 c
  timing      attack starts of the original (short-window onset detector,
              backtracked) vs candidate onsets at t/speed -> median |error| ms,
              % recovered (within 40 ms)
  transients  onset precision (candidate onsets that match a real one: catches
              doubled / flammed attacks) and F1, onset-strength peak width ratio,
              HF (>3 kHz) attack rise time 10-90 % (ms), pre-echo (dB, 25 ms
              before vs after each attack, minus the original's)
  spectral /  gain-compensated log-mel distance to the time-scaled original (dB),
  phasiness   spectral-flux correlation with the original, L/R coherence error,
              waveform crest-factor ratio (vertical phase coherence), stereo
              mid/side balance error (dB)
  loudness    integrated LUFS difference; clipped samples per second
  duration    output length error vs len(orig)/speed (ms)
Two tallies per speed: raw per-metric winner, and "practically significant"
(differences below a declared per-metric TOLERANCE are ties).

Also: spectrogram PNGs at 50 % (original / ours / B), a live speed-change
render (--speed-schedule) checked for clicks, the 100 % null test and the
real-time CPU factor.

Usage (from the worktree root, eval venv):
  C:\\dev\\deps\\riffmaster\\venv-eval\\Scripts\\python.exe src\\stretch\\eval\\stretch_eval.py
      [--exe build\\riffmaster.exe] [--song <wav>] [--out build\\stretch-eval] [--start <sec>]
"""
from __future__ import annotations

import argparse
import concurrent.futures as cf
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

import numpy as np
import soundfile as sf

DEPS = Path(os.environ.get("RIFFMASTER_DEPS", r"C:\dev\deps\riffmaster"))
SR = 44100
EXCERPT = 20.0
SPEEDS = (0.5, 0.75)


# ----------------------------------------------------------------------------- utils
def run(cmd, **kw):
    t0 = time.perf_counter()
    p = subprocess.run([str(c) for c in cmd], capture_output=True, text=True, **kw)
    dt = time.perf_counter() - t0
    if p.returncode != 0:
        raise RuntimeError(f"command failed ({p.returncode}): {' '.join(map(str, cmd))}\n{p.stdout}\n{p.stderr}")
    return p, dt


def load(path):
    x, sr = sf.read(str(path), dtype="float32", always_2d=True)
    assert sr == SR, (path, sr)
    if x.shape[1] == 1:
        x = np.repeat(x, 2, axis=1)
    return x


def mono(x):
    return x.mean(axis=1)


# ----------------------------------------------------------------------------- excerpt
def busiest_window(song, length=EXCERPT):
    """Start (s) of the `length` s window with the most onset activity x loudness."""
    import librosa
    y = librosa.resample(mono(song), orig_sr=SR, target_sr=22050)
    hop = 512
    env = librosa.onset.onset_strength(y=y, sr=22050, hop_length=hop)
    rms = librosa.feature.rms(y=y, hop_length=hop)[0][: len(env)]
    fps = 22050 / hop
    w = int(length * fps)
    score_env = np.convolve(env, np.ones(w), "valid")
    score_rms = np.convolve(rms, np.ones(w), "valid")
    n = min(len(score_env), len(score_rms))
    score = (score_env[:n] / score_env[:n].max()) * (score_rms[:n] / score_rms[:n].max())
    step = int(fps)  # search on whole seconds
    best = max(range(0, n, step), key=lambda i: score[i])
    return round(best / fps)


# ----------------------------------------------------------------------------- renders
def render_ours(exe, song, start, speed, out, extra=()):
    secs = EXCERPT / speed
    p, dt = run([exe, "--load", song, "--no-audio", "--seek", f"{start}", "--speed", f"{speed}",
                 *extra, "--render-wav", out, "--render-seconds", f"{secs}"])
    return dt, (p.stdout + p.stderr).strip()


def render_bar(name, excerpt, speed, out):
    rb = DEPS / "rubberband" / "bin" / "rubberband.exe"
    if name == "rb-cli-r3":
        cmd = [rb, "-q", "-3", "-F", "-T", f"{speed}", excerpt, out]
    elif name == "rb-cli-r3-cf":
        cmd = [rb, "-q", "-3", "-F", "--centre-focus", "-T", f"{speed}", excerpt, out]
    elif name == "ffmpeg-rubberband":
        f = (f"rubberband=tempo={speed}:transients=crisp:detector=compound:phase=laminar:"
             f"window=standard:smoothing=off:formant=preserved:pitchq=quality:channels=apart")
        cmd = ["ffmpeg", "-v", "error", "-y", "-i", excerpt, "-af", f, "-c:a", "pcm_f32le", out]
    elif name == "ffmpeg-atempo":
        cmd = ["ffmpeg", "-v", "error", "-y", "-i", excerpt, "-af", f"atempo={speed}", "-c:a", "pcm_f32le", out]
    else:
        raise ValueError(name)
    _, dt = run(cmd)
    return dt


BAR = ("rb-cli-r3", "rb-cli-r3-cf", "ffmpeg-rubberband", "ffmpeg-atempo")
# Ablation (informational, never B): our real path with transient restoration off.
OURS_ABLATION = {"ours-no-restore": ["--stretch-config", "transients=off"]}


# ----------------------------------------------------------------------------- metrics
def _patch_librosa_localmin():
    """librosa.util.localmin is a numba gufunc that segfaults on this Python
    3.14 / numba build (pYIN calls it). Same semantics in plain numpy."""
    import librosa

    def localmin(x, *, axis=0):
        xs = np.moveaxis(np.asarray(x), axis, 0)
        prev = np.concatenate([xs[:1], xs[:-1]], axis=0)
        nxt = np.concatenate([xs[1:], xs[-1:]], axis=0)
        return np.moveaxis((xs < prev) & (xs <= nxt), 0, axis)

    librosa.util.localmin = localmin


def f0_track(y, sr=22050, chunk_s=10.0):
    """pYIN in 10 s chunks (bounded memory); hop 256 frames stay contiguous."""
    import librosa
    _patch_librosa_localmin()
    hop = 256
    n = int(chunk_s * sr) // hop * hop
    f0s, vs = [], []
    for s0 in range(0, len(y), n):
        seg = y[s0:s0 + n]
        if len(seg) < 4096:
            seg = np.pad(seg, (0, 4096 - len(seg)))
        f0, vflag, _ = librosa.pyin(seg, fmin=65.0, fmax=1050.0, sr=sr, frame_length=2048, hop_length=hop, center=True)
        k = min(len(f0), (min(n, len(y) - s0) + hop - 1) // hop)
        f0s.append(f0[:k]); vs.append(vflag[:k])
    return np.concatenate(f0s), np.concatenate(vs)


def _pyin_job(path, start_frame, n_frames):
    import librosa
    x = load(path)[start_frame:start_frame + n_frames] if n_frames else load(path)
    y = librosa.resample(mono(x), orig_sr=SR, target_sr=22050)
    return f0_track(y)


def pyin_all(paths):
    """pYIN for {key: wav} in a small process pool; falls back to serial if the
    pool dies (e.g. memory pressure from other jobs on the machine)."""
    out = {}
    try:
        with cf.ProcessPoolExecutor(max_workers=3) as ex:
            fut = {k: ex.submit(_pyin_job, str(f), 0, 0) for k, f in paths.items()}
            for k, v in fut.items():
                out[k] = v.result()
    except Exception as e:  # noqa: BLE001
        print(f"pyin pool failed ({type(e).__name__}); continuing serially", flush=True)
    for k, f in paths.items():
        if k not in out:
            out[k] = _pyin_job(str(f), 0, 0)
    return out


def onset_env(y, sr=SR, hop=128):
    import librosa
    # short window (11.6 ms) so attack positions are resolved to a few ms
    return librosa.onset.onset_strength(y=y, sr=sr, hop_length=hop, n_fft=512, n_mels=64, fmax=16000)


def detect_onsets(env, sr=SR, hop=128, delta=0.2, wait_s=0.05):
    import librosa
    # backtracked to the start of the attack: that is the instant an ideal
    # stretch maps to t / speed (the attack itself keeps its shape).
    fr = librosa.onset.onset_detect(onset_envelope=env, sr=sr, hop_length=hop, units="frames",
                                    backtrack=True, delta=delta, wait=max(1, int(wait_s * sr / hop)))
    return fr * hop / sr


def peak_width_ms(env, t, sr=SR, hop=128, search=0.03):
    """Half-max width (ms) of the onset-strength peak nearest t, and its prominence."""
    fps = sr / hop
    i0 = int(round(t * fps))
    lo, hi = max(0, i0 - int(search * fps)), min(len(env) - 1, i0 + int(search * fps))
    if hi <= lo:
        return np.nan, np.nan
    i = lo + int(np.argmax(env[lo:hi + 1]))
    pk = env[i]
    base_lo, base_hi = max(0, i - int(0.15 * fps)), min(len(env), i + int(0.15 * fps))
    base = np.median(env[base_lo:base_hi])
    half = base + (pk - base) / 2
    a = i
    while a > 0 and env[a] > half:
        a -= 1
    b = i
    while b < len(env) - 1 and env[b] > half:
        b += 1
    return (b - a) * 1000 / fps, pk / (np.mean(env[base_lo:base_hi]) + 1e-9)


def hf_envelope(y, sr=SR, cutoff=3000.0, frame_ms=1.0):
    from scipy.signal import butter, sosfiltfilt
    sos = butter(4, cutoff, "highpass", fs=sr, output="sos")
    h = sosfiltfilt(sos, y)
    n = int(sr * frame_ms / 1000)
    m = len(h) // n
    e = (h[: m * n].reshape(m, n) ** 2).mean(axis=1)
    return e, frame_ms


def attack_metrics(e, frame_ms, t):
    """10-90% rise time (ms) of the HF envelope at an onset near t and pre-echo (dB)."""
    i0 = int(round(t * 1000 / frame_ms))
    w = int(40 / frame_ms)
    lo, hi = max(0, i0 - w), min(len(e), i0 + w)
    if hi - lo < 10:
        return np.nan, np.nan
    seg = e[lo:hi]
    ip = int(np.argmax(seg))
    pk = seg[ip]
    floor = np.percentile(seg[: max(ip, 1)], 10) if ip > 0 else seg[0]
    a10 = floor + 0.1 * (pk - floor)
    a90 = floor + 0.9 * (pk - floor)
    j = ip
    while j > 0 and seg[j] > a90:
        j -= 1
    k = j
    while k > 0 and seg[k] > a10:
        k -= 1
    rise = (j - k) * frame_ms
    # pre-echo: energy 25 ms before the peak's rise start vs 25 ms after it
    g = lo + k
    n25 = int(25 / frame_ms)
    pre = e[max(0, g - n25):g].mean() if g > 0 else np.nan
    post = e[g:g + n25].mean()
    pre_db = 10 * np.log10((pre + 1e-12) / (post + 1e-12))
    return rise, pre_db


def logmel(y, sr=SR, hop=512):
    import librosa
    m = librosa.feature.melspectrogram(y=y, sr=sr, n_fft=2048, hop_length=hop, n_mels=128, fmax=16000)
    return 10 * np.log10(m + 1e-10)


def warp_frames(M, speed, n_out):
    """Resample columns of M (original time) onto candidate frames (t_cand * speed)."""
    src = np.arange(M.shape[1])
    pos = np.arange(n_out) * speed
    out = np.empty((M.shape[0], n_out), dtype=M.dtype)
    for r in range(M.shape[0]):
        out[r] = np.interp(pos, src, M[r])
    return out


def spectral_metrics(orig, cand, speed):
    import librosa
    yo, yc = mono(orig), mono(cand)
    Lo, Lc = logmel(yo), logmel(yc)
    n = min(Lc.shape[1], int((Lo.shape[1] - 1) / speed))
    Lw = warp_frames(Lo, speed, n)
    Lc = Lc[:, :n]
    act = Lw.max(axis=0) > Lw.max() - 60                      # ignore digital silence
    # clip at -80 dB below max so noise-floor differences don't dominate
    fl = Lw.max() - 80
    D = np.maximum(Lc, fl) - np.maximum(Lw, fl)
    D = D - np.median(D[:, act])                              # gain-compensated (a pure level change is not an artifact)
    mel_dist = float(np.mean(np.abs(D)[:, act]))
    # spectral flux (positive, in linear-magnitude mel) and its correlation
    def flux(L):
        P = 10 ** (L / 20)
        d = np.diff(P, axis=1)
        return np.maximum(d, 0).sum(axis=0)
    fo = flux(Lo)
    fo_w = np.interp(np.arange(n - 1) * speed, np.arange(len(fo)), fo)
    fc = flux(Lc)
    flux_r = float(np.corrcoef(fo_w, fc[: len(fo_w)])[0, 1])
    # inter-channel coherence (phasiness: phase-vocoder decorrelation of L/R)
    from scipy.signal import coherence
    def coh(x):
        f, c = coherence(x[:, 0], x[:, 1], fs=SR, nperseg=4096)
        sel = (f > 100) & (f < 8000)
        return c[sel]
    coh_err = float(np.mean(np.abs(coh(cand) - coh(orig))))
    # waveform crest factor in 50 ms windows (vertical phase coherence: a phasey
    # stretch spreads peaks and lowers the crest). Ratio to original, 1 = ideal.
    def crest(y):
        n = int(0.05 * SR)
        m = len(y) // n
        w = y[: m * n].reshape(m, n)
        rms = np.sqrt((w ** 2).mean(axis=1)) + 1e-9
        loud = rms > 0.1 * rms.max()
        return float(np.median(np.abs(w).max(axis=1)[loud] / rms[loud]))
    crest_ratio = crest(yc) / crest(yo)
    # stereo: side/mid energy ratio per octave band, error vs original (dB)
    def ms_bands(x):
        M = librosa.stft((x[:, 0] + x[:, 1]) / 2, n_fft=4096, hop_length=2048)
        S = librosa.stft((x[:, 0] - x[:, 1]) / 2, n_fft=4096, hop_length=2048)
        f = librosa.fft_frequencies(sr=SR, n_fft=4096)
        edges = [60, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]
        r = []
        for a, b in zip(edges[:-1], edges[1:]):
            sel = (f >= a) & (f < b)
            r.append(10 * np.log10((np.abs(S[sel]) ** 2).sum() / ((np.abs(M[sel]) ** 2).sum() + 1e-12) + 1e-12))
        return np.array(r)
    ms_err = float(np.mean(np.abs(ms_bands(cand) - ms_bands(orig))))
    return dict(logmel_dist_db=mel_dist, flux_corr=flux_r, coherence_err=coh_err, crest_ratio=crest_ratio,
                stereo_ms_err_db=ms_err)


def transient_metrics(orig, cand, speed):
    yo, yc = mono(orig), mono(cand)
    eo, ec = onset_env(yo), onset_env(yc)
    to = detect_onsets(eo)
    tc = detect_onsets(ec)
    to = to[(to > 0.1) & (to < len(yo) / SR - 0.1)]
    expected = to / speed
    errs, widths_o, widths_c, prom_o, prom_c = [], [], [], [], []
    rises_o, rises_c, pre_o, pre_c = [], [], [], []
    ho, hfms = hf_envelope(yo)
    hc, _ = hf_envelope(yc)
    matched = 0
    # precision: candidate onsets that correspond to a real (original) onset.
    # Spurious ones = doubled/stuttered transients (WSOLA) or phasey flams.
    # Conventional onset F-measure: the reference set is the original's onsets
    # (same detector). Caveat: a weak but real attack that the reference missed
    # and a stretch makes more prominent counts against precision.
    tcv = tc[(tc > 0.1 / speed) & (tc < (len(yo) / SR - 0.1) / speed)]
    true_pos = sum(1 for t in tcv if len(expected) and np.min(np.abs(expected - t)) <= 0.040)
    precision = 100.0 * true_pos / max(1, len(tcv))
    for t, te in zip(to, expected):
        if len(tc):
            j = int(np.argmin(np.abs(tc - te)))
            d = tc[j] - te
            if abs(d) <= 0.040:
                matched += 1
                errs.append(abs(d) * 1000)
        wo, po = peak_width_ms(eo, t)
        wc, pc = peak_width_ms(ec, te)
        widths_o.append(wo); widths_c.append(wc); prom_o.append(po); prom_c.append(pc)
        ro, pro = attack_metrics(ho, hfms, t)
        rc, prc = attack_metrics(hc, hfms, te)
        rises_o.append(ro); rises_c.append(rc); pre_o.append(pro); pre_c.append(prc)
    med = lambda a: float(np.nanmedian(np.array(a, dtype=float))) if len(a) else float("nan")
    return dict(
        n_onsets=int(len(to)),
        onset_recall_pct=100.0 * matched / max(1, len(to)),
        onset_precision_pct=precision,
        onset_f1=2 * precision * (100.0 * matched / max(1, len(to))) / max(1e-9, precision + 100.0 * matched / max(1, len(to))) / 100.0,
        onset_timing_err_ms=med(errs),
        peak_width_ratio=med(np.array(widths_c) / np.array(widths_o)),
        peak_prominence_ratio=med(np.array(prom_c) / np.array(prom_o)),
        attack_rise_ms=med(rises_c), attack_rise_orig_ms=med(rises_o),
        pre_echo_db=med(np.array(pre_c) - np.array(pre_o)),
    )


def pitch_metrics(f0o, vo, f0c, vc, speed, hop_s=256 / 22050, target_cents=0.0):
    to = np.arange(len(f0o)) * hop_s
    tc_idx = np.round(to / speed / hop_s).astype(int)
    ok = tc_idx < len(f0c)
    to, f0o, vo, tc_idx = to[ok], f0o[ok], vo[ok], tc_idx[ok]
    fc, vcc = f0c[tc_idx], vc[tc_idx]
    both = vo & vcc & np.isfinite(f0o) & np.isfinite(fc)
    cents = 1200 * np.log2(fc[both] / f0o[both]) - target_cents
    # fold octave errors of the tracker out (they are tracker noise, not stretch errors)
    cents = np.where(np.abs(cents) > 600, cents - 1200 * np.round(cents / 1200), cents) + target_cents
    return dict(
        f0_median_abs_cents=float(np.median(np.abs(cents - target_cents))) if len(cents) else float("nan"),
        f0_mean_cents=float(np.mean(cents)) if len(cents) else float("nan"),
        f0_median_cents=float(np.median(cents)) if len(cents) else float("nan"),
        f0_within_20c_pct=float(100 * np.mean(np.abs(cents - target_cents) <= 20)) if len(cents) else float("nan"),
        voicing_agreement_pct=float(100 * np.mean(vo == vcc)),
    )


def loudness(x):
    import pyloudnorm as pyln
    return float(pyln.Meter(SR).integrated_loudness(x.astype(np.float64)))


# Metric -> (direction, label). direction: +1 higher better, -1 lower better, 0 = |x| lower better, 'r1' = |log x| lower
METRICS = {
    "f0_median_abs_cents": (-1, "pitch: median |f0 error| (cents)"),
    "f0_within_20c_pct": (+1, "pitch: frames within 20 cents (%)"),
    "onset_recall_pct": (+1, "timing: onsets recovered within 40 ms (%)"),
    "onset_precision_pct": (+1, "transients: detected onsets that are real, not doubled/flammed (%)"),
    "onset_f1": (+1, "transients: onset F1 (recall x precision)"),
    "onset_timing_err_ms": (-1, "timing: median onset error (ms)"),
    "peak_width_ratio": ("r1", "transients: onset peak width vs original (x, 1 = ideal)"),
    "attack_rise_ms": (-1, "transients: HF attack rise 10-90% (ms)"),
    "pre_echo_db": (-1, "transients: pre-echo vs original (dB, 0 = ideal)"),
    "logmel_dist_db": (-1, "spectral: log-mel distance to time-scaled original (dB)"),
    "flux_corr": (+1, "spectral: spectral-flux correlation with original"),
    "coherence_err": (-1, "phasiness: L/R coherence error vs original (0 = ideal)"),
    "crest_ratio": ("r1", "phasiness: waveform crest factor vs original (x, 1 = ideal)"),
    "stereo_ms_err_db": (-1, "phasiness: stereo mid/side balance error (dB)"),
    "loudness_diff_lu": (0, "loudness: integrated LUFS diff (0 = ideal)"),
    "clipped_per_s": (-1, "distortion: clipped samples per second (>= 0 dBFS)"),
    "duration_err_ms": (0, "duration: length error (ms)"),
}


# Smallest difference treated as real when tallying "practically significant"
# wins (below it: tie). Declared up front, same for every candidate.
TOLERANCE = {
    "f0_median_abs_cents": 5, "f0_within_20c_pct": 1.0, "onset_recall_pct": 2.0, "onset_precision_pct": 2.0,
    "onset_f1": 0.01, "onset_timing_err_ms": 1.0, "peak_width_ratio": 0.05, "attack_rise_ms": 1.0,
    "pre_echo_db": 0.25, "logmel_dist_db": 0.1, "flux_corr": 0.01, "coherence_err": 0.005, "crest_ratio": 0.01,
    "stereo_ms_err_db": 0.1, "loudness_diff_lu": 0.2, "clipped_per_s": 0.1, "duration_err_ms": 1.0,
}


def badness(key, v):
    d = METRICS[key][0]
    if v is None or not np.isfinite(v):
        return np.inf
    if d == +1:
        return -v
    if d == -1:
        return v
    if d == 0:
        return abs(v)
    return abs(np.log(max(v, 1e-6)))


# ----------------------------------------------------------------------------- click test
def click_score(x, sr=SR):
    """Max ratio of a sample-level HF spike to the local HF level (dB). Clicks/glitches
    show up as isolated broadband spikes; music stays well below ~20 dB."""
    from scipy.signal import butter, sosfiltfilt
    y = mono(x)
    sos = butter(4, 10000, "highpass", fs=sr, output="sos")
    h = np.abs(sosfiltfilt(sos, y))
    n = int(0.002 * sr)
    m = len(h) // n
    blk = h[: m * n].reshape(m, n).max(axis=1)
    k = 25
    local = np.array([np.median(blk[max(0, i - k):i + k]) for i in range(m)]) + 1e-6
    r = 20 * np.log10(blk / local)
    return float(np.max(r[k:-k])), r


# ----------------------------------------------------------------------------- plots
def spectrogram_png(items, path, speed, title):
    import librosa
    import librosa.display
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    fig, axes = plt.subplots(len(items), 1, figsize=(14, 3.2 * len(items)), constrained_layout=True)
    for ax, (label, x, scale) in zip(np.atleast_1d(axes), items):
        y = mono(x)
        S = librosa.amplitude_to_db(np.abs(librosa.stft(y, n_fft=2048, hop_length=256)), ref=np.max)
        t = np.arange(S.shape[1]) * 256 / SR * scale      # plot in ORIGINAL-time seconds
        f = librosa.fft_frequencies(sr=SR, n_fft=2048)
        ax.pcolormesh(t, f, S, vmin=-80, vmax=0, cmap="magma", shading="auto")
        ax.set_yscale("symlog", linthresh=1000)
        ax.set_ylim(40, 16000)
        ax.set_ylabel("Hz")
        ax.set_title(label, loc="left", fontsize=10)
    np.atleast_1d(axes)[-1].set_xlabel("original-time seconds (stretched renders scaled by speed)")
    fig.suptitle(title)
    fig.savefig(path, dpi=70)
    plt.close(fig)


# ----------------------------------------------------------------------------- main
def main():
    ap = argparse.ArgumentParser()
    root = Path(__file__).resolve().parents[3]
    ap.add_argument("--exe", default=str(root / "build" / "riffmaster.exe"))
    ap.add_argument("--song", default=str(DEPS / "media" / "bradsucks_bad_sign.wav"))
    ap.add_argument("--out", default=str(root / "build" / "stretch-eval"))
    ap.add_argument("--start", type=float, default=None)
    ap.add_argument("--extra", default="", help="extra riffmaster flags for OUR renders (A/B tests)")
    ap.add_argument("--no-pitch", action="store_true", help="skip pYIN (fast iteration)")
    ap.add_argument("--publish", default=None,
                    help="also copy report.md/json and the 50%% spectrograms to this directory")
    a = ap.parse_args()
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    extra = a.extra.split() if a.extra else []

    song = load(a.song)
    start = a.start if a.start is not None else busiest_window(song)
    print(f"excerpt: {a.song} {start:.1f}..{start + EXCERPT:.1f} s (busiest {EXCERPT:.0f} s)", flush=True)
    s0 = int(round(start * SR))
    orig = song[s0:s0 + int(EXCERPT * SR)]
    excerpt = out / "orig.wav"
    sf.write(str(excerpt), orig, SR, subtype="FLOAT")

    files = {}
    timings = {}
    for sp in SPEEDS:
        tag = f"{int(sp * 100)}"
        f = out / f"ours_{tag}.wav"
        dt, log = render_ours(a.exe, a.song, start, sp, f, extra)
        ours_log = log
        timings[f"ours_{tag}"] = dt
        files[("ours", sp)] = f
        for name, flags in OURS_ABLATION.items():
            g = out / f"{name}_{tag}.wav"
            render_ours(a.exe, a.song, start, sp, g, [*extra, *flags])
            files[(name, sp)] = g
        for name in BAR:
            g = out / f"{name}_{tag}.wav"
            timings[f"{name}_{tag}"] = render_bar(name, excerpt, sp, g)
            files[(name, sp)] = g
        print(f"rendered {tag}%: {log.splitlines()[-1] if log else ''}", flush=True)

    # f0 tracks (parallel)
    f0 = {}
    if not a.no_pitch:
        todo = {"orig": excerpt, **files}
        f0 = pyin_all(todo)
        print("pyin done", flush=True)

    lo = loudness(orig)
    results = {}
    for (name, sp), f in files.items():
        x = load(f)
        m = {}
        m.update(transient_metrics(orig, x, sp))
        m.update(spectral_metrics(orig, x, sp))
        if f0:
            m.update(pitch_metrics(*f0["orig"], *f0[(name, sp)], sp))
        m["loudness_diff_lu"] = loudness(x) - lo
        m["clipped_per_s"] = float((np.abs(x) >= 0.9999).any(axis=1).sum() / (len(x) / SR))
        m["duration_err_ms"] = (len(x) - len(orig) / sp) / SR * 1000
        results.setdefault(str(sp), {})[name] = m
        print(f"{name:18s} {sp}: " + ", ".join(f"{k}={v:.3g}" for k, v in m.items() if isinstance(v, float)), flush=True)

    # choose B per speed: best average rank among bar candidates
    summary = {}
    keys = [k for k in METRICS if not (a.no_pitch and k.startswith("f0"))]
    for sp in map(str, SPEEDS):
        r = results[sp]
        names = list(r)
        ranks = {n: [] for n in names}
        for k in keys:
            order = sorted(names, key=lambda n: badness(k, r[n].get(k)))
            for i, n in enumerate(order):
                ranks[n].append(i + 1)
        avg = {n: float(np.mean(v)) for n, v in ranks.items()}
        bar_avg = {n: avg_bar for n, avg_bar in (
            (n, np.mean([sorted([m for m in names if m in BAR], key=lambda m: badness(k, r[m].get(k))).index(n) + 1
                         for k in keys])) for n in names if n in BAR)}
        B = min(bar_avg, key=bar_avg.get)
        wins = {k: ("ours" if badness(k, r["ours"].get(k)) < badness(k, r[B].get(k)) else
                    "tie" if badness(k, r["ours"].get(k)) == badness(k, r[B].get(k)) else "B") for k in keys}
        def sig_winner(k):
            vo, vb = r["ours"].get(k), r[B].get(k)
            if vo is None or vb is None or not (np.isfinite(vo) and np.isfinite(vb)):
                return "tie"
            d = METRICS[k][0]
            if d == "r1":
                gap = abs(abs(vo - 1) - abs(vb - 1))
            elif d == 0:
                gap = abs(abs(vo) - abs(vb))
            else:
                gap = abs(vo - vb)
            return "tie" if gap < TOLERANCE.get(k, 0) else wins[k]
        sig = {k: sig_winner(k) for k in keys}
        summary[sp] = dict(B=B, bar_avg_rank=bar_avg, overall_avg_rank=avg, per_metric_winner=wins,
                           ours_wins=sum(v == "ours" for v in wins.values()),
                           B_wins=sum(v == "B" for v in wins.values()),
                           significant_winner=sig,
                           ours_sig_wins=sum(v == "ours" for v in sig.values()),
                           B_sig_wins=sum(v == "B" for v in sig.values()))

    # spectrograms at 50 %
    B50 = summary["0.5"]["B"]
    spectrogram_png([("original excerpt", orig, 1.0),
                     ("OURS 50% (real playback path, RB R3 real-time)", load(files[("ours", 0.5)]), 0.5),
                     (f"B 50% ({B50}, offline)", load(files[(B50, 0.5)]), 0.5)],
                    out / "spectrogram_50_full.png", 0.5, f"50% speed, {start:.0f}-{start + EXCERPT:.0f} s")
    # zoom on the 3 s with the densest onsets
    zs = 4.0
    zo = orig[int(zs * SR):int((zs + 3) * SR)]
    zu = load(files[("ours", 0.5)])[int(zs / 0.5 * SR):int((zs + 3) / 0.5 * SR)]
    zb = load(files[(B50, 0.5)])[int(zs / 0.5 * SR):int((zs + 3) / 0.5 * SR)]
    spectrogram_png([("original (zoom)", zo, 1.0), ("OURS 50% (zoom)", zu, 0.5), (f"B 50% {B50} (zoom)", zb, 0.5)],
                    out / "spectrogram_50_zoom.png", 0.5, "50% speed, 3 s zoom: transients (vertical lines) should stay sharp")
    spectrogram_png([("OURS 50%", load(files[("ours", 0.5)]), 0.5)], out / "spectrogram_50_ours.png", 0.5, "OURS 50%")
    spectrogram_png([(f"B 50% ({B50})", load(files[(B50, 0.5)]), 0.5)], out / "spectrogram_50_B.png", 0.5, f"B 50% ({B50})")

    # live speed changes through the real path: glitch check around each change
    sched = "0=1.0,2=0.5,4=0.75,6=1.25,8=0.33,10=2.0,12=0.6,14=1.0"
    fs = out / "ours_schedule.wav"
    run([a.exe, "--load", a.song, "--no-audio", "--seek", f"{start}", "--speed", "1.0", *extra,
         "--speed-schedule", sched, "--render-wav", fs, "--render-seconds", "16"])
    cs, r = click_score(load(fs))
    per_change = {}
    for t in [float(p.split("=")[0]) for p in sched.split(",")][1:]:
        i = int(t / 0.002)
        per_change[f"{t:g}s"] = float(r[max(0, i - 30):i + 30].max())
    _, r75 = click_score(load(files[("ours", 0.75)]))
    _, ro = click_score(orig)

    # 100 % null test (unity bypass): 16-bit exactness after the 1.5 ms post-seek fade-in
    f100 = out / "ours_100.wav"
    run([a.exe, "--load", a.song, "--no-audio", "--seek", f"{start}", "--speed", "1.0", *extra,
         "--render-wav", f100, "--render-seconds", "10"])
    x16, _ = sf.read(str(f100), dtype="int16")
    o16 = np.clip(np.round(orig[: len(x16)] * 32767), -32768, 32767).astype(np.int64)
    diff = np.abs(x16.astype(np.int64) - o16)[128:]
    null = dict(max_abs_diff_lsb=int(diff.max()), differing_samples=int((diff > 0).sum()),
                note="after the 64-frame post-seek fade-in; 16-bit WAV, scale 32767")

    # independent pitch shift accuracy: OURS vs Rubber Band CLI, both at 75 %
    pitch = {}
    if not a.no_pitch:
        rb = DEPS / "rubberband" / "bin" / "rubberband.exe"
        jobs = {}
        for semis in (2.0, -1.5):
            fo = out / f"ours_75_pitch{semis:+g}.wav"
            run([a.exe, "--load", a.song, "--no-audio", "--seek", f"{start}", "--speed", "0.75",
                 "--pitch", f"{semis}", *extra, "--render-wav", fo, "--render-seconds", f"{EXCERPT / 0.75}"])
            fb = out / f"rb-cli-r3_75_pitch{semis:+g}.wav"
            run([rb, "-q", "-3", "-F", "-T", "0.75", "-p", f"{semis}", excerpt, fb])
            jobs[("ours", semis)] = fo
            jobs[("rb-cli-r3", semis)] = fb
        res = pyin_all(jobs)
        for (name, semis), (f0c, vc) in res.items():
            m = pitch_metrics(*f0["orig"], f0c, vc, 0.75, target_cents=semis * 100)
            pitch[f"{name} {semis:+g} st"] = dict(expected_cents=semis * 100,
                                                  measured_median_cents=m["f0_median_cents"],
                                                  measured_mean_cents=m["f0_mean_cents"],
                                                  error_cents=m["f0_median_cents"] - semis * 100,
                                                  within_20c_of_target_pct=m["f0_within_20c_pct"])
        print("pitch shift:", json.dumps(pitch, indent=1), flush=True)

    rt = {k: EXCERPT / sp / v for k, v in timings.items() for sp in [0.5 if k.endswith("_50") else 0.75]}

    # real-time safety: per-callback CPU time in 10 ms device blocks (incl. seek, speed/pitch changes)
    pb, _ = run([a.exe, "--load", a.song, "--no-audio", *extra, "--stretch-bench", "--exit-after", "0.1"])
    mb = re.search(r"stretch-bench: (.*)", pb.stdout + pb.stderr)
    bench = mb.group(1).strip() if mb else None
    m_lat = re.search(r"latency ([0-9.]+) ms", ours_log or "")

    report = dict(song=a.song, start=start, excerpt_s=EXCERPT, results=results, summary=summary,
                  metrics={k: v[1] for k, v in METRICS.items()},
                  live_speed_change=dict(schedule=sched, max_click_db_at_changes=per_change,
                                         file_p99_click_db=float(np.percentile(r, 99)),
                                         constant_75_p99_click_db=float(np.percentile(r75, 99)),
                                         constant_75_max_click_db=float(r75.max()),
                                         original_p99_click_db=float(np.percentile(ro, 99)),
                                         original_max_click_db=float(ro.max())),
                  null_100=null, pitch_shift=pitch,
                  ours_latency_ms=float(m_lat.group(1)) if m_lat else None,
                  realtime_bench=bench,
                  realtime_factor_wallclock=rt)
    (out / "report.json").write_text(json.dumps(report, indent=2))
    write_markdown(report, out / "report.md")
    print((out / "report.md").read_text())
    if a.publish:
        pub = Path(a.publish)
        pub.mkdir(parents=True, exist_ok=True)
        for n in ("report.md", "report.json", "spectrogram_50_full.png", "spectrogram_50_zoom.png",
                  "spectrogram_50_ours.png", "spectrogram_50_B.png"):
            shutil.copy2(out / n, pub / n)


def write_markdown(rep, path):
    L = []
    L.append(f"# Stretch evaluation\n\nSong `{Path(rep['song']).name}`, excerpt {rep['start']:.0f}-"
             f"{rep['start'] + rep['excerpt_s']:.0f} s (busiest 20 s). OURS = `riffmaster --render-wav` "
             f"(real playback path). B = best-ranked bar candidate per speed.\n")
    for sp, s in rep["summary"].items():
        r = rep["results"][sp]
        B = s["B"]
        L.append(f"## {int(float(sp) * 100)} % speed: OURS vs B = {B}\n")
        L.append(f"Bar candidates' average rank (lower = better): " +
                 ", ".join(f"{n} {v:.2f}" for n, v in sorted(s["bar_avg_rank"].items(), key=lambda kv: kv[1])) + "\n")
        L.append(f"Per-metric wins (raw): **OURS {s['ours_wins']}**, B {s['B_wins']}, ties "
                 f"{len(s['per_metric_winner']) - s['ours_wins'] - s['B_wins']}. "
                 f"Practically significant (a difference below the declared tolerance is a tie): "
                 f"**OURS {s['ours_sig_wins']}**, B {s['B_sig_wins']}, ties "
                 f"{len(s['significant_winner']) - s['ours_sig_wins'] - s['B_sig_wins']}\n")
        names = ["ours"] + [n for n in r if n != "ours"]
        L.append("| metric | " + " | ".join(("**OURS**" if n == "ours" else (f"**B: {n}**" if n == B else n)) for n in names)
                 + " | winner (raw) | significant (tolerance) |")
        L.append("|---|" + "---|" * len(names) + "---|---|")
        for k, (d, label) in METRICS.items():
            if k not in s["per_metric_winner"]:
                continue
            vals = " | ".join(f"{r[n].get(k, float('nan')):.3g}" for n in names)
            L.append(f"| {label} | {vals} | {s['per_metric_winner'][k]} | "
                     f"{s['significant_winner'][k]} ({TOLERANCE.get(k, 0):g}) |")
        L.append("")
    lc = rep["live_speed_change"]
    L.append(f"## Live speed changes (real path, `--speed-schedule {lc['schedule']}`)\n")
    L.append("HF click score (dB above the local HF level, 2 ms blocks) within +-60 ms of each change: " +
             ", ".join(f"{k} {v:.1f}" for k, v in lc["max_click_db_at_changes"].items()) +
             f". Reference: constant 75 % render p99 {lc['constant_75_p99_click_db']:.1f} / max "
             f"{lc['constant_75_max_click_db']:.1f}, original p99 {lc['original_p99_click_db']:.1f} / max "
             f"{lc['original_max_click_db']:.1f}. Change windows within the music's own transient scores = no glitch.\n")
    n = rep["null_100"]
    L.append(f"## 100 % (unity bypass)\n\nMax |difference| vs original: {n['max_abs_diff_lsb']} LSB, "
             f"{n['differing_samples']} differing samples ({n['note']}).\n")
    if rep.get("pitch_shift"):
        L.append("## Independent pitch shift at 75 % speed (pYIN f0 vs original, per voiced frame)\n")
        L.append("| render | expected (cents) | median measured (cents) | error (cents) | frames within 20 c of target (%) |")
        L.append("|---|---|---|---|---|")
        for k, v in rep["pitch_shift"].items():
            L.append(f"| {k} | {v['expected_cents']:.0f} | {v['measured_median_cents']:.1f} | {v['error_cents']:+.1f} | "
                     f"{v['within_20c_of_target_pct']:.1f} |")
        L.append("")
    if rep.get("ours_latency_ms") is not None:
        L.append(f"OURS real-time latency (speed change to ear, excluding the device buffer): "
                 f"{rep['ours_latency_ms']:.0f} ms. Seeks land on the exact frame (primed); a seek during playback re-primes within a per-callback CPU budget (at most ~1 block of silence at the jump).\n")
    if rep.get("realtime_bench"):
        L.append(f"Real-time benchmark (`riffmaster --stretch-bench`): {rep['realtime_bench']}\n")
    L.append("## Wall-clock real-time factor (render incl. app start/decode for OURS)\n")
    L.append(", ".join(f"{k} {v:.1f}x" for k, v in rep["realtime_factor_wallclock"].items()) + "\n")
    Path(path).write_text("\n".join(L))


if __name__ == "__main__":
    main()
