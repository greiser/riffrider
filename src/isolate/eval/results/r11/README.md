# Round 11 ("iso-trim") iteration 1: results

Builder's own measurements, ours built from a clean build dir (`build/`, r11/iso-trim), the reference b604489 built in its own
detached worktree. Private stems cache with the app's OWN separation of the 13 guitar eval excerpts (round 10 i1's builder
cache, made by the app's separation, which is unchanged since; copied, not regenerated) and of the test song
(`bradsucks_bad_sign.mp3`, separated here: 19 min). Every app run: private settings file, private cache, `--exit-after`.

## With the stems (13 eval excerpts, TRUE stems through the app's own mask, `trim_eval.json`)

| excerpt | S1 gain | S1 kept | (p6) drawn: gain | kept | loss vs S1 | Step back whole | S6 worst edge drag | S6 worst incl. drawn boxes |
|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | +13.66 | -2.42 | +15.43 | -9.54 | -1.77 | yes | -7.71 | -13.27 |
| AlbumDB - Diva | +12.24 | -3.88 | +13.33 | -10.07 | -1.09 | yes | -8.48 | -10.19 |
| AlbumDB - Extraordinary | +16.93 | -2.21 | +17.30 | -8.72 | -0.37 | yes | -6.78 | -8.37 |
| AlbumDB - Great British Summer | +17.35 | -2.89 | +19.95 | -8.72 | -2.61 | yes | -7.74 | -9.48 |
| AlbumDB - It Aint Easy (To Mend A Heart) | +11.72 | -2.29 | +14.40 | -7.33 | -2.68 | yes | -10.26 | -14.42 |
| AlbumDB - Karma | +10.23 | -2.39 | +14.97 | -7.64 | -4.74 | yes | -8.36 | -12.22 |
| AlbumDB - Let The Light In | +15.66 | -3.29 | +17.42 | -10.51 | -1.76 | yes | -9.10 | -15.26 |
| AlbumDB - Magistrates | +17.18 | -2.30 | +18.26 | -6.34 | -1.08 | yes | -8.01 | -10.92 |
| AlbumDB - No More Mr Nice Guy | +19.70 | -2.18 | +25.72 | -7.42 | -6.02 | yes | -6.74 | -10.28 |
| AlbumDB - Take On The Seas | +17.07 | -1.31 | +22.04 | -6.93 | -4.97 | yes | -6.35 | -7.37 |
| MedleyDB - Liz Nelson - Rainfall | +13.67 | -0.38 | +32.85 | -5.07 | -19.18 | yes | -8.30 | -20.07 |
| Surplus Stems - Harkee | +11.73 | -0.35 | +14.36 | -5.68 | -2.63 | yes | -5.17 | -12.47 |
| Surplus Stems - Lunar Yank | +9.74 | -0.36 | +13.98 | -5.93 | -4.24 | yes | -6.04 | -7.60 |

- S1 (the state on opening Isolate, the whole guitar from its stem): mean +14.38 dB, kept -2.02 dB, 13 of 13 at +8 / -6:
  PASS (identical to round 10).
- S3 (the (p6) box DRAWN with the map's mouse handlers, `--isolate-map-drag "LO@PL>HI@PH!"`; 7 of the 13 start on the L
  row, the round 10 sliver case): the region equals the (p6) box on 13 of 13 and gains on every one (smallest gain +0.37
  dB, Extraordinary; bar: lose at most 0.5): PASS. Step back after it: the whole guitar on 13 of 13.
- S4: no numbered spots in the stem view (0 on 13): PASS (spots dropped in this state).
- S6 through the map's handlers (`trim_eval.py`, 14 drags x 13): every drag that moves the full-width box's top or bottom
  edge (straight down / up, a quarter, past the middle, from the L / R rows) keeps -10.26 dB or more. 6 of 182 drags keep
  less than -12 dB, all of them DIAGONAL drags that draw a new box over one half of the stereo field from the border to the
  map's middle row (200 Hz - 3 kHz x L .. C or C .. R): -13.27, -14.42, -12.22, -15.26, -20.07, -12.47. Those are boxes
  the player drew around half of a centered guitar; the readout says "keeps 8-13 % of the separated guitar" for them.
- S6 with REAL mouse input (`iso-trim-s6.ps1`: SendInput after an Alt key press and SetForegroundWindow, 10 drags x 13,
  scored by `trim_s6_score.py`, `trim_s6_real.json`): 127 of 130 keep at least -12 dB; the 3 below are again the
  diagonal "top edge to the middle" box (-13.01, -14.06, -12.10). FAILS the bar as written for drawn half-field boxes;
  passes for every drag that moves the edge (round 10's sliver).
- Texts (`stem_states.json` / `.md`, 28 states x 1600x900 / 1280x720, Karma): no layout problem, no part / lead / rhythm /
  likely / two-guitar words with the stems, no isolation number and no "-0 dB" without them, exactly one separation control
  without the stems, none with them: 0 of 56 with a problem. (Two tool tips with the word "part" in a generic sense, the
  stem switch's and the stereo window's, were reworded after this run.)

## Without the stems

- N1 / N1b: no isolation number from the mix-only estimate is shown anywhere (card, guidance line, readout, title row,
  widening warning; "an octave wider" removed); box 1 and the spots are labeled a guess from the mix. There is no stated
  error to check against the 13 excerpts or the 29 dev windows because no estimate is shown.
- N2 (`trim_n2.json`, real mouse, `sections/audio/1182.mp3`, 2:57, loop 1:00-1:25): "Separate stems" clicked with
  SendInput: separating 0.39 s after the click, the whole guitar from its stem by itself 714 s after it, same loop, no
  reload, 0 spots. With an empty models folder the same click shows the Stems tab, nothing starts or downloads.

## Regression

Self-tests (final build): test song without stems: isolate 63/0, loop 97/0, edit 63/0, wave 23/0; with its stems: isolate
67/0, loop 97/0, edit 63/0, wave 23/0, stems 11/0; `--count-in-check` 339/0; `sections/audio/1235.mp3`: only the two known
pre-existing failures (the isolate widening-warning check, the loop "both count-ins one beat apart" check); ctest
names / settings-migration / file-ops pass, american-english passes after one fix (`check-american`, `check-names`: PASS on
the final tree). `library_check.py` 29/29, `focus_check.py` 48/48. `isocheck/` (`isolate-check.ps1` against b604489, the
test song without stems, `-StemSong sections/audio/1182.mp3` with its stems): every Isolate-off render IDENTICAL (6 cases +
4 fit cases), full-width regions IDENTICAL to the reference build's band (2), every click check CLEAN (detector proven on
injected clicks), live map drags (region, stereo, Hear removed, spot listening, the stem-state box with the stem switch
going off and on) PASS (max 27.7 ms input to audio thread, click-free), `--rt-bench` zero over budget on every case. Its
last case, `stem-mask-null-100`, used `--isolate-null` and failed as an unknown option, as it must now; the case is removed
from the script.
