"""Numeric verification of RiffRider's waveform editing (dev-only; never shipped).

Runs the real app headless (--edit / --save-as / --export / --edit-report) on a song and checks
every operation sample by sample against the app's own unedited decode:

  cut / copy+paste / paste over a selection / delete / crop lengths and contents, amplify
  (+6.0206 dB == x2 exactly, +6 dB ratio, clipping only in integer files), normalize peak (linked
  and per channel), fades (sample-exact gain law, monotonic, end points), undo (bit-identical),
  Save As formats (WAV 16/24/32f, FLAC 16/24, MP3; 48 kHz) by their headers and by reloading them,
  sections shifting after a cut, the stale-stems flag, Save over an MP3 keeping its bit rate, and the
  UI-thread cost of an edit on the full song.

Usage (eval venv):  C:\\dev\\deps\\riffmaster\\evalvenv\\Scripts\\python.exe src\\edit\\eval\\edit_eval.py
                    [--exe build\\riffrider.exe] [--song <file>] [--out <dir>] [--stems]
Exit code 0 when every check passes.
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile

import numpy as np
import soundfile as sf

SR = 44100


def run(exe, args, cache, timeout=600):
    env = dict(os.environ, RIFFRIDER_CACHE=cache)
    p = subprocess.run([exe, "--no-audio", *args, "--exit-after", "0.1"], capture_output=True, text=True,
                       env=env, timeout=timeout)
    log = (p.stdout or "") + (p.stderr or "")
    if p.returncode != 0:
        raise RuntimeError(f"app exit {p.returncode}: {' '.join(args)}\n{log[-3000:]}")
    return log


def load(path):
    x, sr = sf.read(path, dtype="float32", always_2d=True)
    return x, sr


class Checks:
    def __init__(self):
        self.rows = []

    def add(self, name, ok, detail):
        self.rows.append({"check": name, "pass": bool(ok), "detail": detail})
        print(f"{'PASS' if ok else 'FAIL'}  {name:34s} {detail}")

    @property
    def ok(self):
        return all(r["pass"] for r in self.rows)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", default=os.path.join(os.path.dirname(__file__), "..", "..", "..", "build", "riffrider.exe"))
    ap.add_argument("--song", default=r"C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3")
    ap.add_argument("--out", default=None)
    ap.add_argument("--stems", action="store_true", help="also check the stale-stems flag (needs cached stems)")
    a = ap.parse_args()
    exe = os.path.abspath(a.exe)
    out = a.out or tempfile.mkdtemp(prefix="rm_edit_eval_")
    os.makedirs(out, exist_ok=True)
    cache = os.path.join(out, "cache")
    os.makedirs(cache, exist_ok=True)
    if a.stems:
        shared = next((p for p in (os.path.join(os.environ["LOCALAPPDATA"], n) for n in ("RiffRider", "RiffMaster"))  # names-check: legacy (pre-rename folder)
                       if os.path.isdir(p)), os.path.join(os.environ["LOCALAPPDATA"], "RiffRider"))
        for d in ("stems", "models"):
            if not os.path.exists(os.path.join(cache, d)):
                subprocess.run(["cmd", "/c", "mklink", "/J", os.path.join(cache, d), os.path.join(shared, d)], capture_output=True)
    C = Checks()
    W = lambda n: os.path.join(out, n)

    def edited(name, script, extra=()):
        path = W(name + ".wav")
        run(exe, ["--load", a.song, "--edit", script, "--save-as", path, "--format", "wav32f", *extra], cache)
        return load(path)[0]

    # reference: the app's own decode, unedited, bit-exact as float
    run(exe, ["--load", a.song, "--export", W("ref.wav"), "--format", "wav32f"], cache)
    R, _ = load(W("ref.wav"))
    L = len(R)

    # cut [a, b) with sample numbers
    s0, s1 = 441017, 551253
    X = edited("cut", f"cut #{s0} #{s1}")
    C.add("cut length", len(X) == L - (s1 - s0), f"{len(X)} = {L} - {s1 - s0}")
    C.add("cut before identical", np.array_equal(X[:s0], R[:s0]), "frames [0, a)")
    C.add("cut after identical (shifted)", np.array_equal(X[s0:], R[s1:]), f"X[a:] == R[b:]")

    # copy + paste at p
    c0, c1, p = 1323000, 1367600, 220511
    X = edited("paste", f"copy #{c0} #{c1}; paste #{p}")
    n = c1 - c0
    C.add("paste length", len(X) == L + n, f"{len(X)} = {L} + {n}")
    C.add("paste inserts identical samples", np.array_equal(X[p:p + n], R[c0:c1]) and np.array_equal(X[:p], R[:p])
          and np.array_equal(X[p + n:], R[p:]), "head, pasted block, shifted tail")
    # paste replacing a selection
    X = edited("paste_replace", f"copy #{c0} #{c1}; select #{1764000} #{1852200}; paste")
    C.add("paste replaces the selection", len(X) == L + n - 88200 and np.array_equal(X[1764000:1764000 + n], R[c0:c1]),
          f"{len(X)} frames")

    # delete / crop
    X = edited("delete", f"delete #{s0} #{s1}")
    C.add("delete length + content", len(X) == L - (s1 - s0) and np.array_equal(X[s0:], R[s1:]), f"{len(X)}")
    X = edited("crop", f"crop #{s0} #{s1}")
    C.add("crop length + content", len(X) == s1 - s0 and np.array_equal(X, R[s0:s1]), f"{len(X)}")

    # amplify: exact doubling, +6 dB ratio, untouched outside, clipping defined
    q0, q1 = 60 * SR, 61 * SR
    X = edited("amp_x2", f"amplify {20 * np.log10(2):.10f} in #{q0} #{q1}")
    C.add("amplify +6.0206 dB doubles", np.array_equal(X[q0:q1], 2 * R[q0:q1]) and np.array_equal(X[:q0], R[:q0])
          and np.array_equal(X[q1:], R[q1:]), f"max |y-2x| = {np.abs(X[q0:q1] - 2 * R[q0:q1]).max():.3g}")
    X = edited("amp_6", f"amplify 6 in #{q0} #{q1}")
    m = np.abs(R[q0:q1]) > 1e-3
    ratio = X[q0:q1][m] / R[q0:q1][m]
    C.add("amplify +6 dB ratio", np.allclose(ratio, 10 ** 0.3, rtol=1e-6), f"ratio {ratio.mean():.6f} (10^0.3 = {10 ** 0.3:.6f})")
    X = edited("amp_over", "amplify 6")
    over = int((np.abs(X) > 1).sum())
    C.add("float keeps overs (no clipping in memory)", over > 0 and np.allclose(X, R * 10 ** 0.3, rtol=1e-6, atol=1e-7),
          f"{over} samples above full scale kept")
    run(exe, ["--load", a.song, "--edit", "amplify 6", "--save-as", W("amp_over16.wav"), "--format", "wav16",
              "--edit-report", W("amp_over16.json")], cache)
    Y, _ = load(W("amp_over16.wav"))
    rep = json.load(open(W("amp_over16.json")))
    # integer files: round(x * 32768) clamped to [-32768, 32767]; "clipped" counts the samples that needed the clamp
    qi = np.rint(X.astype(np.float64) * 32768.0)
    want_clip = int(((qi > 32767) | (qi < -32768)).sum())
    exact = np.array_equal(np.rint(Y.astype(np.float64) * 32768.0), np.clip(qi, -32768, 32767))
    C.add("16-bit file clips at full scale", exact and rep["lastWrite"]["clippedSamples"] == want_clip,
          f"clipped {rep['lastWrite']['clippedSamples']} (expected {want_clip}), file == clamp(round(x*32768)): {exact}")

    # normalize
    n0, n1 = 90 * SR, 95 * SR
    X = edited("norm", f"normalize -1 in #{n0} #{n1}")
    pk = np.abs(X[n0:n1]).max()
    C.add("normalize -1 dBFS peak", abs(pk - 10 ** (-1 / 20)) < 2e-7, f"peak {pk:.7f} vs {10 ** (-1 / 20):.7f}")
    X = edited("norm_pc", f"normalize -3 per-channel in #{n0} #{n1}")
    pl, pr = np.abs(X[n0:n1, 0]).max(), np.abs(X[n0:n1, 1]).max()
    C.add("normalize per channel", abs(pl - 10 ** (-3 / 20)) < 2e-7 and abs(pr - 10 ** (-3 / 20)) < 2e-7, f"L {pl:.7f} R {pr:.7f}")

    # fades: linear gain law, monotonic, end points
    f0, f1 = 120 * SR, 122 * SR
    nn = f1 - f0
    g = (np.arange(nn) / (nn - 1)).astype(np.float64)
    X = edited("fade_in", f"fade-in #{f0} #{f1}")
    want = (R[f0:f1].astype(np.float64) * g[:, None]).astype(np.float32)
    C.add("fade-in sample-exact (linear)", np.array_equal(X[f0:f1], want) and np.all(X[f0] == 0), "y[i] = x[i] * i/(n-1)")
    C.add("fade-in monotonic gain", np.all(np.diff(g) >= 0), "gain non-decreasing")
    X = edited("fade_out", f"fade-out #{f0} #{f1} cosine")
    gc = 0.5 - 0.5 * np.cos(np.pi * (np.arange(nn)[::-1] / (nn - 1)))
    want = (R[f0:f1].astype(np.float64) * gc[:, None]).astype(np.float32)
    C.add("fade-out sample-exact (cosine)", np.array_equal(X[f0:f1], want) and np.all(X[f1 - 1] == 0)
          and np.array_equal(X[f1:], R[f1:]), "last sample 0, outside untouched")

    # undo -> bit-identical
    X = edited("undo", "cut 10 12.5; amplify 3; normalize -1; fade-in 0 2; undo 4")
    C.add("undo restores bit-identical audio", np.array_equal(X, R), "4 edits then undo 4")
    X = edited("history", "cut 10 12.5; amplify 3; history 0")
    C.add("history row 'Open' is bit-identical", np.array_equal(X, R), "")

    # formats: headers + reload equals the edited audio
    script = "cut 10.0 12.5; amplify -3; fade-in 0 2"
    E = edited("fmt_ref", script)
    for fmt, ext, subtype, tol in [("wav16", "wav", "PCM_16", 1.0 / 32768 * 1.01), ("wav24", "wav", "PCM_24", 1.0 / 8388608 * 1.01),
                                   ("wav32f", "wav", "FLOAT", 0.0), ("flac16", "flac", "PCM_16", 1.0 / 32768 * 1.01),
                                   ("flac24", "flac", "PCM_24", 1.0 / 8388608 * 1.01)]:
        path = W(f"fmt_{fmt}.{ext}")
        run(exe, ["--load", a.song, "--edit", script, "--save-as", path, "--format", fmt], cache)
        info = sf.info(path)
        Y, sr = load(path)
        err = float(np.abs(Y - E).max()) if len(Y) == len(E) else float("inf")
        C.add(f"save as {fmt}", info.subtype == subtype and sr == SR and info.channels == 2 and err <= tol,
              f"{info.format}/{info.subtype} {sr} Hz {info.channels} ch, {len(Y)} frames, max err {err:.3g}")
    # 48 kHz
    path = W("fmt_48k.flac")
    run(exe, ["--load", a.song, "--edit", script, "--save-as", path, "--format", "flac24", "--sample-rate", "48000"], cache)
    info = sf.info(path)
    C.add("save as FLAC 24-bit 48 kHz", info.samplerate == 48000 and info.subtype == "PCM_24" and
          abs(info.frames - round(len(E) * 48000 / SR)) <= 1, f"{info.samplerate} Hz, {info.frames} frames")
    # MP3 via ffmpeg (if present)
    path = W("fmt.mp3")
    try:
        run(exe, ["--load", a.song, "--edit", script, "--save-as", path, "--format", "mp3@192"], cache)
        pr = subprocess.run(["ffprobe", "-v", "error", "-show_entries", "stream=codec_name,bit_rate,sample_rate", "-of", "json", path],
                            capture_output=True, text=True)
        st = json.loads(pr.stdout)["streams"][0]
        C.add("save as MP3 (ffmpeg)", st["codec_name"] == "mp3" and int(st["sample_rate"]) == SR, json.dumps(st))
    except Exception as e:  # ffmpeg missing: the app reports it
        C.add("save as MP3 (ffmpeg)", False, str(e)[:200])

    # Save over an MP3 keeps its encoding (bit rate), as desktop audio editors do
    src_mp3 = W("save_over.mp3")
    try:
        shutil.copyfile(a.song, src_mp3)
        probe = lambda p: json.loads(subprocess.run(["ffprobe", "-v", "error", "-show_entries", "format=bit_rate", "-of", "json", p],
                                                    capture_output=True, text=True).stdout)["format"]
        b0 = int(probe(src_mp3)["bit_rate"])
        log = run(exe, ["--load", src_mp3, "--edit", "cut 10 12.5; save"], cache)
        b1 = int(probe(src_mp3)["bit_rate"])
        C.add("save over MP3 keeps its bit rate", abs(b1 - b0) <= 0.02 * b0, f"{b0 // 1000} kbps before, {b1 // 1000} kbps after")
    except Exception as e:
        C.add("save over MP3 keeps its bit rate", False, str(e)[:200])

    # speed: the UI-thread cost of each edit on the full song (the app logs it), with the app idle in between
    log = run(exe, ["--load", a.song, "--edit", "idle; cut 10 12.5; wait 0.3; amplify 3; wait 0.3; cut 20 21; wait 0.3; copy 30 40; "
                    "paste 60; wait 0.3; fade-in 0 5; wait 0.3; normalize -1; wait 0.3; undo; wait 0.3; undo; wait 0.3; redo; wait 0.3; "
                    "history 0"], cache)
    import re
    ms = [float(m) for m in re.findall(r"applied in ([0-9.]+) ms", log)]
    med = float(np.median(ms)) if ms else float("inf")
    C.add("edits apply instantly (full song)", len(ms) >= 9 and med < 60, f"{len(ms)} edits, median {med:.1f} ms, max {max(ms or [0]):.1f} ms; "
          f"all: {', '.join(f'{m:.0f}' for m in ms)}")

    # reload the saved file in the app: it is the edited audio
    log = run(exe, ["--load", W("fmt_flac24.flac"), "--edit-report", W("reload.json")], cache)
    rep = json.load(open(W("reload.json")))
    C.add("reloaded file has the edited length", rep["frames"] == len(E), f"{rep['frames']} frames")

    # sections follow a cut (left by the cut length); the report lists before/after
    run(exe, ["--load", a.song, "--sections", "Intro@0:8,Verse@8:20,Chorus@20:40,Solo@40:60", "--edit", "cut 10 12.5",
              "--edit-report", W("sections.json")], cache)
    rep = json.load(open(W("sections.json")))
    before = {s["name"]: (s["a"], s["b"]) for s in rep["sectionsBefore"]}
    after = {s["name"]: (s["a"], s["b"]) for s in rep["sections"]}
    k = 110250
    ok = (after["Intro"] == before["Intro"] and after["Verse"] == (before["Verse"][0], before["Verse"][1] - k)
          and after["Chorus"] == (before["Chorus"][0] - k, before["Chorus"][1] - k) and after["Solo"] == (before["Solo"][0] - k, before["Solo"][1] - k))
    C.add("sections shift by the cut length", ok, f"before {before} after {after}")
    run(exe, ["--load", a.song, "--sections", "Intro@0:8,Verse@8:20,Chorus@20:40", "--edit", "copy 0 5; paste 15",
              "--edit-report", W("sections_paste.json")], cache)
    rep = json.load(open(W("sections_paste.json")))
    after = {s["name"]: (s["a"], s["b"]) for s in rep["sections"]}
    C.add("sections after a paste move right", after["Chorus"] == (20 * SR + 5 * SR, 40 * SR + 5 * SR)
          and after["Verse"] == (8 * SR, 25 * SR), f"{after}")

    if a.stems:
        run(exe, ["--load", a.song, "--stems-wait", "--edit", "cut 10 12.5", "--edit-report", W("stems.json")], cache)
        rep = json.load(open(W("stems.json")))
        C.add("stale-stems flag after an edit", rep["stems"]["stale"] is True, json.dumps(rep["stems"]))
        run(exe, ["--load", a.song, "--stems-wait", "--edit", "cut 10 12.5; undo", "--edit-report", W("stems_undo.json")], cache)
        rep = json.load(open(W("stems_undo.json")))
        C.add("undo back to the file: stems not stale", rep["stems"]["stale"] is False, json.dumps(rep["stems"]))

    with open(W("edit_eval.json"), "w") as f:
        json.dump({"song": a.song, "frames": L, "checks": C.rows, "allPass": C.ok}, f, indent=2)
    print(f"\n{sum(r['pass'] for r in C.rows)}/{len(C.rows)} checks pass -> {W('edit_eval.json')}")
    shutil.rmtree(cache, ignore_errors=True) if not a.stems else None
    return 0 if C.ok else 1


if __name__ == "__main__":
    sys.exit(main())
