# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 60 tracks (mean 13.2 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.256 | 0.587 | 0.566 | 0.662 | 0.611 | 0.650 | 0.660 | 0.685 | 14.3 | 0.00 | 0.00 | 3.58 |
| s0 | 0.143 | 0.462 | 0.446 | 0.515 | 0.421 | 0.565 | 0.455 | 0.816 | 14.2 | 0.00 | 0.00 | 2.24 |
| r-lsd | 0.209 | 0.415 | 0.393 | 0.537 | 0.622 | 0.640 | 0.635 | 0.695 | 19.2 | 0.00 | 0.00 | 29.25 |

## Per track

| id | song | s F@0.5 / F@3 / PF | s0 F@0.5 / F@3 / PF | r-lsd F@0.5 / F@3 / PF |
|---|---|---|---|---|
| 957 | 40 Rod Lightning - Tip My Glass | 0.27 / 0.67 / 0.61 | 0.08 / 0.31 / 0.60 | 0.08 / 0.17 / 0.39 |
| 958 | 5point - Rap Medley | 0.14 / 0.48 / 0.70 | 0.15 / 0.44 / 0.37 | 0.17 / 0.52 / 0.78 |
| 968 | Al and the Transamericans - Quinn the Eskimo The Mighty Quinn | 0.18 / 0.65 / 0.72 | 0.06 / 0.61 / 0.40 | 0.05 / 0.47 / 0.65 |
| 972 | Almost Acoustic Band - High Mountain Girls Can Love* | 0.40 / 0.70 / 0.64 | 0.09 / 0.61 / 0.44 | 0.29 / 0.41 / 0.43 |
| 983 | Backyard Tire Fire - Honey To A Bee > Jam | 0.11 / 0.65 / 0.52 | 0.00 / 0.44 / 0.45 | 0.00 / 0.26 / 0.70 |
| 991 | Barry Melton Band - Jesse James | 0.18 / 0.42 / 0.51 | 0.50 / 0.57 / 0.25 | 0.03 / 0.34 / 0.42 |
| 996 | Ben Gibbard - A Lack of Color | 0.17 / 0.43 / 0.52 | 0.15 / 0.44 / 0.50 | 0.29 / 0.51 / 0.53 |
| 1000 | Big Island Shindig - Hideout** 6:39 | 0.24 / 0.29 / 0.47 | 0.14 / 0.36 / 0.44 | 0.09 / 0.43 / 0.89 |
| 1008 | Blacklite - Special Roll> 6:59 | 0.07 / 0.14 / 0.45 | 0.09 / 0.27 / 0.47 | 0.25 / 0.25 / 0.50 |
| 1014 | Blues and Lasers - 22xs | 0.15 / 0.46 / 0.60 | 0.08 / 0.38 / 0.40 | 0.13 / 0.13 / 0.53 |
| 1016 | Bonjour  Ganesh! - Lazy Days | 0.32 / 0.71 / 0.56 | 0.07 / 0.37 / 0.49 | 0.17 / 0.48 / 0.52 |
| 1020 | Brave Combo - Samba? | 0.24 / 0.56 / 0.37 | 0.37 / 0.59 / 0.55 | 0.29 / 0.50 / 0.44 |
| 1023 | Brian Adam Ant - James Alley Blues | 0.08 / 0.42 / 0.80 | 0.00 / 0.46 / 0.52 | 0.07 / 0.62 / 0.81 |
| 1024 | Britt Daniel - Who Makes Your Money | 0.42 / 0.67 / 0.58 | 0.25 / 0.58 / 0.51 | 0.53 / 0.60 / 0.88 |
| 1026 | Brownfish - evil man | 0.08 / 0.38 / 0.43 | 0.00 / 0.32 / 0.26 | 0.09 / 0.35 / 0.40 |
| 1027 | Brushfire Stankgrass - Panthertown | 0.22 / 0.67 / 0.67 | 0.08 / 0.56 / 0.57 | 0.10 / 0.67 / 0.76 |
| 1035 | Calvin Russell - Wild  Wild West | 0.26 / 0.58 / 0.53 | 0.07 / 0.69 / 0.37 | 0.47 / 0.67 / 0.73 |
| 1043 | Central Garage - cg2008101008flac | 0.29 / 0.53 / 0.56 | 0.07 / 0.34 / 0.69 | 0.08 / 0.16 / 0.65 |
| 1047 | Chatham County Line - Unknown | 0.21 / 0.64 / 0.56 | 0.20 / 0.47 / 0.31 | 0.11 / 0.61 / 0.40 |
| 1050 | Chicago Farmer - Going Up the Country ** % | 0.15 / 0.38 / 0.76 | 0.00 / 0.00 / 0.61 | 0.11 / 0.11 / 0.78 |
| 1067 | Damon Bramblett - The Years Look Good On You | 0.35 / 0.70 / 0.68 | 0.08 / 0.32 / 0.32 | 0.20 / 0.40 / 0.70 |
| 1069 | Dan Whitaker and The Shinebenders - Dead Flowers | 0.33 / 0.53 / 0.69 | 0.13 / 0.65 / 0.42 | 0.27 / 0.27 / 0.52 |
| 1077 | Dead Floyd - Not Now John | 0.41 / 0.48 / 0.92 | 0.00 / 0.50 / 0.59 | 0.20 / 0.60 / 0.75 |
| 1091 | Duke Junior and The Smokey Boots - Roadhouse Rag TAKE 1 | 0.30 / 0.48 / 0.77 | 0.00 / 0.22 / 0.34 | 0.00 / 0.09 / 0.48 |
| 1093 | Earth Bombs Mars - Cannibal | 0.23 / 0.69 / 0.60 | 0.64 / 0.72 / 0.32 | 0.16 / 0.37 / 0.55 |
| 1107 | Eric Martinez - Ways and Means | 0.24 / 0.61 / 0.47 | 0.00 / 0.31 / 0.36 | 0.08 / 0.24 / 0.47 |
| 1120 | Frank Smith - You Just Like To Lose | 0.08 / 0.69 / 0.41 | 0.07 / 0.29 / 0.27 | 0.29 / 0.59 / 0.43 |
| 1122 | Frog Holler - What Went Down | 0.41 / 0.69 / 0.60 | 0.00 / 0.14 / 0.39 | 0.08 / 0.25 / 0.85 |
| 1142 | Grateful Dead - Playin In The Band > | 0.00 / 0.40 / 0.70 | 0.00 / 0.30 / 0.51 | 0.15 / 0.31 / 0.63 |
| 1147 | Grilled Lincolns - Man Aint Shit | 0.17 / 0.67 / 0.54 | 0.08 / 0.25 / 0.27 | 0.12 / 0.25 / 0.85 |
| 1154 | Hairy Larry - Sitting On Top Of The World | 0.05 / 0.63 / 0.49 | 0.05 / 0.62 / 0.18 | 0.11 / 0.29 / 0.66 |
| 1156 | Hank Williams III - Life of Sin | 0.32 / 0.63 / 0.64 | 0.24 / 0.47 / 0.62 | 0.70 / 0.70 / 0.66 |
| 1180 | Jackass Flats - Mr Spaceman The Byrds | 0.52 / 0.70 / 0.55 | 0.40 / 0.56 / 0.33 | 0.00 / 0.33 / 0.47 |
| 1182 | JamesHunnicutt - Risk The Fall | 0.38 / 0.50 / 0.62 | 0.12 / 0.38 / 0.52 | 0.10 / 0.24 / 0.34 |
| 1189 | JiMiller Band - jimiller20080711d2t06flac | 0.23 / 0.38 / 0.57 | 0.00 / 0.29 / 0.44 | 0.18 / 0.27 / 0.51 |
| 1191 | Jo Henley - If Gods My Pilot | 0.60 / 0.80 / 0.67 | 0.26 / 0.71 / 0.48 | 0.36 / 0.64 / 0.62 |
| 1195 | John Scarpulla and Brian Shafer - 14 Crazy Rider | 0.10 / 0.80 / 0.78 | 0.00 / 0.57 / 0.49 | 0.23 / 0.37 / 0.73 |
| 1200 | Jono Manson - Heart Of The Rhythm | 0.20 / 0.67 / 0.54 | 0.06 / 0.79 / 0.36 | 0.24 / 0.56 / 0.75 |
| 1203 | Junior and Transportation - Opposites Attract | 0.36 / 0.55 / 0.55 | 0.38 / 0.50 / 0.23 | 0.08 / 0.24 / 0.63 |
| 1206 | Kasey Rausch - I Dont Want To Spoil the Party | 0.45 / 0.73 / 0.65 | 0.38 / 0.57 / 0.52 | 0.24 / 0.39 / 0.60 |
| 1215 | L-Block - Jam | 0.20 / 0.53 / 0.57 | 0.30 / 0.37 / 0.37 | 0.09 / 0.15 / 0.56 |
| 1216 | Lake Shore Vibe - Confused Me | 0.34 / 0.76 / 0.54 | 0.22 / 0.67 / 0.31 | 0.12 / 0.38 / 0.52 |
| 1219 | Lauren DeRose - Moveout Blues | 0.07 / 0.83 / 0.82 | 0.14 / 0.41 / 0.39 | 0.36 / 0.61 / 0.65 |
| 1226 | London File - Jam > | 0.00 / 0.40 / 0.65 | 0.00 / 0.31 / 0.36 | 0.17 / 0.33 / 0.64 |
| 1235 | Malpass Brothers - When I Stop Dreaming Louvin Brothers | 0.20 / 0.50 / 0.60 | 0.08 / 0.50 / 0.26 | 0.25 / 0.45 / 0.53 |
| 1238 | Manatawny Creek Ramblers - Dont Slip Away on me Tonight | 0.26 / 0.87 / 0.54 | 0.17 / 0.78 / 0.40 | 0.11 / 0.43 / 0.55 |
| 1242 | Mark Jungers [Band] - Bad Liver And A Broken Heart Scott Nolan | 0.45 / 0.71 / 0.71 | 0.33 / 0.73 / 0.43 | 0.23 / 0.35 / 0.71 |
| 1246 | Megan Slankard - Planets | 0.12 / 0.44 / 0.52 | 0.20 / 0.40 / 0.51 | 0.12 / 0.65 / 0.56 |
| 1250 | Missing String Band - The Trouble That Im In | 0.82 / 0.82 / 0.74 | 0.62 / 0.77 / 0.72 | 0.24 / 0.31 / 0.53 |
| 1261 | Mr Babers Neighbors: The Solar String Band - Lookout Rock | 0.18 / 0.55 / 0.74 | 0.00 / 0.60 / 0.45 | 0.29 / 0.43 / 0.95 |
| 1274 | ODeath - odeath2008051801flac | 0.26 / 0.78 / 0.72 | 0.10 / 0.48 / 0.61 | 0.40 / 0.70 / 0.76 |
| 1368 | Steve Johnson [Band] - Walls Of Jordan | 0.21 / 0.68 / 0.60 | 0.06 / 0.46 / 0.24 | 0.06 / 0.32 / 0.70 |
| 1373 | Stratton and Moore - Walk On By | 0.12 / 0.55 / 0.68 | 0.00 / 0.41 / 0.26 | 0.24 / 0.48 / 0.67 |
| 1382 | Suzanne Michell Trio - Amazing Grace | 0.00 / 0.29 / 0.53 | 0.22 / 0.33 / 0.26 | 0.14 / 0.14 / 0.59 |
| 1395 | The BAJA Collective - 02 Lion | 0.25 / 0.75 / 0.59 | 0.00 / 0.61 / 0.70 | 0.56 / 0.78 / 0.66 |
| 1400 | The Bloody 9s - Bicycle | 0.48 / 0.55 / 0.57 | 0.20 / 0.67 / 0.41 | 0.59 / 0.81 / 0.95 |
| 1448 | Throwing Muses - Not Too Soon | 0.20 / 0.60 / 0.54 | 0.06 / 0.42 / 0.22 | 0.35 / 0.52 / 0.46 |
| 1469 | Whitey Morgan and the 78s - Prove It All To You | 0.57 / 0.67 / 0.66 | 0.48 / 0.56 / 0.55 | 0.32 / 0.42 / 0.60 |
| 1472 | WonderBread Band - Cold Duck Time | 0.35 / 0.65 / 0.47 | 0.06 / 0.18 / 0.37 | 0.36 / 0.48 / 0.40 |
| 1485 | bad apples - lucky day | 0.31 / 0.54 / 0.88 | 0.00 / 0.08 / 0.27 | 0.30 / 0.48 / 0.91 |
