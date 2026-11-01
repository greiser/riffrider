# Song-section results (dev-only)

Round 7, iteration 3 (this build's trees: `sections_train.py` fitted the per-beat trees on the 71 songs of
`media/sections/train` and the cut trees on the 151 songs of `media/sections/train2`, none of them below):

- `sections_eval.md` / `.json`: the 60 eval songs, rows s (this build's CLI), s0 (8d37abd), r-lsd (Laplacian
  segmentation, librosa reference).
- `sections_eval_holdout.md` / `.json`: the verifier's 30 held-out songs (`media/sections/holdout`), same rows.
- `sections_eval_subset.md` / `.json`: the 30 eval songs the pretrained structure analyzer (r-ai1) was run on,
  all rows on the same songs; `sections_eval_holdout_subset.md` / `.json`: the 30 held-out songs with r-ai1
  (its estimates cached from earlier builder and verifier runs; ~6-15 min per song on CPU, so not re-run).
- `sections_audit.md`: `sections_audit.py` for s and s0 on the eval and held-out songs (bar grid, count vs length,
  far / missed boundaries, noise ends, coverage of 0:00, section lengths).
- Column "same label": share of the boundaries with the same label on both sides (the annotation's own is given
  in the header line); a high value means one passage cut into pieces with one letter ("A1 A2 A3").
- Reproduce: `python -I sections_eval.py --media <deps>/media/sections[/holdout] --out <dir> --exe s=build/riffrider.exe
  --exe s0=<8d37abd build>/riffrider.exe --refs lsd[,ai1 --ai1-python <venv>/python.exe --shuffle]`, then
  `python -I sections_audit.py --media ... --out <dir>`; the trees: `riffrider.exe --sections-batch <list>
  --sections-batch-features --exit-after 0.1` on all 312 songs (eval, held-out, train, train2), then
  `python -I sections_train.py --media <deps>/media/sections --feats <dir>` (writes `src/loop/SongSectionsTrees.inc`;
  the five per-beat tables come out byte-identical to iteration 2, the cut table is new).
