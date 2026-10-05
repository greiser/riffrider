# Isolate solo, frequency handles only: guitar eval set (13 excerpts, true stems)

The true guitar and rest (mixture - guitar) through the app's own mask; stereo window off, guitar stem off, rest -40 dB. GRR gain = guitar-to-rest over the plain mix (dB). Retention = guitar energy kept (dB). SI-SDR = processed mix against the true, unprocessed guitar (dB). First and last second skipped. See fit_eval.py.

| method | mean GRR gain | min | max | mean retention | mean SI-SDR |
|---|---|---|---|---|---|
| (a) ours: Fit to the solo, one click | +13.4 | +8.2 | +31.0 | -10.5 | -8.1 |
| (a1) ours: its first result (one 2 s piece) | +10.9 | +5.7 | +27.1 | -12.1 | -9.4 |
| (a0) ours: instant first guess, spectrum only (no listener) | +4.7 | -10.8 | +12.9 | -11.1 | -11.0 |
| (ah) ours: Fit to the solo with Keep harmonics | +9.7 | +3.9 | +16.7 | -10.0 | -5.2 |
| (a+) ours: Fit to the solo with Fuller tone | +11.9 | +7.4 | +23.1 | -8.9 | -6.3 |
| (l) ours: Note range after the fit | +3.6 | -0.7 | +17.7 | -2.2 | -5.2 |
| (b) ours: Lead guitar solo preset, excerpt looped | +13.4 | +8.2 | +31.0 | -10.5 | -8.1 |
| (b0) ours: Lead guitar solo preset, no loop | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (c) snap user, <= 10 semitone nudges from the fit | +14.1 | +9.0 | +32.4 | -13.9 | -8.7 |
| (d) frequency-only oracle (reference) | +14.5 | +9.7 | +32.3 | -15.5 | -9.1 |
| (e) previous build 943ec2c, Lead guitar solo preset | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (f) plain 200 Hz - 5 kHz band-pass | +1.7 | -5.4 | +4.8 | -2.7 | -6.1 |

| check | result | value |
|---|---|---|
| (a) mean within 3 dB of (d) | PASS | +13.35 vs +14.54 dB |
| (a) retention >= (d)'s per excerpt | FAIL | 12 of 13 |
| (a) SI-SDR >= (d)'s per excerpt | FAIL | 11 of 13 |
| (a) mean at least +10 dB | PASS | +13.35 dB |
| (a) beats (e) and (f) by >= 3 dB on >= 11 of 13 | PASS | 13 of 13 |
| (a) mean retention >= (d)'s | PASS | -10.50 vs -15.48 dB |
| (a) mean SI-SDR >= (d)'s | PASS | -8.11 vs -9.07 dB |
| (c) mean within 1.5 dB of (d) | PASS | +14.15 vs +14.54 dB |

## Per track (GRR gain dB / retention dB / SI-SDR dB)

| track | fit band | (a) | (a1) | (a0) | (ah) | (c) | (d) oracle band | (d) | (e) | (f) |
|---|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | F3 to G#3, 3 semitones (175-208 Hz) | +10.6 / -6.6 / -3.6 | +6.7 / -12.3 / -9.1 | +4.1 / -11.2 / -11.5 | +9.3 / -6.5 / -2.8 | +11.0 / -10.9 / -4.0 | 185-203 Hz | +11.0 / -7.5 / -4.1 | +0.9 / -3.7 / -9.1 | +1.5 / -2.6 / -5.7 |
| AlbumDB - Diva | D6 to D#6, 1 semitone (1175-1245 Hz) | +12.2 / -15.6 / -10.8 | +5.7 / -14.7 / -12.9 | +5.3 / -8.8 / -11.9 | +10.1 / -15.2 / -8.4 | +12.2 / -15.6 / -10.8 | 1191-1217 Hz | +13.0 / -19.1 / -10.2 | +2.9 / -2.5 / -7.3 | +2.7 / -2.1 / -6.2 |
| AlbumDB - Extraordinary | C7 to F7, 5 semitones (2093-2794 Hz) | +11.5 / -13.5 / -13.4 | +10.6 / -10.9 / -8.3 | +12.7 / -17.8 / -13.7 | +11.5 / -13.5 / -13.4 | +12.7 / -17.8 / -13.7 | 2399-2560 Hz | +12.9 / -20.5 / -13.5 | +1.7 / -2.1 / -9.2 | +2.0 / -1.2 / -7.6 |
| AlbumDB - Great British Summer | B6 to D#7, 4 semitones (1976-2489 Hz) | +12.0 / -14.5 / -13.5 | +8.9 / -19.6 / -14.5 | +6.3 / -10.8 / -15.0 | +10.7 / -13.9 / -9.1 | +12.7 / -15.0 / -13.4 | 2168-2314 Hz | +12.9 / -20.2 / -14.1 | +4.3 / -2.4 / -8.5 | +4.4 / -1.6 / -6.5 |
| AlbumDB - It Aint Easy (To Mend A Heart) | D#3 to A#3, 7 semitones (156-233 Hz) | +8.5 / -3.2 / -0.8 | +7.5 / -9.2 / -4.6 | +3.0 / -5.1 / -5.3 | +7.8 / -3.2 / 0.2 | +9.6 / -9.8 / -3.3 | 184-205 Hz | +9.7 / -9.7 / -3.7 | -4.2 / -6.3 / -13.5 | -2.7 / -4.5 / -7.9 |
| AlbumDB - Karma | D#4 to F4, 2 semitones (311-349 Hz) | +9.6 / -18.0 / -11.3 | +8.8 / -11.2 / -10.0 | -3.9 / -23.1 / -24.8 | +3.9 / -15.4 / -6.5 | +10.8 / -21.5 / -11.4 | 337-351 Hz | +11.4 / -21.3 / -11.6 | -2.2 / -6.1 / -14.5 | -0.8 / -4.3 / -10.5 |
| AlbumDB - Let The Light In | C#7 to F7, 4 semitones (2217-2794 Hz) | +14.3 / -12.9 / -11.7 | +14.4 / -19.6 / -12.5 | +8.5 / -11.3 / -13.5 | +11.7 / -12.9 / -11.6 | +14.7 / -16.1 / -12.1 | 2314-2451 Hz | +15.1 / -19.1 / -12.7 | -1.0 / -5.9 / -16.1 | -0.7 / -5.0 / -13.5 |
| AlbumDB - Magistrates | B3 to F4, 6 semitones (247-349 Hz) | +8.2 / -6.6 / -8.3 | +8.2 / -13.6 / -13.1 | +7.5 / -6.0 / -8.5 | +7.2 / -6.3 / -6.3 | +9.0 / -11.1 / -9.8 | 987-994 Hz | +9.7 / -18.3 / -12.1 | +3.2 / -0.7 / -6.5 | +2.9 / -0.5 / -6.6 |
| AlbumDB - No More Mr Nice Guy | C7 to E7, 4 semitones (2093-2637 Hz) | +14.4 / -10.0 / -9.8 | +13.8 / -9.3 / -9.8 | +8.6 / -7.1 / -10.7 | +12.9 / -9.8 / -8.0 | +15.1 / -12.7 / -10.8 | 2232-2399 Hz | +15.4 / -14.8 / -11.1 | +3.9 / -1.5 / -9.0 | +3.7 / -0.9 / -7.9 |
| AlbumDB - Take On The Seas | B3 to D4, 3 semitones (247-294 Hz) | +18.8 / -3.6 / -0.3 | +9.0 / -10.7 / -9.9 | +12.9 / -2.0 / 1.2 | +16.7 / -3.6 / -0.1 | +19.6 / -4.8 / -0.3 | 273-287 Hz | +20.2 / -7.1 / -0.4 | +4.6 / -1.5 / -3.8 | +4.6 / -1.2 / -2.6 |
| MedleyDB - Liz Nelson - Rainfall | F2 to E3, 11 semitones (87-165 Hz) | +31.0 / -5.3 / -0.2 | +27.1 / -2.9 / 1.1 | +2.0 / -9.8 / -9.4 | +12.9 / -5.1 / 2.0 | +32.4 / -4.7 / -1.9 | 69-137 Hz | +32.3 / -4.4 / -1.7 | -6.4 / -7.0 / -12.3 | -5.4 / -5.7 / -7.9 |
| Surplus Stems - Harkee | G#5 to A#5, 2 semitones (831-932 Hz) | +12.1 / -15.2 / -11.8 | +9.5 / -7.4 / -6.0 | -10.8 / -27.3 / -18.0 | +5.4 / -13.6 / -1.5 | +12.4 / -23.8 / -9.4 | 867-899 Hz | +13.3 / -19.3 / -11.1 | +5.6 / -3.4 / -1.0 | +4.6 / -2.7 / 2.3 |
| Surplus Stems - Lunar Yank | F5 to C#6, 8 semitones (698-1109 Hz) | +10.4 / -11.4 / -9.8 | +11.6 / -16.4 / -12.2 | +5.4 / -3.7 / -1.4 | +6.6 / -10.6 / -2.0 | +11.6 / -16.4 / -12.2 | 860-905 Hz | +12.2 / -19.9 / -11.6 | +5.8 / -3.9 / -1.3 | +4.8 / -3.2 / 1.5 |

## Fit time and what the readout says

| track | first result (s) | final (s) | pieces | whole run wall (s) | spectrum-only guess (s) | notes in the band |
|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 3.7 | 11.1 | 4 | 13.5 | 0.07 | Loop notes in the band: F3 G3; overtones of G2 |
| AlbumDB - Diva | 3.8 | 11.9 | 4 | 14.0 | 0.08 | Band on the overtones of B3 G#4 |
| AlbumDB - Extraordinary | 4.3 | 18.4 | 5 | 20.5 | 0.08 | None of the loop's notes or their overtones are in the band |
| AlbumDB - Great British Summer | 3.3 | 13.5 | 5 | 15.6 | 0.07 | Band on the overtones of E4 G#4 B4 |
| AlbumDB - It Aint Easy (To Mend A Heart) | 3.4 | 15.9 | 6 | 18.0 | 0.07 | Loop notes in the band: E3 F#3 G3 A3; overtones of G2 G#2 A2 A#2 |
| AlbumDB - Karma | 3.4 | 10.8 | 4 | 12.9 | 0.07 | Loop notes in the band: E4; overtones of A2 E3 F3 |
| AlbumDB - Let The Light In | 3.4 | 10.8 | 4 | 12.8 | 0.08 | Band on the overtones of F#4 B4 F#5 |
| AlbumDB - Magistrates | 5.7 | 13.5 | 4 | 15.5 | 0.07 | Loop notes in the band: B3 C4 D4 E4; overtones of C3 D3 E3 F3 |
| AlbumDB - No More Mr Nice Guy | 3.5 | 13.4 | 5 | 15.5 | 0.07 | Band on the overtones of G4 A4 B4 D5 |
| AlbumDB - Take On The Seas | 3.6 | 10.9 | 4 | 13.0 | 0.07 | Loop notes in the band: C#4; overtones of C#3 |
| MedleyDB - Liz Nelson - Rainfall | 3.4 | 13.5 | 5 | 15.5 | 0.07 | Loop notes in the band: F2 G2 A2 C3 D3 E3 |
| Surplus Stems - Harkee | 3.5 | 15.9 | 6 | 17.9 | 0.08 | Band on the overtones of C#3 D3 D#3 F#3 A3 |
| Surplus Stems - Lunar Yank | 3.6 | 16.0 | 6 | 18.1 | 0.08 | Band on the overtones of B2 C#3 D3 E3 F#3 G3 A3 ... |

Fit to the solo (guitar listener, 2 s pieces, CPU, no stem): first result mean 3.7 s (max 5.7), final mean 13.5 s (max 18.4); spectrum-only first guess mean 0.07 s. In the app the listener also runs ahead while a loop is set, so the click is usually instant.
