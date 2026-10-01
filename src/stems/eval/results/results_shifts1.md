# Stems A/B: RiffMaster app pipeline vs raw `demucs -n htdemucs_ft`

MUSDB18 7-second previews, test set, 50 tracks. museval BSSEval v4 SDR (dB), 1 s windows, SiSEC18 aggregation (median over windows per track, then median over tracks). Mean over tracks shown too.
A side: `riffmaster.exe --load <track> --tab stems --stems-separate --stems-wait --stems-shifts 1 --stems-export <dir>` (one headless app run per song, fresh cache). B side: `python -m demucs -n htdemucs_ft` at defaults (shifts 1, overlap 0.25, int16 WAV, clip-mode rescale).

| Stem | A: our app (median) | B: raw demucs CLI (median) | A - B | A mean | B mean | A vs B agreement SDR | Published (full MUSDB18-HQ) |
|---|---|---|---|---|---|---|---|
| drums | 9.48 | 9.42 | +0.07 | 9.84 | 9.83 | 24.8 | 10.08 |
| bass | 9.60 | 9.67 | -0.07 | 9.07 | 9.19 | 21.2 | 10.39 |
| other | 5.65 | 5.70 | -0.06 | 5.24 | 5.21 | 20.8 | 6.32 |
| vocals | 8.55 | 8.63 | -0.09 | 8.38 | 8.39 | 24.3 | 9.20 |
| all | 8.32 | 8.36 | -0.04 | 8.13 | 8.15 |  | 9.00 |

Published numbers are for full-length MUSDB18-HQ tracks (Rouard et al. 2023, Table 1); the 7 s previews are harder (little context, MP4/AAC-coded references), so compare A to B, not to the published row.

## Fidelity checks (A side)
- stem length == mixture length (no truncation): 50/50 tracks
- float32 WAV output (no int16 quantisation): 50/50; B side int16: 50/50
- 44.1 kHz output, input never resampled (MUSDB is 44.1 kHz): 50/50
- max |sample| over all A stems: 0.827; samples beyond +-1.0 kept un-clipped: 0 (B would rescale those stems)
- cache: {"track": "AM Contra - Heart Peripheral", "seconds": 0.71, "cache_hit": true, "exit": 0}

## Timing
- A per-song wall time (app start + decode + separation + load + export): median 23.4 s
- B: {"seconds_total": 879.8, "tracks": 50, "exit": 0}

## Per track (median SDR over 1 s windows)

| Track | A drums | A bass | A other | A vocals | B drums | B bass | B other | B vocals |
|---|---|---|---|---|---|---|---|---|
| AM Contra - Heart Peripheral | 7.82 | 4.82 | 0.69 | 11.50 | 7.77 | 4.83 | 0.96 | 11.45 |
| Al James - Schoolboy Facination | 6.75 | 14.18 | 5.87 | 9.49 | 6.63 | 14.04 | 5.83 | 9.50 |
| Angels In Amplifiers - I'm Alright | 6.64 | 9.80 | 7.61 | 10.73 | 6.61 | 9.88 | 7.53 | 10.69 |
| Arise - Run Run Run | -2.09 | 13.32 | 0.87 | 9.79 | -2.05 | 13.84 | 0.91 | 9.92 |
| BKS - Bulldozer | 10.73 | 8.96 | 5.16 | 6.69 | 10.74 | 8.96 | 5.21 | 6.61 |
| BKS - Too Much | 10.00 | 14.08 | 6.18 | 11.43 | 10.06 | 14.34 | 6.21 | 11.33 |
| Ben Carrigan - We'll Talk About It All Tonight | 10.10 | 15.51 | 5.76 | 6.31 | 10.16 | 15.56 | 5.79 | 6.26 |
| Bobby Nobody - Stitch Up | 6.96 | 5.79 | 6.10 | 9.93 | 6.97 | 6.15 | 5.99 | 9.94 |
| Buitraker - Revo X | 13.59 | 10.75 | 7.36 | 4.85 | 13.56 | 10.68 | 7.35 | 4.75 |
| Carlos Gonzalez - A Place For Us | 6.31 | -0.26 | 5.43 | 7.87 | 6.34 | -0.21 | 5.42 | 7.91 |
| Cristina Vane - So Easy | 14.13 | 6.19 | 4.29 | 16.12 | 14.22 | 6.13 | 4.25 | 15.89 |
| Detsky Sad - Walkie Talkie | 8.84 | 4.80 | 2.20 | 11.18 | 8.87 | 5.38 | 2.21 | 11.15 |
| Enda Reilly - Cur An Long Ag Seol | 15.09 | 9.86 | 9.04 | 12.97 | 15.07 | 10.18 | 9.03 | 12.95 |
| Forkupines - Semantics | 8.71 | 9.18 | 7.11 | 9.12 | 8.68 | 9.22 | 7.12 | 9.13 |
| Georgia Wonder - Siren | 10.96 | 10.47 | 6.12 | 8.50 | 11.05 | 9.85 | 6.08 | 8.58 |
| Girls Under Glass - We Feel Alright | 7.39 | 2.26 | 4.50 | 6.07 | 7.41 | 2.45 | 4.48 | 6.12 |
| Hollow Ground - Ill Fate | 6.89 | 4.03 | 4.50 | 7.70 | 6.99 | 3.99 | 4.53 | 7.71 |
| James Elder & Mark M Thompson - The English Actor | 6.74 | 11.20 | 5.54 | 5.89 | 6.72 | 11.31 | 5.66 | 5.94 |
| Juliet's Rescue - Heartbeats | 17.92 | -4.14 | 3.96 | 11.53 | 17.89 | -4.13 | 4.01 | 11.44 |
| Little Chicago's Finest - My Own | 14.04 | 18.43 | 6.30 | 7.13 | 13.97 | 18.56 | 6.30 | 7.47 |
| Louis Cressy Band - Good Time | 8.75 | 11.82 | 8.42 | 8.60 | 8.75 | 11.82 | 8.64 | 8.68 |
| Lyndsey Ollard - Catching Up | 8.68 | 9.40 | 5.98 | 12.49 | 8.60 | 10.06 | 6.11 | 11.92 |
| M.E.R.C. Music - Knockout | 9.43 | 16.15 | 4.60 | 7.97 | 9.40 | 16.46 | 4.74 | 7.63 |
| Moosmusic - Big Dummy Shake | 11.73 | 11.27 | 6.09 | 13.37 | 11.74 | 11.15 | 5.75 | 13.47 |
| Motor Tapes - Shore | 10.86 | 10.05 | 9.74 | 0.00 | 10.97 | 9.50 | 9.73 | 0.00 |
| Mu - Too Bright | 16.21 | 7.61 | 7.79 | 15.39 | 16.10 | 7.77 | 7.70 | 15.51 |
| Nerve 9 - Pray For The Rain | 14.28 | 6.89 | 4.49 | 8.12 | 14.25 | 7.06 | 4.41 | 8.04 |
| PR - Happy Daze | 15.33 | 12.32 | 2.60 | -8.67 | 15.15 | 16.54 | 1.16 | -8.44 |
| PR - Oh No | 7.93 | 0.01 | -0.17 | 0.24 | 7.89 | 0.01 | -0.17 | 0.37 |
| Punkdisco - Oral Hygiene | 3.08 | 2.97 | -0.41 | 10.24 | 2.90 | 2.94 | -0.26 | 10.37 |
| Raft Monk - Tiring | 8.06 | 6.33 | 3.73 | 6.72 | 8.10 | 6.52 | 3.76 | 6.64 |
| Sambasevam Shanmugam - Kaathaadi | 17.41 | 10.61 | 7.06 | 11.72 | 17.47 | 10.57 | 6.91 | 11.65 |
| Secretariat - Borderline | 4.59 | 7.47 | 7.21 | 8.38 | 4.47 | 7.04 | 7.29 | 8.53 |
| Secretariat - Over The Top | 9.46 | 10.59 | 5.17 | 11.38 | 9.40 | 10.56 | 5.09 | 11.38 |
| Side Effects Project - Sing With Me | 14.93 | 15.18 | 5.17 | 13.19 | 14.84 | 14.96 | 5.25 | 13.02 |
| Signe Jakobsen - What Have You Done To Me | 4.51 | -2.01 | 3.61 | 11.47 | 4.63 | -1.95 | 3.64 | 11.57 |
| Skelpolu - Resurrection | 10.49 | 14.01 | -0.28 | 0.68 | 10.46 | 13.82 | -0.98 | 1.88 |
| Speak Softly - Broken Man | 8.85 | 18.12 | 9.20 | 7.54 | 8.76 | 17.84 | 9.16 | 7.60 |
| Speak Softly - Like Horses | 7.01 | 21.64 | 5.76 | 5.86 | 6.88 | 21.86 | 5.92 | 5.53 |
| The Doppler Shift - Atrophy | 11.12 | 5.99 | 5.95 | 7.43 | 11.41 | 6.21 | 5.81 | 7.38 |
| The Easton Ellises (Baumi) - SDRNR | 11.51 | 6.57 | 1.22 | 4.36 | 11.49 | 6.62 | 1.42 | 4.43 |
| The Easton Ellises - Falcon 69 | 9.59 | 7.27 | 3.74 | 5.23 | 9.58 | 7.38 | 3.76 | 5.24 |
| The Long Wait - Dark Horses | 9.02 | 11.69 | 6.84 | 9.90 | 8.94 | 11.37 | 6.81 | 9.95 |
| The Mountaineering Club - Mallory | 12.93 | 13.19 | 4.83 | 9.64 | 12.97 | 13.19 | 4.79 | 9.55 |
| The Sunshine Garcia Band - For I Am The Moon | 11.27 | 14.64 | 9.41 | 12.77 | 11.33 | 14.32 | 9.29 | 12.77 |
| Timboz - Pony | 4.65 | 1.36 | 8.18 | 5.67 | 4.68 | 1.41 | 8.17 | 5.63 |
| Tom McKenzie - Directions | 15.48 | 6.93 | 1.91 | 7.39 | 15.57 | 6.81 | 1.95 | 7.30 |
| Triviul feat. The Fiend - Widow | 6.06 | 16.59 | 4.63 | 10.83 | 6.09 | 16.75 | 4.72 | 10.91 |
| We Fell From The Sky - Not You | 11.80 | 4.13 | 8.23 | 6.94 | 11.81 | 4.35 | 8.34 | 6.97 |
| Zeno - Signs | 9.51 | 5.43 | 6.77 | 9.12 | 9.43 | 5.36 | 6.81 | 9.14 |
