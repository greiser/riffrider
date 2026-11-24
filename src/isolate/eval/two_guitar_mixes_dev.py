"""Round 10 iteration 3: six more two-guitar dev mixes for the lead rule (rhythm panned to +0.5, -1, +0.75, -0.5, -0.9; one register pair).
Usage: python -I two_guitar_mixes_dev.py <out dir>   (writes <id>/mixture|lead|rhythm|rest.wav and two_guitar_recipe.json)"""
import os, sys, json, numpy as np, soundfile as sf
SET = r"C:/dev/deps/riffrider/media/stemseval/guitar"
OUT = sys.argv[1]
names = sorted(os.listdir(SET))
RECIPE = [
    ("D1-pan-right05", True, "stereo", 5, 10, {"mono": True, "pan": 0.5}),
    ("D2-pan-left1", True, "stereo", 12, 3, {"mono": True, "pan": -1.0}),
    ("D3-pan-right075", True, "stereo", 0, 7, {"mono": True, "pan": 0.75}),
    ("D4-pan-left05", True, "stereo", 4, 11, {"mono": True, "pan": -0.5}),
    ("D5-pan-left09", True, "stereo", 10, 2, {"mono": True, "pan": -0.9}),
    ("D6-register", True, "register", 3, 6, {"mono": False, "pan": None}),
]
rms = lambda x: np.sqrt((x ** 2).mean())
rec = []
for rid, apart, how, li, ri, tr in RECIPE:
    lm, sr = sf.read(os.path.join(SET, names[li], "mixture.wav"), dtype="float64", always_2d=True)
    lg, _ = sf.read(os.path.join(SET, names[li], "guitar.wav"), dtype="float64", always_2d=True)
    rg, _ = sf.read(os.path.join(SET, names[ri], "guitar.wav"), dtype="float64", always_2d=True)
    n = min(len(lm), len(lg), len(rg)); lm, lg, rg = lm[:n], lg[:n], rg[:n]
    rest = lm - lg
    if tr["mono"]:
        mono = 0.5 * (rg[:, 0] + rg[:, 1])
        th = (tr["pan"] + 1) * np.pi / 4
        rg = np.stack([mono * np.cos(th), mono * np.sin(th)], 1)
    rg = rg * (rms(lg) / rms(rg) * 10 ** (-6 / 20))
    mix = lg + rg + rest
    peak = np.abs(mix).max(); s = min(1.0, 0.99 / peak)
    mix, lg, rg, rest = mix * s, lg * s, rg * s, rest * s
    o = os.path.join(OUT, rid); os.makedirs(o, exist_ok=True)
    for nm, x in (("mixture", mix), ("lead", lg), ("rhythm", rg), ("rest", rest)):
        sf.write(os.path.join(o, nm + ".wav"), x.astype(np.float32), sr, subtype="FLOAT")
    rec.append({"id": rid, "apart": apart, "how": how, "lead": names[li], "rhythm": names[ri],
                "rhythmTreatment": ("mono sum, constant-power pan %+.2f" % tr["pan"]) if tr["mono"] else "as is (its own stereo image)",
                "rhythmRmsVsLeadDb": round(20 * np.log10(rms(rg) / rms(lg)), 2), "leadRest": "lead excerpt's rest = mixture - guitar",
                "scaled": round(float(s), 4)})
    print(rid, names[li], "+", names[ri], "peak %.2f" % peak)
json.dump(rec, open(os.path.join(OUT, "two_guitar_recipe.json"), "w"), indent=1)


