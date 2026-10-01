# Waveform/zoom evidence for the round-2 bar (Adobe Audition waveform editor).
# Owned by: waveform piece.
#
# Produces, at 1600x900 via the app's own CLI, on the guitar break of the test
# song ("Bad Sign" 1:10-1:24: the 6-stem Demucs guitar stem is the loudest
# stem and the vocals are silent there):
#   01-whole-song.png        whole song, waveform view
#   02-10s.png               ~10 s view (70-80 s), waveform
#   02b-1s.png               ~1 s view (73-74 s): solid local peak envelope under the exact min/max trace
#   03-200ms.png             ~200 ms view around a pick attack (individual cycles)
#   04-5ms.png               ~5 ms view (sample points drawn as markers + stems, ruler with sample numbers)
#   05-spectral-split.png    10 s split view: waveform above, spectral display below, note crosshair
#   06-spectral-full.png     2 s spectral-only view zoomed to the guitar range (E2..E6), note crosshair
#   07-spectral-whole.png    whole song, spectral only
#   08-selection-view.png    typed-precision selection (Selection/View Start/End/Duration table)
#   09-band-tint-10s.png     10 s view with the optional "Band tint" on (off by default): subtle hue shift only
#   bench.log / bench.csv    zoom/pan/redraw timings in all three views (60 fps budget = 16.7 ms)
#   selftest.log             interaction self-test (wheel anchor, navigator handles, typed fields, ...)
#
# Usage (from the worktree root, after building):
#   powershell -ExecutionPolicy Bypass -File src\waveform\eval\zoom-evidence.ps1 [-Out <dir>] [-Song <file>]
param(
    [string]$Out = "$PSScriptRoot\..\..\..\build\zoom-evidence",
    [string]$Song = "C:\dev\deps\riffmaster\media\bradsucks_bad_sign.wav"
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path "$PSScriptRoot\..\..\.."
$run = Join-Path $root 'tools\run-headless.ps1'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$common = @('--load', $Song, '--window', '1600x900', '--no-audio', '--loop-off', '--wave-follow', 'off')
# Private cache: no loop or sections stored by other runs (or other worktrees) leak into the shots.
$env:RIFFMASTER_CACHE = Join-Path $Out "cache"
if (Test-Path $env:RIFFMASTER_CACHE) { Remove-Item -Recurse -Force $env:RIFFMASTER_CACHE }

function Shot([string]$name, [string[]]$extra) {
    $png = Join-Path $Out $name
    $log = & $run @common @extra --screenshot $png 2>&1 | Out-String
    $code = $LASTEXITCODE
    ($log -split "`n") | Where-Object { $_ -match 'zoom:|wave:|screenshot:|error' } | ForEach-Object { "  $($_.Trim())" }
    if ($code -ne 0) { throw "$name failed (exit $code)" }
    "$name ok"
}

Shot '01-whole-song.png'     @()
Shot '02-10s.png'            @('--zoom', '70:80', '--seek', '73.4')
Shot '02b-1s.png'            @('--zoom', '73:74', '--seek', '73.4')
Shot '03-200ms.png'          @('--zoom', '73.32:73.52', '--seek', '73.4')
Shot '04-5ms.png'            @('--zoom', '73.4:73.405', '--wave-hover', '73.4027')
Shot '05-spectral-split.png' @('--wave-view', 'split', '--zoom', '70:80', '--wave-hover', '74.6@196')
Shot '06-spectral-full.png'  @('--wave-view', 'spectrum', '--zoom', '73:75', '--wave-freq', '70:1400', '--wave-hover', '74.6@196')
Shot '07-spectral-whole.png' @('--wave-view', 'spectrum')
Shot '08-selection-view.png' @('--zoom', '73.2:74.2', '--wave-select', '73.395:73.902')
Shot '09-band-tint-10s.png'  @('--wave-style', 'spectral', '--zoom', '70:80')

$benchLog = Join-Path $Out 'bench.log'
& $run @common --wave-bench (Join-Path $Out 'bench.csv') --exit-after 0.1 2>&1 | Out-String | Set-Content -Encoding utf8 $benchLog
Get-Content $benchLog | Where-Object { $_ -match 'wave-bench' } | ForEach-Object { "  $($_.Trim())" }

$stLog = Join-Path $Out 'selftest.log'
& $run @common --wave-selftest --exit-after 0.1 2>&1 | Out-String | Set-Content -Encoding utf8 $stLog
Get-Content $stLog | Where-Object { $_ -match 'wave-selftest' } | ForEach-Object { "  $($_.Trim())" }
"evidence -> $Out"
