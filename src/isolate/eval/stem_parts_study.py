"""Round 10 ("iso-stem"): how the stem view finds the guitar's parts (FindPartSpots, SoloMap.cpp), tuned here (dev-only).

For every input (the 13 guitar eval excerpts and the two-guitar mixes of two_guitar_mixes.py) the app's own map of the
loop in the stem view (--isolate-map-dump with the stems cached: each cell's power is the guitar stem's) is split into
parts exactly as FindPartSpots does (a Gaussian across frequency, 1/4 1/2 1/4 down, basins, a merge tree with a saddle
ratio, each part's box the cells with the middle `cover` of its power), for a grid of the three constants. Spot 1 is then
scored with the TRUE stems through a static model of the filter's stem mask (sqrt-Hann 2048 / 512; per bin the guitar
stem's share of the mix S, the box's band edge and its stereo window by the STEM's position per bin (3 frames x 3 bins),
the rest at -40 dB): on the two-guitar mixes lead over (rhythm + rest) against the stem-only state and the lead kept; on
the excerpts the guitar over the rest against the stem-only state and the guitar kept. The constants are chosen on the
apart mixes first (the bar: +6 dB keeping -6 dB on all three), then on how little spot 1 loses on the excerpts.

Usage: evalvenv\\Scripts\\python.exe -I src\\isolate\\eval\\stem_parts_study.py --exe build\\riffrider.exe --cache <cache> --two <dir> --work <dir>
"""
import argparse, itertools, json, os, sys
import numpy as np
import soundfile as sf

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se   # noqa: E402

SR = 44100
G = 10 ** (-40 / 20)
PAN_EDGE = 0.12
EDGE = 1 / 6


def filt_stft(x):
    N, H = 2048, 512
    w = np.sqrt(0.5 - 0.5 * np.cos(2 * np.pi * np.arange(N) / N))
    xp = np.concatenate([np.zeros((N, 2)), x.astype(np.float64), np.zeros((N, 2))])
    ks = np.arange((SR + H - 1) // H, (len(x) - SR) // H + 1)
    idx = (ks * H - N // 2 + N)[:, None] + np.arange(N)[None, :]
    return np.fft.rfft(xp[idx] * w[None, :, None], axis=1)


def pan3(Z):
    from scipy.ndimage import uniform_filter
    pl, pr = np.abs(Z[..., 0]) ** 2, np.abs(Z[..., 1]) ** 2
    sl, sr = uniform_filter(pl, size=(3, 3), mode="nearest"), uniform_filter(pr, size=(3, 3), mode="nearest")
    al, ar = np.sqrt(sl), np.sqrt(sr)
    return np.where(al + ar > 1e-20, (ar - al) / np.maximum(al + ar, 1e-30), 0.0)


def band_w(f, lo, hi, e=EDGE):
    lf = np.log2(np.maximum(f, 1e-9))
    a = np.clip((lf - (np.log2(lo) - e / 2)) / e, 0, 1)
    b = np.clip(((np.log2(hi) + e / 2) - lf) / e, 0, 1)
    return np.where(f > 0, 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b)), 0.0)


def pan_w(p, lo, hi):
    a = np.ones_like(p) if lo <= -1 else np.clip((p - (lo - PAN_EDGE / 2)) / PAN_EDGE, 0, 1)
    b = np.ones_like(p) if hi >= 1 else np.clip(((hi + PAN_EDGE / 2) - p) / PAN_EDGE, 0, 1)
    return 0.5 - 0.5 * np.cos(np.pi * np.minimum(a, b))


def parts(E, maxDb, rows, cols, loHz, hiHz, sigma, saddle, cover, visible=50.0, nspots=3, minShare=0.05):
    """FindPartSpots (SoloMap.cpp), the same steps."""
    R, C = rows, cols
    E = np.where((E > 0) & (10 * np.log10(np.maximum(E, 1e-30)) >= maxDb - visible), E, 0.0).reshape(R, C)
    total = E.sum()
    reach = int(np.ceil(3 * sigma))
    d = np.arange(-reach, reach + 1)
    w = np.exp(-0.5 * (d / sigma) ** 2)
    T = np.zeros_like(E)
    for c in range(C):
        idx = c + d
        ok = (idx >= 0) & (idx < C)
        T[:, c] = (E[:, idx[ok]] * w[ok]).sum(1) / w[ok].sum()
    S = np.zeros_like(T)
    for r in range(R):
        a, ws = 0.5 * T[r], 0.5
        if r > 0: a = a + 0.25 * T[r - 1]; ws += 0.25
        if r + 1 < R: a = a + 0.25 * T[r + 1]; ws += 0.25
        S[r] = a / ws
    Sf = S.ravel()
    N = R * C

    def up(i):
        r, c = divmod(i, C)
        best = i
        for dr in (-1, 0, 1):
            for dc in (-1, 0, 1):
                rr, cc = r + dr, c + dc
                if (dr == 0 and dc == 0) or rr < 0 or rr >= R or cc < 0 or cc >= C:
                    continue
                j = rr * C + cc
                if Sf[j] > Sf[best] or (Sf[j] == Sf[best] and j < best):
                    best = j
        return best
    nxt = np.array([up(i) for i in range(N)])
    peak = -np.ones(N, int)
    for i in range(N):
        if not Sf[i] > 0:
            continue
        j = i
        for _ in range(N):
            k = nxt[j]
            if k == j:
                break
            j = k
        peak[i] = j
    parent = list(range(N))

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x
    edges = []
    for i in range(N):
        if peak[i] < 0:
            continue
        r, c = divmod(i, C)
        for dr, dc in ((0, 1), (1, 0), (1, 1), (1, -1)):
            rr, cc = r + dr, c + dc
            if rr >= R or cc < 0 or cc >= C:
                continue
            j = rr * C + cc
            if peak[j] < 0 or peak[j] == peak[i]:
                continue
            edges.append((min(Sf[i], Sf[j]), peak[i], peak[j]))
    edges.sort(key=lambda e: -e[0])
    top = np.zeros(N)
    for i in range(N):
        if peak[i] == i:
            top[i] = Sf[i]
    for s, a, b in edges:
        a, b = find(a), find(b)
        if a == b:
            continue
        if s >= saddle * min(top[a], top[b]):
            parent[b] = a
            top[a] = max(top[a], top[b])
    mass = np.zeros(N)
    Ef = E.ravel()
    for i in range(N):
        if peak[i] >= 0:
            mass[find(peak[i])] += Ef[i]
    roots = sorted([i for i in range(N) if mass[i] > 0], key=lambda x: -mass[x])
    rank = {r: k for k, r in enumerate(roots)}
    part = np.array([rank[find(peak[i])] if peak[i] >= 0 else -1 for i in range(N)])
    colHz = lambda c: loHz * (hiHz / loHz) ** (c / C)
    rowPan = lambda r: r / R * 2 - 1
    tail = 0.5 * (1 - cover)
    spots = []
    for k in range(len(roots)):
        if len(spots) >= nspots:
            break
        if k > 0 and mass[roots[k]] < minShare * total:
            break
        sel = (part == k).reshape(R, C)
        Ek = np.where(sel, E, 0)
        pm = Ek.sum()

        def span(v):
            lo, acc = 0, 0.0
            while lo + 1 < len(v) and acc + v[lo] <= tail * pm:
                acc += v[lo]; lo += 1
            hi, acc = len(v) - 1, 0.0
            while hi > lo and acc + v[hi] <= tail * pm:
                acc += v[hi]; hi -= 1
            return lo, hi
        c0, c1 = span(Ek.sum(0))
        r0, r1 = span(Ek.sum(1))
        if c1 - c0 < 2:
            c0, c1 = max(0, c0 - 1), min(C - 1, c1 + 1)
        sp = (colHz(c0), colHz(c1 + 1), -1.0 if r0 <= 0 else rowPan(r0), 1.0 if r1 >= R - 1 else rowPan(r1 + 1))
        clash = False
        gs = 2 ** (2.0 / 12)
        for o in spots:   # stand apart: 2 semitones or 0.16 of stereo position (kSpotGapSemis / kSpotGapPan)
            fsep = sp[0] >= o[1] * gs * 0.9999 or sp[1] * gs <= o[0] * 1.0001
            psep = sp[2] >= o[3] + 0.16 - 1e-9 or sp[3] <= o[2] - 0.16 + 1e-9
            if not fsep and not psep:
                clash = True
        if not clash:
            spots.append(sp)
    return spots


class Item:
    def __init__(self, mix, stem, truth, target, others):
        m = se.read(mix)
        s = se.read(stem)
        n = min(len(m), len(s), *(len(v) for v in truth.values()))
        Zm, Zs = filt_stft(m[:n]), filt_stft(s[:n])
        pm, ps = (np.abs(Zm) ** 2).sum(-1), (np.abs(Zs) ** 2).sum(-1)
        self.S = np.clip(ps / np.maximum(pm, 1e-30), 0, 1)
        self.span = pan3(Zs)
        self.f = np.arange(1025) * SR / 2048
        self.P = {k: (np.abs(filt_stft(v[:n])) ** 2).sum(-1) for k, v in truth.items()}
        self.target, self.others = target, others

    def score(self, box):
        if box is None:
            M = self.S
        else:
            lo, hi, pl, ph = box
            M = band_w(self.f, lo, hi)[None, :] * pan_w(self.span, pl, ph) * self.S
        H2 = (G + (1 - G) * M) ** 2
        t_in, o_in = self.P[self.target].sum(), sum(self.P[k].sum() for k in self.others)
        t_out, o_out = (H2 * self.P[self.target]).sum(), sum((H2 * self.P[k]).sum() for k in self.others)
        return 10 * np.log10(t_out / o_out) - 10 * np.log10(t_in / o_in), 10 * np.log10(t_out / t_in)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--cache", required=True)
    ap.add_argument("--two", required=True)
    ap.add_argument("--work", required=True)
    a = ap.parse_args()
    os.makedirs(a.work, exist_ok=True)
    app = se.App(a.exe, a.cache)
    stems = se.cache_stems(a.cache)
    items = []
    for name in sorted(os.listdir(se.SET)):
        d = os.path.join(se.SET, name)
        items.append((name, False, None, os.path.join(d, "mixture.wav"), {"g": os.path.join(d, "guitar.wav")}, "g"))
    for r in json.load(open(os.path.join(a.two, "two_guitar_recipe.json"))):
        d = os.path.join(a.two, r["id"])
        items.append((r["id"], True, r["apart"], os.path.join(d, "mixture.wav"),
                      {k: os.path.join(d, k + ".wav") for k in ("lead", "rhythm", "rest")}, "lead"))
    data = []
    for name, two, apart, mix, parts_, target in items:
        dump = os.path.join(a.work, "map_%s.json" % "".join(ch if ch.isalnum() else "_" for ch in name))
        if not os.path.exists(dump):
            app.run(["--load", mix, "--loop", "0:25", "--isolate-panel", "open", "--isolate-map-dump", dump])
        mp = json.load(open(dump))
        assert mp["source"] == "guitar stem parts", (name, mp["source"])
        truth = {k: se.read(v) for k, v in parts_.items()}
        if not two:
            m = se.read(mix)
            truth = {"g": truth["g"], "r": m[:len(truth["g"])] - truth["g"][:len(m)]}
        stem = os.path.join(stems[os.path.normcase(os.path.abspath(mix))], "guitar.wav")
        it = Item(mix, stem, truth, target, [k for k in truth if k != target])
        base = it.score(None)
        data.append((name, two, apart, mp, it, base))
        print("loaded", name, "stem only %+.2f / %.2f" % base, flush=True)
    grid = list(itertools.product((3.0, 4.0, 6.0, 9.0), (0.4, 0.5, 0.6, 0.7, 0.8), (0.9, 0.95, 0.98)))
    rows = []
    for sigma, saddle, cover in grid:
        r = {"sigma": sigma, "saddle": saddle, "cover": cover, "items": {}}
        for name, two, apart, mp, it, base in data:
            sp = parts(np.array(mp["energy"]), mp["maxDb"], mp["rows"], mp["cols"], mp["loHz"], mp["hiHz"], sigma, saddle, cover)
            g, k = it.score(sp[0]) if sp else base
            r["items"][name] = {"two": two, "apart": apart, "gain": g, "keep": k, "improve": g - base[0], "n": len(sp), "box": sp[0] if sp else None}
        ap_ = [v for v in r["items"].values() if v["apart"]]
        r["apartPass"] = sum(1 for v in ap_ if v["improve"] >= 6 and v["keep"] >= -6)
        ex = [v for v in r["items"].values() if not v["two"]]
        r["exMinImprove"] = min(v["improve"] for v in ex)
        r["exMeanKeep"] = float(np.mean([v["keep"] for v in ex]))
        r["exParts1"] = sum(1 for v in ex if v["n"] == 1)
        rows.append(r)
        print("sigma %4.1f saddle %.1f cover %.2f: apart pass %d/3 (%s); excerpts: spot 1 improves >= %+.2f, keeps %.2f, one part on %d of 13" % (
            sigma, saddle, cover, r["apartPass"], " ".join("%+.1f/%.1f" % (v["improve"], v["keep"]) for v in ap_), r["exMinImprove"], r["exMeanKeep"], r["exParts1"]), flush=True)
    json.dump({"base": {n: b for n, _, _, _, _, b in data}, "rows": rows}, open(os.path.join(a.work, "stem_parts_study.json"), "w"), indent=1, default=float)


if __name__ == "__main__":
    main()
