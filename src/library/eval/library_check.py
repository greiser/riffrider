"""Functional check of the song list (round 8, library piece). Dev-only; never shipped.

Runs riffrider.exe with a PRIVATE cache (RIFFRIDER_CACHE) and PRIVATE settings files (--settings), so the
user's own settings, song list and %LOCALAPPDATA%\\RiffRider are never read or written, and checks:

  a1  three songs: loop, section, speed 75 %, pitch, isolate band on song 1; unsaved edits (with undo /
      redo history) on song 2; switch 1 -> 2 -> 3 -> 1 -> 2: every per-song state and the edit with its
      history intact
  a2  switch-back time of songs decoded this session (max, all samples)
  a3  switch while playing: what the device would play (render-ahead + paced callbacks) has no click
  a4  restart: the song list, the recent list and the panels' open / closed choice persist (private store)
  a5  Open Recent on a renamed file: the message, the removal offer, removed from both lists
  a6  remove a song from the list: its file still exists
  b   fresh install: the right column is hidden; the toggle, the View menu item and Ctrl+R open it;
      Ctrl+B / the chevron collapse the song list; Alt+Down switches songs

usage: python library_check.py --exe build\\riffrider.exe --work <scratch dir> --out <results json>
"""
import argparse
import json
import os
import shutil
import struct
import subprocess
import sys
import time

MEDIA = r"C:\dev\deps\riffrider\media"


def run(exe, work, settings, script_lines, extra=(), name="run", timeout=300, window="1600x900"):
    script = os.path.join(work, name + ".txt")
    with open(script, "w", encoding="utf-8") as f:
        f.write("\n".join(script_lines) + "\n")
    env = dict(os.environ)
    env["RIFFRIDER_CACHE"] = os.path.join(work, "cache")
    env.pop("RIFFRIDER_SETTINGS", None)
    cmd = [exe, "--settings", settings, "--no-audio", "--window", window, "--library-script", "@" + script,
           "--exit-after", "0.5", "--log", os.path.join(work, name + ".log")] + list(extra)
    t0 = time.time()
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
    print(f"[{name}] exit {p.returncode} in {time.time() - t0:.1f} s")
    if p.returncode != 0:
        print(p.stderr[-3000:])
    return p.returncode


def load(work, name):
    with open(os.path.join(work, name), encoding="utf-8") as f:
        return json.load(f)


def cur(rep):
    return next(s for s in rep["songs"] if s["current"])


def song(rep, i):
    return rep["songs"][i - 1]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    exe = os.path.abspath(a.exe)
    work = os.path.abspath(a.work)
    if os.path.isdir(work):
        shutil.rmtree(work)
    os.makedirs(work)
    W = lambda n: os.path.join(work, n)
    g = os.path.join(MEDIA, "stemseval", "guitar")
    A = os.path.join(g, "AlbumDB - Diva", "mixture.wav")
    B = os.path.join(g, "AlbumDB - Karma", "mixture.wav")
    C = os.path.join(MEDIA, "bradsucks_bad_sign.mp3")
    D = W("practice_copy.mp3")            # a private copy, renamed later (Open Recent of a missing file)
    shutil.copyfile(os.path.join(MEDIA, "sections", "audio", "1000.mp3"), D)
    S = W("settings.ini")
    checks = []

    def check(name, ok, detail=""):
        checks.append({"check": name, "pass": bool(ok), "detail": detail})
        print(("PASS " if ok else "FAIL ") + name + ("  " + detail if detail else ""))

    # ---------------------------------------------------------------- a1..a3 (run 1)
    rc = run(exe, work, S, [
        f"open {A}", f"open {B}", f"open {C}", f"open {D}",
        "select 1", "wait-analysis",
        "loop 5 9", "section Riff 10 14", "speed 75", "pitch -2", "isolate 400 2500 -30", "zoom 4 12", "seek 6",
        f"report {W('s1_set.json')}",
        "select 2", "wait-analysis",
        "amplify 3 2 5", "cut 15 17", "amplify -2", "undo", "seek 3", "zoom 1 20",
        f"report {W('s2_set.json')}",
        "select 3", f"report {W('s3.json')}",
        "select 1", f"report {W('s1_back.json')}",
        "select 2", f"report {W('s2_back.json')}",
        "select 3", "select 1", "select 2", "select 4", "select 1", "select 2", "select 3", "select 1",
        f"report {W('s1_back2.json')}",
        f"switch-render {W('switch.wav')} 3 1.5 2",
        f"report {W('after_render.json')}",
        "right-column open", "song-list closed", "width 300",
        f"report {W('run1_end.json')}",
    ], name="run1")
    check("run1 exit 0", rc == 0, f"exit {rc}")
    s1, s1b, s1c = load(work, "s1_set.json"), load(work, "s1_back.json"), load(work, "s1_back2.json")
    s2, s2b = load(work, "s2_set.json"), load(work, "s2_back.json")
    keys1 = ["frames", "audioHash", "playhead", "viewStart", "viewEnd", "speed", "pitch", "isolate", "loop", "sections", "history"]
    for tag, rep in (("1->2->3->1", s1b), ("after 8 more switches", s1c)):
        a0, a1 = cur(s1)["state"], cur(rep)["state"]
        diff = [k for k in keys1 if a0.get(k) != a1.get(k)]
        check(f"song 1 state intact ({tag})", not diff and cur(rep)["index"] == 1,
              "differs: " + ",".join(diff) if diff else
              f"loop {a1['loop']}, {len(a1['sections'])} sections, speed {a1['speed']}, pitch {a1['pitch']}, "
              f"isolate {a1['isolate']['lowHz']:.0f}-{a1['isolate']['highHz']:.0f} Hz {a1['isolate']['amountDb']:.0f} dB on={a1['isolate']['on']}, "
              f"view {a1['viewStart']}..{a1['viewEnd']}, playhead {a1['playheadSec']} s")
    st1 = cur(s1)["state"]
    check("song 1 settings as set", st1["speed"] == 0.75 and abs(st1["pitch"] + 2) < 1e-6 and st1["isolate"]["on"] and
          st1["isolate"]["shown"] and abs(st1["isolate"]["lowHz"] - 400) < 1 and any(s["name"] == "Riff" for s in st1["sections"]) and
          st1["loop"]["on"] and st1["loop"]["a"] == 5 * 44100, json.dumps({k: st1[k] for k in ("speed", "pitch", "loop")}))
    e0, e1 = cur(s2)["state"], cur(s2b)["state"]
    diff = [k for k in keys1 if e0.get(k) != e1.get(k)]
    check("song 2 edits + undo history intact (1->2->3->1->2)", not diff and e1["history"]["modified"] and
          e1["history"]["count"] == 4 and e1["history"]["index"] == 2,
          "differs: " + ",".join(diff) if diff else f"history {e1['history']}, frames {e1['frames']} (file {int(round(cur(s2)['seconds'] * 44100))}), hash {e1['audioHash']}")
    check("song 2 marked edited in the list while away", song(load(work, "s3.json"), 2)["edited"] and song(load(work, "s1_back.json"), 2)["edited"])
    s3 = load(work, "s3.json")
    check("song 3 opens at its own defaults (speed 100 %, no isolate)", cur(s3)["state"]["speed"] == 1.0 and not cur(s3)["state"]["isolate"]["on"])
    # a2 timing
    rep = load(work, "after_render.json")
    ms = rep["switch"]["settledMemoryMs"]   # from the switch request until the window has drawn and the queue is empty
    inner = rep["switch"]["memoryMs"]
    check("switch-back of songs decoded this session < 1000 ms (until drawn and idle)", ms and max(ms) < 1000,
          f"{len(ms)} switches from memory: max {max(ms):.1f} ms, mean {sum(ms) / len(ms):.1f} ms, median {sorted(ms)[len(ms) // 2]:.1f} ms "
          f"(the switch call alone: max {max(inner):.1f} ms); first opens (decode) max {rep['switch']['maxDecodeMs']:.1f} ms")
    sw = rep["switch"]
    check("a song switched back to is not analyzed again", sw["analysisPasses"] <= 4 and sw["analysisReused"] + sw["analysisTakenOver"] >= len(ms),
          f"{sw['analysisPasses']} analysis passes for 4 songs; on {len(ms)} switch-backs {sw['analysisReused']} reused a finished analysis, "
          f"{sw['analysisTakenOver']} took over one still running")
    # a3 click check
    sr = json.load(open(W("switch.wav.json")))
    check("switch while playing: faded, no click", sr["ok"] and sr["faded"] and not sr["click"],
          f"max step near the switch {sr['maxStepAroundSwitch']:.4f} vs in the music {sr['maxStepMusic']:.4f}; "
          f"sound stops {sr['silenceAfterSwitchMs']:.1f} ms after the switch request; peak of the last 8 frames {sr['peakLast8Frames']:.5f}")
    r1 = load(work, "run1_end.json")

    # ---------------------------------------------------------------- layout: 1280x720, song list and right column open
    rc = run(exe, work, W("layout.ini"), [f"open {C}", "wait-analysis", "right-column open", "song-list open", "wait 300",
                                          f"report {W('lay1280.json')}"], window="1280x720", name="layout1280")
    L = load(work, "lay1280.json")
    check("1280x720, list + column open: the strip keeps Duration, Level and every readout",
          L["songList"]["shown"] and L["rightColumn"]["shown"] and L["statusStrip"]["levelSlotShown"] and L["statusStrip"]["readoutsDropped"] == 0,
          f"strip {L['statusStrip']}, waveform {L['waveformWidthPx']} x {L['waveformHeightPx']} px")

    # ---------------------------------------------------------------- a4 restart
    rc = run(exe, work, S, [f"report {W('run2.json')}", "song-list open"], name="run2")
    r2 = load(work, "run2.json")
    check("restart: song list persists", [s["path"] for s in r2["songs"]] == [s["path"] for s in r1["songs"]] and len(r2["songs"]) == 4,
          f"{len(r2['songs'])} songs")
    check("restart: recent list persists (most recent first)", r2["recent"] == r1["recent"] and r2["recent"][0] == r1["songs"][r1["current"] - 1]["path"],
          f"{len(r2['recent'])} recent, first {os.path.basename(r2['recent'][0])}")
    check("restart: panels remembered (right column open, song list collapsed, width 300)",
          r2["rightColumn"]["shown"] and not r2["songList"]["shown"] and r2["songList"]["widthDip"] == 300)
    check("restart: settings in the private store", r2["settings"].lower() == S.lower(), r2["settings"])

    # ---------------------------------------------------------------- a5 renamed file + Open Recent
    D2 = W("practice_copy_renamed.mp3")
    os.rename(D, D2)
    idx = next(i for i, p in enumerate(r2["recent"]) if p.lower() == D.lower()) + 1
    rc = run(exe, work, S, [f"report {W('run3a.json')}", f"recent {idx}", f"report {W('run3b.json')}"], extra=["--library-answer", "remove"], name="run3")
    r3a, r3b = load(work, "run3a.json"), load(work, "run3b.json")
    msg = r3b["lastMessage"]
    check("missing recent file: list shows it missing before", any(s["missing"] for s in r3a["songs"] if s["path"].lower() == D.lower()))
    check("missing recent file: message + removal offer", "practice_copy.mp3" in msg["text"] and msg["offeredRemoval"] and msg["answer"] == "remove",
          msg["text"].replace("\n", " | "))
    check("missing recent file: removed from the recent list and the song list",
          all(p.lower() != D.lower() for p in r3b["recent"]) and all(s["path"].lower() != D.lower() for s in r3b["songs"]),
          f"{len(r3b['recent'])} recent, {len(r3b['songs'])} songs")

    # ---------------------------------------------------------------- a6 remove a song from the list
    ridx = next(s["index"] for s in r3b["songs"] if s["path"].lower() == C.lower())
    rc = run(exe, work, S, [f"remove {ridx}", f"report {W('run4.json')}"], name="run4")
    r4 = load(work, "run4.json")
    check("remove from list: gone from the list, file still on disk",
          all(s["path"].lower() != C.lower() for s in r4["songs"]) and os.path.isfile(C), f"{len(r4['songs'])} songs, {C} exists={os.path.isfile(C)}")

    # ---------------------------------------------------------------- b fresh install
    S2 = W("fresh.ini")
    rc = run(exe, work, S2, [
        f"report {W('f0.json')}", f"open {C}", f"report {W('f1.json')}",
        "click side-toggle", f"report {W('f2.json')}", "click side-toggle", f"report {W('f3.json')}",
        "menu View/Loop Range and Sections", f"report {W('f4.json')}", "menu View/Loop Range and Sections",
        "press ctrl+r", f"report {W('f5.json')}", "press ctrl+r", f"report {W('f6.json')}",
        "press ctrl+r", f"report {W('f7.json')}",
        "press ctrl+b", f"report {W('f8.json')}", "click song-list-chevron", f"report {W('f9.json')}",
        f"open {A}", "press alt+up", f"report {W('f10.json')}", "focus-list", "key down", "key enter", f"report {W('f11.json')}",
        "focus-list", f"open {B}", f"report {W('f12.json')}",
    ], name="fresh")
    F = [load(work, f"f{i}.json") for i in range(13)]
    check("fresh install: right column hidden, song list open", not F[0]["rightColumn"]["shown"] and not F[1]["rightColumn"]["shown"] and
          not F[1]["rightColumn"]["panelOnScreen"] and F[1]["songList"]["shown"])
    check("fresh install: the toggle opens / closes it", F[2]["rightColumn"]["shown"] and F[2]["rightColumn"]["panelOnScreen"] and not F[3]["rightColumn"]["shown"])
    check("fresh install: View > Loop Range and Sections opens it", F[4]["rightColumn"]["shown"] and F[4]["rightColumn"]["panelOnScreen"])
    check("fresh install: Ctrl+R opens / closes it", F[5]["rightColumn"]["shown"] and not F[6]["rightColumn"]["shown"] and F[7]["rightColumn"]["shown"])
    check("waveform gets the width back", F[3]["waveformWidthPx"] > F[2]["waveformWidthPx"] + 200,
          f"waveform {F[2]['waveformWidthPx']} px with the column, {F[3]['waveformWidthPx']} px without")
    check("Ctrl+B collapses the song list, the chevron opens it", not F[8]["songList"]["shown"] and F[9]["songList"]["shown"] and
          F[8]["waveformWidthPx"] > F[7]["waveformWidthPx"], f"waveform {F[7]['waveformWidthPx']} -> {F[8]['waveformWidthPx']} px")
    check("Alt+Up switches to the previous song", F[10]["current"] == 1, f"current {F[10]['current']}")
    check("keyboard in the list: Down + Enter switches", F[11]["current"] == 2, f"current {F[11]['current']}")
    check("a song opened while the list has the focus is the one selected there",
          F[12]["current"] == len(F[12]["songs"]) and F[12]["songList"]["cursor"] == F[12]["current"],
          f"current {F[12]['current']}, list cursor {F[12]['songList']['cursor']}, focused {F[12]['songList']['focused']}")
    rc = run(exe, work, S2, [f"report {W('f_restart.json')}"], name="fresh_restart")
    check("fresh install: the open right column is remembered after a restart", load(work, "f_restart.json")["rightColumn"]["shown"])

    res = {"checks": checks, "passed": sum(c["pass"] for c in checks), "total": len(checks),
           "switchBackSettledMs": ms, "switchBackSettledMaxMs": max(ms) if ms else None,
           "switchBackCallMs": inner, "switchRender": sr}
    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(res, f, indent=1)
    print(f"{res['passed']}/{res['total']} checks passed -> {a.out}")
    return 0 if res["passed"] == res["total"] else 1


if __name__ == "__main__":
    sys.exit(main())
