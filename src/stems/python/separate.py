"""RiffMaster stem separation helper (Demucs, CPU). Owned by: stems piece.

Usage:
  python separate.py --input song.mp3 --out <final dir> [--model htdemucs_ft]
                     [--shifts 1] [--overlap 0.25] [--jobs N] [--hash <sha256>]

Fidelity contract (must never be worse than the raw `demucs -n <model>` CLI):
  * Decoding: ffmpeg -> float32 at the file's *native* rate and channel count
    (no int16 step, first audio stream only). Rate/channel conversion, when it
    is needed at all, uses demucs' own `convert_audio` (julius sinc resampler),
    exactly like the demucs CLI. A 44.1 kHz stereo input is never resampled.
  * Separation: the same normalisation and `apply_model` arguments as
    demucs.api.Separator (shifts=1, overlap=0.25, split=True, model segment).
  * Output: <stem>.wav + mix.wav (the exact separated input), float32 WAV, full length (asserted == input length), no clipping,
    no rescaling (the demucs CLI defaults to int16 with a whole-stem rescale).

Stems are written to a temporary sibling directory and atomically renamed to
--out only after every file and stems.json are complete, so a killed/cancelled
run never leaves a half-written cache entry.

Protocol on stdout (one line each, flushed):
  STAGE <text>        human readable stage
  INFO <key> <value>  facts for the app (sources, frames, ...)
  PROGRESS <0..1>     overall progress
  DONE                success (the final directory exists)
  ERROR <msg>         failure (exit code != 0)
"""
import argparse, json, math, os, random, shutil, subprocess, sys, time

VERSION = 2


def say(*parts):
    print(" ".join(str(p) for p in parts), flush=True)


def lower_priority():
    """Keep the app's UI and audio thread responsive while we use every core."""
    try:
        if os.name == "nt":
            import ctypes
            BELOW_NORMAL_PRIORITY_CLASS = 0x00004000
            k = ctypes.windll.kernel32
            k.SetPriorityClass(k.GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS)
        else:
            os.nice(5)
    except Exception:
        pass


def probe(path):
    """(sample_rate, channels) of the first audio stream."""
    r = subprocess.run(["ffprobe", "-v", "error", "-select_streams", "a:0", "-show_entries",
                        "stream=sample_rate,channels", "-of", "json", path], capture_output=True)
    if r.returncode != 0:
        raise RuntimeError("ffprobe: " + r.stderr.decode(errors="replace").strip())
    s = json.loads(r.stdout.decode()).get("streams") or []
    if not s:
        raise RuntimeError("no audio stream in file")
    return int(s[0]["sample_rate"]), int(s[0]["channels"])


def decode(path, np):
    sr, ch = probe(path)
    r = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-i", path,
                        "-map", "0:a:0", "-vn", "-f", "f32le", "-acodec", "pcm_f32le", "-"],
                       capture_output=True)
    if r.returncode != 0:
        raise RuntimeError("ffmpeg: " + r.stderr.decode(errors="replace").strip())
    data = np.frombuffer(r.stdout, dtype=np.float32)
    if data.size == 0 or data.size % ch:
        raise RuntimeError("ffmpeg produced no audio")
    return data.reshape(-1, ch).T.copy(), sr


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", required=True)
    ap.add_argument("--out", required=True, help="final stems directory (created atomically)")
    ap.add_argument("--model", default="htdemucs_ft")
    ap.add_argument("--shifts", type=int, default=1, help="demucs CLI default is 1")
    ap.add_argument("--overlap", type=float, default=0.25)
    ap.add_argument("--jobs", type=int, default=0, help="torch threads (0 = torch default)")
    ap.add_argument("--hash", default="", help="content hash of --input (recorded in stems.json)")
    ap.add_argument("--seed", type=int, default=0, help="seed for the random shifts (reproducible cache)")
    ap.add_argument("--no-nice", action="store_true")
    a = ap.parse_args()

    deps = os.environ.get("RIFFMASTER_DEPS", r"C:\dev\deps\riffmaster")
    os.environ.setdefault("TORCH_HOME", os.path.join(deps, "models", "torch"))
    os.environ.setdefault("HF_HOME", os.path.join(deps, "models", "hf"))
    os.environ.setdefault("HF_HUB_OFFLINE", "1")   # never touch the network when the model is cached
    if not a.no_nice:
        lower_priority()

    t_start = time.time()
    say("STAGE Starting PyTorch")
    say("PROGRESS 0.005")
    import numpy as np
    import soundfile as sf
    import torch
    from demucs.apply import apply_model, BagOfModels
    from demucs.audio import convert_audio
    from demucs.pretrained import get_model
    if a.jobs > 0:
        torch.set_num_threads(a.jobs)
    random.seed(a.seed)
    torch.manual_seed(a.seed)

    say("STAGE Decoding audio")
    raw, in_sr = decode(a.input, np)
    say("PROGRESS 0.02")

    say("STAGE Loading model " + a.model)
    try:
        model = get_model(a.model)
    except Exception:
        if os.environ.get("HF_HUB_OFFLINE") == "1":   # first use of this model: allow the download
            os.environ["HF_HUB_OFFLINE"] = "0"
            model = get_model(a.model)
        else:
            raise
    model.eval()
    sources = list(model.sources)
    msr, mch = model.samplerate, model.audio_channels
    wav = torch.from_numpy(raw)
    resampled = in_sr != msr or wav.shape[0] != mch
    if resampled:  # identical to demucs.api.Separator._load_audio
        wav = convert_audio(wav, in_sr, msr, mch)
    frames = wav.shape[1]
    say("INFO sources", ",".join(sources))
    say("INFO frames", frames)
    say("INFO input_rate", in_sr)
    say("PROGRESS 0.04")

    # ---- progress accounting from apply_model's per-chunk callback ----------------
    subs = model.models if isinstance(model, BagOfModels) else [model]
    max_shift = int(0.5 * msr) if a.shifts else 0
    total = 0
    for m in subs:
        seg_len = int(msr * float(m.segment))
        stride = max(1, int((1 - a.overlap) * seg_len))
        total += max(1, a.shifts) * math.ceil((frames + max_shift) / stride)
    state = {"done": 0, "last": 0.0, "model": 0}
    SEP_A, SEP_B = 0.05, 0.95

    def callback(d):
        if d.get("state") != "end":
            return
        state["done"] += 1
        i = int(d.get("model_idx_in_bag", 0))
        if len(subs) > 1 and i != state["model"]:
            state["model"] = i
            say(f"STAGE Separating (model {i + 1} of {len(subs)})")
        p = SEP_A + (SEP_B - SEP_A) * min(1.0, state["done"] / total)
        if p - state["last"] >= 0.002:
            state["last"] = p
            say(f"PROGRESS {p:.4f}")

    say("STAGE Separating" + (f" (model 1 of {len(subs)})" if len(subs) > 1 else ""))
    ref = wav.mean(0)
    mean, std = ref.mean(), ref.std() + 1e-8
    t_sep = time.time()
    with torch.no_grad():
        est = apply_model(model, ((wav - mean) / std)[None], shifts=a.shifts, split=True,
                          overlap=a.overlap, progress=False, device="cpu", num_workers=0,
                          segment=None, callback=callback)[0]
    est = est * std + mean
    sep_seconds = time.time() - t_sep
    if est.shape[-1] != frames:
        raise RuntimeError(f"length mismatch: stems {est.shape[-1]} vs input {frames}")
    if not torch.isfinite(est).all():
        raise RuntimeError("separation produced non-finite samples")

    say("STAGE Writing stems")
    say("PROGRESS 0.96")
    final = os.path.abspath(a.out)
    parent = os.path.dirname(final)
    os.makedirs(parent, exist_ok=True)
    tmp = os.path.join(parent, f".tmp-{os.path.basename(final)}-{os.getpid()}")
    shutil.rmtree(tmp, ignore_errors=True)
    os.makedirs(tmp)
    # The exact mix that was separated (after any rate/channel conversion). The app's
    # mixer plays  mix + sum((gain_i - 1) * stem_i),  so a flat mix is bit-exact and
    # "minus vocals" keeps what demucs assigned to no stem.
    sf.write(os.path.join(tmp, "mix.wav"), wav.numpy().T, msr, subtype="FLOAT")
    peaks = {}
    total_est = torch.zeros_like(wav)
    for i, name in enumerate(sources):
        s = est[i]
        total_est += s
        peaks[name] = round(float(s.abs().max()), 6)
        sf.write(os.path.join(tmp, name + ".wav"), s.numpy().T, msr, subtype="FLOAT")
    # Sanity: how well the stems add back up to the mix (demucs is not exactly additive).
    err = float(((wav - total_est) ** 2).sum()) + 1e-12
    recon_db = 10 * math.log10((float((wav ** 2).sum()) + 1e-12) / err)
    manifest = {
        "version": VERSION,
        "model": a.model,
        "sources": sources,
        "sample_rate": msr,
        "frames": int(frames),
        "input": os.path.abspath(a.input),
        "input_hash": a.hash,
        "input_rate": in_sr,
        "resampled": bool(resampled),
        "shifts": a.shifts,
        "overlap": a.overlap,
        "seed": a.seed,
        "format": "wav float32",
        "mix": "mix.wav",
        "peaks": peaks,
        "reconstruction_db": round(recon_db, 2),
        "separation_seconds": round(sep_seconds, 1),
        "seconds": round(time.time() - t_start, 1),
        "threads": torch.get_num_threads(),
        "created": time.strftime("%Y-%m-%dT%H:%M:%S"),
    }
    with open(os.path.join(tmp, "stems.json"), "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
    if os.path.isdir(final):
        shutil.rmtree(final)
    os.replace(tmp, final)
    say("INFO seconds", manifest["seconds"])
    say("PROGRESS 1.0")
    say("DONE")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except KeyboardInterrupt:
        say("ERROR cancelled")
        sys.exit(130)
    except Exception as e:  # report to the app instead of a bare traceback
        say(f"ERROR {type(e).__name__}: {e}")
        sys.exit(1)
