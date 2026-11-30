# Round 12 ("iso-refine"): results (iteration 2)

Builder's own measurements on this branch's Release build (the worktree's `build3/`, copied to a private folder for the runs),
the reference 451666d built in its own detached worktree. Every app run: a private settings file, a private cache
(`RIFFRIDER_CACHE`) and `--exit-after`. Stems of the 13 guitar eval excerpts: the app's own (round 12 i1's private cache,
sample-identical to `_eval/native_std`, `cache_vs_native_std.json`; byte-identical to the i1 verifier's own cache). True
stems through the app's own mask everywhere. Iteration 1's numbers are in git history (f7fd213).

## Part 1: the no-stem range (iteration 2 rebuilt it)

What changed (SoloMap.cpp `GuessFrom`, `VouchedBox`; `range_study.py fit` / `box1`):
- The range is conformalized quantile regression: lo / hi = estimate + linear quantile regressions (5 % / 95 %) of the
  estimate's error on its 21 features (clamped to the dev range) and 3 bends, each end widened by the 0.92 quantile of the
  leave-one-SONG-out conformity scores. Fitted on the 29 dev windows' 1392 drawn boxes only. The candidate (bends on/off,
  alpha 0.1/0.2/0.3, target 0.88/0.90/0.92) is chosen by a dev-only rule: highest out-of-song coverage among those with
  out-of-song median width <= 10 dB (`range_fit.json`, `range_fit.txt`; a refit from the dev rows gives the identical
  `GuessCoef.inc`).
- **Box 1 without the stems is the vouched box**: the box (semitone x 0.16 grid) whose range's low end is highest, among
  boxes that keep the tone as a spot must, whose own features lie inside the dev range, and whose range is <= 14 dB.
- Box 1's own margin: split conformal on the 29 dev windows' own box 1 (`box1_dev.json`): 27 of 29 inside with no margin,
  the margin to add is -0.69 dB, so 0 is kept.
- Iteration 1's "no number for a numbered spot" and "no number outside the dev range" rules are GONE: only the 14 dB rule
  (and settings other than the default) hide a number.
- The map: while box 1 still guides, a drag inside it, or from one of its edges across it (24 DIP), draws the player's own
  box. In `e1_eval.json` 26 of 26 user / (p6) boxes and 154 of 156 random boxes drawn through the map's handlers became the
  box asked for (2 random boxes of small stereo extent that started on box 1's edge resized it; their range and true gain
  are scored for the box that resulted).

E1, final build (`e1_eval.json` / `e1_eval.txt`: the round 12 i1 verifier's `v_range.py`, own random seed, every box drawn
through `--isolate-map-drag`, the range from the app's report, the true gain through `--isolate-apply`):

| boxes | n | range shown | true gain inside | median width |
|---|---|---|---|---|
| default box (box 1 on opening Isolate), eval | 13 | 13 | **11 of 13** | 10 dB |
| round 11 players' boxes, eval | 13 | 13 | **12 of 13** | 10 dB |
| (p6) box, eval | 13 | 11 | 9 of 11 | 12 dB |
| random boxes, eval (12 per excerpt) | 156 | 85 | 83 of 85 (97.6 %) | 10 dB |
| all shown boxes, eval | | 122 | | **10 dB** |
| default box, 29 dev windows (`e1_dev.json`, same tool) | 29 | 29 | 27 of 29 (93 %) | 10 dB |

(`e1_dev.json` and `box1_dev.json` were measured on this iteration's first build with the final range and box 1 code;
the later changes touch only the map's press rules, `applySpot` and the self-test, and the eval default boxes came out
identical on both builds.)

- Width > 14 dB never showed a number (every hidden box in `e1_eval.json` has width >= 15).
- **What fails**: the default box misses on Magistrates (+11.77 dB vs +1..+11) and Take On The Seas (+16.41 vs +3..+13);
  the players' box misses on Magistrates (+11.68 vs 0..+10); (p6) misses on the same two songs. Every eval miss of a
  default, player or (p6) box is on the HIGH side (the guitar is louder than the range says) and on those two songs. The dev
  windows never showed this for box 1 (their two misses are low: Take On The Seas @0 s -3.79 vs +1..+11, It Ain't Easy @175 s
  -5.38 vs +3..+16): the eval excerpts are the solos, where the guitar dominates more than in the dev windows, and a dev-only
  calibration cannot see that. No eval-tuned widening was added.
- Box 1 is now chosen for its range, not for the most isolation: on the eval excerpts its true gain is +2.3 to +16.4 dB
  (mean +8.1; iteration 1's spot 1: +6.5 to +29.7, mean +11.8). Without stems the panel still says a clean guitar needs the
  stems. Spots 2 and 3 must stand apart from box 1, which is often wide and full width, so the map often numbers
  box 1 alone (Karma: no spot 2; `refine_states.md` skips that state there).
- Eval data and the design: the selection experiment that led to the vouched box and to the "inside the dev range" rule
  for box 1 (`design_i2/`: `sel_exp.py`, the top-8 vouched boxes per dev window and eval excerpt with their true gains)
  printed eval results too, and the candidate scan (`design_i2/scan.py`) printed eval coverage next to dev coverage. The
  coefficients, the candidate choice and box 1's margin come from dev numbers only, but the design was made after seeing
  eval numbers.

## Part 2 and Part 3

The Refine group and the separation progress are unchanged since iteration 1 except the map's press rules above;
`refine_states.*` / `refine_controls.*` are rerun on the final build. Part 3's real-mouse D2 runs (`d2/`) are iteration 1's
(the progress, time-left, Cancel and switch code did not change). The app has one theme (dark, `ui/Theme.h`), so the
contrast measured there covers every theme.

## Stem state (E2, `trim_eval_s1_s3.json`)

S1 mean +14.38 dB keeping -2.02 dB, 13 of 13 at +8 / -6 (identical to round 11); the (p6) narrowing loses at most 0.31 dB;
Step back to the whole guitar on 13 of 13; no spots in the stem view.

## Regression

- Self-tests (final build): test song without stems isolate 66/0, loop 97/0, edit, wave pass, count-in-check 0 failures;
  with its stems isolate 71/0, loop 97/0, edit, wave pass, stems 11/11; 1235.mp3: isolate 66/0 (the known widening failure
  no longer appears), loop the known "both count-ins one beat apart" failure only; 451666d on 1235.mp3: both known failures.
- The isolate self-test's three widening checks now widen the most isolating box by the estimate (a numbered spot, or a
  3-semitone band made the anchor): the vouched box 1 on the test song (92 Hz - 698 Hz, full width, +3.8 dB) cannot lose
  the warning's 3 dB, so the unchanged checks failed there (63/3).
- ctest 4/4, `library_check.json` 29/29, `focus_check.json` 48/48, check-american and check-names pass.
- `isocheck-run.txt` (isolate-check.ps1 vs 451666d, final build): the full-width region renders identical to the
  reference's band; every click check clean; live drags under 50 ms and click-free; `--rt-bench` 0 over budget on all 13
  cases. Flagged by the script: the same four "DIFFERENT" identity lines as iteration 1 (a run that waited for the test
  song's cached stems against one that did not); rerun with identical flags both builds give identical renders, twice each
  (`identity_reruns.txt`); and `harm-listen-ahead` once with 14 underruns (0 over budget; a render-thread stall of 86 ms),
  which passed twice on each build when rerun alone (`rtbench-harm-listen-ahead-reruns.txt`).
- `refine_states.md`: 128 screens, 0 problems (4 skipped: Karma has no spot 2 now); `refine_controls.md`: 27 of 27 old
  controls reached and working.
