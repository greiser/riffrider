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
