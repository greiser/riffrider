# Song-section results (dev-only)

Round 7, iteration 4 (this build's trees: `sections_train.py` fitted the per-beat trees on the 71 songs of
`media/sections/train` and the cut trees (31 numbers per candidate) on those and the 151 songs of
`media/sections/train2`, none of them below):

- `sections_eval.md` / `.json`: the 60 eval songs, rows s (this build's CLI), s0 (8d37abd), r-lsd (Laplacian
  segmentation, librosa reference).
- `sections_eval_holdout.md` / `.json`: the verifier's 30 held-out songs (`media/sections/holdout`), same rows.
- `sections_eval_subset.md` / `.json`: the 30 eval songs the pretrained structure analyzer (r-ai1) was run on,
  all rows on the same songs; `sections_eval_holdout_subset.md` / `.json`: the 30 held-out songs with r-ai1
  (its estimates, and the s0 / r-lsd rows, cached from earlier builder and verifier runs (`--keep`); ~6-15 min per
  song on CPU, so not re-run; the s row is this build, run fresh).
- `sections_audit.md`: `sections_audit.py` for s and s0 on the eval and held-out songs (bar grid, count vs length,
  far / missed boundaries and how many far ones have the same letter on both sides, Solo chips inside an annotated
  solo, noise ends, coverage of 0:00, section lengths), plus iteration 3 (ad20af3) for comparison.
- Column "same label": share of the boundaries with the same label on both sides (the annotation's own is given
  in the header line); a high value means one passage cut into pieces with one letter ("A1 A2 A3").
- Reproduce: `python -I sections_eval.py --media <deps>/media/sections[/holdout] --out <dir> --exe s=build/riffrider.exe
  --exe s0=<8d37abd build>/riffrider.exe --refs lsd[,ai1 --ai1-python <venv>/python.exe --shuffle]`, then
  `python -I sections_audit.py --media ... --out <dir>`; the trees: `riffrider.exe --sections-batch <list>
  --sections-batch-features --exit-after 0.1` on all 312 songs (eval, held-out, train, train2), then
  `python -I sections_train.py --media <deps>/media/sections --feats <dir>` (writes `src/loop/SongSectionsTrees.inc`;
  the five per-beat tables come out byte-identical to iteration 2, the cut table is new).
- Blind visual evidence: `riffrider-judge/r7/sections/i4` (6 eval songs drawn with `random.Random(20261104)`,
  `sections_evidence.py --ours-side A --ref r-ai1`).

## Round 8: the section network

`sections_eval_net.md` (60 eval songs) and `sections_eval_net_heldout45.md` (the 44 held-out songs): row `s` is
the build with the section network (`loop/SectionNet.*`, weights `src/loop/sections-net.bin`), row `old` the
1.0.0 build (boosted trees only). Boundary F@0.5 s 0.411 / 0.320 (eval) and 0.429 / 0.324 (held-out); F@3 s
0.595 / 0.592 and 0.558 / 0.597.

The network alone, in Python on the Harmonix Set's mel-spectrograms (no audio there, so the app cannot be run):
114 test songs it was not trained on, F@0.5 s 0.610, F@3 s 0.738; with the app's rule for bar lines on the
annotated beats 0.580 / 0.744 (`sections_net_twin.py`).

Reproduce: `sections_net_prep.py` (mel-spectrograms of the SALAMI songs), `sections_net_train.py --name v1
--epochs 30` (684 Harmonix + 192 SALAMI training songs; about 2.5 hours on 8 CPU threads),
`sections_net_export.py <deps>/_lab/secnn/runs/v1.pt` (writes `src/loop/sections-net.bin`), build, then
`sections_eval.py --refs "" --exe s=<new build> --exe old=<1.0.0 build>` as above. The thresholds (peak 0.4
within 6 s, same-letter merge 0.55) were chosen on 114 Harmonix and 30 SALAMI validation songs that are in no
eval set and were not trained on.
