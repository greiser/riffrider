# Reproduces the loop piece's evidence through the app CLI only:
#   * screenshots: an active bar-snapped loop (full song + zoomed), named
#     sections + trainer, and the same song re-opened (sections/loop/trainer
#     restored from the per-song store)
#   * --render-wav through the real playback path (8 passes) for a bar-snapped
#     loop and an arbitrary unsnapped loop, plus the same loops as a
#     sample-exact ffmpeg reference (atrim + aloop), analyzed identically
#     (seam clicks + loop-length accuracy) by loop_seams.py
#   * a hard-splice render of our own path (--loop-xfade 0): proves the click
#     detector fires on a real splice
#   * count-in render (4 clicks at the detected tempo) with a timing check, and
#     an auto speed-up render (speed after 4 seams is in the log)
#
#   powershell -ExecutionPolicy Bypass -File src\loop\tools\loop_evidence.ps1 [-Out <dir>] [-Exe <riffmaster.exe>]
param(
    [string]$Out = (Join-Path $PSScriptRoot '..\..\..\renders\loop-evidence'),
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\..\build\riffmaster.exe'),
    [string]$Song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.wav',
    [string]$Py = 'C:\dev\deps\riffmaster\venv\Scripts\python.exe'
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$run = Join-Path $root 'tools\run-headless.ps1'
$seams = Join-Path $PSScriptRoot 'loop_seams.py'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$env:RM_EXE = (Resolve-Path $Exe).Path
$caches = Join-Path $Out 'cache'
if (Test-Path $caches) { Remove-Item -Recurse -Force $caches }

# Each scenario gets its own per-song store (sections + loop + trainer persist per song).
function UseCache($name) { $env:RIFFMASTER_CACHE = Join-Path $caches $name }
function App([string[]]$a) {
    $o = & $run @a
    $code = $LASTEXITCODE
    $o | Out-Host
    $script:log = $o
    if ($code -ne 0) { throw "riffmaster failed ($code): $($a -join ' ')" }
}
function Report($name) { Get-Content (Join-Path $Out "$name.json") -Raw | ConvertFrom-Json }
$Q = @('--no-audio', '--exit-after', '0.1')     # report-only runs

Write-Host "== screenshots"
UseCache 'shots'
App @('--load', $Song, '--window', '1400x820', '--loop-bars', '17:18', '--loop-report', "$Out\shot.json", '--screenshot', "$Out\shot_loop_full.png")
$r = Report 'shot'
$bar = ($r.loop.b - $r.loop.a) / 2.0 / 44100.0
$z0 = [Math]::Max(0, $r.loop.aSec - 2 * $bar); $z1 = $r.loop.bSec + 2 * $bar
App @('--load', $Song, '--window', '1400x820', '--loop-bars', '17:18', '--zoom', ("{0:F3}:{1:F3}" -f $z0, $z1), '--screenshot', "$Out\shot_loop_zoom.png")
# Name the auto-detected sections like a user would, loop one, trainer on...
$secs = @(); $names = @('Intro', 'Verse 1', 'Chorus', 'Verse 2', 'Chorus', 'Bridge', 'Solo', 'Chorus', 'Outro', 'Tag', 'End')
$auto = $r.sections
for ($i = 0; $i -lt $auto.Count; $i++) { $n = if ($i -lt $names.Count) { $names[$i] } else { "Part $($i+1)" }; $secs += ("{0}@{1:F4}:{2:F4}" -f $n, $auto[$i].aSec, $auto[$i].bSec) }
UseCache 'persist'
App @('--load', $Song, '--window', '1400x820', '--sections', ($secs -join ','), '--loop-section', '3', '--count-in', '4', '--trainer', '70:5:2:100', '--screenshot', "$Out\shot_sections_trainer.png")
# ...then re-open the song with no loop flags: everything comes back from the per-song store.
App @('--load', $Song, '--window', '1400x820', '--loop-report', "$Out\restored.json", '--screenshot', "$Out\shot_restored.png")

Write-Host "== UI self-test (lane/waveform drags, snapping, shortcuts, sections) + screenshot of the end state"
UseCache 'selftest'
App @('--load', $Song, '--window', '1400x820', '--loop-selftest', '--screenshot', "$Out\shot_selftest.png")
($log | Select-String 'selftest') | Out-File -Encoding utf8 "$Out\selftest_log.txt"

function LoopCase($name, [string[]]$loopArgs, [int]$passes, [string[]]$extra = @()) {
    Write-Host "== render $name"
    UseCache $name
    App (@('--load', $Song) + $loopArgs + $extra + @('--loop-report', "$Out\$name.json") + $Q)
    $j = Report $name
    $L = $j.loop.b - $j.loop.a
    $secs = ($passes * $L + 4600) / 44100.0
    App (@('--load', $Song) + $loopArgs + $extra + @('--render-wav', "$Out\ours_$name.wav", '--render-seconds', ("{0:F4}" -f $secs)))
    & $Py $seams reference --src $Song --a $j.loop.a --b $j.loop.b --passes ($passes + 1) --out "$Out\ref_$name.wav" | Out-Host
    & $Py $seams compare --ours "$Out\ours_$name.wav" --ref "$Out\ref_$name.wav" --src $Song --a $j.loop.a --b $j.loop.b --out-dir $Out --name $name | Out-Host
    if ($LASTEXITCODE -ne 0) { throw "analysis failed for $name" }
}
LoopCase 'bars17' @('--loop-bars', '17:18') 8
LoopCase 'free' @('--loop', '41.237:44.9') 8
LoopCase 'hardsplice' @('--loop', '41.237:44.9') 8 @('--loop-xfade', '0')

Write-Host "== count-in: 4 clicks at the detected tempo, then the loop"
UseCache 'countin'
App (@('--load', $Song, '--loop-bars', '17:18', '--count-in', '4', '--loop-report', "$Out\countin.json") + $Q)
$t = Report 'countin'
$L = $t.loop.b - $t.loop.a
$bf = [Math]::Round($t.trainer.beatFrames)
$secs = (4 * $bf + 2 * $L + 4600) / 44100.0
App @('--load', $Song, '--loop-bars', '17:18', '--count-in', '4', '--render-wav', "$Out\ours_countin.wav", '--render-seconds', ("{0:F4}" -f $secs))
& $Py $seams countin --wav "$Out\ours_countin.wav" --src $Song --a $t.loop.a --b $t.loop.b --beat-frames $bf --beats 4 --json "$Out\countin_check.json" | Out-Host

Write-Host "== auto speed-up 70% +10% every pass: after 4 seams the speed must read 1.000"
UseCache 'speedup'
$secs = (4 * $L + 20000) / 44100.0
App @('--load', $Song, '--loop-bars', '17:18', '--trainer', '70:10:1:100', '--render-wav', "$Out\ours_speedup.wav", '--render-seconds', ("{0:F4}" -f $secs))
($log | Select-String 'render-wav|loop:') | Out-File -Encoding utf8 "$Out\speedup_log.txt"
Write-Host "Evidence in $Out"
