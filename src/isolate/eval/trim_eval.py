"""Round 11 ("iso-trim"): the stem state with the two-guitar guess removed, scored with the TRUE stems through the app's own
mask (dev-only).

Needs a private stems cache (RIFFRIDER_CACHE) where the app itself has separated the 13 guitar eval excerpts (load each with
the model available and --stems-separate --stems-wait). Every app run gets a private settings file, a log and --exit-after;
nothing reads or writes the user's settings or data.

  S1  the state on opening Isolate (--load, --loop 0:25, --isolate-panel open; --isolate-map builds the map at once, as the
      panel's timer does a moment later): the whole guitar from its stem. Bars: mean gain >= +12 dB, mean kept >= -3 dB,
      >= +8 dB keeping >= -6 dB on >= 12 of 13.
  S3  the stem state narrowed to the (p6) box of results/fit_eval.json DRAWN WITH THE MAP'S MOUSE HANDLERS
      (--isolate-map-drag "LO@PL>HI@PH!", Shift held so no snap; a p6 box whose top is the L row starts on the full-width
      box's edge): the region must be that box, and it never loses more than 0.5 dB of gain against S1.
  S3b Step back after that (--isolate-step-back): the whole guitar again.
  S4  the numbered spots shown in the stem state (the report's stem.parts / map spots): every one keeps >= -9 dB of the
      guitar, or none is shown (round 11: none).
  S6  drags through the map's mouse handlers that start on the full-width box's top edge, bottom edge, the L row and the R
      row (the list DRAGS): the guitar kept never below -12 dB.
  text  the stem state's texts (texts.map / card / labels / tooltips of --isolate-report): no "two guitars", "lead",
      "rhythm", "likely", "part".

  python -I trim_eval.py --exe <riffrider.exe> --cache <private stems cache> --out <dir> [--only S1,S3,S6]
"""
import argparse, json, os, re, shutil, subprocess, sys, tempfile, uuid
import numpy as np
import soundfile as sf

SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
SR = 44100
SKIP = SR
HERE = os.path.dirname(os.path.abspath(__file__))
# S6: (name, from HZ@PAN, to HZ@PAN). The L row is the map's top row (its middle: -0.96), the R row its bottom row.
DRAGS = [
    ("top edge straight down to the R row", "1000@-1", "1000@0.98"),
    ("top edge down a quarter", "1000@-1", "1000@-0.5"),
    ("top edge down past the middle", "600@-1", "600@0.3"),
    ("top edge along the L row", "300@-1", "3000@-1"),
    ("top edge to the bottom right (full height)", "200@-1", "4000@1"),
    ("top edge to the middle", "200@-1", "3000@0"),
    ("bottom edge straight up to the L row", "1000@1", "1000@-0.98"),
    ("bottom edge up a quarter", "1000@1", "1000@0.5"),
    ("bottom edge to the top right (full height)", "200@1", "4000@-1"),
    ("bottom edge to the middle", "200@1", "3000@0"),
    ("L row straight down", "1000@-0.96", "1000@0.96"),
    ("L row to the R row, across", "250@-0.96", "4000@0.96"),
    ("R row straight up", "1000@0.96", "1000@-0.96"),
    ("R row to the L row, across", "250@0.96", "4000@-0.96"),
    # round 11 iteration 2: the round 11 verifier's diagonal drags (34 of 179 real-mouse drags of these kinds failed in i1)
    ("top edge diagonal to -0.3", "150@-1", "5000@-0.3"),
    ("top edge diagonal to +0.2", "400@-1", "2500@0.2"),
    ("bottom edge diagonal to +0.3", "150@1", "5000@0.3"),
    ("L row diagonal to the middle", "200@-0.96", "3000@0"),
    ("R row diagonal to the middle", "200@0.96", "3000@0"),
    ("top edge straight down to the middle", "1500@-1", "1500@0"),
    ("top edge to 1 kHz at -0.2", "800@-1", "1000@-0.2"),
]
WORDS = re.compile(r"two guitars|\blead\b|rhythm|likely|\bparts?\b", re.I)


class App:
    def __init__(self, exe, cache, deps=None):
        self.exe = os.path.abspath(exe)
        self.env = dict(os.environ, RIFFRIDER_CACHE=cache)
        if deps:
            self.env["RIFFRIDER_DEPS"] = deps
        self.tmp = tempfile.mkdtemp(prefix="trim_eval_")

    def run(self, args, timeout=900):
        ini = os.path.join(self.tmp, uuid.uuid4().hex + ".ini")
        log = os.path.join(self.tmp, uuid.uuid4().hex + ".log")
        a = list(args) + ["--settings", ini, "--log", log, "--exit-after", "0.1"]
        p = subprocess.run([self.exe] + a, capture_output=True, text=True, env=self.env, timeout=timeout)
        out = open(log, encoding="utf-8", errors="replace").read() if os.path.exists(log) else p.stderr
        for f in (ini, log):
            if os.path.exists(f):
                os.remove(f)
        if p.returncode != 0:
            raise RuntimeError("riffrider %s -> %d\n%s" % (" ".join(args), p.returncode, out[-3000:]))
        return out


def cut(x):
    return x[SKIP:len(x) - SKIP].astype(np.float64)


def energy(x):
    return float((cut(x) ** 2).sum())


def db(v):
    return 10 * np.log10(max(v, 1e-30))


def read(path):
    x, _ = sf.read(path, dtype="float32", always_2d=True)
    return x


def apply(app, mix, gp, rp, extra, work, appstem=None):
    rep = os.path.join(work, "report.json")
    og, orr, oa = os.path.join(work, "og.wav"), os.path.join(work, "or.wav"), os.path.join(work, "oa.wav")
    pairs = "%s=%s,%s=%s" % (gp, og, rp, orr) + ("," + "%s=%s" % (appstem, oa) if appstem else "")
    log = app.run(["--load", mix, "--loop", "0:25", "--window", "1600x900", "--isolate-panel", "open", "--isolate-map"] + extra +
                  ["--isolate-report", rep, "--isolate-apply", pairs])
    r = json.load(open(rep, encoding="utf-8"))
    out = {"g": read(og), "r": read(orr)}
    if appstem:
        out["a"] = read(oa)
    for f in (og, orr, rep) + ((oa,) if appstem else ()):
        os.remove(f)
    return out, r, log


def app_stem(mix, cache):
    """The app's own separated guitar of this excerpt (the private cache, keyed by the file's SHA-256)."""
    import hashlib
    h = hashlib.sha256(open(mix, "rb").read()).hexdigest()
    p = os.path.join(cache, "stems", h, "bs_roformer_sw", "guitar.wav")
    return p if os.path.exists(p) else None


def readout_check(out, stem, rep):
    """What the readout says (stem.boxKept, the number on screen) against what the box's mask keeps of the app's own stem
    (the whole 25 s loop, as the app measures it, and without the first and last second)."""
    bk = (rep.get("stem") or {}).get("boxKept")
    if not bk or "a" not in out:
        return None
    n = min(len(out["a"]), len(stem), 25 * SR)
    ea, es = float((out["a"][:n].astype(np.float64) ** 2).sum()), float((stem[:n].astype(np.float64) ** 2).sum())
    actual = db(ea / es)
    inner = db(energy(out["a"][:n]) / energy(stem[:n]))
    pct = int(round(100 * 10 ** (min(0.0, actual) / 10)))
    return {"shownPct": bk["pct"], "shownDb": bk["db"], "actualDb": actual, "actualPct": pct, "actualInnerDb": inner,
            "diffDb": bk["db"] - actual, "pctDiff": bk["pct"] - pct}


def score(out, true):
    gain = db(energy(out["g"]) / energy(out["r"])) - db(energy(true["g"]) / energy(true["r"]))
    return gain, db(energy(out["g"]) / energy(true["g"]))


def region(r):
    p = r["params"]
    return {k: p.get(k) for k in ("on", "stemMask", "lowHz", "highHz", "panOn", "panLo", "panHi", "amountDb")}


def texts(r):
    t = r.get("texts", {})
    out = []
    for k in ("map", "card", "labels", "tooltips"):
        v = t.get(k, [])
        out += [x for x in (v if isinstance(v, list) else [v]) if isinstance(x, str)]
    out += [x for x in r.get("guide", {}).get("lines", []) if isinstance(x, str)]
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default="S1,S3,S6")
    ap.add_argument("--match", default="")
    a = ap.parse_args()
    only = set(a.only.split(","))
    app = App(a.exe, a.cache)
    work = tempfile.mkdtemp(prefix="trim_eval_work_")
    fit = {r["track"]: r for r in json.load(open(os.path.join(HERE, "results", "fit_eval.json"), encoding="utf-8"))}
    res = {"S1": {}, "S3": {}, "S4": {}, "S6": {}, "text": {}}
    try:
        for name in [n for n in sorted(os.listdir(SET)) if not a.match or re.search(a.match, n, re.I)]:
            d = os.path.join(SET, name)
            mix = os.path.join(d, "mixture.wav")
            m, g = read(mix), read(os.path.join(d, "guitar.wav"))
            n = min(len(m), len(g))
            m, g = m[:n], g[:n]
            gp, rp = os.path.join(work, "g.wav"), os.path.join(work, "r.wav")
            sf.write(gp, g, SR, subtype="FLOAT")
            sf.write(rp, m - g, SR, subtype="FLOAT")
            true = {"g": g, "r": m - g}
            ast = app_stem(mix, a.cache)
            astd = read(ast) if ast else None
            out, rep, _ = apply(app, mix, gp, rp, [], work)
            s1g, s1k = score(out, true)
            st = rep.get("stem", {})
            res["S1"][name] = {"gain": s1g, "keep": s1k, "region": region(rep), "stemState": st.get("state"), "mapSource": st.get("mapSource"),
                               "guiding": rep.get("guiding"), "cardLines": rep.get("guide", {}).get("lines")}
            res["S4"][name] = {"parts": st.get("parts"), "mapSpots": len(rep.get("map", {}).get("spots", []) or []) if isinstance(rep.get("map"), dict) else None}
            bad = sorted({w.group(0).lower() for t in texts(rep) for w in [WORDS.search(t)] if w})
            res["text"][name] = {"flagged": bad, "texts": texts(rep)}
            line = "%-40s S1 %+.2f / %.2f (stem state %s, spots %d)" % (name[:40], s1g, s1k, st.get("state"), len(st.get("parts") or []))
            if "S3" in only:
                p6 = fit[name]["p6"]
                mm = re.search(r"f=([\d.]+)-([\d.]+)", p6["spec"])
                lo, hi = float(mm.group(1)), float(mm.group(2))
                pm = re.search(r"pan=([-\d.]+)\.\.([-\d.]+)", p6["spec"])
                pl, ph = (float(pm.group(1)), float(pm.group(2))) if pm else (-1.0, 1.0)
                if pl <= -0.999 and ph >= 0.999:   # the whole stereo width: a box from inside, then its top edge to the border
                    mid = (lo * hi) ** 0.5
                    drag = "%.4f@-0.5000>%.4f@1.0000!,%.4f@-0.5000>%.4f@-1.0000!" % (lo, hi, mid, mid)
                elif pl <= -0.999:   # from its inner corner to the L row
                    drag = "%.4f@%.4f>%.4f@%.4f!" % (hi, ph, lo, pl)
                else:
                    drag = "%.4f@%.4f>%.4f@%.4f!" % (lo, pl, hi, ph)
                o3, r3, _ = apply(app, mix, gp, rp, ["--isolate-map-drag", drag], work, ast)
                g3, k3 = score(o3, true)
                ro3 = readout_check(o3, astd, r3)
                q = region(r3)
                exact = abs(q["lowHz"] - lo) / lo < 0.01 and abs(q["highHz"] - hi) / hi < 0.01 and \
                    (abs((q["panLo"] if q["panOn"] else -1) - pl) < 0.03 and abs((q["panHi"] if q["panOn"] else 1) - ph) < 0.03)
                o3b, r3b, _ = apply(app, mix, gp, rp, ["--isolate-map-drag", drag.split(",")[0], "--isolate-step-back"], work)
                g3b, k3b = score(o3b, true)
                qb = region(r3b)
                whole = qb["stemMask"] and qb["lowHz"] <= 20.5 and qb["highHz"] >= 19999 and not qb["panOn"]
                res["S3"][name] = {"drag": drag, "p6": p6["spec"], "region": q, "isP6": bool(exact), "stemOnly": s1g, "p6Gain": g3, "p6Keep": k3,
                                   "loss": s1g - g3, "pass": bool(exact and s1g - g3 <= 0.5), "readout": ro3,
                                   "stepBack": {"gain": g3b, "keep": k3b, "region": qb, "whole": bool(whole)}}
                line += "   S3 p6 %+.2f / %.2f (loss %.2f, box %s, step back whole %s)" % (g3, k3, s1g - g3, "ok" if exact else "WRONG", whole)
            print(line, flush=True)
            if "S6" in only:
                res["S6"][name] = {}
                for label, f0, f1 in DRAGS:
                    o6, r6, _ = apply(app, mix, gp, rp, ["--isolate-map-drag", "%s>%s!" % (f0, f1)], work, ast)
                    g6, k6 = score(o6, true)
                    res["S6"][name][label] = {"from": f0, "to": f1, "gain": g6, "keep": k6, "region": region(r6), "pass": bool(k6 >= -12.0),
                                              "readout": readout_check(o6, astd, r6)}
                    print("    S6 %-44s keep %6.2f  gain %+.2f  %s" % (label, k6, g6, "" if k6 >= -12 else "FAIL"), flush=True)
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(app.tmp, ignore_errors=True)
    s1 = list(res["S1"].values())
    summ = {"S1": {"meanGain": float(np.mean([x["gain"] for x in s1])), "meanKeep": float(np.mean([x["keep"] for x in s1])),
                   "n8at6": sum(1 for x in s1 if x["gain"] >= 8 and x["keep"] >= -6), "n": len(s1)}}
    summ["S1"]["pass"] = summ["S1"]["meanGain"] >= 12 and summ["S1"]["meanKeep"] >= -3 and summ["S1"]["n8at6"] >= 12
    if res["S3"]:
        summ["S3"] = {"maxLoss": max(x["loss"] for x in res["S3"].values()), "allP6": all(x["isP6"] for x in res["S3"].values()),
                      "stepBackWhole": all(x["stepBack"]["whole"] for x in res["S3"].values()),
                      "pass": all(x["pass"] for x in res["S3"].values())}
    summ["S4"] = {"spotsShown": sum(len(x["parts"] or []) for x in res["S4"].values()), "pass": all(not x["parts"] for x in res["S4"].values())}
    if res["S6"]:
        ks = [(n, l, v["keep"]) for n, d in res["S6"].items() for l, v in d.items()]
        summ["S6"] = {"minKeep": min(k for _, _, k in ks), "fails": [(n, l, k) for n, l, k in ks if k < -12], "n": len(ks)}
        summ["S6"]["pass"] = not summ["S6"]["fails"]
    ros = [x["readout"] for x in res["S3"].values() if x.get("readout")] +           [v["readout"] for d in res["S6"].values() for v in d.values() if v.get("readout")]
    if ros:
        summ["readout"] = {"n": len(ros), "maxAbsDiffDb": max(abs(x["diffDb"]) for x in ros), "maxAbsPctDiff": max(abs(x["pctDiff"]) for x in ros)}
    summ["text"] = {"flagged": {n: v["flagged"] for n, v in res["text"].items() if v["flagged"]}}
    res["summary"] = summ
    os.makedirs(a.out, exist_ok=True)
    json.dump(res, open(os.path.join(a.out, "trim_eval.json"), "w"), indent=1)
    print(json.dumps(summ, indent=1))


if __name__ == "__main__":
    main()
