"""Full-mix / stem stretch evaluation: OURS (app playback path) vs the bar (Rubber Band CLI 4.0.0 offline).

Dev-only tooling (never built or shipped). Everything for OURS goes through the app CLI
(`riffrider.exe --render-wav`, i.e. PlaybackEngine::renderOffline -> the same renderBlock() the
audio device runs). The bar is `rubberband -3 -F --tempo <speed>` (R3 finer, formant preserved,
default clipping handling = restart with reduced gain).

Usage (worktree root, eval venv):
  C:\\dev\\deps\\riffmaster\\venv-eval\\Scripts\\python.exe src\\stretch\\eval\\kit_eval.py ^
      --exe build\\riffrider.exe --out <dir> [--speeds 0.5,0.75] [--only E1,E3] [--blind]

Output in <dir>: report.md (one table per metric, A/B labels), report.json (all numbers),
key.json (which label is which; shuffled per excerpt with --blind), spectrogram_E3_50_{A,B}.png,
and the renders (orig/A/B WAVs) unless --clean.

Metrics (identical code for both sides; renders are time-aligned to the stretched timeline of the
original and loudness-matched with ITU-R BS.1770 before any level-dependent metric):
  clip      samples >= 0.999 FS (clipped) and >= 0.98 FS (at a limiter ceiling), raw files
  crest     peak/RMS (dB) and median short-term (100 ms) crest vs the original
  pitch     pYIN f0 vs the original's f0 at the same source time: median |error| (cents),
            frames within 20 cents, f0 jitter (median |frame-to-frame change| per 10 ms of source)
  onsets    onset strength at the original's onsets vs the original (median ratio, 1 = as sharp)
  held      on held chords (frames away from any onset): spectral flux per source time vs original
            (1 = as steady), frame-to-frame phase coherence (instantaneous-frequency jitter of
            spectral peaks, rad; lower = steadier) and inter-channel phase coherence error vs original
  stereo    side/mid energy ratio (dB) and L/R correlation, error vs original
"""
import argparse, json, os, random, subprocess, sys, shutil
from concurrent.futures import ProcessPoolExecutor

import numpy as np
import soundfile as sf
import scipy.signal as ss

MEDIA = r'C:/dev/deps/riffmaster/media'
RBCLI = r'C:/dev/deps/riffmaster/rubberband/bin/rubberband.exe'
_SHARED = next((p for p in (os.path.join(os.environ.get('LOCALAPPDATA', ''), n) for n in ('RiffRider', 'RiffMaster'))  # names-check: legacy (pre-rename folder)
                if os.path.isdir(p)), os.path.join(os.environ.get('LOCALAPPDATA', ''), 'RiffRider'))
STEMS = os.path.join(_SHARED, 'stems',
                     '7f9295b4580a2a53edf6278a2d6aee2d12238a21dcfcc497085f6788b38d187b', 'bs_roformer_sw', 'guitar.wav')
SR = 44100

EXCERPTS = {
    'E1': dict(title='Brad Sucks - Bad Sign 66-84 s (hot distorted rock mix)',
               src=f'{MEDIA}/bradsucks_bad_sign.wav', start=66.0, len=18.0),
    'E2': dict(title='Surplus Stems - Harkee 6-24 s (fast picking + drums)',
               src=f'{MEDIA}/stemseval/guitar/Surplus Stems - Harkee/mixture.wav', start=6.0, len=18.0),
    'E3': dict(title="AlbumDB - It Ain't Easy 2-20 s (sustained chords + strings)",
               src=f'{MEDIA}/stemseval/guitar/AlbumDB - It Aint Easy (To Mend A Heart)/mixture.wav', start=2.0, len=18.0),
    'E4': dict(title='Brad Sucks - Bad Sign 150-168 s (hot master, fresh section)',
               src=f'{MEDIA}/bradsucks_bad_sign.wav', start=150.0, len=18.0),
    'E5': dict(title='MedleyDB - Liz Nelson - Rainfall 4-22 s (clean sustained guitar + voice)',
               src=f'{MEDIA}/stemseval/guitar/MedleyDB - Liz Nelson - Rainfall/mixture.wav', start=4.0, len=18.0),
    # isolated guitar stem of E1: OURS is rendered through the stem mixer (--stem-solo guitar)
    'G1': dict(title='Bad Sign 66-84 s, isolated guitar stem (stem cache)', src=STEMS, start=66.0, len=18.0,
               app_args=['--load', f'{MEDIA}/bradsucks_bad_sign.mp3', '--loop-off', '--stem-solo', 'guitar',
                         '--seek', '66'], private_cache=False),
}


def run(cmd, **kw):
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **kw)
    if r.returncode != 0:
        raise RuntimeError(f'{cmd[0]} failed ({r.returncode}):\n{r.stdout[-2000:]}')
    return r.stdout


def decode_excerpt(e, path):
    if not os.path.exists(path):
        run(['ffmpeg', '-v', 'error', '-y', '-ss', str(e['start']), '-t', str(e['len']), '-i', e['src'],
             '-ar', str(SR), '-ac', '2', '-c:a', 'pcm_f32le', path])


def render_ours(exe, e, orig, speed, out, cache, cfg=None):
    args = e.get('app_args') or ['--load', orig]
    env = dict(os.environ)
    if e.get('private_cache', True):
        env['RIFFRIDER_CACHE'] = cache
    extra = ['--stretch-config', cfg] if cfg else []
    log = run([exe, '--no-audio', *args, *extra, '--speed', str(speed), '--render-float',
               '--render-seconds', f'{e["len"] / speed:.6f}', '--render-wav', out], env=env)
    return log


def render_bar(orig, speed, out):
    return run([RBCLI, '-q', '-3', '-F', '--tempo', str(speed), orig, out])


# ----------------------------------------------------------------------------------------------
def lufs(x):
    import pyloudnorm as pyln
    return pyln.Meter(SR).integrated_loudness(x)


def align(x, ref):
    """Integer lag that best aligns x to ref: cross-correlation of onset-strength envelopes
    (hop 32 = 0.7 ms) over the first 10 s, limited to +-100 ms. Waveform correlation is not used:
    two stretchers' phases differ (mid/side vs independent channels), so it locks onto noise."""
    import librosa
    hop = 32
    n = min(len(x), len(ref), 10 * SR)
    ex = librosa.onset.onset_strength(y=np.ascontiguousarray(x[:n].mean(1)), sr=SR, hop_length=hop)
    er = librosa.onset.onset_strength(y=np.ascontiguousarray(ref[:n].mean(1)), sr=SR, hop_length=hop)
    ex, er = ex - ex.mean(), er - er.mean()
    c = ss.correlate(ex, er, mode='full', method='fft')
    lags = np.arange(-(len(er) - 1), len(ex))
    lim = int(0.1 * SR / hop)
    m = np.abs(lags) <= lim
    return int(lags[m][np.argmax(c[m])] * hop)


def shift(x, lag, n):
    y = x[lag:] if lag >= 0 else np.vstack([np.zeros((-lag, 2)), x])
    if len(y) < n:
        y = np.vstack([y, np.zeros((n - len(y), 2))])
    return y[:n]


def stft(x, n=2048, hop=512):
    return librosa_stft(x, n, hop)


def librosa_stft(x, n, hop):
    import librosa
    return librosa.stft(np.ascontiguousarray(x), n_fft=n, hop_length=hop, window='hann', center=True)


def onset_env(x, hop=256):
    import librosa
    return librosa.onset.onset_strength(y=np.ascontiguousarray(x.mean(1)), sr=SR, hop_length=hop)


def _patch_librosa_localmin():
    """librosa.util.localmin is a numba gufunc that segfaults on this Python 3.14 / numba build
    (pYIN calls it). Same semantics in plain numpy."""
    import librosa

    def localmin(x, *, axis=0):
        xs = np.moveaxis(np.asarray(x), axis, 0)
        prev = np.concatenate([xs[:1], xs[:-1]], axis=0)
        nxt = np.concatenate([xs[1:], xs[-1:]], axis=0)
        return np.moveaxis((xs < prev) & (xs <= nxt), 0, axis)

    librosa.util.localmin = localmin


def f0_track(x):
    import librosa
    _patch_librosa_localmin()
    y = librosa.resample(np.ascontiguousarray(x.mean(1)), orig_sr=SR, target_sr=22050)
    f0, vflag, vprob = librosa.pyin(y, fmin=70, fmax=1000, sr=22050, frame_length=2048, hop_length=220,
                                    resolution=0.02)
    return f0, vprob   # hop 220 @ 22.05 kHz = 10 ms


def held_mask_orig(orig, hop=512):
    """Frames (source time, hop 512) on held material: low onset strength, >= 80 ms from any onset."""
    import librosa
    env = onset_env(orig, hop=hop)
    ons = librosa.onset.onset_detect(onset_envelope=env, sr=SR, hop_length=hop, units='frames')
    m = env < np.percentile(env, 50)
    near = int(round(0.08 * SR / hop))
    for o in ons:
        m[max(0, o - 2):o + near] = False
    rms = librosa.feature.rms(y=np.ascontiguousarray(orig.mean(1)), frame_length=2048, hop_length=hop)[0]
    m &= rms[:len(m)] > 0.1 * np.median(rms)
    return m, ons


def spectral_flux_held(x, hop, mask_src, speed):
    S = np.abs(librosa_stft(x.mean(1), 2048, hop))
    S = S / (np.linalg.norm(S, axis=0, keepdims=True) + 1e-9)
    d = np.diff(S, axis=1)
    flux = np.sqrt((np.maximum(d, 0) ** 2).sum(0))
    n = min(len(flux), len(mask_src) - 1)
    m = mask_src[1:n + 1] & mask_src[:n]
    return float(np.mean(flux[:n][m])) if m.any() else float('nan')


def phase_jitter_held(x, mask_out, hop=512, n=2048):
    """Instantaneous-frequency jitter of spectral peaks on held frames (rad, lower = steadier)."""
    X = librosa_stft(x.mean(1), n, hop)
    mag, ph = np.abs(X), np.angle(X)
    k = np.arange(X.shape[0])[:, None]
    omega = 2 * np.pi * k * hop / n
    dphi = np.angle(np.exp(1j * (np.diff(ph, axis=1) - omega)))       # deviation per hop
    ddphi = np.abs(np.angle(np.exp(1j * np.diff(dphi, axis=1))))      # change of the deviation
    T = ddphi.shape[1]
    vals, wts = [], []
    lo, hi = int(100 * n / SR), int(8000 * n / SR)
    for t in range(T):
        if t + 2 >= len(mask_out) or not (mask_out[t] and mask_out[t + 1] and mask_out[t + 2]):
            continue
        m = mag[lo:hi, t + 2]
        thr = m.max() * 10 ** (-40 / 20)
        pk = np.where((m[1:-1] > m[:-2]) & (m[1:-1] >= m[2:]) & (m[1:-1] > thr))[0] + 1
        if len(pk) == 0:
            continue
        vals.append(ddphi[lo + pk, t])
        wts.append(m[pk])
    if not vals:
        return float('nan')
    v, w = np.concatenate(vals), np.concatenate(wts)
    return float((v * w).sum() / w.sum())


def interchannel_coherence(x, mask_out, hop=512, n=2048):
    L, R = librosa_stft(x[:, 0], n, hop), librosa_stft(x[:, 1], n, hop)
    T = min(L.shape[1], len(mask_out))
    m = mask_out[:T]
    if not m.any():
        return float('nan')
    L, R = L[:, :T][:, m], R[:, :T][:, m]
    lo, hi = int(100 * n / SR), int(8000 * n / SR)
    L, R = L[lo:hi], R[lo:hi]
    num = np.abs((L * np.conj(R)).sum(1))
    den = np.sqrt((np.abs(L) ** 2).sum(1) * (np.abs(R) ** 2).sum(1)) + 1e-12
    coh = num / den
    w = (np.abs(L) ** 2 + np.abs(R) ** 2).sum(1)
    return float((coh * w).sum() / w.sum())


def crest(x):
    pk = np.abs(x).max()
    rms = np.sqrt((x ** 2).mean()) + 1e-12
    w = int(0.1 * SR)
    nw = len(x) // w
    seg = x[:nw * w].reshape(nw, w, 2)
    p = np.abs(seg).max((1, 2))
    r = np.sqrt((seg ** 2).mean((1, 2))) + 1e-12
    ok = r > 0.05 * np.median(r)
    return 20 * np.log10(pk / rms), float(np.median(20 * np.log10(p[ok] / r[ok])))


def stereo(x):
    mid, side = 0.5 * (x[:, 0] + x[:, 1]), 0.5 * (x[:, 0] - x[:, 1])
    sm = 10 * np.log10(((side ** 2).sum() + 1e-12) / ((mid ** 2).sum() + 1e-12))
    corr = float(np.corrcoef(x[:, 0], x[:, 1])[0, 1])
    return float(sm), corr


def pitch_metrics(f_o, p_o, f_r, p_r, speed):
    # render frame i (10 ms) <-> source time i*0.01*speed -> orig frame i*speed
    idx = np.arange(len(f_r)) * speed
    i0 = np.clip(np.round(idx).astype(int), 0, len(f_o) - 1)
    fo, po = f_o[i0], p_o[i0]
    ok = np.isfinite(fo) & np.isfinite(f_r) & (po > 0.3)
    if ok.sum() < 10:
        return dict(err=float('nan'), within20=float('nan'), jitter=float('nan'))
    c = 1200 * np.log2(f_r[ok] / fo[ok])
    c = c - 1200 * np.round(c / 1200)          # octave errors of the tracker are not stretch errors
    # jitter per 10 ms of SOURCE time: resample the render track to source frames
    src_n = int(len(f_r) * speed)
    fr_src = f_r[np.clip(np.round(np.arange(src_n) / speed).astype(int), 0, len(f_r) - 1)]
    jr = np.abs(np.diff(1200 * np.log2(fr_src)))
    jr = jr[np.isfinite(jr) & (jr < 100)]
    return dict(err=float(np.median(np.abs(c))), within20=float(100 * np.mean(np.abs(c) < 20)),
                jitter=float(np.median(jr)) if len(jr) else float('nan'))


def onset_metrics(orig, x, speed, ons_src):
    hop = 256
    e_o = onset_env(orig, hop)
    e_x = onset_env(x, hop)
    import librosa
    ons = librosa.onset.onset_detect(onset_envelope=e_o, sr=SR, hop_length=hop, units='frames')
    w = int(round(0.03 * SR / hop))
    ratios = []
    for o in ons:
        po = e_o[max(0, o - 1):o + 2].max()
        t = int(round(o / speed))
        if t + w >= len(e_x):
            continue
        px = e_x[max(0, t - w):t + w + 1].max()
        if po > np.percentile(e_o, 75):
            ratios.append(px / (po + 1e-9))
    # doubled / flammed / missing attacks: onsets detected in the render vs the original's onsets
    # mapped to the stretched timeline (40 ms tolerance)
    on_x = librosa.onset.onset_detect(onset_envelope=e_x, sr=SR, hop_length=hop, units='time')
    on_o = librosa.onset.onset_detect(onset_envelope=e_o, sr=SR, hop_length=hop, units='time') / speed
    on_o = on_o[on_o < len(x) / SR - 0.05]
    tol = 0.04
    real = sum(1 for t in on_x if len(on_o) and np.min(np.abs(on_o - t)) <= tol)
    found = sum(1 for t in on_o if len(on_x) and np.min(np.abs(on_x - t)) <= tol)
    prec = real / max(1, len(on_x))
    rec = found / max(1, len(on_o))
    f1 = 2 * prec * rec / max(1e-9, prec + rec)
    return dict(strength=float(np.median(ratios)) if ratios else float('nan'), n=len(ratios),
                precision=float(100 * prec), f1=float(f1))


def analyze(job):
    name, speed, orig_p, paths = job
    import librosa
    orig, _ = sf.read(orig_p, dtype='float64', always_2d=True)
    raw = {k: sf.read(p, dtype='float64', always_2d=True)[0] for k, p in paths.items()}
    n = int(len(orig) / speed)
    res = {'orig': {}}
    L0 = lufs(orig)
    # time alignment: A and B to the first side; both start at source frame 0 by construction,
    # the cross-correlation only confirms / corrects it
    ref = None
    al = {}
    for k in sorted(raw, key=lambda k: (k != 'A', k)):
        x = raw[k]
        lag = 0 if ref is None else align(x, ref)
        y = shift(x, lag, n)
        if ref is None:
            ref = y
        al[k] = (y, lag)
    hop = 512
    mask_src, ons = held_mask_orig(orig, hop)
    f_o, p_o = f0_track(orig)
    co = crest(orig)
    so = stereo(orig)
    res['orig'] = dict(lufs=L0, crest=co[0], crest_st=co[1], side_mid=so[0], lr_corr=so[1])
    res['orig']['flux_held'] = spectral_flux_held(orig, hop, mask_src, 1.0)
    res['orig']['phase_jitter'] = phase_jitter_held(orig, mask_src, hop)
    res['orig']['ic_coh'] = interchannel_coherence(orig, mask_src, hop)
    pm = pitch_metrics(f_o, p_o, f_o, p_o, 1.0)
    res['orig']['f0_jitter'] = pm['jitter']
    # held mask on the output timeline (hop 512): output frame t <-> source frame t*speed
    T = int(len(mask_src) / speed) + 4
    mask_out = mask_src[np.clip(np.round(np.arange(T) * speed).astype(int), 0, len(mask_src) - 1)]
    hop_src = int(round(hop / speed))       # flux per source time
    for k, (y, lag) in al.items():
        xr = raw[k]
        r = dict(lag=lag)
        r['clipped'] = int((np.abs(xr) >= 0.999).sum())
        r['at_ceiling'] = int((np.abs(xr) >= 0.98).sum())
        pk = np.abs(xr).max(1)
        r['flat_top'] = int((pk >= 0.989 * pk.max()).sum())   # samples within 0.1 dB of the render's own peak
        r['peak_dbfs'] = float(20 * np.log10(np.abs(xr).max() + 1e-12))
        r['lufs_raw'] = lufs(y)
        g = 10 ** ((L0 - r['lufs_raw']) / 20)
        ym = y * g                            # loudness-matched to the original
        c = crest(y)
        r['crest'], r['crest_st'] = c
        r['d_crest'] = c[0] - co[0]
        r['d_crest_st'] = c[1] - co[1]
        f_r, p_r = f0_track(ym)
        r.update({'f0_' + kk: v for kk, v in pitch_metrics(f_o, p_o, f_r, p_r, speed).items()})
        r.update({'onset_' + kk: v for kk, v in onset_metrics(orig, ym, speed, ons).items()})
        r['flux_held'] = spectral_flux_held(ym, hop_src, mask_src, speed)
        r['flux_ratio'] = r['flux_held'] / res['orig']['flux_held']
        r['phase_jitter'] = phase_jitter_held(ym, mask_out, hop)
        r['ic_coh'] = interchannel_coherence(ym, mask_out, hop)
        r['ic_coh_err'] = abs(r['ic_coh'] - res['orig']['ic_coh'])
        sm, lc = stereo(ym)
        r['side_mid'], r['lr_corr'] = sm, lc
        r['side_mid_err'] = abs(sm - so[0])
        r['lr_corr_err'] = abs(lc - so[1])
        res[k] = r
    return name, speed, res


METRICS = [
    # key, title, better ('low'|'high'|'one'|'zero'), fmt
    ('clipped', 'Clipped samples (|x| >= 0.999 FS, raw render)', 'low', '{:.0f}'),
    ('at_ceiling', 'Samples at a limiter ceiling (|x| >= 0.98 FS, raw render)', 'low', '{:.0f}'),
    ('flat_top', 'Samples within 0.1 dB of the render\'s own peak (pile-up at a ceiling = limiting/clipping)', 'low', '{:.0f}'),
    ('d_crest', 'Crest factor (peak/RMS) change vs original, dB (0 = ideal; negative = squashed)', 'zero', '{:+.2f}'),
    ('d_crest_st', 'Short-term (100 ms) crest change vs original, dB (0 = ideal)', 'zero', '{:+.2f}'),
    ('f0_err', 'Pitch: median |f0 error| vs original, cents', 'low', '{:.2f}'),
    ('f0_within20', 'Pitch: frames within 20 cents of the original, %', 'high', '{:.1f}'),
    ('f0_jitter', 'Pitch stability: median f0 change per 10 ms of source, cents (original in col 1)', 'low', '{:.2f}'),
    ('onset_strength', 'Transient sharpness: onset strength at the original onsets / original (1 = as sharp)', 'high', '{:.3f}'),
    ('onset_precision', 'Attacks: detected onsets that are real, not doubled/flammed, %', 'high', '{:.1f}'),
    ('onset_f1', 'Attacks: onset F1 vs the original (recall x precision)', 'high', '{:.3f}'),
    ('flux_ratio', 'Held chords: spectral flux per source time / original (1 = as steady; > 1 = warble)', 'one', '{:.3f}'),
    ('phase_jitter', 'Held chords: frame-to-frame phase jitter of spectral peaks, rad (lower = steadier; original in col 1)', 'low', '{:.4f}'),
    ('ic_coh_err', 'Held chords: inter-channel phase coherence error vs original (0 = ideal)', 'low', '{:.4f}'),
    ('side_mid_err', 'Stereo image: side/mid ratio error vs original, dB', 'low', '{:.3f}'),
    ('lr_corr_err', 'Stereo image: L/R correlation error vs original', 'low', '{:.4f}'),
]


def better(a, b, kind):
    if not (np.isfinite(a) and np.isfinite(b)):
        return '-'
    da, db = {'low': (a, b), 'high': (-a, -b), 'one': (abs(a - 1), abs(b - 1)), 'zero': (abs(a), abs(b))}[kind]
    if abs(da - db) <= 1e-9 + 0.01 * max(abs(da), abs(db)):
        return 'tie'
    return 'A' if da < db else 'B'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--exe', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--speeds', default='0.5,0.75')
    ap.add_argument('--only', default='')
    ap.add_argument('--blind', action='store_true', help='shuffle which side is A/B per excerpt')
    ap.add_argument('--clean', action='store_true', help='delete the renders afterwards')
    ap.add_argument('--jobs', type=int, default=8)
    ap.add_argument('--skip-render', action='store_true')
    ap.add_argument('--variants', default='', help='extra OURS renders: "name=k=v,k=v;name2=..." (--stretch-config)')
    args = ap.parse_args()
    exe = os.path.abspath(args.exe)
    out = os.path.abspath(args.out)
    os.makedirs(out, exist_ok=True)
    cache = os.path.join(out, 'cache')
    speeds = [float(s) for s in args.speeds.split(',')]
    names = [n for n in EXCERPTS if not args.only or n in args.only.split(',')]
    key = {}
    jobs = []
    variants = [v for v in args.variants.split(';') if v]
    rng = random.Random(1234)
    for name in names:
        e = EXCERPTS[name]
        orig = os.path.join(out, f'{name}_orig.wav')
        decode_excerpt(e, orig)
        flip = args.blind and rng.random() < 0.5
        key[name] = {'A': 'bar' if flip else 'ours', 'B': 'ours' if flip else 'bar'}
        for sp in speeds:
            tag = f'{name}_{int(round(sp * 100))}'
            p = {s: os.path.join(out, f'{tag}_{s}.wav') for s in ('ours', 'bar')}
            if not args.skip_render:
                log = render_ours(exe, e, orig, sp, p['ours'], cache)
                render_bar(orig, sp, p['bar'])
            paths = {lab: p[key[name][lab]] for lab in ('A', 'B')}
            for v in variants:
                vn, cfg = v.split('=', 1)
                vp = os.path.join(out, f'{tag}_v_{vn}.wav')
                if not args.skip_render:
                    render_ours(exe, e, orig, sp, vp, cache, cfg)
                paths['v:' + vn] = vp
            jobs.append((name, sp, orig, paths))
            print('rendered', tag, flush=True)
    results = {}
    def collect(it):
        for name, sp, res in it:
            results[f'{name}@{int(round(sp * 100))}'] = res
            print('analyzed', name, sp, flush=True)
    if args.jobs > 1:
        with ProcessPoolExecutor(args.jobs) as ex:
            collect(ex.map(analyze, jobs))
    else:
        collect(map(analyze, jobs))
    # spectrograms of E3 at 50 %
    if 'E3' in names and 0.5 in speeds:
        spectrograms(out, key['E3'])
    with open(os.path.join(out, 'report.json'), 'w') as f:
        json.dump(results, f, indent=1)
    with open(os.path.join(out, 'key.json'), 'w') as f:
        json.dump(key, f, indent=1)
    lines = ['# Stretch evaluation: A vs B', '',
             'Each row: one excerpt at one speed. A and B are the two renders (see key.json). Renders are '
             'time-aligned and loudness-matched (BS.1770) to the original before level-dependent metrics.', '',
             '| id | excerpt |', '|---|---|']
    lines += [f'| {n} | {EXCERPTS[n]["title"]} |' for n in names]
    wins = {'A': 0, 'B': 0, 'tie': 0, '-': 0}
    for mk, title, kind, fmt in METRICS:
        vlabs = [k for k in next(iter(results.values())) if k.startswith('v:')]
        lines += ['', f'## {title}', '', '| set | original | A | B | better |' + ''.join(f' {v} |' for v in vlabs),
                  '|---|---|---|---|---|' + '---|' * len(vlabs)]
        for tag, res in results.items():
            o = res['orig']
            ov = {'f0_jitter': o.get('f0_jitter'), 'phase_jitter': o.get('phase_jitter')}.get(mk)
            a, b = res['A'].get(mk, float('nan')), res['B'].get(mk, float('nan'))
            w = better(a, b, kind)
            wins[w] += 1
            vs = ''.join(f' {fmt.format(res[v].get(mk, float("nan")))} |' for v in vlabs)
            lines.append(f'| {tag} | {fmt.format(ov) if ov is not None else ""} | {fmt.format(a)} | {fmt.format(b)} | {w} |' + vs)
    lines += ['', f'Per-metric verdicts over all sets: A {wins["A"]}, B {wins["B"]}, tie {wins["tie"]}', '',
              'Raw levels (informational): ']
    lines += ['', '| set | orig LUFS | A LUFS | B LUFS | A peak dBFS | B peak dBFS |', '|---|---|---|---|---|---|']
    for tag, res in results.items():
        lines.append(f'| {tag} | {res["orig"]["lufs"]:.2f} | {res["A"]["lufs_raw"]:.2f} | {res["B"]["lufs_raw"]:.2f} | '
                     f'{res["A"]["peak_dbfs"]:.2f} | {res["B"]["peak_dbfs"]:.2f} |')
    with open(os.path.join(out, 'report.md'), 'w', encoding='utf-8') as f:
        f.write('\n'.join(lines) + '\n')
    print('\n'.join(lines))
    if args.clean:
        for fn in os.listdir(out):
            if fn.endswith('.wav'):
                os.remove(os.path.join(out, fn))
        shutil.rmtree(cache, ignore_errors=True)


def spectrograms(out, key):
    import matplotlib
    matplotlib.use('Agg')
    import matplotlib.pyplot as plt
    import librosa, librosa.display
    for lab in ('A', 'B'):
        x, _ = sf.read(os.path.join(out, f'E3_50_{key[lab]}.wav'), dtype='float64', always_2d=True)
        S = librosa.amplitude_to_db(np.abs(librosa_stft(x.mean(1), 4096, 512)), ref=np.max)
        fig, ax = plt.subplots(figsize=(14, 6), dpi=110)
        librosa.display.specshow(S, sr=SR, hop_length=512, x_axis='time', y_axis='log', vmin=-90, vmax=0,
                                 cmap='magma', ax=ax)
        ax.set_ylim(60, 16000)
        ax.set_title(f'E3 at 50 %: {lab}')
        fig.tight_layout()
        fig.savefig(os.path.join(out, f'spectrogram_E3_50_{lab}.png'))
        plt.close(fig)


if __name__ == '__main__':
    main()
