"""Offline lab for post-processing / ensembling ideas on the bar's precomputed separations (dev only).

    python ensemble_lab.py <set> <variant> [<variant> ...] [--museval]

Builds each variant's stems from bar/stems/<model>/<set>/<track>/*.wav into a temp dir and scores it with
score.py (uSDR + bleed by default; --museval for BSSEval SDR). Prints a compact table.
"""
import argparse, json, pathlib, shutil, sys, tempfile
import numpy as np, soundfile as sf

BAR = pathlib.Path(r"C:\dev\deps\riffmaster\bar\stems")
MEDIA = pathlib.Path(r"C:\dev\deps\riffmaster\media\stemseval")
LAB = BAR.parent.parent / "_lab"
sys.path.insert(0, str(BAR))
import score  # noqa

STEMS6 = ["vocals", "drums", "bass", "guitar", "piano", "other"]

def rd(p):
    x, sr = sf.read(str(p), dtype="float32", always_2d=True)
    return x

def stft(x, n=4096, hop=1024):
    import torch
    t = torch.from_numpy(np.ascontiguousarray(x.T))
    return torch.stft(t, n, hop, window=torch.hann_window(n), return_complex=True).numpy()  # ch, f, t

def istft(Z, length, n=4096, hop=1024):
    import torch
    x = torch.istft(torch.from_numpy(Z), n, hop, window=torch.hann_window(n), length=length).numpy()
    return np.ascontiguousarray(x.T).astype(np.float32)

def wiener(mix, est, p=2.0, keep=None):
    """Soft-mask re-distribution of the mixture with |E_j|^p weights (per channel). sum(out) = mix."""
    names = list(est)
    X = stft(mix)
    E = {k: stft(est[k]) for k in names}
    P = {k: np.abs(E[k]) ** p for k in names}
    tot = sum(P.values()) + 1e-10
    out = {k: istft(P[k] / tot * X, mix.shape[0]) for k in names}
    if keep:
        for k in keep: out[k] = est[k]
    return out

def load_model(model, setname, track):
    d = BAR / model / setname / track
    return {p.stem: rd(p) for p in d.glob("*.wav")}

def variant(name, setname, track, mix):
    sw = load_model("bs_roformer_sw", setname, track)
    n = min(len(mix), *(len(v) for v in sw.values()))
    sw = {k: v[:n] for k, v in sw.items()}
    mix = mix[:n]
    if name == "sw": return sw
    if name.startswith("chain"):   # SW run again on SW's own guitar stem (_lab/chain)
        cg = rd(LAB / "chain" / setname / track / "guitar.wav")[:n]
        o = dict(sw)
        if name == "chain": o["guitar"] = cg
        elif name.startswith("chainw"): w = float(name[6:]); o["guitar"] = (1 - w) * sw["guitar"] + w * cg
        return o
    if name.startswith("tta"):   # bar SW (pass 0) averaged with our app's extra passes in _lab/<pass dir>
        # (dir, number of passes averaged in it); p12 holds the average of passes 1 and 2
        extra = {"tta2": [("p3", 1)], "tta3": [("p12", 2)], "tta4": [("p3", 1), ("p12", 2)]}[name.split("_")[0]]
        acc = {k: v.copy() for k, v in sw.items()}
        for d, cnt in extra:
            o = {pp.stem: rd(pp)[:n] for pp in (LAB / d / setname / track).glob("*.wav")}
            for k in acc: acc[k] += cnt * o[k]
        acc = {k: v / (1 + sum(c for _, c in extra)) for k, v in acc.items()}
        if "_res" in name:   # give part of what no stem took (mix - sum) back to the stems, by their energy per bin
            a_ = float(name.split("_res")[1].split("_")[0] or 1.0)
            resid = mix - sum(acc.values())
            X = stft(resid); P = {k: np.abs(stft(v)) ** 2 for k, v in acc.items()}; tot = sum(P.values()) + 1e-12
            acc = {k: v + a_ * istft(P[k] / tot * X, n) for k, v in acc.items()}
        if name.endswith("_vx"):
            vx = load_model("bs_roformer_viperx1297", setname, track)
            acc["vocals"] = 0.5 * acc["vocals"] + 0.5 * vx["vocals"][:n]
        return acc
    if name == "sw_resid":
        o = dict(sw); rest = sum(v for k, v in sw.items() if k != "guitar")
        o["guitar"] = 0.5 * sw["guitar"] + 0.5 * (mix - rest); return o
    if name.startswith("sw_wf"):
        return wiener(mix, sw, p=float(name[5:]))
    vx = load_model("bs_roformer_viperx1297", setname, track)
    kim = load_model("melroformer_kim_vocals", setname, track)
    if name == "voc2":
        o = dict(sw); o["vocals"] = 0.5 * sw["vocals"] + 0.5 * vx["vocals"][:n]; return o
    if name.startswith("vockim"):
        w = float(name[6:] or 0.5); o = dict(sw); o["vocals"] = (1 - w) * sw["vocals"] + w * kim["vocals"][:n]; return o
    if name.startswith("vocvx"):
        w = float(name[5:] or 0.5); o = dict(sw); o["vocals"] = (1 - w) * sw["vocals"] + w * vx["vocals"][:n]; return o
    if name == "voc3":
        o = dict(sw); o["vocals"] = (sw["vocals"] + vx["vocals"][:n] + kim["vocals"][:n]) / 3; return o
    if name.startswith("voc2_wf"):
        o = dict(sw); o["vocals"] = 0.5 * sw["vocals"] + 0.5 * vx["vocals"][:n]
        return wiener(mix, o, p=float(name[7:]))
    if name.startswith("gbec"):
        w = float(name[4:]); bc = load_model("becruily_guitar", setname, track)
        o = dict(sw); o["guitar"] = (1 - w) * sw["guitar"] + w * bc["guitar"][:n]; return o
    raise SystemExit("unknown variant " + name)

def one(args):
    v, setname, td, tmp, mus, full = args
    mix = rd(td / "mixture.wav")
    est = variant(v, setname, td.name, mix)
    (tmp / td.name).mkdir()
    for k, x in est.items(): sf.write(str(tmp / td.name / f"{k}.wav"), x, 44100, subtype="FLOAT")
    if not full:
        score.decompose = lambda e, srcs, **kw: ({k: 1.0 for k in srcs}, 1.0, 1.0)
    return score.score_track(td, tmp / td.name, with_museval=mus)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("set"); ap.add_argument("variants", nargs="+"); ap.add_argument("--museval", action="store_true")
    ap.add_argument("--full", action="store_true", help="also bleed metrics (slow)")
    a = ap.parse_args()
    ref = MEDIA / a.set
    for v in a.variants:
        tmp = pathlib.Path(tempfile.mkdtemp(prefix="rmlab_"))
        tracks = {}
        try:
            from concurrent.futures import ProcessPoolExecutor
            tds = sorted(p for p in ref.iterdir() if p.is_dir())
            with ProcessPoolExecutor(max_workers=min(14, len(tds))) as ex:
                res = list(ex.map(one, [(v, a.set, td, tmp, a.museval, a.full) for td in tds]))
            tracks = {td.name: r for td, r in zip(tds, res)}
            summ = score.summarize(tracks)
        finally:
            shutil.rmtree(tmp, ignore_errors=True)
        row = []
        for st in ["guitar", "vocals", "drums", "bass", "other"]:
            s = summ.get(st) or {}
            if not s: continue
            sdr = s.get("sdr_median"); u = s.get("usdr_mean"); b = s.get("bleed_db_median"); r = s.get("recall_db_median")
            row.append(f"{st}: sdr {sdr if sdr is None else round(sdr,2)} usdr {u and round(u,2)} bleed {b and round(b,2)} rec {r and round(r,2)}")
        print(f"== {v}\n   " + "\n   ".join(row), flush=True)

if __name__ == "__main__":
    main()
