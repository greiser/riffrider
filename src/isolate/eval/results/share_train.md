# Learned guitar share: band rule on the dev windows

13 s windows of the 12 eval songs OUTSIDE their eval excerpts (147 windows), true stems, rest -40 dB; mean over songs of the per-song mean guitar-to-rest gain of the chosen band. Learned = the shipped trees; proxy = the stereo-coherence proxy of round 6 iteration 3. Written by share_train.py.

| learned weight | slack dB | keep + SI-SDR weight | mean gain | worst song | guitar kept | SI-SDR |
|---|---|---|---|---|---|---|
| 1.00 | 0.5 | 0.5 | +7.86 | +3.54 | -15.5 | -11.9 |
| 0.85 | 1.0 | 0.5 | +7.68 | +4.38 | -12.8 | -11.1 |
| 0.85 | 0.5 | 0.5 | +7.64 | +4.18 | -16.1 | -12.3 |
| 0.70 | 0.5 | 0.5 | +7.63 | +3.48 | -16.3 | -12.1 |
| 0.50 | 1.0 | 0.5 | +7.58 | +4.15 | -13.4 | -11.4 |
| 0.70 | 1.0 | 0.5 | +7.50 | +4.24 | -13.2 | -11.4 |
| 0.50 | 0.5 | 0.5 | +7.42 | +2.66 | -16.7 | -12.5 |
| 1.00 | 0.0 | 0.0 | +7.39 | +4.01 | -22.1 | -11.9 |
| 1.00 | 0.0 | 0.5 | +7.39 | +4.01 | -22.1 | -11.9 |
| 1.00 | 0.5 | 0.0 | +7.39 | +4.01 | -22.1 | -11.9 |
| 1.00 | 1.0 | 0.0 | +7.39 | +4.01 | -22.1 | -11.9 |
| 1.00 | 2.0 | 0.0 | +7.39 | +4.01 | -22.1 | -11.9 |
| 1.00 | 1.0 | 0.5 | +7.33 | +3.48 | -12.4 | -10.7 |
| 0.85 | 0.0 | 0.0 | +7.32 | +3.90 | -21.8 | -12.2 |
| 0.85 | 0.0 | 0.5 | +7.32 | +3.90 | -21.8 | -12.2 |
| 0.85 | 0.5 | 0.0 | +7.32 | +3.90 | -21.8 | -12.2 |
| 0.85 | 1.0 | 0.0 | +7.32 | +3.90 | -21.8 | -12.2 |
| 0.85 | 2.0 | 0.0 | +7.32 | +3.90 | -21.8 | -12.2 |
| 0.70 | 0.0 | 0.0 | +7.31 | +3.38 | -21.5 | -12.3 |
| 0.70 | 0.0 | 0.5 | +7.31 | +3.38 | -21.5 | -12.3 |
| 0.70 | 0.5 | 0.0 | +7.31 | +3.38 | -21.5 | -12.3 |
| 0.70 | 1.0 | 0.0 | +7.31 | +3.38 | -21.5 | -12.3 |
| 0.70 | 2.0 | 0.0 | +7.31 | +3.38 | -21.5 | -12.3 |
| 0.50 | 2.0 | 0.5 | +7.29 | +4.71 | -9.2 | -8.8 |
| 0.50 | 0.0 | 0.0 | +7.10 | +3.15 | -21.7 | -12.7 |
| 0.50 | 0.0 | 0.5 | +7.10 | +3.15 | -21.7 | -12.7 |
| 0.50 | 0.5 | 0.0 | +7.10 | +3.15 | -21.7 | -12.7 |
| 0.50 | 1.0 | 0.0 | +7.10 | +3.15 | -21.7 | -12.7 |
| 0.50 | 2.0 | 0.0 | +7.10 | +3.15 | -21.7 | -12.7 |
| 0.70 | 2.0 | 0.5 | +7.08 | +4.73 | -8.9 | -8.7 |
| 0.85 | 2.0 | 0.5 | +6.70 | +4.03 | -8.4 | -8.3 |
| 0.00 | 1.0 | 0.5 | +6.31 | +2.75 | -16.3 | -12.9 |
| 0.00 | 0.5 | 0.5 | +6.25 | +0.92 | -19.4 | -13.3 |
| 0.00 | 0.0 | 0.0 | +6.19 | -0.10 | -22.8 | -12.9 |
| 0.00 | 0.0 | 0.5 | +6.19 | -0.10 | -22.8 | -12.9 |
| 0.00 | 0.5 | 0.0 | +6.19 | -0.10 | -22.8 | -12.9 |
| 0.00 | 1.0 | 0.0 | +6.19 | -0.10 | -22.8 | -12.9 |
| 0.00 | 2.0 | 0.0 | +6.19 | -0.10 | -22.8 | -12.9 |
| 1.00 | 2.0 | 0.5 | +6.07 | +2.79 | -8.1 | -8.2 |
| 0.00 | 2.0 | 0.5 | +5.81 | +2.31 | -12.1 | -11.6 |

## Isolation against the played notes (same dev windows)

The learned estimate's band rule above (slack 0.5 dB, keep + SI-SDR weight 0.5), but preferring bands that hold the
fundamental of a loop note heard in the share-masked mix (share of frames >= 0.1) when one is within the given number
of dB of the best band. "On a played note" = the band holds a fundamental the guitar plays in that window (multi-pitch
analysis of the TRUE guitar stem, fit_eval.true_notes). The last row ("any") is the shipped "Played notes" chip.

| allowed loss for a note band (dB) | mean gain | worst song | guitar kept | SI-SDR | windows on a played note |
|---|---|---|---|---|---|
| 0 (Fit to the solo) | +7.86 | +3.54 | -15.5 | -11.9 | 27 % |
| 1 | +7.52 | +3.45 | -14.2 | -11.0 | 36 % |
| 2 | +6.86 | +3.92 | -11.4 | -9.7 | 58 % |
| 3 | +6.13 | +3.20 | -9.4 | -8.8 | 77 % |
| 4 | +5.67 | +2.90 | -8.2 | -8.5 | 85 % |
| any (Played notes) | +5.07 | +0.16 | -8.0 | -8.5 | 88 % |

The previous shipped no-model fit (stereo-coherence proxy, slack 1 dB) on the same windows: +6.31 dB mean, worst song
+2.75 dB, guitar kept -16.3 dB, SI-SDR -12.9 dB.
