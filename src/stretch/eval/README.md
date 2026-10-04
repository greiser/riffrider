# Stretch evaluation (OURS vs the bar)

Everything is produced through the app CLI; nothing here is part of the build.

```powershell
# 1. build the app (worktree root)
. .\tools\devenv.ps1; cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release; cmake --build build
# 2. the bar: Rubber Band's own CLI (once per machine, into C:\dev\deps\riffmaster\rubberband\bin)
.\src\stretch\eval\rbcli\build.ps1
# 3. full evaluation (~15 min, CPU): renders, metrics, spectrograms, report
C:\dev\deps\riffmaster\venv-eval\Scripts\python.exe src\stretch\eval\stretch_eval.py --publish src\stretch\eval\results
```

The eval venv is `python -m venv C:\dev\deps\riffmaster\venv-eval` plus
`pip install librosa scipy matplotlib pyloudnorm soundfile`.

The individual pieces, if you want to reproduce one by hand (busiest 20 s of the
test song = 66-86 s):

```powershell
$song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.wav'
# OURS: the real playback path (same renderBlock() the audio device uses)
.\build\riffmaster.exe --load $song --no-audio --seek 66 --speed 0.5  --render-wav C:\tmp\ours_50.wav --render-seconds 40
.\build\riffmaster.exe --load $song --no-audio --seek 66 --speed 0.75 --render-wav C:\tmp\ours_75.wav --render-seconds 26.667
# ablation: same path, transient restoration off
.\build\riffmaster.exe --load $song --no-audio --seek 66 --speed 0.5 --stretch-config transients=off --render-wav C:\tmp\nr_50.wav --render-seconds 40
# live speed changes during one render (glitch check)
.\build\riffmaster.exe --load $song --no-audio --seek 66 --speed-schedule "0=1.0,2=0.5,4=0.75,6=1.25,8=0.33,10=2.0,12=0.6,14=1.0" --render-wav C:\tmp\sched.wav --render-seconds 16
# independent pitch
.\build\riffmaster.exe --load $song --no-audio --seek 66 --speed 0.75 --pitch -1 --cents -50 --render-wav C:\tmp\p.wav --render-seconds 26.667
# real-time safety (per-callback CPU in 10 ms blocks, incl. a live seek)
.\build\riffmaster.exe --load $song --no-audio --stretch-bench --exit-after 0.1
# BAR: Rubber Band CLI R3 (finer) + formant preservation (+ center focus), ffmpeg filters
ffmpeg -ss 66 -t 20 -i $song -c:a pcm_f32le C:\tmp\orig.wav
C:\dev\deps\riffmaster\rubberband\bin\rubberband.exe -3 -F -T 0.5 C:\tmp\orig.wav C:\tmp\rb_50.wav
C:\dev\deps\riffmaster\rubberband\bin\rubberband.exe -3 -F --centre-focus -T 0.5 C:\tmp\orig.wav C:\tmp\rbcf_50.wav
ffmpeg -i C:\tmp\orig.wav -af "rubberband=tempo=0.5:formant=preserved:pitchq=quality" C:\tmp\ffrb_50.wav
ffmpeg -i C:\tmp\orig.wav -af "atempo=0.5" C:\tmp\atempo_50.wav
```

Paths passed to `riffmaster.exe` should be absolute when it is launched from a
tool whose process working directory differs from the PowerShell location.

`results/` holds the last published run: `report.md` (tables), `report.json`
(all numbers), and the 50 % spectrograms (`spectrogram_50_full.png`,
`spectrogram_50_zoom.png`, and OURS / B alone).

## Round 3: full-mix kit (`kit_eval.py`)

```powershell
C:\dev\deps\riffmaster\venv-eval\Scripts\python.exe src\stretch\eval\kit_eval.py --exe build\riffmaster.exe --out C:\tmp\kit --jobs 12 [--blind] [--clean] [--variants "legacy=limiter=clip,transients=legacy"]
```

Excerpts E1 (Bad Sign 66-84 s, hot master), E2 (Harkee 6-24 s, fast picking), E3 (It Ain't Easy 2-20 s, sustained
chords + strings), E4 (Bad Sign 150-168 s, fresh hot section), E5 (Liz Nelson - Rainfall 4-22 s, clean guitar +
voice), G1 (E1's guitar stem; OURS through the stem mixer, `--stem-solo guitar`), each at 50 % and 75 %.
OURS = `riffmaster --render-wav --render-float` (real playback path); bar = `rubberband -3 -F --tempo`. Renders are
aligned by onset-envelope cross-correlation, loudness-matched (BS.1770), and every metric runs the same code on both
sides; one table per metric with A/B labels (`key.json` says which is which; `--blind` shuffles it per excerpt),
plus `spectrogram_E3_50_{A,B}.png`. Last run: `results-r3/`. Known weakness: pYIN on full mixes quantizes to its
2-cent grid and finds few voiced frames on E5, so the pitch tables barely discriminate.
