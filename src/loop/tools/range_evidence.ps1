# Round 2 "exact loop ranges" evidence, through the app CLI only (no Python).
#
#   powershell -ExecutionPolicy Bypass -File src\loop\tools\range_evidence.ps1 [-Out <dir>] [-Exe <riffmaster.exe>]
#
# Produces in -Out (default renders\range-evidence):
#   shot_range_typed.png     loop typed as 1:04.700 -> 1:15.200 in the Loop range fields
#                            (Time / Bars / Samples / Length all shown), section 3 re-timed by
#                            typing into the Sections list, and section 4's End editor open
#                            with a value being typed
#   shot_range_bars.png      loop typed in bars (start 33, length 4 bars) with the End time
#                            field open mid-edit
#   shot_range_zoom.png      the typed loop zoomed in on the waveform (edges exactly on the values)
#   range_check.json + range_*.wav
#                            --loop-range-check: 11 typed ranges (time, bars.beats, bars.beats.ticks,
#                            samples, length, section editor, zero-cross, hard-splice controls) at
#                            speeds 0.5 / 0.75 / 1.0 / 1.25, 4 passes each through the --render-wav path,
#                            start/end error in samples, wrap log, bit-exactness, seam click metrics,
#                            keyboard nudges, live field updates during a drag
#   cli_render_075.wav(.json) the same thing composed from plain flags: --loop-type + --speed +
#                            --render-wav, then --loop-analyze on that file in a second run
param(
    [string]$Out = (Join-Path $PSScriptRoot '..\..\..\renders\range-evidence'),
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\..\build\riffmaster.exe'),
    [string]$Song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.wav'
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$run = Join-Path $root 'tools\run-headless.ps1'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$env:RM_EXE = (Resolve-Path $Exe).Path
$env:RM_TIMEOUT = '900'
$caches = Join-Path $Out 'cache'
if (Test-Path $caches) { Remove-Item -Recurse -Force $caches }
function UseCache($name) { $env:RIFFMASTER_CACHE = Join-Path $caches $name }
function App([string[]]$a) {
    $o = & $run @a
    $code = $LASTEXITCODE
    $o | Out-Host
    $script:log = $o
    if ($code -ne 0) { throw "riffmaster failed ($code): $($a -join ' ')" }
}
$W = @('--load', $Song, '--window', '1400x820')

Write-Host '== screenshots'
UseCache 'shot1'
App ($W + @('--loop-type', 'start.time=1:04.700,end.time=1:15.200',
            '--section-type', '3.start=0:18.600,3.end=0:51.250',
            '--loop-edit-open', 'section.4.end=1:28.4', '--screenshot', "$Out\shot_range_typed.png"))
UseCache 'shot2'
App ($W + @('--loop-type', 'start.bars=33,length.bars=4', '--loop-nudge-step', 'beat',
            '--loop-edit-open', 'loop.end.time=1:19.7', '--screenshot', "$Out\shot_range_bars.png"))
UseCache 'shot3'
App ($W + @('--loop-type', 'start.time=1:04.700,end.time=1:15.200', '--zoom', '63.9:76.0', '--screenshot', "$Out\shot_range_zoom.png"))

Write-Host '== automated check (typed values -> 4-pass renders -> sample errors + seam clicks)'
UseCache 'check'
App ($W + @('--no-audio', '--loop-range-check', $Out, '--exit-after', '0.1'))
($log | Select-String 'range-check') | Out-File -Encoding utf8 "$Out\range_check_log.txt"

Write-Host '== composed from plain flags: --loop-type + --speed 0.75 + --render-wav, then --loop-analyze'
UseCache 'compose'
App @('--load', $Song, '--no-audio', '--loop-type', 'start.time=1:04.700,end.time=1:15.200', '--speed', '0.75',
      '--render-wav', "$Out\cli_render_075.wav", '--render-seconds', '56.2')
App @('--load', $Song, '--no-audio', '--loop-type', 'start.time=1:04.700,end.time=1:15.200', '--speed', '0.75',
      '--loop-analyze', "$Out\cli_render_075.wav", '--exit-after', '0.1')
Write-Host "Evidence in $Out"
