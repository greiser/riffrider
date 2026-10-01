"""Stems A/B evaluation on MUSDB18 (7 s previews). Owned by: stems piece.

A = OUR app pipeline, headless:   riffmaster.exe --load <track> --tab stems --stems-separate
                                   --stems-wait --stems-export <dir> --screenshot <png>
B = the raw Demucs CLI:           python -m demucs -n htdemucs_ft -o <dir> <tracks...>   (all defaults)
Both scored identically with museval (BSSEval v4, 1 s windows, SiSEC18 aggregation:
median over frames per track, then median over tracks), plus:
  * A-vs-B agreement per stem (SDR of A against B as reference): shows the two pipelines
    produce the same separation (differences = int16 quantisation / rescale in B).
  * fidelity checks on A: stem length == mixture length (no truncation), float32 (no
    int16 quantisation), peak values (no clipping), sample rate 44100 (no resampling).
  * cache check: re-opening a separated song must not re-separate (log says cache hit).

Usage (from the worktree root, shared venv):
  C:\\dev\\deps\\riffmaster\\venv\\Scripts\\python.exe src\\stems\\eval\\eval_musdb.py ^
      --exe build\\riffmaster.exe --out C:\\path\\to\\eval_out [--limit 50] [--shifts 1]
Outputs <out>/results.json and <out>/results.md.
"""
import argparse, glob, json, os, re, shutil, subprocess, sys, time

DEPS = os.environ.get("RIFFMASTER_DEPS", r"C:\dev\deps\riffmaster")
os.environ.setdefault("TORCH_HOME", os.path.join(DEPS, "models", "torch"))
os.environ.setdefault("HF_HOME", os.path.join(DEPS, "models", "hf"))
os.environ.setdefault("HF_HUB_OFFLINE", "1")
STEMS = ["drums", "bass", "other", "vocals"]
PUBLISHED = {"drums": 10.08, "bass": 10.39, "other": 6.32, "vocals": 9.20, "all": 9.00}


def log(*a):
    print(*a, flush=True)


def run_app(exe, track_path, out_dir, cache, shifts, extra=()):
    os.makedirs(out_dir, exist_ok=True)
    env = dict(os.environ, RIFFMASTER_CACHE=cache, RIFFMASTER_DEPS=DEPS)
    cmd = [exe, "--no-audio", "--load", track_path, "--window", "1280x720", "--tab", "stems",
           "--stems-separate", "--stems-wait", "--stems-shifts", str(shifts),
           "--stems-export", out_dir, "--screenshot", os.path.join(out_dir, "app.png"),
           "--screenshot-delay", "150", *extra]
    t = time.time()
    p = subprocess.run(cmd, env=env, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return p.returncode, time.time() - t, p.stdout + p.stderr


def load_est(d, np, sf):
    est = {}
    for s in STEMS:
        f = os.path.join(d, s + ".wav")
        if not os.path.exists(f):
            return None, None
        a, sr = sf.read(f, dtype="float32", always_2d=True)
        est[s] = a
        info = sf.info(f)
    return est, info


def sdr_simple(ref, est, np):
    return float(10 * np.log10((np.sum(ref ** 2) + 1e-9) / (np.sum((ref - est) ** 2) + 1e-9)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--exe", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--limit", type=int, default=50)
    ap.add_argument("--shifts", type=int, default=1, help="A side --stems-shifts (1 = same as demucs CLI)")
    ap.add_argument("--skip-a", action="store_true")
    ap.add_argument("--skip-b", action="store_true")
    ap.add_argument("--b-from", default="", help="reuse B stems from an earlier --out directory")
    ap.add_argument("--identity", type=int, default=0,
                    help="N tracks: app --stems-shifts 0 vs demucs --shifts 0 --float32 (deterministic, must match)")
    a = ap.parse_args()

    import numpy as np, soundfile as sf, musdb, museval
    exe = os.path.abspath(a.exe)
    out = os.path.abspath(a.out)
    os.makedirs(out, exist_ok=True)
    db = musdb.DB(root=os.path.join(DEPS, "media", "musdb18_7s"), subsets="test")
    tracks = db.tracks[: a.limit]
    log(f"{len(tracks)} MUSDB18-7s test tracks -> {out}")
    a_dir, b_dir = os.path.join(out, "A_app"), os.path.join(out, "B_demucs_cli")
    timings = {"A": {}, "B": None}
    if a.b_from:
        b_dir = os.path.join(os.path.abspath(a.b_from), "B_demucs_cli")
        a.skip_b = True

    identity = None
    if a.identity:
        # Deterministic pipeline-identity check: no random shift on either side, float32 on both.
        idir = os.path.join(out, "identity")
        cache = os.path.join(idir, "cache")
        sel = tracks[: a.identity]
        for t in sel:
            if not os.path.exists(os.path.join(idir, "A", t.name, "vocals.wav")):
                run_app(exe, t.path, os.path.join(idir, "A", t.name), cache, 0)
                shutil.rmtree(cache, ignore_errors=True)
        subprocess.run([sys.executable, "-m", "demucs", "-n", "htdemucs_ft", "--shifts", "0", "--float32", "-o",
                        os.path.join(idir, "B")] + [t.path for t in sel], capture_output=True)
        identity = []
        for t in sel:
            A, _ = load_est(os.path.join(idir, "A", t.name), np, sf)
            B, _ = load_est(os.path.join(idir, "B", "htdemucs_ft", t.name + ".stem"), np, sf)
            if A is None or B is None:
                identity.append({"track": t.name, "error": "missing output"}); continue
            identity.append({"track": t.name, **{s: {
                "max_abs_diff": float(np.abs(A[s] - B[s]).max()) if A[s].shape == B[s].shape else None,
                "sdr_A_vs_B": sdr_simple(B[s], A[s], np) if A[s].shape == B[s].shape else None,
                "same_length": A[s].shape == B[s].shape} for s in STEMS}})
            log("identity", t.name, {s: identity[-1][s]["max_abs_diff"] for s in STEMS})

    # ---------------- A: our app, one headless process per song (fresh cache) ----------------
    if not a.skip_a:
        cache = os.path.join(out, "cache_a")
        for i, t in enumerate(tracks):
            d = os.path.join(a_dir, t.name)
            if os.path.exists(os.path.join(d, "vocals.wav")):
                continue
            code, dt, text = run_app(exe, t.path, d, cache, a.shifts)
            timings["A"][t.name] = round(dt, 1)
            with open(os.path.join(d, "app.log"), "w", encoding="utf-8") as f:
                f.write(text)
            log(f"A [{i + 1}/{len(tracks)}] {t.name}: exit {code}, {dt:.1f} s")
            if code != 0:
                log(text[-2000:])
            shutil.rmtree(cache, ignore_errors=True)   # keep disk use flat; stems were exported
        # cache check: separate once more (kept cache), then reopen -> must be a cache hit
        t = tracks[0]
        cache = os.path.join(out, "cache_check")
        shutil.rmtree(cache, ignore_errors=True)
        run_app(exe, t.path, os.path.join(out, "cache_check_1"), cache, a.shifts)
        code, dt, text = run_app(exe, t.path, os.path.join(out, "cache_check_2"), cache, a.shifts)
        hit = "cache hit" in text and "started separation" not in text
        timings["cache_reopen"] = {"track": t.name, "seconds": round(dt, 2), "cache_hit": hit, "exit": code}
        log(f"cache re-open: {dt:.2f} s, cache hit: {hit}")
        shutil.rmtree(cache, ignore_errors=True)

    # ---------------- B: the raw demucs CLI, defaults, one process for all tracks ----------------
    if not a.skip_b:
        py = sys.executable
        todo = [t for t in tracks if not os.path.exists(os.path.join(b_dir, "htdemucs_ft", t.name + ".stem", "vocals.wav"))]
        if todo:
            t0 = time.time()
            p = subprocess.run([py, "-m", "demucs", "-n", "htdemucs_ft", "-o", b_dir] + [t.path for t in todo],
                               capture_output=True, text=True, encoding="utf-8", errors="replace")
            timings["B"] = {"seconds_total": round(time.time() - t0, 1), "tracks": len(todo), "exit": p.returncode}
            log(f"B: demucs CLI {len(todo)} tracks in {time.time() - t0:.1f} s, exit {p.returncode}")
            if p.returncode != 0:
                log(p.stderr[-3000:])

    # ---------------- scoring ----------------
    per_track = []
    fidelity = {"A_len_ok": 0, "A_len_bad": [], "A_float32": 0, "A_rate44100": 0, "A_peak_max": 0.0,
                "A_samples_over_1": 0, "B_int16": 0, "B_rescaled_tracks": 0}
    for i, t in enumerate(tracks):
        row = {"track": t.name}
        ref_len = t.audio.shape[0]
        A, ainfo = load_est(os.path.join(a_dir, t.name), np, sf)
        B, binfo = load_est(os.path.join(b_dir, "htdemucs_ft", t.name + ".stem"), np, sf)
        for side, est, info in (("A", A, ainfo), ("B", B, binfo)):
            if est is None:
                continue
            if side == "A":
                if all(v.shape[0] == ref_len for v in est.values()):
                    fidelity["A_len_ok"] += 1
                else:
                    fidelity["A_len_bad"].append(t.name)
                fidelity["A_float32"] += info.subtype == "FLOAT"
                fidelity["A_rate44100"] += info.samplerate == 44100
                pk = max(float(np.abs(v).max()) for v in est.values())
                fidelity["A_peak_max"] = max(fidelity["A_peak_max"], pk)
                fidelity["A_samples_over_1"] += int(sum((np.abs(v) > 1.0).sum() for v in est.values()))
            else:
                fidelity["B_int16"] += info.subtype == "PCM_16"
                # demucs' "rescale" clip mode divides a whole stem by its peak when it would clip
                if A is not None:
                    for s in STEMS:
                        if float(np.abs(A[s]).max()) > 0.99:
                            fidelity["B_rescaled_tracks"] += 1
                            break
            n = ref_len
            fixed = {s: (v[:n] if v.shape[0] >= n else np.pad(v, ((0, n - v.shape[0]), (0, 0)))) for s, v in est.items()}
            store = museval.eval_mus_track(t, fixed)
            df = store.df
            for s in STEMS:
                vals = df[(df.target == s) & (df.metric == "SDR")]["score"].to_numpy(dtype=float)
                row[f"{side}_{s}"] = float(np.nanmedian(vals)) if np.isfinite(vals).any() else float("nan")
        if A is not None and B is not None:
            for s in STEMS:
                row[f"AvsB_{s}"] = sdr_simple(B[s][:ref_len], A[s][:ref_len], np)
        per_track.append(row)
        log(f"scored [{i + 1}/{len(tracks)}] {t.name}: " +
            " ".join(f"{k}={v:.2f}" for k, v in row.items() if k != "track" and not k.startswith("AvsB")))

    def agg(side, fn):
        res = {}
        for s in STEMS:
            v = np.array([r.get(f"{side}_{s}", np.nan) for r in per_track], dtype=float)
            v = v[np.isfinite(v)]
            res[s] = float(fn(v)) if v.size else float("nan")
        res["all"] = float(np.mean([res[s] for s in STEMS]))
        return res

    summary = {
        "tracks": len(tracks),
        "A_median": agg("A", np.median), "B_median": agg("B", np.median),
        "A_mean": agg("A", np.mean), "B_mean": agg("B", np.mean),
        "AvsB_median": {s: float(np.median([r[f"AvsB_{s}"] for r in per_track if f"AvsB_{s}" in r] or [np.nan]))
                        for s in STEMS},
        "published_musdb18hq_full": PUBLISHED,
        "fidelity": fidelity, "timings": timings, "a_shifts": a.shifts, "identity": identity,
    }
    with open(os.path.join(out, "results.json"), "w") as f:
        json.dump({"summary": summary, "per_track": per_track}, f, indent=2)

    L = ["# Stems A/B: RiffMaster app pipeline vs raw `demucs -n htdemucs_ft`", "",
         f"MUSDB18 7-second previews, test set, {len(tracks)} tracks. museval BSSEval v4 SDR (dB), 1 s windows, "
         "SiSEC18 aggregation (median over windows per track, then median over tracks). Mean over tracks shown too.",
         f"A side: `riffmaster.exe --load <track> --tab stems --stems-separate --stems-wait --stems-shifts {a.shifts} "
         "--stems-export <dir>` (one headless app run per song, fresh cache). B side: `python -m demucs -n htdemucs_ft` "
         "at defaults (shifts 1, overlap 0.25, int16 WAV, clip-mode rescale).", "",
         "| Stem | A: our app (median) | B: raw demucs CLI (median) | A - B | A mean | B mean | A vs B agreement SDR | Published (full MUSDB18-HQ) |",
         "|---|---|---|---|---|---|---|---|"]
    for s in STEMS + ["all"]:
        am, bm = summary["A_median"][s], summary["B_median"][s]
        agree = summary["AvsB_median"].get(s, float("nan"))
        L.append(f"| {s} | {am:.2f} | {bm:.2f} | {am - bm:+.2f} | {summary['A_mean'][s]:.2f} | "
                 f"{summary['B_mean'][s]:.2f} | {'' if s == 'all' else f'{agree:.1f}'} | {PUBLISHED[s]:.2f} |")
    L += ["", "Published numbers are for full-length MUSDB18-HQ tracks (Rouard et al. 2023, Table 1); the 7 s previews "
          "are harder (little context, MP4/AAC-coded references), so compare A to B, not to the published row.", "",
          "## Fidelity checks (A side)",
          f"- stem length == mixture length (no truncation): {fidelity['A_len_ok']}/{len(tracks)} tracks"
          + (f"; mismatched: {fidelity['A_len_bad']}" if fidelity['A_len_bad'] else ""),
          f"- float32 WAV output (no int16 quantisation): {fidelity['A_float32']}/{len(tracks)}; "
          f"B side int16: {fidelity['B_int16']}/{len(tracks)}",
          f"- 44.1 kHz output, input never resampled (MUSDB is 44.1 kHz): {fidelity['A_rate44100']}/{len(tracks)}",
          f"- max |sample| over all A stems: {fidelity['A_peak_max']:.3f}; samples beyond +-1.0 kept un-clipped: "
          f"{fidelity['A_samples_over_1']} (B would rescale those stems)",
          f"- cache: {json.dumps(timings.get('cache_reopen'))}",
          "", "## Pipeline identity (deterministic: no random shift on either side, float32 on both)",
          "App `--stems-shifts 0` vs `demucs -n htdemucs_ft --shifts 0 --float32`, same tracks. "
          "With the random shift removed, any loss in our decode / normalise / write path would show up here.", ""]
    if identity:
        L += ["| Track | " + " | ".join(f"{s} max abs diff" for s in STEMS) + " |", "|---|" + "---|" * 4]
        for r in identity:
            if "error" in r: L.append(f"| {r['track']} | {r['error']} |||| "); continue
            L.append(f"| {r['track']} | " + " | ".join(f"{r[s]['max_abs_diff']:.2e}" if r[s]['max_abs_diff'] is not None
                                                       else "length differs" for s in STEMS) + " |")
    else:
        L += ["(not run; pass --identity N)"]
    L += ["", "## Timing", f"- A per-song wall time (app start + decode + separation + load + export): "
          + (f"median {np.median(list(timings['A'].values())):.1f} s" if timings['A'] else "n/a (reused)"),
          f"- B: {json.dumps(timings['B'])}", "", "## Per track (median SDR over 1 s windows)", "",
          "| Track | " + " | ".join(f"A {s}" for s in STEMS) + " | " + " | ".join(f"B {s}" for s in STEMS) + " |",
          "|---|" + "---|" * 8]
    for r in per_track:
        L.append(f"| {r['track']} | " + " | ".join(f"{r.get('A_' + s, float('nan')):.2f}" for s in STEMS) + " | "
                 + " | ".join(f"{r.get('B_' + s, float('nan')):.2f}" for s in STEMS) + " |")
    with open(os.path.join(out, "results.md"), "w", encoding="utf-8") as f:
        f.write("\n".join(L) + "\n")
    log("\n".join(L[:14]))


if __name__ == "__main__":
    main()
