# Stem separation models: provenance, licenses, files

RiffRider separates stems natively (C++, ONNX Runtime; no Python in the app). It ships only the
model **graphs** (`src/stems/models/*.onnx`, no learned weights) and a **recipe** per model
(`*.tensors.tsv`). The learned weights are the author's original PyTorch checkpoint, which the app
downloads on first use from the public URL below into the per-user cache
(`%LOCALAPPDATA%\RiffRider\models\<id>\`, `RIFFRIDER_CACHE` overrides), verifies by SHA-256, and
converts once into ONNX external data (`<id>.weights`, verified against the recipe's SHA-256). The
checkpoint is then deleted. RiffRider never redistributes weights.

## bs_roformer_sw (the default; 6 stems: guitar, vocals, drums, bass, piano, other)

| | |
|---|---|
| Architecture | BS-RoFormer (Band-Split RoPE Transformer), Lu et al., "Music Source Separation with Band-Split RoPE Transformer", ICASSP 2024, arXiv:2309.02612. Implementation: lucidrains/BS-RoFormer (MIT) as packaged in ZFTurbo/Music-Source-Separation-Training (MIT). |
| Checkpoint | "BS-RoFormer SW" 6-stem (bass, drums, other, vocals, guitar, piano), released by jarredou (community); config `BS-Roformer-SW.yaml` (dim 256, depth 12, 62 bands, chunk 588800 @ 44.1 kHz, STFT 2048/512) |
| URL | https://github.com/nomadkaraoke/python-audio-separator/releases/download/model-configs/BS-Roformer-SW.ckpt |
| Size / SHA-256 | 699,412,152 bytes / `24e7d35ee9c64415673d3fd33e06a67cac2c103c5df6267ba1576459c775916e` |
| Rebuilt weights | 698,626,944 bytes / `3192885620566539cb064b403e74e4640ed8d830ff467f0553ad5e865b9ed6ed` (recipe in `bs_roformer_sw.tensors.tsv`) |
| License | **No license is published with these weights.** They are distributed publicly, free of charge, by the python-audio-separator / UVR community (MIT-licensed tooling) and on public model-sharing sites, for free use in separation tools. RiffRider does not bundle or rehost them: the user's copy of the app downloads them from the public URL on first use. Anyone shipping RiffRider commercially should obtain explicit permission from the checkpoint author first. |
| Why this model | Best guitar stem of every public model measured on the guitar eval set (`<deps>\bar\stems\LEADERBOARD.md`, where `<deps>` is the `RIFFRIDER_DEPS` folder): 10.5 dB SDR vs 6.7 (becruily Mel-RoFormer guitar) and 6.2 (htdemucs_6s); also best or within 0.3 dB of the best on vocals, drums and bass. |

## bs_roformer_viperx1297 (Max quality only: vocals blended 50/50 with SW's vocals)

| | |
|---|---|
| Architecture | BS-RoFormer (as above), dim 512, 1 stem (vocals), chunk 352800, STFT 2048/441 |
| Checkpoint | `model_bs_roformer_ep_317_sdr_12.9755.ckpt` by viperx (trained with ZFTurbo's MSST code) |
| URL | https://github.com/TRvlvr/model_repo/releases/download/all_public_uvr_models/model_bs_roformer_ep_317_sdr_12.9755.ckpt |
| Size / SHA-256 | 639,331,213 bytes / `5b84f37e8d444c8cb30c79d77f613a41c05868ff9c9ac6c7049c00aefae115aa` |
| Rebuilt weights | 639,033,088 bytes / `cf5f57996dcf3620aa34828f52afb6c65cea768c65d66bab7fb6762ba075d109` |
| License | **No license is published with these weights**; publicly distributed in the UVR model repository for free use. Same handling as above: downloaded by the user from the public URL, never rehosted. |
| Why | Best vocal model on the bar (17.00 dB on the guitar set); blending it with SW's vocals gives 17.4 dB. |

## Graph files (in this repository)

| File | Use | Made by |
|---|---|---|
| `bs_roformer_sw.onnx` | portable graph (standard ONNX ops; every tensor <= 4-D for DirectML). GPU sessions (DirectML on Windows, CoreML on macOS). | `src/stems/export/export_roformer.py` (band-split / mask-estimator per-band Linear layers merged into batched MatMuls; numerically identical, max rel. error 5e-6) |
| `bs_roformer_sw.cpu.onnx` | CPU graph: same weights file and offsets, attention as ONNX Runtime contrib ops (`com.microsoft.RotaryEmbedding` + `MultiHeadAttention`), attention batches split into 16-band / 300-frame groups: 20 s per chunk instead of 31 s, ~3.5 GB peak memory instead of ~14 GB | same script, `--fused --weights-like` |
| `bs_roformer_sw.listen.cpu.onnx` | the CPU graph for 2 s chunks (173 frames, same weights file and offsets): the isolate piece's quick guitar listener ("Fit to the solo"), ~2.5 s per chunk on the reference laptop | same script, `--name bs_roformer_sw.listen.cpu --frames 173 --fused --weights-like` |
| `bs_roformer_viperx1297.onnx`, `.cpu.onnx`, `.tensors.tsv` | the same three files for the vocal model | same script (`--frames 801`) |
| `bs_roformer_sw.tensors.tsv` | recipe: for every external tensor, its offset/size in `<id>.weights` and which checkpoint tensors it is built from (`N:` as is, `T:` transposed, `S<f>:` scaled, concatenated) | same script |

Regenerate (dev machine, Python is never needed by the app):

```powershell
$py = "$env:RIFFRIDER_DEPS\evalvenv\Scripts\python.exe"   # torch + onnx + onnxruntime + MSST checkout
$sep = "$env:RIFFRIDER_DEPS\models\sep\bs_roformer_sw"
& $py src\stems\export\export_roformer.py --type bs_roformer --config $sep\BS-Roformer-SW.yaml --ckpt $sep\BS-Roformer-SW.ckpt `
      --name bs_roformer_sw --frames 1151 --out out --verify
& $py src\stems\export\export_roformer.py --type bs_roformer --config $sep\BS-Roformer-SW.yaml --ckpt $sep\BS-Roformer-SW.ckpt `
      --name bs_roformer_sw.cpu --frames 1151 --out out --fused --weights-like out\bs_roformer_sw.tensors.tsv --verify
& $py src\stems\export\export_roformer.py --type bs_roformer --config $sep\BS-Roformer-SW.yaml --ckpt $sep\BS-Roformer-SW.ckpt `
      --name bs_roformer_sw.listen.cpu --frames 173 --out out --fused --weights-like out\bs_roformer_sw.tensors.tsv
copy out\bs_roformer_sw.onnx, out\bs_roformer_sw.cpu.onnx, out\bs_roformer_sw.listen.cpu.onnx, out\bs_roformer_sw.tensors.tsv src\stems\models\
```

## Section network (not a stem model)

`src/loop/sections-net.bin` (1.2 MB, compiled into the app) holds the weights of the small convolutional
network that finds section starts (`src/loop/SectionNet.*`). It was trained here from scratch
(`src/loop/eval/sections_net_train.py`) on the mel-spectrograms and annotations of the Harmonix Set
(https://github.com/urinieto/harmonixset; annotations MIT, spectrograms under the set's own license, which
forbids reverse engineering them) and on SALAMI Internet Archive live recordings with the public SALAMI
annotations (CC0). No audio and no part of either data set is included in RiffRider.

## Runtime libraries

| Library | Version | License |
|---|---|---|
| ONNX Runtime (Microsoft.ML.OnnxRuntime.DirectML) | 1.24.4 | MIT |
| DirectML (Microsoft.AI.DirectML) | 1.15.4 | Microsoft DirectML license (redistributable with applications) |
