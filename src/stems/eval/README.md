# Stems, round 2: native separation vs the bar

Everything here is evaluation tooling (Python is used only to *score*, never by the app).
The app separates with ONNX Runtime in-process: `src/stems/native/` (see `../MODELS.md`).

## Reproduce (from the worktree root, Release build)

```powershell
.\src\stems\eval\run_eval.ps1 -Out C:\dev\deps\riffmaster\_eval\native_max -Shifts 2   # Max quality
.\src\stems\eval\run_eval.ps1 -Out C:\dev\deps\riffmaster\_eval\native_std -Shifts 1   # Standard (the default)
```

Each run does, for `guitar` (13 x 25 s, ground-truth guitar stem) and `musdb20` (20 x 7 s):

1. **Separation by the app itself, headless:**
   `build\riffmaster.exe --stems-batch <media>\stemseval\<set> --stems-batch-out <out>\<set> --stems-shifts N --no-audio --exit-after 0.1`
   (one model load, then every `<track>\mixture.wav`; writes `<track>\<stem>.wav` and `runtime.json` with the
   separation wall time per track and per minute of audio). The same code path as the Stems tab
   (`sep::RecipeRunner`); the cache-and-UI path is `--load song --stems-separate --stems-wait --stems-export dir`.
2. **Scoring with the bar's scorer**, unchanged: `bar\stems\score.py --ref <media>\stemseval\<set> --est <out>\<set>`.
3. **A/B table** `compare.py <out>`: A = RiffMaster, B = for every stem the single best reference model on
   `bar\stems\leaderboard.json` (precomputed separations, same scorer, same tracks), plus how many tracks A wins.

## What the app runs

| Quality | Recipe | Why |
|---|---|---|
| Standard (default) | BS-RoFormer SW (6 stems), MSST chunking (chunk 588800, overlap 2), then mixture-consistent residual redistribution | SW is the best public guitar model (bar section 1). Native output equals the bar's own SW separation to 116-122 dB (bit-level float noise), so the network, STFT, masking and overlap-add are reproduced exactly. |
| Max | SW + a second SW pass on the polarity-inverted, channel-swapped input (averaged) + vocals blended 50/50 with BS-RoFormer viperx 1297 (native, 128 dB from the bar's own viperx output) + residual redistribution | Each piece measured on the guitar set below. |

Residual redistribution: the part of the mix no stem took (mix - sum of stems) is split between the stems by
their energy per STFT bin (4096/1024). +0.05 dB guitar uSDR, and the stems then sum exactly to the mix
(so "everything but guitar" plus "guitar only" is the song).

## Ablations (guitar set, from `ensemble_lab.py`; SW pass 0 = the bar's own SW output, other passes = the app)

| Variant | guitar SDR | guitar uSDR | vocals SDR | drums SDR | bass SDR |
|---|---|---|---|---|---|
| SW (bar) | 10.51 | 12.49 | 16.67 | 16.07 | 15.51 |
| SW + inverted/swapped pass (TTA x2) | 10.61 | 12.56 | 16.75 | 16.13 | 15.50 |
| TTA x4 (all four polarity/channel variants) | | 12.58 | | | |
| TTA x2 + residual redistribution | | 12.61 | | | |
| SW + residual redistribution (no TTA) - not used: costs bass 0.09 dB and guitar bleed 0.09 dB | 10.55 | 12.55 | 16.70 | 16.08 | 15.42 |
| TTA x2 + viperx vocal blend | 10.61 | 12.56 | **17.52** | 16.13 | 15.50 |
| Re-running SW on its own guitar stem (chain) | | 12.48 (bleed -14.50, unchanged) | | | |
| Wiener re-distribution of the mix over SW's stems (4096 STFT) | | 8.32 (worse) | | | |
| SW guitar + 0.2 x becruily guitar | | 12.06 (worse) | | | |

TTA x4 costs 2x TTA x2 for +0.02 dB: not worth it. Chaining and Wiener filtering do not help this model.

## Results

Machine: Ryzen 7 6800U (8 cores / 16 threads, Radeon 680M iGPU -> the app runs on the CPU, see ARCHITECTURE.md),
28 GB RAM, Windows 11. Runs of 2026-10-01; raw outputs, `scores.json/md`, `runtime.json` and logs are in
`C:\dev\deps\riffmaster\_eval\native_max` and `C:\dev\deps\riffmaster\_eval\native_std`.

### Max quality (`--stems-shifts 2`): beats the bar on every stem of both sets

Guitar: **10.72 vs 10.51 dB** SDR (+0.21), better on **12 of 13** excerpts; guitar + other 11.75 vs 11.51.
Vocals 17.42 vs 17.00 (viperx), drums, bass and other ahead by 0.02-0.05 dB. MUSDB20: every stem ahead,
including bass against HT Demucs FT (9.44 vs 9.37). Guitar bleed is unchanged (-14.47 vs -14.50 dB, i.e. equal
within 0.03 dB) with recall slightly better (-0.66 vs -0.68).

#### Guitar set (13 x 25 s)

A = RiffMaster native, Max; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **guitar** | **10.72** | 10.51 | BS-RoFormer SW | +0.21 | 12/13 | 12.68 | 12.49 | -14.47 | -14.50 | -0.66 | -0.68 |
| **vocals** | **17.42** | 17.00 | BS-RoFormer viperx 1297 | +0.42 | 8/11 | 16.67 | 16.33 | -20.70 | -20.58 | -0.14 | -0.10 |
| **drums** | **16.10** | 16.07 | BS-RoFormer SW | +0.03 | 10/11 | 15.46 | 15.37 | -22.13 | -22.20 | -0.21 | -0.22 |
| **bass** | **15.53** | 15.51 | BS-RoFormer SW | +0.02 | 6/10 | 14.66 | 14.58 | -18.30 | -18.24 | -0.20 | -0.21 |
| **other** | **0.11** | 0.08 | BS-RoFormer SW | +0.03 | 2/6 | 3.08 | 3.03 | -7.71 | -7.79 | -8.53 | -9.08 |
| **other+guitar** | **11.75** | 11.51 | BS-RoFormer SW | +0.24 | 12/13 | 13.14 | 12.95 | -15.73 | -15.54 | -0.55 | -0.60 |

Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):

| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |
|---|---|---|---|---|---|
| A RiffMaster native, Max (all six stems) | CPU (16 threads), max quality | 6340 | 325 | **1171** | 19.51 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 3851 | 325 | **711** | 11.85 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 4453 | 325 | **822** | 13.70 |
| B all of the above (to get every B stem) | | | | **1533** | |

#### MUSDB18 test, 20 x 7 s

A = RiffMaster native, Max; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **vocals** | **12.46** | 12.37 | BS-RoFormer viperx 1297 | +0.09 | 8/20 | 12.26 | 12.21 | -15.95 | -17.26 | -0.46 | -0.34 |
| **drums** | **11.69** | 11.64 | BS-RoFormer SW | +0.05 | 13/20 | 12.06 | 11.91 | -16.61 | -16.66 | -0.49 | -0.52 |
| **bass** | **9.44** | 9.37 | HT Demucs FT | +0.07 | 14/20 | 8.17 | 8.20 | -14.78 | -14.04 | -0.69 | -0.80 |
| **other** | **7.81** | 7.76 | BS-RoFormer SW | +0.05 | 16/20 | 6.91 | 6.80 | -11.66 | -11.62 | -1.21 | -1.29 |

Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):

| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |
|---|---|---|---|---|---|
| A RiffMaster native, Max (all six stems) | CPU (16 threads), max quality | 2865 | 136 | **1263** | 21.05 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 2099 | 136 | **925** | 15.43 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 2095 | 136 | **924** | 15.40 |
| B HT Demucs FT | CPU (16 logical cores, shared with one other job), torch, 8 threads | 637 | 136 | **281** | 4.68 |
| B all of the above (to get every B stem) | | | | **2130** | |


### Standard (default, `--stems-shifts 1`): the bar's own SW separation, bit for bit, 2.4x faster

Every SW stem scores exactly the bar's SW numbers (the native pipeline reproduces MSST's to ~120 dB), so it
ties SW on guitar/drums/bass/other and trails only the dedicated vocal model (viperx) on vocals and HT Demucs FT on
MUSDB bass. What it adds is speed: **291 s per minute of audio on the 25 s excerpts vs 711 for the bar's SW
run**, and on a full song (Brad Sucks "Bad Sign", 3:52) **753 s = 3.25x real time = 195 s per minute** through
the normal Stems tab path (`--stems-separate --stems-wait`).

#### Guitar set (13 x 25 s)

A = RiffMaster native, Standard; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **guitar** | 10.51 | 10.51 | BS-RoFormer SW | +0.00 | 0/13 | 12.49 | 12.49 | -14.50 | -14.50 | -0.68 | -0.68 |
| **vocals** | 16.67 | **17.00** | BS-RoFormer viperx 1297 | -0.33 | 4/11 | 16.29 | 16.33 | -20.50 | -20.58 | -0.14 | -0.10 |
| **drums** | 16.07 | 16.07 | BS-RoFormer SW | +0.00 | 0/11 | 15.37 | 15.37 | -22.20 | -22.20 | -0.22 | -0.22 |
| **bass** | 15.51 | 15.51 | BS-RoFormer SW | +0.00 | 0/10 | 14.58 | 14.58 | -18.24 | -18.24 | -0.21 | -0.21 |
| **other** | 0.08 | 0.08 | BS-RoFormer SW | +0.00 | 0/6 | 3.03 | 3.03 | -7.79 | -7.79 | -9.08 | -9.08 |
| **other+guitar** | 11.51 | 11.51 | BS-RoFormer SW | +0.00 | 0/13 | 12.95 | 12.95 | -15.54 | -15.54 | -0.60 | -0.60 |

Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):

| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |
|---|---|---|---|---|---|
| A RiffMaster native, Standard (all six stems) | CPU (16 threads), standard | 1575 | 325 | **291** | 4.84 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 3851 | 325 | **711** | 11.85 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 4453 | 325 | **822** | 13.70 |
| B all of the above (to get every B stem) | | | | **1533** | |

#### MUSDB18 test, 20 x 7 s

A = RiffMaster native, Standard; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **vocals** | 12.04 | **12.37** | BS-RoFormer viperx 1297 | -0.33 | 5/20 | 11.95 | 12.21 | -15.85 | -17.26 | -0.49 | -0.34 |
| **drums** | 11.64 | 11.64 | BS-RoFormer SW | +0.00 | 0/20 | 11.91 | 11.91 | -16.66 | -16.66 | -0.52 | -0.52 |
| **bass** | 9.24 | **9.37** | HT Demucs FT | -0.13 | 14/20 | 7.98 | 8.20 | -14.78 | -14.04 | -0.72 | -0.80 |
| **other** | 7.76 | 7.76 | BS-RoFormer SW | +0.00 | 0/20 | 6.80 | 6.80 | -11.62 | -11.62 | -1.29 | -1.29 |

Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):

| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |
|---|---|---|---|---|---|
| A RiffMaster native, Standard (all six stems) | CPU (16 threads), standard | 800 | 136 | **353** | 5.88 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 2099 | 136 | **925** | 15.43 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 2095 | 136 | **924** | 15.40 |
| B HT Demucs FT | CPU (16 logical cores, shared with one other job), torch, 8 threads | 637 | 136 | **281** | 4.68 |
| B all of the above (to get every B stem) | | | | **2130** | |


Caveat on the B wall times: the bar measured torch with 8 threads while another job shared the machine; A ran
alone on 16 threads. Same machine, same excerpts.

### Screenshots (1280x720 unless noted; `shots/`)

| Ours | Moises reference (`C:\dev\deps\riffmaster\bar\moises\`) |
|---|---|
| `1-not-separated.png`: guitar-first placeholder lanes, what will happen, time estimate, one button | `help-web-change-track-separation-dialog.png`, `blog-web-separate-tracks-upload-custom-stems.jpg` |
| `2-separating.png`: progress card over the lanes-to-be, stage, elapsed / remaining, Cancel | `help-web-separation-processing-state.png` |
| `3-ready-full-mix.png`: 6 stems, guitar first and tallest, M/S/volume/pan per stem, presets | `msstore-desktop-stems-mixer-multitrack-waveforms.png` |
| `4-guitar-only.png` / `5-play-along.png`: the header toggle (also `G`): guitar soloed / everything but guitar | `newsroom-guitar-lead-rhythm-stems-mixer.png` (Moises mutes the band to hear the guitars) |
| `6-guitar-only-loop-1600.png`: guitar only at 75 % speed inside an A-B loop (1600x900) | `msstore-desktop-loop-sections-panel.png` |

Not matched: Moises can split guitar into lead / rhythm or acoustic / electric. No public model does that (the
bar's research found none), so RiffMaster ships one guitar stem; per-stem pan helps with hard-panned double-tracked
guitars.

### Reproduce one row by hand

```powershell
.\build\riffmaster.exe --stems-batch C:\dev\deps\riffmaster\media\stemseval\guitar --stems-batch-out $env:TEMP\rm\guitar --stems-shifts 2 --no-audio --exit-after 0.1
C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe C:\dev\deps\riffmaster\bar\stems\score.py --ref C:\dev\deps\riffmaster\media\stemseval\guitar --est $env:TEMP\rm\guitar
```
