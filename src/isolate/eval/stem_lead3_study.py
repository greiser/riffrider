"""Round 10 iteration 3 ("iso-stem"): spot 1 of the stem view nulls a guitar panned to ONE position (dev-only).

The i2 verifier's own two-guitar mixes failed S2 on 2 of 3 "apart" mixes: a rhythm guitar panned to -0.75 (not a hard side)
was not seen by the hard-edge rule, and nulling a hard-right one exactly left the separation's own leak of the band as the
limit (the stem-only state of that mix keeps the rest only 5.6 dB under the lead, about as loud as the rhythm). This study,
with the TRUE parts through a static model of the filter (stem_static.py, extended here with the null at any position and
the share after the null), found:

  1. the position: the stem's power over 50 stereo steps, each bin-frame at its own (unsmoothed) position, weighted by its
     channels' phase agreement ^ 16 (a mono-panned guitar is in phase in both channels; a stereo-wide one is not): a
     guitar panned to -0.75 is a sharp ridge there (3 steps >= 2.5x the 4 either side, >= 6 % of the in-phase power), where the plain histogram hides it
     in the lead's spread; nothing fires on the overlap mixes;
  2. the share AFTER the null (|n . stem|^2 / |n . mix|^2) instead of the plain share was measured and NOT kept: it isolated
     less (V1 +5.63 against +6.28 dB here; in the app +6.56 against +7.19), so the box keeps the plain share squared;
  3. the band: the most stem over the rest after the null (each bin-frame weighted by its plain share squared) among low edges 20 .. 800 Hz and high edges 5 / 8 / 20 kHz, with
     at least -4.5 dB of the post-null stem kept (the true keep ran 1-2 dB under that estimate; -3.5 left two of five panned dev mixes at 150 Hz, short of +6 dB): the separation leaks
     the most band in the lowest notes (on V1 the rest sits 5 dB under the lead below 800 Hz, 11 dB under above).

The rule itself is SoloMap.cpp FindPannedGuitar / FindLeadNull; the app's own numbers (true parts through --isolate-apply)
are in results/stem_eval.md. Nothing in the rule reads a true part.

Usage: evalvenv\\Scripts\\python.exe -I stem_lead3_study.py <private cache with the app's stems> <two-guitar dir> [...]
       (each dir holds <id>/mixture.wav, lead.wav, rhythm.wav, rest.wav, as two_guitar_mixes.py writes them)
"""
import os, sys
import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stem_eval as se          # noqa: E402
import stem_static as st        # noqa: E402
import stem_parts_study as sp   # noqa: E402

Q = 50
G = sp.G
LOS = (20, 150, 200, 250, 300, 400, 500, 630, 800)
HIS = (20000, 8000, 5000)
PW = float(os.environ.get("STUDY_POW", "2"))   # the share's power in the box (IsolateFilter kStemNarrowPow)


def direction(m):
    v = np.array([1 - m, 1 + m], float)
    return v / np.linalg.norm(v)


def score_null(it, M, null_m, center):
    """The filter's steering: out = G X + (1 - G) M d (n . X) / (n . d), d the stereo center's direction (a named null)."""
    r = direction(null_m)
    n = np.array([r[1], -r[0]])
    th = (center + 1) * np.pi / 4
    d = np.array([np.cos(th), np.sin(th)])
    nd = n @ d
    if abs(nd) < 0.2:
        nd = 0.2 * np.sign(nd or 1)
    out = {}
    for k, z in it.Z.items():
        o = (1 - G) * M * (n[0] * z[..., 0] + n[1] * z[..., 1]) / nd
        out[k] = (np.abs(o * d[0] + G * z[..., 0]) ** 2 + np.abs(o * d[1] + G * z[..., 1]) ** 2).sum()
    t = out[it.target]
    o = sum(v for k, v in out.items() if k != it.target)
    t_in = it.P[it.target].sum()
    o_in = sum(v.sum() for k, v in it.P.items() if k != it.target)
    return 10 * np.log10(t / o) - 10 * np.log10(t_in / o_in), 10 * np.log10(t / t_in)


def hists(Zs, f):
    Z = Zs[:, (f >= 40) & (f <= 12900)]
    pan = st.pan_of(Z, 1, 1)
    pw = (np.abs(Z) ** 2).sum(-1)
    L, R = Z[..., 0], Z[..., 1]
    c = np.clip(np.real(L * np.conj(R)) / np.maximum(np.abs(L) * np.abs(R), 1e-30), 0, 1)
    q = np.clip(((pan + 1) / 2 * Q).astype(int), 0, Q - 1)
    hp = np.bincount(q.ravel(), weights=pw.ravel(), minlength=Q)
    hc = np.bincount(q.ravel(), weights=(pw * c ** 16).ravel(), minlength=Q)
    return hp / hp.sum(), hc / hc.sum()


def find_null(hp, hc):
    """FindPannedGuitar (SoloMap.cpp)."""
    eL, aL, eR, aR = hp[:4].sum(), hp[4:8].sum(), hp[-4:].sum(), hp[-8:-4].sum()
    if eL >= 0.03 and eL >= 1.3 * aL and eL >= eR:
        return -1.0, "edge L"
    if eR >= 0.03 and eR >= 1.3 * aR:
        return 1.0, "edge R"
    best = None
    for q in range(1, Q - 1):
        if hc[q] < hc[q - 1] or hc[q] < hc[q + 1]:
            continue
        pos = -1 + (q + 0.5) * 2 / Q
        if abs(pos) < 0.2:
            continue
        core = hc[q - 1:q + 2].sum()
        side = np.concatenate([hc[max(0, q - 5):q - 1], hc[q + 2:q + 6]])
        ratio = (core / 3) / max(side.mean(), 1e-9)
        outside = 1 - hp[max(0, q - 3):q + 4].sum()
        if ratio >= 2.5 and core >= 0.06 and outside >= 0.5 and (best is None or core > best[1]):
            w = hc[q - 1:q + 2]
            best = (-1 + ((np.arange(q - 1, q + 2) + 0.5) @ w / w.sum()) * 2 / Q, core, ratio)
    return (best[0], "ridge %+.2f (%.0f%% of the in-phase power, %.1fx its sides)" % (best[0], 100 * best[1], best[2])) if best else (None, "none")


def main():
    stems = st.stems_in(sys.argv[1])
    for md in sys.argv[2:]:
        for rid in sorted(x for x in os.listdir(md) if os.path.isdir(os.path.join(md, x))):
            d = os.path.join(md, rid)
            mix = os.path.join(d, "mixture.wav")
            try:
                stem = st.stem_for(stems, mix)
            except SystemExit:
                continue
            truth = {k: se.read(os.path.join(d, k + ".wav")) for k in ("lead", "rhythm", "rest")}
            it = st.Item(mix, stem, truth, "lead")
            Zm = sum(it.Z.values())
            Zs = sp.filt_stft(se.read(stem)[:len(truth["lead"])])[:Zm.shape[0]]
            base = it.score(it.S)
            at, why = find_null(*hists(Zs, it.f))
            if at is None:
                print("%-22s no panned guitar found" % rid, flush=True)
                continue
            r = direction(at)
            n = np.array([r[1], -r[0]])
            ps = np.abs(n[0] * Zs[..., 0] + n[1] * Zs[..., 1]) ** 2
            pm = np.abs(n[0] * Zm[..., 0] + n[1] * Zm[..., 1]) ** 2
            Sn = np.clip(ps / np.maximum(pm, 1e-30), 0, 1)
            wl, wh = (at + 0.12, 1.0) if at < 0 else (-1.0, at - 0.12)
            W = st.pan_w(it.pan3, wl, wh)
            Se = Sn if os.environ.get("STUDY_EST") == "post" else it.S[:Sn.shape[0]]   # the share the estimate weighs with
            gs, rs, tot = (Se ** 2 * ps).sum(0), (Se ** 2 * np.maximum(pm - ps, 0)).sum(0), ps.sum()
            rows, pick = [], None
            for lo in LOS:
                for hi in HIS:
                    w = sp.band_w(it.f, lo, hi)
                    ek, er = 10 * np.log10((w * gs).sum() / tot), 10 * np.log10((w * gs).sum() / (w * rs).sum())
                    plain = score_null(it, w[None, :] * it.S ** 2 * W, at, 0.0)
                    post = score_null(it, w[None, :] * Sn ** PW * W, at, 0.0)
                    rows.append((lo, hi, ek, er, plain, post))
                    if ek >= -4.5 and (pick is None or er > pick[3]):
                        pick = rows[-1]
            print("%-22s %s; stem only %+.2f dB keeping %.2f" % (rid, why, base[0], base[1]), flush=True)
            for lo, hi, ek, er, plain, post in rows:
                if hi == 5000:
                    print("    %4d-%5d Hz  estimate: keeps %5.1f dB, %4.1f dB over the rest | true: plain share %+5.2f / %5.2f,"
                          " share after the null %+5.2f / %5.2f%s" % (lo, hi, ek, er, plain[0] - base[0], plain[1], post[0] - base[0], post[1],
                                                                     "  <- the rule" if pick and (lo, hi) == pick[:2] else ""))
            if pick and pick[1] != 5000:
                print("    the rule: %d-%d Hz, true %+5.2f / %5.2f" % (pick[0], pick[1], pick[5][0] - base[0], pick[5][1]))


if __name__ == "__main__":
    main()
