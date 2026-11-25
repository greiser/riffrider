"""Round 10 ("iso-stem"): every Isolate state, with and without the stems, for the layout and for what the screen says
(dev-only).

Three setups, each run with a private settings file, a private cache and --exit-after:
  nomodel   RIFFRIDER_DEPS = an empty folder with an empty models folder, an empty cache: no stems, no model
  model     RIFFRIDER_DEPS = C:/dev/deps/riffrider (the local model checkpoint, never a download), a cache with the model
            prepared and no stems for the song: no stems yet, the separation can start here
  stems     the cache with the app's own stems of the song
In each, the whole window at 1600x900 and at 1280x720 for every state below (--screenshot), with --isolate-report:
  layout    map_pixels.layout_problems (numbers, boxes, caption, readout, hint, warning callout) and panelFit (no control of
            the Isolate panel cut off, squeezed or over another)
  texts     every text the panel shows (the map's painted texts, the card's lines, the shown controls' labels) and every
            tool tip of a shown control: none may claim that the guitar's tone or sound is kept, or show a guitar-kept number,
            from the mix-only estimate (nomodel / model); every isolation number from it must say it is an estimate
            ("estimate", "+-4 dB", "can be 4 dB off")
  stem      the stem state, the map's source, the separation control (exactly one shown without the stems, none with them)
Round 11 ("iso-trim"): without the stems NO isolation number may show at all (the mix-only estimate was off by more than
the error it stated) and no "-0 dB"; with the stems no text may say "two guitars", "lead", "rhythm", "likely" or name a
part a box holds, and the stem view shows no numbered spots. The stem states now draw boxes (there are no spots to click),
including the drag that starts on the full-width box's top edge (round 10's sliver).

Usage: evalvenv\\Scripts\\python.exe -I src\\isolate\\eval\\stem_states.py --exe build\\riffrider.exe --stems-cache <cache with stems>
         --model-cache <cache with the model only> --out <dir> [--track "AlbumDB - Karma"] [--shots <dir>]
"""
import argparse, json, os, re, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402
import map_pixels        # noqa: E402

NOSTEM = [
    ("fresh", []),
    ("spot2", ["--isolate-spot", "2"]),
    ("drawing", ["--isolate-map-drag", "300@-0.6>1500@0.4", "--isolate-map-readout", "on"]),
    ("widen", ["--isolate-spot", "1", "--isolate-map-widen", "12"]),
    ("widenlive", ["--isolate-spot", "1", "--isolate-map-widen", "12", "--isolate-map-readout", "on"]),
    ("stepback", ["--isolate-spot", "1", "--isolate-map-widen", "12", "--isolate-step-back"]),
    ("keys", ["--isolate-spot", "1", "--isolate-map-keys", "high,right"]),
    ("big", ["--isolate-map-big", "on"]),
    ("bigbox", ["--isolate-map-big", "on", "--isolate-spot", "1"]),
    ("spectrum", ["--isolate-view", "spectrum"]),
    ("rows", ["--isolate-guide-use"]),
    ("removed", ["--isolate-spot", "1", "--isolate-removed", "on"]),
]
MODEL = [("fresh", []), ("separating", ["--isolate-separate", "--screenshot-delay", "9000"]), ("rows", ["--isolate-guide-use"]),
         ("big", ["--isolate-map-big", "on"])]
STEMS = [
    ("fresh", []),
    ("box", ["--isolate-map-drag", "200@-0.6>2500@0.6"]),
    ("drawing", ["--isolate-map-drag", "300@-0.6>1500@0.4", "--isolate-map-readout", "on"]),
    ("border", ["--isolate-map-drag", "1000@-1>1000@0.98", "--isolate-map-readout", "on"]),
    ("stepback", ["--isolate-map-drag", "200@-0.6>2500@0.6", "--isolate-step-back"]),
    ("keys", ["--isolate-map-drag", "200@-0.6>2500@0.6", "--isolate-map-keys", "high,right"]),
    ("big", ["--isolate-map-big", "on"]),
    ("bigbox", ["--isolate-map-big", "on", "--isolate-map-drag", "200@-0.6>2500@0.6"]),
    ("spectrum", ["--isolate-view", "spectrum"]),
    ("kept", ["--isolate-guide-use"]),
    ("removed", ["--isolate-removed", "on"]),
    ("stemoff", ["--isolate-stem", "off", "--isolate-map"]),
    # round 11 iteration 2: the border drags that move one stereo edge, a box drawn towards the L row, Hear removed on a box
    ("borderdiag", ["--isolate-map-drag", "400@-1>2500@0.2", "--isolate-map-readout", "on"]),
    ("towardsL", ["--isolate-map-drag", "1400@-0.1>200@-1!", "--isolate-map-readout", "on"]),
    ("removedbox", ["--isolate-map-drag", "200@-0.6>2500@0.6", "--isolate-removed", "on"]),
]
# what no text may say without the stems (the mix-only estimate cannot back it)
TONE = re.compile(r"(keeps?|kept|keeping)[^.;:]{0,40}\b(tone|sound|body|notes)\b|\b(tone|sound)\b[^.;:]{0,20}\b(kept|keeps)\b|sounds? (full|thin)|can (still )?sound full|"
                  r"\bthin\b|keeps -?\d+ ?dB|kept -?\d|\d+ ?% of the guitar|of the guitar it keeps|how much of the guitar", re.I)
NUM = re.compile(r"[+-]\d+ dB")
# round 11: with the stems, no claim about which guitar (part) a box holds
STEMWORDS = re.compile(r"two guitars|\blead\b|rhythm|likely|\b(loudest|main) part|\bparts\b", re.I)


def audit(texts, stems, separating=False):
    """Iteration 2 (the i1 verifier): an isolation number from the mix-only estimate must show its ERROR in the same text
    ("+-4", "can be 4 dB off"); the word "estimate" alone is not enough. Without the stems the one line that a clean guitar
    needs the stems must be visible (on two short lines in the compact row), and while separating the percentage shows once."""
    bad = []
    shown = [t for where in ("map", "card", "labels") for t in texts.get(where, [])]
    for where in ("map", "card", "labels", "tooltips"):
        for t in texts.get(where, []):
            if not stems and TONE.search(t):
                bad.append("%s: tone or kept claim without the stems: %r" % (where, t))
            # round 11: no isolation number at all without the stems (only the Rest level, "-40 dB" on its own)
            if not stems and where in ("map", "card", "labels") and NUM.search(t) and "Rest" not in t and not re.fullmatch(r"[+-]\d+ dB", t.strip()):
                bad.append("%s: an isolation number from the mix-only estimate: %r" % (where, t))
            if not stems and re.search(r"(can be|\+-) ?\d+ dB|\bestimat", t, re.I):
                bad.append("%s: a mix-only estimate on screen: %r" % (where, t))
            if re.search(r"(?<![\d.])-0 dB", t):
                bad.append("%s: '-0 dB': %r" % (where, t))
            if stems and STEMWORDS.search(t):
                bad.append("%s: a claim about which guitar or part with the stems: %r" % (where, t))
    if not stems:
        joined = " ".join(shown)
        if separating:
            if not re.search(r"switches on|Switches on", joined):
                bad.append("separating: no line says the guitar switches on by itself")
            if sum(1 for t in shown if re.search(r"\d+%", t) and "Separating" in t) > 1:
                bad.append("separating: the percentage shows more than once")
        elif not (re.search(r"clean guitar( sound)? needs the stems", joined, re.I) or ("A clean guitar" in shown and "needs the stems" in shown)):
            bad.append("no visible line that a clean guitar needs the stems")
    return bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--model-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--track", default="AlbumDB - Karma")
    ap.add_argument("--shots", default="")
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="stem_states_")
    empty = os.path.join(work, "emptydeps")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    setups = {"nomodel": (se.App(a.exe, os.path.join(work, "cache-nomodel"), deps=empty), NOSTEM),
              "model": (se.App(a.exe, a.model_cache, deps=r"C:\dev\deps\riffrider"), MODEL),
              "stems": (se.App(a.exe, a.stems_cache), STEMS)}
    mix = os.path.join(se.SET, a.track, "mixture.wav")
    rows = []
    try:
        for setup, (app, states) in setups.items():
            for state, extra in states:
                for size in ("1600x900", "1280x720"):
                    tag = "%s-%s-%s" % (setup, state, size)
                    png = os.path.join(a.shots or work, tag + ".png")
                    rep = os.path.join(work, tag + ".json")
                    args = ["--load", mix, "--loop", "0:25", "--window", size, "--isolate-panel", "open"] + extra + ["--isolate-report", rep, "--screenshot", png]
                    log = app.run(args)
                    r = json.load(open(rep, encoding="utf-8"))
                    lay = map_pixels.layout_problems(r["layout"]) if r.get("layout") else []
                    # round 11 iteration 2: a map text painted past the map window's edge (the i1 verifier found one by eye)
                    lay += ["map text cut off: %r" % t for t in (r.get("layout") or {}).get("clippedTexts", [])]
                    pf = r["panelFit"]
                    st = r.get("stem", {})
                    texts = r.get("texts", {})
                    stems = setup == "stems" and st.get("ready")
                    words = audit(texts, stems, bool(st.get("separating")))
                    # round 11 iteration 2: with Hear removed on, nothing may say the whole guitar plays
                    if r.get("removed"):
                        words += ["Hear removed on, but the screen says the guitar plays: %r" % t for where in ("map", "card")
                                  for t in texts.get(where, []) if re.search(r"you hear the whole guitar|the whole guitar, from its", t, re.I)]
                    # with the stems a box's share is the measured one (stem.boxKept), the same number everywhere it shows
                    if stems and st.get("boxKept"):
                        pct = st["boxKept"]["pct"]
                        for t in texts.get("map", []):
                            m = re.search(r"(\d+)% of the separated guitar", t)
                            if m and int(m.group(1)) != pct:
                                words.append("readout %s%% but measured %d%%: %r" % (m.group(1), pct, t))
                    ctrl = []
                    if setup != "stems" and st.get("separateShownCount") != 1:
                        ctrl.append("%d separation controls shown (want 1)" % st.get("separateShownCount", -1))
                    if setup == "stems" and st.get("separateShownCount"):
                        ctrl.append("a separation control shown with the stems")
                    if setup == "stems" and st.get("parts"):
                        ctrl.append("numbered spots in the stem view")
                    row = {"setup": setup, "state": state, "size": size, "layout": lay, "clipped": pf["clipped"], "squeezed": pf["squeezed"],
                           "overlaps": pf["overlaps"], "words": words, "control": ctrl, "stemState": st.get("state"), "mapSource": st.get("mapSource"),
                           "separate": {k: st.get(k) for k in ("separateWhere", "separateLabel", "separateAction", "separating", "line")},
                           "guiding": r["guiding"], "params": r["params"], "card": texts.get("card"), "map": texts.get("map"), "png": png if a.shots else None}
                    rows.append(row)
                    ok = not (lay or pf["clipped"] or pf["squeezed"] or pf["overlaps"] or words or ctrl)
                    print("%-8s %-10s %-9s %s  stemState %s  map %s  sep %s%s" % (setup, state, size, "ok  " if ok else "FAIL", st.get("state"),
                          st.get("mapSource"), st.get("separateWhere"), "" if ok else "  " + "; ".join(lay + pf["clipped"] + pf["squeezed"] + pf["overlaps"] + words + ctrl)[:400]),
                          flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    os.makedirs(a.out, exist_ok=True)
    json.dump(rows, open(os.path.join(a.out, "stem_states.json"), "w"), indent=1)
    bad = [r for r in rows if r["layout"] or r["clipped"] or r["squeezed"] or r["overlaps"] or r["words"] or r["control"]]
    L = ["# Round 11 (iso-trim): every Isolate state, layout and words", "",
         "%d states x 2 window sizes, track %s: %d with a problem." % (len(rows) // 2, a.track, len(bad)), "",
         "| setup | state | size | layout | panel | words | control | stem state | separation control |", "|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        L.append("| %s | %s | %s | %s | %s | %s | %s | %s | %s |" % (r["setup"], r["state"], r["size"], "; ".join(r["layout"]) or "clear",
                 "; ".join(r["clipped"] + r["squeezed"] + r["overlaps"]) or "fits", "; ".join(r["words"]) or "ok", "; ".join(r["control"]) or "ok",
                 r["stemState"], "%s %r" % (r["separate"]["separateWhere"], r["separate"]["separateLabel"])))
    open(os.path.join(a.out, "stem_states.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")


if __name__ == "__main__":
    main()
