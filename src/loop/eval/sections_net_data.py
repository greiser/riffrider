"""Songs for the section network: Harmonix Set mel-spectrograms + SALAMI Internet Archive songs (prep.py)."""
import csv, os, sys
import numpy as np
DEPS = os.environ.get("RIFFRIDER_DEPS", "C:/dev/deps/riffrider")   # data and work files live outside the repository
HX = os.path.join(DEPS, "media", "harmonix")
LAB = os.path.join(DEPS, "_lab", "secnn")
SAL = os.path.join(DEPS, "media", "sections", "salami-data", "salami-data-public-master")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
HOP = 1024 / 22050.0
CLASSES = ["intro", "verse", "chorus", "bridge", "inst", "outro", "silence", "other"]


def norm_mel(m):
    """Power mel (80, T) -> (T, 80) float16 in 0..1: dB below the song's loudest cell, 80 dB range."""
    db = 10.0 * np.log10(np.maximum(m, 1e-10))
    db = np.maximum(db - db.max(), -80.0)
    return ((db + 80.0) / 80.0).T.astype(np.float16)


def label_class(l):
    l = l.lower().rstrip("0123456789")
    for key, c in (("silence", 6), ("end", 6), ("intro", 0), ("fadein", 0), ("opening", 0), ("outro", 5),
                   ("prechorus", 3), ("postchorus", 2), ("chorus", 2), ("refrain", 2), ("verse", 1), ("rap", 1),
                   ("bridge", 3), ("transition", 3), ("build", 3), ("inst", 4), ("solo", 4), ("gtr", 4),
                   ("guitar", 4), ("riff", 4), ("break", 4)):
        if key in l:
            return c
    return 7


def load_harmonix():
    out = []
    d = os.path.join(HX, "harmonixset", "dataset")
    names = sorted(f[:-4] for f in os.listdir(os.path.join(d, "segments")))
    for i, n in enumerate(names):
        mp = os.path.join(HX, "melspecs", n + "-mel.npy")
        if not os.path.exists(mp):
            continue
        segs = []
        for line in open(os.path.join(d, "segments", n + ".txt")):
            p = line.split()
            if len(p) >= 2:
                segs.append((float(p[0]), p[1]))
        beats, down = [], []
        for line in open(os.path.join(d, "beats_and_downbeats", n + ".txt")):
            p = line.split()
            if len(p) >= 2:
                beats.append(float(p[0]))
                if p[1] == "1":
                    down.append(float(p[0]))
        x = norm_mel(np.load(mp))
        dur = len(x) * HOP
        end = min(dur, max(t for t, _ in segs))
        times = [t for t, _ in segs]
        out.append({"id": n, "src": "hx", "set": ("hx_test", "hx_val")[i % 8] if i % 8 < 2 else "hx_train", "x": x,
                    "bounds": np.array(times), "end": end, "labels": [(t, label_class(l)) for t, l in segs],
                    "beats": np.array(beats), "down": np.array(down)})
    return out


def load_salami():
    import sections_eval as SE
    out = []
    rows = [l.strip().split(",") for l in open(os.path.join(LAB, "salami_sets.csv"))]
    k = 0
    for name, sid in rows:
        mp = os.path.join(LAB, "salami_mel", sid + ".npy")
        if not os.path.exists(mp):
            continue
        iv, lab, end = SE.gt_upper(SAL, sid)
        st = "sal_" + name
        if name == "train2":
            k += 1
            if k % 5 == 0:
                st = "sal_val"
        elif name == "train":
            st = "sal_train"
        if name == "train2" and st != "sal_val":
            st = "sal_train"
        x = norm_mel(np.load(mp))
        out.append({"id": sid, "src": "sal", "set": st, "x": x, "bounds": np.append(iv[:, 0], end), "end": end,
                    "labels": None, "beats": None, "down": None})
    return out


def load_all(cache=os.path.join(LAB, "songs.pkl")):
    import pickle
    if os.path.exists(cache):
        return pickle.load(open(cache, "rb"))
    songs = load_harmonix() + load_salami()
    pickle.dump(songs, open(cache, "wb"), protocol=4)
    return songs


if __name__ == "__main__":
    s = load_all()
    from collections import Counter
    print(Counter(x["set"] for x in s))
    print(sum(len(x["x"]) for x in s) * HOP / 3600, "hours")
