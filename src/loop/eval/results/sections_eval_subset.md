# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 30 tracks (mean 12.2 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision). same label: share of the boundaries with the same label on both sides (the annotation: 0.15).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | same label | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.306 | 0.580 | 0.594 | 0.619 | 0.594 | 0.628 | 0.646 | 0.643 | 12.0 | 0.27 | 0.10 | 0.63 | 2.64 |
| s0 | 0.112 | 0.418 | 0.401 | 0.486 | 0.439 | 0.581 | 0.475 | 0.800 | 13.9 | 0.07 | 0.00 | 0.00 | 1.85 |
| r-lsd | 0.218 | 0.404 | 0.381 | 0.526 | 0.605 | 0.642 | 0.672 | 0.659 | 17.1 | 0.00 | 0.00 | 0.00 | 29.17 |
| r-ai1 | 0.380 | 0.533 | 0.499 | 0.631 | 0.517 | 0.553 | 0.539 | 0.615 | 14.3 | 0.40 | 0.42 | 0.69 | 603.56 |

## Per track

| id | song | s F@0.5 / F@3 / PF | s0 F@0.5 / F@3 / PF | r-lsd F@0.5 / F@3 / PF | r-ai1 F@0.5 / F@3 / PF |
|---|---|---|---|---|---|
| 957 | 40 Rod Lightning - Tip My Glass | 0.35 / 0.70 / 0.62 | 0.08 / 0.31 / 0.60 | 0.08 / 0.17 / 0.39 | 0.71 / 0.79 / 0.47 |
| 972 | Almost Acoustic Band - High Mountain Girls Can Love* | 0.48 / 0.76 / 0.64 | 0.09 / 0.61 / 0.44 | 0.29 / 0.41 / 0.43 | 0.63 / 0.84 / 0.73 |
| 1000 | Big Island Shindig - Hideout** 6:39 | 0.15 / 0.30 / 0.45 | 0.14 / 0.36 / 0.44 | 0.09 / 0.43 / 0.89 | 0.18 / 0.30 / 0.55 |
| 1008 | Blacklite - Special Roll> 6:59 | 0.09 / 0.18 / 0.51 | 0.09 / 0.27 / 0.47 | 0.25 / 0.25 / 0.50 | 0.29 / 0.29 / 0.44 |
| 1014 | Blues and Lasers - 22xs | 0.29 / 0.43 / 0.44 | 0.08 / 0.38 / 0.40 | 0.13 / 0.13 / 0.53 | 0.40 / 0.40 / 0.37 |
| 1016 | Bonjour  Ganesh! - Lazy Days | 0.34 / 0.62 / 0.47 | 0.07 / 0.37 / 0.49 | 0.17 / 0.48 / 0.52 | 0.37 / 0.37 / 0.38 |
| 1020 | Brave Combo - Samba? | 0.48 / 0.64 / 0.51 | 0.37 / 0.59 / 0.55 | 0.29 / 0.50 / 0.44 | 0.24 / 0.40 / 0.28 |
| 1023 | Brian Adam Ant - James Alley Blues | 0.25 / 0.50 / 0.61 | 0.00 / 0.46 / 0.52 | 0.07 / 0.62 / 0.81 | 0.33 / 0.67 / 0.68 |
| 1035 | Calvin Russell - Wild  Wild West | 0.37 / 0.44 / 0.56 | 0.07 / 0.69 / 0.37 | 0.47 / 0.67 / 0.73 | 0.57 / 0.64 / 0.47 |
| 1047 | Chatham County Line - Unknown | 0.40 / 0.60 / 0.49 | 0.20 / 0.47 / 0.31 | 0.11 / 0.61 / 0.40 | 0.21 / 0.62 / 0.44 |
| 1050 | Chicago Farmer - Going Up the Country ** % | 0.09 / 0.43 / 0.68 | 0.00 / 0.00 / 0.61 | 0.11 / 0.11 / 0.78 | 0.56 / 0.64 / 0.51 |
| 1069 | Dan Whitaker and The Shinebenders - Dead Flowers | 0.43 / 0.64 / 0.68 | 0.13 / 0.65 / 0.42 | 0.27 / 0.27 / 0.52 | 0.62 / 0.69 / 0.60 |
| 1077 | Dead Floyd - Not Now John | 0.55 / 0.73 / 0.88 | 0.00 / 0.50 / 0.59 | 0.20 / 0.60 / 0.75 | 0.40 / 0.47 / 0.59 |
| 1093 | Earth Bombs Mars - Cannibal | 0.48 / 0.80 / 0.66 | 0.64 / 0.72 / 0.32 | 0.16 / 0.37 / 0.55 | 0.64 / 0.71 / 0.48 |
| 1107 | Eric Martinez - Ways and Means | 0.28 / 0.76 / 0.42 | 0.00 / 0.31 / 0.36 | 0.08 / 0.24 / 0.47 | 0.00 / 0.60 / 0.42 |
| 1120 | Frank Smith - You Just Like To Lose | 0.17 / 0.61 / 0.43 | 0.07 / 0.29 / 0.27 | 0.29 / 0.59 / 0.43 | 0.67 / 0.67 / 0.39 |
| 1122 | Frog Holler - What Went Down | 0.46 / 0.85 / 0.60 | 0.00 / 0.14 / 0.39 | 0.08 / 0.25 / 0.85 | 0.57 / 0.64 / 0.51 |
| 1142 | Grateful Dead - Playin In The Band > | 0.00 / 0.57 / 0.74 | 0.00 / 0.30 / 0.51 | 0.15 / 0.31 / 0.63 | 0.27 / 0.67 / 0.56 |
| 1154 | Hairy Larry - Sitting On Top Of The World | 0.50 / 0.56 / 0.48 | 0.05 / 0.62 / 0.18 | 0.11 / 0.29 / 0.66 | 0.21 / 0.47 / 0.44 |
| 1156 | Hank Williams III - Life of Sin | 0.22 / 0.44 / 0.51 | 0.24 / 0.47 / 0.62 | 0.70 / 0.70 / 0.66 | 0.48 / 0.57 / 0.49 |
| 1182 | JamesHunnicutt - Risk The Fall | 0.29 / 0.57 / 0.62 | 0.12 / 0.38 / 0.52 | 0.10 / 0.24 / 0.34 | 0.33 / 0.44 / 0.64 |
| 1189 | JiMiller Band - jimiller20080711d2t06flac | 0.26 / 0.35 / 0.50 | 0.00 / 0.29 / 0.44 | 0.18 / 0.27 / 0.51 | 0.32 / 0.32 / 0.54 |
| 1215 | L-Block - Jam | 0.19 / 0.38 / 0.63 | 0.30 / 0.37 / 0.37 | 0.09 / 0.15 / 0.56 | 0.29 / 0.36 / 0.62 |
| 1219 | Lauren DeRose - Moveout Blues | 0.16 / 0.88 / 0.68 | 0.14 / 0.41 / 0.39 | 0.36 / 0.61 / 0.65 | 0.20 / 0.40 / 0.45 |
| 1226 | London File - Jam > | 0.18 / 0.36 / 0.65 | 0.00 / 0.31 / 0.36 | 0.17 / 0.33 / 0.64 | 0.36 / 0.36 / 0.57 |
| 1238 | Manatawny Creek Ramblers - Dont Slip Away on me Tonight | 0.73 / 0.82 / 0.61 | 0.17 / 0.78 / 0.40 | 0.11 / 0.43 / 0.55 | 0.27 / 0.73 / 0.54 |
| 1274 | ODeath - odeath2008051801flac | 0.19 / 0.86 / 0.68 | 0.10 / 0.48 / 0.61 | 0.40 / 0.70 / 0.76 | 0.45 / 0.73 / 0.51 |
| 1382 | Suzanne Michell Trio - Amazing Grace | 0.14 / 0.29 / 0.52 | 0.22 / 0.33 / 0.26 | 0.14 / 0.14 / 0.59 | 0.12 / 0.12 / 0.65 |
| 1395 | The BAJA Collective - 02 Lion | 0.36 / 0.73 / 0.63 | 0.00 / 0.61 / 0.70 | 0.56 / 0.78 / 0.66 | 0.44 / 0.67 / 0.68 |
| 1485 | bad apples - lucky day | 0.30 / 0.60 / 0.90 | 0.00 / 0.08 / 0.27 | 0.30 / 0.48 / 0.91 | 0.25 / 0.42 / 0.52 |
