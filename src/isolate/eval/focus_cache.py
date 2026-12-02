"""Round 13, dev-only: a private stems cache for the eval excerpts from the stems the app's own separation already wrote
(C:\\dev\\deps\\riffrider\\_eval\\native_std: --stems-batch, Standard quality). Used only after checking that the app's
--stems-separate writes byte-identical stems for a sample of the excerpts (--check lists the cache dirs to compare with).

  python -I focus_cache.py --cache <dir> [--check]
"""
import argparse, hashlib, json, os, shutil, sys
import soundfile as sf

MEDIA = r"C:\dev\deps\riffrider\media\stemseval"
NATIVE = r"C:\dev\deps\riffrider\_eval\native_std"
SOURCES = ["guitar", "vocals", "drums", "bass", "piano", "other"]


def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cache", required=True)
    ap.add_argument("--check", action="store_true", help="compare the stems already in the cache with the eval stems, byte for byte")
    a = ap.parse_args()
    made = same = diff = 0
    for setname in ("guitar", "musdb20"):
        for name in sorted(os.listdir(os.path.join(MEDIA, setname))):
            mix = os.path.join(MEDIA, setname, name, "mixture.wav")
            src = os.path.join(NATIVE, setname, name)
            if not os.path.exists(mix) or not os.path.isdir(src):
                continue
            h = sha256(mix)
            d = os.path.join(a.cache, "stems", h, "bs_roformer_sw")
            if os.path.exists(os.path.join(d, "stems.json")):
                if a.check:
                    for s in SOURCES:
                        ok = sha256(os.path.join(d, s + ".wav")) == sha256(os.path.join(src, s + ".wav"))
                        same += ok
                        diff += not ok
                        if not ok:
                            print("DIFFERENT", name, s)
                continue
            if a.check:
                continue
            os.makedirs(d, exist_ok=True)
            for s in SOURCES:
                shutil.copyfile(os.path.join(src, s + ".wav"), os.path.join(d, s + ".wav"))
            info = sf.info(os.path.join(src, "guitar.wav"))
            js = {"model": "bs_roformer_sw", "model_title": "BS-RoFormer SW (6 stems)", "shifts": 1, "sources": SOURCES,
                  "frames": int(info.frames), "sample_rate": int(info.samplerate), "seconds": 0, "audio_seconds": info.frames / info.samplerate,
                  "input": mix, "hash": h, "created": "from the eval stems (byte-identical to --stems-separate on the checked excerpts)"}
            json.dump(js, open(os.path.join(d, "stems.json"), "w"), indent=2)
            made += 1
    print("made %d cache entries; checked %d stems identical, %d different" % (made, same, diff))


if __name__ == "__main__":
    main()
