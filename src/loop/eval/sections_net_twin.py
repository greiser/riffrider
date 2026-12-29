"""Numpy twin of the app's boundary stage on the network's curves (dev-only measurements).

usage: python -I twin.py <checkpoint.pt> [--thr 0.2 --win 48] [--sets sal_val,hx_val] [--grid]
"""
import argparse, json, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
import torch
import sections_net_data as D
import sections_net_train as T
from sections_net_model import SecNet

LAB = D.LAB


def preds_for(ck_path, songs):
    cache = ck_path + ".preds.npz"
    if os.path.exists(cache) and os.path.getmtime(cache) > os.path.getmtime(ck_path):
        z = np.load(cache)
        return {k: z[k] for k in z.files}
    ck = torch.load(ck_path, map_location="cpu", weights_only=True)
    m = SecNet(c=ck["args"]["c"], attn=ck["args"]["attn"], drop=ck["args"]["drop"])
    m.load_state_dict(ck["model"]); m.eval()
    torch.set_num_threads(6)
    out = {s["id"]: T.predict(m, s)[:, :3].astype(np.float16) for s in songs}
    np.savez(cache, **out)
    return out


def beats_of(song):
    """(beat times, beats per bar, phase of the current build without the network, its section starts)."""
    if song["src"] == "hx":
        b = song["beats"]; d = song["down"]
        if len(d) < 3 or len(b) < 16:
            return None
        idx = np.searchsorted(b, d[:-1] + 1e-6) - 1
        bpb = int(np.round(np.median(np.diff(np.searchsorted(b, d - 1e-6)))))
        first = int(np.searchsorted(b, d[0] - 1e-6))
        return b, max(2, bpb), first % max(2, bpb), None
    f = os.path.join(LAB, "beats_old", song["id"] + ".json")
    if not os.path.exists(f):
        return None
    j = json.load(open(f))
    b = np.array(j["beats"]) / j["sampleRate"]
    old = [s["a"] / j["sampleRate"] for s in j["sections"]]
    return b, j["beatsPerBar"], j["downbeat"] % j["beatsPerBar"], old


def at(p, t):
    x = np.clip(t / T.STEP - 0.5, 0, len(p) - 1)
    i = np.minimum(x.astype(int), len(p) - 2); f = x - i
    return p[i] * (1 - f) + p[i + 1] * f


def net_phase(p_down, beats, bpb, old_score=None):
    v = np.maximum.reduce([at(p_down, beats - T.STEP), at(p_down, beats), at(p_down, beats + T.STEP)])
    return int(np.argmax([v[q::bpb].mean() for q in range(bpb)]))


def peaks(p, thr, win):
    pk = T.pick(p, thr, win)
    out = []
    for s in pk:
        d = 0.0
        if 0 < s < len(p) - 1:
            l, r, v = p[s - 1], p[s + 1], p[s]; den = l - 2 * v + r
            if den < -1e-9:
                d = float(np.clip(0.5 * (l - r) / den, -0.5, 0.5))
        out.append(((s + 0.5 + d) * T.STEP, float(p[s])))
    return out


def snap(pk, beats, bpb, phase, ksnap=2, min_beats=8, every=None):
    """Each peak to the bar line nearest in time within +-ksnap beats; the strongest first, 8 beats apart."""
    n = len(beats); best = {}
    step = every or bpb
    for t, v in pk:
        c = int(np.searchsorted(beats, t))
        cand = [i for i in range(max(1, c - ksnap - 1), min(n - 1, c + ksnap + 1)) if (i - phase) % step == 0]
        if not cand:
            continue
        i = min(cand, key=lambda i: abs(beats[i] - t))
        best[i] = max(best.get(i, 0), v)
    cuts = []
    for i, v in sorted(best.items(), key=lambda kv: -kv[1]):
        if all(abs(i - x) >= min_beats for x in cuts):
            cuts.append(i)
    return sorted(beats[i] for i in cuts)


def snap_near(pk, beats, bpb, phase, reach=1, min_beats=8):
    """A peak goes to a bar line when one is within +-reach beats of its nearest beat, else to that beat."""
    n = len(beats); best = {}
    for t, v in pk:
        c = int(np.searchsorted(beats, t))
        c = min(range(max(1, c - 1), min(n - 1, c + 1) + 0) or [max(1, min(n - 2, c))], key=lambda i: abs(beats[i] - t))
        cand = [i for i in range(max(1, c - reach), min(n - 1, c + reach + 1)) if (i - phase) % bpb == 0]
        i = min(cand, key=lambda i: abs(beats[i] - t)) if cand else c
        best[i] = max(best.get(i, 0), v)
    cuts = []
    for i, v in sorted(best.items(), key=lambda kv: -kv[1]):
        if all(abs(i - x) >= min_beats for x in cuts):
            cuts.append(i)
    return sorted(beats[i] for i in cuts)


def oracle_phase(song, beats, bpb):
    gb = [b for b in song["bounds"] if 1.0 < b < song["end"] - 1.0]
    if not gb:
        return 0
    sc = []
    for q in range(bpb):
        bars = beats[q::bpb]
        sc.append(sum(np.min(np.abs(bars - b)) <= 0.5 for b in gb))
    return int(np.argmax(sc))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ck")
    ap.add_argument("--thr", type=float, default=None)
    ap.add_argument("--win", type=int, default=None)
    ap.add_argument("--sets", default="sal_val,hx_val,sal_eval,sal_holdout,sal_fresh,hx_test")
    ap.add_argument("--grid", action="store_true")
    a = ap.parse_args()
    songs = D.load_all()
    sets = a.sets.split(",")
    songs = [s for s in songs if s["set"] in sets]
    P = preds_for(a.ck, songs)
    ck = torch.load(a.ck, map_location="cpu", weights_only=True)
    thr = a.thr if a.thr is not None else ck["thr"]; win = a.win or ck["win"]
    print("checkpoint epoch", ck["ep"], "thr", thr, "win", win)
    grid = [(thr, win)]
    if a.grid:
        grid = [(t, w) for w in (32, 48, 64) for t in (0.1, 0.15, 0.2, 0.25, 0.3, 0.4)]
    for thr, win in grid:
        if a.grid:
            print("== thr", thr, "win", win)
        for st in sets:
            rows = {}
            ph_ok = {"old": [], "net": []}
            for s in [x for x in songs if x["set"] == st]:
                bt = beats_of(s)
                if bt is None:
                    continue
                beats, bpb, ph_old, old = bt
                p = P[s["id"]].astype(np.float32)
                pk = peaks(p[:, 0], thr, win)
                ph_net = net_phase(p[:, 2], beats, bpb)
                ph_or = oracle_phase(s, beats, bpb)
                ref_ph = ph_old if s["src"] == "hx" else ph_or
                ph_ok["net"].append(ph_net == ref_ph)
                if s["src"] != "hx":
                    ph_ok["old"].append(ph_old == ph_or)
                var = {"net raw": [t for t, _ in pk],
                       "net beat": snap(pk, beats, bpb, 0, every=1, ksnap=1),
                       "net bar(net ph)": snap(pk, beats, bpb, ph_net),
                       "net bar(best ph)": snap(pk, beats, bpb, ref_ph),
                       "near1(net ph)": snap_near(pk, beats, bpb, ph_net, 1), "near0(net ph)": snap_near(pk, beats, bpb, ph_net, 0)}
                if s["src"] != "hx":
                    var["trees (now)"] = old
                    var["net bar(old ph)"] = snap(pk, beats, bpb, ph_old)
                for k, v in var.items():
                    f05, f3, n = T.score(v, s)
                    rows.setdefault(k, []).append((f05[2], f3[2], f3[0], f3[1], n))
            print("%-12s" % st, "phase = best phase: net %.2f" % np.mean(ph_ok["net"]),
                  ("old %.2f" % np.mean(ph_ok["old"])) if ph_ok["old"] else "", "| songs", len(next(iter(rows.values()))))
            for k in ("trees (now)", "net raw", "net beat", "net bar(old ph)", "net bar(net ph)", "net bar(best ph)", "near1(net ph)", "near0(net ph)"):
                if k in rows:
                    m = np.mean(rows[k], axis=0)
                    print("   %-18s F@0.5 %.3f  F@3 %.3f  (P %.3f R %.3f)  sections %.1f" % (k, m[0], m[1], m[2], m[3], m[4]))


if __name__ == "__main__":
    main()
