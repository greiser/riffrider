"""Per-stem A/B table: RiffMaster's native separator (A) vs the bar (B) = the single best reference model
per stem in bar/stems/leaderboard.json, scored identically by bar/stems/score.py on the same tracks.
Dev / evaluation tooling only (never shipped).

    python compare.py <our results dir> [--out table.md]

<our results dir> holds <set>/scores.json (score.py output) and <set>/runtime.json (--stems-batch output)
for set in guitar, musdb20.
"""
import argparse, json, pathlib

BAR = pathlib.Path(r"C:\dev\deps\riffmaster\bar\stems")
NAMES = {
    "bs_roformer_sw": "BS-RoFormer SW", "bs_roformer_viperx1297": "BS-RoFormer viperx 1297",
    "melroformer_kim_vocals": "Mel-RoFormer Kim", "scnet_xl_ihf": "SCNet XL IHF", "htdemucs_ft": "HT Demucs FT",
    "htdemucs_6s": "HT Demucs 6s", "becruily_guitar": "Mel-RoFormer guitar (becruily)",
}
ORDER = {"guitar": ["guitar", "vocals", "drums", "bass", "other", "other+guitar"],
         "musdb20": ["vocals", "drums", "bass", "other"]}


def key_for(summary, stem):
    """summary key for a stem ('other' on MUSDB is 'other [other+guitar+piano]' etc.)."""
    if stem == "other+guitar":
        for k in summary:
            if summary[k]["ref_composition"] in ("other+guitar",) and (k == "other+guitar" or k.startswith("other [")):
                return k
        return None
    if stem in summary:
        return stem
    for k in summary:
        if summary[k]["stem"] == stem:
            return k
    return None


def per_track(scores_path, key):
    d = json.loads(pathlib.Path(scores_path).read_text())
    out = {}
    for t, r in d["tracks"].items():
        row = r["stems"].get(key) or (r["stems"].get("other+guitar") if key and key.startswith("other [") else None)
        if row and row.get("sdr") is not None:
            out[t] = row["sdr"]
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("ours")
    ap.add_argument("--label", default="RiffMaster native")
    ap.add_argument("--out")
    a = ap.parse_args()
    lb = json.loads((BAR / "leaderboard.json").read_text())
    ours_dir = pathlib.Path(a.ours)
    lines = []
    for setname in ("guitar", "musdb20"):
        sp = ours_dir / setname / "scores.json"
        if not sp.exists():
            continue
        ours = json.loads(sp.read_text())["summary"]
        rt = json.loads((ours_dir / setname / "runtime.json").read_text())
        lines += [f"### {'Guitar set (13 x 25 s)' if setname == 'guitar' else 'MUSDB18 test, 20 x 7 s'}", "",
                  f"A = {a.label}; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).", "",
                  "| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |",
                  "|---|---|---|---|---|---|---|---|---|---|---|---|"]
        used = []
        for stem in ORDER[setname]:
            best, bkey = None, None
            for model, summ in lb[setname].items():
                k = key_for(summ, stem)
                if k is None or summ[k]["sdr_median"] is None:
                    continue
                # 4-stem models' "other" is other+guitar on the guitar set: only comparable in the other+guitar row
                if setname == "guitar" and stem == "other" and summ[k]["ref_composition"] != "other":
                    continue
                if best is None or summ[k]["sdr_median"] > lb[setname][best][bkey]["sdr_median"]:
                    best, bkey = model, k
            ok = key_for(ours, stem)
            if best is None or ok is None:
                continue
            if best not in used: used.append(best)
            A, B = ours[ok], lb[setname][best][bkey]
            ta = per_track(sp, ok)
            tb = per_track(BAR / best / setname / "scores.json", bkey)
            common = [t for t in ta if t in tb]
            wins = sum(1 for t in common if ta[t] > tb[t])
            f = lambda v: "n/a" if v is None else f"{v:.2f}"
            a_s, b_s = f(A['sdr_median']), f(B['sdr_median'])
            if A['sdr_median'] > B['sdr_median']: a_s = f"**{a_s}**"
            elif B['sdr_median'] > A['sdr_median']: b_s = f"**{b_s}**"
            lines.append(f"| **{stem}** | {a_s} | {b_s} | {NAMES.get(best, best)} | "
                         f"{A['sdr_median'] - B['sdr_median']:+.2f} | {wins}/{len(common)} | {f(A['usdr_mean'])} | {f(B['usdr_mean'])} | "
                         f"{f(A.get('bleed_db_median'))} | {f(B.get('bleed_db_median'))} | {f(A.get('recall_db_median'))} | "
                         f"{f(B.get('recall_db_median'))} |")
        lines += ["", "Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):", "",
                  "| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |", "|---|---|---|---|---|---|",
                  f"| A {a.label} (all six stems) | {rt['devices']}, {'max quality' if rt.get('quality', 1) >= 2 else 'standard'} | "
                  f"{rt['wall_s']:.0f} | {rt['audio_s']:.0f} | **{rt['wall_s_per_audio_minute']:.0f}** | {rt['x_realtime']:.2f} |"]
        tot = 0.0
        for model in used:
            f = BAR / model / setname / "runtime.json"
            if not f.exists():
                continue
            v = json.loads(f.read_text())
            tot += 60 * v["wall_s"] / v["audio_s"]
            lines.append(f"| B {NAMES.get(model, model)} | {v['device']}, torch, {v.get('threads', '?')} threads | {v['wall_s']:.0f} | "
                         f"{v['audio_s']:.0f} | **{60 * v['wall_s'] / v['audio_s']:.0f}** | {v['x_realtime']:.2f} |")
        if len(used) > 1:
            lines.append(f"| B all of the above (to get every B stem) | | | | **{tot:.0f}** | |")
        lines.append("")
    md = "\n".join(lines)
    print(md)
    if a.out:
        pathlib.Path(a.out).write_text(md, encoding="utf-8")


if __name__ == "__main__":
    main()
