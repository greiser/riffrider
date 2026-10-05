# Isolate solo, frequency handles only: guitar eval set (13 excerpts, true stems)

The true guitar and rest (mixture - guitar) through the app's own mask; stereo window off, guitar stem off, rest -40 dB. GRR gain = guitar-to-rest over the plain mix (dB). Retention = guitar energy kept (dB). SI-SDR = processed mix against the true, unprocessed guitar (dB). First and last second skipped. See fit_eval.py.

| method | mean GRR gain | min | max | mean retention | mean SI-SDR |
|---|---|---|---|---|---|
| (a) ours: Fit to the solo, one click | +13.5 | +8.7 | +32.1 | -10.6 | -8.4 |
| (a+) ours: Fit to the solo with Fuller tone | +12.4 | +7.6 | +28.3 | -9.5 | -6.7 |
| (b) ours: Lead guitar solo preset, excerpt looped | +13.5 | +8.7 | +32.1 | -10.6 | -8.4 |
| (b0) ours: Lead guitar solo preset, no loop | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (c) snap user, <= 10 semitone nudges from the fit | +14.2 | +9.0 | +32.4 | -13.6 | -8.9 |
| (d) frequency-only oracle (reference) | +14.5 | +9.7 | +32.3 | -15.5 | -9.1 |
| (e) previous build 943ec2c, Lead guitar solo preset | +1.5 | -6.4 | +5.8 | -3.6 | -8.6 |
| (f) plain 200 Hz - 5 kHz band-pass | +1.8 | -4.3 | +4.6 | -2.1 | -24.5 |

| check | result | value |
|---|---|---|
| (a) mean within 3 dB of (d) | PASS | +13.46 vs +14.54 dB |
| (a) mean at least +10 dB | PASS | +13.46 dB |
| (a) beats (e) and (f) by >= 3 dB on >= 11 of 13 | PASS | 13 of 13 |
| (a) mean retention >= (d)'s | PASS | -10.61 vs -15.48 dB |
| (a) mean SI-SDR >= (d)'s | PASS | -8.44 vs -9.07 dB |
| (c) mean within 1.5 dB of (d) | PASS | +14.15 vs +14.54 dB |

## Per track (GRR gain dB / retention dB / SI-SDR dB)

| track | fit band | (a) | (a+) | (c) | (d) oracle band | (d) | (e) | (f) |
|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | D#3 to G#3, 5 semitones (156-208 Hz) | +9.5 / -5.2 / -3.7 | +9.3 / -5.2 / -3.5 | +11.0 / -10.9 / -4.0 | 185-203 Hz | +11.0 / -7.5 / -4.1 | +0.9 / -3.7 / -9.1 | +2.0 / -1.8 / -34.2 |
| AlbumDB - Diva | D6 to D#6, 1 semitone (1175-1245 Hz) | +12.2 / -15.6 / -10.8 | +11.0 / -15.5 / -9.6 | +12.2 / -15.6 / -10.8 | 1191-1217 Hz | +13.0 / -19.1 / -10.2 | +2.9 / -2.5 / -7.3 | +2.4 / -1.6 / -25.6 |
| AlbumDB - Extraordinary | C7 to E7, 4 semitones (2093-2637 Hz) | +11.6 / -14.3 / -13.4 | +9.9 / -10.7 / -7.1 | +12.7 / -17.8 / -13.7 | 2399-2560 Hz | +12.9 / -20.5 / -13.5 | +1.7 / -2.1 / -9.2 | +2.2 / -0.8 / -32.0 |
| AlbumDB - Great British Summer | A#6 to D7, 4 semitones (1865-2349 Hz) | +12.2 / -13.7 / -13.6 | +11.9 / -13.7 / -12.6 | +12.7 / -15.0 / -13.4 | 2168-2314 Hz | +12.9 / -20.2 / -14.1 | +4.3 / -2.4 / -8.5 | +4.2 / -1.1 / -30.8 |
| AlbumDB - It Aint Easy (To Mend A Heart) | D#3 to G#3, 5 semitones (156-208 Hz) | +8.9 / -4.6 / -2.3 | +8.6 / -3.7 / -0.3 | +9.6 / -9.8 / -3.3 | 184-205 Hz | +9.7 / -9.7 / -3.7 | -4.2 / -6.3 / -13.5 | -1.5 / -3.2 / -11.1 |
| AlbumDB - Karma | C#4 to F4, 4 semitones (277-349 Hz) | +9.0 / -10.5 / -9.4 | +8.2 / -8.5 / -6.7 | +10.8 / -21.5 / -11.4 | 337-351 Hz | +11.4 / -21.3 / -11.6 | -2.2 / -6.1 / -14.5 | -0.2 / -3.3 / -15.8 |
| AlbumDB - Let The Light In | D7 to F7, 3 semitones (2349-2794 Hz) | +14.5 / -14.4 / -12.2 | +14.0 / -12.9 / -11.5 | +14.7 / -16.1 / -12.1 | 2314-2451 Hz | +15.1 / -19.1 / -12.7 | -1.0 / -5.9 / -16.1 | -0.2 / -4.1 / -27.5 |
| AlbumDB - Magistrates | B3 to D4, 3 semitones (247-294 Hz) | +8.7 / -9.3 / -9.3 | +7.6 / -5.9 / -7.2 | +9.0 / -11.1 / -9.8 | 987-994 Hz | +9.7 / -18.3 / -12.1 | +3.2 / -0.7 / -6.5 | +2.7 / -0.4 / -16.0 |
| AlbumDB - No More Mr Nice Guy | C7 to E7, 4 semitones (2093-2637 Hz) | +14.4 / -10.0 / -9.8 | +13.3 / -9.3 / -8.3 | +15.1 / -12.7 / -10.8 | 2232-2399 Hz | +15.4 / -14.8 / -11.1 | +3.9 / -1.5 / -9.0 | +3.7 / -0.6 / -19.2 |
| AlbumDB - Take On The Seas | B3 to D4, 3 semitones (247-294 Hz) | +18.8 / -3.6 / -0.3 | +17.0 / -3.5 / 0.5 | +19.6 / -4.8 / -0.3 | 273-287 Hz | +20.2 / -7.1 / -0.4 | +4.6 / -1.5 / -3.8 | +4.6 / -0.8 / -15.2 |
| MedleyDB - Liz Nelson - Rainfall | G1 to D3, 19 semitones (49-147 Hz) | +32.1 / -4.3 / -1.2 | +28.3 / -5.0 / -1.5 | +32.4 / -4.7 / -1.9 | 69-137 Hz | +32.3 / -4.4 / -1.7 | -6.4 / -7.0 / -12.3 | -4.3 / -4.5 / -17.9 |
| Surplus Stems - Harkee | D6 to E6, 2 semitones (1175-1319 Hz) | +12.3 / -17.9 / -12.2 | +11.9 / -15.0 / -9.5 | +12.4 / -21.0 / -11.9 | 867-899 Hz | +13.3 / -19.3 / -11.1 | +5.6 / -3.4 / -1.0 | +3.9 / -2.1 / -28.3 |
| Surplus Stems - Lunar Yank | G#5 to C6, 4 semitones (831-1047 Hz) | +10.8 / -14.4 / -11.3 | +10.7 / -14.4 / -9.8 | +11.6 / -16.4 / -12.2 | 860-905 Hz | +12.2 / -19.9 / -11.6 | +5.8 / -3.9 / -1.3 | +3.8 / -2.6 / -45.0 |

Fit time per excerpt (guitar finder, one 13.4 s chunk, CPU): mean 24.2 s.
