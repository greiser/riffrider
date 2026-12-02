"""Round 13, dev-only: Tune in driven by REAL mouse input (SendInput) on the running app, for every eval target.

For each target the app opens the excerpt with Tune in open (private settings and cache, --exit-after), its live report gives
the map's plot on the screen, and the box the player would draw (focus_eval.heard_box) is drawn with one real mouse drag
(press, move in steps, release). The box the app then holds is read back from the live report and measured through the
app's own mask with the true stems (focus_eval.measure). On the way, the pointer readout is checked: the pointer is moved to
known frequencies / stereo positions and the readout (Hz, note, position) is compared with them. A run with --wheel also
steps the box with the real mouse wheel (5 notches up, 5 down) and checks the box comes back.

  python -I focus_real.py --exe riffrider.exe --work <dir> --out real.json [--only NAME] [--wheel]
"""
import argparse, ctypes, ctypes.wintypes as W, json, math, os, re, subprocess, sys, tempfile, time

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import focus_eval as fe

user32 = ctypes.WinDLL("user32", use_last_error=True)
try:
    ctypes.windll.shcore.SetProcessDpiAwareness(2)
except Exception:
    pass


class MOUSEINPUT(ctypes.Structure):
    _fields_ = [("dx", W.LONG), ("dy", W.LONG), ("mouseData", W.DWORD), ("dwFlags", W.DWORD), ("time", W.DWORD), ("dwExtraInfo", ctypes.c_size_t)]


class INPUT(ctypes.Structure):
    class _U(ctypes.Union):
        _fields_ = [("mi", MOUSEINPUT), ("pad", ctypes.c_byte * 32)]
    _fields_ = [("type", W.DWORD), ("u", _U)]


def send_mouse(flags, data=0):
    i = INPUT()
    i.type = 0
    i.u.mi = MOUSEINPUT(0, 0, data & 0xFFFFFFFF, flags, 0, 0)
    user32.SendInput(1, ctypes.byref(i), ctypes.sizeof(INPUT))


def move(x, y):
    user32.SetCursorPos(int(round(x)), int(round(y)))


def pid_at(x, y):
    h = user32.WindowFromPoint(W.POINT(int(x), int(y)))
    root = user32.GetAncestor(h, 3) if h else 0
    pid = W.DWORD()
    user32.GetWindowThreadProcessId(root or h, ctypes.byref(pid))
    return pid.value


def front(pid):
    EnumWindowsProc = ctypes.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
    found = []

    def cb(h, _):
        p = W.DWORD()
        user32.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and user32.IsWindowVisible(h) and user32.GetWindowTextLengthW(h) > 0:
            found.append(h)
        return True
    user32.EnumWindows(EnumWindowsProc(cb), 0)
    for h in found:
        user32.keybd_event(0x12, 0, 0, 0)
        user32.keybd_event(0x12, 0, 2, 0)
        user32.SetForegroundWindow(h)
    return bool(found)


def wait_on_top(pid, x, y, timeout=20):
    t0 = time.time()
    while time.time() - t0 < timeout:
        if pid_at(x, y) == pid:
            return True
        front(pid)
        time.sleep(0.3)
    return False


def read_live(path, cond=lambda r: True, timeout=20, newer=0):
    t0 = time.time()
    while time.time() - t0 < timeout:
        try:
            r = json.load(open(path, encoding="utf-8"))
            if r.get("wallMs", 0) >= newer and cond(r):
                return r
        except Exception:
            pass
        time.sleep(0.05)
    return None


def now_ms():
    return int(time.time() * 1000)


def plot_point(plot, hz, pan):
    x, y, w, h = plot
    return x + math.log(hz / 20.0) / math.log(1000.0) * w, y + (pan + 1) / 2 * h


def parse_hover(t):
    m = re.search(r"([\d.]+)\s*(k?)Hz.*?([A-G]#?-?\d+)(?:\s*([+-]\d+)c)?.*?(L \d+%|R \d+%|C)\s*$", t)
    if not m:
        return None
    hz = float(m.group(1)) * (1000 if m.group(2) else 1)
    p = m.group(5)
    pan = 0.0 if p == "C" else (-1 if p[0] == "L" else 1) * int(p[2:-1]) / 100
    return hz, m.group(3), pan


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default=None)
    ap.add_argument("--wheel", action="store_true")
    ap.add_argument("--fracs", default="0.65/0.85")
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    cache = os.path.join(a.work, "cache-empty")
    os.makedirs(cache, exist_ok=True)
    app = fe.App(a.exe, cache)
    fr = tuple(map(float, a.fracs.split("/")))
    targets = fe.guitar_targets() + fe.musdb_pick()
    if a.only:
        targets = [t for t in targets if a.only.lower() in t["name"].lower()]
    out = []
    for t in targets:
        T = fe.load_target(t, a.work)
        box = fe.heard_box(T["t"], T["r"], *fr)
        tmp = tempfile.mkdtemp(prefix="real_")
        live = os.path.join(tmp, "live.json")
        env = dict(os.environ, RIFFRIDER_CACHE=cache, RIFFRIDER_DEPS=r"C:\dev\deps\riffrider")
        p = subprocess.Popen([a.exe, "--load", T["mix"], "--window-frame", "1600x900", "--isolate-panel", "open", "--isolate-live-report", live,
                              "--settings", os.path.join(tmp, "s.ini"), "--log", os.path.join(tmp, "l.log"), "--exit-after", "40"], env=env)
        rep = read_live(live, lambda r: r.get("mapPlot") and r.get("panelShown"), 30)
        row = dict(t)
        row["intendedBox"] = box
        try:
            if not rep:
                raise RuntimeError("no live report")
            time.sleep(0.8)
            plot = rep["mapPlot"]
            # the pointer readout at known points (real pointer moves)
            hover = []
            for hz, pan in ((55.0, 0.0), (440.0, -0.4), (2500.0, 0.5), (9000.0, 0.9)):
                x, y = plot_point(plot, hz, pan)
                if not wait_on_top(p.pid, x, y):
                    raise RuntimeError("covered")
                tm = now_ms()
                move(x, y)
                time.sleep(0.05)
                move(x + 1, y)
                move(x, y)
                r = read_live(live, lambda r: "Hz" in r.get("hoverReadout", ""), 5, newer=tm)
                got = parse_hover(r["hoverReadout"]) if r else None
                hover.append({"wantHz": hz, "wantPan": pan, "readout": r["hoverReadout"] if r else None,
                              "hzErr": (abs(got[0] / hz - 1) if got else None), "panErr": (abs(got[2] - pan) if got else None),
                              "note": got[1] if got else None})
            row["hover"] = hover
            # one real drag: the box
            x0, y0 = plot_point(plot, box[0], box[2])
            x1, y1 = plot_point(plot, box[1], box[3])
            if box[2] <= -1 and box[3] >= 1:   # a band over the whole width: a flat drag through the middle
                y0 = y1 = plot[1] + plot[3] / 2
            if not wait_on_top(p.pid, x0, y0):
                raise RuntimeError("covered")
            tm = now_ms()
            move(x0, y0)
            time.sleep(0.1)
            send_mouse(0x0002)
            for i in range(1, 21):
                move(x0 + (x1 - x0) * i / 20, y0 + (y1 - y0) * i / 20)
                time.sleep(0.015)
            time.sleep(0.05)
            send_mouse(0x0004)
            r = read_live(live, lambda r: not r.get("whole"), 5, newer=tm)
            got = r["box"]
            row["drawnBox"] = got
            row["actions"] = 1
            row["boxErr"] = {"lowSt": 12 * math.log2(got[0] / box[0]), "highSt": 12 * math.log2(got[1] / box[1]),
                             "panLo": got[2] - (box[2] if box[2] > -1 else -1), "panHi": got[3] - (box[3] if box[3] < 1 else 1)}
            row["readout"] = r.get("boxReadout")
            if a.wheel:
                cx, cy = plot_point(plot, (got[0] * got[1]) ** 0.5, (got[2] + got[3]) / 2)
                wait_on_top(p.pid, cx, cy)
                move(cx, cy)
                c0 = r["centerHz"]
                for d in (1,) * 5 + (-1,) * 5:
                    send_mouse(0x0800, 120 * d)
                    time.sleep(0.05)
                r2 = read_live(live, lambda q: True, 3, newer=now_ms())
                row["wheel"] = {"centerBefore": c0, "centerAfter": r2["centerHz"] if r2 else None}
        except Exception as e:
            row["error"] = str(e)
        finally:
            try:
                p.wait(timeout=60)
            except Exception:
                p.kill()
        if "drawnBox" in row:
            g = row["drawnBox"]
            res = fe.measure(app, T, [fe.spec_of(*g)], a.work)[0]
            row["gainDb"], row["keptDb"] = res
        out.append(row)
        print("%-40s %-6s drawn %s -> %s gain %s kept %s hover err max %s" % (t["name"][:40], t["kind"], [round(v, 2) for v in box],
              [round(v, 2) for v in row.get("drawnBox", [])], "%.2f" % row["gainDb"] if "gainDb" in row else "-",
              "%.2f" % row["keptDb"] if "keptDb" in row else "-",
              max((h["hzErr"] if h["hzErr"] is not None else 9) for h in row.get("hover", [{"hzErr": 9}]))), flush=True)
        json.dump(out, open(a.out, "w"), indent=1)


if __name__ == "__main__":
    main()
