# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 30 tracks (mean 13.7 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision). same label: share of the boundaries with the same label on both sides (the annotation: 0.24).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | same label | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.307 | 0.614 | 0.622 | 0.651 | 0.616 | 0.642 | 0.659 | 0.684 | 13.6 | 0.32 | 0.19 | 0.77 | 3.28 |
| s0 | 0.138 | 0.453 | 0.447 | 0.486 | 0.441 | 0.572 | 0.467 | 0.823 | 14.2 | 0.07 | 0.00 | 0.00 | 2.15 |
| r-lsd | 0.211 | 0.433 | 0.416 | 0.583 | 0.604 | 0.618 | 0.610 | 0.697 | 22.5 | 0.00 | 0.00 | 0.00 | 30.76 |

## Per track

| id | song | s F@0.5 / F@3 / PF | s0 F@0.5 / F@3 / PF | r-lsd F@0.5 / F@3 / PF |
|---|---|---|---|---|
| 976 | Art Matthies - Morning Dew | 0.07 / 0.29 / 0.59 | 0.00 / 0.18 / 0.32 | 0.00 / 0.32 / 0.47 |
| 980 | August Solstice - Georgia Peach w_Scott Stiert | 0.24 / 0.35 / 0.37 | 0.00 / 0.19 / 0.36 | 0.00 / 0.40 / 0.40 |
| 982 | BLT - Tupelo Honey | 0.18 / 0.55 / 0.52 | 0.00 / 0.43 / 0.28 | 0.10 / 0.23 / 0.49 |
| 988 | Barefootin - Wondering Where The Lions Are Bruce Cockburn | 0.29 / 0.47 / 0.52 | 0.19 / 0.39 / 0.29 | 0.19 / 0.42 / 0.45 |
| 1244 | Matthew Shadley Band - 5 GYPSY DREAM | 0.71 / 0.79 / 0.66 | 0.38 / 0.54 / 0.44 | 0.14 / 0.64 / 0.68 |
| 1247 | Mer - Tina Lynn | 0.47 / 0.73 / 0.71 | 0.07 / 0.62 / 0.68 | 0.50 / 0.57 / 0.70 |
| 1253 | Monacy - Twisted | 0.37 / 0.67 / 0.77 | 0.41 / 0.62 / 0.62 | 0.29 / 0.51 / 0.50 |
| 1259 | Motion Pictures - Dont Do It | 0.36 / 0.73 / 0.51 | 0.06 / 0.61 / 0.38 | 0.40 / 0.40 / 0.74 |
| 1270 | Nationwide Coverage - Crossroads | 0.36 / 0.64 / 0.47 | 0.07 / 0.50 / 0.24 | 0.12 / 0.12 / 0.81 |
| 1280 | Old Man Brown - Difference Of Some Kind | 0.06 / 0.58 / 0.77 | 0.14 / 0.48 / 0.65 | 0.12 / 0.48 / 0.76 |
| 1282 | On the One - Schlickside | 0.42 / 0.58 / 0.57 | 0.43 / 0.61 / 0.64 | 0.20 / 0.40 / 0.51 |
| 1296 | Polydypsia - First Tube | 0.27 / 0.55 / 0.54 | 0.00 / 0.35 / 0.31 | 0.09 / 0.43 / 0.62 |
| 1298 | Post Junction - Evolution | 0.21 / 0.64 / 0.62 | 0.26 / 0.39 / 0.35 | 0.06 / 0.52 / 0.48 |
| 1324 | Rumpke Mountain Boys - rumpkemb032808set2t02flac | 0.29 / 0.57 / 0.63 | 0.00 / 0.25 / 0.40 | 0.00 / 0.16 / 0.39 |
| 1325 | Runaway Truck Ramp - Let Him Go On Mama | 0.43 / 0.43 / 0.83 | 0.36 / 0.43 / 0.81 | 0.16 / 0.24 / 0.71 |
| 1331 | Savage Henry - Waldo Found Dead | 0.18 / 0.48 / 0.39 | 0.11 / 0.39 / 0.78 | 0.48 / 0.67 / 0.71 |
| 1334 | Secret Government - Troubled Times | 0.35 / 0.52 / 0.58 | 0.00 / 0.23 / 0.40 | 0.23 / 0.38 / 0.52 |
| 1347 | Slightly Stoopid - Train 2 | 0.50 / 0.50 / 0.58 | 0.12 / 0.59 / 0.40 | 0.19 / 0.38 / 0.43 |
| 1352 | Snuckafoo - Bucket of Ham | 0.28 / 0.69 / 0.84 | 0.00 / 0.37 / 0.49 | 0.29 / 0.63 / 0.67 |
| 1358 | Southern Culture On The Skids - The Wet Spot | 0.27 / 0.64 / 0.58 | 0.09 / 0.45 / 0.30 | 0.00 / 0.48 / 0.49 |
| 1389 | The Agrarians - The Dead Relative to the Breathing | 0.21 / 0.42 / 0.65 | 0.09 / 0.18 / 0.43 | 0.10 / 0.48 / 0.54 |
| 1396 | The Band Cover Band Band - Stagefright | 0.42 / 0.67 / 0.55 | 0.14 / 0.57 / 0.60 | 0.15 / 0.44 / 0.60 |
| 1399 | The Birdhive Boys - Carolina In The Pines | 0.35 / 0.78 / 0.63 | 0.09 / 0.70 / 0.30 | 0.03 / 0.29 / 0.40 |
| 1404 | The Cruize Brothers - I Wonder Why Are You So Mean To Me | 0.00 / 0.52 / 0.70 | 0.00 / 0.28 / 0.35 | 0.28 / 0.37 / 0.48 |
| 1412 | The Great Big No! - Silver City > | 0.57 / 0.93 / 0.60 | 0.08 / 0.67 / 0.47 | 0.20 / 0.30 / 0.67 |
| 1420 | The Lost - Aint To Proud To Beg | 0.43 / 0.78 / 0.70 | 0.00 / 0.58 / 0.47 | 0.50 / 0.57 / 0.73 |
| 1429 | The Pluckin Grassholes - Sweet Little Miss Blue Eyes | 0.15 / 0.69 / 0.51 | 0.07 / 0.40 / 0.33 | 0.34 / 0.51 / 0.63 |
| 1432 | The Red Hots - McMichens Breakdown | 0.08 / 0.90 / 0.74 | 0.63 / 0.68 / 0.31 | 0.37 / 0.48 / 0.75 |
| 1458 | Ubiquitone - Meatball | 0.30 / 0.70 / 0.76 | 0.18 / 0.45 / 0.57 | 0.47 / 0.59 / 0.92 |
| 1477 | Yo Mamas Big Fat Booty Band - Hot Pizazz | 0.36 / 0.64 / 0.61 | 0.16 / 0.48 / 0.27 | 0.33 / 0.58 / 0.84 |
