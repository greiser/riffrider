# Stems piece: evidence and how to reproduce it

All commands run from the worktree root after a Release build (see ARCHITECTURE.md).
Use a throw-away cache so runs do not touch your real one:
`$env:RIFFMASTER_CACHE = "$env:TEMP\rm-stems-cache"`.

## Separation quality: our app vs raw `demucs -n htdemucs_ft`

```powershell
C:\dev\deps\riffmaster\venv\Scripts\python.exe src\stems\eval\eval_musdb.py --exe build\riffmaster.exe --out $env:TEMP\rm-stems-eval
```

- **A:** one headless app run per MUSDB18 7 s test track:
  `riffmaster.exe --no-audio --load <track> --tab stems --stems-separate --stems-wait --stems-export <dir> --screenshot <png>`.
  Each run uses a fresh cache.
- **B:** `python -m demucs -n htdemucs_ft -o <dir> <all tracks>` at the CLI defaults.
- **Scoring:** both sides go through museval with SiSEC18 aggregation. Results go to `results.md` and `results.json`.
  The last committed run is in [`results/`](results/).
- The script also checks fidelity: stem length equals mix length, the output is float32, the output is 44.1 kHz, and nothing is clipped.
- It also checks the cache: it reopens a separated song and requires a cache hit with no new separation.

## Screenshots (1280x720, headless)

```powershell
$song = "C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3"
# idle (not separated yet): needs an empty cache
.\build\riffmaster.exe --load $song --tab stems --window 1280x720 --screenshot idle.png --screenshot-delay 1500
# separating: progress card, stage, elapsed/remaining, Cancel (capture 100 s in; the capture exits and kills the job)
.\build\riffmaster.exe --load $song --tab stems --window 1280x720 --stems-separate --screenshot separating.png --screenshot-delay 100000
# done: full run, then the mixer with a custom mix
.\build\riffmaster.exe --no-audio --load $song --stems-separate --stems-wait --tab stems --screenshot done_flat.png
.\build\riffmaster.exe --load $song --tab stems --window 1280x720 --stem-mute vocals --stem-gains bass=1.3,drums=0.6 --stem-pans other=-0.4 --seek 62 --screenshot done_mix.png
# cancel
.\build\riffmaster.exe --no-audio --load $song --stems-force --stems-cancel-after 20 --tab stems --screenshot cancelled.png
```

The committed captures are in [`shots/`](shots/). Compare them with the Moises reference images in
`C:\dev\deps\riffmaster\bar\moises`. The `stems-mixer` images are `msstore-desktop-stems-mixer-multitrack-waveforms.png`
and `blog-stem-channel-strip-mute-solo-pan.jpg`. The `separation-flow` images are `help-web-separation-processing-state.png`
and `help-web-change-track-separation-dialog.png`.

## The stem mix goes through Practice playback (speed, loop)

```powershell
# a flat mix renders bit-identically to the plain track
.\build\riffmaster.exe --no-audio --load $song --stems-wait --seek 60 --render-wav flat.wav --render-seconds 10
# vocals muted, played through the loop and the slowdown
.\build\riffmaster.exe --no-audio --load $song --stem-mute vocals --speed 0.75 --loop 60:64 --render-wav novox_loop.wav --render-seconds 12
```
