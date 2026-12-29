"""Mel-spectrograms for the SALAMI Internet Archive songs, same settings as the Harmonix Set's (info.json)."""
import csv, os, sys
import numpy as np
DEPS = os.environ.get("RIFFRIDER_DEPS", "C:/dev/deps/riffrider")   # data and work files live outside the repository
from concurrent.futures import ProcessPoolExecutor
MEDIA = os.path.join(DEPS, "media", "sections")
OUT = os.path.join(DEPS, "_lab", "secnn", "salami_mel")
SETS = {"eval": "", "holdout": "holdout", "train": "train", "train2": "train2", "fresh": "fresh", "heldout45": "heldout45"}

def one(job):
    import librosa
    sid, path = job
    out = os.path.join(OUT, sid + ".npy")
    if os.path.exists(out):
        return sid
    y, sr = librosa.load(path, sr=22050, mono=True)
    m = librosa.feature.melspectrogram(y=y, sr=sr, n_fft=2048, hop_length=1024, n_mels=80, fmin=0, fmax=None)
    np.save(out, m.astype(np.float32))
    return sid

if __name__ == "__main__":
    os.makedirs(OUT, exist_ok=True)
    jobs, rows = [], []
    for name, sub in SETS.items():
        d = os.path.join(MEDIA, sub)
        for t in csv.DictReader(open(os.path.join(d, "tracks.csv"), encoding="utf-8")):
            sid = t["song_id"]
            for ext in (".mp3", ".ogg", ".flac", ".wav"):
                p = os.path.join(d, "audio", sid + ext)
                if os.path.exists(p):
                    jobs.append((sid, p)); rows.append((name, sid)); break
            else:
                print("no audio", name, sid)
    with open(os.path.join(OUT, "..", "salami_sets.csv"), "w") as f:
        for n, s in rows: f.write("%s,%s\n" % (n, s))
    print(len(jobs), "songs")
    with ProcessPoolExecutor(10) as ex:
        for i, s in enumerate(ex.map(one, jobs)):
            if i % 40 == 0: print(i, s, flush=True)
    print("done")
