# Stems, round 2: native separation vs the bar

Everything here is evaluation tooling (Python is used only to *score*, never by the app).
The app separates with ONNX Runtime in-process: `src/stems/native/` (see `../MODELS.md`).

## Iteration 2: guitar bleed, loops on the Stems tab, honest time estimates

### The critic's gap: guitar bleed

The critic measured -14.50 dB "bleed in" on our guitar stem (Standard = the bar's own SW numbers) and
-14.47 dB at Max, with bass the largest part (-17.73 dB). They asked for -20 dB, suggesting a low-frequency
cleanup or a bass-aware second pass. **We tried both, and ten other approaches. None of them reduces the
bleed without costing more guitar than it removes.** The measurements also show why -20 dB is out of reach
for any post-processing of the separator output. So the separator is unchanged this iteration. It is still
the best public guitar model; MVSep's guitar leaderboard, checked 2026-10-02, has BS-RoFormer SW at the top.

Where the bass bleed is: `bleed_lab.py` decomposes the guitar stem the way `score.py` does, per frequency band.
On every AlbumDB excerpt the bass in the guitar stem is spread over **100 Hz to 2 kHz** (about -19 to -30 dB per
band). Below 60 Hz it is -48 to -70 dB. The bass in the guitar stem is the bass guitar's harmonics, which sit
in the same bins as the guitar. It is not low end that a filter can cut.

Guitar set, 13 x 25 s, our Standard guitar stem. Medians over tracks except uSDR (mean). Command:
`python bleed_lab.py C:\dev\deps\riffmaster\_eval\native_std\guitar <variant>...`

| Variant (applied to our guitar stem) | uSDR | bleed in | recall | from bass | from drums | from vocals |
|---|---|---|---|---|---|---|
| **as shipped** (= the bar's SW) | **12.49** | **-14.50** | -0.68 | -17.73 | -21.95 | -22.20 |
| high-pass 60 Hz / 80 Hz (critic's low-frequency cleanup) | 12.43 / 12.40 | -14.50 / -14.50 | -0.68 | -17.74 / -17.75 | -21.95 | -22.20 |
| bass-aware mask below 300 Hz: \|G\|^2 / (\|G\|^2 + \|B\|^2) | 11.10 | -14.43 | -1.22 | -18.02 | -20.20 | -22.03 |
| bass-aware cancellation: subtract the part of G explained by our bass stem (LS per bin, per 1 s) | 6.14 | -10.25 | -1.54 | **-10.97** | -17.83 | -19.90 |
| same, all other stems, half strength | 9.73 | -13.11 | -1.28 | -15.52 | -19.93 | -20.54 |
| competition mask against all other stems, p = 1 | 8.64 | -14.99 | -2.79 | -18.11 | -20.82 | -21.50 |
| expander on \|G\|/\|mix\| (threshold 0.2 / 0.5) | 12.40 / 11.86 | -14.69 / -14.87 | -0.72 / -0.90 | -17.77 / -17.95 | -22.03 / -21.98 | -22.40 / -22.56 |
| spatial: suppress G bins panned like the band | 12.26 | -14.75 | -0.86 | -17.85 | -21.98 | -22.45 |
| bass complement from HT Demucs FT (mix minus its bass), min-magnitude, 50 % | 12.38 | -14.56 | -0.95 | -18.37 | -21.76 | -22.12 |
| becruily guitar model run on our guitar stem (chain), 100 % / 30 % blend | 11.43 / 12.29 | -14.27 / -14.46 | -0.82 / -0.69 | -17.47 / -17.59 | -21.97 / -21.96 | -22.21 / -22.20 |
| SW run again on its own guitar stem (iteration 1) | 12.48 | -14.50 | | | | |

(The becruily row needs `C:\dev\deps\riffmaster\_lab\becchain\out`: the becruily Mel-RoFormer guitar checkpoint run
iffmaster_labbecchainout`: the becruily Mel-RoFormer guitar checkpoint run
with MSST's `inference.py` on our 13 guitar stems, dev only. The spatial split in "Lead / rhythm" is
`guitar_split_lab.py`.)

BSSEval SDR (`--sdr`) for the cheapest bleed reduction, the 0.2 expander: guitar SDR falls by 0.06 dB and
bleed improves by 0.19 dB. A guitarist would not hear that, so it does not ship.

Why the "bass-aware second pass" makes things worse: our bass stem holds some of the guitar (guitar leak-out is
-15.5 dB). Removing whatever in the guitar stem correlates with the bass stem therefore removes guitar, and the
bass share rises to -11 dB. Re-separating the guitar stem, or the mix minus our bass stem, cannot help either.
After residual redistribution the stems sum to the mix, so the bass in the guitar stem is exactly the bass that the
bass stem missed, and the model classifies it as guitar again (iteration 1: SW chained on its own guitar, bleed
unchanged).

How far any mask-based cleanup could go. Command: `python bleed_bounds.py C:\dev\deps\riffmaster\_eval\native_std\guitar`

| Estimate | guitar bleed in (median) |
|---|---|
| Our guitar stem (= SW) | -14.50 |
| **Oracle** Wiener mask built from the TRUE stems, STFT 4096, \|S\|^2 | **-11.12** |
| Oracle ideal ratio mask, STFT 4096 / 2048 | -9.13 / -7.99 |
| Oracle static EQ on our guitar stem: best per-track, per-frequency gain, knowing the true bleed | -14.61 |
| True guitar stem, no bleed, with 1 dB / 3 dB random per-bin gain jitter (metric calibration) | -31.7 / -22.0 |

A time-frequency mask that knows the true stems still scores 3.4 dB **worse** than SW on this metric. An EQ that
knows the true bleed in every bin gains 0.1 dB. The bleed in SW's guitar stem is the model's limit, and no
filter on its output removes it. -20 dB needs a better separation model. We would ship one if it existed: MVSep's
leaderboard puts the closest public alternatives (`bs_6stem_guitar0920`, `bs_gtr_xlancer`) at or below SW.

What *does* help a guitarist hear the part is now in the mixer (see below): **Guitar up (band quiet)**, which
keeps the guitar at 100 % and drops the band to 25 %. Bleed then sits under a quiet band instead of in silence.
**Zoom to loop** shows the guitar stem's pick attacks in the phrase being learned.

### Lead / rhythm

There is still no public lead/rhythm (or acoustic/electric) guitar model; Moises' is proprietary. We measured a
spatial split instead: center versus sides of the guitar stem, by inter-channel coherence. Double-tracked rhythm
guitars are often panned hard. On this set the side part had **worse** bleed than the whole stem (median -7.7 dB vs -14.5),
because most excerpts' guitars are not hard-panned (median L/R correlation of the true guitar 0.69). We kept one guitar stem.
Per-stem pan still lets you favor one side.

### Loops on the Stems tab (exact range)

The practice A-B loop is now shown and edited on the Stems tab:

* a **loop row** under the header with exact **start / end fields** (`1:02.350`, `62.35` or `1:02`; Enter applies;
  invalid input turns red and keeps the loop), the length in seconds and the bars it covers, **A at playhead**,
  **B at playhead**, **Zoom to loop**, **Loop** on/off and clear;
* an **amber band** across the ruler and every stem lane, with A / B tabs and the exact range (ms) on the ruler;
* gestures: drag on the ruler (or Shift+drag on a lane) for a new loop, drag either edge to move it (snaps to beats
  when the loop piece's Snap is on; Alt = no snap), click to seek;
* **Zoom to loop** (`Z`): the lanes show just the loop plus 1/8 of its length either side. At about 5 ms per
  pixel, single pick attacks are visible and an edge can be placed on one.

Self-test of the real handlers: `riffrider --load song.mp3 --stems-selftest --no-audio --exit-after 0.5`
(11 checks: ruler drag, B-edge drag on a lane, A-over-B swap, click-to-seek on ruler and lane, Shift+drag,
typed times, plain seconds, invalid input rejected, zoom fills the lanes, zoomed edge drag precision).

### Honest time estimates

Iteration 1 showed one number, "about 13 minutes", computed from 21 s per chunk. The critic's run took 19:18,
because the machine was busy. Now:

* Before the first separation the estimate is the measured spread of the reference laptop, shown as a range:
  "about 12-20 minutes (until it has timed one run on this computer)" for Bad Sign (3:52). That is 20 s per unit alone and 31 s with
  other work on the machine.
* Every separation of 30 s or more records its speed in `<cache>/stems/speed.txt` (running average per quality),
  and later estimates say "(measured on this computer)".
* While separating, the card shows the live remaining time from the measured progress rate, as before.
* Max quality is now quoted at 4x Standard (measured 1171 vs 291 s per audio minute; it was 3.5x).

### Iteration 2 re-run of the A/B evaluation (this build, Standard)

`run_eval.ps1 -Out C:\dev\deps\riffmaster\_eval\native_std_i2 -Shifts 1` with this iteration's build: all 78
guitar-set stem files are **bit-identical** to iteration 1's (max abs difference 0), the guitar set took 1573 s
(290 s per audio minute, 4.84x real time) and MUSDB20 801 s (353 s per minute). The tables under "Results" below
therefore stand unchanged for both qualities; `_eval\native_std_i2\AB.md` is the fresh copy.

## Reproduce (from the worktree root, Release build)

```powershell
.\src\stems\eval\run_eval.ps1 -Out C:\dev\deps\riffmaster\_eval\native_max -Shifts 2   # Max quality
.\src\stems\eval\run_eval.ps1 -Out C:\dev\deps\riffmaster\_eval\native_std -Shifts 1   # Standard (the default)
```

Each run does, for `guitar` (13 x 25 s, ground-truth guitar stem) and `musdb20` (20 x 7 s):

1. **Separation by the app itself, headless:**
   `build\riffrider.exe --stems-batch <media>\stemseval\<set> --stems-batch-out <out>\<set> --stems-shifts N --no-audio --exit-after 0.1`
   (one model load, then every `<track>\mixture.wav`; writes `<track>\<stem>.wav` and `runtime.json` with the
   separation wall time per track and per minute of audio). The same code path as the Stems tab
   (`sep::RecipeRunner`); the cache-and-UI path is `--load song --stems-separate --stems-wait --stems-export dir`.
2. **Scoring with the bar's scorer**, unchanged: `bar\stems\score.py --ref <media>\stemseval\<set> --est <out>\<set>`.
3. **A/B table** `compare.py <out>`: A = RiffRider, B = for every stem the single best reference model on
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

A = RiffRider native, Max; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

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
| A RiffRider native, Max (all six stems) | CPU (16 threads), max quality | 6340 | 325 | **1171** | 19.51 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 3851 | 325 | **711** | 11.85 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 4453 | 325 | **822** | 13.70 |
| B all of the above (to get every B stem) | | | | **1533** | |

#### MUSDB18 test, 20 x 7 s

A = RiffRider native, Max; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **vocals** | **12.46** | 12.37 | BS-RoFormer viperx 1297 | +0.09 | 8/20 | 12.26 | 12.21 | -15.95 | -17.26 | -0.46 | -0.34 |
| **drums** | **11.69** | 11.64 | BS-RoFormer SW | +0.05 | 13/20 | 12.06 | 11.91 | -16.61 | -16.66 | -0.49 | -0.52 |
| **bass** | **9.44** | 9.37 | HT Demucs FT | +0.07 | 14/20 | 8.17 | 8.20 | -14.78 | -14.04 | -0.69 | -0.80 |
| **other** | **7.81** | 7.76 | BS-RoFormer SW | +0.05 | 16/20 | 6.91 | 6.80 | -11.66 | -11.62 | -1.21 | -1.29 |

Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):

| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |
|---|---|---|---|---|---|
| A RiffRider native, Max (all six stems) | CPU (16 threads), max quality | 2865 | 136 | **1263** | 21.05 |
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

A = RiffRider native, Standard; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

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
| A RiffRider native, Standard (all six stems) | CPU (16 threads), standard | 1575 | 325 | **291** | 4.84 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 3851 | 325 | **711** | 11.85 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 4453 | 325 | **822** | 13.70 |
| B all of the above (to get every B stem) | | | | **1533** | |

#### MUSDB18 test, 20 x 7 s

A = RiffRider native, Standard; B = the bar: best reference model for that stem (precomputed, same scorer, same tracks).

| Stem | A SDR (dB) | B SDR (dB) | B model | A - B | tracks A > B | A uSDR | B uSDR | A bleed in | B bleed in | A recall | B recall |
|---|---|---|---|---|---|---|---|---|---|---|---|
| **vocals** | 12.04 | **12.37** | BS-RoFormer viperx 1297 | -0.33 | 5/20 | 11.95 | 12.21 | -15.85 | -17.26 | -0.49 | -0.34 |
| **drums** | 11.64 | 11.64 | BS-RoFormer SW | +0.00 | 0/20 | 11.91 | 11.91 | -16.66 | -16.66 | -0.52 | -0.52 |
| **bass** | 9.24 | **9.37** | HT Demucs FT | -0.13 | 14/20 | 7.98 | 8.20 | -14.78 | -14.04 | -0.72 | -0.80 |
| **other** | 7.76 | 7.76 | BS-RoFormer SW | +0.00 | 0/20 | 6.80 | 6.80 | -11.62 | -11.62 | -1.29 | -1.29 |

Separation wall time per minute of audio (this machine; B = each bar model used above, as measured by the bar):

| Side | Device | wall (s) | audio (s) | s per audio minute | x real time |
|---|---|---|---|---|---|
| A RiffRider native, Standard (all six stems) | CPU (16 threads), standard | 800 | 136 | **353** | 5.88 |
| B BS-RoFormer viperx 1297 | CPU (16 logical cores, shared with one other job), torch, 8 threads | 2099 | 136 | **925** | 15.43 |
| B BS-RoFormer SW | CPU (16 logical cores, shared with one other job), torch, 8 threads | 2095 | 136 | **924** | 15.40 |
| B HT Demucs FT | CPU (16 logical cores, shared with one other job), torch, 8 threads | 637 | 136 | **281** | 4.68 |
| B all of the above (to get every B stem) | | | | **2130** | |


Caveat on the B wall times: the bar measured torch with 8 threads while another job shared the machine; A ran
alone on 16 threads. Same machine, same excerpts.

### Screenshots (1600x900, `shots/`; regenerate with `src\stems\eval\stems-shots.ps1`)

| Ours | Moises reference (`C:\dev\deps\riffmaster\bar\moises\`) |
|---|---|
| `1-not-separated.png`: guitar-first placeholder lanes, what will happen, the time estimate as a range before the first run ("about 12-20 minutes (until it has timed one run on this computer)"), one button | `help-web-change-track-separation-dialog.png`, `blog-web-separate-tracks-upload-custom-stems.jpg` |
| `1b-estimate-measured.png`: the same card once this computer has timed a separation ("about 12-18 minutes (measured on this computer)"; the full song took 12:35) | (Moises shows no estimate) |
| `2-separating.png`: progress card over the lanes-to-be (a 25 s excerpt), device and threads, percent, elapsed / remaining, Cancel | `help-web-separation-processing-state.png` |
| `3-ready-full-mix.png`: 6 stems, guitar first and tallest, M/S/volume/pan per stem, presets, the loop row (exact A / B) and the loop band on every lane | `msstore-desktop-stems-mixer-multitrack-waveforms.png`, `help-web-loop-02-loop-button-on.png` (Moises: a shaded range, no times) |
| `4-guitar-only.png` / `5-play-along.png`: the header toggle (also `G`): guitar soloed / everything but guitar | `newsroom-guitar-lead-rhythm-stems-mixer.png` (Moises mutes the band to hear the guitars) |
| `7-guitar-up.png`: "Guitar up, band quiet": guitar 100 %, every other stem 25 % | `appletv-mixer-stem-volumes.jpg` (per-stem volumes, set by hand) |
| `6-guitar-only-loop-zoom-1600.png`: guitar only at 75 % speed, loop 0:58.250-1:04.125 typed exactly, lanes zoomed to the loop (`Z`): individual pick attacks visible | `help-web-loop-01-drag-select-region.png`, `msstore-desktop-loop-sections-panel.png` |

Not matched: Moises can split guitar into lead / rhythm or acoustic / electric. No public model does that, and a
spatial stand-in measured worse (see "Lead / rhythm" above), so RiffRider ships one guitar stem; per-stem pan
helps with hard-panned double-tracked guitars.

### Reproduce one row by hand

```powershell
.\build\riffrider.exe --stems-batch C:\dev\deps\riffmaster\media\stemseval\guitar --stems-batch-out $env:TEMP\rm\guitar --stems-shifts 2 --no-audio --exit-after 0.1
C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe C:\dev\deps\riffmaster\bar\stems\score.py --ref C:\dev\deps\riffmaster\media\stemseval\guitar --est $env:TEMP\rm\guitar
```
