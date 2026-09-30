"""RiffMaster stem separation helper (Demucs, CPU). Owned by: stems piece.

Usage:
  python separate.py --input song.mp3 --out <dir> [--model htdemucs_ft] [--shifts 0] [--jobs N]

Writes <dir>/{drums,bass,other,vocals}.wav (float32, 44.1 kHz stereo) and
<dir>/stems.json. Progress lines on stdout: "PROGRESS <0..1>", final "DONE" or
"ERROR <msg>". Audio is decoded with ffmpeg (on PATH) to avoid torchaudio I/O,
which newer torchaudio versions moved to torchcodec.
"""
import argparse, json, os, subprocess, sys, time

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--input", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--model", default="htdemucs_ft")
    ap.add_argument("--shifts", type=int, default=0)
    ap.add_argument("--overlap", type=float, default=0.25)
    ap.add_argument("--jobs", type=int, default=0, help="torch threads (0 = all cores)")
    a = ap.parse_args()

    deps = os.environ.get("RIFFMASTER_DEPS", r"C:\dev\deps\riffmaster")
    os.environ.setdefault("TORCH_HOME", os.path.join(deps, "models", "torch"))
    os.environ.setdefault("HF_HOME", os.path.join(deps, "models", "hf"))

    import numpy as np, soundfile as sf, torch
    from demucs.pretrained import get_model
    from demucs.apply import apply_model
    torch.set_num_threads(a.jobs or os.cpu_count() or 4)

    sr = 44100
    raw = subprocess.run(["ffmpeg", "-hide_banner", "-loglevel", "error", "-nostdin", "-i", a.input,
                          "-vn", "-ac", "2", "-ar", str(sr), "-f", "f32le", "-"], capture_output=True)
    if raw.returncode != 0:
        print("ERROR ffmpeg: " + raw.stderr.decode(errors="replace").strip(), flush=True); return 2
    mix = torch.from_numpy(np.frombuffer(raw.stdout, dtype=np.float32).reshape(-1, 2).T.copy())

    t0 = time.time()
    model = get_model(a.model); model.eval()
    ref = mix.mean(0); mean, std = ref.mean(), ref.std() + 1e-8
    print("PROGRESS 0.0", flush=True)
    with torch.no_grad():
        est = apply_model(model, ((mix - mean) / std)[None], device="cpu", shifts=a.shifts,
                          split=True, overlap=a.overlap, progress=False)[0] * std + mean
    os.makedirs(a.out, exist_ok=True)
    for i, name in enumerate(model.sources):
        sf.write(os.path.join(a.out, name + ".wav"), est[i].numpy().T, sr, subtype="FLOAT")
    with open(os.path.join(a.out, "stems.json"), "w") as f:
        json.dump({"model": a.model, "sources": list(model.sources), "sample_rate": sr,
                   "input": os.path.abspath(a.input), "seconds": round(time.time() - t0, 1)}, f, indent=2)
    print("PROGRESS 1.0", flush=True)
    print("DONE", flush=True)
    return 0

if __name__ == "__main__":
    try:
        sys.exit(main())
    except Exception as e:  # report to the app instead of a bare traceback
        print(f"ERROR {type(e).__name__}: {e}", flush=True)
        sys.exit(1)
