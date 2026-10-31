# Song-section results (dev-only)

- `sections_eval.md` / `.json`: all 60 eval songs, rows s (this build's CLI), s0 (8d37abd), r-lsd (Laplacian
  segmentation, librosa reference).
- `sections_eval_subset.md` / `.json`: the 12 songs the pretrained structure analyzer (r-ai1) finished on CPU,
  all rows on the same songs.
- Reproduce: `python -I sections_eval.py --media <deps>/media/sections --out <dir> --exe s=build/riffrider.exe
  --exe s0=<8d37abd build>/riffrider.exe --refs lsd[,ai1 --ai1-python <venv>/python.exe --shuffle]`.
