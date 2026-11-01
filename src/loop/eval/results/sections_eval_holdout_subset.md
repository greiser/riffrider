# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 30 tracks (mean 13.7 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision). same label: share of the boundaries with the same label on both sides (the annotation: 0.24).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | same label | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.309 | 0.622 | 0.622 | 0.669 | 0.648 | 0.668 | 0.691 | 0.713 | 14.1 | 0.30 | 0.09 | 0.99 | 2.63 |
| s0 | 0.138 | 0.453 | 0.447 | 0.486 | 0.441 | 0.572 | 0.467 | 0.823 | 14.2 | 0.07 | 0.00 | 0.00 | 2.15 |
| r-lsd | 0.223 | 0.430 | 0.414 | 0.575 | 0.604 | 0.619 | 0.611 | 0.697 | 22.5 | 0.00 | 0.00 | 0.00 | 18.30 |
| r-ai1 | 0.425 | 0.577 | 0.540 | 0.654 | 0.561 | 0.577 | 0.573 | 0.654 | 15.7 | 0.48 | 0.51 | 0.38 | 929.10 |

## Per track

| id | song | s F@0.5 / F@3 / PF | s0 F@0.5 / F@3 / PF | r-lsd F@0.5 / F@3 / PF | r-ai1 F@0.5 / F@3 / PF |
|---|---|---|---|---|---|
| 976 | Art Matthies - Morning Dew | 0.06 / 0.26 / 0.54 | 0.00 / 0.18 / 0.32 | 0.00 / 0.32 / 0.47 | 0.00 / 0.40 / 0.81 |
| 980 | August Solstice - Georgia Peach w_Scott Stiert | 0.53 / 0.63 / 0.57 | 0.00 / 0.19 / 0.36 | 0.27 / 0.40 / 0.40 | 0.27 / 0.45 / 0.49 |
| 982 | BLT - Tupelo Honey | 0.18 / 0.55 / 0.52 | 0.00 / 0.43 / 0.28 | 0.13 / 0.23 / 0.49 | 0.24 / 0.53 / 0.46 |
| 988 | Barefootin - Wondering Where The Lions Are Bruce Cockburn | 0.35 / 0.59 / 0.51 | 0.19 / 0.39 / 0.29 | 0.23 / 0.42 / 0.46 | 0.53 / 0.59 / 0.74 |
| 1244 | Matthew Shadley Band - 5 GYPSY DREAM | 0.77 / 0.85 / 0.75 | 0.38 / 0.54 / 0.44 | 0.50 / 0.64 / 0.70 | 0.67 / 0.96 / 0.70 |
| 1247 | Mer - Tina Lynn | 0.48 / 0.76 / 0.65 | 0.07 / 0.62 / 0.68 | 0.36 / 0.57 / 0.70 | 0.53 / 0.71 / 0.79 |
| 1253 | Monacy - Twisted | 0.44 / 0.74 / 0.76 | 0.41 / 0.62 / 0.62 | 0.29 / 0.46 / 0.50 | 0.56 / 0.75 / 0.56 |
| 1259 | Motion Pictures - Dont Do It | 0.28 / 0.61 / 0.48 | 0.06 / 0.61 / 0.38 | 0.32 / 0.40 / 0.74 | 0.34 / 0.46 / 0.48 |
| 1270 | Nationwide Coverage - Crossroads | 0.27 / 0.55 / 0.44 | 0.07 / 0.50 / 0.24 | 0.12 / 0.12 / 0.82 | 0.75 / 0.83 / 0.59 |
| 1280 | Old Man Brown - Difference Of Some Kind | 0.06 / 0.62 / 0.85 | 0.14 / 0.48 / 0.65 | 0.12 / 0.48 / 0.76 | 0.42 / 0.55 / 0.61 |
| 1282 | On the One - Schlickside | 0.46 / 0.62 / 0.43 | 0.43 / 0.61 / 0.64 | 0.20 / 0.40 / 0.51 | 0.41 / 0.41 / 0.50 |
| 1296 | Polydypsia - First Tube | 0.27 / 0.55 / 0.58 | 0.00 / 0.35 / 0.31 | 0.35 / 0.43 / 0.62 | 0.50 / 0.60 / 0.86 |
| 1298 | Post Junction - Evolution | 0.20 / 0.67 / 0.60 | 0.26 / 0.39 / 0.35 | 0.06 / 0.52 / 0.47 | 0.30 / 0.73 / 0.41 |
| 1324 | Rumpke Mountain Boys - rumpkemb032808set2t02flac | 0.33 / 0.56 / 0.56 | 0.00 / 0.25 / 0.40 | 0.00 / 0.14 / 0.39 | 0.23 / 0.23 / 0.60 |
| 1325 | Runaway Truck Ramp - Let Him Go On Mama | 0.36 / 0.36 / 0.83 | 0.36 / 0.43 / 0.81 | 0.16 / 0.24 / 0.71 | 0.72 / 0.78 / 0.62 |
| 1331 | Savage Henry - Waldo Found Dead | 0.17 / 0.51 / 0.73 | 0.11 / 0.39 / 0.78 | 0.42 / 0.73 / 0.71 | 0.42 / 0.47 / 0.26 |
| 1334 | Secret Government - Troubled Times | 0.35 / 0.61 / 0.60 | 0.00 / 0.23 / 0.40 | 0.08 / 0.38 / 0.52 | 0.22 / 0.37 / 0.62 |
| 1347 | Slightly Stoopid - Train 2 | 0.59 / 0.59 / 0.58 | 0.12 / 0.59 / 0.40 | 0.19 / 0.38 / 0.43 | 0.56 / 0.56 / 0.45 |
| 1352 | Snuckafoo - Bucket of Ham | 0.24 / 0.61 / 0.80 | 0.00 / 0.37 / 0.49 | 0.40 / 0.63 / 0.67 | 0.29 / 0.50 / 0.59 |
| 1358 | Southern Culture On The Skids - The Wet Spot | 0.21 / 0.63 / 0.51 | 0.09 / 0.45 / 0.30 | 0.32 / 0.40 / 0.50 | 0.63 / 0.63 / 0.54 |
| 1389 | The Agrarians - The Dead Relative to the Breathing | 0.12 / 0.35 / 0.86 | 0.09 / 0.18 / 0.43 | 0.19 / 0.48 / 0.54 | 0.36 / 0.64 / 0.47 |
| 1396 | The Band Cover Band Band - Stagefright | 0.40 / 0.64 / 0.68 | 0.14 / 0.57 / 0.60 | 0.22 / 0.44 / 0.59 | 0.47 / 0.47 / 0.34 |
| 1399 | The Birdhive Boys - Carolina In The Pines | 0.26 / 0.70 / 0.60 | 0.09 / 0.70 / 0.30 | 0.03 / 0.29 / 0.40 | 0.58 / 0.83 / 0.44 |
| 1404 | The Cruize Brothers - I Wonder Why Are You So Mean To Me | 0.00 / 0.54 / 0.65 | 0.00 / 0.28 / 0.35 | 0.28 / 0.37 / 0.48 | 0.32 / 0.64 / 0.66 |
| 1412 | The Great Big No! - Silver City > | 0.57 / 0.93 / 0.70 | 0.08 / 0.67 / 0.47 | 0.20 / 0.30 / 0.67 | 0.57 / 0.79 / 0.42 |
| 1420 | The Lost - Aint To Proud To Beg | 0.43 / 0.78 / 0.73 | 0.00 / 0.58 / 0.47 | 0.36 / 0.57 / 0.73 | 0.64 / 0.72 / 0.74 |
| 1429 | The Pluckin Grassholes - Sweet Little Miss Blue Eyes | 0.14 / 0.71 / 0.57 | 0.07 / 0.40 / 0.33 | 0.00 / 0.51 / 0.63 | 0.31 / 0.62 / 0.45 |
| 1432 | The Red Hots - McMichens Breakdown | 0.08 / 0.90 / 0.91 | 0.63 / 0.68 / 0.31 | 0.42 / 0.48 / 0.77 | 0.05 / 0.20 / 0.60 |
| 1458 | Ubiquitone - Meatball | 0.27 / 0.64 / 0.80 | 0.18 / 0.45 / 0.57 | 0.24 / 0.59 / 0.92 | 0.28 / 0.34 / 0.62 |
| 1477 | Yo Mamas Big Fat Booty Band - Hot Pizazz | 0.36 / 0.64 / 0.65 | 0.16 / 0.48 / 0.27 | 0.25 / 0.58 / 0.84 | 0.56 / 0.56 / 0.43 |
