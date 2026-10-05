"""Click / discontinuity detector for Isolate renders (dev-only).

  click_check.py <dry.wav> <processed.wav> [--json out.json] [--inject]

Two independent detectors, both must stay clean:
 1. Edge test: a click or a zipper step is a sample-to-sample jump the music does not have. The second
    difference |y[n] - 2 y[n-1] + y[n-2]| of the processed render must stay below 1.5x the largest
    second difference of the DRY render (Isolate off, same start and speed) within +-3 ms, plus 1e-3.
    Isolate only takes energy away with a smoothly varying gain, so it never needs a sharper edge.
 2. HF-burst test: a discontinuity is broadband, so it shows above 12 kHz, where the swept bands of the
    test keep the output 40 dB down. The 12 kHz high-passed output's 0.5 ms peak envelope must stay
    below 6x its own median over +-25 ms (or below 2e-3 absolute).
--inject adds 0.03 steps (-30 dBFS clicks) at three places to prove the detectors see them (exit 0 then
means: detected).
"""
import json, sys
import numpy as np
import soundfile as sf
import scipy.signal as ss
from scipy.ndimage import maximum_filter1d, median_filter


def events_of(mask, sr):
    ev = []
    for i in np.nonzero(mask)[0]:
        if not ev or i - ev[-1] > int(0.01 * sr):
            ev.append(int(i))
    return ev


def check(dry, y, sr=44100):
    n = min(len(dry), len(y))
    dry, y = dry[:n], y[:n]
    e_dry = np.abs(dry[2:] - 2 * dry[1:-1] + dry[:-2]).max(axis=1)
    e_y = np.abs(y[2:] - 2 * y[1:-1] + y[:-2]).max(axis=1)
    ref = maximum_filter1d(e_dry, size=int(0.006 * sr) | 1)
    edge = e_y > 1.5 * ref + 1e-3
    sos = ss.butter(8, 12000, btype="highpass", fs=sr, output="sos")

    def burst_ratio(x):
        hp = np.abs(ss.sosfilt(sos, x, axis=0)).max(axis=1)
        env = maximum_filter1d(hp, size=int(0.0005 * sr) | 1)
        dec = 32
        med = median_filter(env[::dec], size=int(0.05 * sr / dec) | 1)
        med = np.repeat(med, dec)[:len(env)]
        return env, env / np.maximum(med, 1e-12)

    env, ry = burst_ratio(y)
    _, rd = burst_ratio(dry)
    rd = maximum_filter1d(rd, size=int(0.02 * sr) | 1)    # the music's own transients nearby (+-10 ms)
    # a burst the music does not have at that moment (a drum hit turned down 40 dB is still a burst,
    # in the dry render too)
    burst = (ry > 6) & (ry > 2 * rd) & (env > 1e-3)   # above -60 dBFS, like the edge test's floor
    ev1, ev2 = events_of(edge, sr), events_of(burst, sr)
    return dict(frames=int(n), edge_clicks=len(ev1), hf_bursts=len(ev2), clicks=len(ev1) + len(ev2),
                edge_worst_ratio=float(np.max(e_y / (1.5 * ref + 1e-3))),
                edge_first=[round(i / sr, 4) for i in ev1[:10]], hf_first=[round(i / sr, 4) for i in ev2[:10]])


def main():
    a = sys.argv[1:]
    out = None
    if "--json" in a:
        i = a.index("--json"); out = a[i + 1]; del a[i:i + 2]
    inject = "--inject" in a
    if inject:
        a.remove("--inject")
    dry, sr = sf.read(a[0], dtype="float64")
    y, _ = sf.read(a[1], dtype="float64")
    if inject:
        y = y.copy()
        for t in (0.3, 0.55, 0.8):
            k = int(t * len(y))
            y[k:] += 0.03 * (1 if t != 0.55 else -1)
    r = check(dry, y, sr)
    r.update(dry=a[0], processed=a[1], injected=inject)
    print(json.dumps(r, indent=1))
    if out:
        json.dump(r, open(out, "w"), indent=1)
    ok = (r["clicks"] == 0) if not inject else (r["edge_clicks"] >= 3 or r["hf_bursts"] >= 3)
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
