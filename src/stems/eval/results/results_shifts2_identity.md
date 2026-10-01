# Stems A/B: RiffMaster app pipeline vs raw `demucs -n htdemucs_ft`

MUSDB18 7-second previews, test set, 50 tracks. museval BSSEval v4 SDR (dB), 1 s windows, SiSEC18 aggregation (median over windows per track, then median over tracks). Mean over tracks shown too.
A side: `riffmaster.exe --load <track> --tab stems --stems-separate --stems-wait --stems-shifts 2 --stems-export <dir>` (one headless app run per song, fresh cache). B side: `python -m demucs -n htdemucs_ft` at defaults (shifts 1, overlap 0.25, int16 WAV, clip-mode rescale).

| Stem | A: our app (median) | B: raw demucs CLI (median) | A - B | A mean | B mean | A vs B agreement SDR | Published (full MUSDB18-HQ) |
|---|---|---|---|---|---|---|---|
| drums | 9.49 | 9.42 | +0.07 | 9.85 | 9.83 | 25.4 | 10.08 |
| bass | 9.52 | 9.67 | -0.15 | 9.09 | 9.19 | 22.9 | 10.39 |
| other | 5.74 | 5.70 | +0.03 | 5.28 | 5.21 | 22.1 | 6.32 |
| vocals | 8.73 | 8.63 | +0.10 | 8.39 | 8.39 | 25.2 | 9.20 |
| all | 8.37 | 8.36 | +0.01 | 8.15 | 8.15 |  | 9.00 |

Published numbers are for full-length MUSDB18-HQ tracks (Rouard et al. 2023, Table 1); the 7 s previews are harder (little context, MP4/AAC-coded references), so compare A to B, not to the published row.

## Fidelity checks (A side)
- stem length == mixture length (no truncation): 50/50 tracks
- float32 WAV output (no int16 quantisation): 50/50; B side int16: 50/50
- 44.1 kHz output, input never resampled (MUSDB is 44.1 kHz): 50/50
- max |sample| over all A stems: 0.825; samples beyond +-1.0 kept un-clipped: 0 (B would rescale those stems)
- cache: {"track": "AM Contra - Heart Peripheral", "seconds": 0.73, "cache_hit": true, "exit": 0}

## Pipeline identity (deterministic: no random shift on either side, float32 on both)
App `--stems-shifts 0` vs `demucs -n htdemucs_ft --shifts 0 --float32`, same tracks. With the random shift removed, any loss in our decode / normalise / write path would show up here.

| Track | drums max abs diff | bass max abs diff | other max abs diff | vocals max abs diff |
|---|---|---|---|---|
| AM Contra - Heart Peripheral | 0.00e+00 | 0.00e+00 | 0.00e+00 | 0.00e+00 |
| Al James - Schoolboy Facination | 0.00e+00 | 0.00e+00 | 0.00e+00 | 0.00e+00 |
| Angels In Amplifiers - I'm Alright | 0.00e+00 | 0.00e+00 | 0.00e+00 | 0.00e+00 |
| Arise - Run Run Run | 0.00e+00 | 0.00e+00 | 0.00e+00 | 0.00e+00 |
| BKS - Bulldozer | 0.00e+00 | 0.00e+00 | 0.00e+00 | 0.00e+00 |

## Timing
- A per-song wall time (app start + decode + separation + load + export): median 37.3 s
- B: null

## Per track (median SDR over 1 s windows)

| Track | A drums | A bass | A other | A vocals | B drums | B bass | B other | B vocals |
|---|---|---|---|---|---|---|---|---|
| AM Contra - Heart Peripheral | 7.78 | 4.77 | 0.83 | 11.53 | 7.77 | 4.83 | 0.96 | 11.45 |
| Al James - Schoolboy Facination | 6.75 | 14.16 | 5.86 | 9.49 | 6.63 | 14.04 | 5.83 | 9.50 |
| Angels In Amplifiers - I'm Alright | 6.63 | 9.56 | 7.63 | 10.69 | 6.61 | 9.88 | 7.53 | 10.69 |
| Arise - Run Run Run | -2.12 | 13.29 | 0.93 | 9.98 | -2.05 | 13.84 | 0.91 | 9.92 |
| BKS - Bulldozer | 10.76 | 8.92 | 5.20 | 6.72 | 10.74 | 8.96 | 5.21 | 6.61 |
| BKS - Too Much | 10.01 | 14.37 | 6.23 | 11.34 | 10.06 | 14.34 | 6.21 | 11.33 |
| Ben Carrigan - We'll Talk About It All Tonight | 10.19 | 15.77 | 5.85 | 6.22 | 10.16 | 15.56 | 5.79 | 6.26 |
| Bobby Nobody - Stitch Up | 6.90 | 5.75 | 6.09 | 9.96 | 6.97 | 6.15 | 5.99 | 9.94 |
| Buitraker - Revo X | 13.63 | 10.81 | 7.36 | 4.87 | 13.56 | 10.68 | 7.35 | 4.75 |
| Carlos Gonzalez - A Place For Us | 6.32 | -0.34 | 5.41 | 7.90 | 6.34 | -0.21 | 5.42 | 7.91 |
| Cristina Vane - So Easy | 14.13 | 6.18 | 4.53 | 15.95 | 14.22 | 6.13 | 4.25 | 15.89 |
| Detsky Sad - Walkie Talkie | 8.76 | 5.12 | 2.24 | 11.24 | 8.87 | 5.38 | 2.21 | 11.15 |
| Enda Reilly - Cur An Long Ag Seol | 15.02 | 9.93 | 9.04 | 13.19 | 15.07 | 10.18 | 9.03 | 12.95 |
| Forkupines - Semantics | 8.72 | 9.07 | 7.14 | 9.15 | 8.68 | 9.22 | 7.12 | 9.13 |
| Georgia Wonder - Siren | 10.98 | 10.21 | 6.10 | 8.57 | 11.05 | 9.85 | 6.08 | 8.58 |
| Girls Under Glass - We Feel Alright | 7.48 | 2.42 | 4.46 | 6.15 | 7.41 | 2.45 | 4.48 | 6.12 |
| Hollow Ground - Ill Fate | 6.92 | 3.98 | 4.52 | 7.72 | 6.99 | 3.99 | 4.53 | 7.71 |
| James Elder & Mark M Thompson - The English Actor | 6.82 | 11.18 | 5.62 | 5.90 | 6.72 | 11.31 | 5.66 | 5.94 |
| Juliet's Rescue - Heartbeats | 17.90 | -4.04 | 3.99 | 11.51 | 17.89 | -4.13 | 4.01 | 11.44 |
| Little Chicago's Finest - My Own | 14.04 | 18.60 | 6.63 | 7.14 | 13.97 | 18.56 | 6.30 | 7.47 |
| Louis Cressy Band - Good Time | 8.77 | 11.73 | 8.62 | 8.90 | 8.75 | 11.82 | 8.64 | 8.68 |
| Lyndsey Ollard - Catching Up | 8.75 | 9.49 | 6.13 | 12.17 | 8.60 | 10.06 | 6.11 | 11.92 |
| M.E.R.C. Music - Knockout | 9.47 | 16.12 | 4.62 | 7.83 | 9.40 | 16.46 | 4.74 | 7.63 |
| Moosmusic - Big Dummy Shake | 11.77 | 11.34 | 6.02 | 13.50 | 11.74 | 11.15 | 5.75 | 13.47 |
| Motor Tapes - Shore | 10.83 | 9.86 | 9.74 | 0.00 | 10.97 | 9.50 | 9.73 | 0.00 |
| Mu - Too Bright | 16.16 | 7.80 | 7.84 | 15.65 | 16.10 | 7.77 | 7.70 | 15.51 |
| Nerve 9 - Pray For The Rain | 14.32 | 6.93 | 4.54 | 8.08 | 14.25 | 7.06 | 4.41 | 8.04 |
| PR - Happy Daze | 15.34 | 13.06 | 2.69 | -8.89 | 15.15 | 16.54 | 1.16 | -8.44 |
| PR - Oh No | 7.93 | 0.01 | -0.15 | 0.33 | 7.89 | 0.01 | -0.17 | 0.37 |
| Punkdisco - Oral Hygiene | 2.82 | 2.68 | -0.36 | 10.35 | 2.90 | 2.94 | -0.26 | 10.37 |
| Raft Monk - Tiring | 8.13 | 6.60 | 3.77 | 6.74 | 8.10 | 6.52 | 3.76 | 6.64 |
| Sambasevam Shanmugam - Kaathaadi | 17.61 | 10.51 | 7.11 | 11.84 | 17.47 | 10.57 | 6.91 | 11.65 |
| Secretariat - Borderline | 4.78 | 7.50 | 7.21 | 8.50 | 4.47 | 7.04 | 7.29 | 8.53 |
| Secretariat - Over The Top | 9.46 | 10.64 | 5.13 | 11.39 | 9.40 | 10.56 | 5.09 | 11.38 |
| Side Effects Project - Sing With Me | 14.91 | 15.20 | 5.26 | 13.15 | 14.84 | 14.96 | 5.25 | 13.02 |
| Signe Jakobsen - What Have You Done To Me | 4.53 | -1.93 | 3.50 | 11.54 | 4.63 | -1.95 | 3.64 | 11.57 |
| Skelpolu - Resurrection | 10.51 | 14.06 | -0.57 | 0.77 | 10.46 | 13.82 | -0.98 | 1.88 |
| Speak Softly - Broken Man | 8.81 | 18.11 | 9.26 | 7.55 | 8.76 | 17.84 | 9.16 | 7.60 |
| Speak Softly - Like Horses | 7.04 | 21.68 | 5.97 | 5.39 | 6.88 | 21.86 | 5.92 | 5.53 |
| The Doppler Shift - Atrophy | 11.12 | 6.05 | 5.86 | 7.41 | 11.41 | 6.21 | 5.81 | 7.38 |
| The Easton Ellises (Baumi) - SDRNR | 11.54 | 6.49 | 1.31 | 4.43 | 11.49 | 6.62 | 1.42 | 4.43 |
| The Easton Ellises - Falcon 69 | 9.59 | 7.24 | 3.72 | 5.27 | 9.58 | 7.38 | 3.76 | 5.24 |
| The Long Wait - Dark Horses | 9.09 | 11.74 | 6.79 | 9.88 | 8.94 | 11.37 | 6.81 | 9.95 |
| The Mountaineering Club - Mallory | 12.95 | 13.22 | 4.96 | 9.69 | 12.97 | 13.19 | 4.79 | 9.55 |
| The Sunshine Garcia Band - For I Am The Moon | 11.27 | 14.25 | 9.12 | 12.64 | 11.33 | 14.32 | 9.29 | 12.77 |
| Timboz - Pony | 4.62 | 1.26 | 8.22 | 5.65 | 4.68 | 1.41 | 8.17 | 5.63 |
| Tom McKenzie - Directions | 15.50 | 6.74 | 2.03 | 7.37 | 15.57 | 6.81 | 1.95 | 7.30 |
| Triviul feat. The Fiend - Widow | 6.08 | 16.67 | 4.72 | 10.93 | 6.09 | 16.75 | 4.72 | 10.91 |
| We Fell From The Sky - Not You | 11.82 | 4.31 | 8.34 | 7.00 | 11.81 | 4.35 | 8.34 | 6.97 |
| Zeno - Signs | 9.52 | 5.43 | 6.81 | 9.26 | 9.43 | 5.36 | 6.81 | 9.14 |
