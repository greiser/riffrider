# Isolate solo: guitar eval set (13 excerpts, true stems)

GRR gain = guitar-to-rest energy ratio of the output minus the plain mix's (dB, higher = the guitar stands out more). Retention = guitar energy kept (dB, 0 = all of it). Flutter = mean frame-to-frame jump of the per-bin gain (dB, artifact measure; 0 = static EQ). Fit err = part of the output a per-bin gain does not explain (dB, lower = cleaner). Tuned settings (b, b2, d) keep at least -12 dB of the guitar (a quarter of its amplitude) on every track, and use the deepest Rest level (-60 dB).

| method | mean GRR gain | min | max | mean retention | mean flutter | mean fit err |
|---|---|---|---|---|---|---|
| (a) ours, Lead guitar solo preset | +1.5 | -6.4 | +5.8 | -3.6 | 0.10 | -43.7 |
| (b) ours, handles tuned (frequency only) | +6.3 | +0.9 | +11.2 | -6.9 | 0.14 | -44.8 |
| (b2) ours, handles + stereo window tuned | +11.5 | +2.6 | +19.6 | -10.5 | 1.41 | -37.1 |
| (c) 200 Hz-5 kHz band-pass EQ (Transcribe!-like) | +1.8 | -4.3 | +4.6 | -2.1 | 0.45 | -42.8 |
| (d) oracle frequency + stereo box (ceiling) | +13.0 | +4.7 | +20.6 | -11.6 | - | - |

Same settings rendered through the app's playback path and scored from the processed mix (per-bin gain estimator):

| method | mean GRR gain (estimated) | mean retention (estimated) |
|---|---|---|
| (a) | +1.5 | -3.6 |
| (b) | +6.3 | -6.9 |
| (b2) | +11.0 | -10.5 |

## Per track (GRR gain dB / retention dB)

| track | mix GRR | (a) | (b) | (b) handles | (b2) | (b2) box | (c) | (d) |
|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | -6.1 | +0.9 / -3.7 | +5.2 / -9.7 | 800-1000 | +16.1 / -11.8 | 630-1600,pan=0.2..1 | +2.0 / -1.8 | +16.2 / -12.2 |
| AlbumDB - Diva | -7.4 | +2.9 / -2.5 | +7.8 / -11.7 | 1600-2500 | +11.4 / -11.3 | 250-1000,pan=-1..-0.2 | +2.4 / -1.6 | +13.8 / -12.4 |
| AlbumDB - Extraordinary | -9.1 | +1.7 / -2.1 | +6.3 / -10.5 | 1600-3150 | +14.4 / -11.9 | 315-3150,pan=-1..-0.2 | +2.2 / -0.8 | +15.7 / -12.5 |
| AlbumDB - Great British Summer | -10.2 | +4.3 / -2.4 | +8.8 / -11.8 | 1600-2500 | +15.3 / -11.9 | 500-3150,pan=-1..-0.2 | +4.2 / -1.1 | +18.3 / -12.5 |
| AlbumDB - It Aint Easy (To Mend A Heart) | -3.4 | -4.2 / -6.3 | +0.9 / -0.1 | 100-1000 | +5.1 / -10.8 | 100-1000,pan=0.4..0.8 | -1.5 / -3.2 | +5.5 / -12.5 |
| AlbumDB - Karma | -6.9 | -2.2 / -6.1 | +1.8 / -0.7 | 125-1000 | +2.6 / -4.2 | 125-1000,pan=-0..0.6 | -0.2 / -3.3 | +4.7 / -10.4 |
| AlbumDB - Let The Light In | -9.5 | -1.0 / -5.9 | +7.6 / -11.2 | 1600-3150 | +9.7 / -11.9 | 250-4000,pan=-1..-0.2 | -0.2 / -4.1 | +10.0 / -11.9 |
| AlbumDB - Magistrates | -9.0 | +3.2 / -0.7 | +4.5 / -4.2 | 500-1250 | +19.6 / -11.4 | 400-3150,pan=0.4..1 | +2.7 / -0.4 | +19.8 / -12.0 |
| AlbumDB - No More Mr Nice Guy | -11.2 | +3.9 / -1.5 | +11.2 / -7.2 | 1600-2500 | +16.8 / -11.6 | 200-1600,pan=0.2..0.4 | +3.7 / -0.6 | +20.6 / -12.0 |
| AlbumDB - Take On The Seas | -6.5 | +4.6 / -1.5 | +5.7 / -1.0 | 200-1000 | +13.6 / -9.6 | 250-3150,pan=-1..-0.2 | +4.6 / -0.8 | +13.5 / -10.2 |
| MedleyDB - Liz Nelson - Rainfall | 1.6 | -6.4 / -7.0 | +1.2 / -0.1 | 80-1000 | +2.7 / -9.2 | 315-1000,pan=-0.6..-0.2 | -4.3 / -4.5 | +5.5 / -9.9 |
| Surplus Stems - Harkee | 5.0 | +5.6 / -3.4 | +10.6 / -10.1 | 630-1000 | +11.3 / -10.1 | 630-1000,pan=-0.2..0.2 | +3.9 / -2.1 | +12.2 / -10.2 |
| Surplus Stems - Lunar Yank | 6.2 | +5.8 / -3.9 | +10.0 / -11.4 | 630-1000 | +10.4 / -11.4 | 630-2500,pan=-0..1 | +3.8 / -2.6 | +13.4 / -12.2 |
