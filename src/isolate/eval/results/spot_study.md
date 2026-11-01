# Spot study (round 7, iteration 5): spots that isolate the guitar AND keep its tone

`spot_study.py` (see its docstring). Every box of the map's spot grid scored with the TRUE stems through a static
model of the filter's mask (true) and by the app's own estimate (est) from several guitar-share variants; spot 1 =
the best estimated gain among the boxes whose estimated keep is at least K. 13 eval excerpts (whole 25 s excerpt as
the loop, no model); dev = 29 windows of 25 s of the same 10 AlbumDB songs outside the excerpts (the 3 per song where
the true guitar is loudest against the rest; mostly not solos). Model vs the app's mask: the app measures spot 1
about 0.3 dB more isolation and 0.5 dB less keep than the model (fit_eval.md has the app-measured rows).

Oracle restricted to boxes that keep at least -6 dB (on this coarse grid): eval +11.5 dB, dev +9.1 dB. Per excerpt
the best box keeping at least -9 dB: +13.7 dB mean (eval).

## Spot 1, eval excerpts (model; gain / keep in dB, mean over 13)

| share used for the estimate | K | gain | keep | above +5 dB | readout error (spot 1) |
|---|---|---|---|---|---|
| iteration 4 (pooled per cell, no keep floor) | - | +13.3 | -20.7 | 12 | 8.1 |
| pooled per cell | -12 | +10.1 | -9.9 | 11 | 6.3 |
| pooled per cell | -10 | +10.0 | -8.0 | 11 | 6.3 |
| pooled, sharpened x3 | -11 | +10.9 | -8.7 | 12 | - |
| each frame's own share | -12 | +11.1 | -9.7 | 12 | 6.7 |
| each frame's own, sharpened x3 | -9 | +11.65 | -9.0 | 13 | 3.4 |
| each frame's own, sharpened x4 | -8 | +11.63 | -8.65 | 13 | 3.0 |
| **each frame's own, sharpened x4.5 (shipped)** | **-7.5** | **+11.63** | **-8.23** | **13** | **3.1** |
| each frame's own, sharpened x5 | -7.5 | +11.83 | -8.48 | 13 | - |
| the same x4.5 with the trees on every 4th frame only (the map's quick pass) | -7.5 | about 1.9 dB less (x3, K -9: +9.79 / -9.46, 11 of 13) | | | |

The frames between the trees' frames interpolated cost about 1.9 dB of isolation, so the map's last pass now runs
the trees on every frame (the first picture, at about 0.5 s, still interpolates; the spots are refined when the map
is finished, about 2 s for a 25 s loop).

## Dev windows (model)

| share | K | gain | keep | above +5 dB |
|---|---|---|---|---|
| pooled per cell | -8 | +5.1 | -8.4 | 14 of 29 |
| pooled per cell | -12 | +5.7 | -12.7 | 18 of 29 |
| each frame's own, sharpened x4.5 (shipped) | -7.5 | +7.1 | -14.2 | 21 of 29 |

On the dev windows the sharpening isolates more but the estimated keep is far too optimistic (-14 dB true at an
estimated -7.5): where the guitar is not the solo the trees take other parts for guitar. The choice was made on the
eval excerpts; this is the main caveat of iteration 5.

## Readout calibration (tried, not kept)

A linear correction of the estimated gain (from the estimated gain, keep, the loop's estimated guitar level, the
box's width) did not hold up: fitted on the dev windows and tested on the excerpts the mean error grew from 4.6 to
5.6 dB; leave-one-track-out over both sets 5.0 dB. The readout shows the estimate as it is.
