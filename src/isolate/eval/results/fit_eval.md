# Isolate solo, frequency handles only: guitar eval set (13 excerpts, true stems)

The true guitar and rest (mixture - guitar) through the app's own mask; stereo window off, guitar stem off, rest -40 dB. GRR gain = guitar-to-rest over the plain mix (dB). Retention = guitar energy kept (dB). SI-SDR = processed mix against the true, unprocessed guitar (dB). First and last second skipped. See fit_eval.py.

| method | mean GRR gain | min | max | mean retention | mean SI-SDR |
|---|---|---|---|---|---|
| (a0) ours: Fit to the solo, NO model (listener off; a fresh install) | +11.3 | +5.4 | +31.0 | -11.4 | -8.8 |
| (a0e) ours: the same, models folder EMPTY | +11.3 | +5.4 | +31.0 | -11.4 | -8.8 |
| (a0h) ours: (a0) with its tone-keeping option (Keep harmonics) | +9.9 | +4.0 | +20.4 | -11.1 | -6.6 |
| (a0n) ours: Played notes after the no-model fit | +7.9 | +2.8 | +31.0 | -5.7 | -6.4 |
| (a0p) the previous no-model fit (one learned share, 3a106cc) | +7.5 | -6.8 | +16.8 | -11.6 | -10.4 |
| (a) ours: Fit to the solo, one click, with the guitar listener | +13.4 | +8.2 | +31.0 | -10.5 | -8.1 |
| (a1) ours: its first result (one 2 s piece) | +10.9 | +5.7 | +27.1 | -12.1 | -9.4 |
| (ah) ours: (a) with Keep harmonics | +9.7 | +3.9 | +16.7 | -10.0 | -5.2 |
| (a+) ours: Fit to the solo with Fuller tone | +11.9 | +7.4 | +23.1 | -8.9 | -6.3 |
| (l) ours: Note range after the fit | +3.6 | -0.7 | +17.7 | -2.2 | -5.2 |
| (b) ours: Lead guitar solo preset, excerpt looped | +13.4 | +8.2 | +31.0 | -10.5 | -8.1 |
| (b0) ours: Lead guitar solo preset, no loop | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (c) snap user, <= 10 semitone nudges from the fit | +14.1 | +9.0 | +32.4 | -13.9 | -8.7 |
| (d) frequency-only oracle (reference) | +14.5 | +9.7 | +32.3 | -15.5 | -9.1 |
| (df) frequency-only oracle, band must hold a true played fundamental | +11.3 | +6.5 | +32.3 | -10.8 | -7.4 |
| (e) reference build, Lead guitar solo preset | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (f) plain 200 Hz - 5 kHz band-pass | +1.7 | -5.4 | +4.8 | -2.7 | -6.1 |
| (p) frequency x stereo-position oracle (best rectangle) | +19.6 | +13.4 | +32.4 | -17.3 | -11.2 |
| (p6) the same oracle, boxes that keep at least -6 dB of the guitar | +11.6 | +5.2 | +32.4 | -5.6 | -4.7 |
| (s1) ours: the map's spot 1 clicked, NO model (a fresh install) | +11.8 | +6.5 | +29.7 | -8.7 | -7.2 |
| (s3) ours: the best of the map's spots (up to 3), NO model (a player who tries each) | +11.8 | +6.5 | +29.7 | -8.7 | -7.2 |
| (ss1) ours: the map's spot 1 with the song split (guitar stem) | +12.5 | +7.2 | +29.9 | -8.2 | -6.8 |

| check | result | value |
|---|---|---|
| (a0) mean within 3 dB of (d) | FAIL | +11.33 vs +14.54 dB |
| (a0) mean at least +10 dB | PASS | +11.33 dB |
| (a0) min above +5 dB | PASS | +5.40 dB |
| (a0) beats (e) and (f) by >= 3 dB on >= 11 of 13 | PASS | 11 of 13 |
| (a0) band holds a true played fundamental on >= 11 of 13 | FAIL | 7 of 13 |
| (a0) readout names a true fundamental in the band on >= 11 of 13 | FAIL | 6 of 13 |
| (a0) same band with the models folder empty | PASS | 13 of 13 |
| (a0h) mean retention >= (d)'s | PASS | -11.06 vs -15.48 dB |
| (a0h) mean SI-SDR >= (d)'s | PASS | -6.57 vs -9.07 dB |
| (a0h) mean gain at least +8 dB | PASS | +9.93 dB |
| no-model fit final under 3 s per excerpt | PASS | max 2.40 s |
| no-model fit first handles under 0.5 s per excerpt | PASS | max 0.16 s |
| (a) mean at least +13.0 dB | PASS | +13.35 dB |
| map: no-model mean AUC at least 0.80 (final highlight) | PASS | 0.868 |
| map: no-model AUC at least 0.75 on >= 11 of 13 (final) | PASS | 12 of 13 (min 0.565) |
| map: no-model mean AUC at least 0.80 (first highlight, as shown when ready) | PASS | 0.825 |
| map: no-model AUC at least 0.75 on >= 11 of 13 (first highlight) | PASS | 12 of 13 (min 0.580) |
| map: with stems mean AUC at least 0.90 | PASS | 0.987 (min 0.935) |
| map: guitar highlight ready under 1 s per excerpt (25 s loop) | PASS | max 0.44 s |
| map visibility (no model): guitar-dominant cells painted at least half amber, mean at least 0.70 | PASS | 0.85 (other cells 0.30) |
| map visibility (no model): at least half of the guitar-dominant cells half amber on >= 12 of 13 | PASS | 13 of 13 (min 0.52) |
| map visibility (no model): other cells half amber at most 0.60 on every excerpt (no all-amber map) | PASS | max 0.49 |
| map: no-model PIXEL AUC (amber measured on the whole-window screenshot, fresh load) mean at least 0.78 | PASS | 0.816 (>= 0.75 on 11 of 13, min 0.605) |
| map layout in every state (no model, 1600x900; iteration 8): fresh load with the Bigger map, a box being drawn with the live readout, and with its edge selected (key hint), normal and Bigger: the hint, the readout, the box, the spots, numbers and caption never share space | PASS | 65 of 65 states clear; key hint shown in 26 of 26 edge-selected states, readout in 52 of 52 drawing states |
| map layout (whole window at 1600x900, fresh load, no model): no number over another spot or number, the caption over neither, boxes at least 6 px apart; iteration 7: the caption within 8 px of number 1 and no other number or box within 10 px of being as near, on every excerpt | PASS | 13 of 13 clear |
| (s1) map spot 1, no model: mean at least +11.3 dB (the no-model Fit to the solo of 8d37abd) | PASS | +11.76 dB |
| (s1) mean retention no worse than -9 dB (keeps the tone, iteration 5) | PASS | -8.70 dB (min -11.56) |
| (s1) above +5 dB on >= 12 of 13 | PASS | 13 of 13 (min +6.47 dB) |
| (s1) mean within 3 dB of (p6), the oracle that keeps at least -6 dB | PASS | +11.76 vs +11.56 dB |
| live readout: isolation estimate within 4 dB of the true gain on average (the spots and the (p6) boxes) | PASS | 3.81 dB (spots 3.22 over 23, (p6) 4.85 over 13; spot 1 3.20) |
| every spot isolates (true gain above 0 dB) and none keeps less than -12 dB of the guitar (iteration 6) | PASS | 23 spots: 0 below 0 dB, 0 under -12 dB kept; spots 2 and 3 mean +6.06 dB |
| (a0n) Played notes: band holds a true played fundamental | info | 13 of 13 |
| (a0n) Played notes: readout names a true fundamental in the band | info | 13 of 13 |
| (a0n) Played notes: mean gain / retention / SI-SDR | info | +7.91 / -5.75 / -6.36 dB |
| (a0) vs the previous no-model fit (a0p), mean gain | info | +11.33 vs +7.45 dB |
| map: finished (second pass) per excerpt, max | info | 0.99 s |
| map visibility, the fixed color scale of iteration 2 (no model): guitar / other cells half amber, mean | info | 0.44 / 0.13 (min guitar 0.04, max other 0.92) |
| map visibility with stems: guitar / other cells half amber, mean | info | 0.95 / 0.05 |
| map visibility, 13 s loop 6:19 (no model): guitar / other cells half amber, mean | info | 0.87 / 0.30 |
| map: 13 s loop 6:19, no model, mean AUC with / without the contrast measured against the rest of the excerpt (since iteration 3 it does not weigh the highlight) | info | 0.874 / 0.874 |
| map: 13 s loop, highlight ready / finished, max | info | 0.35 / 0.68 s |
| (p) frequency x stereo oracle vs (d) frequency-only oracle vs (a0), mean gain | info | +19.62 vs +14.54 vs +11.33 dB |
| (p6) oracle that keeps at least -6 dB vs (p) vs (d) vs (a0), mean gain (retention) | info | +11.56 (-5.55) vs +19.62 (-17.26) vs +14.54 vs +11.33 dB |
| map: PIXEL AUC with stems, mean | info | 0.963 (min 0.884) |
| map: spots shown per excerpt (no model) | info | 1 2 1 2 1 2 2 1 2 2 2 2 3 |
| (s1) vs (p), the unrestricted oracle (keeps -17.3 dB) | info | +11.76 vs +19.62 dB |
| (s1) vs (p6), the oracle that keeps at least -6 dB of the guitar | info | +11.76 vs +11.56 dB (gap -0.20) |
| live readout: guitar-kept estimate, mean error (spots / (p6) boxes) | info | 1.49 / 1.84 dB |
| (s1) beats (a0) per excerpt | info | 6 of 13 |
| (s3) best of the spots: mean / above +5 dB / within 3 dB of (p) | info | +11.76 dB / 13 of 13 / gap 7.85 dB |
| map: spot search, max per excerpt | info | 0.050 s |
| listener rows (a, a1, ah, a+, l, b, c, a0p) | info | carried from r7i2/carry_i1.json (code path unchanged; run without --fast to re-measure) |

## No-model fit per track (GRR gain dB / retention dB / SI-SDR dB)

| track | (a0) band | (a0) | (a0h) | (d) band | (d) | (df) band | (df) | (e) | (f) |
|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 185-294 Hz | +6.6 / -4.2 / -4.7 | +6.5 / -4.2 / -4.1 | 185-203 Hz | +11.0 / -7.5 / -4.1 | 185-203 Hz | +11.0 / -7.5 / -4.1 | +0.9 / -3.7 / -9.1 | +1.5 / -2.6 / -5.7 |
| AlbumDB - Diva | 330-349 Hz | +5.4 / -17.6 / -12.3 | +5.0 / -17.2 / -9.0 | 1191-1217 Hz | +13.0 / -19.1 / -10.2 | 247-315 Hz | +6.7 / -11.4 / -11.2 | +2.9 / -2.5 / -7.3 | +2.7 / -2.1 / -6.2 |
| AlbumDB - Extraordinary | 2093-2489 Hz | +11.0 / -15.9 / -14.3 | +11.0 / -15.9 / -14.3 | 2399-2560 Hz | +12.9 / -20.5 / -13.5 | 273-287 Hz | +10.9 / -13.7 / -9.7 | +1.7 / -2.1 / -9.2 | +2.0 / -1.2 / -7.6 |
| AlbumDB - Great British Summer | 1976-2489 Hz | +12.0 / -14.5 / -13.5 | +12.0 / -14.5 / -13.5 | 2168-2314 Hz | +12.9 / -20.2 / -14.1 | 311-334 Hz | +7.4 / -15.6 / -13.8 | +4.3 / -2.4 / -8.5 | +4.4 / -1.6 / -6.5 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 131-220 Hz | +6.9 / -3.1 / -1.0 | +6.9 / -3.1 / -0.5 | 184-205 Hz | +9.7 / -9.7 / -3.7 | 184-205 Hz | +9.7 / -9.7 / -3.7 | -4.2 / -6.3 / -13.5 | -2.7 / -4.5 / -7.9 |
| AlbumDB - Karma | 262-311 Hz | +8.3 / -10.5 / -9.0 | +8.1 / -10.4 / -7.7 | 337-351 Hz | +11.4 / -21.3 / -11.6 | 311-354 Hz | +10.0 / -16.8 / -11.4 | -2.2 / -6.1 / -14.5 | -0.8 / -4.3 / -10.5 |
| AlbumDB - Let The Light In | 2093-2489 Hz | +12.5 / -14.7 / -13.3 | +12.5 / -14.7 / -13.3 | 2314-2451 Hz | +15.1 / -19.1 / -12.7 | 92-115 Hz | +6.5 / -8.3 / -8.8 | -1.0 / -5.9 / -16.1 | -0.7 / -5.0 / -13.5 |
| AlbumDB - Magistrates | 311-349 Hz | +8.2 / -13.6 / -13.1 | +8.0 / -13.5 / -10.9 | 987-994 Hz | +9.7 / -18.3 / -12.1 | 263-291 Hz | +7.8 / -15.0 / -9.5 | +3.2 / -0.7 / -6.5 | +2.9 / -0.5 / -6.6 |
| AlbumDB - No More Mr Nice Guy | 1976-2489 Hz | +13.5 / -10.3 / -10.4 | +13.4 / -10.3 / -10.1 | 2232-2399 Hz | +15.4 / -14.8 / -11.1 | 289-309 Hz | +9.6 / -17.2 / -13.6 | +3.9 / -1.5 / -9.0 | +3.7 / -0.9 / -7.9 |
| AlbumDB - Take On The Seas | 247-349 Hz | +14.0 / -2.7 / 0.4 | +14.0 / -2.7 / 0.6 | 273-287 Hz | +20.2 / -7.1 / -0.4 | 273-287 Hz | +20.2 / -7.1 / -0.4 | +4.6 / -1.5 / -3.8 | +4.6 / -1.2 / -2.6 |
| MedleyDB - Liz Nelson - Rainfall | 87-123 Hz | +31.0 / -7.8 / -2.5 | +20.4 / -7.7 / -0.2 | 69-137 Hz | +32.3 / -4.4 / -1.7 | 69-137 Hz | +32.3 / -4.4 / -1.7 | -6.4 / -7.0 / -12.3 | -5.4 / -5.7 / -7.9 |
| Surplus Stems - Harkee | 698-784 Hz | +11.9 / -16.1 / -11.6 | +7.4 / -14.6 / -1.4 | 867-899 Hz | +13.3 / -19.3 / -11.1 | 184-203 Hz | +8.0 / -9.3 / -5.4 | +5.6 / -3.4 / -1.0 | +4.6 / -2.7 / 2.3 |
| Surplus Stems - Lunar Yank | 294-311 Hz | +6.0 / -16.7 / -9.5 | +4.0 / -15.0 / -0.9 | 860-905 Hz | +12.2 / -19.9 / -11.6 | 311-2469 Hz | +7.0 / -4.9 / -2.7 | +5.8 / -3.9 / -1.3 | +4.8 / -3.2 / 1.5 |

## Played notes and the no-model band

| track | true played fundamentals (share of frames) | in the (a0) band | named by the readout | readout | first / final result (s) | empty models: source |
|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | F2 8% F#2 12% G2 21% G#2 12% A2 15% A#2 21% B2 30% C3 19% C#3 17% E3 13% F3 22% F#3 46% G3 46% G#3 37% | F#3 G3 G#3 | G3 | Loop notes in the band: G3 A3 A#3 C4 D4; overtones of E2 F2 F#2 G2 ... | 0.07 / 1.20 | spectrum |
| AlbumDB - Diva | G#2 15% A2 16% A#2 17% B2 9% C3 12% C#3 18% D3 20% D#3 44% E3 41% F3 40% F#3 13% G3 13% G#3 13% A3 9% B3 11% | none | none | Band on the overtones of E2 F2 A2 A#2 E3 F3 | 0.10 / 1.89 | spectrum |
| AlbumDB - Extraordinary | C3 8% C#3 11% D3 11% D#3 23% E3 22% F3 18% F#3 15% G3 18% G#3 29% A3 25% A#3 42% B3 37% C4 42% C#4 33% D4 21% | none | none | None of the loop's notes or their overtones are in the band | 0.06 / 1.26 | spectrum |
| AlbumDB - Great British Summer | G#2 17% A2 42% A#2 58% B2 44% C3 24% C#3 13% E3 19% F3 16% F#3 24% G3 32% G#3 29% A3 18% B3 13% C#4 12% D#4 9% E4 9% G#4 10% | none | none | None of the loop's notes or their overtones are in the band | 0.07 / 1.14 | spectrum |
| AlbumDB - It Aint Easy (To Mend A Heart) | F#2 9% G2 11% G#2 23% A2 31% A#2 34% B2 19% C3 11% D#3 19% E3 26% F3 40% F#3 42% G3 29% G#3 15% A3 18% A#3 10% C4 9% C#4 11% D4 19% | D#3 E3 F3 F#3 G3 G#3 A3 | E3 F#3 G#3 A3 | Loop notes in the band: D3 E3 F#3 G#3 A3; overtones of E2 F#2 G2 G#2 ... | 0.06 / 1.19 | spectrum |
| AlbumDB - Karma | E2 8% F2 14% F#2 21% G2 19% G#2 18% A2 13% A#2 30% B2 22% C3 14% C#3 23% D3 22% D#3 21% G#3 10% A3 10% A#3 15% B3 19% C4 22% C#4 11% D4 17% D#4 12% | C#4 D4 D#4 | D4 | Loop notes in the band: C4 D4; overtones of F2 G2 C3 D3 | 0.07 / 1.17 | spectrum |
| AlbumDB - Let The Light In | G#2 34% A2 39% A#2 48% B2 24% C3 17% C#3 31% D3 44% D#3 47% E3 22% F3 17% F#3 12% G3 18% | none | none | None of the loop's notes or their overtones are in the band | 0.06 / 1.15 | spectrum |
| AlbumDB - Magistrates | C#3 9% D3 10% D#3 21% E3 27% F3 24% G3 15% A#3 27% B3 45% C4 41% C#4 22% D4 37% D#4 22% E4 13% F4 12% F#4 23% G4 16% | E4 | none | Band on the overtones of E2 G#2 A2 A#2 E3 | 0.06 / 1.25 | spectrum |
| AlbumDB - No More Mr Nice Guy | G2 8% G#2 9% A2 15% A#2 19% B2 13% C3 18% C#3 26% D3 23% D#3 24% E3 13% F3 16% F#3 22% G3 32% G#3 32% A3 19% A#3 11% C#4 9% D4 13% | none | none | Band on the overtones of E4 | 0.06 / 1.19 | spectrum |
| AlbumDB - Take On The Seas | A2 10% A#2 16% B2 10% C3 19% C#3 37% D3 21% F3 9% F#3 12% G3 24% G#3 31% A3 18% C4 47% C#4 67% D4 48% E4 10% F4 18% | C4 C#4 D4 E4 | C#4 | Loop notes in the band: C#4 F4; overtones of E2 F2 F#2 G#2 ... | 0.09 / 1.31 | spectrum |
| MedleyDB - Liz Nelson - Rainfall | F#2 44% G2 60% G#2 51% A2 31% A#2 22% B2 10% C3 15% C#3 24% D3 35% D#3 31% E3 25% F3 9% F#3 12% G3 20% G#3 17% | F#2 G2 G#2 A2 A#2 | G2 A2 | Loop notes in the band: F2 G2 A2 B2 | 0.16 / 2.40 | spectrum |
| Surplus Stems - Harkee | D2 9% F#2 29% G2 40% G#2 45% A2 29% A#2 29% B2 14% C3 16% C#3 25% D3 37% D#3 20% F3 9% F#3 28% G3 24% G#3 20% | none | none | Band on the overtones of A#2 B2 C3 C#3 D3 D#3 F#3 ... | 0.14 / 2.31 | spectrum |
| Surplus Stems - Lunar Yank | D#2 26% E2 32% F2 30% F#2 11% A#2 16% B2 23% C3 16% C#3 20% D3 21% D#3 33% E3 25% F3 32% F#3 21% G3 14% D4 9% D#4 13% | D#4 | D#4 | Loop notes in the band: D#4; overtones of G2 G#2 D3 D#3 | 0.07 / 1.26 | spectrum |

The no-model fit is progressive: the handles first jump to the stereo-coherence guess, then to the learned guitar share's band (first / final result, wall time of the analysis in the app).

## Played notes after the no-model fit (the band on the loop's notes)

| track | band | (a0n) | true fundamentals in the band | named by the readout | readout |
|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 185-294 Hz | +6.6 / -4.2 / -4.7 | F#3 G3 G#3 | G3 | Loop notes in the band: G3 A3 A#3 C4 D4; overtones of E2 F2 F#2 G2 ... |
| AlbumDB - Diva | 196-370 Hz | +3.2 / -5.9 / -9.8 | G#3 A3 B3 | G#3 A3 | Loop notes in the band: G#3 A3; overtones of E2 F2 F#2 G2 ... |
| AlbumDB - Extraordinary | 220-311 Hz | +7.7 / -5.1 / -7.4 | A3 A#3 B3 C4 C#4 D4 | A3 B3 C#4 D4 | Loop notes in the band: A3 B3 C#4 D4; overtones of E2 F2 F#2 A2 ... |
| AlbumDB - Great British Summer | 196-523 Hz | +5.7 / -2.8 / -7.0 | G#3 A3 B3 C#4 D#4 E4 G#4 | G#3 A3 B3 C#4 | Loop notes in the band: G#3 A3 B3 C#4; overtones of E2 F#2 G2 G#2 ... |
| AlbumDB - It Aint Easy (To Mend A Heart) | 131-220 Hz | +6.9 / -3.1 / -1.0 | D#3 E3 F3 F#3 G3 G#3 A3 | E3 F#3 G#3 A3 | Loop notes in the band: D3 E3 F#3 G#3 A3; overtones of E2 F#2 G2 G#2 ... |
| AlbumDB - Karma | 220-370 Hz | +6.3 / -5.6 / -6.9 | A3 A#3 B3 C4 C#4 D4 D#4 | A3 B3 C4 D4 | Loop notes in the band: A3 B3 C4 D4; overtones of E2 F2 G2 A2 ... |
| AlbumDB - Let The Light In | 147-294 Hz | +2.8 / -4.1 / -9.5 | D3 D#3 E3 F3 F#3 G3 | D3 E3 F#3 G3 | Loop notes in the band: D3 E3 F#3 G3 A3 C#4; overtones of E2 F2 F#2 G2 ... |
| AlbumDB - Magistrates | 196-349 Hz | +4.4 / -5.5 / -10.6 | A#3 B3 C4 C#4 D4 D#4 E4 | B3 C4 D4 | Loop notes in the band: G3 A3 B3 C4 D4; overtones of E2 G2 G#2 A2 ... |
| AlbumDB - No More Mr Nice Guy | 220-349 Hz | +3.3 / -9.0 / -15.8 | A3 A#3 C#4 D4 | A3 | Loop notes in the band: A3 B3 E4; overtones of E2 F2 F#2 G2 ... |
| AlbumDB - Take On The Seas | 247-349 Hz | +14.0 / -2.7 / 0.4 | C4 C#4 D4 E4 | C#4 | Loop notes in the band: C#4 F4; overtones of E2 F2 F#2 G#2 ... |
| MedleyDB - Liz Nelson - Rainfall | 87-123 Hz | +31.0 / -7.8 / -2.5 | F#2 G2 G#2 A2 A#2 B2 | G2 A2 B2 | Loop notes in the band: F2 G2 A2 B2 |
| Surplus Stems - Harkee | 175-1397 Hz | +4.8 / -2.1 / 1.7 | F3 F#3 G3 G#3 | F#3 G3 | Loop notes in the band: F#3 G3 A3 B3 D4; overtones of F2 F#2 G2 G#2 ... |
| Surplus Stems - Lunar Yank | 294-311 Hz | +6.0 / -16.7 / -9.5 | D#4 | D#4 | Loop notes in the band: D#4; overtones of G2 G#2 D3 D#3 |

## Solo map legibility per track (ROC AUC of the displayed guitar highlight vs true guitar dominance per cell)

| track | cells shown | guitar-dominant | no model: final / first (ready s) | with stems | 13 s loop: contrast on / off | half amber: guitar / other (fixed scale of i2) | (p) rectangle | (p) | (d) |
|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 981 | 387 | 0.875 / 0.834 (0.44 s) | 0.990 | 0.817 / 0.817 | 0.83 / 0.29 (0.67 / 0.12) | 845-949 Hz, 0.3000..0.9125 | +18.8 / -18.3 / -12.4 | +11.0 / -7.5 / -4.1 |
| AlbumDB - Diva | 1104 | 392 | 0.878 / 0.809 (0.41 s) | 0.993 | 0.899 / 0.899 | 0.86 / 0.30 (0.54 / 0.08) | 306-1918 Hz, -1.0000..-0.5125 | +17.6 / -19.6 / -12.6 | +13.0 / -19.1 / -10.2 |
| AlbumDB - Extraordinary | 939 | 397 | 0.834 / 0.798 (0.40 s) | 0.985 | 0.844 / 0.844 | 0.81 / 0.27 (0.20 / 0.03) | 836-2792 Hz, -1.0000..-0.4000 | +19.5 / -17.9 / -12.8 | +12.9 / -20.5 / -13.5 |
| AlbumDB - Great British Summer | 1012 | 466 | 0.927 / 0.851 (0.38 s) | 0.992 | 0.945 / 0.945 | 0.88 / 0.17 (0.16 / 0.00) | 288-2365 Hz, -1.0000..-0.4375 | +20.3 / -17.0 / -12.0 | +12.9 / -20.2 / -14.1 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 1226 | 379 | 0.565 / 0.580 (0.41 s) | 0.992 | 0.647 / 0.647 | 0.52 / 0.49 (0.37 / 0.19) | 129-183 Hz, 0.7375..0.9250 | +13.7 / -24.0 / -12.5 | +9.7 / -9.7 / -3.7 |
| AlbumDB - Karma | 816 | 63 | 0.932 / 0.832 (0.40 s) | 0.986 | 0.918 / 0.918 | 1.00 / 0.46 (0.60 / 0.05) | 332-358 Hz, 0.0250..0.2000 | +13.4 / -23.3 / -11.8 | +11.4 / -21.3 / -11.6 |
| AlbumDB - Let The Light In | 1000 | 251 | 0.832 / 0.778 (0.40 s) | 0.990 | 0.849 / 0.849 | 0.88 / 0.37 (0.11 / 0.02) | 2248-2905 Hz, -0.8500..-0.2625 | +18.2 / -18.5 / -12.6 | +15.1 / -19.1 / -12.7 |
| AlbumDB - Magistrates | 1026 | 392 | 0.868 / 0.803 (0.41 s) | 0.991 | 0.857 / 0.857 | 0.87 / 0.27 (0.06 / 0.00) | 918-1061 Hz, 0.5500..0.9500 | +22.8 / -16.4 / -13.0 | +9.7 / -18.3 / -12.1 |
| AlbumDB - No More Mr Nice Guy | 791 | 313 | 0.904 / 0.850 (0.41 s) | 0.935 | 0.857 / 0.857 | 0.90 / 0.24 (0.42 / 0.05) | 1406-1572 Hz, 0.1500..0.6375 | +22.3 / -14.8 / -11.1 | +15.4 / -14.8 / -11.1 |
| AlbumDB - Take On The Seas | 817 | 295 | 0.906 / 0.908 (0.41 s) | 0.996 | 0.910 / 0.910 | 0.89 / 0.28 (0.04 / 0.00) | 268-292 Hz, -0.5250..-0.1875 | +20.6 / -14.0 / -8.4 | +20.2 / -7.1 / -0.4 |
| MedleyDB - Liz Nelson - Rainfall | 709 | 96 | 0.852 / 0.860 (0.41 s) | 0.997 | 0.895 / 0.895 | 0.85 / 0.45 (0.62 / 0.08) | 68-118 Hz, -0.1250..0.1375 | +32.4 / -5.1 / -2.6 | +32.3 / -4.4 / -1.7 |
| Surplus Stems - Harkee | 768 | 227 | 0.948 / 0.861 (0.41 s) | 0.991 | 0.960 / 0.960 | 0.97 / 0.30 (0.93 / 0.18) | 718-806 Hz, -0.0375..0.0500 | +15.4 / -17.0 / -11.3 | +13.3 / -19.3 / -11.1 |
| Surplus Stems - Lunar Yank | 1418 | 1197 | 0.956 / 0.955 (0.43 s) | 1.000 | 0.959 / 0.959 | 0.70 / 0.00 (0.99 / 0.92) | 97-467 Hz, -1.0000..-0.6000 | +20.0 / -18.6 / -12.5 | +12.2 / -19.9 / -11.6 |

The app's cells agree with the ones recomputed here to within 3.9e-06 of the loudest cell (largest difference over all tracks).

## The map's numbered spots per track (GRR gain dB / retention dB / SI-SDR dB; est = the map's own estimate of the gain)

| track | spot 1 | (s1) | spot 2 | spot 2 | spot 3 | spot 3 | (ss1) with stems | (p) | (p6) box (est = the readout) | (p6) |
|---|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 165-906 Hz, 0.1200..0.7600 (est +7.3) | +9.0 / -7.3 / -5.8 | - | - | - | - | 208-1568 Hz, 0.1200..0.8400: +9.5 / -7.4 / -6.3 | +18.8 / -18.3 / -12.4 | 170-209 Hz, -0.5875..0.6250 (est +7.2, keeps -5.5) | +10.0 / -5.8 / -3.5 |
| AlbumDB - Diva | 208-539 Hz, -1.0000..-0.1200 (est +7.1) | +8.9 / -9.1 / -8.5 | 180-1438 Hz, 0.0400..0.9200 (est +3.4) | +3.1 / -7.7 / -11.4 | - | - | 180-1438 Hz, -1.0000..-0.2000: +9.9 / -9.2 / -7.8 | +17.6 / -19.6 / -12.6 | 147-490 Hz, -1.0000..-0.0500 (est +3.7, keeps -5.7) | +6.1 / -5.5 / -6.1 |
| AlbumDB - Extraordinary | 233-302 Hz, -0.5200..0.2800 (est +6.0) | +8.5 / -6.4 / -7.4 | - | - | - | - | 220-1760 Hz, -1.0000..-0.1200: +11.6 / -9.0 / -7.8 | +19.5 / -17.9 / -12.8 | 228-312 Hz, -1.0000..0.8000 (est +5.2, keeps -6.7) | +8.2 / -5.4 / -7.4 |
| AlbumDB - Great British Summer | 349-2489 Hz, -1.0000..-0.2000 (est +11.7) | +14.8 / -10.6 / -9.0 | 302-2418 Hz, -0.0400..0.9200 (est +4.4) | +2.4 / -6.5 / -13.4 | - | - | 226-1812 Hz, -1.0000..-0.1200: +11.8 / -8.5 / -7.9 | +20.3 / -17.0 / -12.0 | 196-1421 Hz, -1.0000..-0.0625 (est +6.4, keeps -4.4) | +9.7 / -5.6 / -5.6 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 143-185 Hz, 0.0400..0.9200 (est +11.3) | +6.5 / -9.5 / -7.4 | - | - | - | - | 160-208 Hz, -0.4400..0.0400: +10.1 / -8.1 / -6.2 | +13.7 / -24.0 / -12.5 | 169-210 Hz, -0.5875..0.9375 (est +8.1, keeps -6.2) | +9.1 / -5.7 / -2.0 |
| AlbumDB - Karma | 254-302 Hz, -1.0000..0.5200 (est +10.4) | +7.2 / -10.7 / -8.8 | 165-226 Hz, -1.0000..0.4400 (est +6.4) | +3.9 / -6.6 / -9.4 | - | - | 247-330 Hz, -0.5200..0.2000: +7.4 / -7.8 / -8.4 | +13.4 / -23.3 / -11.8 | 217-362 Hz, -0.4375..0.9000 (est +8.9, keeps -2.6) | +6.2 / -5.4 / -6.6 |
| AlbumDB - Let The Light In | 1760-3047 Hz, -0.7600..0.6000 (est +10.0) | +9.6 / -11.6 / -13.0 | 233-302 Hz, -0.3600..0.8400 (est +7.5) | +1.7 / -11.5 / -17.1 | - | - | 92-123 Hz, -1.0000..0.0400: +7.2 / -8.8 / -8.4 | +18.2 / -18.5 / -12.6 | 95-135 Hz, -1.0000..0.9000 (est -3.0, keeps -13.0) | +5.2 / -5.7 / -8.6 |
| AlbumDB - Magistrates | 233-698 Hz, 0.1200..0.8400 (est +6.9) | +12.4 / -5.9 / -4.8 | - | - | - | - | 226-1760 Hz, 0.2800..0.8400: +15.2 / -7.4 / -5.6 | +22.8 / -16.4 / -13.0 | 247-1046 Hz, 0.1625..0.7375 (est +6.4, keeps -8.5) | +14.2 / -5.5 / -3.6 |
| AlbumDB - No More Mr Nice Guy | 185-302 Hz, 0.0400..0.6800 (est +8.9) | +10.8 / -8.1 / -8.4 | 1077-2876 Hz, -1.0000..0.5200 (est +5.0) | +8.9 / -3.5 / -6.9 | - | - | 1760-2876 Hz, -0.6800..0.6800: +11.5 / -7.8 / -9.3 | +22.3 / -14.8 / -11.1 | 1636-4213 Hz, -0.7125..0.4250 (est +6.2, keeps -8.5) | +10.7 / -5.8 / -7.7 |
| AlbumDB - Take On The Seas | 254-302 Hz, -0.5200..-0.1200 (est +11.5) | +18.8 / -10.1 / -6.9 | 226-1523 Hz, 0.0400..0.6800 (est +5.5) | +8.0 / -5.8 / -5.7 | - | - | 254-302 Hz, -0.6000..-0.0400: +18.2 / -8.0 / -5.0 | +20.6 / -14.0 / -8.4 | 268-292 Hz, -0.5375..0.8125 (est +9.7, keeps -6.1) | +20.0 / -5.5 / -0.3 |
| MedleyDB - Liz Nelson - Rainfall | 92-117 Hz, -0.2000..0.0400 (est +28.3) | +29.7 / -9.7 / -2.8 | 131-185 Hz, -0.1200..0.1200 (est +15.4) | +22.5 / -8.8 / -4.9 | - | - | 92-117 Hz, -0.2000..0.2000: +29.9 / -9.4 / -2.8 | +32.4 / -5.1 / -2.6 | 76-116 Hz, -0.1250..0.1375 (est +25.1, keeps -5.2) | +32.4 / -5.1 / -2.6 |
| Surplus Stems - Harkee | 349-932 Hz, -0.1200..0.1200 (est +8.7) | +8.4 / -6.7 / -5.1 | 165-269 Hz, -0.1200..0.1200 (est +3.5) | +3.0 / -5.5 / -4.0 | - | - | 659-1865 Hz, -0.1200..0.1200: +11.3 / -7.6 / -6.1 | +15.4 / -17.0 / -11.3 | 358-2505 Hz, -0.0500..0.0500 (est +7.7, keeps -9.1) | +11.0 / -5.7 / -2.8 |
| Surplus Stems - Lunar Yank | 605-3729 Hz, full width (est +16.2) | +8.4 / -7.4 / -6.2 | 233-480 Hz, -1.0000..0.9200 (est +9.6) | +4.6 / -5.9 / -4.3 | 160-208 Hz, -1.0000..0.8400 (est +5.4) | +2.6 / -7.3 / -3.7 | 508-2637 Hz, full width: +8.4 / -7.6 / -6.3 | +20.0 / -18.6 / -12.5 | 353-2460 Hz, full width (est +14.0, keeps -6.1) | +7.5 / -5.6 / -3.8 |

## With the guitar listener per track (GRR gain dB / retention dB / SI-SDR dB)

| track | fit band | (a) | (a1) | (ah) | (c) | first / final (s) | pieces | notes in the band |
|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | F3 to G#3, 3 semitones (175-208 Hz) | +10.6 / -6.6 / -3.6 | +6.7 / -12.3 / -9.1 | +9.3 / -6.5 / -2.8 | +11.0 / -10.9 / -4.0 | 5.4 / 12.7 | 4 | Loop notes in the band: F3 G3; overtones of G2 |
| AlbumDB - Diva | D6 to D#6, 1 semitone (1175-1245 Hz) | +12.2 / -15.6 / -10.8 | +5.7 / -14.7 / -12.9 | +10.1 / -15.2 / -8.4 | +12.2 / -15.6 / -10.8 | 5.3 / 12.7 | 4 | Band on the overtones of B3 G#4 |
| AlbumDB - Extraordinary | C7 to F7, 5 semitones (2093-2794 Hz) | +11.5 / -13.5 / -13.4 | +10.6 / -10.9 / -8.3 | +11.5 / -13.5 / -13.4 | +12.7 / -17.8 / -13.7 | 5.2 / 15.2 | 5 | None of the loop's notes or their overtones are in the band |
| AlbumDB - Great British Summer | B6 to D#7, 4 semitones (1976-2489 Hz) | +12.0 / -14.5 / -13.5 | +8.9 / -19.6 / -14.5 | +10.7 / -13.9 / -9.1 | +12.7 / -15.0 / -13.4 | 5.2 / 15.1 | 5 | Band on the overtones of E4 G#4 B4 |
| AlbumDB - It Aint Easy (To Mend A Heart) | D#3 to A#3, 7 semitones (156-233 Hz) | +8.5 / -3.2 / -0.8 | +7.5 / -9.2 / -4.6 | +7.8 / -3.2 / 0.2 | +9.6 / -9.8 / -3.3 | 5.3 / 17.5 | 6 | Loop notes in the band: E3 F#3 G3 A3; overtones of G2 G#2 A2 A#2 |
| AlbumDB - Karma | D#4 to F4, 2 semitones (311-349 Hz) | +9.6 / -18.0 / -11.3 | +8.8 / -11.2 / -10.0 | +3.9 / -15.4 / -6.5 | +10.8 / -21.5 / -11.4 | 5.3 / 12.7 | 4 | Loop notes in the band: E4; overtones of A2 E3 F3 |
| AlbumDB - Let The Light In | C#7 to F7, 4 semitones (2217-2794 Hz) | +14.3 / -12.9 / -11.7 | +14.4 / -19.6 / -12.5 | +11.7 / -12.9 / -11.6 | +14.7 / -16.1 / -12.1 | 5.2 / 12.6 | 4 | Band on the overtones of F#4 B4 F#5 |
| AlbumDB - Magistrates | B3 to F4, 6 semitones (247-349 Hz) | +8.2 / -6.6 / -8.3 | +8.2 / -13.6 / -13.1 | +7.2 / -6.3 / -6.3 | +9.0 / -11.1 / -9.8 | 5.4 / 12.8 | 4 | Loop notes in the band: B3 C4 D4 E4; overtones of C3 D3 E3 F3 |
| AlbumDB - No More Mr Nice Guy | C7 to E7, 4 semitones (2093-2637 Hz) | +14.4 / -10.0 / -9.8 | +13.8 / -9.3 / -9.8 | +12.9 / -9.8 / -8.0 | +15.1 / -12.7 / -10.8 | 5.2 / 15.0 | 5 | Band on the overtones of G4 A4 B4 D5 |
| AlbumDB - Take On The Seas | B3 to D4, 3 semitones (247-294 Hz) | +18.8 / -3.6 / -0.3 | +9.0 / -10.7 / -9.9 | +16.7 / -3.6 / -0.1 | +19.6 / -4.8 / -0.3 | 5.2 / 12.6 | 4 | Loop notes in the band: C#4; overtones of C#3 |
| MedleyDB - Liz Nelson - Rainfall | F2 to E3, 11 semitones (87-165 Hz) | +31.0 / -5.3 / -0.2 | +27.1 / -2.9 / 1.1 | +12.9 / -5.1 / 2.0 | +32.4 / -4.7 / -1.9 | 5.2 / 15.0 | 5 | Loop notes in the band: F2 G2 A2 C3 D3 E3 |
| Surplus Stems - Harkee | G#5 to A#5, 2 semitones (831-932 Hz) | +12.1 / -15.2 / -11.8 | +9.5 / -7.4 / -6.0 | +5.4 / -13.6 / -1.5 | +12.4 / -23.8 / -9.4 | 5.3 / 17.5 | 6 | Band on the overtones of C#3 D3 D#3 F#3 A3 |
| Surplus Stems - Lunar Yank | F5 to C#6, 8 semitones (698-1109 Hz) | +10.4 / -11.4 / -9.8 | +11.6 / -16.4 / -12.2 | +6.6 / -10.6 / -2.0 | +11.6 / -16.4 / -12.2 | 5.3 / 17.5 | 6 | Band on the overtones of B2 C#3 D3 E3 F#3 G3 A3 ... |

## Contrast against the rest of the song, on the 10 full AlbumDB songs (no model; ROC AUC vs true guitar dominance per cell)

Loop = the excerpt (25 s) or a 13 s loop inside it (6-19 s of the excerpt); outside = the rest of the full song. share = the learned share alone (what the map ranks by since iteration 3); i2 = the share weighted by the contrast as iteration 2 did (x10^(clip(c, 0, 6) / 60), at most x1.26); x2 = a stronger weight (clip 0..9 dB, /30, at most x2); contrast = the contrast alone; shown = the displayed highlight; louder = share of the visible cells at least 6 dB louder in the loop (what Louder here hatches), of them guitar = how many of those are guitar-dominant (against guitar = all visible cells).

| song | loop | share | i2 | x2 | contrast alone | shown | louder cells | of them guitar | guitar |
|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - Extraordinary | 25 s | 0.813 | 0.806 | 0.794 | 0.365 | 0.813 | 0.02 | 0.61 | 0.42 |
| AlbumDB - Extraordinary | 13 s | 0.836 | 0.832 | 0.821 | 0.337 | 0.836 | 0.01 | 0.20 | 0.39 |
| AlbumDB - No More Mr Nice Guy | 25 s | 0.891 | 0.889 | 0.880 | 0.320 | 0.891 | 0.01 | 0.56 | 0.40 |
| AlbumDB - No More Mr Nice Guy | 13 s | 0.867 | 0.869 | 0.867 | 0.446 | 0.867 | 0.01 | 0.57 | 0.25 |
| AlbumDB - Karma | 25 s | 0.906 | 0.908 | 0.909 | 0.304 | 0.906 | 0.00 | 0.67 | 0.08 |
| AlbumDB - Karma | 13 s | 0.915 | 0.914 | 0.913 | 0.249 | 0.915 | 0.00 | 0.00 | 0.09 |
| AlbumDB - Magistrates | 25 s | 0.838 | 0.837 | 0.835 | 0.411 | 0.838 | 0.02 | 0.74 | 0.38 |
| AlbumDB - Magistrates | 13 s | 0.865 | 0.863 | 0.859 | 0.449 | 0.865 | 0.01 | 0.83 | 0.39 |
| AlbumDB - Diva | 25 s | 0.857 | 0.855 | 0.846 | 0.426 | 0.857 | 0.02 | 0.33 | 0.36 |
| AlbumDB - Diva | 13 s | 0.891 | 0.890 | 0.885 | 0.448 | 0.891 | 0.01 | 0.67 | 0.37 |
| AlbumDB - Let The Light In | 25 s | 0.816 | 0.809 | 0.804 | 0.326 | 0.816 | 0.02 | 0.15 | 0.25 |
| AlbumDB - Let The Light In | 13 s | 0.839 | 0.836 | 0.832 | 0.379 | 0.839 | 0.01 | 0.50 | 0.25 |
| AlbumDB - Take On The Seas | 25 s | 0.900 | 0.903 | 0.902 | 0.413 | 0.900 | 0.02 | 0.85 | 0.36 |
| AlbumDB - Take On The Seas | 13 s | 0.912 | 0.912 | 0.911 | 0.435 | 0.912 | 0.02 | 0.50 | 0.36 |
| AlbumDB - An Evening To Myself | 25 s | 0.869 | 0.868 | 0.857 | 0.456 | 0.869 | 0.03 | 0.61 | 0.39 |
| AlbumDB - An Evening To Myself | 13 s | 0.819 | 0.815 | 0.803 | 0.466 | 0.819 | 0.03 | 0.37 | 0.37 |
| AlbumDB - Great British Summer | 25 s | 0.921 | 0.922 | 0.921 | 0.475 | 0.921 | 0.02 | 1.00 | 0.46 |
| AlbumDB - Great British Summer | 13 s | 0.941 | 0.941 | 0.941 | 0.473 | 0.941 | 0.01 | 1.00 | 0.46 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 25 s | 0.553 | 0.550 | 0.550 | 0.500 | 0.553 | 0.08 | 0.42 | 0.31 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 13 s | 0.634 | 0.623 | 0.604 | 0.406 | 0.634 | 0.10 | 0.15 | 0.24 |
| **mean** | 25 s | 0.836 | 0.835 | 0.830 | 0.399 | 0.836 | 0.02 | 0.59 | 0.34 |
| **mean** | 13 s | 0.852 | 0.850 | 0.844 | 0.409 | 0.852 | 0.02 | 0.48 | 0.32 |
