"""Click / discontinuity detector for Isolate renders (dev-only).

  click_check.py <dry.wav> <processed.wav> [--json out.json] [--inject]

Three independent detectors, all must stay clean:
 1. Edge test: a click or a zipper step is a sample-to-sample jump the music does not have. The second
    difference |y[n] - 2 y[n-1] + y[n-2]| of the processed render must stay below 1.5x the largest
    second difference of the DRY render (Isolate off, same start and speed) within +-3 ms, plus 1e-3.
    Isolate only takes energy away with a smoothly varying gain, so it never needs a sharper edge.
 2. HF-burst test: a discontinuity is broadband, so it shows above 12 kHz, where the swept bands of the
    test keep the output 40 dB down. The 12 kHz high-passed output's 0.5 ms peak envelope must stay
    below 6x its own median over +-25 ms (or below 2e-3 absolute).
 3. Difference test (round 14): the two tests above judge the render against the music's own edges, so they cannot see
    a step in a render that is (nearly) the whole song: a loud master's own sample-to-sample edges and highs hide a
    -30 dBFS step. A filter that only takes energy away leaves y - dry as smooth as the part it removed, so the second
    difference of y - dry must stay below 12x its own median over +-25 ms wherever the dry render has no such spike of
    its own within +-10 ms (or below 1e-3 absolute). With Isolate off y - dry is 0 and any step stands out.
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

    def sharp_ratio(x):
        e = np.abs(x[2:] - 2 * x[1:-1] + x[:-2]).max(axis=1)
        dec = 16
        med = median_filter(e[::dec], size=int(0.05 * sr / dec) | 1)
        med = np.repeat(med, dec)[:len(e)]
        return e, e / np.maximum(med, 1e-9)

    e_d, r_d = sharp_ratio(y - dry)
    _, r_dry = sharp_ratio(dry)
    r_dry = maximum_filter1d(r_dry, size=int(0.02 * sr) | 1)
    ev3 = events_of((r_d > 12) & (r_d > 2 * r_dry) & (e_d > 1e-3), sr)
    return dict(frames=int(n), edge_clicks=len(ev1), hf_bursts=len(ev2), diff_clicks=len(ev3),
                clicks=len(ev1) + len(ev2) + len(ev3),
                edge_worst_ratio=float(np.max(e_y / (1.5 * ref + 1e-3))),
                edge_first=[round(i / sr, 4) for i in ev1[:10]], hf_first=[round(i / sr, 4) for i in ev2[:10]],
                diff_first=[round(i / sr, 4) for i in ev3[:10]])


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
    # injected: every one of the three steps must be found, at its place (+-10 ms), by at least one detector
    if inject:
        found = r["edge_first"] + r["hf_first"] + r["diff_first"]
        r["injected_found"] = [any(abs(f - t * len(y) / sr) <= 0.01 for f in found) for t in (0.3, 0.55, 0.8)]
        print(json.dumps({"injected_found": r["injected_found"]}))
    ok = (r["clicks"] == 0) if not inject else all(r["injected_found"])
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
