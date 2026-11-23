"""Round 10 ("iso-stem"): the guitar from its stem, scored with the TRUE stems through the app's own mask (dev-only).

Needs a private stems cache (RIFFRIDER_CACHE) where the app itself has separated every input (the 13 guitar eval excerpts
and the two-guitar mixes of two_guitar_mixes.py): load each in the app with the model available and let it separate
(--stems-separate --stems-wait, what the Stems tab's button does), e.g. with stem-cache.ps1. Every run here gets a
private settings file and --exit-after; nothing reads or writes the user's settings or data.

  S1  the guided state a player gets on opening Isolate with the stems cached (--load, --loop 0:25, --isolate-panel open;
      --isolate-map only builds the map at once, as the panel's timer does a moment later): the whole guitar from its stem
      (Params::stemMask, the band 20 Hz - 20 kHz, no stereo window, the rest at -40 dB). The true guitar and rest
      (mixture - guitar) are pushed through the mask the app computes (--isolate-apply). Bars: mean gain >= +12 dB, mean
      guitar kept >= -3 dB, >= +8 dB keeping >= -6 dB on >= 12 of 13.
  S1b the same state through --isolate-batch (stem=mask): must equal S1 (the guided state is exactly that mask).
  S2  six two-guitar mixes (two_guitar_mixes.py; lead = one excerpt's guitar with that excerpt's rest, rhythm = another
      excerpt's guitar 6 dB under it): lead over (rhythm + rest) in the stem-only state and after clicking spot 1 of the
      stem view (--isolate-spot 1). Bar: spot 1 improves it by >= +6 dB keeping >= -6 dB of the lead on 3 of the 3 apart
      mixes; the overlapping ones are reported, no bar.
  S3  the 13 excerpts: the stem state narrowed to the (p6) box of results/fit_eval.json (the oracle box that keeps -6 dB of
      the guitar from the mix) never loses more than 0.5 dB of gain against the stem-only state.
  ref (info) the stem state against the mix-only states of the same build: box 1 on a fresh load with no model (what
      round 9 put on), and the stem's own fidelity: SI-SDR of the app's guitar stem itself and of the stem-share mask
      against the true guitar, and the app's stems against the separation in C:/dev/deps/riffrider/_eval/native_std.

Usage: evalvenv\\Scripts\\python.exe -I src\\isolate\\eval\\stem_eval.py --exe build\\riffrider.exe --cache <private cache>
         --two <two-guitar mixes dir> --out src\\isolate\\eval\\results [--nomodel-cache <dir>]
"""
import argparse, json, os, sys, tempfile, shutil, subprocess, uuid
import numpy as np
import soundfile as sf

SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
NATIVE = r"C:/dev/deps/riffrider/_eval/native_std/guitar"
SR = 44100
SKIP = SR
HERE = os.path.dirname(os.path.abspath(__file__))


class App:
    def __init__(self, exe, cache, deps=None):
        self.exe = os.path.abspath(exe)
        self.env = dict(os.environ, RIFFRIDER_CACHE=cache)
        if deps:
            self.env["RIFFRIDER_DEPS"] = deps
        self.tmp = tempfile.mkdtemp(prefix="stem_eval_")

    def run(self, args, timeout=900):
        ini = os.path.join(self.tmp, uuid.uuid4().hex + ".ini")
        log = os.path.join(self.tmp, uuid.uuid4().hex + ".log")
        a = list(args) + ["--settings", ini, "--log", log]
        if "--exit-after" not in a:
            a += ["--exit-after", "0.1"]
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


def apply(app, mix, parts, extra, work, tag):
    """Push the files `parts` (name -> wav) through the mask of the state `extra` sets up; returns name -> output, report."""
    rep = os.path.join(work, tag + "-report.json")
    pairs = []
    outs = {}
    for k, f in parts.items():
        o = os.path.join(work, "%s-%s.wav" % (tag, k))
        outs[k] = o
        pairs.append("%s=%s" % (f, o))
    log = app.run(["--load", mix, "--loop", "0:25", "--window", "1600x900"] + extra + ["--isolate-report", rep, "--isolate-apply", ",".join(pairs)])
    r = json.load(open(rep, encoding="utf-8"))
    res = {k: read(o) for k, o in outs.items()}
    for o in outs.values():
        os.remove(o)
    return res, r, log


def score(out, true, target, others):
    """gain of target over the others (dB over the plain mix) and the target kept (dB)."""
    t_in = energy(true[target])
    o_in = sum(energy(true[k]) for k in others)
    t_out = energy(out[target])
    o_out = sum(energy(out[k]) for k in others)
    return db(t_out / o_out) - db(t_in / o_in), db(t_out / t_in)


def sisdr(est, ref):
    e, r = cut(est).ravel(), cut(ref).ravel()
    a = np.dot(e, r) / max(np.dot(r, r), 1e-30)
    t = a * r
    return db(np.dot(t, t) / max(np.dot(e - t, e - t), 1e-30))


def cache_stems(cache):
    """input path -> the cached stem folder (the app's own separation)."""
    m = {}
    root = os.path.join(cache, "stems")
    for h in [x for x in os.listdir(root) if os.path.isdir(os.path.join(root, x))] if os.path.isdir(root) else []:
        for v in os.listdir(os.path.join(root, h)):
            j = os.path.join(root, h, v, "stems.json")
            if os.path.exists(j):
                d = json.load(open(j, encoding="utf-8"))
                m[os.path.normcase(os.path.abspath(d["input"]))] = os.path.join(root, h, v)
    return m


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--two", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--nomodel-cache", default="")
    a = ap.parse_args()
    app = App(a.exe, a.cache)
    work = tempfile.mkdtemp(prefix="stem_eval_work_")
    stems = cache_stems(a.cache)
    fit = {r["track"]: r for r in json.load(open(os.path.join(HERE, "results", "fit_eval.json"), encoding="utf-8"))}
    res = {"S1": {}, "S1b": {}, "S3": {}, "S2": {}, "ref": {}, "stemsVsNative": {}}
    try:
        for name in sorted(os.listdir(SET)):
            d = os.path.join(SET, name)
            mix = os.path.join(d, "mixture.wav")
            if os.path.normcase(os.path.abspath(mix)) not in stems:
                raise SystemExit("no cached stems for %s: separate it with the app first (stem-cache.ps1)" % name)
            m, g = read(mix), read(os.path.join(d, "guitar.wav"))
            n = min(len(m), len(g))
            m, g = m[:n], g[:n]
            gp, rp = os.path.join(work, "g.wav"), os.path.join(work, "r.wav")
            sf.write(gp, g, SR, subtype="FLOAT")
            sf.write(rp, m - g, SR, subtype="FLOAT")
            true = {"g": g, "r": m - g}
            # S1: the guided state on opening Isolate
            out, rep, log = apply(app, mix, {"g": gp, "r": rp}, ["--isolate-panel", "open", "--isolate-map"], work, "s1")
            gain, keep = score(out, true, "g", ["r"])
            p = rep["params"]
            res["S1"][name] = {"gain": gain, "keep": keep, "stemMask": p.get("stemMask"), "on": p["on"], "lowHz": p["lowHz"], "highHz": p["highHz"],
                               "panOn": p["panOn"], "guiding": rep["guiding"], "stem": rep.get("stem", {}), "cardLines": rep["guide"]["lines"]}
            # S1b and S3 through the batch: the stem-only mask, and narrowed to the (p6) box
            p6 = fit[name]["p6"]["spec"]
            bf = os.path.join(work, "batch.txt")
            outs = {k: os.path.join(work, k + ".wav") for k in ("g0", "r0", "g6", "r6", "gm", "rm")}
            with open(bf, "w") as f:
                f.write("f=20-20000,stem=mask | %s=%s ; %s=%s\n" % (gp, outs["g0"], rp, outs["r0"]))
                f.write("%s,stem=mask | %s=%s ; %s=%s\n" % (p6, gp, outs["g6"], rp, outs["r6"]))
                f.write("%s | %s=%s ; %s=%s\n" % (p6, gp, outs["gm"], rp, outs["rm"]))
            app.run(["--load", mix, "--isolate-batch", bf])
            o = {k: read(v) for k, v in outs.items()}
            g0, k0 = score({"g": o["g0"], "r": o["r0"]}, true, "g", ["r"])
            g6, k6 = score({"g": o["g6"], "r": o["r6"]}, true, "g", ["r"])
            gm, km = score({"g": o["gm"], "r": o["rm"]}, true, "g", ["r"])
            res["S1b"][name] = {"gain": g0, "keep": k0}
            res["S3"][name] = {"p6": p6, "stemOnly": g0, "stemP6": g6, "stemP6Keep": k6, "loss": g0 - g6, "mixP6": gm, "mixP6Keep": km}
            # the stem's own fidelity
            sd = stems[os.path.normcase(os.path.abspath(mix))]
            st = read(os.path.join(sd, "guitar.wav"))[:n]
            nat = read(os.path.join(NATIVE, name, "guitar.wav"))[:n]
            G = 10 ** (-40 / 20)
            res["ref"][name] = {"stemItselfSisdr": sisdr(G * m + (1 - G) * st, g), "maskSisdr": sisdr(o["g0"] + o["r0"], g), "mixSisdr": sisdr(m, g)}
            res["stemsVsNative"][name] = {"sdrDb": sisdr(st, nat), "rmsDiffDb": db(((st - nat) ** 2).mean()) - db((nat ** 2).mean())}
            print("%-44s S1 %+.2f / %.2f   S3 stem %+.2f -> p6 %+.2f (loss %.2f)   stem vs native %.1f dB" % (
                name, gain, keep, g0, g6, g0 - g6, res["stemsVsNative"][name]["sdrDb"]), flush=True)
        # S2: two guitars
        recipe = json.load(open(os.path.join(a.two, "two_guitar_recipe.json"), encoding="utf-8"))
        for r in recipe:
            d = os.path.join(a.two, r["id"])
            mix = os.path.join(d, "mixture.wav")
            if os.path.normcase(os.path.abspath(mix)) not in stems:
                raise SystemExit("no cached stems for %s" % mix)
            parts = {k: os.path.join(d, k + ".wav") for k in ("lead", "rhythm", "rest")}
            true = {k: read(v) for k, v in parts.items()}
            o0, rep0, _ = apply(app, mix, parts, ["--isolate-panel", "open", "--isolate-map"], work, "s2a")
            o1, rep1, log1 = apply(app, mix, parts, ["--isolate-panel", "open", "--isolate-map", "--isolate-spot", "1"], work, "s2b")
            g0, k0 = score(o0, true, "lead", ["rhythm", "rest"])
            g1, k1 = score(o1, true, "lead", ["rhythm", "rest"])
            # the rhythm part: is spot 2 the other guitar?
            row = {"apart": r["apart"], "how": r["how"], "stemOnly": g0, "stemOnlyKeep": k0, "spot1": g1, "spot1Keep": k1, "improve": g1 - g0,
                   "spot1Box": rep1["params"], "parts": rep1.get("stem", {}).get("parts"), "stemMaskAfterSpot": rep1["params"].get("stemMask"),
                   "pass": bool(g1 - g0 >= 6.0 and k1 >= -6.0)}
            res["S2"][r["id"]] = row
            print("%-18s %-8s stem only %+.2f / %.2f   spot 1 %+.2f / %.2f   improves %+.2f  %s" % (
                r["id"], r["how"], g0, k0, g1, k1, g1 - g0, "PASS" if row["pass"] else ("fail" if r["apart"] else "(no bar)")), flush=True)
        if a.nomodel_cache:
            # info: what the same build puts on with no model (box 1 from the mix), on the same excerpts
            app0 = App(a.exe, a.nomodel_cache, deps=os.path.join(work, "emptydeps"))
            os.makedirs(os.path.join(work, "emptydeps", "models"), exist_ok=True)
            for name in sorted(os.listdir(SET)):
                d = os.path.join(SET, name)
                mix = os.path.join(d, "mixture.wav")
                m, g = read(mix), read(os.path.join(d, "guitar.wav"))
                n = min(len(m), len(g))
                gp, rp = os.path.join(work, "g.wav"), os.path.join(work, "r.wav")
                sf.write(gp, g[:n], SR, subtype="FLOAT")
                sf.write(rp, m[:n] - g[:n], SR, subtype="FLOAT")
                out, rep, _ = apply(app0, mix, {"g": gp, "r": rp}, ["--isolate-panel", "open", "--isolate-map"], work, "nm")
                gain, keep = score(out, {"g": g[:n], "r": m[:n] - g[:n]}, "g", ["r"])
                res["ref"][name]["noModelBox1"] = {"gain": gain, "keep": keep, "stemMask": rep["params"].get("stemMask")}
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(app.tmp, ignore_errors=True)
    os.makedirs(a.out, exist_ok=True)
    json.dump(res, open(os.path.join(a.out, "stem_eval.json"), "w"), indent=1)
    write_md(res, os.path.join(a.out, "stem_eval.md"))


def write_md(res, path):
    L = ["# Round 10 (iso-stem): the guitar from its stem, true stems through the app's own mask", ""]
    s1 = np.array([[v["gain"], v["keep"]] for v in res["S1"].values()])
    ok = int(((s1[:, 0] >= 8) & (s1[:, 1] >= -6)).sum())
    L += ["## S1: the guided state on opening Isolate (stems cached, the whole excerpt as the loop)", "",
          "| excerpt | gain dB | guitar kept dB | state |", "|---|---|---|---|"]
    for n, v in res["S1"].items():
        L.append("| %s | %+.2f | %.2f | stemMask %s, on %s, %g-%g Hz, stereo window %s, guiding %s |" % (
            n, v["gain"], v["keep"], v["stemMask"], v["on"], v["lowHz"], v["highHz"], v["panOn"], v["guiding"]))
    L += ["", "Mean gain **%+.2f dB** (bar +12), mean kept **%.2f dB** (bar -3), +8 dB keeping -6 dB on **%d of %d** (bar 12): %s" % (
        s1[:, 0].mean(), s1[:, 1].mean(), ok, len(s1), "PASS" if s1[:, 0].mean() >= 12 and s1[:, 1].mean() >= -3 and ok >= 12 else "FAIL"), ""]
    b = np.array([[v["gain"], v["keep"]] for v in res["S1b"].values()])
    L += ["S1b (the same mask through --isolate-batch stem=mask): mean %+.2f / %.2f dB; largest difference to S1 %.4f dB" % (
        b[:, 0].mean(), b[:, 1].mean(), float(np.abs(b - s1).max())), ""]
    L += ["## S2: two guitars, spot 1 of the stem view", "", "| mix | apart | stem only: lead over rhythm + rest, lead kept | spot 1 | improves | spot 1 box | |",
          "|---|---|---|---|---|---|---|"]
    for n, v in res["S2"].items():
        bx = v["spot1Box"]
        L.append("| %s | %s (%s) | %+.2f, %.2f | %+.2f, %.2f | %+.2f | %.0f-%.0f Hz, stereo %s | %s |" % (
            n, v["apart"], v["how"], v["stemOnly"], v["stemOnlyKeep"], v["spot1"], v["spot1Keep"], v["improve"], bx["lowHz"], bx["highHz"],
            ("%.2f..%.2f" % (bx["panLo"], bx["panHi"])) if bx["panOn"] else "full", "PASS" if v["pass"] else ("FAIL" if v["apart"] else "no bar")))
    na = sum(1 for v in res["S2"].values() if v["apart"] and v["pass"])
    L += ["", "Apart mixes passing: **%d of %d** (bar 3 of 3)" % (na, sum(1 for v in res["S2"].values() if v["apart"])), ""]
    L += ["## S3: the stem state narrowed to the (p6) box", "", "| excerpt | p6 box | stem only | stem + p6 box (kept) | loss | mix-only p6 box (kept) |",
          "|---|---|---|---|---|---|"]
    for n, v in res["S3"].items():
        L.append("| %s | %s | %+.2f | %+.2f (%.2f) | %.2f | %+.2f (%.2f) |" % (n, v["p6"], v["stemOnly"], v["stemP6"], v["stemP6Keep"], v["loss"], v["mixP6"], v["mixP6Keep"]))
    worst = max(v["loss"] for v in res["S3"].values())
    L += ["", "Largest loss **%.2f dB** (bar 0.5): %s" % (worst, "PASS" if worst <= 0.5 else "FAIL"), ""]
    L += ["## Reference (info)", "", "| excerpt | SI-SDR mix | stem itself | stem-share mask | app stem vs native_std (dB) | no model: box 1 gain / kept |", "|---|---|---|---|---|---|"]
    for n, v in res["ref"].items():
        nm = v.get("noModelBox1")
        L.append("| %s | %+.2f | %+.2f | %+.2f | %.1f | %s |" % (n, v["mixSisdr"], v["stemItselfSisdr"], v["maskSisdr"], res["stemsVsNative"][n]["sdrDb"],
                                                             ("%+.2f / %.2f" % (nm["gain"], nm["keep"])) if nm else "-"))
    open(path, "w", encoding="utf-8").write("\n".join(L) + "\n")


if __name__ == "__main__":
    main()
