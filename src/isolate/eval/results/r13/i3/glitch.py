"""Dropout / click detector for a loopback capture of a steady tone: second difference spikes far above what the tone
(and the 5.8 ms crossfades of a tuning step) can make, and runs of exact zeros inside the sound."""
import sys, json, numpy as np, soundfile as sf
x, sr = sf.read(sys.argv[1], dtype="float64", always_2d=True)
m = x.mean(axis=1)
d2 = np.abs(np.diff(m, 2))
amp = np.percentile(np.abs(m), 99.5)
lim = amp * (2 * np.pi * 1000 / sr) ** 2
spikes = np.nonzero(d2 > 8 * lim)[0]
# group
ev = []
for s in spikes:
    if not ev or s - ev[-1][-1] > sr * 0.01:
        ev.append([s, s])
    else:
        ev[-1][-1] = s
z = (np.abs(m) < 1e-9).astype(int)
runs, cur = 0, 0
for v in z[sr:-sr]:
    cur = cur + 1 if v else 0
    if cur == 32:
        runs += 1
print(json.dumps({"file": sys.argv[1], "seconds": len(m) / sr, "toneAmp": amp, "clickEvents": len(ev), "at_s": [round(a / sr, 3) for a, b in ev][:20], "zeroRuns": runs}))
