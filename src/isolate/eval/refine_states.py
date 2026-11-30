"""Round 12 ("iso-refine"): every Isolate state with the Refine group closed and open, at 1600x900 and 1280x720, for the
layout and for what the screen says (dev-only). Built on stem_states.py (its states and setups), with round 12's rules:

  layout    map_pixels.layout_problems, the map texts painted past its edge, and panelFit (no control of the Isolate panel
            cut off, squeezed or over another; the panel itself inside the Practice tab)
  declutter with Refine closed, the only controls shown outside it are the close button, Refine itself, and in the status
            card the separation control (no stems) / its progress and Cancel (separating) / Step back (when it applies);
            nothing of the Refine group shows; with Refine open every one of its controls shows (the stem switch only with
            the stems)
  status    the status is said ONCE: without the stems "a guess from the mix" in exactly one shown text; with the stems
            "from its separated stem" / "inside your box" in at most one (the card)
  words     without the stems: no claim that a box keeps the guitar's tone or sound, no keep percentage, no "-0", no "+0";
            an isolation number only in the calibrated range's own sentence ("... about -2 to +8 dB" / "Guitar ... dB");
            exactly one separation control; the line that a clean guitar needs the stems; with the stems no part words
  range     without the stems the report's noStemRange text is on the map (when the map is shown) unless it is empty

  python -I refine_states.py --exe <riffrider.exe> --stems-cache <cache with stems> --model-cache <cache with the model only>
         --out <dir> [--track "AlbumDB - Karma"] [--shots <dir>]
"""
import argparse, json, os, re, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402
import map_pixels        # noqa: E402
from stem_states import NOSTEM, MODEL, STEMS, TONE, STEMWORDS   # noqa: E402

RANGE = re.compile(r"(about )?([+-]\d+|0) to ([+-]\d+|0) dB")
NUM = re.compile(r"[+-]\d+ ?dB")
PART = {"nomodel": NOSTEM + [("cardstep", ["--isolate-map-drag", "300@-0.6>1500@0.4!", "--isolate-map-drag", "400@-0.5>2500@0.5!"])],
        "model": MODEL,
        "stems": STEMS + [("cardstep", ["--isolate-map-drag", "200@-0.6>2500@0.6", "--isolate-card-step-back"])]}


def audit(r, setup, refine_open):
    texts = r.get("texts", {})
    st = r.get("stem", {})
    stems = setup == "stems" and st.get("ready")
    bad = []
    shown = [t for where in ("map", "card", "labels") for t in texts.get(where, [])]
    for where in ("map", "card", "labels", "tooltips"):
        for t in texts.get(where, []):
            if not stems and TONE.search(t):
                bad.append("%s: tone or kept claim without the stems: %r" % (where, t))
            if not stems and where in ("map", "card", "labels"):
                rest = RANGE.sub("", t)
                if NUM.search(rest) and "Rest" not in t and not re.fullmatch(r"[+-]\d+ dB", t.strip()):
                    bad.append("%s: a number outside the calibrated range's sentence: %r" % (where, t))
            if re.search(r"(?<![\d.])-0 dB|(?<![\d.])[-+]0 to|\+0 dB", t):
                bad.append("%s: '-0' / '+0': %r" % (where, t))
            if stems and STEMWORDS.search(t):
                bad.append("%s: a claim about which guitar or part with the stems: %r" % (where, t))
    status = sum(1 for t in shown if re.search(r"guess from the mix", t, re.I))
    if not stems and setup != "stems" and status != 1:
        bad.append("status 'a guess from the mix' said %d times (want once)" % status)
    if stems:
        n = sum(1 for t in shown if re.search(r"from its separated stem|inside your box", t, re.I))
        if n > 1:
            bad.append("status with the stems said %d times" % n)
    if not stems and not st.get("separating") and not re.search(r"clean guitar( sound)? needs the stems", " ".join(shown), re.I):
        bad.append("no visible line that a clean guitar needs the stems")
    if st.get("separating"):
        lab = (r.get("separation") or {}).get("label", "")
        if not re.search(r"Separating stems \d+% \u00b7 (about .* left|estimating\.\.\.|almost done)", lab):
            bad.append("progress label %r" % lab)
    ctrl = []
    if setup != "stems" and not st.get("separating") and st.get("separateShownCount") != 1:
        ctrl.append("%d separation controls shown (want 1)" % st.get("separateShownCount", -1))
    if setup == "stems" and st.get("separateShownCount"):
        ctrl.append("a separation control shown with the stems")
    ref = r.get("refine", {})
    places = ref.get("controls", [])
    if bool(ref.get("open")) != refine_open:
        ctrl.append("Refine is %s (want %s)" % ("open" if ref.get("open") else "closed", "open" if refine_open else "closed"))
    if not refine_open and any(c["place"] == "refine" for c in places):
        ctrl.append("Refine closed but shows %s" % [c["label"] for c in places if c["place"] == "refine"])
    card = ("Separate stems", "Separation progress", "Cancel", "Step back")
    if refine_open:
        # hidden by design: the card's controls when they do not apply, the stem switch without the stems, Bigger map in the
        # Spectrum view
        hidden = [c["label"] for c in places if c["place"] == "hidden" and c["label"] not in card
                  and not (c["label"] == "Guitar from its separated stem" and not stems)
                  and not (c["label"] == "Bigger map" and r.get("view") == "spectrum")]
        if hidden:
            ctrl.append("Refine open but hides %s" % hidden)
    vis = [c["label"] for c in places if c["place"] == "visible"]
    allowed = {"Refine", "Close"} | set(card)
    extra = [v for v in vis if v not in allowed]
    if extra:
        ctrl.append("always-visible controls beyond the allowed ones: %s" % extra)
    return bad, ctrl, status, vis


def readout_on_screen(r):
    """Round 12 iteration 3: the box's readout is on the map. Without the stems, when the report states a range for the box
    ("... about A to B dB", noStemRange.shown) the same "A to B dB" is in a text painted on the map; with the stems and a
    narrowed box, the measured share ("N% of the separated guitar" / "Measuring") is. None where it does not apply."""
    ns = r.get("range") or {}
    mp = r.get("map") or []
    if r.get("setup") != "stems" and ns.get("shown") and ns.get("text"):
        m = RANGE.search(ns["text"])
        return bool(m) and any(m.group(0).replace("about ", "") in t for t in mp)
    boxed = any("inside your box" in t for t in (r.get("card") or []))   # the status card: the separated guitar inside a box
    if r.get("setup") == "stems" and boxed and "removed" not in r.get("state", "") and r.get("state") != "spectrum":
        return any(re.search(r"\d+% of the (separated )?guitar|Measuring", t) for t in mp)
    return None


def write_md(rows, out, track):
    skipped = [r for r in rows if r.get("skipped")]
    rows = [r for r in rows if not r.get("skipped")]
    for r in rows:
        r["readoutShown"] = readout_on_screen(r)
    bad = [r for r in rows if r["layout"] or r["clipped"] or r["squeezed"] or r["overlaps"] or r["words"] or r["control"] or r["readoutShown"] is False]
    L = ["# Round 12 (iso-refine): every Isolate state, Refine closed and open, layout, declutter and words", "",
         "%d screens (states x Refine closed / open x 2 window sizes), track %s: %d with a problem; %d skipped (%s)." % (
             len(rows), track, len(bad), len(skipped), ", ".join(sorted(set("%s %s" % (r["setup"], r["state"]) for r in skipped))) or "none"),
         "Readout on the map where the report states one (iteration 3): %d of %d screens." % (
             sum(1 for r in rows if r["readoutShown"]), sum(1 for r in rows if r["readoutShown"] is not None)), "",
         "| setup | state | Refine | size | layout | panel | words | controls | always visible | status said | readout on the map |",
         "|---|---|---|---|---|---|---|---|---|---|---|"]
    for r in rows:
        L.append("| %s | %s | %s | %s | %s | %s | %s | %s | %s | %d | %s |" % (r["setup"], r["state"], "open" if r["refine"] else "closed", r["size"],
                 "; ".join(r["layout"]) or "clear", "; ".join(r["clipped"] + r["squeezed"] + r["overlaps"]) or "fits", "; ".join(r["words"]) or "ok",
                 "; ".join(r["control"]) or "ok", ", ".join(r["visible"]), r["statusCount"],
                 "-" if r["readoutShown"] is None else ("yes" if r["readoutShown"] else "NO")))
    open(os.path.join(out, "refine_states.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--model-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--track", default="AlbumDB - Karma")
    ap.add_argument("--shots", default="")
    ap.add_argument("--only", default="", help="comma list of setups (nomodel, model, stems)")
    ap.add_argument("--from-json", action="store_true", help="only rewrite refine_states.md from --out's refine_states.json")
    a = ap.parse_args()
    if a.from_json:
        write_md(json.load(open(os.path.join(a.out, "refine_states.json"), encoding="utf-8")), a.out, a.track)
        return
    work = tempfile.mkdtemp(prefix="refine_states_")
    empty = os.path.join(work, "emptydeps")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    setups = {"nomodel": lambda: se.App(a.exe, os.path.join(work, "cache-nomodel"), deps=empty),
              "model": lambda: se.App(a.exe, a.model_cache, deps=r"C:\dev\deps\riffrider"),
              "stems": lambda: se.App(a.exe, a.stems_cache)}
    if a.only:
        setups = {k: v for k, v in setups.items() if k in a.only.split(",")}
    mix = os.path.join(se.SET, a.track, "mixture.wav")
    rows = []
    try:
        for setup, mk in setups.items():
            app = mk()
            for state, extra in PART[setup]:
                for refine in (False, True):
                    for size in ("1600x900", "1280x720"):
                        tag = "%s-%s-%s-%s" % (setup, state, "refine" if refine else "closed", size)
                        png = os.path.join(a.shots or work, tag + ".png")
                        rep = os.path.join(work, tag + ".json")
                        args = (["--load", mix, "--loop", "0:25", "--window", size, "--isolate-panel", "open"] + extra +
                                (["--isolate-refine", "open"] if refine else []) + ["--isolate-report", rep, "--screenshot", png])
                        try:
                            app.run(args)
                        except RuntimeError as ex:   # round 12 i2: with box 1 the vouched box a map may number no spot 2
                            if "has no spot" not in str(ex):
                                raise
                            rows.append({"setup": setup, "state": state, "refine": refine, "size": size, "skipped": "the map numbers no such spot"})
                            print("%-8s %-10s %-7s %-9s skipped (the map numbers no such spot)" % (setup, state, "refine" if refine else "closed", size), flush=True)
                            continue
                        r = json.load(open(rep, encoding="utf-8"))
                        lay = map_pixels.layout_problems(r["layout"]) if r.get("layout") else []
                        lay += ["map text cut off: %r" % t for t in (r.get("layout") or {}).get("clippedTexts", [])]
                        pf = r["panelFit"]
                        words, ctrl, status, vis = audit(r, setup, refine)
                        st = r.get("stem", {})
                        row = {"setup": setup, "state": state, "refine": refine, "size": size, "layout": lay, "clipped": pf["clipped"],
                               "squeezed": pf["squeezed"], "overlaps": pf["overlaps"], "words": words, "control": ctrl, "statusCount": status,
                               "visible": vis, "stemState": st.get("state"), "range": r.get("noStemRange"), "separation": r.get("separation"),
                               "card": r.get("texts", {}).get("card"), "map": r.get("texts", {}).get("map"), "png": png if a.shots else None}
                        rows.append(row)
                        ok = not (lay or pf["clipped"] or pf["squeezed"] or pf["overlaps"] or words or ctrl)
                        print("%-8s %-10s %-7s %-9s %s  visible %s  status %d%s" % (setup, state, "refine" if refine else "closed", size, "ok  " if ok else "FAIL",
                              vis, status, "" if ok else "  " + "; ".join(lay + pf["clipped"] + pf["squeezed"] + pf["overlaps"] + words + ctrl)[:500]), flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    os.makedirs(a.out, exist_ok=True)
    json.dump(rows, open(os.path.join(a.out, "refine_states.json"), "w"), indent=1)
    write_md(rows, a.out, a.track)


if __name__ == "__main__":
    main()
