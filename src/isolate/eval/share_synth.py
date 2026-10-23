"""Synthetic training mixes with TRUE guitar labels for the learned guitar share (dev-only; never shipped).

Round 6, iteration 6. The trees of GuitarShare.cpp learned from 17 minutes of the guitar listener's output on the
MUSDB18 previews (share_train.py). This adds about 270 windows of 13 s whose guitar is known exactly:

  guitar  public-domain "Surplus Stems" items on archive.org (subject "SURPLUS STEMS", Public Domain Mark 1.0): the
          processed guitar take(s) of each item ("WET" / "VST" / amp takes before a DI or dry take; a second take only
          when it is a separate "GUITAR 2" part). NEVER the two items of the guitar eval set (Harkee, Lunar Yank).
  rest    the item's own drums (85 % of windows, -6..+3 dB), MUSDB18 preview vocals (80 %, -8..+2 dB) and bass
          (85 %, -6..+3 dB) of random songs, and MUSDB18 'other' (60 %, -8..0 dB) only from previews whose 'other'
          is under 10 % guitar by the guitar listener (so no unlabeled guitar is called rest); guitar -8..+2 dB, 30 % of
          windows folded half way to mono.

Per item up to 3 windows of 13 s in which the guitar plays (at least 80 % of the seconds above -26 dB of its
loudest second), at least 13 s apart. Features: share_features.features(Z, 35); label = guitar power / mix power per
cell; a fifth of the frames kept; one .npz per item (float16 features and labels, float32 weights). Audio is deleted
after use; nothing of it is kept or shipped.

Usage:  evalvenv\\Scripts\\python.exe src\\isolate\\eval\\share_synth.py --out <dir> --work <download dir>
            --teach-cat <dir> --teach-cat-out <stems-batch out> --teach-cat-json <json>   (as in share_train.py)
"""
import argparse, glob, json, os, re, subprocess, sys, time, urllib.parse, urllib.request
import numpy as np
import soundfile as sf
import stempeg

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import share_features as sfx   # noqa: E402

SR = 44100
W = 13 * SR
EXCLUDE = ("harkee", "lunar-yank", "lunar yank")     # the guitar eval set's two Surplus Stems items
MUS = r"C:/dev/deps/riffrider/media/musdb18_7s"


def items():
    q = urllib.parse.quote('subject:"SURPLUS STEMS"')
    d = json.load(urllib.request.urlopen("https://archive.org/advancedsearch.php?q=%s&fl[]=identifier&rows=500&output=json" % q, timeout=60))
    return sorted(x["identifier"] for x in d["response"]["docs"] if not any(e in x["identifier"].lower() for e in EXCLUDE))


def pick_files(ident):
    d = json.load(urllib.request.urlopen("https://archive.org/metadata/%s" % ident, timeout=60))
    if "publicdomain" not in str(d["metadata"].get("licenseurl", "")):
        return None, None, d["metadata"].get("licenseurl")
    mp3 = [f["name"] for f in d["files"] if f["name"].lower().endswith(".mp3")]
    low = lambda n: n.lower()
    gt = [n for n in mp3 if "guitar" in low(n) and not any(x in low(n) for x in ("direct", "dry", "drum", "preview", "with", "&", "tag ending"))]
    if not gt:
        gt = [n for n in mp3 if "guitar" in low(n) and not any(x in low(n) for x in ("drum", "preview", "with", "&", "tag ending"))]
    gt.sort(key=lambda n: (("direct" in low(n)) or ("dry" in low(n)), "wav.mp3" in low(n), n))
    dr = [n for n in mp3 if "drum" in low(n) and "guitar" not in low(n) and "tag ending" not in low(n) and "with" not in low(n)]
    takes = gt[:1]
    if gt and "guitar 1" in low(gt[0]):
        takes += [n for n in gt if "guitar 2" in low(n)][:1]
    return takes, dr[:1], d["metadata"].get("licenseurl")


def fetch(work, ident, name):
    p = os.path.join(work, re.sub(r"[^A-Za-z0-9._-]", "_", ident + "__" + name))
    for attempt in range(4):
        try:
            if not os.path.exists(p):
                urllib.request.urlretrieve("https://archive.org/download/%s/%s" % (ident, urllib.parse.quote(name)), p + ".part")
                os.replace(p + ".part", p)
            return p
        except Exception:
            if os.path.exists(p + ".part"):
                os.remove(p + ".part")
            if attempt == 3:
                raise
            time.sleep(5 * (attempt + 1))
    return p


def decode(p):
    r = subprocess.run(["ffmpeg", "-v", "error", "-i", p, "-f", "f32le", "-ac", "2", "-ar", str(SR), "-"], capture_output=True)
    return np.frombuffer(r.stdout, np.float32).reshape(-1, 2).astype(np.float64)


def musdb_pool(a):
    tshare = {}
    for grp, its in json.load(open(a.teach_cat_json, encoding="utf-8")):
        gd = os.path.join(a.teach_cat_out, grp)
        if not os.path.exists(os.path.join(gd, "guitar.wav")):
            continue
        g, _ = sf.read(os.path.join(gd, "guitar.wav"), dtype="float32")
        o, _ = sf.read(os.path.join(gd, "other.wav"), dtype="float32")
        for name, off, ln in its:
            eg, eo = float((g[off:off + ln] ** 2).sum()), float((o[off:off + ln] ** 2).sum())
            tshare[name] = eg / max(eg + eo, 1e-12)
    pool = []
    for sub in ("train", "test"):
        for p in sorted(glob.glob(os.path.join(MUS, sub, "*.stem.mp4"))):
            n = os.path.basename(p)[:-9]
            try:
                S, _ = stempeg.read_stems(p, sample_rate=SR)
            except Exception:
                continue
            oth = S[3] if tshare.get(n, 1.0) < 0.10 else None
            pool.append((n, S[4].astype(np.float64), S[2].astype(np.float64), None if oth is None else oth.astype(np.float64)))
    return pool


def loop_to(x, n):
    return x[:n] if len(x) >= n else np.concatenate([x] * (n // len(x) + 1))[:n]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--teach-cat-out", required=True)
    ap.add_argument("--teach-cat-json", required=True)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    os.makedirs(a.work, exist_ok=True)
    rng = np.random.default_rng(7)
    ids = items()
    pool = musdb_pool(a)
    print("items", len(ids), "musdb previews", len(pool), flush=True)
    for ident in ids:
        op = os.path.join(a.out, ident + ".npz")
        if os.path.exists(op):
            continue
        try:
            gt, dr, lic = pick_files(ident)
        except Exception as e:
            print("skip", ident, e, flush=True)
            continue
        if not gt:
            print("skip", ident, "no guitar take", lic, flush=True)
            continue
        paths = []
        try:
            g = None
            for n in gt:
                p = fetch(a.work, ident, n); paths.append(p)
                x = decode(p)
                g = x if g is None else g[:min(len(g), len(x))] + x[:min(len(g), len(x))]
            d = None
            if dr:
                p = fetch(a.work, ident, dr[0]); paths.append(p)
                d = decode(p)
                k = min(len(g), len(d)); g, d = g[:k], d[:k]
        except Exception as e:
            print("skip", ident, e, flush=True)
            for p in paths:
                if os.path.exists(p): os.remove(p)
            continue
        Xs, ys, ws = [], [], []
        fr = np.sqrt((g[: len(g) // SR * SR, 0] ** 2).reshape(-1, SR).mean(1))
        act = fr > 0.05 * fr.max()
        starts = [s for s in range(0, len(fr) - 13) if act[s:s + 13].mean() > 0.8]
        rng.shuffle(starts)
        chosen = []
        for s in starts:
            if all(abs(s - c) >= 13 for c in chosen):
                chosen.append(s)
            if len(chosen) == 3:
                break
        for s in chosen:
            gw = g[s * SR:s * SR + W]
            rest = np.zeros_like(gw)
            if d is not None and rng.random() < 0.85:
                rest += d[s * SR:s * SR + W] * 10 ** (rng.uniform(-6, 3) / 20)
            x1, x2 = pool[rng.integers(len(pool))], pool[rng.integers(len(pool))]
            if rng.random() < 0.8:
                rest += loop_to(x1[1], W) * 10 ** (rng.uniform(-8, 2) / 20)
            if rng.random() < 0.85:
                rest += loop_to(x2[2], W) * 10 ** (rng.uniform(-6, 3) / 20)
            oth = [p for p in (x1, x2) if p[3] is not None]
            if oth and rng.random() < 0.6:
                rest += loop_to(oth[0][3], W) * 10 ** (rng.uniform(-8, 0) / 20)
            gg = gw * 10 ** (rng.uniform(-8, 2) / 20)
            if rng.random() < 0.3:
                gg = np.repeat(gg.mean(1, keepdims=True), 2, 1) * 0.5 + gg * 0.5
            mix = gg + rest
            pk = np.abs(mix).max()
            if pk > 0.95:
                mix, gg = mix * 0.95 / pk, gg * 0.95 / pk
            X, pm = sfx.features(sfx.stft(mix), 35)
            pg = (np.abs(sfx.stft(gg)) ** 2).sum(0)[1:]
            f = rng.choice(X.shape[1], X.shape[1] // 5, replace=False)
            Xs.append(X[:, f].reshape(-1, X.shape[-1]).astype(np.float16))
            ys.append(np.clip(pg[:, f] / pm[:, f], 0, 1).ravel().astype(np.float16))
            ws.append((pm[:, f] / pm.mean() / X.shape[0]).ravel().astype(np.float32))
        for p in paths:
            if os.path.exists(p): os.remove(p)
        if not Xs:
            print("skip", ident, "no 13 s window with guitar", flush=True)
            continue
        np.savez(op, X=np.concatenate(Xs), y=np.concatenate(ys), w=np.concatenate(ws))
        print("ok", ident, len(chosen), "windows", gt, flush=True)


if __name__ == "__main__":
    main()
