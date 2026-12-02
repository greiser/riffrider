"""Verifier: input-to-audio latency of a TUNE STEP in RiffRider (real input, WASAPI loopback, QPC clock).
A 1 kHz tone plays in a loop; the box sits on it (900-1100 Hz). Real input alternates: Ctrl+wheel up one notch (box an octave
up: the tone is removed, -40 dB) and Ctrl+wheel down (back). Also: arrow keys Ctrl+Right / Ctrl+Left (octave steps).
For each event: time until the recorded level moved 10 % / 50 % (in dB) from before to after.
  python -I lat_ours.py <exe> <out.json> wheel|keys
"""
import ctypes, json, os, subprocess, sys, tempfile, time
import numpy as np, soundfile as sf
BAR = r"C:\dev\git\riffrider-judge\r13\focus-any\bar"
sys.path.insert(0, r"C:\dev\git\riffrider-judge\r13\focus-any\verify2\scripts")
import desk

LOOPCAP = os.path.join(BAR, "loopcap", "loopcap.exe")


def qpc():
    v = ctypes.c_int64(); ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(v)); return v.value


def qpf():
    v = ctypes.c_int64(); ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(v)); return v.value


exe, out, mode = sys.argv[1], sys.argv[2], sys.argv[3]
tmp = tempfile.mkdtemp(prefix="vlat_", dir=r"C:\dev\fa-b3\tmp")
live = os.path.join(tmp, "live.json")
env = dict(os.environ, RIFFRIDER_CACHE=os.path.join(tmp, "cache"), RIFFRIDER_DEPS=r"C:\dev\deps\riffrider")
args = [exe, "--load", r"C:\dev\fa-b3\sig\tone1k.wav", "--window-frame", "1600x900", "--loop", "1:85", "--isolate-region=900-1100",
        "--isolate-live-report", live, "--audio", "--play", "--settings", os.path.join(tmp, "s.ini"), "--log", os.path.join(tmp, "l.log"), "--exit-after", "60"]
p = subprocess.Popen(args, env=env)
rep = None
t0 = time.time()
while time.time() - t0 < 30:
    try:
        rep = json.load(open(live))
        if rep.get("mapPlot") and rep.get("playing"):
            break
    except Exception:
        pass
    time.sleep(0.3)
time.sleep(2.0)
rep = json.load(open(live))
h = desk.find(pid=p.pid)
desk.front(h)
_wx, _wy, _ww, _wh = desk.rect(h); desk.click(_wx + _ww // 2, _wy + 12); time.sleep(0.3)   # builder: a click on the title bar leaves the menu mode the Alt tap of front() may start
x, y, w, hh = rep["mapPlot"]
import math
cx = x + math.log(1000 / 20.0) / math.log(1000.0) * w
cy = y + hh / 2
desk.move(cx, cy)
time.sleep(0.3)
if mode == "keys":   # give the map keyboard focus with a click on the box's center (moves the center there: on the tone)
    desk.click(cx, cy)
    time.sleep(0.8)

clicks, interval = 16, 1.6
wav = os.path.join(tmp, "cap.wav")
lc = subprocess.Popen([LOOPCAP, wav, str(clicks * interval + 3.0)], stdout=subprocess.PIPE, text=True)
lc.stdout.readline()
time.sleep(1.2)
times, centers, stages = [], [], []
for i in range(clicks):
    up_ = (i % 2 == 0)
    if desk.owner_pid_at(cx, cy) != p.pid:
        desk.front(h)
        time.sleep(0.3)
    desk.move(cx, cy)
    time.sleep(0.03)
    if mode == "wheel":
        desk.key(desk.VK["ctrl"], True)
        time.sleep(0.02)
        t = qpc()
        desk._send(desk._mouse(0x0800, data=120 * (1 if up_ else -1)))
        time.sleep(0.02)
        desk.key(desk.VK["ctrl"], False)
    else:
        desk.key(desk.VK["ctrl"], True)
        time.sleep(0.02)
        t = qpc()
        vk = desk.VK["right"] if up_ else desk.VK["left"]
        desk.key(vk, True); desk.key(vk, False)
        time.sleep(0.02)
        desk.key(desk.VK["ctrl"], False)
    times.append(t)
    time.sleep(interval * 0.6)
    try:
        _r = json.load(open(live)); centers.append(_r.get("centerHz")); stages.append(_r.get("stage"))
    except Exception:
        centers.append(None)
    time.sleep(interval * 0.4)
o = lc.communicate()[0]
info = dict(zip(o.split()[0::2], o.split()[1::2]))
f = qpf()
t0q = float(info["qpc_frame0"])
X, sr = sf.read(wav, dtype="float64", always_2d=True)
hop = int(sr * 0.005)
envd = np.array([10 * np.log10(np.mean(X[i:i + hop] ** 2) + 1e-12) for i in range(0, len(X) - hop, hop)])
res = []
for t in times:
    c = (t - t0q) / f * sr / hop
    ci = int(c)
    if ci < 60 or ci + 200 >= len(envd):
        continue
    pre = np.median(envd[ci - 60: ci]); post = np.median(envd[ci + 100: ci + 180])
    if abs(post - pre) < 6:
        res.append({"onsetMs": None, "midMs": None, "preDb": float(pre), "postDb": float(post)}); continue
    def cross(frac):
        thr = pre + frac * (post - pre)
        seg = envd[ci: ci + 200]
        k = np.nonzero(seg >= thr)[0] if post > pre else np.nonzero(seg <= thr)[0]
        return float((k[0] + (ci - c)) * hop / sr * 1000) if len(k) else None
    res.append({"onsetMs": cross(0.1), "midMs": cross(0.5), "preDb": float(pre), "postDb": float(post)})
    try:
        stg = stages[times.index(t)]; tn = t * 1e9 / f
        res[-1].update({"inputToSetMs": (stg["setNs"] - tn) / 1e6, "setToCallbackMs": (stg["heardNs"] - stg["setNs"]) / 1e6,
                        "callbackToOnsetMs": res[-1]["onsetMs"] - (stg["heardNs"] - tn) / 1e6 if res[-1]["onsetMs"] is not None else None})
    except Exception as e:
        pass
on = [r["onsetMs"] for r in res if r["onsetMs"] is not None]
mid = [r["midMs"] for r in res if r["midMs"] is not None]
def _med(k):
    v = [r[k] for r in res if r.get(k) is not None]
    return float(np.median(v)) if v else None
summ = {"inputToSetMedMs": _med("inputToSetMs"), "setToCallbackMedMs": _med("setToCallbackMs"), "callbackToOnsetMedMs": _med("callbackToOnsetMs"), "mode": mode, "events": len(times), "measured": len(on), "onsetMedianMs": float(np.median(on)) if on else None,
        "onsetMaxMs": float(max(on)) if on else None, "midMedianMs": float(np.median(mid)) if mid else None,
        "midMaxMs": float(max(mid)) if mid else None, "centersAfter": centers}
json.dump({"summary": summ, "events": res}, open(out, "w"), indent=1)
print(json.dumps(summ))
try:
    p.wait(timeout=90)
except Exception:
    pass


