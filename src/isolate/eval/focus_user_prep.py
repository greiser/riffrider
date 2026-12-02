"""Round 13, dev-only: the blind first-time-user test set. 16 whole-window screenshots at 1600x900 of Tune in just opened on a
fresh install in its default state (nothing forced: --load, --isolate-panel open; private settings and cache), 8 songs
without stems and 8 with the app's own stems, randomly numbered; prompts.json (what the user sees: one line per image in a
player's words, naming the target only by instrument and part), key.json (image -> excerpt, target stem, the map's plot in
image pixels, how to turn a drawn box into Hz and stereo positions) and HOWTO-score.md.

  python -I focus_user_prep.py --exe riffrider.exe --stems-cache <dir> --out <dir> [--seed 13]
"""
import argparse, json, os, random, shutil, subprocess, tempfile, time

MEDIA = r"C:\dev\deps\riffrider\media\stemseval"
NOSTEMS = [("guitar", "Surplus Stems - Harkee", "guitar", "guitar"), ("musdb20", "Arise - Run Run Run", "bass", "bass"),
           ("musdb20", "Al James - Schoolboy Facination", "vocals", "vocals"), ("musdb20", "Georgia Wonder - Siren", "drums", "hihat"),
           ("musdb20", "James Elder & Mark M Thompson - The English Actor", "other", "keys"), ("guitar", "AlbumDB - Magistrates", "guitar", "guitar"),
           ("musdb20", "Ben Carrigan - We'll Talk About It All Tonight", "bass", "bass"), ("musdb20", "AM Contra - Heart Peripheral", "drums", "hihat")]
STEMS = [("guitar", "AlbumDB - Take On The Seas", "guitar", "guitar"), ("guitar", "AlbumDB - Let The Light In", "guitar", "guitar"),
         ("musdb20", "BKS - Too Much", "bass", "bass"), ("musdb20", "Enda Reilly - Cur An Long Ag Seol", "vocals", "vocals"),
         ("musdb20", "Carlos Gonzalez - A Place For Us", "vocals", "vocals"), ("musdb20", "BKS - Too Much", "drums", "hihat"),
         ("musdb20", "Hollow Ground - Ill Fate", "other", "keys"), ("musdb20", "Arise - Run Run Run", "other", "keys")]
PROMPTS = {"guitar": ["focus on the guitar part", "hear the guitar riff by itself", "pick out the guitar, not the rest of the band"],
           "bass": ["focus on the bass line", "hear what the bass plays", "I want to learn the bass line"],
           "vocals": ["focus on the lead vocal", "hear the singer's melody", "pick out the voice"],
           "hihat": ["hear the hi-hat pattern", "focus on the hi-hat and cymbals", "what is the hi-hat playing?"],
           "keys": ["focus on the backing keys / synth part (not drums, bass or voice)", "hear the keyboard chords behind the band",
                    "pick out the keys / synth part"]}


def run(exe, cache, args):
    tmp = tempfile.mkdtemp(prefix="uprep_")
    env = dict(os.environ, RIFFRIDER_CACHE=cache, RIFFRIDER_DEPS=r"C:\dev\deps\riffrider")
    env.pop("RIFFRIDER_MODEL_DIR", None)
    live = os.path.join(tmp, "live.json")
    a = [exe] + args + ["--isolate-live-report", live, "--settings", os.path.join(tmp, "s.ini"), "--log", os.path.join(tmp, "l.log"),
                        "--exit-after", "0.1"]
    p = subprocess.run(a, env=env, capture_output=True, text=True, timeout=300)
    log = open(os.path.join(tmp, "l.log"), encoding="utf-8", errors="replace").read()
    if p.returncode:
        raise RuntimeError(log[-2000:])
    rep = json.load(open(live)) if os.path.exists(live) else None
    shutil.rmtree(tmp, ignore_errors=True)
    return rep


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--stems-cache", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seed", type=int, default=13)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    empty = tempfile.mkdtemp(prefix="uprep_empty_")
    items = [(t, False) for t in NOSTEMS] + [(t, True) for t in STEMS]
    rng = random.Random(a.seed)
    order = list(range(len(items)))
    rng.shuffle(order)
    prompts, key = {}, {}
    for num, idx in enumerate(order, 1):
        (setn, name, stem, kind), stems = items[idx]
        img = "%02d.png" % num
        mix = os.path.join(MEDIA, setn, name, "mixture.wav")
        rep = run(a.exe, a.stems_cache if stems else empty,
                  ["--load", mix, "--window-frame", "1600x900", "--isolate-panel", "open", "--screenshot", os.path.join(a.out, img), "--screenshot-frame"])
        prompts[img] = rng.choice(PROMPTS[kind])
        plot = None
        if rep and rep.get("mapPlot") and rep.get("window"):
            wx, wy = rep["window"][0], rep["window"][1]
            px, py, pw, ph = rep["mapPlot"]
            plot = [px - wx, py - wy, pw, ph]
        key[img] = {"set": setn, "excerpt": name, "targetStem": stem, "target": kind, "stems": stems,
                    "hihatTargetIsDrumsAbove4kHz": kind == "hihat", "mapPlotInImage": plot,
                    "parts": rep.get("parts") if rep else None}
        print(img, kind, "stems" if stems else "no stems", name, prompts[img], plot, flush=True)
    json.dump(prompts, open(os.path.join(a.out, "prompts.json"), "w"), indent=1)
    json.dump(key, open(os.path.join(a.out, "key.json"), "w"), indent=1)
    shutil.rmtree(empty, ignore_errors=True)


if __name__ == "__main__":
    main()
