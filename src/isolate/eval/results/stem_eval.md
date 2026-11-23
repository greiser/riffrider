# Round 10 (iso-stem): the guitar from its stem, true stems through the app's own mask

## S1: the guided state on opening Isolate (stems cached, the whole excerpt as the loop)

| excerpt | gain dB | guitar kept dB | state |
|---|---|---|---|
| AlbumDB - An Evening To Myself | +13.66 | -2.42 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Diva | +12.24 | -3.88 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Extraordinary | +16.93 | -2.21 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Great British Summer | +17.35 | -2.89 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - It Aint Easy (To Mend A Heart) | +11.72 | -2.29 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Karma | +10.23 | -2.39 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Let The Light In | +15.66 | -3.29 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Magistrates | +17.18 | -2.30 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - No More Mr Nice Guy | +19.70 | -2.18 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| AlbumDB - Take On The Seas | +17.07 | -1.31 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| MedleyDB - Liz Nelson - Rainfall | +13.67 | -0.38 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| Surplus Stems - Harkee | +11.73 | -0.35 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |
| Surplus Stems - Lunar Yank | +9.74 | -0.36 | stemMask True, on True, 20-20000 Hz, stereo window False, guiding True |

Mean gain **+14.38 dB** (bar +12), mean kept **-2.02 dB** (bar -3), +8 dB keeping -6 dB on **13 of 13** (bar 12): PASS

S1b (the same mask through --isolate-batch stem=mask): mean +14.38 / -2.02 dB; largest difference to S1 0.0000 dB

## S2: two guitars, spot 1 of the stem view

| mix | apart | stem only: lead over rhythm + rest, lead kept | spot 1 | improves | spot 1 box | |
|---|---|---|---|---|---|---|
| A1-stereo-left | True (stereo) | +12.74, -2.20 | +19.35, -2.19 | +6.60 | 200-5000 Hz, stereo -0.88..1.00 | PASS |
| A2-stereo-right | True (stereo) | +9.36, -3.89 | +16.23, -5.85 | +6.87 | 200-5000 Hz, stereo -1.00..0.88 | PASS |
| A3-register | True (register) | +15.48, -2.21 | +25.41, -4.19 | +9.92 | 678-20000 Hz, stereo full | PASS |
| O1-overlap | False (overlap) | +13.33, -2.18 | +15.74, -6.77 | +2.41 | 604-20000 Hz, stereo full | no bar |
| O2-overlap | False (overlap) | +12.32, -3.34 | +19.35, -12.97 | +7.03 | 1522-20000 Hz, stereo full | no bar |
| O3-overlap | False (overlap) | +2.53, -0.35 | +2.56, -1.55 | +0.02 | 107-1810 Hz, stereo -0.44..0.36 | no bar |

Apart mixes passing: **3 of 3** (bar 3 of 3)

## S3: the stem state narrowed to the (p6) box

| excerpt | p6 box | stem only | stem + p6 box (kept) | loss | mix-only p6 box (kept) |
|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | f=169.5141-208.9979,amount=-40,pan=-0.5875..0.6250 | +13.66 | +15.42 (-9.54) | -1.76 | +10.01 (-5.79) |
| AlbumDB - Diva | f=146.7206-489.9570,amount=-40,pan=-1.0000..-0.0500 | +12.24 | +13.33 (-10.09) | -1.09 | +6.09 (-5.47) |
| AlbumDB - Extraordinary | f=227.9138-312.0146,amount=-40,pan=-1.0000..0.8000 | +16.93 | +17.30 (-8.75) | -0.37 | +8.17 (-5.43) |
| AlbumDB - Great British Summer | f=195.8486-1421.2748,amount=-40,pan=-1.0000..-0.0625 | +17.35 | +19.95 (-8.73) | -2.61 | +9.66 (-5.65) |
| AlbumDB - It Aint Easy (To Mend A Heart) | f=168.9032-209.7538,amount=-40,pan=-0.5875..0.9375 | +11.72 | +14.41 (-7.53) | -2.68 | +9.14 (-5.65) |
| AlbumDB - Karma | f=216.6809-361.7907,amount=-40,pan=-0.4375..0.9000 | +10.23 | +14.97 (-7.64) | -4.74 | +6.19 (-5.40) |
| AlbumDB - Let The Light In | f=95.1366-134.5434,amount=-40,pan=-1.0000..0.9000 | +15.66 | +16.64 (-10.81) | -0.98 | +5.18 (-5.69) |
| AlbumDB - Magistrates | f=246.7537-1045.7059,amount=-40,pan=0.1625..0.7375 | +17.18 | +18.26 (-6.32) | -1.08 | +14.25 (-5.53) |
| AlbumDB - No More Mr Nice Guy | f=1636.1562-4213.1340,amount=-40,pan=-0.7125..0.4250 | +19.70 | +25.72 (-7.42) | -6.02 | +10.75 (-5.81) |
| AlbumDB - Take On The Seas | f=268.1172-292.3838,amount=-40,pan=-0.5375..0.8125 | +17.07 | +22.04 (-6.68) | -4.97 | +19.98 (-5.46) |
| MedleyDB - Liz Nelson - Rainfall | f=75.5099-116.4523,amount=-40,pan=-0.1250..0.1375 | +13.67 | +32.85 (-5.07) | -19.18 | +32.40 (-5.06) |
| Surplus Stems - Harkee | f=357.8935-2505.1445,amount=-40,pan=-0.0500..0.0500 | +11.73 | +14.32 (-5.54) | -2.59 | +10.98 (-5.66) |
| Surplus Stems - Lunar Yank | f=352.7624-2460.3305,amount=-40 | +9.74 | +13.97 (-5.96) | -4.23 | +7.50 (-5.60) |

Largest loss **-0.37 dB** (bar 0.5): PASS

## Reference (info)

| excerpt | SI-SDR mix | stem itself | stem-share mask | app stem vs native_std (dB) | no model: box 1 gain / kept |
|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | -6.05 | +9.32 | +4.74 | 338.2 | - |
| AlbumDB - Diva | -7.27 | +5.85 | +1.07 | 337.7 | - |
| AlbumDB - Extraordinary | -9.18 | +10.67 | +4.73 | 336.1 | - |
| AlbumDB - Great British Summer | -10.07 | +8.55 | +3.30 | 334.1 | - |
| AlbumDB - It Aint Easy (To Mend A Heart) | -2.98 | +10.38 | +5.80 | 341.8 | - |
| AlbumDB - Karma | -7.38 | +12.17 | +1.60 | 336.6 | - |
| AlbumDB - Let The Light In | -8.81 | +10.39 | +3.06 | 335.7 | - |
| AlbumDB - Magistrates | -9.32 | +9.00 | +3.83 | 332.6 | - |
| AlbumDB - No More Mr Nice Guy | -10.94 | +9.51 | +4.63 | 332.3 | - |
| AlbumDB - Take On The Seas | -6.60 | +13.19 | +7.78 | 338.7 | - |
| MedleyDB - Liz Nelson - Rainfall | +1.61 | +21.31 | +13.34 | 342.4 | - |
| Surplus Stems - Harkee | +4.95 | +20.36 | +14.13 | 343.9 | - |
| Surplus Stems - Lunar Yank | +6.22 | +20.45 | +13.60 | 345.9 | - |
