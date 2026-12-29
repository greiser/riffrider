# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 44 tracks (mean 14.1 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision). same label: share of the boundaries with the same label on both sides (the annotation: 0.20).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | same label | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.429 | 0.558 | 0.595 | 0.591 | 0.611 | 0.615 | 0.654 | 0.645 | 13.2 | 0.43 | 0.09 | 1.00 | 4.19 |
| old | 0.324 | 0.597 | 0.613 | 0.637 | 0.626 | 0.658 | 0.687 | 0.682 | 13.8 | 0.28 | 0.09 | 0.99 | 3.76 |

## Per track

| id | song | s F@0.5 / F@3 / PF | old F@0.5 / F@3 / PF |
|---|---|---|---|
| 976 | Art Matthies - Morning Dew | 0.00 / 0.18 / 0.87 | 0.06 / 0.26 / 0.54 |
| 980 | August Solstice - Georgia Peach w_Scott Stiert | 0.35 / 0.47 / 0.47 | 0.53 / 0.63 / 0.57 |
| 982 | BLT - Tupelo Honey | 0.22 / 0.44 / 0.44 | 0.18 / 0.55 / 0.52 |
| 988 | Barefootin - Wondering Where The Lions Are Bruce Cockburn | 0.51 / 0.51 / 0.53 | 0.35 / 0.59 / 0.51 |
| 1244 | Matthew Shadley Band - 5 GYPSY DREAM | 0.52 / 0.65 / 0.62 | 0.77 / 0.85 / 0.75 |
| 1247 | Mer - Tina Lynn | 0.73 / 0.87 / 0.63 | 0.48 / 0.76 / 0.65 |
| 1253 | Monacy - Twisted | 0.56 / 0.62 / 0.78 | 0.44 / 0.74 / 0.76 |
| 1259 | Motion Pictures - Dont Do It | 0.46 / 0.51 / 0.51 | 0.28 / 0.61 / 0.48 |
| 1270 | Nationwide Coverage - Crossroads | 0.74 / 0.74 / 0.42 | 0.27 / 0.55 / 0.44 |
| 1280 | Old Man Brown - Difference Of Some Kind | 0.44 / 0.59 / 0.57 | 0.06 / 0.62 / 0.85 |
| 1282 | On the One - Schlickside | 0.52 / 0.52 / 0.45 | 0.46 / 0.62 / 0.43 |
| 1296 | Polydypsia - First Tube | 0.37 / 0.44 / 0.56 | 0.27 / 0.55 / 0.58 |
| 1298 | Post Junction - Evolution | 0.41 / 0.62 / 0.60 | 0.20 / 0.67 / 0.60 |
| 1324 | Rumpke Mountain Boys - rumpkemb032808set2t02flac | 0.14 / 0.43 / 0.56 | 0.33 / 0.56 / 0.56 |
| 1325 | Runaway Truck Ramp - Let Him Go On Mama | 0.83 / 0.83 / 0.83 | 0.36 / 0.36 / 0.83 |
| 1331 | Savage Henry - Waldo Found Dead | 0.20 / 0.33 / 0.46 | 0.17 / 0.51 / 0.73 |
| 1334 | Secret Government - Troubled Times | 0.45 / 0.55 / 0.51 | 0.35 / 0.61 / 0.60 |
| 1347 | Slightly Stoopid - Train 2 | 0.63 / 0.74 / 0.53 | 0.59 / 0.59 / 0.58 |
| 1352 | Snuckafoo - Bucket of Ham | 0.38 / 0.54 / 0.82 | 0.24 / 0.61 / 0.80 |
| 1358 | Southern Culture On The Skids - The Wet Spot | 0.60 / 0.80 / 0.61 | 0.21 / 0.63 / 0.51 |
| 1389 | The Agrarians - The Dead Relative to the Breathing | 0.44 / 0.67 / 0.61 | 0.12 / 0.35 / 0.86 |
| 1396 | The Band Cover Band Band - Stagefright | 0.44 / 0.59 / 0.70 | 0.40 / 0.64 / 0.68 |
| 1399 | The Birdhive Boys - Carolina In The Pines | 0.50 / 0.90 / 0.76 | 0.26 / 0.70 / 0.60 |
| 1404 | The Cruize Brothers - I Wonder Why Are You So Mean To Me | 0.36 / 0.71 / 0.60 | 0.00 / 0.54 / 0.65 |
| 1412 | The Great Big No! - Silver City > | 0.62 / 0.62 / 0.71 | 0.57 / 0.93 / 0.70 |
| 1420 | The Lost - Aint To Proud To Beg | 0.67 / 0.75 / 0.79 | 0.43 / 0.78 / 0.73 |
| 1429 | The Pluckin Grassholes - Sweet Little Miss Blue Eyes | 0.43 / 0.52 / 0.59 | 0.14 / 0.71 / 0.57 |
| 1432 | The Red Hots - McMichens Breakdown | 0.07 / 0.14 / 0.66 | 0.08 / 0.90 / 0.91 |
| 1458 | Ubiquitone - Meatball | 0.36 / 0.45 / 0.90 | 0.27 / 0.64 / 0.80 |
| 1477 | Yo Mamas Big Fat Booty Band - Hot Pizazz | 0.61 / 0.70 / 0.82 | 0.36 / 0.64 / 0.65 |
| 1044 | Charlie Sexton - Wishing Tree | 0.36 / 0.36 / 0.54 | 0.38 / 0.50 / 0.55 |
| 1072 | Dann Ottemiller - Cowgirl | 0.24 / 0.40 / 0.38 | 0.30 / 0.48 / 0.44 |
| 1148 | Groove Trust - groovetrust20030315shnf_filesxml | 0.41 / 0.41 / 0.46 | 0.32 / 0.58 / 0.48 |
| 1165 | High on the Hog - Little Black Eyed Susie | 0.29 / 0.36 / 0.64 | 0.67 / 0.67 / 0.59 |
| 1190 | Jims Big Ego - She Said He Said | 0.35 / 0.50 / 0.46 | 0.37 / 0.50 / 0.44 |
| 1194 | John Mullins - Intrepid Traveler | 0.09 / 0.43 / 0.74 | 0.42 / 0.42 / 0.62 |
| 1210 | Kings In Disguise - The Jigs Up | 0.58 / 0.58 / 0.51 | 0.60 / 0.70 / 0.56 |
| 1364 | State Your Mind - Sparks From The Fire | 0.71 / 0.75 / 0.70 | 0.47 / 0.51 / 0.67 |
| 1387 | Terrapin Moon - LAZY RIVER ROAD | 0.35 / 0.40 / 0.42 | 0.21 / 0.36 / 0.50 |
| 1406 | The Dirtbombs - dirtbombs20050715d01t05flac | 0.33 / 0.67 / 0.59 | 0.35 / 0.35 / 0.58 |
| 1422 | The Milkcrate Rustlers - banjo picking girl | 0.12 / 0.12 / 0.69 | 0.24 / 0.56 / 0.86 |
| 1444 | The Vivid Tangerines - One Man Band | 0.67 / 0.67 / 0.72 | 0.53 / 0.84 / 0.72 |
| 1451 | Tim Lee - Real Bad Habit | 0.33 / 0.67 / 0.56 | 0.00 / 0.71 / 0.57 |
| 1474 | Works Progress Administration - Its Over Now | 0.46 / 0.77 / 0.59 | 0.14 / 0.43 / 0.56 |
