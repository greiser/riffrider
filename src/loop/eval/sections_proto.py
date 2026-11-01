"""Prototype of the section algorithm on the app's own beat features (dev-only, never shipped).

Reads the --sections-batch --sections-batch-features JSONs (beats, bars, per-beat chroma / MFCC /
semitone features of the C++ analysis) and runs the candidate algorithm in numpy, so its parameters
can be tuned in seconds; the shipped C++ (loop/SongAnalysis.cpp) implements the chosen algorithm and
is scored by sections_eval.py through the app's CLI.

usage: python -I sections_proto.py --media <media/sections> --feats <dir of batch JSONs> [--grid] [--half even|odd]
"""
import argparse
import csv
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import sections_eval as SE  # noqa: E402


def load(feats, sid):
    j = json.load(open(os.path.join(feats, sid + ".json")))
    sr = j["sampleRate"]
    j["beatT"] = np.array(j["beats"]) / sr
    j["barT"] = np.array(j["bars"]) / sr
    j["dur"] = j["trackFrames"] / sr
    for k in ("chroma", "mfcc", "pitch"):
        j[k] = np.array(j[k], dtype=float)
    return j


def zs(x):
    return (x - x.mean(0)) / (x.std(0) + 1e-9)


def unit(x):
    return x / (np.linalg.norm(x, axis=1, keepdims=True) + 1e-9)


def bar_features(j, P):
    """Bar-synchronous feature rows; returns (bar start times, X_chroma, X_timbre)."""
    bt = j["beatT"]
    bpb = j["beatsPerBar"]
    idx = list(range(j["downbeat"] % bpb, len(bt), bpb))
    starts = bt[idx]
    C, M, Pi = [], [], []
    for a, b in zip(idx[:-1], idx[1:]):
        C.append(j["chroma"][a:b].mean(0))
        M.append(j["mfcc"][a:b].mean(0))
        Pi.append(j["pitch"][a:b].mean(0))
    return starts, np.array(C), np.array(M), np.array(Pi)


def knn_affinity(X, k, width=3):
    """librosa.segment.recurrence_matrix(mode='affinity', sym=True): mutual k-NN outside |i-j| < width,
    exp(-d / median distance to the k-th neighbor)."""
    D = np.sqrt(np.maximum(((X[:, None, :] - X[None, :, :]) ** 2).sum(-1), 0))
    n = len(X)
    ii = np.arange(n)
    D[np.abs(ii[:, None] - ii[None, :]) < width] = np.inf
    order = np.argsort(D, axis=1)[:, :k]
    mask = np.zeros_like(D, dtype=bool)
    mask[ii[:, None], order] = True
    mask &= np.isfinite(D)
    mask = mask & mask.T
    kth = np.sort(D, axis=1)[:, k - 1]
    bw = np.median(kth[np.isfinite(kth)]) + 1e-9
    A = np.where(mask, np.exp(-np.where(np.isfinite(D), D, 0) / bw), 0.0)
    return A


def diag_median(A, w):
    """Median filter along diagonals (time-lag), width w."""
    n = len(A)
    out = np.zeros_like(A)
    h = w // 2
    for i in range(n):
        for jx in range(n):
            vals = []
            for t in range(-h, h + 1):
                a, b = i + t, jx + t
                if 0 <= a < n and 0 <= b < n:
                    vals.append(A[a, b])
            out[i, jx] = np.median(vals)
    return out


def diag_median_fast(A, w):
    n = len(A)
    h = w // 2
    P = np.full((n + 2 * h, n + 2 * h), np.nan)
    P[h:h + n, h:h + n] = A
    stack = np.stack([P[h + t:h + t + n, h + t:h + t + n] for t in range(-h, h + 1)])
    return np.nanmedian(stack, axis=0)


def laplacian_labels(Xrec, Xpath, P):
    n = len(Xrec)
    w = P.get("width", 3)
    k = max(2, int(P["knn_scale"] * np.ceil(np.sqrt(n - 2 * w + 1))))
    R = knn_affinity(Xrec, min(k, n - 1), w)
    R = diag_median_fast(R, P["lag_w"])
    d = np.sum(np.diff(Xpath, axis=0) ** 2, axis=1)
    ps = np.exp(-d / (np.median(d) + 1e-9))
    Rp = np.diag(ps, 1) + np.diag(ps, -1)
    dp, dr = Rp.sum(1), R.sum(1)
    mu = dp.dot(dp + dr) / np.sum((dp + dr) ** 2)
    A = mu * R + (1 - mu) * Rp
    deg = A.sum(1)
    Dm = 1.0 / np.sqrt(deg + 1e-9)
    L = np.eye(n) - Dm[:, None] * A * Dm[None, :]
    ev, V = np.linalg.eigh(L)
    return ev, V


def median_rows(V, w):
    n = len(V)
    h = w // 2
    out = np.empty_like(V)
    for i in range(n):
        out[i] = np.median(V[max(0, i - h):min(n, i + h + 1)], axis=0)
    return out


def kmeans(X, k, iters=50, seed=0, restarts=8):
    rng = np.random.default_rng(seed)
    best, bestc = None, np.inf
    for r in range(restarts):
        # k-means++ init
        c = [X[rng.integers(len(X))]]
        for _ in range(1, k):
            d = np.min(((X[:, None] - np.array(c)[None]) ** 2).sum(-1), axis=1)
            c.append(X[rng.choice(len(X), p=d / d.sum())] if d.sum() > 0 else X[rng.integers(len(X))])
        c = np.array(c)
        for _ in range(iters):
            lab = np.argmin(((X[:, None] - c[None]) ** 2).sum(-1), axis=1)
            nc = np.array([X[lab == q].mean(0) if np.any(lab == q) else c[q] for q in range(k)])
            if np.allclose(nc, c):
                break
            c = nc
        cost = np.sum((X - c[lab]) ** 2)
        if cost < bestc:
            bestc, best = cost, lab
    return best, bestc


def segments_from_labels(lab, min_len):
    """Runs of equal labels; runs shorter than min_len are merged into the neighbor that is more similar (longer)."""
    lab = list(lab)
    while True:
        runs = []
        s = 0
        for i in range(1, len(lab) + 1):
            if i == len(lab) or lab[i] != lab[s]:
                runs.append((s, i, lab[s]))
                s = i
        short = [r for r in runs if r[1] - r[0] < min_len]
        if not short or len(runs) == 1:
            return runs
        r = min(short, key=lambda r: r[1] - r[0])
        k = runs.index(r)
        left = runs[k - 1] if k > 0 else None
        right = runs[k + 1] if k + 1 < len(runs) else None
        tgt = left if (right is None or (left is not None and left[1] - left[0] >= right[1] - right[0])) else right
        for i in range(r[0], r[1]):
            lab[i] = tgt[2]


def algo(j, P):
    starts, C, M, Pi = bar_features(j, P)
    n = len(C)
    if n < 8:
        return [(0.0, j["dur"], "A")]
    Cz, Mz = zs(C), zs(M[:, 1:P["n_mfcc"]])
    # time-delay embedding for the recurrence
    E = P["embed"]
    Xc = np.hstack([np.vstack([Cz[min(n - 1, i + e)] for i in range(n)]) for e in range(E)])
    Xm = np.hstack([np.vstack([Mz[min(n - 1, i + e)] for i in range(n)]) for e in range(E)])
    Xrec = np.hstack([P["w_chroma"] * unit(Xc), (1 - P["w_chroma"]) * unit(Xm)])
    ev, V = laplacian_labels(Xrec, Mz, P)
    V = median_rows(V, P["ev_med"])
    best = None
    for k in P["ks"]:
        Cn = np.sqrt(np.cumsum(V ** 2, axis=1))
        X = V[:, :k] / (Cn[:, k - 1:k] + 1e-9)
        lab, cost = kmeans(X, k)
        runs = segments_from_labels(lab, P["min_bars"])
        nseg = len(runs)
        # choose k: number of segments close to the expected count for the song length
        target = j["dur"] / P["sec_per_seg"]
        sc = abs(np.log((nseg + 1e-9) / target))
        if best is None or sc < best[0]:
            best = (sc, k, runs)
    runs = best[2]
    out = []
    for a, b, l in runs:
        ta = 0.0 if a == 0 and starts[0] < 3.0 else starts[a]
        tb = j["dur"] if b >= n else starts[b]
        out.append((ta, tb, chr(65 + int(l))))
    if starts[0] >= 3.0:
        out.insert(0, (0.0, starts[0], "Intro"))
    return out


DEFAULT = dict(n_mfcc=13, embed=4, w_chroma=0.5, knn_scale=2.0, lag_w=7, ev_med=3, ks=[3, 4, 5, 6, 7, 8],
               min_bars=2, sec_per_seg=22.0)


def evaluate(tracks, sal, feats, P, which="all"):
    res = []
    for t in tracks:
        sid = t["song_id"]
        if which == "even" and int(sid) % 2:
            continue
        if which == "odd" and not int(sid) % 2:
            continue
        j = load(feats, sid)
        gt_iv, gt_lab, end = SE.gt_upper(sal, sid)
        secs = algo(j, P)
        r = SE.score(gt_iv, gt_lab, end, secs, SE.gt_solo(sal, sid))
        # recall of the boundaries next to noise / silence vs the others (3 s)
        est_b = np.array([a for a, b, l in secs[1:]])
        for i in range(1, len(gt_lab)):
            zb = gt_lab[i].lower() in ("z", "silence") or gt_lab[i - 1].lower() in ("z", "silence")
            hit = len(est_b) > 0 and np.min(np.abs(est_b - gt_iv[i, 0])) <= 3.0
            r.setdefault("zb", []).append(hit) if zb else r.setdefault("ib", []).append(hit)
        res.append(r)
    out = {k: float(np.mean([r[k] for r in res])) for k in ("F05", "F3", "P3", "R3", "PF", "NCE", "nEst")}
    out["Rz"] = float(np.mean(sum((r.get("zb", []) for r in res), [])))
    out["Ri"] = float(np.mean(sum((r.get("ib", []) for r in res), [])))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--media", required=True)
    ap.add_argument("--feats", required=True)
    ap.add_argument("--set", default="")
    ap.add_argument("--half", default="all")
    ap.add_argument("--oracle", action="store_true")
    a = ap.parse_args()
    sal = os.path.join(a.media, "salami-data", "salami-data-public-master")
    tracks = list(csv.DictReader(open(os.path.join(a.media, "tracks.csv"), encoding="utf-8")))
    if a.oracle:
        # How close are the annotated boundaries to our bar lines / beats?
        hb, hbe, n = 0, 0, 0
        for t in tracks:
            j = load(a.feats, t["song_id"])
            iv, lab, end = SE.gt_upper(sal, t["song_id"])
            for x in iv[1:, 0]:
                n += 1
                hb += np.min(np.abs(j["barT"] - x)) <= 0.5
                hbe += np.min(np.abs(j["beatT"] - x)) <= 0.5
        print("GT boundaries within 0.5 s of a bar line %.3f, of a beat %.3f (n=%d)" % (hb / n, hbe / n, n))
        return
    P = dict(DEFAULT)
    for kv in [x for x in a.set.split(";") if x]:
        k, v = kv.split("=")
        P[k] = json.loads(v)
    r = evaluate(tracks, sal, a.feats, P, a.half)
    print(a.set, "|", " ".join("%s %.3f" % (k, v) for k, v in r.items()))



def beat_algo(j, P):
    bt = j["beatT"]
    n = len(bt)
    feats = {"chroma": zs(j["chroma"]), "mfcc": zs(j["mfcc"][:, 1:P["n_mfcc"]]), "pitch": zs(j["pitch"][:, P["pitch_lo"]:])}
    rec = [unit(feats[f]) * w for f, w in P["rec_feats"].items() if w > 0]
    Xrec = np.hstack(rec)
    E = P["embed"]
    if E > 1:
        Xrec = np.hstack([Xrec[np.minimum(np.arange(n) + e, n - 1)] for e in range(E)])
    ev, V = laplacian_labels(Xrec, feats["mfcc"], P)
    V = median_rows(V, P["ev_med"])
    best = None
    Cn = np.sqrt(np.cumsum(V ** 2, axis=1))
    for k in P["ks"]:
        X = V[:, :k] / (Cn[:, k - 1:k] + 1e-9)
        lab, cost = kmeans(X, k, restarts=P["restarts"])
        runs = segments_from_labels(lab, P["min_beats"])
        target = j["dur"] / P["sec_per_seg"]
        sc = abs(np.log(len(runs) / target)) if P["pick"] == "count" else 0
        if best is None or sc < best[0]:
            best = (sc, k, runs)
    out = []
    for a, b, l in best[2]:
        ta = 0.0 if a == 0 else bt[a]
        tb = j["dur"] if b >= n else bt[b]
        out.append((ta, tb, chr(65 + int(l))))
    return out


DEFAULT.update(dict(level="beat", rec_feats={"chroma": 0.0, "pitch": 1.0, "mfcc": 0.0}, pitch_lo=0, min_beats=8, restarts=4,
                    pick="count"))
_bar_algo = algo


def algo(j, P):  # noqa: F811
    return beat_algo(j, P) if P.get("level") == "beat" else _bar_algo(j, P)



def checker_novelty(S, h):
    """Foote checkerboard novelty with a Gaussian-tapered kernel of half-size h."""
    n = len(S)
    u = np.arange(-h, h)
    g = np.exp(-0.5 * ((u + 0.5) / (h / 2.0)) ** 2)
    G = np.outer(g, g) * np.sign(u + 0.5)[:, None] * np.sign(u + 0.5)[None, :]
    Pd = np.pad(S, h, mode="edge")
    out = np.zeros(n)
    for i in range(n):
        out[i] = np.sum(Pd[i:i + 2 * h, i:i + 2 * h] * G)
    out[:2] = 0
    return np.maximum(out, 0)


def ssm(X):
    U = unit(X)
    return U @ U.T


def smooth(x, w):
    if w <= 1:
        return x
    k = np.hanning(w + 2)[1:-1]
    k /= k.sum()
    return np.convolve(x, k, mode="same")


def norm01(x):
    x = x - np.median(x)
    return np.maximum(x, 0) / (np.percentile(x, 99) + 1e-9)


def novelty_algo(j, P):
    bt = j["beatT"]
    n = len(bt)
    bpb = j["beatsPerBar"]
    db = j["downbeat"] % bpb
    C = zs(j["chroma"])
    Mf = zs(j["mfcc"][:, 1:P["n_mfcc"]])
    Pi = zs(j["pitch"])
    loud = j["mfcc"][:, 0]
    E = P["embed"]
    emb = lambda X: np.hstack([X[np.minimum(np.arange(n) + e, n - 1)] for e in range(E)]) if E > 1 else X
    nov = np.zeros(n)
    h = P["kern"]
    for name, X in (("mfcc", Mf), ("chroma", C), ("pitch", Pi)):
        w = P["nov_w"].get(name, 0)
        if w > 0:
            nov += w * norm01(checker_novelty(ssm(emb(X)), h))
    if P["nov_w"].get("loud", 0) > 0:
        L = np.convolve(loud, np.ones(8) / 8, mode="same")
        d = np.abs(np.r_[np.zeros(8), L[8:] - L[:-8]])
        d = np.r_[d[4:], np.zeros(4)]
        nov += P["nov_w"]["loud"] * norm01(d)
    if P.get("w_sf", 0) > 0:
        nov += P["w_sf"] * norm01(sf_novelty(j, P))
    if P.get("w_zn", 0) > 0:
        z = noise_prob(j, P)
        h2 = 4
        zz = np.r_[np.full(h2, z[0]), z, np.full(h2, z[-1])]
        d = np.array([abs(zz[i + h2:i + 2 * h2].mean() - zz[i:i + h2].mean()) for i in range(n)])
        nov += P["w_zn"] * d / 0.5
    if P["nov_w"].get("lsd", 0) > 0:
        Xrec = np.hstack([unit(C), unit(Pi), unit(Mf)])
        ev, V = laplacian_labels(Xrec, Mf, P)
        V = median_rows(V, P["ev_med"])
        Cn = np.sqrt(np.cumsum(V ** 2, axis=1))
        lc = np.zeros(n)
        for k in P["ks"]:
            X = V[:, :k] / (Cn[:, k - 1:k] + 1e-9)
            lab, _ = kmeans(X, k, restarts=2)
            lc[1:] += (lab[1:] != lab[:-1])
        nov += P["nov_w"]["lsd"] * norm01(smooth(lc, 3))
    # bar / phrase prior
    isbar = ((np.arange(n) - db) % bpb) == 0
    nov = nov * np.where(isbar, P["bar_bonus"], 1.0)
    # phrase: 4-bar phase with the most novelty
    if P["phrase_bonus"] != 1.0:
        best, bq = -1, 0
        for q in range(4 * bpb):
            sc = nov[q::4 * bpb].sum()
            if sc > best:
                best, bq = sc, q
        ph = ((np.arange(n) - bq) % (4 * bpb)) == 0
        nov = nov * np.where(ph, P["phrase_bonus"], 1.0)
    # peaks
    W = P["peak_w"]
    cand = [i for i in range(2, n - 2) if nov[i] > 0 and nov[i] == nov[max(0, i - W):i + W + 1].max()]
    cand.sort(key=lambda i: -nov[i])
    target = int(round(j["dur"] / P["sec_per_seg"]))
    cuts = []
    for c in cand:
        if all(abs(c - x) >= P["min_beats"] for x in cuts):
            cuts.append(c)
        if len(cuts) >= target - 1:
            break
    cuts.sort()
    if P.get("refine", 0) > 0:
        r = P["refine"]
        fine = np.zeros(n)
        for name, X in (("mfcc", Mf), ("chroma", C)):
            fine += norm01(checker_novelty(ssm(X), P["fine_k"]))
        if P.get("fine_sf", 0) > 0:
            fine += P["fine_sf"] * norm01(sf_novelty(j, P))
        fine = fine * np.where(isbar, P["fine_bar"], 1.0)
        nc = []
        for c in cuts:
            lo, hi = max(1, c - r), min(n - 1, c + r + 1)
            nc.append(lo + int(np.argmax(fine[lo:hi])))
        cuts = sorted(set(nc))
    edges = [0] + cuts + [n]
    out = []
    for a, b in zip(edges[:-1], edges[1:]):
        out.append((0.0 if a == 0 else bt[a], j["dur"] if b >= n else bt[b], "A"))
    return out


DEFAULT.update(dict(level="nov", kern=16, nov_w={"mfcc": 1.0, "chroma": 1.0}, bar_bonus=1.3, phrase_bonus=1.0, peak_w=8,
                    sec_per_seg=20.0))
_prev_algo2 = algo


def algo(j, P):  # noqa: F811
    return novelty_algo(j, P) if P.get("level") == "nov" else _prev_algo2(j, P)



def noise_prob(j, P):
    """Per-beat probability of crowd noise / talk / silence (not music): quiet against the song and no clear pitch class."""
    m = j["mfcc"]
    rel0 = m[:, 0] - np.median(m[:, 0])
    peak = j["chroma"].max(1)
    k = np.ones(P["z_smooth"]) / P["z_smooth"]
    rel0 = np.convolve(rel0, k, mode="same")
    peak = np.convolve(peak, k, mode="same")
    x = P["z_b"] + P["z_wl"] * rel0 + P["z_wp"] * (peak - 0.5)
    return 1 / (1 + np.exp(-x))


def music_span(j, P):
    z = noise_prob(j, P)
    n = len(z)
    d = z - 0.5
    cs = np.cumsum(d)
    s = int(np.argmax(np.r_[0, cs])) if n else 0      # prefix with the most noise evidence
    cr = np.cumsum(d[::-1])
    e = n - int(np.argmax(np.r_[0, cr]))
    bt = j["beatT"]
    if s > 0 and bt[s] < P["z_min"]:
        s = 0
    if e < n and j["dur"] - bt[e] < P["z_min"]:
        e = n
    if e - s < n // 3:
        s, e = 0, n
    return s, e, z


def seg_label(j, segs, P):
    C = unit(zs(j["chroma"]))
    Mf = unit(zs(j["mfcc"][:, 1:P["n_mfcc"]]))
    feats = []
    for a, b in segs:
        f = np.r_[P["lab_wc"] * C[a:b].mean(0), (1 - P["lab_wc"]) * Mf[a:b].mean(0)]
        feats.append(f / (np.linalg.norm(f) + 1e-9))
    F = np.array(feats)
    S = F @ F.T
    # average-linkage agglomerative clustering on cosine similarity
    cl = [[i] for i in range(len(segs))]
    while len(cl) > 1:
        best, bi, bj = -2, -1, -1
        for x in range(len(cl)):
            for y in range(x + 1, len(cl)):
                v = np.mean([S[p, q] for p in cl[x] for q in cl[y]])
                if v > best:
                    best, bi, bj = v, x, y
        if best < P["lab_thr"]:
            break
        cl[bi] += cl[bj]
        del cl[bj]
    lab = [0] * len(segs)
    order = sorted(range(len(cl)), key=lambda c: min(cl[c]))
    for li, c in enumerate(order):
        for i in cl[c]:
            lab[i] = li
    return lab


def full_algo(j, P):
    bt = j["beatT"]
    n = len(bt)
    s, e, z = music_span(j, P) if P["z_on"] else (0, n, None)
    sub = dict(j)
    for k in ("chroma", "mfcc", "pitch"):
        sub[k] = j[k][s:e]
    sub["beatT"] = bt[s:e]
    sub["downbeat"] = (j["downbeat"] - s) % j["beatsPerBar"]
    mus_dur = (bt[e] if e < n else j["dur"]) - bt[s]
    sub["dur"] = mus_dur
    inner = novelty_algo(sub, P) if e - s > 2 * P["kern"] else [(0, mus_dur, "A")]
    # back to beat indices
    edges = [s]
    for a, b, _ in inner[1:]:
        edges.append(s + int(np.argmin(np.abs(bt[s:e] - (a + bt[s])))) if False else s + int(np.searchsorted(sub["beatT"], a + 0 * bt[s])))
    edges.append(e)
    segs = list(zip(edges[:-1], edges[1:]))
    segs = [(a, b) for a, b in segs if b > a]
    lab = seg_label(j, segs, P) if P["labels"] else [0] * len(segs)
    out = []
    if s > 0:
        out.append((0.0, bt[s], "Z"))
    for (a, b), l in zip(segs, lab):
        out.append((0.0 if a == 0 else bt[a], j["dur"] if b >= n else bt[b], chr(65 + l)))
    if e < n:
        out.append((bt[e], j["dur"], "Z"))
    return out


DEFAULT.update(dict(level="full", z_on=True, z_smooth=8, z_b=-0.78, z_wl=-0.0434, z_wp=-11.5, z_min=2.0, labels=True, lab_wc=0.5,
                    lab_thr=-0.2, kern=32, embed=1, peak_w=16, sec_per_seg=16.0))
_prev_algo3 = algo


def algo(j, P):  # noqa: F811
    return full_algo(j, P) if P.get("level") == "full" else _prev_algo3(j, P)



def full2(j, P):
    bt = j["beatT"]
    n = len(bt)
    secs = novelty_algo(j, P)
    edges = [0] + [int(np.searchsorted(bt, a)) for a, _, _ in secs[1:]] + [n]
    segs = [(a, b) for a, b in zip(edges[:-1], edges[1:]) if b > a]
    z = noise_prob(j, P)
    isz = [False] * len(segs)
    for order in (range(len(segs)), reversed(range(len(segs)))):
        for i in order:
            a, b = segs[i]
            if z[a:b].mean() > P["z_seg"]:
                isz[i] = True
            else:
                break
    mus = [sg for sg, f in zip(segs, isz) if not f]
    if P["labels"] == "lsd" and mus:
        lab = iter(lsd_seg_label(j, mus, P))
    else:
        lab = iter(seg_label(j, mus, P) if (P["labels"] and mus) else [0] * len(mus))
    out = []
    for (a, b), f in zip(segs, isz):
        out.append((0.0 if a == 0 else bt[a], j["dur"] if b >= n else bt[b], "Z" if f else chr(65 + next(lab))))
    return out


DEFAULT.update(dict(level="full2", w_zn=1.0, z_seg=0.5))
_prev_algo4 = algo


def algo(j, P):  # noqa: F811
    return full2(j, P) if P.get("level") == "full2" else _prev_algo4(j, P)



def sf_novelty(j, P):
    """Structural features (Serra et al. 2014): novelty of the time-lag recurrence."""
    import scipy.ndimage as ndi
    n = len(j["beatT"])
    X = np.hstack([P["sf_wc"] * unit(zs(j["chroma"])), (1 - P["sf_wc"]) * unit(zs(j["mfcc"][:, 1:P["n_mfcc"]]))])
    m = P["sf_m"]
    if P["sf_dir"] == "back":
        X = np.hstack([X[np.maximum(np.arange(n) - e, 0)] for e in range(m)])
    elif P["sf_dir"] == "fwd":
        X = np.hstack([X[np.minimum(np.arange(n) + e, n - 1)] for e in range(m)])
    else:
        X = np.hstack([X[np.clip(np.arange(n) + e - m // 2, 0, n - 1)] for e in range(m)])
    D = ((X[:, None] - X[None]) ** 2).sum(-1)
    k = max(2, int(P["sf_kappa"] * n))
    th = np.sort(D, axis=1)[:, k]
    R = (D <= th[:, None]) & (D <= th[None, :])
    R = R.astype(float)
    ii = np.arange(n)
    L = R[ii[:, None], (ii[:, None] + ii[None, :]) % n]
    L = ndi.gaussian_filter(L, sigma=(P["sf_st"], P["sf_sl"]), mode="nearest")
    c = np.r_[0, np.sum(np.diff(L, axis=0) ** 2, axis=1)]
    # the embedding looks back m beats: a change at beat i shows up from i on
    sh = P["sf_shift"]
    if sh > 0:
        c = np.r_[c[sh:], np.zeros(sh)]
    elif sh < 0:
        c = np.r_[np.zeros(-sh), c[:sh]]
    return c


DEFAULT.update(dict(refine=0, fine_k=4, fine_bar=1.0, fine_sf=0.0, sf_dir="back", sf_shift=0, w_sf=0.0, sf_wc=0.5, sf_m=8, sf_kappa=0.04, sf_st=8.0, sf_sl=0.5))



def lsd_seg_label(j, segs, P):
    a0, b0 = segs[0][0], segs[-1][1]
    C = zs(j["chroma"][a0:b0]); Mf = zs(j["mfcc"][a0:b0, 1:P["n_mfcc"]]); Pi = zs(j["pitch"][a0:b0])
    Xrec = np.hstack([unit(C), unit(Pi), unit(Mf)])
    ev, V = laplacian_labels(Xrec, Mf, P)
    V = median_rows(V, P["ev_med"])
    k = P["lab_k"]
    Cn = np.sqrt(np.cumsum(V ** 2, axis=1))
    X = V[:, :k] / (Cn[:, k - 1:k] + 1e-9)
    bl, _ = kmeans(X, k, restarts=4)
    lab = []
    for a, b in segs:
        vals = np.bincount(bl[a - a0:b - a0], minlength=k)
        lab.append(int(np.argmax(vals)))
    # renumber in order of appearance
    m = {}
    return [m.setdefault(l, len(m)) for l in lab]


DEFAULT.update(dict(lab_k=3))



# The configuration round 7 iteration 1 shipped (iteration 2 replaced its boundaries, noise ends and labels'
# post-processing with the trees of sections_train.py; the novelty curves and the labels are the same).
DEFAULT.update(dict(level="full2", w_zn=0.5, w_sf=1.0, sf_shift=2, refine=2, fine_bar=1000.0, ev_med=9, lag_w=7,
                    labels="lsd", lab_k=3))


if __name__ == "__main__":
    main()
