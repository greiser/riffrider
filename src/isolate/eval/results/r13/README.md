# Round 13 ("focus-any") iteration 1: Tune in, measured

All app runs: private settings (`--settings`), private cache (`RIFFRIDER_CACHE`), `--exit-after`. Gains are target-over-rest
relative to the plain mix, "kept" is the target's level after Tune in; both through the app's own mask applied to the true stems
(`--isolate-apply` / `--isolate-batch`), 1 s skipped at both ends. The stems used with `part=` are the app's own separation:
`focus_cache.py` builds the private cache from the eval stems after checking on two excerpts (one guitar, one musdb) that
`--stems-separate` writes byte-identical stems (12 of 12 files identical; `mix.wav` rebuilt byte-identically too).

## The target set (V1): 25 targets

13 guitar excerpts (target = the guitar stem) and 12 musdb excerpts: 3 bass, 3 vocals, 3 hi-hat / cymbals (the drum stem above
4 kHz, a zero-phase split so target + rest = mix), 3 "keys / other" (the musdb "other" stem). `focus_eval.py`.

The tuned box (what a player who hears the part draws) is taken from the true stems: the cells (quarter tone x 0.05 stereo) where
the target is at least as loud as everything else, the narrowest band holding 65 % of that energy, the narrowest stereo range
holding 85 % of it (`heard_box`; the target-only box, `skilled_box`, and other shares are in `v1_box_variants_target_only.json`
and `v1_model_and_oracle.json`). The oracle box is the best of a 1/4-octave x 0.1 stereo search on a numpy model of the mask
with kept >= -9 dB, its top 3 measured through the app.

| | result |
|---|---|
| tuned box drawn with ONE real mouse drag (SendInput), read back from the live report | edges within 0.05 semitone and 0.005 of stereo position of the intended box, 25 of 25 |
| tuned box >= 70 % of the oracle's gain with kept >= -9 dB (real input) | **11 of 25** (bar: 18) |
| mean gain / kept, tuned (real input) vs oracle | +7.7 dB / -4.3 dB vs +13.4 dB / -8.3 dB |
| pointer readout (real pointer at 55 Hz, 440 Hz, 2.5 kHz, 9 kHz) | 98 of 100 within 1 % and 0.01 of stereo position; 2 readings on one song were stale (read before the move landed) |
| wheel: 5 notches up then 5 down (real wheel) | the box comes back exactly, 25 of 25 |
| 1 semitone .. 20 Hz - 20 kHz, any stereo range | reachable by keys / wheel / typed values (self-test) |

By kind (real input, gain / kept, dB): bass +9.9/-5.4, +10.9/-6.3, +12.3/-7.4; hi-hat +22.5/-3.2, +19.7/-3.1, +19.2/-3.2; vocals
+5.3/-2.7, +4.8/-3.8, +6.1/-2.9; keys/other +4.9/-4.4, +4.2/-4.0, -0.8/-4.1; guitar from -0.6 to +14.7. Where the part shares
its register and stereo place with others (guitar, keys, vocals) a box around the part keeps much of the rest; the oracle wins
by squeezing the box to where the rest happens to be thin, at -9 dB kept.

## Listening through a part (V2), the app's own stems, whole range, Rest -40 dB

`v2_parts.json`. The part is the stem cleaned by its own share of the mix (per channel and bin x min(a, 1/a), a = |stem|/|mix|).

| | result |
|---|---|
| guitar part on the 13 guitar excerpts | mean **+15.0 dB, kept -2.2 dB**; 13 of 13 at >= +8 / >= -6 (round 11: +14.38 / -2.02) |
| own part, other targets | bass +2.8 / +12.3 / +14.3; vocals +12.1 / +10.5 / +13.3; drums (for the hi-hat targets) +6.9 .. +7.9; other: -0.0 (the split put that song's keys elsewhere), +7.5, +14.3 |
| what plays vs the app's stem of the chosen part (correlation) | 0.96 - 0.995 for stems that hold their part (the cleaning lowers it); **below the 0.99 bar on most** |
| the source never changes by itself | the log of a separation that finishes: "the parts are offered under Listen through (the source stays Mix)"; self-test |

The plain stem (no cleaning) would correlate 0.999 but gave only +10.5 dB / -0.2 dB (11 of 13); the cleaned part was chosen
for the cleaner sound (study: `partstudy` variants A-H in the round notes).

## Responsiveness

| | ours | reference practice app |
|---|---|---|
| a tuning step to the render thread (`--isolate-drag-test`, drag / wheel / keys) | mean 1.4 - 2.8 ms, max under 25 ms | - |
| input (real click) to the sound card's output, loopback, half way in dB (median of 16) | **about 300 ms** (290 - 380 under load) | **about 119 ms** |
| actions to tune into a target | 1 drag | 4 - 5 (stereo slider, width knob, separation knob, filter type, filter knob) |

The audible delay is the engine's: the render-ahead FIFO (60 ms) and the time-stretcher's latency (93 ms, also at 100 %)
sit in front of every change, plus half the STFT window and the parameter glide (now ~17 ms). **The 30 ms bar and "at least as
responsive as the reference" are not met** in this iteration.

Click checks of the paced callbacks (`drag_check.py` against a dry render): box drag, stereo drag, Hear removed toggled every
step, the spot, wheel steps, arrow keys, and a box drag with part switches every 15 steps: 0 clicks each.

## Same targets in the reference practice app (V0)

Real mouse input on the reference (its controls: a stereo position slider, a width knob, a depth knob, ONE filter: high-pass
or low-pass with a cutoff from about 30 Hz to about 1 kHz), its processed audio exported, aligned and scored with the same true
stems by a per-bin estimator. Method error measured on ours: the estimator under-reads our exact gain by 0.1 - 2.9 dB (bass
worst). The evidence (scripts, calibration, screenshots) is outside the repository.

| target | ours gain / kept (exact) | reference gain / kept (estimated, best of 3 filter settings) |
|---|---|---|
| guitar 1 | +14.1 / -6.6 | +4.2 / -3.9 |
| guitar 2 | +11.6 / -5.7 | +2.5 / -3.5 |
| bass 1 | +11.0 / -6.8 | +9.4 / -4.4 |
| bass 2 | +12.0 / -7.0 | +6.4 / -4.4 |
| vocals | +6.1 / -3.0 | +6.5 / -3.3 |
| hi-hat 1 | +22.4 / -3.2 | +11.1 / -4.2 |
| hi-hat 2 | +19.7 / -3.1 | +10.4 / -2.9 |
| keys | +5.0 / -4.5 | +2.5 / -6.4 |

Gain within 1 dB or better: 8 of 8 (mean +12.7 vs +6.6). Kept within 2 dB or better: 4 of 8 (our tighter box keeps 2.2 - 2.6
dB less on guitar 1, guitar 2, bass 1, bass 2). Both together: **4 of 8** (bar: 6 of 8).

## Separation control (V4, partial)

Real mouse click on Separate stems on a 2:35 song right after it opened: separating 0.2 s after the click; after 232 s
"Separating stems 14% · about 18 min left", the loop playing all along; Cancel (real mouse): the control comes back, no stem
file left in the cache (`separate_real_mouse.json`). The time-left accuracy at 25 / 50 / 75 % and a 4:00+ song were not run in
this iteration.

## Regression

Renders bit-identical to 451666d: Tune in off, full-width boxes, muted rest, a loop at 50 % (7 of 7). `--rt-bench` (3 x 20 s,
live changes): a box with Keep octaves, a part at 75 % speed, and during a separation: 0 over budget, 0 underruns. Self-tests
(default song, with and without stems): isolate 38/38, loop 97/97, edit, wave, stems 11/11, count-in check 0 failures; on
1235.mp3 only the known loop failure ("both count-ins one beat apart", the same on 451666d; 451666d's isolate widening-warning
failure is gone with the warning). library_check 29/29, focus_check 48/48, ctest 4/4, check-american and check-names pass.

# Iteration 2: the box after the FIFO, the part as the split made it (files in `i2/`)

All runs: private settings, private cache, `--exit-after`. Stems: the app's own separation (the eval excerpts' cache from
`focus_cache.py`; the default test song separated by the app into a private cache, 2453 s under load).

## Responsiveness (F2 / V1 latency)

| | iteration 1 | iteration 2 |
|---|---|---|
| real Ctrl+wheel octave step on a 1 kHz tone, WASAPI loopback, median of 16 (onset 10 % / midpoint 50 % in dB) | 285 / 296 ms | 47.9 / 50.0 ms, 47.2 / 49.8 ms (two runs) |
| real Ctrl+Arrow octave step | 282 / 291 ms | 44.5 / 49.5 ms, 44.2 / 47.9 ms |
| split of the median (live report `stage`, QPC clock): input to the filter / to the callback that plays it / callback to loopback | - | 0.8-3.0 / 6.4-8.1 / 34.4-35.1 ms |
| `--isolate-drag-test` (paced callbacks, 7 kinds): input to the callback that plays the step | ~190 ms | mean 2.2-3.6 ms, max 18.6 ms |

The box is now applied after the render-ahead FIFO and the stretcher (`FocusStage`); the device buffer is two periods. The
30 ms bar is **not met**: on this laptop the path from the callback to the loopback capture alone measured 20-42 ms over all
runs (two 10 ms periods plus the Windows audio engine; this Realtek's shared-mode engine period is 10 ms, IAudioClient3 gives
no smaller one). The reference practice app measured 120 ms onset / 134 ms midpoint on the same rig.

Click checks (`drag_check.py`, what the paced callbacks played vs a dry render): box drag, stereo drag, Hear removed toggled
every step, the spot, wheel, keys, and a box drag with part switches every 15 steps: 0 clicks each. `--rt-bench` (3 x 20 s,
live changes): a box with pan, octaves and fuller (the stage recomputing on every change): mean 0.71 ms, max 4.5 ms per 10 ms
callback; a part at 75 %: max 1.7 ms; during a separation: max 2.8 ms; 0 over budget, 0 underruns.

## Listening through a part (V2)

`v2_parts.json` (the verifier's script): the part is the stem, at most 1.5 x the mix in a bin, the rest under the part's own
loudness. Guitar part on the 13 guitar excerpts, whole range: **+12.36 dB, kept -1.15 dB**, 13 of 13 at >= +8 / -6 (7 at
>= +12 / -3). Correlation of what plays with the app's stem: **72 of 72 parts > 0.99** (min 0.9925, AlbumDB - Karma's
guitar). Hollow Ground's "Other" (digital silence but a blip in its last second) is no longer offered (an empty part).

## The note when stems finish (F3)

`note_check.json`: a real separation of a 30 s excerpt finishing with Tune in open: the status label read "Stems ready:
choose a part under Listen through" in every sample after the stems were ready; the source stayed the mix.

## Layout

At 1600 x 900 a song with all six parts shows Mix + six chips at their full width (Other 41 px, was squeezed to 28 px). At
1280 x 720 the open Refine group stands beside the tuning controls: the waveform, ruler and loop lane stay. No clipping or
overlap in any of 10 states at both sizes (the panel's own report).

## Not changed in iteration 2

The box through the mix computes what 451666d computes (renders of Focus off and full-width boxes bit-identical, 5 of 5
comparable cases with and without stems), so V0 and V1 through the mask are as in iteration 1 / the verifier's numbers:
V1 (verifier's set) 10 of 25 heard boxes at >= 70 % of the oracle's gain (bar 18) and V0 5 of 8 (bar 6): **both still fail**.

## Regression

Self-tests on the default song without stems (isolate 39/39 incl. the new output-stage check, loop 97/97, edit, wave,
count-in 0 failures) and with stems (the same plus stems 11/11); on 1235.mp3 only the known loop failure ("both count-ins
one beat apart", the same on 451666d). ctest 4/4, library_check 29/29, focus_check 48/48, check-american and check-names pass.

# Iteration 3: a tuning step heard at the mixer's next pass, a stereo range that passes in full (files in `i3/`)

All runs: private settings, private cache, `--exit-after`. Stems: the eval excerpts' cache from `focus_cache.py` (the app's
own `--stems-separate` wrote byte-identical stems for musdb "BKS - Too Much", 6 of 6 files); the default test song separated
by the app into a private cache (906 s).

## Responsiveness (F2 / V1 latency)

The verifier's `lat_ours.py` (1 kHz tone, box on it, real Ctrl+wheel / Ctrl+Arrow octave steps by SendInput, WASAPI
loopback on the QPC clock, 16 events per run; onset = 10 %, midpoint = 50 % of the level change in dB). One change to the
harness copy: after bringing the window to the front it clicks the title bar, because the Alt tap it uses to take the
foreground sometimes left the menu bar in menu mode, which swallowed every wheel notch (0 of 16 measured; the same with the
old device layer). `i3/latency/`:

| run | wheel onset / midpoint (max onset) | keys onset / midpoint (max onset) |
|---|---|---|
| quiet 1 | 14.6 / 19.6 ms (20.2) | 19.9 / 24.9 ms (26.9) |
| quiet 2 | 11.6 / 16.6 ms (18.8) | 21.2 / 26.2 ms (29.9) |
| quiet 3 | 10.3 / 15.3 ms (17.4) | (input lost: 1 of 16 measured) |
| under load 1 (the V0 script rendering with the app meanwhile) | 19.7 / 24.7 ms (27.1) | 9.0 / 14.0 ms (19.9) |
| under load 2 | 12.3 / 17.3 ms (21.5) | 9.6 / 14.6 ms (16.7) |
| final build (the commit), quiet 1 / 2 | 10.0 / 15.0 ms (16.1), 21.0 / 26.0 ms (29.5) | 23.7 / 28.7 ms (27.6), 21.0 / 26.0 ms (31.4) |
| same build, old device layer (`RIFFRIDER_AUDIO=portable`) | 33.0 / 37.7 and 40.9 / 44.6 ms | - |

Split (medians): input to the filter 1.0-3.2 ms, to the callback that plays it 4.1-7.3 ms, callback to loopback 1.7-12.2 ms
(was 20-42 ms; the loopback tool's own clock offset moves between two levels about one 10 ms period apart from run to run).
The output never ran dry in these runs (log: late top-ups 0, the buffer held at least the 2 ms margin). A loopback capture
of 45 s of the looping song with a box on while a separation ran: no dropout (`sep_play.json`). Pacing trials
(`pace_trials.md`): a 2 ms wait before each top-up gained about 2 ms but dropped out twice in six runs under load (a timer
wake 10 ms late); a 5 ms margin cost 5-8 ms. The 30 ms bar is met by the median onset and midpoint of every complete run
(onset 9-24 ms, midpoint 14-29 ms); single steps reached 31 ms onset / 36 ms midpoint (the old device layer: medians 33-41 ms).

## The stereo range passes in full (V0)

`v0_ours.json`: the 8 V0 targets with the boxes and the reference practice app's stored measurements (`bar\v0_results.json`,
unchanged), our side measured through the app's own mask: **7 of 8** within 1 dB of the reference's gain or better and
within 2 dB of its kept or better (was 5 of 8): bass 1 +9.46 / -5.63 dB (reference +9.39 / -4.35), bass 2 +10.73 / -5.35
(+6.36 / -4.38); guitar 1 still keeps 2.3 dB less (-6.24 vs -3.91; +14.11 vs +4.20 dB gain). Mean gain +12.02 vs +6.61 dB.
Actions to tune in: 1 drag vs 4-5 controls.

## V1 (the verifier's iteration-2 set of 25 targets, re-measured)

`v1_verifier_set.json`: the heard (0.65 / 0.85) box reaches 70 % of the oracle's gain with kept >= -9 dB on **8 of 25**
(iteration 2: 10 of 25; bar 18): Magistrates (guitar) and James Elder (vocals) dropped below 70 % because the stereo edge
outside the range lets the oracle's narrow ranges keep more, so the oracle's gain rose (16.1 -> 17.2 dB, 9.2 -> 10.9 dB).
The heard boxes' own numbers moved by -1.3 .. +0.2 dB gain and +0.2 .. +2.0 dB kept. **V1 still fails**: on most failing
targets the heard rule's box lies in a region where the target does not stand out (e.g. Harkee: heard 106-411 Hz +0.6 dB,
oracle 679-1358 Hz +12.0 dB), which no mask change answers without guessing where the sound is.

## Listening through a part (V2, unchanged path, re-measured)

`v2_parts.json`: guitar part on the 13 guitar excerpts, whole range: **+12.36 dB, kept -1.15 dB**, 13 of 13 at >= +8 / -6;
74 of 74 parts correlate > 0.99 with the app's stem (min 0.9925); a box narrows the part (in band 0.00 dB, out of band
-34 .. -41 dB).

## Renders (regression)

`ident_nostems.json`, `ident_stems.json`: a fresh 451666d build vs this build, the same private caches (stems: both
`--stems-wait`): Focus never opened, at 75 % in a loop, a box then off, four full-width bands (one muted): **identical, 7 of
7 without stems and 7 of 7 with stems**. Different, as intended: the whole-range box (plays the untouched song, round 13)
and a box with a stereo range (the edge moved outside the range).

## Regression

Self-tests on the default song without stems (isolate 39/39, loop 97/97, edit, wave, count-in 0 failures) and with stems
(the same plus stems 11/11); on 1235.mp3 only the known loop failure ("both count-ins one beat apart"). Click checks
(`drag_check.py` on the paced callbacks, 7 kinds incl. part switches): 0 clicks. `--rt-bench` (3 x 20 s): box with pan,
octaves and fuller max 4.5 ms, a part at 75 % max 1.7 ms, during a separation max 2.3 ms per 10 ms callback; 0 over budget.
ctest 4/4, library_check 29/29, focus_check 48/48, check-american and check-names pass. 15 Focus states at 1600 x 900 and
1280 x 720: no clipping or overlap.
