"""Click check of a live map drag (dev-only): what the paced callbacks of --isolate-drag-test played, against a
dry render of the same seconds (Isolate off, --render-wav from the same start), aligned by cross-correlation,
then click_check.check (edge test + HF-burst test, the same detectors as the sweep renders).

  drag_check.py <dry.wav> <drag.wav> [--json out.json] [--inject]

--inject adds 0.03 steps at 30 / 55 / 80 % of the aligned capture; exit 0 then means all three were found (+-10 ms).
"""
import json, os, sys
import numpy as np
import soundfile as sf
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from click_check import check


def align(dry, wet, sr, max_lag=0.2):
    """Lag (samples, wet = dry delayed by lag) from the cross-correlation of the first 2 s (mono)."""
    n = int(2 * sr)
    a, b = dry[:n + int(max_lag * sr)].mean(1), wet[:n].mean(1)
    L = int(max_lag * sr)
    best, lag = -1e30, 0
    f = np.fft.rfft(a, 2 * len(a))
    g = np.fft.rfft(b, 2 * len(a))
    xc = np.fft.irfft(np.conj(g) * f)
    for k in range(0, L + 1):          # wet[i] = dry[i + k]  (the capture may start before the render's first frame: k < 0)
        if xc[k] > best:
            best, lag = xc[k], k
    for k in range(1, L + 1):
        if xc[-k] > best:
            best, lag = xc[-k], -k
    return lag


def main():
    a = sys.argv[1:]
    out = None
    if "--json" in a:
        i = a.index("--json"); out = a[i + 1]; del a[i:i + 2]
    inject = "--inject" in a
    if inject:
        a.remove("--inject")
    dry, sr = sf.read(a[0], dtype="float64")
    wet, _ = sf.read(a[1], dtype="float64")
    lag = align(dry, wet, sr)
    if lag >= 0:
        dry = dry[lag:]
    else:
        wet = wet[-lag:]
    n = min(len(dry), len(wet))
    wet = wet[:n].copy()
    if inject:
        for t in (0.3, 0.55, 0.8):
            wet[int(t * n):] += 0.03 * (1 if t != 0.55 else -1)
    r = check(dry[:n], wet, sr)
    r.update(dry=a[0], processed=a[1], lag_samples=int(lag), injected=inject)
    if inject:
        found = r["edge_first"] + r["hf_first"] + r["diff_first"]
        r["injected_found"] = [any(abs(f - t * n / sr) <= 0.01 for f in found) for t in (0.3, 0.55, 0.8)]
    print(json.dumps(r, indent=1))
    if out:
        json.dump(r, open(out, "w"), indent=1)
    sys.exit(0 if (all(r["injected_found"]) if inject else r["clicks"] == 0) else 1)


if __name__ == "__main__":
    main()
