"""Guitar-bleed lab (round 2, iteration 2; dev / evaluation only - the app has no Python).

Tries post-processing of RiffMaster's guitar stem aimed at the bleed the critic measured (bar/stems/score.py
"bleed in", -14.50 dB for BS-RoFormer SW, bass the largest part) and scores each variant with the scorer's own
decomposition. Results and conclusions: README.md, "Guitar bleed".

    python bleed_lab.py <our guitar-set output dir> <variant> [<variant> ...] [--sdr]

Variants are comma-separated key=value lists (or "base"), e.g.
    hp=80                         high-pass the guitar stem at 80 Hz (STFT mask, 1-octave ramp)
    comp=1.0,p=2.0,others=bass,fhi=300   soft competition mask |G|^p / (|G|^p + a sum|S_j|^p), only below fhi
    proj=1.0,others=bass          remove the part of G explained (least squares per bin, per 1 s) by other stems
    gate=0.2                      expander on |G| / |mix|
    pan=0.2,dr=4.0                spatial: suppress G bins whose L/R balance matches the band's
    xm=1,w=0.5,mode=1             complement from another model's stems (1 htdemucs_ft, 2 SCNet), min-magnitude
    bc=0.3                        blend with the becruily guitar model run on our guitar stem (needs _lab/becchain)
"""
import sys, pathlib, json, math
import numpy as np, soundfile as sf, torch
from concurrent.futures import ProcessPoolExecutor
BAR = pathlib.Path(r"C:\dev\deps\riffmaster\bar\stems"); sys.path.insert(0, str(BAR))
import score
MEDIA = pathlib.Path(r"C:\dev\deps\riffmaster\media\stemseval\guitar")
STEMS = ["vocals", "drums", "bass", "guitar", "piano", "other"]
SR = 44100

def rd(p):
    x, _ = sf.read(str(p), dtype="float32", always_2d=True); return x

def stft(x, n, hop):
    t = torch.from_numpy(np.ascontiguousarray(x.T))
    return torch.stft(t, n, hop, window=torch.hann_window(n), return_complex=True).numpy()

def istft(Z, length, n, hop):
    x = torch.istft(torch.from_numpy(Z), n, hop, window=torch.hann_window(n), length=length).numpy()
    return np.ascontiguousarray(x.T).astype(np.float32)

def smooth_t(P, k):
    if k <= 1: return P
    ker = np.ones(k) / k
    from scipy.ndimage import uniform_filter1d
    return uniform_filter1d(P, k, axis=-1, mode="nearest")

def process(v, est, mix):
    """v: dict params. returns new guitar."""
    n = mix.shape[0]
    N = v.get("n", 4096); H = N // 4
    G = stft(est["guitar"], N, H)
    freqs = np.arange(G.shape[1]) * SR / N
    w = np.ones(G.shape[1:], np.float32)
    p = v.get("p", 2.0)
    if "hp" in v:  # high-pass (Hz), smooth over one octave below
        fc = v["hp"]; r = np.clip(np.log2(np.maximum(freqs, 1) / fc) + 1, 0, 1)
        w *= r[:, None] ** 2
    if "comp" in v:  # competition with other stems
        a = v["comp"]
        others = v.get("others", ["vocals", "drums", "bass", "piano", "other"])
        PG = np.abs(G).mean(0) ** p   # channel-avg power-ish
        PO = 0
        for k in others:
            if k in est:
                S = stft(est[k], N, H); PO = PO + (np.abs(S).mean(0) ** p) * v.get("wt", {}).get(k, 1.0)
        PG = smooth_t(PG, v.get("st", 1)); PO = smooth_t(PO, v.get("st", 1))
        m = PG / (PG + a * PO + 1e-12)
        if "fhi" in v:  # only below fhi, fade over an octave
            f = np.clip(np.log2(np.maximum(freqs, 1) / v["fhi"]), 0, 1)[:, None]
            m = m * (1 - f) + f
        m = np.maximum(m, v.get("floor", 0.0))
        w = w * m
    if "bc" in v:  # becruily guitar model run on our guitar stem (chain), blended / min-mag
        bg = rd(pathlib.Path("C:/dev/deps/riffmaster/_lab/becchain/out") / est["_track"] / "Guitar.wav")[:n]
        if bg.shape[0] < n: bg = np.pad(bg, ((0, n - bg.shape[0]), (0, 0)))
        mode = v.get("mode", 0); w_ = v["bc"]
        if mode == 0: return (1 - w_) * est["guitar"] + w_ * bg
        B2 = stft(bg, N, H)
        mg = np.minimum(np.abs(G), np.abs(B2)); mag = (1 - w_) * np.abs(G) + w_ * mg
        return istft(G / (np.abs(G) + 1e-9) * mag, n, N, H)
    if "xm" in v:  # cross-model complement
        mdl = {1: "htdemucs_ft", 2: "scnet_xl_ihf"}[int(v["xm"])]
        d = BAR / mdl / "guitar" / est["_track"]
        ext = {p.stem: rd(p)[:n] for p in d.glob("*.wav")}
        rest = sum(ext[k] for k in v.get("xs", ["vocals", "drums", "bass"])) 
        own = sum(est[k] for k in ["vocals", "drums", "bass", "piano", "other"] if k not in v.get("xs", ["vocals", "drums", "bass"]))
        gc = mix - rest - own
        mode = v.get("mode", 0)
        if mode == 0:
            return (1 - v["w"]) * est["guitar"] + v["w"] * gc
        Gc = stft(gc, N, H)
        mg = np.minimum(np.abs(G), np.abs(Gc)) if mode == 1 else np.sqrt(np.abs(G) * np.abs(Gc))
        a = v["w"]; mag = (1 - a) * np.abs(G) + a * mg
        return istft(G / (np.abs(G) + 1e-9) * mag, n, N, H)
    if "pan" in v:  # spatial: G bins whose L/R balance matches the band (others) are suspect
        O = sum(stft(est[k], N, H) for k in ["vocals", "drums", "bass", "piano", "other"] if k in est)
        aG = np.abs(G); aO = np.abs(O)
        PG = (aG[1] - aG[0]) / (aG[1] + aG[0] + 1e-9); PO = (aO[1] - aO[0]) / (aO[1] + aO[0] + 1e-9)
        d = np.abs(PG - PO); tau = v["pan"]
        dom = (aO.sum(0) / (aG.sum(0) + 1e-9))  # how much the others dominate this bin
        sus = np.clip(dom / v.get("dr", 1.0), 0, 1)
        m = 1 - sus * (1 - np.clip(d / tau, 0, 1))
        m = np.maximum(m, v.get("floor", 0.0))
        m = smooth_t(m, v.get("st", 1))
        return istft(G * m[None], n, N, H)
    if "proj" in v:  # remove the part of G explained by other estimated stems, per bin per block (LS)
        others = v.get("others", ["vocals", "drums", "bass", "piano", "other"])
        Ss = np.stack([stft(est[k], N, H) for k in others if k in est], -1)  # C,F,T,J
        C, F, T, J = Ss.shape
        bl = int(v.get("bl", 43)); beta = v["proj"]; lam = v.get("lam", 1e-3)
        Gn = G.copy()
        for t0 in range(0, T, bl):
            Sb = Ss[:, :, t0:t0+bl]; Gb = G[:, :, t0:t0+bl]
            if v.get("joint", 0):  # pool channels
                A = np.einsum("cftj,cftk->fjk", Sb.conj(), Sb)[None]; b = np.einsum("cftj,cft->fj", Sb.conj(), Gb)[None]
            else:
                A = np.einsum("cftj,cftk->cfjk", Sb.conj(), Sb); b = np.einsum("cftj,cft->cfj", Sb.conj(), Gb)
            tr = np.real(np.trace(A, axis1=-2, axis2=-1))[..., None, None] / J
            A = A + (lam * tr + 1e-12) * np.eye(J)
            g = np.linalg.solve(A, b[..., None])[..., 0]
            if v.get("pos", 0):  # only remove in-phase (real positive) leakage
                g = np.maximum(g.real, 0).astype(np.complex64)
            Gn[:, :, t0:t0+bl] = Gb - beta * np.einsum("cftj,cfj->cft", Sb, np.broadcast_to(g, (C,) + g.shape[1:]))
        return istft(Gn * w[None], n, N, H)
    if "gate" in v:  # expander on guitar/mix ratio
        X = stft(mix, N, H)
        r = (np.abs(G).mean(0) + 1e-9) / (np.abs(X).mean(0) + 1e-9)
        t = v["gate"]
        w = w * np.clip(r / t, 0, 1) ** v.get("gp", 1.0)
    return istft(G * w[None], n, N, H)

def run_track(args):
    td, estdir, variants, sdr = args
    refs = {k: rd(td / f"{k}.wav") for k in STEMS if (td / f"{k}.wav").exists()}
    mix = rd(td / "mixture.wav")
    est = {k: rd(estdir / td.name / f"{k}.wav") for k in STEMS if (estdir / td.name / f"{k}.wav").exists()}
    n = min(mix.shape[0], *(x.shape[0] for x in est.values()), *[rd(p).shape[0] for p in (BAR/"htdemucs_ft"/"guitar"/td.name).glob("bass.wav")], *(x.shape[0] for x in refs.values()))
    refs = {k: v[:n] for k, v in refs.items()}; est = {k: v[:n] for k, v in est.items()}; mix = mix[:n]
    present = {k: v for k, v in refs.items() if score.rms_db(v) > score.SILENT_DB}
    out = {}
    est["_track"] = td.name
    for name, v in variants:
        g = est["guitar"] if not v else process(v, est, mix)
        energy, resid, tot = score.decompose(g, present)
        tgt = energy["guitar"]
        row = {"usdr": score.usdr(refs["guitar"], g), "bleed": score.db(sum(e for k, e in energy.items() if k != "guitar"), tgt),
               "recall": score.db(tgt, float(np.sum(np.abs(score.stft(refs["guitar"])) ** 2)))}
        for k in present:
            if k != "guitar": row["b_" + k] = score.db(energy[k], tgt)
        if sdr: row["sdr"] = float(score.museval_sdr(refs["guitar"][None], g[None])[0])
        out[name] = row
    return td.name, out

def parse(s):
    if s == "base": return (s, None)
    v = {}
    for part in s.split(","):
        k, val = part.split("=")
        if k in ("others", "xs"): v[k] = val.split("+")
        elif k == "wt": v[k] = {a.split(":")[0]: float(a.split(":")[1]) for a in val.split("+")}
        else: v[k] = float(val) if "." in val else int(val)
    return (s, v)

if __name__ == "__main__":
    estdir = pathlib.Path(sys.argv[1]); sdr = "--sdr" in sys.argv
    variants = [parse(a) for a in sys.argv[2:] if not a.startswith("--")]
    tracks = sorted(p for p in MEDIA.iterdir() if p.is_dir())
    with ProcessPoolExecutor(13) as ex:
        res = dict(ex.map(run_track, [(t, estdir, variants, sdr) for t in tracks]))
    keys = ["sdr", "usdr", "bleed", "recall", "b_bass", "b_drums", "b_vocals", "b_other"]
    print("variant".ljust(48) + "".join(k.rjust(9) for k in keys))
    for name, _ in variants:
        cells = []
        for k in keys:
            vals = [res[t][name][k] for t in res if k in res[t][name]]
            if not vals: cells.append("".rjust(9)); continue
            m = np.mean(vals) if k == "usdr" else np.median(vals)
            cells.append(f"{m:9.2f}")
        print(name.ljust(48) + "".join(cells), flush=True)
    import tempfile
    json.dump(res, open(pathlib.Path(tempfile.gettempdir()) / "bleed_lab_last.json", "w"), indent=1)
