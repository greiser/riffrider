# Isolate solo: guitar eval set (13 excerpts, true stems)

GRR gain = guitar-to-rest energy ratio of the output minus the plain mix's (dB, higher = the guitar stands out more). Retention = guitar energy kept (dB, 0 = all of it). Flutter = mean frame-to-frame jump of the per-bin gain (dB, artifact measure; 0 = static EQ). Fit err = part of the output a per-bin gain does not explain (dB, lower = cleaner). Tuned settings (b, b2, d) keep at least as much guitar as the reference app's own best setting did on that track (column 'floor'), and use the deepest Rest level (-60 dB).

| method | mean GRR gain | min | max | mean retention | mean flutter | mean fit err | beats (e) on |
|---|---|---|---|---|---|---|---|
| (a) ours, Lead guitar solo preset | +1.5 | -6.4 | +5.8 | -3.6 | 0.10 | -43.7 | 0 / 13 |
| (b) ours, handles tuned (frequency only) | +6.3 | +0.9 | +11.2 | -6.9 | 0.14 | -44.6 | 2 / 13 |
| (b2) ours, handles + stereo window tuned | +14.1 | +2.7 | +22.5 | -14.2 | 1.68 | -35.6 | 10 / 13 |
| (c) 200 Hz-5 kHz band-pass EQ (Transcribe!-like) | +1.8 | -4.3 | +4.6 | -2.1 | 0.45 | -42.6 | 0 / 13 |
| (d) oracle frequency + stereo box (ceiling) | +15.2 | +5.5 | +23.0 | -15.0 | - | - | 11 / 13 |
| (e) the reference app Isolate | +10.2 | +6.2 | +13.6 | -15.2 | 2.53 | -32.9 |  |

Same settings rendered through the app's playback path and scored with the bar's estimator (as the reference app was):

| method | mean GRR gain (estimated) | mean retention (estimated) |
|---|---|---|
| (a) | +1.5 | -3.6 |
| (b) | +6.3 | -6.9 |
| (b2) | +13.2 | -14.1 |

## Per track (GRR gain dB / retention dB)

| track | mix GRR | floor | (a) | (b) | (b) handles | (b2) | (b2) box | (c) | (d) | (e) |
|---|---|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | -6.1 | -18.0 | +0.9 / -3.7 | +5.2 / -9.7 | 800-1000 | +21.2 / -17.7 | 800-1250,pan=0.4..1 | +2.0 / -1.8 | +21.2 / -17.7 | +10.2 / -18.0 |
| AlbumDB - Diva | -7.4 | -14.6 | +2.9 / -2.5 | +7.8 / -11.7 | 1600-2500 | +14.8 / -14.5 | 160-2000,pan=-1..-0.4 | +2.4 / -1.6 | +16.3 / -15.5 | +9.7 / -14.6 |
| AlbumDB - Extraordinary | -9.1 | -18.4 | +1.7 / -2.1 | +6.3 / -10.5 | 1600-3150 | +22.5 / -17.8 | 800-3150,pan=-1..-0.4 | +2.2 / -0.8 | +23.0 / -18.8 | +12.4 / -18.4 |
| AlbumDB - Great British Summer | -10.2 | -13.1 | +4.3 / -2.4 | +8.8 / -11.8 | 1600-2500 | +16.3 / -12.9 | 800-3150,pan=-1..-0.2 | +4.2 / -1.1 | +18.4 / -12.6 | +13.6 / -13.1 |
| AlbumDB - It Aint Easy (To Mend A Heart) | -3.4 | -14.2 | -4.2 / -6.3 | +0.9 / -0.1 | 100-1000 | +5.5 / -12.5 | 100-1000,pan=0.4..0.6 | -1.5 / -3.2 | +5.5 / -12.5 | +8.1 / -14.2 |
| AlbumDB - Karma | -6.9 | -20.6 | -2.2 / -6.1 | +1.8 / -0.7 | 125-1000 | +5.5 / -16.1 | 80-1000,pan=0.2..0.6 | -0.2 / -3.3 | +6.8 / -20.8 | +6.2 / -20.6 |
| AlbumDB - Let The Light In | -9.5 | -21.5 | -1.0 / -5.9 | +7.6 / -11.2 | 1600-3150 | +17.6 / -21.4 | 1600-4000,pan=-1..-0.4 | -0.2 / -4.1 | +18.1 / -22.5 | +11.9 / -21.5 |
| AlbumDB - Magistrates | -9.0 | -10.5 | +3.2 / -0.7 | +4.5 / -4.2 | 500-1250 | +18.3 / -10.3 | 315-3150,pan=0.4..0.8 | +2.7 / -0.4 | +18.9 / -10.5 | +12.9 / -10.5 |
| AlbumDB - No More Mr Nice Guy | -11.2 | -13.7 | +3.9 / -1.5 | +11.2 / -7.2 | 1600-2500 | +16.8 / -11.6 | 200-1600,pan=0.2..0.4 | +3.7 / -0.6 | +21.5 / -12.7 | +13.1 / -13.7 |
| AlbumDB - Take On The Seas | -6.5 | -16.9 | +4.6 / -1.5 | +5.7 / -1.0 | 200-1000 | +15.8 / -16.9 | 250-4000,pan=-1..-0.4 | +4.6 / -0.8 | +15.8 / -16.9 | +12.9 / -16.9 |
| MedleyDB - Liz Nelson - Rainfall | 1.6 | -11.8 | -6.4 / -7.0 | +1.2 / -0.1 | 80-1000 | +2.7 / -9.2 | 315-1000,pan=-0.6..-0.2 | -4.3 / -4.5 | +5.5 / -9.9 | +6.5 / -11.8 |
| Surplus Stems - Harkee | 5.0 | -10.4 | +5.6 / -3.4 | +10.6 / -10.1 | 630-1000 | +11.3 / -10.1 | 630-1000,pan=-0.2..0.2 | +3.9 / -2.1 | +12.2 / -10.2 | +7.0 / -10.4 |
| Surplus Stems - Lunar Yank | 6.2 | -13.7 | +5.8 / -3.9 | +10.0 / -11.4 | 630-1000 | +14.3 / -13.6 | 160-2000,pan=-1..-0.4 | +3.8 / -2.6 | +14.4 / -14.2 | +8.1 / -13.7 |
