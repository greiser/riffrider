# Guided hand-tuning as a first-time player meets it (round 9, iso-guided)

No model (empty models folder), fresh cache and settings per run, the whole 25 s excerpt as the loop, the Isolate panel opened. See the docstring of guided_eval.py for the states.

| check | result |
|---|---|
| fresh load: the guidance card shown with Use box 1 enabled (1600x900 / 1280x720) | 13 / 13 of 13 |
| fresh load (iteration 4): box 1 ready to hear: Isolate on, the region exactly the map's spot 1, the card says 'Box 1 is on' (1600x900 / 1280x720) | 13 / 13 of 13 |
| Use box 1 makes exactly the map's spot 1 the region | 13 of 13 |
| box 1 widened an octave (high edge): warning shown during the drag / in the callout after it | 7 / 7 of 13 |
| Step back gives box 1 back, no warning | 13 of 13 |
| nothing crowds on the map and no Isolate control is cut off, squeezed or over another, in 10 states x 13 excerpts | 130 of 130 clear |
| widening warning vs the truth (box 1 widened 3 / 6 / 12 / 24 semitones; true gain at least 3 dB below box 1 = lets the band back in) | 11 warned of 12 that let the band back in (recall 0.92); 7 warned of 40 that did not (precision 0.61) |
| widening warning vs the truth, other gestures (low edge, both edges, arrow keys, stereo edge, step by step) | 20 warned of 20 that let the band back in (recall 1.00); 17 warned of 80 that did not (8 of 49 that cost less than 1 dB) |
| widening warning vs the truth, all widenings (high edge and other gestures) | 31 warned of 32 that let the band back in (recall 0.97); 24 warned of 120 that did not (9 of 78 that cost less than 1 dB) |
| six 1-semitone drags of the high edge then Step back gives box 1 | 13 of 13 |

## Per excerpt (box 1 = what the card and the map's guidance line describe; true = through the app's mask with the true stems)

| excerpt | box 1 | est gain / keep | true gain / keep | an octave wider: est / true gain, warned | card lines |
|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | 165-906 Hz, 0.12..0.76 | +7.3 / -8.4 | +9.0 / -7.3 | +7.0 / +9.7, no | Box 1 is on: 165 Hz - 906 Hz, R 12% to R 76% / Press Play: about +7 dB guitar over the rest (estimate, +-4 dB) / Hear it before you change it / Use it as it is. Wider lets the band back in |
| AlbumDB - Diva | 208-539 Hz, -1.00..-0.12 | +7.1 / -8.3 | +8.9 / -9.1 | +6.7 / +8.3, no | Box 1 is on: 208 Hz - 539 Hz, L 100% to L 12% / Press Play: about +7 dB guitar over the rest (estimate, +-4 dB) / Hear it before you change it / Use it as it is. An octave wider: about +5 dB, the band comes back |
| AlbumDB - Extraordinary | 233-302 Hz, -0.52..0.28 | +6.0 / -7.5 | +8.5 / -6.4 | +3.5 / +3.4, yes | Box 1 is on: 233 Hz - 302 Hz, L 52% to R 28% / Press Play: about +6 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +4 dB, the band comes back |
| AlbumDB - Great British Summer | 349-2489 Hz, -1.00..-0.20 | +11.7 / -8.5 | +14.8 / -10.6 | +11.5 / +14.6, no | Box 1 is on: 349 Hz - 2.49 kHz, L 100% to L 20% / Press Play: about +12 dB guitar over the rest (estimate, +-4 dB) / Hear it before you change it / Use it as it is. Wider lets the band back in |
| AlbumDB - It Aint Easy (To Mend A Heart) | 143-185 Hz, 0.04..0.92 | +11.3 / -8.4 | +6.5 / -9.5 | +5.6 / +5.3, yes | Box 1 is on: 143 Hz - 185 Hz, R 4% to R 92% / Press Play: about +11 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +8 dB, the band comes back |
| AlbumDB - Karma | 254-302 Hz, -1.00..0.52 | +10.4 / -7.6 | +7.2 / -10.7 | +1.8 / -0.3, yes | Box 1 is on: 254 Hz - 302 Hz, L 100% to R 52% / Press Play: about +10 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +7 dB, the band comes back |
| AlbumDB - Let The Light In | 1760-3047 Hz, -0.76..0.60 | +10.0 / -9.5 | +9.6 / -11.6 | +7.8 / +6.9, yes | Box 1 is on: 1.76 kHz - 3.05 kHz, L 76% to R 60% / Press Play: about +10 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +7 dB, the band comes back |
| AlbumDB - Magistrates | 233-698 Hz, 0.12..0.84 | +6.9 / -7.5 | +12.4 / -5.9 | +6.2 / +12.7, no | Box 1 is on: 233 Hz - 698 Hz, R 12% to R 84% / Press Play: about +7 dB guitar over the rest (estimate, +-4 dB) / Hear it before you change it / Use it as it is. Wider lets the band back in |
| AlbumDB - No More Mr Nice Guy | 185-302 Hz, 0.04..0.68 | +8.9 / -7.9 | +10.8 / -8.1 | +6.9 / +9.2, yes | Box 1 is on: 185 Hz - 302 Hz, R 4% to R 68% / Press Play: about +9 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +6 dB, the band comes back |
| AlbumDB - Take On The Seas | 254-302 Hz, -0.52..-0.12 | +11.5 / -7.6 | +18.8 / -10.1 | +8.8 / +12.0, yes | Box 1 is on: 254 Hz - 302 Hz, L 52% to L 12% / Press Play: about +11 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +8 dB, the band comes back |
| MedleyDB - Liz Nelson - Rainfall | 92-117 Hz, -0.20..0.04 | +28.3 / -8.0 | +29.7 / -9.7 | +13.6 / +13.2, yes | Box 1 is on: 92 Hz - 117 Hz, stereo L 20% to R 4% / Press Play: about +28 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. An octave wider: about +20 dB, the band comes back |
| Surplus Stems - Harkee | 349-932 Hz, -0.12..0.12 | +8.7 / -7.0 | +8.4 / -6.7 | +8.0 / +9.0, no | Box 1 is on: 349 Hz - 932 Hz, L 12% to R 12% / Press Play: about +9 dB guitar over the rest (estimate, +-4 dB) / Narrow on purpose: it can still sound full. Hear it first / Use it as it is. Wider lets the band back in |
| Surplus Stems - Lunar Yank | 605-3729 Hz, -1.00..1.00 | +16.2 / -7.7 | +8.4 / -7.4 | +12.5 / +6.1, no | Box 1 is on: 605 Hz - 3.73 kHz, full width / Press Play: about +16 dB guitar over the rest (estimate, +-4 dB) / Hear it before you change it / Use it as it is. An octave wider: about +14 dB, the band comes back |

## Widening against the truth

| excerpt | +3 st | +6 st | +12 st | +24 st |
|---|---|---|---|---|
| AlbumDB - An Evening To Myself | est +7.1, true +9.5 (drop -0.5), - | est +7.0, true +9.6 (drop -0.6), - | est +7.0, true +9.7 (drop -0.7), - | est +7.0, true +9.6 (drop -0.6), - |
| AlbumDB - Diva | est +7.1, true +8.9 (drop +0.0), - | est +6.9, true +8.6 (drop +0.4), - | est +6.7, true +8.3 (drop +0.6), - | est +6.1, true +8.4 (drop +0.5), - |
| AlbumDB - Extraordinary | est +5.2, true +7.5 (drop +1.0), - | est +4.7, true +6.4 (drop +2.1), - | est +3.5, true +3.4 (drop +5.1), WARNED | est +1.6, true +1.1 (drop +7.4), WARNED |
| AlbumDB - Great British Summer | est +11.7, true +14.9 (drop -0.1), - | est +11.6, true +14.8 (drop -0.0), - | est +11.5, true +14.6 (drop +0.2), - | est +10.7, true +12.9 (drop +1.9), WARNED |
| AlbumDB - It Aint Easy (To Mend A Heart) | est +10.0, true +7.6 (drop -1.1), - | est +8.1, true +7.4 (drop -0.9), WARNED | est +5.6, true +5.3 (drop +1.1), WARNED | est +3.1, true +3.2 (drop +3.3), WARNED |
| AlbumDB - Karma | est +9.5, true +7.9 (drop -0.7), - | est +6.9, true +5.4 (drop +1.8), WARNED | est +1.8, true -0.3 (drop +7.5), WARNED | est -0.2, true -2.1 (drop +9.3), WARNED |
| AlbumDB - Let The Light In | est +9.4, true +9.1 (drop +0.5), - | est +9.0, true +8.5 (drop +1.1), - | est +7.8, true +6.9 (drop +2.7), WARNED | est +5.7, true +4.1 (drop +5.4), WARNED |
| AlbumDB - Magistrates | est +6.5, true +12.8 (drop -0.4), - | est +6.4, true +12.7 (drop -0.3), - | est +6.2, true +12.7 (drop -0.3), - | est +6.3, true +12.5 (drop -0.1), - |
| AlbumDB - No More Mr Nice Guy | est +8.5, true +10.3 (drop +0.5), - | est +8.2, true +9.9 (drop +0.8), - | est +6.9, true +9.2 (drop +1.5), WARNED | est +5.6, true +8.3 (drop +2.5), WARNED |
| AlbumDB - Take On The Seas | est +10.3, true +14.8 (drop +4.0), - | est +9.7, true +13.3 (drop +5.5), WARNED | est +8.8, true +12.0 (drop +6.8), WARNED | est +8.1, true +10.7 (drop +8.1), WARNED |
| MedleyDB - Liz Nelson - Rainfall | est +23.3, true +30.2 (drop -0.5), - | est +19.1, true +29.9 (drop -0.2), - | est +13.6, true +13.2 (drop +16.5), WARNED | est +6.6, true +5.9 (drop +23.7), WARNED |
| Surplus Stems - Harkee | est +8.7, true +8.6 (drop -0.2), - | est +8.7, true +8.8 (drop -0.4), - | est +8.0, true +9.0 (drop -0.6), - | est +7.4, true +8.4 (drop +0.0), - |
| Surplus Stems - Lunar Yank | est +15.5, true +7.6 (drop +0.8), - | est +14.6, true +7.0 (drop +1.4), - | est +12.5, true +6.1 (drop +2.3), - | est +11.0, true +5.5 (drop +2.9), - |

## Other gestures against the truth (score / threshold = the warning's; not wider = the gesture did not widen box 1)

| excerpt | lo-6 | lo-12 | both+6 | keys-hi+6 | keys-lo-6 | steps-hi+6 | steps-lo-6 | pan-full |
|---|---|---|---|---|---|---|---|---|
| AlbumDB - An Evening To Myself | drop +1.1, score 1.7/3.5, - | drop +1.7, score 2.3/3.5, - | drop -0.5, score 1.1/3.5, - | drop -0.6, score 0.4/3.5, - | drop +1.1, score 1.7/3.5, - | drop -0.6, score 0.4/3.5, - | drop +1.1, score 1.7/3.5, - | drop -0.0, score 0.0/3.5, - |
| AlbumDB - Diva | drop +1.0, score 3.7/3.5, WARNED | drop +1.3, score 5.2/3.5, WARNED | drop +0.9, score 2.4/3.5, - | drop +0.4, score 0.4/3.5, - | drop +1.0, score 3.7/3.5, WARNED | drop +0.4, score 0.4/3.5, - | drop -0.3, score -2.5/3.5, WARNED (not wider) | drop +6.3, score 4.6/3.5, WARNED |
| AlbumDB - Extraordinary | drop +3.3, score 3.6/3.5, WARNED | drop +4.4, score 4.8/3.5, WARNED | drop +3.1, score 3.1/3.5, WARNED | drop +2.1, score 2.1/3.5, - | drop +3.3, score 3.6/3.5, WARNED | drop +2.3, score 2.2/3.5, - | drop +3.3, score 3.6/3.5, WARNED | drop -0.1, score 0.0/3.5, - |
| AlbumDB - Great British Summer | drop +0.2, score 0.1/3.5, - | drop +0.6, score 1.9/3.5, - | drop +0.1, score -0.0/3.5, - | drop -0.0, score 0.1/3.5, - | drop +0.2, score 0.1/3.5, - | drop -0.0, score 0.1/3.5, - | drop +13.7, score -2.3/3.5, - (not wider) | drop +11.2, score 13.3/3.5, WARNED |
| AlbumDB - It Aint Easy (To Mend A Heart) | drop +1.4, score 3.4/3.5, - | drop +2.1, score 5.7/3.5, WARNED | drop -0.1, score 2.9/3.5, - | drop -0.9, score 4.3/3.5, WARNED | drop +1.4, score 2.8/3.5, - | drop -0.9, score 4.3/3.5, WARNED | drop +1.4, score 3.4/3.5, - | drop -0.0, score 0.0/3.5, - |
| AlbumDB - Karma | drop +2.0, score 4.6/3.5, WARNED | drop +2.9, score 9.8/3.5, WARNED | drop +1.1, score 2.5/3.5, - | drop +1.8, score 6.5/3.5, WARNED | drop +2.0, score 2.5/3.5, - | drop +2.2, score 7.2/3.5, WARNED | drop +2.0, score 4.6/3.5, WARNED | drop -0.0, score 0.0/3.5, - |
| AlbumDB - Let The Light In | drop +4.5, score 4.7/3.5, WARNED | drop +6.9, score 10.3/3.5, WARNED | drop +3.2, score 3.6/3.5, WARNED | drop +1.1, score 1.8/3.5, - | drop +4.5, score 4.7/3.5, WARNED | drop +1.2, score 2.0/3.5, WARNED | drop +4.5, score 4.7/3.5, WARNED | drop -0.0, score 0.0/3.5, - |
| AlbumDB - Magistrates | drop +0.6, score 0.4/3.5, - | drop +0.7, score 0.9/3.5, - | drop -0.0, score 0.7/3.5, - | drop -0.3, score 0.9/3.5, - | drop +0.6, score 0.4/3.5, - | drop -0.3, score 0.9/3.5, - | drop +0.6, score 0.4/3.5, - | drop -0.0, score 0.0/3.5, - |
| AlbumDB - No More Mr Nice Guy | drop +0.9, score 4.1/3.5, WARNED | drop +1.8, score 7.8/3.5, WARNED | drop +0.7, score 2.5/3.5, WARNED | drop +0.8, score 1.2/3.5, - | drop +0.9, score 4.1/3.5, WARNED | drop +0.9, score 1.2/3.5, - | drop +0.9, score 4.1/3.5, WARNED | drop -0.0, score 0.0/3.5, - |
| AlbumDB - Take On The Seas | drop +3.7, score 4.4/3.5, WARNED | drop +4.7, score 5.8/3.5, WARNED | drop +4.8, score 2.7/3.5, WARNED | drop +5.5, score 3.1/3.5, WARNED | drop +3.6, score 3.0/3.5, WARNED | drop +5.7, score 3.1/3.5, WARNED | drop +3.7, score 4.4/3.5, WARNED | drop +0.6, score 2.3/3.5, - |
| MedleyDB - Liz Nelson - Rainfall | drop -2.6, score 1.2/3.5, - | drop -2.4, score 1.4/3.5, - | drop -2.6, score 1.8/3.5, - | drop -0.2, score 2.9/3.5, - | drop -2.6, score 1.2/3.5, - | drop -0.2, score 2.9/3.5, - | drop -2.6, score 1.2/3.5, - | drop -0.2, score 0.1/3.5, - |
| Surplus Stems - Harkee | drop +2.3, score 2.5/3.5, - | drop +3.2, score 5.1/3.5, WARNED | drop +1.2, score 1.0/3.5, - | drop -0.4, score 0.2/3.5, - | drop +2.3, score 2.5/3.5, - | drop -0.4, score 0.2/3.5, - | drop +2.3, score 2.5/3.5, - | drop +0.2, score 0.1/3.5, - |
| Surplus Stems - Lunar Yank | drop +1.2, score 0.1/3.5, - | drop +1.6, score -0.1/3.5, - | drop +1.3, score 0.2/3.5, - | drop +1.4, score 0.2/3.5, - | drop +1.2, score 0.1/3.5, - | drop +1.4, score 0.2/3.5, - | drop +7.6, score -4.5/3.5, WARNED (not wider) | - |
