# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 12 tracks (mean 13.5 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.194 | 0.593 | 0.581 | 0.653 | 0.589 | 0.636 | 0.662 | 0.666 | 13.8 | 0.00 | 0.00 | 2.57 |
| s0 | 0.172 | 0.477 | 0.480 | 0.501 | 0.439 | 0.576 | 0.475 | 0.808 | 13.8 | 0.00 | 0.00 | 1.83 |
| r-lsd | 0.183 | 0.385 | 0.355 | 0.502 | 0.612 | 0.660 | 0.665 | 0.704 | 19.8 | 0.00 | 0.00 | 29.17 |
| r-ai1 | 0.398 | 0.553 | 0.542 | 0.602 | 0.502 | 0.561 | 0.534 | 0.640 | 13.8 | 0.31 | 0.74 | 434.95 |

## Per track

| id | song | s F@0.5 / F@3 / PF | s0 F@0.5 / F@3 / PF | r-lsd F@0.5 / F@3 / PF | r-ai1 F@0.5 / F@3 / PF |
|---|---|---|---|---|---|
| 957 | 40 Rod Lightning - Tip My Glass | 0.27 / 0.67 / 0.61 | 0.08 / 0.31 / 0.60 | 0.08 / 0.17 / 0.39 | 0.71 / 0.79 / 0.47 |
| 1016 | Bonjour  Ganesh! - Lazy Days | 0.32 / 0.71 / 0.56 | 0.07 / 0.37 / 0.49 | 0.17 / 0.48 / 0.52 | 0.37 / 0.37 / 0.38 |
| 1020 | Brave Combo - Samba? | 0.24 / 0.56 / 0.37 | 0.37 / 0.59 / 0.55 | 0.29 / 0.50 / 0.44 | 0.24 / 0.40 / 0.28 |
| 1023 | Brian Adam Ant - James Alley Blues | 0.08 / 0.42 / 0.80 | 0.00 / 0.46 / 0.52 | 0.07 / 0.62 / 0.81 | 0.33 / 0.67 / 0.68 |
| 1035 | Calvin Russell - Wild  Wild West | 0.26 / 0.58 / 0.53 | 0.07 / 0.69 / 0.37 | 0.47 / 0.67 / 0.73 | 0.57 / 0.64 / 0.47 |
| 1050 | Chicago Farmer - Going Up the Country ** % | 0.15 / 0.38 / 0.76 | 0.00 / 0.00 / 0.61 | 0.11 / 0.11 / 0.78 | 0.56 / 0.64 / 0.51 |
| 1093 | Earth Bombs Mars - Cannibal | 0.23 / 0.69 / 0.60 | 0.64 / 0.72 / 0.32 | 0.16 / 0.37 / 0.55 | 0.64 / 0.71 / 0.48 |
| 1154 | Hairy Larry - Sitting On Top Of The World | 0.05 / 0.63 / 0.49 | 0.05 / 0.62 / 0.18 | 0.11 / 0.29 / 0.66 | 0.21 / 0.47 / 0.44 |
| 1215 | L-Block - Jam | 0.20 / 0.53 / 0.57 | 0.30 / 0.37 / 0.37 | 0.09 / 0.15 / 0.56 | 0.29 / 0.36 / 0.62 |
| 1238 | Manatawny Creek Ramblers - Dont Slip Away on me Tonight | 0.26 / 0.87 / 0.54 | 0.17 / 0.78 / 0.40 | 0.11 / 0.43 / 0.55 | 0.27 / 0.73 / 0.54 |
| 1274 | ODeath - odeath2008051801flac | 0.26 / 0.78 / 0.72 | 0.10 / 0.48 / 0.61 | 0.40 / 0.70 / 0.76 | 0.45 / 0.73 / 0.51 |
| 1382 | Suzanne Michell Trio - Amazing Grace | 0.00 / 0.29 / 0.53 | 0.22 / 0.33 / 0.26 | 0.14 / 0.14 / 0.59 | 0.12 / 0.12 / 0.65 |
