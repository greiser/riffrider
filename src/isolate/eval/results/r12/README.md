# Round 12 ("iso-refine") iteration 1: results

Builder's own measurements on this branch's build (Release, worktree `build/`), the reference 451666d built from the same
tree before any change. Every app run: a private settings file, a private cache (`RIFFRIDER_CACHE`) and `--exit-after`.
Stems of the 13 guitar eval excerpts: separated by the app itself into a private cache; every stem is sample-identical to
`_eval/native_std` (`cache_vs_native_std.json`).

## Part 1: the no-stem range (`range_study.py`, `range_check.json`, `range_fit.log`)

The range is fitted on the 29 DEV windows only (1392 boxes a player could draw: 36 random boxes from two random map points
and 12 player-like boxes per window); the 13 eval excerpts are only the check. Coverage = the true gain (true guitar and
rest through the app's own mask, Rest -40 dB) inside the range as shown (rounded outward).

| set | boxes | range shown | true gain inside | median width |
|---|---|---|---|---|
| dev, out of song (each song left out of the fit) random | 1044 | 435 | 97.7 % | 12 dB |
| dev, out of song, player-like | 348 | 259 | 98.8 % | 12 dB |
| eval random (app, final build) | 468 | 189 | 98.9 % (187) | 12 dB |
| eval player-like | 156 | 102 | 100 % | 12 dB |
| eval (p6) box | 13 | 9 | 6 of 9 | 13 dB |
| eval default box (box 1 on opening) | 13 | 0 | (no number) | - |
| dev default box | 29 | 0 | (no number) | - |

What fails or is weak, plainly:
- **The median width is 12 dB, not 10.** The mix-only estimate's error (RMS 4.6 dB on the dev boxes, up to 31 dB) does not
  allow a range of 10 dB that holds for 95 % of boxes: at a nominal 90 % the dev out-of-song coverage of random boxes fell to 91 % with a
  median width of 11 dB, at 85 % to 86 % with 9.5 dB (`range_fit.log`, the scan at its end).
- **Box 1 (the default box) shows no number.** It is the best estimate of thousands of boxes, and on the dev windows its
  estimate was off by -31 .. +4.5 dB (mean -4.6: the best of many reads high); the screen says "No range for a suggested box:
  the mix allows no useful guess there; draw your own box for one". So the eval default-box bar is met only vacuously.
- **The (p6) boxes are under-covered** (6 of the 9 shown inside): they are chosen by the TRUE gain, so they sit where the
  estimate reads low.
- **The three guitar-led eval excerpts (Rainfall, Harkee, Lunar Yank) show no number at all**: their loops have more guitar
  than any dev window, so the features lie outside the calibrated range (`GainGuess::outside`). This rule was added after the
  first eval check showed the dev-to-eval shift there (eval random coverage 91 % without it); the dev numbers above are
  unaffected by it (every dev box is inside the dev range by construction).
- Shown only at the settings it was fitted for (Rest -40 dB, not muted, Fuller tone, Overtones, Hear removed off).

## Part 2: the decluttered panel

- `refine_states.md`: 33 states x Refine closed / open x 1600x900 / 1280x720 = 132 screens (no model, model without stems,
  stems; Karma): **0 with a problem** (layout, panel fit incl. the panel inside the Practice tab, map texts cut off, the
  always-visible controls only Close, Refine, Separate stems / its progress and Cancel / Step back, everything else inside
  Refine, the status said exactly once, no tone or keep claim and no number outside the range's own sentence without the
  stems, no "-0" / "+0", exactly one separation control, no part words with the stems).
- `refine_controls.md`: every 451666d control pressed once through its handler in its new place: 27 of 27 work.
- Refine is closed on a fresh install and kept across restarts in the private settings file (closed, click -> open, restart
  -> open, click -> closed, restart -> closed).
- At 1280x720 the open Refine group takes the waveform's place (as the Bigger map does) and LISTEN AND VIEW goes under the map;
  the Bigger map and an open Refine group leave each other there. At 1600x900 with the song list open, the open Refine group
  leaves the waveform's lanes short (about 20 px each) but whole.

## Part 3: the separation's progress (`d2/`, real mouse input through SendInput)

| song | length | at 25 % shown / actual left | at 50 % | at 75 % | played and looped throughout |
|---|---|---|---|---|---|
| sections/audio/1180.mp3 | 2:37 | 660 / 663 s (0.4 %) | 480 / 454 s (5.8 %) | 240 / 211 s (13.8 %) | yes |
| sections/audio/1200.mp3 | 4:06 | 1020 / 999 s (2.1 %) | 660 / 651 s (1.4 %) | 300 / 310 s (3.3 %) | yes |

- Isolate switched to the whole guitar from its stem by itself at the end, the same loop (`sep-*.json` `after`).
- Contrast of the progress text measured on screen pixels: 6.6:1 over the dark-teal fill, 12.7:1 over the track (one theme).
- Cancel (`cancel-1180.json`): clicked at 3.9 %, idle 3 s later, "Separate stems" offered again, no stems / temp dirs left in
  the private cache, playback and the loop unchanged.
- Empty models folder (`nomodel-1180.json`): the click opened the Stems tab, nothing started, no model file appeared.
- While separating (`rt_while_separating.txt`, `rt_while_separating_click.json`): `--rt-bench` 2 x 30 s, 0 over budget, 0
  underruns; what the callbacks played is sample-identical to the dry render once aligned by the 40 ms render-ahead (0 clicks).

## Stem state unchanged (`trim_eval_s1_s3.json`)

S1 mean +14.38 dB keeping -2.02 dB, 13 of 13 at +8 / -6 (identical to round 11); the (p6) box drawn through the map's
handlers is that box on 13 of 13 and never loses isolation (smallest gain +0.31 dB). S6 (border drags) not rerun on the final
build: the map's drag code is unchanged since 451666d.

## Regression

- `isocheck-run.log` (isolate-check.ps1 against 451666d): every render identical except 4 lines that differ by whether a run
  waited for the test song's cached stems; rerun directly they are identical between the builds (`identity_reruns.txt`).
  Full-width regions identical to the reference's band; every click check clean; live drags under 50 ms and click-free;
  `--rt-bench` 0 over budget on all 13 scenarios.
- Self-tests: test song without stems isolate 67/0, loop 97/0, edit 63/0, wave 23/0, count-in-check 339/0; with its stems
  isolate 72/0, loop 97/0, edit 63/0, wave 23/0, stems 11/0; 1235.mp3: only the two known failures (the isolate widening
  check, the loop "both count-ins one beat apart"), identical on 451666d. ctest 4/4 (american-english, names).
  `library_check.json` 29/29, `focus_check.json` 48/48.
