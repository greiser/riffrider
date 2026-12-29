# Song sections: evaluation

SALAMI, Internet Archive subset, first annotator, uppercase (large-scale) level; 60 tracks (mean 13.2 annotated segments). mir_eval: boundary F at 0.5 s and 3 s (trim: start and end not counted), pairwise frame-clustering F, NCE F (and its over / under scores). Solo: annotated solo time (functional level) inside sections labeled Solo (recall) and our Solo time inside an annotated solo (precision). same label: share of the boundaries with the same label on both sides (the annotation: 0.22).

| row | F@0.5s | F@3s | P@3s | R@3s | pairwise F | NCE F | NCE over | NCE under | sections | same label | solo recall | solo precision | analysis max (s) |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| s | 0.411 | 0.595 | 0.617 | 0.633 | 0.630 | 0.648 | 0.675 | 0.682 | 12.8 | 0.40 | 0.05 | 0.70 | 5.14 |
| old | 0.320 | 0.592 | 0.609 | 0.627 | 0.614 | 0.653 | 0.644 | 0.707 | 12.8 | 0.23 | 0.05 | 0.74 | 3.31 |

## Per track

| id | song | s F@0.5 / F@3 / PF | old F@0.5 / F@3 / PF |
|---|---|---|---|
| 957 | 40 Rod Lightning - Tip My Glass | 0.88 / 0.96 / 0.70 | 0.25 / 0.67 / 0.57 |
| 958 | 5point - Rap Medley | 0.29 / 0.46 / 0.63 | 0.31 / 0.38 / 0.67 |
| 968 | Al and the Transamericans - Quinn the Eskimo The Mighty Quinn | 0.22 / 0.67 / 0.65 | 0.24 / 0.65 / 0.70 |
| 972 | Almost Acoustic Band - High Mountain Girls Can Love* | 0.00 / 0.43 / 0.55 | 0.48 / 0.76 / 0.63 |
| 983 | Backyard Tire Fire - Honey To A Bee > Jam | 0.35 / 0.35 / 0.48 | 0.21 / 0.48 / 0.45 |
| 991 | Barry Melton Band - Jesse James | 0.67 / 0.67 / 0.67 | 0.31 / 0.54 / 0.61 |
| 996 | Ben Gibbard - A Lack of Color | 0.20 / 0.30 / 0.48 | 0.21 / 0.48 / 0.56 |
| 1000 | Big Island Shindig - Hideout** 6:39 | 0.06 / 0.44 / 0.76 | 0.21 / 0.34 / 0.71 |
| 1008 | Blacklite - Special Roll> 6:59 | 0.32 / 0.42 / 0.61 | 0.09 / 0.18 / 0.54 |
| 1014 | Blues and Lasers - 22xs | 0.45 / 0.45 / 0.52 | 0.28 / 0.41 / 0.48 |
| 1016 | Bonjour  Ganesh! - Lazy Days | 0.44 / 0.59 / 0.36 | 0.36 / 0.64 / 0.48 |
| 1020 | Brave Combo - Samba? | 0.42 / 0.67 / 0.69 | 0.46 / 0.69 / 0.45 |
| 1023 | Brian Adam Ant - James Alley Blues | 0.27 / 0.40 / 0.91 | 0.19 / 0.48 / 0.90 |
| 1024 | Britt Daniel - Who Makes Your Money | 0.58 / 0.75 / 0.64 | 0.38 / 0.48 / 0.71 |
| 1026 | Brownfish - evil man | 0.29 / 0.38 / 0.47 | 0.00 / 0.50 / 0.40 |
| 1027 | Brushfire Stankgrass - Panthertown | 0.48 / 0.64 / 0.81 | 0.43 / 0.87 / 0.82 |
| 1035 | Calvin Russell - Wild  Wild West | 0.61 / 0.70 / 0.69 | 0.36 / 0.43 / 0.54 |
| 1043 | Central Garage - cg2008101008flac | 0.74 / 0.86 / 0.60 | 0.40 / 0.48 / 0.67 |
| 1047 | Chatham County Line - Unknown | 0.42 / 0.50 / 0.52 | 0.40 / 0.64 / 0.60 |
| 1050 | Chicago Farmer - Going Up the Country ** % | 0.58 / 0.75 / 0.70 | 0.09 / 0.43 / 0.71 |
| 1067 | Damon Bramblett - The Years Look Good On You | 0.40 / 0.70 / 0.56 | 0.18 / 0.55 / 0.55 |
| 1069 | Dan Whitaker and The Shinebenders - Dead Flowers | 0.58 / 0.58 / 0.58 | 0.43 / 0.57 / 0.66 |
| 1077 | Dead Floyd - Not Now John | 0.57 / 0.64 / 0.80 | 0.44 / 0.59 / 0.56 |
| 1091 | Duke Junior and The Smokey Boots - Roadhouse Rag TAKE 1 | 0.48 / 0.69 / 0.63 | 0.31 / 0.56 / 0.56 |
| 1093 | Earth Bombs Mars - Cannibal | 0.69 / 0.69 / 0.48 | 0.46 / 0.77 / 0.58 |
| 1107 | Eric Martinez - Ways and Means | 0.19 / 0.62 / 0.44 | 0.28 / 0.69 / 0.40 |
| 1120 | Frank Smith - You Just Like To Lose | 0.44 / 0.74 / 0.53 | 0.18 / 0.55 / 0.43 |
| 1122 | Frog Holler - What Went Down | 0.62 / 0.77 / 0.68 | 0.44 / 0.89 / 0.77 |
| 1142 | Grateful Dead - Playin In The Band > | 0.13 / 0.53 / 0.70 | 0.00 / 0.57 / 0.81 |
| 1147 | Grilled Lincolns - Man Aint Shit | 0.42 / 0.50 / 0.57 | 0.70 / 0.80 / 0.54 |
| 1154 | Hairy Larry - Sitting On Top Of The World | 0.11 / 0.50 / 0.61 | 0.36 / 0.42 / 0.49 |
| 1156 | Hank Williams III - Life of Sin | 0.45 / 0.64 / 0.54 | 0.24 / 0.35 / 0.46 |
| 1180 | Jackass Flats - Mr Spaceman The Byrds | 0.58 / 0.67 / 0.54 | 0.56 / 0.72 / 0.55 |
| 1182 | JamesHunnicutt - Risk The Fall | 0.30 / 0.60 / 0.72 | 0.29 / 0.57 / 0.48 |
| 1189 | JiMiller Band - jimiller20080711d2t06flac | 0.26 / 0.26 / 0.51 | 0.25 / 0.33 / 0.54 |
| 1191 | Jo Henley - If Gods My Pilot | 0.44 / 0.74 / 0.65 | 0.45 / 0.77 / 0.73 |
| 1195 | John Scarpulla and Brian Shafer - 14 Crazy Rider | 0.45 / 0.73 / 0.68 | 0.10 / 0.86 / 0.80 |
| 1200 | Jono Manson - Heart Of The Rhythm | 0.53 / 0.80 / 0.49 | 0.48 / 0.69 / 0.42 |
| 1203 | Junior and Transportation - Opposites Attract | 0.56 / 0.56 / 0.57 | 0.32 / 0.54 / 0.34 |
| 1206 | Kasey Rausch - I Dont Want To Spoil the Party | 0.24 / 0.59 / 0.72 | 0.57 / 0.86 / 0.75 |
| 1215 | L-Block - Jam | 0.46 / 0.46 / 0.49 | 0.33 / 0.50 / 0.55 |
| 1216 | Lake Shore Vibe - Confused Me | 0.80 / 0.80 / 0.55 | 0.59 / 0.67 / 0.55 |
| 1219 | Lauren DeRose - Moveout Blues | 0.16 / 0.56 / 0.69 | 0.16 / 0.88 / 0.68 |
| 1226 | London File - Jam > | 0.15 / 0.46 / 0.69 | 0.18 / 0.36 / 0.66 |
| 1235 | Malpass Brothers - When I Stop Dreaming Louvin Brothers | 0.25 / 0.50 / 0.63 | 0.10 / 0.38 / 0.58 |
| 1238 | Manatawny Creek Ramblers - Dont Slip Away on me Tonight | 0.45 / 0.64 / 0.66 | 0.73 / 0.82 / 0.67 |
| 1242 | Mark Jungers [Band] - Bad Liver And A Broken Heart Scott Nolan | 0.29 / 0.48 / 0.59 | 0.22 / 0.89 / 0.69 |
| 1246 | Megan Slankard - Planets | 0.22 / 0.59 / 0.64 | 0.14 / 0.34 / 0.50 |
| 1250 | Missing String Band - The Trouble That Im In | 0.64 / 0.91 / 0.87 | 0.52 / 0.70 / 0.78 |
| 1261 | Mr Babers Neighbors: The Solar String Band - Lookout Rock | 0.15 / 0.46 / 0.98 | 0.21 / 0.63 / 0.89 |
| 1274 | ODeath - odeath2008051801flac | 0.19 / 0.57 / 0.53 | 0.19 / 0.86 / 0.80 |
| 1368 | Steve Johnson [Band] - Walls Of Jordan | 0.57 / 0.71 / 0.56 | 0.33 / 0.78 / 0.56 |
| 1373 | Stratton and Moore - Walk On By | 0.36 / 0.43 / 0.63 | 0.07 / 0.55 / 0.64 |
| 1382 | Suzanne Michell Trio - Amazing Grace | 0.20 / 0.40 / 0.82 | 0.17 / 0.17 / 0.47 |
| 1395 | The BAJA Collective - 02 Lion | 0.54 / 0.69 / 0.62 | 0.38 / 0.76 / 0.63 |
| 1400 | The Bloody 9s - Bicycle | 0.42 / 0.73 / 0.49 | 0.52 / 0.77 / 0.71 |
| 1448 | Throwing Muses - Not Too Soon | 0.31 / 0.44 / 0.86 | 0.15 / 0.30 / 0.86 |
| 1469 | Whitey Morgan and the 78s - Prove It All To You | 0.67 / 0.67 / 0.69 | 0.70 / 0.70 / 0.67 |
| 1472 | WonderBread Band - Cold Duck Time | 0.67 / 0.77 / 0.46 | 0.50 / 0.67 / 0.46 |
| 1485 | bad apples - lucky day | 0.40 / 0.53 / 0.89 | 0.35 / 0.61 / 0.90 |
