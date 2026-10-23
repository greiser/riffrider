# Isolate solo, frequency handles only: guitar eval set (13 excerpts, true stems)

The true guitar and rest (mixture - guitar) through the app's own mask; stereo window off, guitar stem off, rest -40 dB. GRR gain = guitar-to-rest over the plain mix (dB). Retention = guitar energy kept (dB). SI-SDR = processed mix against the true, unprocessed guitar (dB). First and last second skipped. See fit_eval.py.

| method | mean GRR gain | min | max | mean retention | mean SI-SDR |
|---|---|---|---|---|---|
| (a0) ours: Fit to the solo, NO model (listener off; a fresh install) | +7.5 | -6.8 | +16.8 | -11.6 | -10.4 |
| (a0e) ours: the same, models folder EMPTY | +7.5 | -6.8 | +16.8 | -11.6 | -10.4 |
| (a0h) ours: (a0) with its tone-keeping option (Keep harmonics) | +6.7 | -4.8 | +13.8 | -11.1 | -7.8 |
| (a0n) ours: Played notes after the no-model fit | +5.3 | -6.8 | +16.4 | -7.7 | -8.0 |
| (a0p) the previous no-model fit (stereo-coherence proxy, 1c91529) | +7.4 | -7.6 | +13.5 | -13.7 | -11.5 |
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
| (e) previous build, Lead guitar solo preset | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (f) plain 200 Hz - 5 kHz band-pass | +1.7 | -5.4 | +4.8 | -2.7 | -6.1 |

| check | result | value |
|---|---|---|
| (a0) mean within 3 dB of (d) | FAIL | +7.45 vs +14.54 dB |
| (a0) mean at least +10 dB | FAIL | +7.45 dB |
| (a0) min above +5 dB | FAIL | -6.75 dB |
| (a0) beats (e) and (f) by >= 3 dB on >= 11 of 13 | FAIL | 10 of 13 |
| (a0) band holds a true played fundamental on >= 11 of 13 | FAIL | 6 of 13 |
| (a0) readout names a true fundamental in the band on >= 11 of 13 | FAIL | 6 of 13 |
| (a0) same band with the models folder empty | PASS | 13 of 13 |
| (a0h) mean retention >= (d)'s | PASS | -11.09 vs -15.48 dB |
| (a0h) mean SI-SDR >= (d)'s | PASS | -7.75 vs -9.07 dB |
| (a0h) mean gain at least +8 dB | FAIL | +6.65 dB |
| no-model fit final under 3 s per excerpt | PASS | max 1.22 s |
| no-model fit first handles under 0.5 s per excerpt | PASS | max 0.14 s |
| (a) mean at least +13.0 dB | PASS | +13.35 dB |
| (a0n) Played notes: band holds a true played fundamental | info | 11 of 13 |
| (a0n) Played notes: readout names a true fundamental in the band | info | 11 of 13 |
| (a0n) Played notes: mean gain / retention / SI-SDR | info | +5.25 / -7.67 / -8.04 dB |
| (a0) vs the previous no-model fit (a0p), mean gain | info | +7.45 vs +7.38 dB |

## No-model fit per track (GRR gain dB / retention dB / SI-SDR dB)

| track | (a0) band | (a0) | (a0h) | (d) band | (d) | (df) band | (df) | (e) | (f) |
|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 175-220 Hz | +9.0 / -5.5 / -4.1 | +7.8 / -5.3 / -2.8 | 185-203 Hz | +11.0 / -7.5 / -4.1 | 185-203 Hz | +11.0 / -7.5 / -4.1 | +0.9 / -3.7 / -9.1 | +1.5 / -2.6 / -5.7 |
| AlbumDB - Diva | 175-233 Hz | +0.8 / -9.6 / -13.1 | +0.7 / -9.2 / -10.3 | 1191-1217 Hz | +13.0 / -19.1 / -10.2 | 247-315 Hz | +6.7 / -11.4 / -11.2 | +2.9 / -2.5 / -7.3 | +2.7 / -2.1 / -6.2 |
| AlbumDB - Extraordinary | 2093-2489 Hz | +11.0 / -15.9 / -14.3 | +11.0 / -15.9 / -14.3 | 2399-2560 Hz | +12.9 / -20.5 / -13.5 | 273-287 Hz | +10.9 / -13.7 / -9.7 | +1.7 / -2.1 / -9.2 | +2.0 / -1.2 / -7.6 |
| AlbumDB - Great British Summer | 1976-2489 Hz | +12.0 / -14.5 / -13.5 | +12.0 / -14.5 / -13.5 | 2168-2314 Hz | +12.9 / -20.2 / -14.1 | 311-334 Hz | +7.4 / -15.6 / -13.8 | +4.3 / -2.4 / -8.5 | +4.4 / -1.6 / -6.5 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 147-220 Hz | +7.6 / -3.3 / -1.4 | +6.9 / -3.2 / -0.3 | 184-205 Hz | +9.7 / -9.7 / -3.7 | 184-205 Hz | +9.7 / -9.7 / -3.7 | -4.2 / -6.3 / -13.5 | -2.7 / -4.5 / -7.9 |
| AlbumDB - Karma | 220-349 Hz | +6.1 / -5.8 / -7.1 | +5.5 / -5.6 / -5.6 | 337-351 Hz | +11.4 / -21.3 / -11.6 | 311-354 Hz | +10.0 / -16.8 / -11.4 | -2.2 / -6.1 / -14.5 | -0.8 / -4.3 / -10.5 |
| AlbumDB - Let The Light In | 2093-2489 Hz | +12.5 / -14.7 / -13.3 | +12.5 / -14.7 / -13.3 | 2314-2451 Hz | +15.1 / -19.1 / -12.7 | 92-115 Hz | +6.5 / -8.3 / -8.8 | -1.0 / -5.9 / -16.1 | -0.7 / -5.0 / -13.5 |
| AlbumDB - Magistrates | 2217-2489 Hz | +7.1 / -18.5 / -17.6 | +4.8 / -17.0 / -11.8 | 987-994 Hz | +9.7 / -18.3 / -12.1 | 263-291 Hz | +7.8 / -15.0 / -9.5 | +3.2 / -0.7 / -6.5 | +2.9 / -0.5 / -6.6 |
| AlbumDB - No More Mr Nice Guy | 277-311 Hz | +9.0 / -13.8 / -14.2 | +5.1 / -12.8 / -10.8 | 2232-2399 Hz | +15.4 / -14.8 / -11.1 | 289-309 Hz | +9.6 / -17.2 / -13.6 | +3.9 / -1.5 / -9.0 | +3.7 / -0.9 / -7.9 |
| AlbumDB - Take On The Seas | 247-311 Hz | +16.8 / -3.2 / -0.4 | +13.8 / -3.1 / 0.5 | 273-287 Hz | +20.2 / -7.1 / -0.4 | 273-287 Hz | +20.2 / -7.1 / -0.4 | +4.6 / -1.5 / -3.8 | +4.6 / -1.2 / -2.6 |
| MedleyDB - Liz Nelson - Rainfall | 220-262 Hz | -6.8 / -19.6 / -14.8 | -4.8 / -16.8 / -6.0 | 69-137 Hz | +32.3 / -4.4 / -1.7 | 69-137 Hz | +32.3 / -4.4 / -1.7 | -6.4 / -7.0 / -12.3 | -5.4 / -5.7 / -7.9 |
| Surplus Stems - Harkee | 262-349 Hz | +2.4 / -11.2 / -9.0 | +2.0 / -10.4 / -2.2 | 867-899 Hz | +13.3 / -19.3 / -11.1 | 184-203 Hz | +8.0 / -9.3 / -5.4 | +5.6 / -3.4 / -1.0 | +4.6 / -2.7 / 2.3 |
| Surplus Stems - Lunar Yank | 1865-2489 Hz | +9.3 / -15.8 / -12.7 | +9.1 / -15.5 / -10.3 | 860-905 Hz | +12.2 / -19.9 / -11.6 | 311-2469 Hz | +7.0 / -4.9 / -2.7 | +5.8 / -3.9 / -1.3 | +4.8 / -3.2 / 1.5 |

## Played notes and the no-model band

| track | true played fundamentals (share of frames) | in the (a0) band | named by the readout | readout | first / final result (s) | empty models: source |
|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | F2 8% F#2 12% G2 21% G#2 12% A2 15% A#2 21% B2 30% C3 19% C#3 17% E3 13% F3 22% F#3 46% G3 46% G#3 37% | F3 F#3 G3 G#3 | F3 G3 | Loop notes in the band: F3 G3 A3; overtones of F2 F#2 G2 A2 | 0.09 / 1.19 | spectrum |
| AlbumDB - Diva | G#2 15% A2 16% A#2 17% B2 9% C3 12% C#3 18% D3 20% D#3 44% E3 41% F3 40% F#3 13% G3 13% G#3 13% A3 9% B3 11% | F3 F#3 G3 G#3 A3 | F3 F#3 G3 G#3 A3 | Loop notes in the band: F3 F#3 G3 G#3 A3; overtones of G#2 A2 A#2 | 0.09 / 1.16 | spectrum |
| AlbumDB - Extraordinary | C3 8% C#3 11% D3 11% D#3 23% E3 22% F3 18% F#3 15% G3 18% G#3 29% A3 25% A#3 42% B3 37% C4 42% C#4 33% D4 21% | none | none | None of the loop's notes or their overtones are in the band | 0.09 / 1.16 | spectrum |
| AlbumDB - Great British Summer | G#2 17% A2 42% A#2 58% B2 44% C3 24% C#3 13% E3 19% F3 16% F#3 24% G3 32% G#3 29% A3 18% B3 13% C#4 12% D#4 9% E4 9% G#4 10% | none | none | None of the loop's notes or their overtones are in the band | 0.09 / 1.16 | spectrum |
| AlbumDB - It Aint Easy (To Mend A Heart) | F#2 9% G2 11% G#2 23% A2 31% A#2 34% B2 19% C3 11% D#3 19% E3 26% F3 40% F#3 42% G3 29% G#3 15% A3 18% A#3 10% C4 9% C#4 11% D4 19% | D#3 E3 F3 F#3 G3 G#3 A3 | E3 F#3 G#3 A3 | Loop notes in the band: D3 E3 F#3 G#3 A3; overtones of E2 F#2 G2 G#2 ... | 0.09 / 1.16 | spectrum |
| AlbumDB - Karma | E2 8% F2 14% F#2 21% G2 19% G#2 18% A2 13% A#2 30% B2 22% C3 14% C#3 23% D3 22% D#3 21% G#3 10% A3 10% A#3 15% B3 19% C4 22% C#4 11% D4 17% D#4 12% | A3 A#3 B3 C4 C#4 D4 D#4 | A3 B3 C4 D4 | Loop notes in the band: A3 B3 C4 D4; overtones of G2 A#2 B2 C3 ... | 0.10 / 1.17 | spectrum |
| AlbumDB - Let The Light In | G#2 34% A2 39% A#2 48% B2 24% C3 17% C#3 31% D3 44% D#3 47% E3 22% F3 17% F#3 12% G3 18% | none | none | None of the loop's notes or their overtones are in the band | 0.09 / 1.16 | spectrum |
| AlbumDB - Magistrates | C#3 9% D3 10% D#3 21% E3 27% F3 24% G3 15% A#3 27% B3 45% C4 41% C#4 22% D4 37% D#4 22% E4 13% F4 12% F#4 23% G4 16% | none | none | Band on the overtones of F#4 G4 D5 | 0.09 / 1.15 | spectrum |
| AlbumDB - No More Mr Nice Guy | G2 8% G#2 9% A2 15% A#2 19% B2 13% C3 18% C#3 26% D3 23% D#3 24% E3 13% F3 16% F#3 22% G3 32% G#3 32% A3 19% A#3 11% C#4 9% D4 13% | C#4 D4 | D4 | Loop notes in the band: D4; overtones of F#2 G2 G#2 C#3 ... | 0.10 / 1.16 | spectrum |
| AlbumDB - Take On The Seas | A2 10% A#2 16% B2 10% C3 19% C#3 37% D3 21% F3 9% F#3 12% G3 24% G#3 31% A3 18% C4 47% C#4 67% D4 48% E4 10% F4 18% | C4 C#4 D4 | C4 C#4 | Loop notes in the band: C4 C#4; overtones of F#2 G#2 C#3 D#3 | 0.09 / 1.16 | spectrum |
| MedleyDB - Liz Nelson - Rainfall | F#2 44% G2 60% G#2 51% A2 31% A#2 22% B2 10% C3 15% C#3 24% D3 35% D#3 31% E3 25% F3 9% F#3 12% G3 20% G#3 17% | none | none | Loop notes in the band: A3 B3 C4; overtones of A2 C3 | 0.09 / 1.15 | spectrum |
| Surplus Stems - Harkee | D2 9% F#2 29% G2 40% G#2 45% A2 29% A#2 29% B2 14% C3 16% C#3 25% D3 37% D#3 20% F3 9% F#3 28% G3 24% G#3 20% | none | none | Loop notes in the band: C4 D4 E4; overtones of F2 G2 A2 A#2 ... | 0.14 / 1.22 | spectrum |
| Surplus Stems - Lunar Yank | D#2 26% E2 32% F2 30% F#2 11% A#2 16% B2 23% C3 16% C#3 20% D3 21% D#3 33% E3 25% F3 32% F#3 21% G3 14% D4 9% D#4 13% | none | none | Band on the overtones of D#4 | 0.09 / 1.18 | spectrum |

The no-model fit is progressive: the handles first jump to the stereo-coherence guess, then to the learned guitar share's band (first / final result, wall time of the analysis in the app).

## Played notes after the no-model fit (the band on the loop's notes)

| track | band | (a0n) | true fundamentals in the band | named by the readout | readout |
|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 175-220 Hz | +9.0 / -5.5 / -4.1 | F3 F#3 G3 G#3 | F3 G3 | Loop notes in the band: F3 G3 A3; overtones of F2 F#2 G2 A2 |
| AlbumDB - Diva | 175-233 Hz | +0.8 / -9.6 / -13.1 | F3 F#3 G3 G#3 A3 | F3 F#3 G3 G#3 A3 | Loop notes in the band: F3 F#3 G3 G#3 A3; overtones of G#2 A2 A#2 |
| AlbumDB - Extraordinary | 247-311 Hz | +9.5 / -7.6 / -7.7 | C4 C#4 D4 | C#4 D4 | Loop notes in the band: B3 C#4 D4; overtones of E2 F2 B2 C3 ... |
| AlbumDB - Great British Summer | 175-392 Hz | +5.2 / -3.4 / -8.5 | F3 F#3 G3 G#3 A3 B3 C#4 D#4 E4 | F#3 G#3 A3 B3 C#4 | Loop notes in the band: F#3 G#3 A3 B3 C#4; overtones of E2 F#2 G2 G#2 ... |
| AlbumDB - It Aint Easy (To Mend A Heart) | 147-220 Hz | +7.6 / -3.3 / -1.4 | D#3 E3 F3 F#3 G3 G#3 A3 | E3 F#3 G#3 A3 | Loop notes in the band: D3 E3 F#3 G#3 A3; overtones of E2 F#2 G2 G#2 ... |
| AlbumDB - Karma | 220-349 Hz | +6.1 / -5.8 / -7.1 | A3 A#3 B3 C4 C#4 D4 D#4 | A3 B3 C4 D4 | Loop notes in the band: A3 B3 C4 D4; overtones of G2 A#2 B2 C3 ... |
| AlbumDB - Let The Light In | 175-311 Hz | +2.6 / -6.3 / -12.4 | F3 F#3 G3 | F#3 G3 | Loop notes in the band: F#3 G3 A3 B3 C#4; overtones of E2 F2 F#2 G2 ... |
| AlbumDB - Magistrates | 220-349 Hz | +6.7 / -5.8 / -9.0 | A#3 B3 C4 C#4 D4 D#4 E4 | B3 C4 D4 | Loop notes in the band: A3 B3 C4 D4; overtones of A2 B2 C3 D3 ... |
| AlbumDB - No More Mr Nice Guy | 277-311 Hz | +9.0 / -13.8 / -14.2 | D4 | D4 | Loop notes in the band: D4; overtones of F#2 G2 G#2 C#3 ... |
| AlbumDB - Take On The Seas | 233-311 Hz | +16.4 / -3.1 / -0.2 | C4 C#4 D4 | C4 C#4 | Loop notes in the band: C4 C#4; overtones of F#2 G#2 A#2 C#3 ... |
| MedleyDB - Liz Nelson - Rainfall | 220-262 Hz | -6.8 / -19.6 / -14.8 | none | none | Loop notes in the band: A3 B3 C4; overtones of A2 C3 |
| Surplus Stems - Harkee | 262-349 Hz | +2.4 / -11.2 / -9.0 | none | none | Loop notes in the band: C4 D4 E4; overtones of F2 G2 A2 A#2 ... |
| Surplus Stems - Lunar Yank | 139-196 Hz | -0.3 / -4.8 / -3.0 | C#3 D3 D#3 E3 F3 F#3 G3 | C#3 D3 D#3 E3 F#3 | Loop notes in the band: C#3 D3 D#3 E3 F#3; overtones of E2 F2 F#2 G2 |

## With the guitar listener per track (GRR gain dB / retention dB / SI-SDR dB)

| track | fit band | (a) | (a1) | (ah) | (c) | first / final (s) | pieces | notes in the band |
|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | F3 to G#3, 3 semitones (175-208 Hz) | +10.6 / -6.6 / -3.6 | +6.7 / -12.3 / -9.1 | +9.3 / -6.5 / -2.8 | +11.0 / -10.9 / -4.0 | 4.8 / 12.1 | 4 | Loop notes in the band: F3 G3; overtones of G2 |
| AlbumDB - Diva | D6 to D#6, 1 semitone (1175-1245 Hz) | +12.2 / -15.6 / -10.8 | +5.7 / -14.7 / -12.9 | +10.1 / -15.2 / -8.4 | +12.2 / -15.6 / -10.8 | 4.8 / 12.4 | 4 | Band on the overtones of B3 G#4 |
| AlbumDB - Extraordinary | C7 to F7, 5 semitones (2093-2794 Hz) | +11.5 / -13.5 / -13.4 | +10.6 / -10.9 / -8.3 | +11.5 / -13.5 / -13.4 | +12.7 / -17.8 / -13.7 | 4.9 / 14.8 | 5 | None of the loop's notes or their overtones are in the band |
| AlbumDB - Great British Summer | B6 to D#7, 4 semitones (1976-2489 Hz) | +12.0 / -14.5 / -13.5 | +8.9 / -19.6 / -14.5 | +10.7 / -13.9 / -9.1 | +12.7 / -15.0 / -13.4 | 4.8 / 14.7 | 5 | Band on the overtones of E4 G#4 B4 |
| AlbumDB - It Aint Easy (To Mend A Heart) | D#3 to A#3, 7 semitones (156-233 Hz) | +8.5 / -3.2 / -0.8 | +7.5 / -9.2 / -4.6 | +7.8 / -3.2 / 0.2 | +9.6 / -9.8 / -3.3 | 4.8 / 17.0 | 6 | Loop notes in the band: E3 F#3 G3 A3; overtones of G2 G#2 A2 A#2 |
| AlbumDB - Karma | D#4 to F4, 2 semitones (311-349 Hz) | +9.6 / -18.0 / -11.3 | +8.8 / -11.2 / -10.0 | +3.9 / -15.4 / -6.5 | +10.8 / -21.5 / -11.4 | 4.9 / 12.2 | 4 | Loop notes in the band: E4; overtones of A2 E3 F3 |
| AlbumDB - Let The Light In | C#7 to F7, 4 semitones (2217-2794 Hz) | +14.3 / -12.9 / -11.7 | +14.4 / -19.6 / -12.5 | +11.7 / -12.9 / -11.6 | +14.7 / -16.1 / -12.1 | 4.9 / 12.2 | 4 | Band on the overtones of F#4 B4 F#5 |
| AlbumDB - Magistrates | B3 to F4, 6 semitones (247-349 Hz) | +8.2 / -6.6 / -8.3 | +8.2 / -13.6 / -13.1 | +7.2 / -6.3 / -6.3 | +9.0 / -11.1 / -9.8 | 4.9 / 12.2 | 4 | Loop notes in the band: B3 C4 D4 E4; overtones of C3 D3 E3 F3 |
| AlbumDB - No More Mr Nice Guy | C7 to E7, 4 semitones (2093-2637 Hz) | +14.4 / -10.0 / -9.8 | +13.8 / -9.3 / -9.8 | +12.9 / -9.8 / -8.0 | +15.1 / -12.7 / -10.8 | 4.8 / 14.7 | 5 | Band on the overtones of G4 A4 B4 D5 |
| AlbumDB - Take On The Seas | B3 to D4, 3 semitones (247-294 Hz) | +18.8 / -3.6 / -0.3 | +9.0 / -10.7 / -9.9 | +16.7 / -3.6 / -0.1 | +19.6 / -4.8 / -0.3 | 4.9 / 12.2 | 4 | Loop notes in the band: C#4; overtones of C#3 |
| MedleyDB - Liz Nelson - Rainfall | F2 to E3, 11 semitones (87-165 Hz) | +31.0 / -5.3 / -0.2 | +27.1 / -2.9 / 1.1 | +12.9 / -5.1 / 2.0 | +32.4 / -4.7 / -1.9 | 4.9 / 14.7 | 5 | Loop notes in the band: F2 G2 A2 C3 D3 E3 |
| Surplus Stems - Harkee | G#5 to A#5, 2 semitones (831-932 Hz) | +12.1 / -15.2 / -11.8 | +9.5 / -7.4 / -6.0 | +5.4 / -13.6 / -1.5 | +12.4 / -23.8 / -9.4 | 4.9 / 17.2 | 6 | Band on the overtones of C#3 D3 D#3 F#3 A3 |
| Surplus Stems - Lunar Yank | F5 to C#6, 8 semitones (698-1109 Hz) | +10.4 / -11.4 / -9.8 | +11.6 / -16.4 / -12.2 | +6.6 / -10.6 / -2.0 | +11.6 / -16.4 / -12.2 | 4.9 / 17.2 | 6 | Band on the overtones of B2 C#3 D3 E3 F#3 G3 A3 ... |
