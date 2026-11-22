"""Round 9 ("iso-guided"): guided hand-tuning as a first-time player meets it (dev-only; never shipped).

The blind first-time user of round 7 iteration 8 saw box 1 thin on the map, took it for a thin sound and widened it, which
let the band back in. This checks, on every excerpt of the guitar eval set with NO model (an empty private models folder,
an empty private cache, a fresh private settings file per run; the whole excerpt as the loop, the Isolate panel opened as
the app lays it out), what the screen says and does:

  fresh       the whole window at 1600x900 right after loading: the guidance card in the control column (shown, its
              lines, its "Use box 1"), the map's guidance, nothing crowding (map_pixels.layout_problems) and no control of the
              Isolate panel cut off, squeezed or over another (--isolate-report panelFit); also at 1280x720 and with the
              Bigger map
  use         "Use box 1" (--isolate-guide-use): the region is exactly the map's spot 1 (what the card described)
  widen       box 1's high edge dragged an octave up on the map (--isolate-map-widen 12): whether the warning shows, in the
              readout during the drag (--isolate-map-readout on) and in its callout after it, normal, Bigger map and 1280x720
  stepback    the callout's Step back: box 1 again, no warning
  warning     how well the warning tells a widening that lets the band back in: box 1 widened by 3, 6, 12 and 24 semitones
              (high edge), each the app's estimate and warning, against the TRUE gain of that box through the app's own
              mask with the true stems (fit_eval.batch); "lets the band back in" = the true gain at least 3 dB below box 1's

  python -I guided_eval.py --exe <riffrider.exe> --out <dir> [--tracks "a;b"] [--user-dir <dir>] [--shots-dir <dir>]

--user-dir: also the blind user test images (the fresh state, whole window 1600x900) as NN.png with key.json.
--shots-dir: keep every state's screenshot (<track>_<state>.png). Writes <out>/guided_eval.json and guided_eval.md.
"""
import argparse, json, os, random, shutil, sys, tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fit_eval as fe   # noqa: E402
import map_pixels       # noqa: E402

STATES = {
    "fresh": ("1600x900", []),
    "fresh1280": ("1280x720", []),
    "freshbig": ("1600x900", ["--isolate-map-big", "on"]),
    "use": ("1600x900", ["--isolate-guide-use"]),
    "widenlive": ("1600x900", ["--isolate-guide-use", "--isolate-map-widen", "12", "--isolate-map-readout", "on"]),
    "widen": ("1600x900", ["--isolate-guide-use", "--isolate-map-widen", "12"]),
    "widenbig": ("1600x900", ["--isolate-map-big", "on", "--isolate-spot", "1", "--isolate-map-widen", "12"]),   # Bigger map: no card, the number
    "widen1280": ("1280x720", ["--isolate-guide-use", "--isolate-map-widen", "12"]),
    "use1280": ("1280x720", ["--isolate-guide-use"]),
    "stepback": ("1600x900", ["--isolate-guide-use", "--isolate-map-widen", "12", "--isolate-step-back"]),
}
WIDEN = (3, 6, 12, 24)


def region(rep):
    p = rep["params"]
    pl, ph = (p["panLo"], p["panHi"]) if p.get("panOn") else (-1.0, 1.0)
    return [p["lowHz"], p["highHz"], pl, ph]


def same_box(a, b, tol=1e-3):
    return a is not None and b is not None and all(abs(x - y) <= tol * max(1.0, abs(y)) for x, y in zip(a, b))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--tracks", default="")
    ap.add_argument("--user-dir", default="")
    ap.add_argument("--shots-dir", default="")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    for d in (a.user_dir, a.shots_dir):
        if d:
            os.makedirs(d, exist_ok=True)
    work = tempfile.mkdtemp(prefix="guided_")
    empty = os.path.join(work, "cache")
    os.makedirs(os.path.join(empty, "models"), exist_ok=True)
    app = fe.App(a.exe, empty)
    app.env["RIFFRIDER_DEPS"] = empty            # a fresh install: no models and no local checkpoint to make them from
    app.env.pop("RIFFRIDER_MODEL_DIR", None)
    names = a.tracks.split(";") if a.tracks else sorted(os.listdir(fe.SET))
    rows, key = [], {}
    order = list(range(len(names)))
    random.Random(2026).shuffle(order)     # the user images are numbered in a shuffled order (key.json maps them)
    try:
        for n, name in enumerate(names, 1):
            tr = fe.Track(name, work)
            row = dict(track=name, states={})

            def run(extra, size="1600x900", shot=None):
                rep = os.path.join(tr.dir, "rep.json")
                settings = os.path.join(tr.dir, "settings.ini")
                if os.path.exists(settings):
                    os.remove(settings)
                argv = ["--load", tr.mix_path, "--loop", "0:25", "--isolate-panel", "open", "--window", size, "--no-audio",
                        "--settings", settings] + extra + ["--isolate-report", rep]
                if shot:
                    argv += ["--screenshot", shot]
                log = app.run(argv + ["--exit-after", "0.1"])
                r = json.load(open(rep, encoding="utf-8"))
                os.remove(rep)
                if os.path.exists(settings):
                    os.remove(settings)
                return r, log

            for st, (size, extra) in STATES.items():
                shot = os.path.join(a.shots_dir or tr.dir, "%02d_%s.png" % (n, st))
                r, log = run(extra, size, shot)
                lay = r["layout"]
                row["states"][st] = dict(
                    size=size, guiding=r["guiding"], region=region(r), layout_problems=map_pixels.layout_problems(lay),
                    panel=r["panelFit"], card=r["guide"]["cardShown"], cardLines=r["guide"]["lines"], useEnabled=r["guide"]["useEnabled"],
                    box1=r["guide"]["box1"], stepBack=r["stepBack"], shown={k: bool(lay.get(k)) for k in ("readout", "warn", "stepButton", "box", "caption")})
                if st == "fresh" and a.user_dir:
                    img = "%02d.png" % (order[n - 1] + 1)
                    shutil.copyfile(shot, os.path.join(a.user_dir, img))
                    key[img] = name
                if not a.shots_dir:
                    os.remove(shot)
            b1 = row["states"]["fresh"]["box1"]
            row["box1"] = b1
            box1 = [b1["lowHz"], b1["highHz"], b1["panLo"], b1["panHi"]] if b1 else None
            row["use_is_box1"] = same_box(row["states"]["use"]["region"], box1)
            row["stepback_is_box1"] = same_box(row["states"]["stepback"]["region"], box1) and not row["states"]["stepback"]["stepBack"]["warning"]
            # the warning against the truth: box 1 widened by S semitones (high edge, through the map's handlers)
            ws = []
            for s in WIDEN:
                r, _ = run(["--isolate-guide-use", "--isolate-map-widen", str(s)])
                ws.append(dict(semis=s, region=region(r), warning=r["stepBack"]["warning"], estGainDb=r["stepBack"].get("nowGainDb"),
                               estKeepDb=r["stepBack"].get("nowKeepDb"), refGainDb=r["stepBack"]["ref"]["gainDb"] if r["stepBack"]["ref"] else None))
            specs = [fe.rect_spec(*box1)] + [fe.rect_spec(*w["region"]) for w in ws] if box1 else []
            sc = fe.batch(app, tr, specs) if specs else {}
            if box1:
                row["box1_true"] = sc[specs[0]]
                for w, sp in zip(ws, specs[1:]):
                    w["true"] = sc[sp]
                    w["true_drop"] = float(row["box1_true"]["grr_gain"] - sc[sp]["grr_gain"])
                    w["lets_band_in"] = bool(w["true_drop"] >= 3.0)
            row["widen"] = ws
            rows.append(row)
            print("%-42s box1 %s true %+.1f / %.1f; warnings %s; true drops %s" % (
                name, "%.0f-%.0f Hz %.2f..%.2f" % tuple(box1) if box1 else "-", row.get("box1_true", {}).get("grr_gain", float("nan")),
                row.get("box1_true", {}).get("keep", float("nan")), [int(w["warning"]) for w in ws],
                ["%+.1f" % w.get("true_drop", float("nan")) for w in ws]), flush=True)
            json.dump(rows, open(os.path.join(a.out, "guided_eval.json"), "w"), indent=1)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    if a.user_dir:
        json.dump({"images": dict(sorted(key.items())), "note": "each image: the excerpt's whole 25 s as the loop, Isolate panel opened, fresh install (empty cache, "
                   "no model, fresh settings), nothing else set; whole app window 1600x900"}, open(os.path.join(a.user_dir, "key.json"), "w"), indent=1)
    write_md(rows, a.out)


def write_md(rows, out):
    L = ["# Guided hand-tuning as a first-time player meets it (round 9, iso-guided)", "",
         "No model (empty models folder), fresh cache and settings per run, the whole 25 s excerpt as the loop, the Isolate panel "
         "opened. See the docstring of guided_eval.py for the states.", ""]
    n = len(rows)
    def cnt(f):
        return sum(1 for r in rows if f(r))
    st_names = list(STATES)
    L += ["| check | result |", "|---|---|"]
    L.append("| fresh load: the guidance card shown with Use box 1 enabled (1600x900 / 1280x720) | %d / %d of %d |" % (
        cnt(lambda r: r["states"]["fresh"]["card"] and r["states"]["fresh"]["useEnabled"]), cnt(lambda r: r["states"]["fresh1280"]["card"]), n))
    L.append("| Use box 1 makes exactly the map's spot 1 the region | %d of %d |" % (cnt(lambda r: r["use_is_box1"]), n))
    L.append("| box 1 widened an octave (high edge): warning shown during the drag / in the callout after it | %d / %d of %d |" % (
        cnt(lambda r: r["states"]["widenlive"]["stepBack"]["warning"] and r["states"]["widenlive"]["shown"]["readout"]),
        cnt(lambda r: r["states"]["widen"]["shown"]["warn"] and r["states"]["widen"]["shown"]["stepButton"]), n))
    L.append("| Step back gives box 1 back, no warning | %d of %d |" % (cnt(lambda r: r["stepback_is_box1"]), n))
    bad = []
    for r in rows:
        for st in st_names:
            s = r["states"][st]
            p = s["panel"]
            if s["layout_problems"] or p["clipped"] or p["squeezed"] or p["overlaps"]:
                bad.append("%s %s: %s" % (r["track"], st, "; ".join(s["layout_problems"] + p["clipped"] + p["squeezed"] + p["overlaps"])))
    L.append("| nothing crowds on the map and no Isolate control is cut off, squeezed or over another, in %d states x %d excerpts | %d of %d clear |" % (
        len(st_names), n, len(st_names) * n - len(bad), len(st_names) * n))
    ws = [w for r in rows for w in r["widen"] if "true" in w]
    tp = sum(1 for w in ws if w["warning"] and w["lets_band_in"])
    fp = sum(1 for w in ws if w["warning"] and not w["lets_band_in"])
    fn = sum(1 for w in ws if not w["warning"] and w["lets_band_in"])
    tn = sum(1 for w in ws if not w["warning"] and not w["lets_band_in"])
    L.append("| widening warning vs the truth (box 1 widened 3 / 6 / 12 / 24 semitones; true gain at least 3 dB below box 1 = lets the band "
             "back in) | %d warned of %d that let the band back in (recall %.2f); %d warned of %d that did not (precision %.2f) |" % (
                 tp, tp + fn, tp / max(1, tp + fn), fp, fp + tn, tp / max(1, tp + fp)))
    if bad:
        L += ["", "Layout problems:", ""] + ["- " + b for b in bad]
    L += ["", "## Per excerpt (box 1 = what the card and the map's guidance line describe; true = through the app's mask with the true stems)", "",
          "| excerpt | box 1 | est gain / keep | true gain / keep | an octave wider: est / true gain, warned | card lines |", "|---|---|---|---|---|---|"]
    for r in rows:
        b = r["box1"]
        w12 = next((w for w in r["widen"] if w["semis"] == 12), None)
        L.append("| %s | %s | %s | %s | %s | %s |" % (
            r["track"], "%.0f-%.0f Hz, %.2f..%.2f" % (b["lowHz"], b["highHz"], b["panLo"], b["panHi"]) if b else "-",
            "%+.1f / %.1f" % (b["gainDb"], b["keepDb"]) if b else "-",
            "%+.1f / %.1f" % (r["box1_true"]["grr_gain"], r["box1_true"]["keep"]) if "box1_true" in r else "-",
            "%+.1f / %+.1f, %s" % (w12["estGainDb"], w12["true"]["grr_gain"], "yes" if w12["warning"] else "no") if w12 and "true" in w12 else "-",
            " / ".join(r["states"]["fresh"]["cardLines"]).replace("|", "/")))
    L += ["", "## Widening against the truth", "", "| excerpt | +3 st | +6 st | +12 st | +24 st |", "|---|---|---|---|---|"]
    for r in rows:
        cells = []
        for w in r["widen"]:
            cells.append("est %+.1f, true %+.1f (drop %+.1f), %s" % (w["estGainDb"] or 0, w["true"]["grr_gain"], w["true_drop"], "WARNED" if w["warning"] else "-")
                         if "true" in w else "-")
        L.append("| %s | %s |" % (r["track"], " | ".join(cells)))
    open(os.path.join(out, "guided_eval.md"), "w", encoding="utf-8").write("\n".join(L) + "\n")


if __name__ == "__main__":
    main()
