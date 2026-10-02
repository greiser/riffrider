"""Reference demixer for the exported RoFormer graphs with onnxruntime (dev only; mirrors MSST demix()).

    python ort_demix.py <onnx> <in_dir_of_tracks> <out_dir> --input <name in track dir|bar:model:stem> [--tta swap|neg|swapneg]
            [--provider dml|cpu] [--stems bass,drums,other,vocals,guitar,piano]

Used to test chaining / TTA ideas before porting them to C++.
"""
import argparse, pathlib, time
import numpy as np, soundfile as sf, torch
import onnxruntime as ort

BAR = pathlib.Path(r"C:\dev\deps\riffmaster\bar\stems")
NFFT, HOP, CHUNK = 2048, 512, 588800

def window_arr(n, fade):
    w = np.ones(n, np.float32); w[:fade] = np.linspace(0, 1, fade); w[-fade:] = np.linspace(1, 0, fade); return w

def run_chunk(sess, part):  # part [2, CHUNK]
    t = torch.from_numpy(part)
    win = torch.hann_window(NFFT)
    S = torch.stft(t, NFFT, HOP, window=win, return_complex=True)  # 2, F, T
    S = torch.view_as_real(S)  # 2 F T 2
    x = S.permute(2, 1, 0, 3).reshape(1, S.shape[2], -1).numpy()  # 1 T (f s c)
    m = sess.run(None, {"spec": x})[0][0]  # N T (f s c)
    N, T, _ = m.shape
    m = torch.from_numpy(m).reshape(N, T, 1025, 2, 2)
    mc = torch.view_as_complex(m.contiguous())  # N T F S
    Sc = torch.view_as_complex(S.contiguous()).permute(2, 1, 0)  # T F S
    Y = (mc * Sc[None]).permute(0, 3, 2, 1)  # N S F T
    Y[:, :, 0] = 0
    y = torch.istft(Y.reshape(N * 2, 1025, T), NFFT, HOP, window=win, length=CHUNK)
    return y.reshape(N, 2, CHUNK).numpy()

def demix(sess, mix, nstem, overlap=2):  # mix [2, L]
    step = CHUNK // overlap; fade = CHUNK // 10; border = CHUNK - step
    L0 = mix.shape[1]
    if L0 > 2 * border: mix = np.pad(mix, ((0, 0), (border, border)), mode="reflect")
    L = mix.shape[1]
    res = np.zeros((nstem, 2, L), np.float32); cnt = np.zeros(L, np.float32)
    w0 = window_arr(CHUNK, fade); i = 0
    while i < L:
        part = mix[:, i:i + CHUNK]; n = part.shape[1]
        part = np.pad(part, ((0, 0), (0, CHUNK - n)), mode="reflect" if n > CHUNK // 2 else "constant")
        y = run_chunk(sess, np.ascontiguousarray(part, np.float32))
        w = w0.copy()
        if i == 0: w[:fade] = 1
        if i + step >= L: w[-fade:] = 1
        res[..., i:i + n] += y[..., :n] * w[:n]; cnt[i:i + n] += w[:n]; i += step
    res /= cnt
    if L0 > 2 * border: res = res[..., border:-border]
    return res

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("onnx"); ap.add_argument("ref"); ap.add_argument("out")
    ap.add_argument("--input", default="mixture"); ap.add_argument("--tta", default="")
    ap.add_argument("--provider", default="dml"); ap.add_argument("--stems", default="bass,drums,other,vocals,guitar,piano")
    ap.add_argument("--keep", default="", help="only write these stems")
    a = ap.parse_args()
    so = ort.SessionOptions()
    provs = ["CPUExecutionProvider"]
    if a.provider == "dml": so.enable_mem_pattern = False; provs = ["DmlExecutionProvider"] + provs
    sess = ort.InferenceSession(a.onnx, so, providers=provs)
    stems = a.stems.split(","); keep = a.keep.split(",") if a.keep else stems
    tot = 0; t0 = time.time()
    for td in sorted(p for p in pathlib.Path(a.ref).iterdir() if p.is_dir()):
        if a.input.startswith("bar:"):
            _, model, stem = a.input.split(":"); src = BAR / model / pathlib.Path(a.ref).name / td.name / f"{stem}.wav"
        else: src = td / f"{a.input}.wav"
        x, sr = sf.read(str(src), dtype="float32", always_2d=True); x = x.T.copy(); tot += x.shape[1] / sr
        if a.tta in ("swap", "swapneg"): x = x[::-1].copy()
        if a.tta in ("neg", "swapneg"): x = -x
        y = demix(sess, x, len(stems))
        if a.tta in ("swap", "swapneg"): y = y[:, ::-1]
        if a.tta in ("neg", "swapneg"): y = -y
        od = pathlib.Path(a.out) / td.name; od.mkdir(parents=True, exist_ok=True)
        for k, s in zip(stems, y):
            if k in keep: sf.write(str(od / f"{k}.wav"), s.T, 44100, subtype="FLOAT")
        print(f"{td.name}: {time.time()-t0:.0f}s", flush=True)
    print(f"done {tot:.0f}s audio in {time.time()-t0:.0f}s")

if __name__ == "__main__":
    main()
