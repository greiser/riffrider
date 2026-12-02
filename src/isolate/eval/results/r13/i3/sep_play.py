"""Plays the default song (looping, a box on) on the real device while a separation runs (fresh private cache, local model,
nothing downloaded); WASAPI loopback capture; dropouts = runs of exact zeros inside the music; the output's own late count."""
import json, os, subprocess, sys, tempfile, time
import numpy as np, soundfile as sf
LOOPCAP = r"C:\dev\git\riffrider-judge\r13\focus-any\bar\loopcap\loopcap.exe"
exe, out = sys.argv[1], sys.argv[2]
tmp = tempfile.mkdtemp(prefix="seppl_", dir=r"C:\dev\fa-b3\tmp")
env = dict(os.environ, RIFFRIDER_CACHE=os.path.join(tmp, "cache"), RIFFRIDER_DEPS=r"C:\dev\deps\riffrider")
log = os.path.join(tmp, "l.log")
p = subprocess.Popen([exe, "--load", r"C:\dev\deps\riffrider\media\bradsucks_bad_sign.mp3", "--window-frame", "1600x900", "--loop", "60:70",
                      "--isolate", "f=200-2000,pan=-0.5..0.5", "--stems-separate", "--audio", "--play", "--settings", os.path.join(tmp, "s.ini"),
                      "--log", log, "--exit-after", "75"], env=env)
time.sleep(15)
wav = os.path.join(tmp, "cap.wav")
lc = subprocess.run([LOOPCAP, wav, "45"], capture_output=True, text=True)
p.wait(120)
x, sr = sf.read(wav, always_2d=True)
m = np.abs(x).max(axis=1)
z = m < 1e-9
runs, cur = [], 0
for i, v in enumerate(z):
    cur = cur + 1 if v else 0
    if cur == 32:
        runs.append(round(i / sr, 3))
txt = open(log, encoding="utf-8", errors="replace").read()
lines = [l for l in txt.splitlines() if "low-latency" in l or "separat" in l.lower()]
res = {"captureSeconds": len(x) / sr, "rms": float(np.sqrt((x ** 2).mean())), "zeroRunsAt": runs[:50], "zeroRuns": len(runs), "log": lines[-12:]}
json.dump(res, open(out, "w"), indent=1)
print(json.dumps({k: v for k, v in res.items() if k != "log"}))
print("\n".join(lines[-6:]))
