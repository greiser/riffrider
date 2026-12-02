"""V0, our side re-measured with this build (the reference app's stored measurements unchanged; boxes as stored)."""
import json, os, sys
sys.path.insert(0, r"C:\dev\git\riffrider-wt\focus-any\src\isolate\eval")
import focus_eval as fe
exe, out = sys.argv[1], sys.argv[2]
work = r"C:\dev\fa-b3\v0work"; os.makedirs(work, exist_ok=True)
cache = os.path.join(work, "cache-empty"); os.makedirs(cache, exist_ok=True)
app = fe.App(exe, cache)
v0 = json.load(open(r"C:\dev\git\riffrider-judge\r13\focus-any\bar\v0_results.json"))
rows, n, gs, rgs = [], 0, [], []
for r in v0:
    T = fe.load_target(r["target"], work)
    g, k = fe.measure(app, T, [fe.spec_of(*r["box"])], work)[0]
    rg, rk = r["reference"]["gainDb"], r["reference"]["keptDb"]
    ok = g >= rg - 1 and k >= rk - 2
    n += ok; gs.append(g); rgs.append(rg)
    rows.append({"target": r["target"], "box": r["box"], "ours": [g, k], "oursBefore": [r["ours"]["gainDb"], r["ours"]["keptDb"]], "reference": [rg, rk], "pass": bool(ok)})
    print("%-32s %-6s ours %6.2f/%6.2f (was %6.2f/%6.2f) ref %6.2f/%6.2f %s" % (r["target"]["name"][:32], r["target"]["kind"], g, k, r["ours"]["gainDb"], r["ours"]["keptDb"], rg, rk, "P" if ok else "f"), flush=True)
print("pass %d/8, mean gain ours %.2f ref %.2f" % (n, sum(gs) / 8, sum(rgs) / 8))
json.dump({"rows": rows, "pass": int(n), "meanGain": sum(gs) / 8, "meanGainRef": sum(rgs) / 8}, open(out, "w"), indent=1)
