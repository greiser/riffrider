"""Round 11 ("iso-trim") S6: score the regions the real-mouse drags of iso-trim-s6.ps1 left (dev-only): the TRUE guitar and
rest of each excerpt pushed through the app's own mask for that region in the stem state (--isolate-stem mask
--isolate-region LO-HI@PL..PR --isolate-apply). Bar: the guitar kept never below -12 dB.

  python -I trim_s6_score.py --exe <riffrider.exe> --cache <private stems cache> --drags <s6-drags.json> --out <json>
"""
import argparse, json, os, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import trim_eval as te   # noqa: E402
import soundfile as sf   # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--drags", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    rows = json.load(open(a.drags, encoding="utf-8-sig"))
    app = te.App(a.exe, a.cache)
    work = app.tmp
    res, cur = [], None
    for r in rows:
        name = r["track"]
        d = os.path.join(te.SET, name)
        mix = os.path.join(d, "mixture.wav")
        if cur != name:
            m, g = te.read(mix), te.read(os.path.join(d, "guitar.wav"))
            n = min(len(m), len(g))
            m, g = m[:n], g[:n]
            gp, rp = os.path.join(work, "g.wav"), os.path.join(work, "r.wav")
            sf.write(gp, g, te.SR, subtype="FLOAT")
            sf.write(rp, m - g, te.SR, subtype="FLOAT")
            true = {"g": g, "r": m - g}
            cur = name
        lo, hi, pl, ph = r["region"]
        out, rep, _ = te.apply(app, mix, gp, rp, ["--isolate-stem", "mask", "--isolate-region", "%.4f-%.4f@%.4f..%.4f" % (lo, hi, pl, ph)], work)
        gain, keep = te.score(out, true)
        q = te.region(rep)
        row = dict(r, gain=gain, keep=keep, scored=q, pass_=bool(keep >= -12.0 and q["stemMask"]))
        res.append(row)
        print("%-34s %-44s %7.0f-%-7.0f %5.2f..%5.2f  keep %6.2f  gain %+.2f %s" % (name[:34], r["drag"], lo, hi, pl, ph, keep, gain,
                                                                               "" if row["pass_"] else "FAIL"), flush=True)
    summ = {"n": len(res), "minKeep": min(x["keep"] for x in res), "fails": [(x["track"], x["drag"], x["keep"]) for x in res if not x["pass_"]]}
    summ["pass"] = not summ["fails"]
    json.dump({"rows": res, "summary": summ}, open(a.out, "w"), indent=1)
    print(json.dumps(summ, indent=1))


if __name__ == "__main__":
    main()
