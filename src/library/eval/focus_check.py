"""Functional + layout check of focus mode (round 8, library piece + app shell). Dev-only; never shipped.

Runs riffrider.exe with a PRIVATE cache (RIFFRIDER_CACHE) and a PRIVATE settings file (--settings), always
with --exit-after, so the user's own settings, song list and %LOCALAPPDATA%\\RiffRider are never read or
written. Five songs from the media folder; the normal layout has the song list open at 300 DIP and the right
column open. Then:

  f1  focus mode entered by the top bar's Focus button, by View > Focus Mode and by F11 (a real keystroke);
      each time: which pieces are on screen (song list, right column, tool row, the waveform's view controls),
      the edge strip, the top bar with the song's name and the transport stay
  f2  the waveform against the window's inner (client) rect at 1600x900 and 1280x720 (visible frame size):
      width >= 95 % of the client width in focus mode, and taller than in the normal layout
  f3  in focus mode: play / pause, stop, loop off / on (transport buttons), speed (. key) and pitch
      (Shift+. key; through the window's key handler), a seek moves the position readout; all on screen
  f4  the edge strip brings back the song list alone (nothing else), hides it again, still in focus mode;
      the same for the right column, the tool row and the view controls
  f5  Alt+Down / Alt+Up in focus mode (real keystrokes): the song shown in the top bar changes, and every
      song's state (loop, speed, view, playhead) survives the switches
  f6  leaving focus mode (the same way it was entered) restores exactly the layout from before (song list
      shown + width + collapsed, right column, tool row, view controls, waveform rect, status strip form)
  f7  restart with the same settings file: focus mode is on again (remembered); leaving it gives the normal
      layout from before
  f8  no overlap between the window's pieces and nothing outside the client rect, in every state measured;
      (i2) the transport laid out for the width it has: its contents fit, no control of it is cut (pitch +, reset),
      speed / pitch keep their right margin, count-in keeps its label
  f6b (i2) the song list brought back in focus mode and resized: leaving gives back the normal layout's width and
      the settings store never holds the focus-mode width
  f9  (i2) run C starts at 1280x720: the transport there equals the one resized there from 1600x900 (normal and
      focus mode, and 1280 -> 1600 -> 1280); the shortcuts sheet (F1) fits inside the 1280x720 window

usage: python focus_check.py --exe build\\riffrider.exe --work <scratch dir> --out <results json> [--shots <dir>]
"""
import argparse
import json
import os
import subprocess
import sys
import time

MEDIA = r"C:\dev\deps\riffrider\media"
G = os.path.join(MEDIA, "stemseval", "guitar")
SONGS = [
    os.path.join(MEDIA, "bradsucks_bad_sign.mp3"),
    os.path.join(G, "AlbumDB - Diva", "mixture.wav"),
    os.path.join(G, "AlbumDB - Karma", "mixture.wav"),
    os.path.join(G, "AlbumDB - Extraordinary", "mixture.wav"),
    os.path.join(G, "AlbumDB - An Evening To Myself", "mixture.wav"),
]
SR = 44100


def run(exe, work, settings, lines, name, extra=(), window="1600x900", timeout=400):
    script = os.path.join(work, name + ".txt")
    with open(script, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    env = dict(os.environ)
    env["RIFFRIDER_CACHE"] = os.path.join(work, "cache")
    env.pop("RIFFRIDER_SETTINGS", None)
    cmd = [exe, "--settings", settings, "--no-audio", "--window-frame", window, "--library-script", "@" + script,
           "--exit-after", "0.5", "--log", os.path.join(work, name + ".log")] + list(extra)
    t0 = time.time()
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
    print(f"[{name}] exit {p.returncode} in {time.time() - t0:.1f} s")
    if p.returncode != 0:
        print(p.stderr[-3000:])
    return p.returncode


def load(work, name):
    with open(os.path.join(work, name + ".json"), encoding="utf-8") as f:
        return json.load(f)


def cur(rep):
    return next(s for s in rep["songs"] if s["current"])


def layout_key(rep):
    """What 'the layout the user had' means: every piece, the list's width and form, the waveform's rect."""
    fo = rep["focus"]
    return {
        "focus": fo["on"],
        "songList": fo["pieces"]["songList"],
        "songListRail": fo["pieces"]["songListRail"],
        "songListWidthDip": rep["songListWidthDip"],
        "songListUserCollapsed": rep["songListUserCollapsed"],
        "songListPx": fo["rects"]["songList"]["w"] if fo["rects"]["songList"]["shown"] else 0,
        "rightColumnChoice": rep["rightColumn"]["shown"],
        "rightColumnOnScreen": fo["pieces"]["rightColumn"],
        "tools": fo["pieces"]["tools"],
        "viewControls": fo["pieces"]["viewControls"],
        "edgeStrip": fo["pieces"]["edgeStrip"],
        "statusStrip": rep["statusStrip"]["mode"],
        "waveform": [fo["waveform"][k] for k in ("x", "y", "w", "h")],
    }


def overlaps(rep):
    """Pairs of sibling pieces that overlap, and pieces outside the client rect (all shown ones)."""
    fo = rep["focus"]
    r = fo["rects"]
    cw, ch = fo["client"]["w"], fo["client"]["h"]
    names = ["edgeStrip", "songList", "topBar", "toolRow", "loopLane", "rightColumn", "transport"]
    rects = {n: r[n] for n in names if r.get(n) and r[n]["shown"]}
    rects["waveform"] = fo["waveform"]
    bad = []
    keys = list(rects)
    for i in range(len(keys)):
        a = rects[keys[i]]
        if a["x"] < 0 or a["y"] < 0 or a["x"] + a["w"] > cw or a["y"] + a["h"] > ch:
            bad.append(f"{keys[i]} outside the client rect {a}")
        for j in range(i + 1, len(keys)):
            b = rects[keys[j]]
            if a["x"] < b["x"] + b["w"] and b["x"] < a["x"] + a["w"] and a["y"] < b["y"] + b["h"] and b["y"] < a["y"] + a["h"]:
                bad.append(f"{keys[i]} overlaps {keys[j]}")
    # the controls a player needs: inside the transport / top bar and on screen
    for n in ("play", "stop", "loop", "position", "speedPitch", "songBadge", "focusToggle"):
        x = r.get(n)
        if not x or not x["shown"]:
            bad.append(f"{n} not on screen")
        elif x["x"] < 0 or x["x"] + x["w"] > cw or x["y"] + x["h"] > ch:
            bad.append(f"{n} cut off {x}")
    # i2: the transport laid out for the width it has now (also after a resize): everything fits, no control of it
    # (pitch +, reset, the pitch pill, count-in) is cut, speed / pitch keep their right margin, count-in keeps its label
    tf = fo.get("transportFit")
    if not tf:
        bad.append("transportFit missing from the report")
    else:
        if not tf["fits"]:
            bad.append(f"transport contents need {tf['contentMinW']} px, have {tf['w']}")
        if tf["clipped"]:
            bad.append("transport controls cut off: " + "; ".join(tf["clipped"]))
        if tf["speedPitchRightMarginPx"] < 16:
            bad.append(f"speed / pitch touch the right edge (margin {tf['speedPitchRightMarginPx']} px)")
        if not tf["countInLabel"]:
            bad.append("the count-in button shrank to its icon")
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--shots", default="")
    a = ap.parse_args()
    exe = os.path.abspath(a.exe)
    work = os.path.abspath(a.work)
    os.makedirs(work, exist_ok=True)
    shots = os.path.abspath(a.shots) if a.shots else ""
    if shots:
        os.makedirs(shots, exist_ok=True)
    S = os.path.join(work, "focus.ini")
    if os.path.exists(S):
        os.remove(S)
    results = {"checks": [], "measured": {}}

    def check(name, ok, detail=""):
        results["checks"].append({"name": name, "ok": bool(ok), "detail": detail})
        print(("PASS " if ok else "FAIL ") + name + (f"  ({detail})" if detail else ""))

    def R(n):
        return os.path.join(work, n + ".json")

    def shot(n):
        return [f"shot {os.path.join(shots, n + '.png')} frame"] if shots else []

    # ---------------------------------------------------------------- run A: everything in one session
    L = [f"open {s}" for s in SONGS]
    L += ["select 1", "wait-analysis", "loop 61.5 76.3", "speed 80", "seek 64", "zoom 55 90",
          "song-list open", "right-column open", "width 300", "wait 400",
          f"report {R('N1600')}"] + shot("normal-1600x900")
    L += ["window 1280x720", "wait 400", f"report {R('N1280')}"] + shot("normal-1280x720")
    L += ["window 1600x900", "wait 400", f"report {R('N1600b')}"]
    # f1 / f2 / f6: the button
    L += ["click focus-toggle", "wait 400", f"report {R('F1600')}"] + shot("focus-1600x900")
    L += ["window 1280x720", "wait 400", f"report {R('F1280')}"] + shot("focus-1280x720")
    L += ["click edge songs", "wait 400", f"report {R('FS1280')}"] + shot("focus-songs-1280x720")
    L += ["click edge songs", "window 1600x900", "wait 400"]
    # f3: the transport and keys in focus mode
    L += ["transport play", "wait 300", f"report {R('T_play')}", "transport play", "wait 200", f"report {R('T_pause')}",
          "transport loop", "wait 100", f"report {R('T_loopoff')}", "transport loop", "wait 100", f"report {R('T_loopon')}",
          "hook-key period", "wait 100", f"report {R('T_faster')}", "hook-key comma", "wait 100",
          "hook-key shift+period", "wait 100", f"report {R('T_pitchup')}", "hook-key shift+comma", "wait 100",
          "seek 70", "wait 100", f"report {R('T_seek')}", "transport stop", "wait 100", f"report {R('T_stop')}",
          "hook-key l", "wait 150", f"report {R('T_keyL')}", "hook-key l", "wait 150", f"report {R('T_keyL2')}",
          "hook-key space", "wait 250", f"report {R('T_keySpace')}", "hook-key space", "wait 150",
          "press f", "wait 400", f"report {R('T_keyF')}", "zoom 55 90", "seek 64"]
    # f4: each piece alone from the edge strip, and hidden again
    for piece in ("songs", "loop", "tools", "view"):
        L += [f"click edge {piece}", "wait 400", f"report {R('E_' + piece)}"] + shot(f"focus-{piece}-1600x900")
        L += [f"click edge {piece}", "wait 300", f"report {R('E_' + piece + '_off')}"]
    # f5: songs with Alt+Down / Alt+Up in focus mode
    L += ["press alt+down", "wait 500", f"report {R('A_down1')}"] + shot("focus-alt-down-1600x900")
    L += ["press alt+down", "wait 500", f"report {R('A_down2')}", "press alt+up", "wait 400", "press alt+up", "wait 500",
          f"report {R('A_back')}"]
    # f6: leave by the button (the edge strip's Exit is the same toggle, checked below)
    L += ["click focus-toggle", "wait 400", f"report {R('X_button')}"] + shot("after-focus-1600x900")
    # the View menu item, in and out
    L += ["menu View/Focus Mode", "wait 400", f"report {R('M_in')}", "menu View/Focus Mode", "wait 400", f"report {R('M_out')}"]
    # F11, in and out (the second time with the song list brought back first: leaving puts it away too)
    L += ["press f11", "wait 400", f"report {R('K_in')}", "click edge songs", "wait 200",
          "press f11", "wait 400", f"report {R('K_out')}"]
    # the edge strip's Exit
    L += ["press f11", "wait 300", "click edge exit", "wait 400", f"report {R('Exit_out')}"]
    # i2: the song list brought back in focus mode and resized (the `width` command is the drag's path: it saves),
    # then F11 out: the normal layout's width (300) comes back and the store never held the focus-mode width
    L += ["press f11", "wait 300", "click edge songs", "wait 200", "width 200", "wait 300", f"report {R('FW_200')}"]
    L += shot("focus-songs-resized-1600x900")
    L += ["press f11", "wait 400", f"report {R('FW_out')}"]
    # 1280x720: in and out at the small size too
    L += ["window 1280x720", "wait 400", f"report {R('N1280b')}", "press f11", "wait 400", f"report {R('F1280b')}",
          "press f11", "wait 400", f"report {R('X1280')}", "window 1600x900", "wait 300"]
    # leave focus mode ON for the restart
    L += ["focus on", "wait 300", f"report {R('Before_restart')}"]
    run(exe, work, S, L, "focusA", timeout=600)

    # ---------------------------------------------------------------- run B: restart, same settings
    LB = ["wait 600", f"report {R('Restart')}", "select 1", "wait-analysis", "wait 400", f"report {R('Restart_song')}"]
    LB += shot("restart-focus-1600x900")
    LB += ["press f11", "wait 400", f"report {R('Restart_out')}"]
    run(exe, work, S, LB, "focusB")

    # ---------------------------------------------------------------- run C (i2): started at 1280x720 directly
    # The transport as laid out at the start must be the same as after a resize from 1600x900 (run A's N1280 / F1280);
    # the shortcuts sheet (F1) fits inside the 1280x720 window, in the normal layout and in focus mode.
    LC = ["wait 600", "select 1", "wait-analysis", "wait 400", f"report {R('C1280')}"] + shot("start-normal-1280x720")
    LC += ["shortcuts-shot " + (os.path.join(shots, "shortcuts-normal-1280x720.png") if shots else os.path.join(work, "sc1.png")),
           "wait 900", "press f11", "wait 400", f"report {R('CF1280')}"] + shot("start-focus-1280x720")
    LC += ["shortcuts-shot " + (os.path.join(shots, "shortcuts-focus-1280x720.png") if shots else os.path.join(work, "sc2.png")),
           "wait 900", "window 1600x900", "wait 400", f"report {R('CF1600')}", "window 1280x720", "wait 400",
           f"report {R('CF1280b')}", "press f11", "wait 400"]
    run(exe, work, S, LC, "focusC", window="1280x720")

    # ---------------------------------------------------------------- checks
    N1600, N1280, F1600, F1280 = load(work, "N1600"), load(work, "N1280"), load(work, "F1600"), load(work, "F1280")

    def pieces_focus(rep):
        p = rep["focus"]["pieces"]
        return (rep["focus"]["on"] and not p["songList"] and not p["rightColumn"] and not p["tools"] and not p["viewControls"]
                and p["edgeStrip"] and p["topBar"] and p["transport"] and p["loopLane"])

    check("normal layout set up: song list open at 300 DIP, right column open (1600x900)",
          N1600["focus"]["pieces"]["songList"] and N1600["songListWidthDip"] == 300 and N1600["focus"]["pieces"]["rightColumn"]
          and N1600["focus"]["pieces"]["tools"] and N1600["focus"]["pieces"]["viewControls"])
    for label, rep in (("button", F1600), ("View menu", load(work, "M_in")), ("F11", load(work, "K_in"))):
        check(f"f1 focus mode by the {label}: song list, right column, tool row, view controls put away; edge strip, "
              f"top bar, transport, loop lane on screen", pieces_focus(rep), json.dumps(rep["focus"]["pieces"]))

    for size, n, f in (("1600x900", N1600, F1600), ("1280x720", N1280, F1280)):
        cw = f["focus"]["client"]["w"]
        wn, wf = n["focus"]["waveform"], f["focus"]["waveform"]
        an, af = n["focus"]["waveArea"], f["focus"]["waveArea"]
        m = {"client": f["focus"]["client"], "normal": {"waveform": wn, "lanes": an, "widthOfClient": n["focus"]["waveformWidthOfClient"]},
             "focus": {"waveform": wf, "lanes": af, "widthOfClient": f["focus"]["waveformWidthOfClient"]},
             "lanesTallerPx": af["h"] - an["h"], "lanesTallerPct": round(100.0 * (af["h"] - an["h"]) / max(1, an["h"]), 1),
             "lanesAreaGainPct": round(100.0 * (af["w"] * af["h"] - an["w"] * an["h"]) / max(1, an["w"] * an["h"]), 1)}
        results["measured"][size] = m
        check(f"f2 {size}: focus waveform width {wf['w']} px = {100 * wf['w'] / cw:.1f} % of the client width {cw} (>= 95 %)",
              wf["w"] >= 0.95 * cw)
        check(f"f2 {size}: focus waveform lanes {af['h']} px tall vs {an['h']} px normal (+{m['lanesTallerPct']} %), "
              f"panel {wf['h']} vs {wn['h']} px", af["h"] > an["h"] and wf["h"] > wn["h"])

    # f3: transport + keys
    tp, tpa = load(work, "T_play"), load(work, "T_pause")
    check("f3 play / pause from the transport in focus mode", tp["transportState"]["playing"] and not tpa["transportState"]["playing"],
          f"playing {tp['transportState']['playing']} -> {tpa['transportState']['playing']}")
    lo, ln = load(work, "T_loopoff"), load(work, "T_loopon")
    check("f3 loop off / on from the transport in focus mode", not lo["transportState"]["loopOn"] and ln["transportState"]["loopOn"])
    tf, tpu = load(work, "T_faster"), load(work, "T_pitchup")
    check("f3 speed key (.) in focus mode: 80 % -> 85 %", abs(tf["transportState"]["speed"] - 0.85) < 1e-6, str(tf["transportState"]["speed"]))
    check("f3 pitch key (Shift+.) in focus mode: +1 semitone", abs(tpu["transportState"]["pitch"] - 1.0) < 1e-6, str(tpu["transportState"]["pitch"]))
    ts, tst = load(work, "T_seek"), load(work, "T_stop")
    check("f3 position follows a seek; stop returns to the loop start", abs(ts["transportState"]["positionSec"] - 70) < 0.05
          and abs(tst["transportState"]["positionSec"] - 61.5) < 0.05,
          f"{ts['transportState']['positionSec']} / {tst['transportState']['positionSec']}")
    kl, kl2, ksp, kf = load(work, "T_keyL"), load(work, "T_keyL2"), load(work, "T_keySpace"), load(work, "T_keyF")
    check("f3 keys in focus mode: L loop off / on and Space plays (the window's key handlers), F fits the whole song (a real keystroke to the waveform)",
          not kl["transportState"]["loopOn"] and kl2["transportState"]["loopOn"] and ksp["transportState"]["playing"]
          and cur(kf)["state"]["viewStart"] == 0 and cur(kf)["state"]["viewEnd"] >= cur(kf)["state"]["frames"] - 1,
          f"L {kl['transportState']['loopOn']}/{kl2['transportState']['loopOn']} space {ksp['transportState']['playing']} "
          f"F view {cur(kf)['state']['viewStart']}..{cur(kf)['state']['viewEnd']}")
    for st in ("T_play", "T_faster", "T_seek"):
        r = load(work, st)["focus"]
        check(f"f3 {st}: still in focus mode with play, stop, loop, position, speed / pitch and the song name on screen",
              r["on"] and all(r["rects"][k]["shown"] for k in ("play", "stop", "loop", "position", "speedPitch", "songBadge"))
              and r["songTitleShown"] != "")

    # f4: edge strip pieces
    want = {"songs": "songList", "loop": "rightColumn", "tools": "tools", "view": "viewControls"}
    for piece, key in want.items():
        on, off = load(work, "E_" + piece), load(work, "E_" + piece + "_off")
        others = [k for k in want.values() if k != key]
        check(f"f4 edge strip '{piece}': brings back {key} alone, in focus mode",
              on["focus"]["on"] and on["focus"]["pieces"][key] and not any(on["focus"]["pieces"][k] for k in others)
              and on["focus"]["edge"][piece if piece != "songs" else "songs"],
              json.dumps(on["focus"]["pieces"]))
        check(f"f4 edge strip '{piece}' again: put away, still in focus mode",
              off["focus"]["on"] and not off["focus"]["pieces"][key] and pieces_focus(off))
    es = load(work, "E_songs")
    check("f4 the song list brought back in focus mode is expanded at its width, not the rail",
          es["focus"]["rects"]["songList"]["w"] >= 290 and not es["focus"]["pieces"]["songListRail"], str(es["focus"]["rects"]["songList"]))

    # f5: Alt+Down / Alt+Up
    d1, d2, back = load(work, "A_down1"), load(work, "A_down2"), load(work, "A_back")
    check("f5 Alt+Down in focus mode: song 2, its name in the top bar, edge note 2 / 5",
          d1["current"] == 2 and d1["focus"]["songTitleShown"] == "AlbumDB - Diva" and d1["focus"]["edge"]["songsNote"] == "2 / 5"
          and d1["focus"]["on"], f"{d1['current']} '{d1['focus']['songTitleShown']}' '{d1['focus']['edge']['songsNote']}'")
    check("f5 Alt+Down again: song 3 shown", d2["current"] == 3 and d2["focus"]["songTitleShown"] == "AlbumDB - Karma",
          d2["focus"]["songTitleShown"])
    st = cur(back)["state"]
    check("f5 Alt+Up twice: back on song 1 with its loop, speed and view intact, still in focus mode",
          back["current"] == 1 and back["focus"]["songTitleShown"] == "bradsucks_bad_sign" and back["focus"]["on"]
          and st["loop"]["a"] == round(61.5 * SR) and st["loop"]["b"] == round(76.3 * SR) and st["loop"]["on"]
          and abs(st["speed"] - 0.8) < 1e-6 and abs(st["viewStart"] - 55 * SR) < SR * 0.01, json.dumps({k: st[k] for k in ("loop", "speed", "viewStart", "viewEnd", "playheadSec")}))
    s2 = back["songs"][1]["state"]
    check("f5 song 2's kept state (visited in focus mode) is there", s2 and not s2["live"], json.dumps(s2)[:200])

    # f6: restore
    base = layout_key(load(work, "N1600b"))
    for label, n in (("button", "X_button"), ("View menu", "M_out"), ("F11 (with the song list brought back first)", "K_out"),
                     ("edge strip Exit", "Exit_out")):
        k = layout_key(load(work, n))
        diff = {x: (base[x], k[x]) for x in base if base[x] != k[x]}
        check(f"f6 leaving by the {label} restores the layout exactly (1600x900)", not diff, json.dumps(diff))
    b1280, x1280 = layout_key(load(work, "N1280b")), layout_key(load(work, "X1280"))
    diff = {x: (b1280[x], x1280[x]) for x in b1280 if b1280[x] != x1280[x]}
    check("f6 in and out at 1280x720 (F11): the layout exactly as before", not diff, json.dumps(diff))
    check("f6 the normal layout's choices never change in focus mode (right column kept open, list width 300)",
          all(load(work, n)["rightColumn"]["shown"] and load(work, n)["songListWidthDip"] == 300 for n in ("F1600", "E_songs", "A_down1")))

    # f7: restart
    rs, rsong, ro = load(work, "Restart"), load(work, "Restart_song"), load(work, "Restart_out")
    check("f7 restart: focus mode remembered (on, saved in the private settings store)", rs["focus"]["on"] and rs["focus"]["saved"],
          json.dumps(rs["focus"]["pieces"]))
    check("f7 restart, a song opened from the list: the focus layout", pieces_focus(rsong), json.dumps(rsong["focus"]["pieces"]))
    k = layout_key(ro)
    kb = layout_key(load(work, "N1600b"))
    diff = {x: (kb[x], k[x]) for x in kb if x != "waveform" and kb[x] != k[x]}
    check("f7 after the restart, leaving focus mode gives the normal layout from before (list, width, column, tools, view)",
          not diff and not ro["focus"]["saved"], json.dumps(diff))

    # f6b (i2): the list resized in focus mode; leaving gives back the normal layout's width, the store never changes
    fw, fwo = load(work, "FW_200"), load(work, "FW_out")
    check("f6b the song list brought back in focus mode and resized to 200 DIP: 200 on screen, the store keeps 300",
          fw["focus"]["on"] and fw["songListWidthDip"] == 200 and fw["saved"]["songListWidthDip"] == 300
          and fw["songListLayoutHeld"], json.dumps({"widthDip": fw["songListWidthDip"], "saved": fw["saved"],
                                                    "px": fw["focus"]["rects"]["songList"]["w"]}))
    kf6 = layout_key(fwo)
    diff = {x: (base[x], kf6[x]) for x in base if base[x] != kf6[x]}
    check("f6b ... then F11 out: the normal layout exactly as before (list width 300 DIP), the store 300",
          not diff and fwo["songListWidthDip"] == 300 and fwo["saved"]["songListWidthDip"] == 300 and not fwo["songListLayoutHeld"],
          json.dumps({"diff": diff, "saved": fwo["saved"]}))
    check("f7b after the restart the store and the list still say 300 DIP",
          rs["saved"]["songListWidthDip"] == 300 and ro["songListWidthDip"] == 300, json.dumps(rs["saved"]))

    # f9 (i2): started at 1280x720 vs resized there from 1600x900: the same transport, nothing cut
    c1280, cf1280, cf1280b = load(work, "C1280"), load(work, "CF1280"), load(work, "CF1280b")

    def tkey(rep):
        tf = rep["focus"]["transportFit"]
        rr = rep["focus"]["rects"]
        return {"contentMinW": tf["contentMinW"], "countInLabel": tf["countInLabel"], "countInArrow": tf["countInArrow"],
                "speedPitch": [rr["speedPitch"][k] for k in ("x", "w")], "position": [rr["position"][k] for k in ("x", "w")],
                "play": rr["play"]["x"]}
    for label, started, resized in (("normal", c1280, N1280), ("focus", cf1280, F1280), ("focus, 1280 -> 1600 -> 1280", cf1280, cf1280b)):
        a_, b_ = tkey(started), tkey(resized)
        check(f"f9 {label} at 1280x720: the transport started there = resized there", a_ == b_, json.dumps({"start": a_, "resized": b_}))
    results["measured"]["transport1280"] = {n: load(work, n)["focus"]["transportFit"] for n in ("N1280", "F1280", "C1280", "CF1280")}
    # the shortcuts sheet inside the 1280x720 window (normal and focus)
    with open(os.path.join(work, "focusC.log"), encoding="utf-8", errors="replace") as fh:
        sheet = [ln.strip() for ln in fh if "shortcuts-shot: sheet" in ln]
    check("f9 the shortcuts sheet (F1) fits inside the 1280x720 window, normal and focus mode",
          len(sheet) == 2 and all("inside the window: yes" in s for s in sheet), " | ".join(sheet))

    # f8: overlap / clipping in every state measured
    states = ["N1600", "N1280", "F1600", "F1280", "FS1280", "E_songs", "E_loop", "E_tools", "E_view", "A_down1", "X_button",
              "K_in", "N1280b", "F1280b", "X1280", "Restart", "Restart_out", "FW_200", "FW_out", "C1280", "CF1280", "CF1600",
              "CF1280b"]
    allbad = {}
    for n in states:
        bad = overlaps(load(work, n))
        if bad:
            allbad[n] = bad
    check(f"f8 no overlap / nothing outside the window in {len(states)} states", not allbad, json.dumps(allbad))
    status = {n: load(work, n)["statusStrip"] for n in ("N1600", "N1280", "E_view")}
    check("f8 the waveform's status strip keeps every readout whole where it is shown", all(v["readoutsDropped"] == 0 for v in status.values()),
          json.dumps(status))
    lists = {n: load(work, n)["songList"]["ellipsized"] for n in ("N1600", "E_songs", "FS1280")}
    results["measured"]["songListEllipsized"] = lists

    results["passed"] = sum(c["ok"] for c in results["checks"])
    results["failed"] = sum(not c["ok"] for c in results["checks"])
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(results, f, indent=1)
    print(f"{results['passed']} passed, {results['failed']} failed -> {a.out}")
    return 0 if results["failed"] == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
