# Stretch evaluation

Song `bradsucks_bad_sign.wav`, excerpt 66-86 s (busiest 20 s). OURS = `riffmaster --render-wav` (real playback path). B = best-ranked bar candidate per speed.

## 50 % speed: OURS vs B = rb-cli-r3-cf

Bar candidates' average rank (lower = better): rb-cli-r3-cf 1.88, ffmpeg-atempo 2.06, rb-cli-r3 2.47, ffmpeg-rubberband 3.59

Per-metric wins (raw): **OURS 12**, B 2, ties 3. Practically significant (a difference below the declared tolerance is a tie): **OURS 8**, B 0, ties 9

| metric | **OURS** | ours-no-restore | rb-cli-r3 | **B: rb-cli-r3-cf** | ffmpeg-rubberband | ffmpeg-atempo | winner (raw) | significant (tolerance) |
|---|---|---|---|---|---|---|---|---|
| pitch: median |f0 error| (cents) | 0 | 0 | 10 | 0 | 10 | 10 | tie | tie (5) |
| pitch: frames within 20 cents (%) | 82 | 81.4 | 81 | 81.5 | 64.6 | 77.3 | ours | tie (1) |
| timing: onsets recovered within 40 ms (%) | 83.6 | 54.1 | 54.1 | 57.4 | 42.6 | 91.8 | ours | ours (2) |
| transients: detected onsets that are real, not doubled/flammed (%) | 82.3 | 68.8 | 56.9 | 68.6 | 49.1 | 54.2 | ours | ours (2) |
| transients: onset F1 (recall x precision) | 0.829 | 0.606 | 0.555 | 0.625 | 0.456 | 0.682 | ours | ours (0.01) |
| timing: median onset error (ms) | 5.8 | 8.71 | 5.8 | 8.71 | 31.9 | 11.6 | ours | ours (1) |
| transients: onset peak width vs original (x, 1 = ideal) | 1 | 1 | 1 | 1 | 1 | 1 | tie | tie (0.05) |
| transients: HF attack rise 10-90% (ms) | 2 | 4 | 6 | 4 | 5 | 2 | ours | ours (1) |
| transients: pre-echo vs original (dB, 0 = ideal) | 2.34 | 2.34 | 2.51 | 2.43 | 2.13 | 2.28 | ours | tie (0.25) |
| spectral: log-mel distance to time-scaled original (dB) | 1.83 | 1.81 | 2.58 | 1.83 | 3.57 | 1.76 | ours | tie (0.1) |
| spectral: spectral-flux correlation with original | 0.792 | 0.786 | 0.736 | 0.785 | 0.624 | 0.773 | ours | tie (0.01) |
| phasiness: L/R coherence error vs original (0 = ideal) | 0.0468 | 0.0464 | 0.136 | 0.0465 | 0.14 | 0.034 | B | tie (0.005) |
| phasiness: waveform crest factor vs original (x, 1 = ideal) | 1 | 1 | 1.01 | 1.02 | 1.04 | 0.971 | ours | ours (0.01) |
| phasiness: stereo mid/side balance error (dB) | 0.0795 | 0.0678 | 1.55 | 0.0624 | 2.08 | 0.2 | B | tie (0.1) |
| loudness: integrated LUFS diff (0 = ideal) | -0.249 | -0.269 | -2.83 | -2.8 | -0.977 | -0.416 | ours | ours (0.2) |
| distortion: clipped samples per second (>= 0 dBFS) | 0 | 0 | 2.77 | 3.33 | 109 | 0.275 | ours | ours (0.1) |
| duration: length error (ms) | 0 | 0 | 0 | 0 | -70 | -22.7 | tie | tie (1) |

## 75 % speed: OURS vs B = rb-cli-r3-cf

Bar candidates' average rank (lower = better): rb-cli-r3-cf 2.06, rb-cli-r3 2.24, ffmpeg-atempo 2.29, ffmpeg-rubberband 3.41

Per-metric wins (raw): **OURS 9**, B 5, ties 3. Practically significant (a difference below the declared tolerance is a tie): **OURS 6**, B 1, ties 10

| metric | **OURS** | ours-no-restore | rb-cli-r3 | **B: rb-cli-r3-cf** | ffmpeg-rubberband | ffmpeg-atempo | winner (raw) | significant (tolerance) |
|---|---|---|---|---|---|---|---|---|
| pitch: median |f0 error| (cents) | 0 | 0 | 0 | 0 | 10 | 10 | tie | tie (5) |
| pitch: frames within 20 cents (%) | 88.6 | 88.5 | 83.7 | 88.4 | 69.8 | 78.1 | ours | tie (1) |
| timing: onsets recovered within 40 ms (%) | 95.1 | 86.9 | 83.6 | 86.9 | 78.7 | 95.1 | ours | ours (2) |
| transients: detected onsets that are real, not doubled/flammed (%) | 74.4 | 77.9 | 86.4 | 77.9 | 76.2 | 69.9 | B | B (2) |
| transients: onset F1 (recall x precision) | 0.835 | 0.822 | 0.85 | 0.822 | 0.774 | 0.806 | ours | ours (0.01) |
| timing: median onset error (ms) | 2.9 | 2.9 | 3.87 | 2.9 | 11.6 | 10.6 | ours | tie (1) |
| transients: onset peak width vs original (x, 1 = ideal) | 1 | 1 | 1 | 1 | 1 | 1 | tie | tie (0.05) |
| transients: HF attack rise 10-90% (ms) | 3 | 5 | 4 | 5 | 3 | 1 | ours | ours (1) |
| transients: pre-echo vs original (dB, 0 = ideal) | 0.748 | 0.665 | 1.13 | 0.668 | -0.00206 | 0.37 | B | tie (0.25) |
| spectral: log-mel distance to time-scaled original (dB) | 1.31 | 1.27 | 2.29 | 1.28 | 2.98 | 1.93 | B | tie (0.1) |
| spectral: spectral-flux correlation with original | 0.887 | 0.888 | 0.846 | 0.886 | 0.587 | 0.779 | ours | tie (0.01) |
| phasiness: L/R coherence error vs original (0 = ideal) | 0.0447 | 0.0434 | 0.134 | 0.0436 | 0.135 | 0.0282 | B | tie (0.005) |
| phasiness: waveform crest factor vs original (x, 1 = ideal) | 1.02 | 1.02 | 1.02 | 1.04 | 1.05 | 0.991 | ours | ours (0.01) |
| phasiness: stereo mid/side balance error (dB) | 0.0694 | 0.0661 | 1.42 | 0.0661 | 1.78 | 0.131 | B | tie (0.1) |
| loudness: integrated LUFS diff (0 = ideal) | -0.209 | -0.219 | -2.77 | -2.74 | -2.07 | -0.25 | ours | ours (0.2) |
| distortion: clipped samples per second (>= 0 dBFS) | 0 | 0 | 2.59 | 7.2 | 23.9 | 0.263 | ours | ours (0.1) |
| duration: length error (ms) | 0 | 0 | 0 | 0 | -7.51 | -17 | tie | tie (1) |

## Live speed changes (real path, `--speed-schedule 0=1.0,2=0.5,4=0.75,6=1.25,8=0.33,10=2.0,12=0.6,14=1.0`)

HF click score (dB above the local HF level, 2 ms blocks) within +-60 ms of each change: 2s 14.3, 4s 10.4, 6s 4.1, 8s 6.6, 10s 8.1, 12s 18.7, 14s 8.9. Reference: constant 75 % render p99 10.3 / max 24.3, original p99 12.7 / max 23.4. Change windows within the music's own transient scores = no glitch.

## 100 % (unity bypass)

Max |difference| vs original: 0 LSB, 0 differing samples (after the 64-frame post-seek fade-in; 16-bit WAV, scale 32767).

## Independent pitch shift at 75 % speed (pYIN f0 vs original, per voiced frame)

| render | expected (cents) | median measured (cents) | error (cents) | frames within 20 c of target (%) |
|---|---|---|---|---|
| ours +2 st | 200 | 200.0 | +0.0 | 77.0 |
| rb-cli-r3 +2 st | 200 | 200.0 | +0.0 | 73.9 |
| ours -1.5 st | -150 | -150.0 | -0.0 | 82.6 |
| rb-cli-r3 -1.5 st | -150 | -150.0 | -0.0 | 77.8 |

OURS real-time latency (speed change to ear, excluding the device buffer): 94 ms. Seeks land on the exact frame (primed); a seek during playback re-primes within a per-callback CPU budget (at most ~1 block of silence at the jump).

Real-time benchmark (`riffmaster --stretch-bench`): 3000 callbacks of 441 frames (budget 10000 us): mean 1497 us (15.0% CPU), p99 4129 us, p99.9 6465 us, max while playing 6870 us (incl. a live seek, speed and pitch changes), blocks over budget while playing: 0; cold start (first block, nothing playing yet) 7219 us; live seek block 123 us + 1 silent block(s) while re-priming

## Wall-clock real-time factor (render incl. app start/decode for OURS)

ours_50 6.2x, rb-cli-r3_50 7.8x, rb-cli-r3-cf_50 7.9x, ffmpeg-rubberband_50 20.8x, ffmpeg-atempo_50 309.5x, ours_75 5.1x, rb-cli-r3_75 6.2x, rb-cli-r3-cf_75 6.0x, ffmpeg-rubberband_75 21.1x, ffmpeg-atempo_75 200.6x
