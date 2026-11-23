"""Six two-guitar mixes from the guitar eval set (recipe in two_guitar_recipe.json)."""
import os, sys, json, numpy as np, soundfile as sf
SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
OUT = sys.argv[1]
names = sorted(os.listdir(SET))
RECIPE = [
    # id, apart, how, lead excerpt, rhythm excerpt, rhythm treatment
    ("A1-stereo-left", True, "stereo", 7, 5, {"mono": True, "pan": -1.0}),
    ("A2-stereo-right", True, "stereo", 1, 4, {"mono": True, "pan": 1.0}),
    ("A3-register", True, "register", 8, 10, {"mono": False, "pan": None}),
    ("O1-overlap", False, "overlap", 2, 1, {"mono": False, "pan": None}),
    ("O2-overlap", False, "overlap", 6, 0, {"mono": False, "pan": None}),
    ("O3-overlap", False, "overlap", 12, 11, {"mono": False, "pan": None}),
]
rec = []
for rid, apart, how, li, ri, tr in RECIPE:
    d = os.path.join(SET, names[li])
    lm, sr = sf.read(os.path.join(d, "mixture.wav"), dtype="float64")
    lg, _ = sf.read(os.path.join(d, "guitar.wav"), dtype="float64")
    rg, _ = sf.read(os.path.join(SET, names[ri], "guitar.wav"), dtype="float64")
    n = min(len(lm), len(lg), len(rg)); lm, lg, rg = lm[:n], lg[:n], rg[:n]
    rest = lm - lg
    if tr["mono"]:
        mono = 0.5 * (rg[:, 0] + rg[:, 1])
        th = (tr["pan"] + 1) * np.pi / 4          # constant-power pan: -1 = left only, +1 = right only
        rg = np.stack([mono * np.cos(th), mono * np.sin(th)], 1)
    rms = lambda x: np.sqrt((x ** 2).mean())
    rg *= rms(lg) / rms(rg) * 10 ** (-6 / 20)    # level-matched: 6 dB under the lead
    mix = lg + rg + rest
    peak = np.abs(mix).max()
    if peak > 0.99:
        s = 0.99 / peak; mix *= s; lg *= s; rg *= s; rest *= s
    o = os.path.join(OUT, rid); os.makedirs(o, exist_ok=True)
    for nm, x in (("mixture", mix), ("lead", lg), ("rhythm", rg), ("rest", rest)):
        sf.write(os.path.join(o, nm + ".wav"), x.astype(np.float32), sr, subtype="FLOAT")
    rec.append({"id": rid, "apart": apart, "how": how, "lead": names[li], "rhythm": names[ri],
                "rhythmTreatment": ("mono sum, constant-power pan %+.1f" % tr["pan"]) if tr["mono"] else "as is",
                "rhythmLevelDb": -6.0, "rhythmRmsVsLeadDb": round(20 * np.log10(rms(rg) / rms(lg)), 2),
                "leadRest": "the lead excerpt's own rest (mixture - guitar)", "scaled": round(float(min(1, 0.99 / peak)), 4)})
    print(rid, names[li], "+", names[ri], "peak %.2f" % peak)
json.dump(rec, open(os.path.join(OUT, "two_guitar_recipe.json"), "w"), indent=1)
