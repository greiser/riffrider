"""Startup and song-switch frame check (dev-only; never shipped).

Every run uses a PRIVATE cache (RIFFRIDER_CACHE) and a PRIVATE settings file (--settings) and passes --exit-after,
so the user's own settings, song list and %LOCALAPPDATA%\\RiffRider are never read or written.

  prepare   private song folder (hard links / copies of the test media), settings files with song lists of
            0, 1, 12 and 60 songs (some songs with cached stems, one file missing), the last song to reopen
  run       launch a build under framecap (every desktop frame, scaled down, with the app's top-level windows)
            cold (a fresh private cache) and warm (the same cache again), for each list size and window size
  analyze   per frame: splash shown, main window shown, main window identical to its settled frame outside the
            documented in-place indicator areas, unpainted areas (large uniform regions where the settled frame
            has content); times to splash / main window / settled
  switch    real mouse clicks on song list rows (SendInput) while framecap records: half-painted frames, the
            in-place loading indicator for a switch over 300 ms
  sheet     contact sheets (every 4th frame from launch until settled, its time under it) for a blind comparison

usage:
  python -I startup_check.py prepare --work <dir> --exe <any riffrider.exe>
  python -I startup_check.py run --work <dir> --exe <exe> --tag ours [--new] --framecap <framecap.exe> [--sizes 0,1,12,60]
         [--windows 1600x900,1280x720] [--runs 3]
  python -I startup_check.py analyze --work <dir> --tag ours --out <json>
  python -I startup_check.py switch --work <dir> --exe <exe> --framecap <framecap.exe> --out <json>
  python -I startup_check.py sheet --work <dir> --run <run dir> --png <file>
"""
import argparse
import ctypes
import glob
import json
import os
import shutil
import subprocess
import sys
import time

import numpy as np

MEDIA = r"C:\dev\deps\riffrider\media"
SONGS = os.path.join(MEDIA, "sections", "audio")
STEM_SONG = "1235.mp3"   # its stems are copied into each private cache (stems-src/<hash>)
# documented in-place indicators: what may change in the main window after it is shown (see ARCHITECTURE.md,
# "Startup"); the app reports their screen rects in --startup-report (`indicators`)


def sh(cmd, env=None, timeout=600):
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
    return p.returncode, p.stdout + p.stderr


def private_env(work, cache):
    env = dict(os.environ)
    env["RIFFRIDER_CACHE"] = cache
    env.pop("RIFFRIDER_SETTINGS", None)
    return env


# ---------------------------------------------------------------- prepare

def prepare(a):
    work = os.path.abspath(a.work)
    songs_dir = os.path.join(work, "songs")
    os.makedirs(songs_dir, exist_ok=True)
    names = sorted(os.listdir(SONGS))
    # 60 songs: 57 different files, 2 more names of the song with stems (3 with stems), 1 that goes missing
    plan = []
    for i, n in enumerate(n for n in names if n != STEM_SONG):
        if len(plan) >= 56:
            break
        plan.append((f"song{len(plan) + 1:02d}-{n}", n))
    plan.insert(3, ("stems-a-" + STEM_SONG, STEM_SONG))
    plan.insert(7, ("stems-b-" + STEM_SONG, STEM_SONG))
    plan.insert(10, ("stems-c-" + STEM_SONG, STEM_SONG))
    plan.insert(5, ("missing-" + names[0], names[0]))
    plan = plan[:60]
    paths = []
    for dst, src in plan:
        p = os.path.join(songs_dir, dst)
        if not os.path.exists(p):
            try:
                os.link(os.path.join(SONGS, src), p)
            except OSError:
                shutil.copyfile(os.path.join(SONGS, src), p)
        paths.append(p)
    lists = {}
    for n in (0, 1, 12, 60):
        sel = paths[:n]
        settings = os.path.join(work, f"settings-{n}.ini")
        if os.path.exists(settings):
            os.remove(settings)
        lines = [f"add {p}" for p in sel]
        # the last song: a normal song (not the one going missing); opened last, so it is the most recent file and
        # the song a start reopens
        last = None
        if sel:
            last = next(p for p in reversed(sel) if "missing-" not in p)
            lines.append(f"open {last}")
        script = os.path.join(work, f"make-{n}.txt")
        with open(script, "w", encoding="utf-8") as f:
            f.write("\n".join(lines) + "\n")
        cache = os.path.join(work, "cache-prepare")
        rc, out = sh([a.exe, "--settings", settings, "--no-audio", "--library-script", "@" + script,
                      "--exit-after", "0.3", "--log", os.path.join(work, f"make-{n}.log")], env=private_env(work, cache))
        lists[n] = {"settings": settings, "songs": sel, "last": last, "exit": rc}
        print(f"settings-{n}: {len(sel)} songs, last {last and os.path.basename(last)}, exit {rc}")
    # the missing file: in the lists, then gone
    for p in paths:
        if "missing-" in os.path.basename(p) and os.path.exists(p):
            os.remove(p)
    # stems template: the stem song's cached stems (copied into every fresh cache)
    with open(os.path.join(work, "lists.json"), "w", encoding="utf-8") as f:
        json.dump(lists, f, indent=1)


def fresh_cache(work, name):
    cache = os.path.join(work, "caches", name)
    if os.path.exists(cache):
        shutil.rmtree(cache)
    os.makedirs(os.path.join(cache, "stems"))
    src = os.path.join(work, "stems-src")
    for h in os.listdir(src):
        shutil.copytree(os.path.join(src, h), os.path.join(cache, "stems", h))
    return cache


# ---------------------------------------------------------------- run

def capture(framecap, out, cmd, env, seconds):
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    p = subprocess.run([framecap, "--out", out, "--scale", "2", "--seconds", str(seconds), "--tail-ms", "300", "--"] + cmd,
                       env=env, capture_output=True, text=True, timeout=seconds + 60)
    return p.returncode, p.stdout + p.stderr


def capture_valid(framecap, out, cmd, env, seconds, tries=3, before=None):
    """capture + analyze_run, again (up to `tries`) while the run is not valid (another window in the way)."""
    res = None
    for attempt in range(tries):
        if before:
            before()
        rc, txt = capture(framecap, out, cmd, env, seconds)
        res = analyze_run(out, write=True)
        if res.get("valid", True):
            break
        print(f"   not valid ({res.get('invalid')}), again")
    return res


def app_cmd(a, lst, out, window, new):
    cmd = [a.exe, "--settings", lst["settings"] + ".run", "--window-frame", window, "--log", os.path.join(out, "app.log")]
    if new:
        cmd += ["--startup", "--startup-report", os.path.join(out, "startup.json")]
    elif lst["last"]:
        cmd += ["--load", lst["last"]]   # the reference build does not reopen a song: it gets the song to show
    cmd += ["--exit-after", str(a.exit_after)]
    if a.no_audio:
        cmd += ["--no-audio"]
    return cmd


def run(a):
    work = os.path.abspath(a.work)
    lists = json.load(open(os.path.join(work, "lists.json"), encoding="utf-8"))
    sizes = [s for s in a.sizes.split(",")]
    for size in sizes:
        lst = lists[size]
        for window in a.windows.split(","):
            for r in range(1, a.runs + 1):
                cache = None
                for kind in ("cold", "warm"):
                    name = f"{a.tag}-n{size}-{window}-{kind}-{r}"
                    out = os.path.join(work, "runs", name)
                    if kind == "cold":
                        cache = fresh_cache(work, f"{a.tag}-{size}-{window}-{r}")
                    for attempt in range(3):   # a run whose backdrop did not get the foreground is done again
                        if kind == "cold" and attempt > 0:
                            cache = fresh_cache(work, f"{a.tag}-{size}-{window}-{r}")
                        shutil.copyfile(lst["settings"], lst["settings"] + ".run")   # the run may save; the list stays
                        cmd = app_cmd(a, lst, out, window, a.new)
                        rc, txt = capture(a.framecap, out, cmd, private_env(work, cache), a.exit_after + 15)
                        print(f"{name}: {txt.strip()}")
                        res = analyze_run(out, write=True)
                        if res.get("valid", True):
                            break
                        print(f"{name}: not valid ({res.get('invalid')}), again")
                    # the frames (up to ~0.5 GB a run) are kept for the contact sheets only: 12 songs, 1600x900, run 1
                    if not (size == "12" and window == "1600x900" and r == 1) and not os.environ.get("STARTUP_KEEP_FRAMES"):
                        try:
                            os.remove(os.path.join(out, "frames.bin"))
                        except OSError:
                            pass
                shutil.rmtree(cache, ignore_errors=True)


# ---------------------------------------------------------------- analyze

def load_run(out):
    meta = json.load(open(os.path.join(out, "meta.json")))
    idx = [json.loads(l) for l in open(os.path.join(out, "index.jsonl"), encoding="utf-8") if l.strip()]
    frames = np.memmap(os.path.join(out, "frames.bin"), dtype=np.uint8, mode="r",
                       shape=(meta["frames"], meta["h"], meta["w"], 3))
    rep = None
    rp = os.path.join(out, "startup.json")
    for _ in range(20):   # the app may be replacing it right now
        if not os.path.exists(rp):
            break
        try:
            rep = json.load(open(rp, encoding="utf-8"))
            break
        except (ValueError, PermissionError):
            time.sleep(0.05)
    return meta, idx, frames, rep


def app_windows(entry):
    main = splash = None
    for w in entry["wins"]:
        if w["w"] < 100 or w["h"] < 60 or w["iconic"]:
            continue
        if w["cls"] == "RiffRiderSplash":
            splash = w
        elif "RiffRider" in w["title"] and w["w"] >= 600:
            main = w
    return main, splash


IGNORE_ABOVE = {"Shell_TrayWnd", "Shell_SecondaryTrayWnd", "Progman", "WorkerW", "tooltips_class32", "SysShadow"}


def occluded(entry, rect):
    """Another program's window above ours over `rect` (then the frame shows it, not the app)."""
    if not rect:
        return False
    x0, y0, x1, y1 = rect["x"], rect["y"], rect["x"] + rect["w"], rect["y"] + rect["h"]
    for w in entry.get("above", []):
        if w["cls"] in IGNORE_ABOVE:
            continue
        if w["x"] < x1 and w["x"] + w["w"] > x0 and w["y"] < y1 and w["y"] + w["h"] > y0:
            return True
    return False


def crop(frame, w, scale, H, W):
    x0, y0 = max(0, w["x"] // scale), max(0, w["y"] // scale)
    x1, y1 = min(W, (w["x"] + w["w"]) // scale), min(H, (w["y"] + w["h"]) // scale)
    return frame[y0:y1, x0:x1], (x0, y0, x1, y1)


def indicator_mask(rep, box, scale, shape):
    m = np.zeros(shape[:2], dtype=bool)
    if not rep:
        return m
    x0, y0 = box[0], box[1]
    for r in rep.get("indicators", []):
        rx0, ry0 = r["x"] // scale - x0, r["y"] // scale - y0
        rx1, ry1 = (r["x"] + r["w"] + scale - 1) // scale - x0, (r["y"] + r["h"] + scale - 1) // scale - y0
        m[max(0, ry0 - 1):max(0, ry1 + 1), max(0, rx0 - 1):max(0, rx1 + 1)] = True
    return m


def uniform_blocks(img, ref, bs=16):
    """Blocks of bs x bs that are one flat color in img while ref has content there (unpainted)."""
    h, w = img.shape[:2]
    n = 0
    hb, wb = h // bs, w // bs
    if hb == 0 or wb == 0:
        return 0
    a = img[:hb * bs, :wb * bs].astype(np.int16).reshape(hb, bs, wb, bs, 3)
    b = ref[:hb * bs, :wb * bs].astype(np.int16).reshape(hb, bs, wb, bs, 3)
    flat = (a.max(axis=(1, 3)) - a.min(axis=(1, 3))).max(axis=-1) <= 2
    content = (b.max(axis=(1, 3)) - b.min(axis=(1, 3))).max(axis=-1) >= 24
    return int((flat & content).sum())


def analyze_run(out, write=False):
    meta, idx, frames, rep = load_run(out)
    scale, H, W = meta["scale"], meta["h"], meta["w"]
    exit_ms = meta["exitMs"]
    mains = [app_windows(e) for e in idx]
    present = [i for i, (m, s) in enumerate(mains) if m and not m["cloaked"]]
    res = {"run": os.path.basename(out), "frames": len(idx), "exitMs": exit_ms, "exitCode": meta["exitCode"]}
    # valid: the backdrop had the foreground (so the app came to the front over it), and a splash the app reports was
    # seen on screen
    res["valid"] = bool(meta.get("foreground", True))
    if not res["valid"]:
        res["invalid"] = "backdrop not in the foreground"
    # splash: shown, painted (its rect differs from the frame before launch)
    sp = [i for i, (m, s) in enumerate(mains) if s and not s["cloaked"]]
    t_splash = None
    for i in sp:
        img, box = crop(frames[i], mains[i][1], scale, H, W)
        before, _ = crop(frames[0], mains[i][1], scale, H, W)
        if img.size and np.abs(img.astype(np.int16) - before.astype(np.int16)).max() > 30:
            t_splash = idx[i]["t"]
            break
    res["splashMs"] = t_splash
    res["splashFrames"] = len(sp)
    # the process object exists `createdMs` after CreateProcess was called (a first run of a new exe: the antivirus
    # scan sits in between); times from launch count from the call
    if sp and t_splash is None and res["valid"]:
        res["valid"] = False
        res["invalid"] = "the app's splash was never seen on screen (covered?)"
    occ = [i for i, (m, s) in enumerate(mains) if occluded(idx[i], m or s)]
    if occ and res["valid"]:
        res["valid"] = False
        res["invalid"] = f"another program's window covered ours in {len(occ)} frames (from {idx[occ[0]]['t']:.0f} ms)"
    res["createdMs"] = meta.get("createdMs")
    if t_splash is not None and meta.get("createdMs") is not None:
        res["splashFromProcessMs"] = t_splash - meta["createdMs"]
    if not present:
        res["mainMs"] = None
        return res
    first = present[0]
    last = present[-1]
    # settled = the window as it was just before it started closing (--exit-after; closing fades it out over
    # ~250 ms before the window goes): the last frame recorded at least 400 ms before its last frame on screen
    settled_i = first
    for i in reversed(present):
        if idx[i]["t"] <= idx[last]["t"] - 400:
            settled_i = i
            break
    mw = mains[settled_i][0]
    ref, box = crop(frames[settled_i], mw, scale, H, W)

    # On screen = composed: its caption buttons (the title bar's right end) are there as in the settled frame (the
    # windows list is read when a frame arrives; the compositor may still show the frame before).
    def on_screen(i):
        img, _ = crop(frames[i], mains[i][0], scale, H, W)
        if img.shape != ref.shape:
            return True
        cap_h = max(4, 28 // scale)
        cap_w = min(img.shape[1], 150 // scale)
        a, b = img[:cap_h, -cap_w:].astype(np.int16), ref[:cap_h, -cap_w:].astype(np.int16)
        return float(np.abs(a - b).mean()) < 8
    present = [i for i in present if i > settled_i or on_screen(i)]
    if not present:
        res["mainMs"] = None
        return res
    first = present[0]
    res["mainMs"] = idx[first]["t"]
    res["window"] = {k: mw[k] for k in ("x", "y", "w", "h")}
    bad, unpainted, moved, per = [], [], [], []
    settled_at = None
    for i in present:
        if i > settled_i:
            break
        m = mains[i][0]
        if (m["x"], m["y"], m["w"], m["h"]) != (mw["x"], mw["y"], mw["w"], mw["h"]):
            moved.append(i)
            bad.append(i)
            per.append({"i": i, "t": idx[i]["t"], "diff": 1.0, "rectChanged": True})
            continue
        img, _ = crop(frames[i], m, scale, H, W)
        d = np.abs(img.astype(np.int16) - ref.astype(np.int16)).max(axis=-1) > 24
        ind = indicator_mask(rep, box, scale, d.shape)
        outside = d & ~ind
        frac = float(outside.mean())
        u = uniform_blocks(img, ref)
        per.append({"i": i, "t": idx[i]["t"], "diff": frac, "diffInd": float((d & ind).mean()), "unpainted": u})
        if outside.sum() > 40:   # > 40 half-res pixels outside the indicator areas
            bad.append(i)
            if u > 0:
                unpainted.append(i)
        # settled: from this frame on within 40 half-res pixels of the final frame (single pixels of noise allowed)
        if int(d.sum()) <= 40:
            if settled_at is None:
                settled_at = idx[i]["t"]
        else:
            settled_at = None
    res.update({"badFrames": len(bad), "unpaintedFrames": len(unpainted), "movedFrames": len(moved),
                "framesWithMain": len([i for i in present if i <= settled_i]), "settledMs": settled_at,
                "firstBad": [per[k] for k in range(len(per)) if per[k]["i"] in bad][:5]})
    # frame rate while things change (launch .. settled): the largest gap between recorded frames
    ts = [e["t"] for e in idx if e["t"] <= (settled_at or idx[settled_i]["t"]) + 50]
    gaps = np.diff(ts) if len(ts) > 1 else np.array([0])
    res["maxGapMs"] = float(gaps.max()) if len(gaps) else 0
    if rep:
        res["report"] = {k: rep.get(k) for k in ("splashShownMs", "mainShownMs", "decodeMs", "songMs", "deferred", "waitedFor",
                                                 "layoutChangesAfterShow", "message", "song")}
    if write:
        json.dump({"result": res, "perFrame": per}, open(os.path.join(out, "analysis.json"), "w"), indent=1)
        print("   splash %s ms, main %s ms, settled %s ms, bad %d / %d (unpainted %d, moved %d), max gap %.0f ms" % (
            res["splashMs"] and round(res["splashMs"]), round(res["mainMs"]), settled_at and round(settled_at),
            res["badFrames"], res["framesWithMain"], res["unpaintedFrames"], res["movedFrames"], res["maxGapMs"]))
    return res


def analyze(a):
    work = os.path.abspath(a.work)
    rows = []
    for out in sorted(glob.glob(os.path.join(work, "runs", a.tag + "-*"))):
        if os.path.exists(os.path.join(out, "meta.json")):
            rows.append(analyze_run(out))
    json.dump(rows, open(a.out, "w"), indent=1)
    print(f"{len(rows)} runs -> {a.out}")


# ---------------------------------------------------------------- summary (ours against the reference build)

def summary(a):
    work = os.path.abspath(a.work)
    rows, invalid = {}, []
    for tag in (a.ours, a.ref):
        for out in sorted(glob.glob(os.path.join(work, "runs", tag + "-n*"))):
            p = os.path.join(out, "analysis.json")
            if not os.path.exists(p):
                continue
            an = json.load(open(p))
            r = an["result"]
            # settled from the per-frame differences: from this frame on within 40 half-res pixels of the final frame
            if r.get("window") and an.get("perFrame"):
                npx = (r["window"]["w"] // 2) * (r["window"]["h"] // 2)
                st = None
                for fr in an["perFrame"]:
                    n_px = (fr.get("diff", 0) + fr.get("diffInd", 0)) * npx
                    st = (st if st is not None else fr["t"]) if n_px <= 40 else None
                r["settledMs"] = st
            name = os.path.basename(out)
            _, n, window, kind, run_no = name.split("-")[-5:] if name.count("-") >= 4 else (None,) * 5
            if not r.get("valid", True):   # another window covered it: not counted (listed)
                invalid.append(name)
                continue
            rows.setdefault((tag, n, window, kind), []).append(r)
    med = lambda v: float(np.median(v)) if v else None
    table, checks = [], {"splashOver300": [], "badFrames": 0, "unpaintedFrames": 0, "layoutChanges": 0,
                         "mainOverDecodePlus1500": [], "mainOverRefSettledPlus500": [], "invalidRuns": invalid}
    for (tag, n, window, kind), rs in sorted(rows.items()):
        rec = {"build": tag, "songs": n[1:], "window": window, "kind": kind, "runs": len(rs),
               "valid": sum(1 for r in rs if r.get("valid", True)),
               "splashMs": [r.get("splashMs") for r in rs], "splashFromProcessMs": [r.get("splashFromProcessMs") for r in rs],
               "createdMs": [r.get("createdMs") for r in rs],
               "mainMs": [r.get("mainMs") for r in rs], "settledMs": [r.get("settledMs") for r in rs],
               "badFrames": [r.get("badFrames") for r in rs], "unpaintedFrames": [r.get("unpaintedFrames") for r in rs],
               "framesWithMain": [r.get("framesWithMain") for r in rs]}
        reps = [r.get("report") or {} for r in rs]
        if tag == a.ours:
            # the song's decode, from the launch (the app reports ms since its process was created)
            dec = [(rep.get("decodeEndMs") or 0) + (r.get("createdMs") or 0) if rep.get("decodeEndMs") else None for rep, r in zip(reps, rs)]
            rec["decodeEndFromLaunchMs"] = dec
            rec["deferred"] = [rep.get("deferred") for rep in reps]
            rec["layoutChangesAfterShow"] = [rep.get("layoutChangesAfterShow") for rep in reps]
            for r, d, rep in zip(rs, dec, reps):
                if not r.get("valid", True):
                    checks["invalidRuns"].append(r["run"])
                    continue
                if r.get("splashMs") is None or r["splashMs"] > 300:
                    checks["splashOver300"].append([r["run"], r.get("splashMs"), r.get("splashFromProcessMs")])
                checks["badFrames"] += r.get("badFrames") or 0
                checks["unpaintedFrames"] += r.get("unpaintedFrames") or 0
                checks["layoutChanges"] += rep.get("layoutChangesAfterShow") or 0
                if d is not None and r.get("mainMs") is not None and r["mainMs"] > d + 1500:
                    checks["mainOverDecodePlus1500"].append([r["run"], r["mainMs"], d])
            refs = rows.get((a.ref, n, window, kind), [])
            ref_settled = med([(r.get("settledMs") or r.get("mainMs")) for r in refs if (r.get("settledMs") or r.get("mainMs"))])
            rec["refSettledMedianMs"] = ref_settled
            if ref_settled is not None and med([r["mainMs"] for r in rs if r.get("mainMs")]) > ref_settled + 500:
                checks["mainOverRefSettledPlus500"].append([n, window, kind, med([r["mainMs"] for r in rs if r.get("mainMs")]), ref_settled])
        table.append(rec)
    out = {"checks": checks, "table": table}
    json.dump(out, open(a.out, "w"), indent=1)
    print(json.dumps(checks, indent=1))
    for rec in table:
        f = lambda v: "/".join("-" if x is None else f"{x:.0f}" for x in v)
        print(f"{rec['build']:5} n{rec['songs']:>2} {rec['window']:9} {rec['kind']:4} splash {f(rec['splashMs']):>16} main {f(rec['mainMs']):>16} "
              f"settled {f(rec['settledMs']):>16} bad {f(rec['badFrames'])} unpainted {f(rec['unpaintedFrames'])}")


# ---------------------------------------------------------------- another program's startup (a reference)

def pid_windows(pid):
    user32 = ctypes.windll.user32
    found = []
    proto = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def cb(h, _):
        p = ctypes.c_ulong()
        user32.GetWindowThreadProcessId(h, ctypes.byref(p))
        if p.value == pid and user32.IsWindowVisible(h):
            found.append(h)
        return True
    user32.EnumWindows(proto(cb), 0)
    return found


def other(a):
    """Startup frames of any program (no command line of ours): launched under framecap for --seconds, then closed
    (WM_CLOSE to its windows). Its largest window is the main window."""
    out = os.path.abspath(a.out_dir)
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    p = subprocess.run([a.framecap, "--out", out, "--scale", "2", "--seconds", str(a.seconds), "--"] + [a.exe],
                       capture_output=True, text=True, timeout=a.seconds + 60)
    meta = json.load(open(os.path.join(out, "meta.json")))
    pid = meta["pid"]
    for h in pid_windows(pid):
        ctypes.windll.user32.PostMessageW(ctypes.c_void_p(h), 0x0010, 0, 0)   # WM_CLOSE
    closed = False
    for _ in range(100):
        if not pid_windows(pid):
            closed = True
            break
        time.sleep(0.1)
    res = analyze_other(out)
    res["closedByWmClose"] = closed
    json.dump(res, open(os.path.join(out, "analysis.json"), "w"), indent=1)
    print(json.dumps({k: res[k] for k in res if k != "perFrame"}))


def analyze_other(out):
    meta = json.load(open(os.path.join(out, "meta.json")))
    idx = [json.loads(l) for l in open(os.path.join(out, "index.jsonl"), encoding="utf-8") if l.strip()]
    frames = np.memmap(os.path.join(out, "frames.bin"), dtype=np.uint8, mode="r", shape=(meta["frames"], meta["h"], meta["w"], 3))
    scale, H, W = meta["scale"], meta["h"], meta["w"]
    big = lambda e: max((w for w in e["wins"] if w["w"] >= 100 and w["h"] >= 60 and not w["cloaked"]), key=lambda w: w["w"] * w["h"], default=None)
    wins = [big(e) for e in idx]
    shown = [i for i, w in enumerate(wins) if w]
    res = {"frames": len(idx), "valid": bool(meta.get("foreground", True)), "createdMs": meta.get("createdMs")}
    if not shown:
        res["firstWindowMs"] = None
        return res
    last = shown[-1]
    settled_i = last
    ref_w = wins[last]
    ref, _ = crop(frames[last], ref_w, scale, H, W)
    res["firstWindowMs"] = idx[shown[0]]["t"]
    res["window"] = {k: ref_w[k] for k in ("x", "y", "w", "h")}
    windows_seen = []
    for i in shown:
        k = (wins[i]["cls"], wins[i]["w"], wins[i]["h"])
        if not windows_seen or windows_seen[-1]["key"] != list(k):
            windows_seen.append({"key": list(k), "fromMs": idx[i]["t"]})
    res["windowsSeen"] = windows_seen   # e.g. a splash, then the main window
    # the main window: frames with the final window's size; each compared with the last such frame
    same = [i for i in shown if (wins[i]["w"], wins[i]["h"], wins[i]["cls"]) == (ref_w["w"], ref_w["h"], ref_w["cls"])]
    occ = [i for i in shown if occluded(idx[i], wins[i])]
    if occ:
        res["valid"] = False
        res["invalid"] = f"another program's window covered it in {len(occ)} frames"
    bad, unpainted, settled_at = 0, 0, None
    per = []
    for i in same:
        img, _ = crop(frames[i], wins[i], scale, H, W)
        if img.shape != ref.shape:
            continue
        d = np.abs(img.astype(np.int16) - ref.astype(np.int16)).max(axis=-1) > 24
        n = int(d.sum())
        u = uniform_blocks(img, ref)
        per.append({"t": idx[i]["t"], "diff": n, "unpainted": u})
        if n > 40:
            bad += 1
            unpainted += 1 if u else 0
            settled_at = None
        elif settled_at is None:
            settled_at = idx[i]["t"]
    res.update({"mainFirstMs": idx[same[0]]["t"] if same else None, "framesWithMain": len(same), "badFrames": bad,
                "unpaintedFrames": unpainted, "settledMs": settled_at, "perFrame": per})
    return res


# ---------------------------------------------------------------- failure cases, --no-splash

def cases(a):
    """A start whose song is gone, one with a corrupt settings file, and --no-splash: the window still opens (with a
    message for the first two), every frame of it final."""
    import re
    work = os.path.abspath(a.work)
    lists = json.load(open(os.path.join(work, "lists.json"), encoding="utf-8"))
    lst = lists["12"]
    base = open(lst["settings"], encoding="utf-8").read()
    missing = next(p for p in lst["songs"] if "missing-" in p)
    out_all = {}
    for name in ("missing-song", "corrupt-settings", "no-splash"):
        settings = os.path.join(work, f"case-{name}.ini")
        if name == "corrupt-settings":   # a settings file cut short and overwritten with garbage
            with open(settings, "wb") as f:
                f.write(base.encode("utf-8")[:300] + bytes(range(256)) * 4 + b"\n[library\nsong0=\x00\x01\n")
        else:
            text = base
            if name == "missing-song":   # the song open last time: the file that is gone
                cur = "current=" + missing.replace("\\", "\\\\")
                text = re.sub(r"(?m)^current=.*$", lambda m: cur, base) if re.search(r"(?m)^current=", base) else \
                    base.replace("[library]\n", "[library]\n" + cur + "\n", 1)
            with open(settings, "w", encoding="utf-8") as f:
                f.write(text)
        out = os.path.join(work, "runs", f"{a.tag}-case-{name}")
        cache = fresh_cache(work, f"{a.tag}-case")
        cmd = [a.exe, "--settings", settings, "--startup", "--startup-report", os.path.join(out, "startup.json"), "--window-frame",
               "1600x900", "--log", os.path.join(out, "app.log"), "--no-audio", "--exit-after", "3"]
        if name == "no-splash":
            cmd.insert(3, "--no-splash")
        res = capture_valid(a.framecap, out, cmd, private_env(work, cache), 30)
        rep = res.get("report") or {}
        out_all[name] = {"exit": res.get("exitCode"), "splashMs": res.get("splashMs"), "mainMs": res.get("mainMs"),
                         "badFrames": res.get("badFrames"), "message": rep.get("message"), "song": rep.get("song")}
        print(name, json.dumps(out_all[name]))
        shutil.rmtree(cache, ignore_errors=True)
    json.dump(out_all, open(a.out, "w"), indent=1)


# ---------------------------------------------------------------- song switches with the real mouse

SWITCH_ROWS = [2, 12, 3, 4, 2, 5, 12, 7, 8, 3]   # 1-based rows of the 12-song list; 2: a 7-minute song, not in memory


def qpc():
    v = ctypes.c_int64()
    ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(v))
    return v.value


def visible_rect(hwnd):
    r = (ctypes.c_long * 4)()
    if ctypes.windll.dwmapi.DwmGetWindowAttribute(ctypes.c_void_p(hwnd), 9, ctypes.byref(r), 16) != 0:
        ctypes.windll.user32.GetWindowRect(ctypes.c_void_p(hwnd), ctypes.byref(r))
    return r[0], r[1], r[2] - r[0], r[3] - r[1]


def image_of(pid):
    k = ctypes.windll.kernel32
    h = k.OpenProcess(0x1000, False, pid)
    if not h:
        return ""
    buf = ctypes.create_unicode_buffer(1024)
    n = ctypes.c_ulong(1024)
    k.QueryFullProcessImageNameW(h, 0, buf, ctypes.byref(n))
    k.CloseHandle(h)
    return buf.value


def find_main_window(exe=None):
    """The main window of the app started from `exe` (other RiffRider windows on the screen are not ours)."""
    found = []
    user32 = ctypes.windll.user32
    proto = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)

    def cb(h, _):
        if user32.IsWindowVisible(h):
            buf = ctypes.create_unicode_buffer(256)
            user32.GetWindowTextW(h, buf, 255)
            cls = ctypes.create_unicode_buffer(128)
            user32.GetClassNameW(h, cls, 127)
            if "RiffRider" in buf.value and cls.value == "wxWindowNR":
                p = ctypes.c_ulong()
                user32.GetWindowThreadProcessId(ctypes.c_void_p(h), ctypes.byref(p))
                if exe is None or os.path.normcase(image_of(p.value)) == os.path.normcase(os.path.abspath(exe)):
                    found.append(h)
        return True
    user32.EnumWindows(proto(cb), 0)
    return found[0] if found else None


def window_pid_at(x, y):
    user32 = ctypes.windll.user32
    user32.WindowFromPoint.restype = ctypes.c_void_p
    user32.GetAncestor.restype = ctypes.c_void_p
    h = user32.WindowFromPoint(ctypes.wintypes.POINT(int(x), int(y)))
    root = user32.GetAncestor(ctypes.c_void_p(h), 2) if h else None
    p = ctypes.c_ulong()
    if root:
        user32.GetWindowThreadProcessId(ctypes.c_void_p(root), ctypes.byref(p))
    return p.value


def click_at(x, y, pid=None):
    """A real click, only when the window there belongs to `pid` (never into another program's window); None = skipped."""
    import ctypes.wintypes  # noqa: F401
    for _ in range(50):
        if pid is None or window_pid_at(x, y) == pid:
            break
        time.sleep(0.1)
    else:
        return None
    user32 = ctypes.windll.user32
    user32.SetCursorPos(int(x), int(y))
    time.sleep(0.04)
    t = qpc()
    user32.mouse_event(0x0002, 0, 0, 0, 0)   # left down
    time.sleep(0.03)
    user32.mouse_event(0x0004, 0, 0, 0, 0)   # left up
    return t


def switch(a):
    ctypes.windll.user32.SetProcessDpiAwarenessContext(ctypes.c_void_p(-4))
    work = os.path.abspath(a.work)
    lists = json.load(open(os.path.join(work, "lists.json"), encoding="utf-8"))
    lst = lists["12"]
    out = os.path.join(work, "runs", a.tag + "-switch")
    if os.path.exists(out):
        shutil.rmtree(out)
    os.makedirs(out)
    cache = fresh_cache(work, a.tag + "-switch")
    shutil.copyfile(lst["settings"], lst["settings"] + ".run")
    rep = os.path.join(out, "startup.json")
    cmd = [a.exe, "--settings", lst["settings"] + ".run", "--window-frame", "1600x900", "--log", os.path.join(out, "app.log"), "--no-audio"]
    cmd += (["--startup", "--startup-report", rep] if a.new else ["--load", lst["last"]]) + ["--exit-after", "90"]
    stop = os.path.join(out, "stop")
    fc = subprocess.Popen([a.framecap, "--out", out, "--scale", "2", "--seconds", "120", "--stop-file", stop, "--"] + cmd,
                          env=private_env(work, cache), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(7)   # started and settled (the reference build: its list and waveform filled)
    h = find_main_window(a.exe)
    if not h:
        raise SystemExit("no main window")
    wx, wy, ww, wh = visible_rect(h)
    pidv = ctypes.c_ulong()
    ctypes.windll.user32.GetWindowThreadProcessId(ctypes.c_void_p(h), ctypes.byref(pidv))
    pid = pidv.value
    geo_path = os.path.join(work, "switch-geometry.json")
    if a.new:   # the rows' places in the window (the reference build has the same layout: its rows are where ours are)
        for _ in range(40):   # the app replaces it every 250 ms
            try:
                r = json.load(open(rep, encoding="utf-8"))
                break
            except (ValueError, PermissionError):
                time.sleep(0.05)
        geo = {"rows": {str(x["i"]): [x["rect"]["x"] - wx, x["rect"]["y"] - wy, x["rect"]["w"], x["rect"]["h"]]
                        for x in r["rows"] if x["rect"]},
               "areas": [[x["name"], x["x"] - wx, x["y"] - wy, x["w"], x["h"]] for x in r["areas"]],
               "waveform": [r["waveform"]["x"] - wx, r["waveform"]["y"] - wy, r["waveform"]["w"], r["waveform"]["h"]]}
        json.dump(geo, open(geo_path, "w"), indent=1)
    geo = json.load(open(geo_path))
    clicks = []
    for row in SWITCH_ROWS:
        rx, ry, rw, rh = geo["rows"][str(row)]
        t = click_at(wx + rx + rw // 2, wy + ry + rh // 2, pid)
        if t is None:
            print(f"row {row}: another window is over ours there; no click")
            continue
        clicks.append({"row": row, "qpc": t})
        time.sleep(0.25)
        ctypes.windll.user32.SetCursorPos(wx + ww + 40 if wx + ww + 40 < 1900 else 1910, 1070)   # away: no hover, no tool tip
        time.sleep(2.35)
    open(stop, "w").close()
    fc.wait(timeout=120)
    ctypes.windll.user32.PostMessageW(ctypes.c_void_p(h), 0x0010, 0, 0)   # WM_CLOSE: this private test instance
    json.dump({"clicks": clicks, "window": [wx, wy, ww, wh], "geometry": geo}, open(os.path.join(out, "clicks.json"), "w"), indent=1)
    shutil.rmtree(cache, ignore_errors=True)
    res = analyze_switch(out)
    json.dump(res, open(a.out, "w"), indent=1)


def analyze_switch(out):
    meta, idx, frames, rep = load_run(out)
    ck = json.load(open(os.path.join(out, "clicks.json")))
    scale = meta["scale"]
    wx, wy, ww, wh = ck["window"]
    geo = ck["geometry"]
    x0, y0, x1, y1 = wx // scale, wy // scale, (wx + ww) // scale, (wy + wh) // scale
    shape = (y1 - y0, x1 - x0)

    def mask_of(rects, pad=1):
        m = np.zeros(shape, dtype=bool)
        for (rx, ry, rw, rh) in rects:
            m[max(0, ry // scale - pad):max(0, (ry + rh) // scale + pad), max(0, rx // scale - pad):max(0, (rx + rw) // scale + pad)] = True
        return m
    areas = mask_of([a[1:] for a in geo["areas"]])
    wv = geo["waveform"]
    # the loading card: 340 x 64 DIP (100 % here) centered on the waveform
    card = mask_of([[wv[0] + wv[2] // 2 - 175, wv[1] + wv[3] // 2 - 40, 350, 80]])
    t_ms = [e["t"] for e in idx]
    tq = lambda q: (q - meta["t0Qpc"]) * 1000.0 / meta["qpcFreq"]
    img = lambda i: frames[i][y0:y1, x0:x1].astype(np.int16)
    results = []
    for k, c in enumerate(ck["clicks"]):
        tc = tq(c["qpc"])
        tn = tq(ck["clicks"][k + 1]["qpc"]) if k + 1 < len(ck["clicks"]) else t_ms[-1] + 1000
        pre_i = max([i for i in range(len(idx)) if t_ms[i] <= tc] or [0])
        span = [i for i in range(len(idx)) if tc < t_ms[i] < tn - 30]
        if not span:
            results.append({"row": c["row"], "frames": 0})
            continue
        post_i = span[-1]
        pre, post = img(pre_i), img(post_i)
        bad, card_frames, unpainted = [], [], 0
        t_post = None
        occ = sum(1 for i in span if occluded(idx[i], {"x": wx, "y": wy, "w": ww, "h": wh}))
        for i in span:
            f = img(i)
            dpre = np.abs(f - pre).max(axis=-1) > 24
            dpost = np.abs(f - post).max(axis=-1) > 24
            n_pre = int((dpre & ~card & ~areas).sum())
            n_post = int((dpost & ~areas).sum())
            if n_pre <= 40 and int((dpre & card).sum()) > 200:
                card_frames.append(t_ms[i] - tc)
            if n_post <= 40 and t_post is None:
                t_post = t_ms[i] - tc
            if n_pre > 40 and n_post > 40:
                bad.append(round(t_ms[i] - tc))
                unpainted += 1 if min(uniform_blocks(f.astype(np.uint8), post.astype(np.uint8)), uniform_blocks(f.astype(np.uint8), pre.astype(np.uint8))) > 0 else 0
        results.append({"row": c["row"], "frames": len(span), "switchMs": t_post, "badFrames": len(bad), "badAt": bad[:8],
                        "unpaintedFrames": unpainted, "cardFrames": len(card_frames),
                        "cardFirstMs": round(card_frames[0]) if card_frames else None, "coveredFrames": occ})
    summary = {"switchesCovered": [r["row"] for r in results if r.get("coveredFrames")], "switches": len(results), "badFrames": sum(r.get("badFrames", 0) for r in results),
               "over300": [r for r in results if (r.get("switchMs") or 0) > 300],
               "over300WithoutCard": [r["row"] for r in results if (r.get("switchMs") or 0) > 300 and not r.get("cardFrames")]}
    for r in results:
        print(r)
    print("bad frames:", summary["badFrames"], " switches over 300 ms without the loading card:", summary["over300WithoutCard"])
    return {"summary": summary, "switches": results, "report": {k: rep.get(k) for k in ("switch", "curtain")} if rep else None}


# ---------------------------------------------------------------- contact sheet

def sheet(a):
    from PIL import Image, ImageDraw, ImageFont
    meta, idx, frames, rep = load_run(a.run)
    res = json.load(open(os.path.join(a.run, "analysis.json")))["result"]
    scale = meta["scale"]
    end_t = max(res.get("settledMs") or 0, res["mainMs"] or 0) + 300
    pick = [i for i in range(0, len(idx)) if idx[i]["t"] >= -1 and idx[i]["t"] <= end_t][::4]
    # the region: the main window's settled rect (the splash is inside it), plus a margin
    w = res.get("window") or {"x": 0, "y": 0, "w": meta["screenW"], "h": meta["screenH"]}
    x0, y0 = max(0, w["x"] // scale - 8), max(0, w["y"] // scale - 8)
    x1, y1 = min(meta["w"], (w["x"] + w["w"]) // scale + 8), min(meta["h"], (w["y"] + w["h"]) // scale + 8)
    tw = 300
    th = int(tw * (y1 - y0) / (x1 - x0))
    cols = 6
    rows = (len(pick) + cols - 1) // cols
    img = Image.new("RGB", (cols * (tw + 8) + 8, rows * (th + 26) + 8 + 30), (40, 40, 40))
    d = ImageDraw.Draw(img)
    try:
        font = ImageFont.truetype("arial.ttf", 14)
    except OSError:
        font = ImageFont.load_default()
    d.text((8, 8), a.label, fill=(230, 230, 230), font=font)
    for k, i in enumerate(pick):
        f = np.asarray(frames[i][y0:y1, x0:x1][:, :, ::-1])
        t = Image.fromarray(f).resize((tw, th), Image.BILINEAR)
        cx, cy = 8 + (k % cols) * (tw + 8), 38 + (k // cols) * (th + 26)
        img.paste(t, (cx, cy))
        d.text((cx, cy + th + 4), f"{idx[i]['t']:.0f} ms", fill=(230, 230, 230), font=font)
    img.save(a.png)
    if a.settled:
        si = max(i for i in range(len(idx)) if idx[i]["t"] <= end_t)
        Image.fromarray(np.asarray(frames[si][y0:y1, x0:x1][:, :, ::-1])).save(a.settled)
    print(f"{len(pick)} frames -> {a.png}")


def main():
    ap = argparse.ArgumentParser()
    sub = ap.add_subparsers(dest="cmd")
    p = sub.add_parser("prepare"); p.add_argument("--work"); p.add_argument("--exe")
    p = sub.add_parser("run"); p.add_argument("--work"); p.add_argument("--exe"); p.add_argument("--tag")
    p.add_argument("--new", action="store_true"); p.add_argument("--framecap"); p.add_argument("--sizes", default="0,1,12,60")
    p.add_argument("--windows", default="1600x900,1280x720"); p.add_argument("--runs", type=int, default=3)
    p.add_argument("--exit-after", type=float, default=6.0); p.add_argument("--no-audio", action="store_true")
    p = sub.add_parser("analyze"); p.add_argument("--work"); p.add_argument("--tag"); p.add_argument("--out")
    p = sub.add_parser("switch"); p.add_argument("--work"); p.add_argument("--exe"); p.add_argument("--tag")
    p.add_argument("--new", action="store_true"); p.add_argument("--framecap"); p.add_argument("--out")
    p = sub.add_parser("summary"); p.add_argument("--work"); p.add_argument("--ours", default="ours"); p.add_argument("--ref", default="ref")
    p.add_argument("--out")
    p = sub.add_parser("other"); p.add_argument("--exe"); p.add_argument("--framecap"); p.add_argument("--out-dir")
    p.add_argument("--seconds", type=float, default=15)
    p = sub.add_parser("cases"); p.add_argument("--work"); p.add_argument("--exe"); p.add_argument("--tag")
    p.add_argument("--framecap"); p.add_argument("--out")
    p = sub.add_parser("sheet"); p.add_argument("--work"); p.add_argument("--run"); p.add_argument("--png")
    p.add_argument("--label", default=""); p.add_argument("--settled")
    a = ap.parse_args()
    {"prepare": prepare, "run": run, "analyze": analyze, "sheet": sheet, "switch": switch, "cases": cases, "other": other, "summary": summary}[a.cmd](a)


if __name__ == "__main__":
    main()
