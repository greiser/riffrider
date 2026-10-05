# Stem export evidence (dev-only): runs every headless export the verifier asks for, then checks them
# with export_check.py (headers, bit depth, lengths, sums, loop length, speed) and takes the screenshots.
#   .\src\stems\eval\export-evidence.ps1 [-Out <dir>] [-Song <file>] [-Window 1600x900]
# Needs the song's stems in the cache (separate once with --stems-separate --stems-wait).
param(
    [string]$Out = (Join-Path $PSScriptRoot '..\..\..\build\export-evidence'),
    [string]$Song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3',
    [string]$Window = '1600x900',
    [string]$LoopA = '58.25',
    [string]$LoopB = '64.125'
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$run = Join-Path $root 'tools\run-headless.ps1'
if (Test-Path $Out) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$env:RM_TIMEOUT = '600'
# Private cache (no loop saved by another run shows up) with junctions to the shared stems / models.
$shared = & (Join-Path $PSScriptRoot '..\..\..\tools\shared-cache.ps1')
$cache = Join-Path $env:TEMP 'riffrider-export-cache'
function Remove-Cache {
    foreach ($d in 'stems', 'models') { $j = Join-Path $cache $d; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null } }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') { cmd /c mklink /J (Join-Path $cache $d) (Join-Path $shared $d) | Out-Null }
$env:RIFFRIDER_CACHE = $cache

function Export([string]$name, [string[]]$extra) {
    $dir = Join-Path $Out $name
    $a = @('--load', $Song, '--no-audio', '--stems-export', $dir, '--stems-export-report', "$dir.json") + $extra + @('--exit-after', '0.1')
    $log = & $run @a
    $code = $LASTEXITCODE
    ($log | Select-String 'stems-export|error') | ForEach-Object { "  $_" }
    if ($code -ne 0) { throw "$name failed (exit $code)" }
}

Write-Output 'exports:'
Export 'separate-wav32f'      @('--stems-export-format', 'wav32f')
Export 'separate-wav24'       @('--stems-export-format', 'wav24')
Export 'separate-wav16'       @('--stems-export-format', 'wav16')
Export 'guitar-only-wav24'    @('--stems-export-stems', 'guitar-only', '--stems-export-format', 'wav24')
Export 'no-guitar-combined'   @('--stems-export-stems', 'no-guitar', '--stems-export-mode', 'combined', '--stems-export-format', 'wav24')
Export 'all-combined-wav32f'  @('--stems-export-mode', 'combined', '--stems-export-format', 'wav32f')
Export 'all-combined-wav24'   @('--stems-export-mode', 'combined', '--stems-export-format', 'wav24')
Export 'all-combined-wav16'   @('--stems-export-mode', 'combined', '--stems-export-format', 'wav16')
Export 'avoid-clip-wav16'     @('--stems-export-mode', 'combined', '--stems-export-format', 'wav16', '--stems-export-avoid-clip')
Export 'loop-separate-wav24'  @('--loop', "${LoopA}:${LoopB}", '--stems-export-range', 'loop', '--stems-export-format', 'wav24')
Export 'loop-combined-wav32f' @('--loop', "${LoopA}:${LoopB}", '--stems-export-range', 'loop', '--stems-export-mode', 'combined', '--stems-export-format', 'wav32f')
Export 'speed75-combined'     @('--speed', '0.75', '--stems-export-speed', '--stems-export-mode', 'combined', '--stems-export-format', 'wav24')
Export 'speed75-guitar'       @('--speed', '0.75', '--stems-export-speed', '--stems-export-stems', 'guitar-only', '--stems-export-format', 'wav32f')
Export 'speed75-loop-guitar'  @('--speed', '0.75', '--loop', "${LoopA}:${LoopB}", '--stems-export-range', 'loop', '--stems-export-speed', '--stems-export-stems', 'guitar-only', '--stems-export-format', 'wav24')
Export 'flac24-separate'      @('--stems-export-format', 'flac24')
Export 'flac16-combined'      @('--stems-export-mode', 'combined', '--stems-export-format', 'flac16')
Export 'mixer-combined'       @('--stems-preset', 'guitar-up', '--stem-pans', 'guitar=-0.5', '--stems-export-mode', 'combined', '--stems-export-mix', 'mixer', '--stems-export-format', 'wav32f')
if (Get-Command ffmpeg -ErrorAction SilentlyContinue) {
    Export 'mp3-combined'     @('--stems-export-stems', 'no-guitar', '--stems-export-mode', 'combined', '--stems-export-format', 'mp3')
}
# Through the dialog into a neutral folder (no product name in the path shown on the screenshot), then moved
# next to the other exports for the checks.
$neutral = Join-Path $env:USERPROFILE 'Music\Song exports'
if (Test-Path $neutral) { Remove-Item -Recurse -Force $neutral }
$log = & $run --load $Song --no-audio --stems-export $neutral --stems-export-report (Join-Path $Out 'via-dialog.json') --stems-export-ui --stems-export-stems 'guitar,bass' --stems-export-format flac24 --window $Window --stems-export-shot (Join-Path $Out 'export-dialog-done.png') --exit-after 0.1
if ($LASTEXITCODE -ne 0) { throw "via-dialog failed (exit $LASTEXITCODE)" }
($log | Select-String 'stems-export|error') | ForEach-Object { "  $_" }
Move-Item $neutral (Join-Path $Out 'via-dialog')

Write-Output 'reference: the song through the playback path at 75 %'
& $run --load $Song --no-audio --speed 0.75 --render-wav (Join-Path $Out 'render-wav-75.wav') --render-float | Select-String 'render|error'

Write-Output 'screenshots:'
& $run --load $Song --no-audio --window $Window --loop "${LoopA}:${LoopB}" --tab stems --stems-wait --screenshot (Join-Path $Out 'stems-tab.png') | Select-String 'screenshot|error'
& $run --load $Song --no-audio --window $Window --loop "${LoopA}:${LoopB}" --speed 0.75 --stems-wait --stems-export-folder $neutral --stems-export-shot (Join-Path $Out 'export-dialog.png') --stems-export-stems no-guitar --stems-export-mode combined --stems-export-range loop --stems-export-speed --exit-after 0.1 | Select-String 'shot|error'
& $run --load $Song --no-audio --window $Window --stems-wait --stems-export-folder $neutral --stems-export-shot (Join-Path $Out 'export-dialog-clip.png') --stems-export-stems no-guitar --stems-export-mode combined --stems-export-format wav24 --exit-after 0.1 | Select-String 'shot|error'

Write-Output 'dialog behavior:'
# The real dialog after a click that changes its content (speed on -> off brings back the clipping row):
# every control must stay inside the window (exit 5 otherwise). The shot includes the native title bar.
$log = & $run --load $Song --no-audio --window $Window --speed 0.75 --tab stems --stems-wait --stems-export-folder $neutral --stems-export-shot (Join-Path $Out 'export-dialog-speed-off.png') --stems-export-set-speed off --stems-export-layout-check --exit-after 0.1
($log | Select-String 'stems-export-layout|error') | ForEach-Object { "  $_" }
if ($LASTEXITCODE -ne 0) { throw "layout check failed (exit $LASTEXITCODE)" }
$log = & $run --load $Song --no-audio --window $Window --stems-wait --stems-export-folder $neutral --stems-export-shot (Join-Path $Out 'export-dialog-wav32f.png') --stems-export-set-format wav32f --stems-export-mode combined --stems-export-layout-check --exit-after 0.1
($log | Select-String 'stems-export-layout|error') | ForEach-Object { "  $_" }
if ($LASTEXITCODE -ne 0) { throw "layout check failed (exit $LASTEXITCODE)" }
# Cancel through the dialog (the Cancel button = Close = Escape = X): nothing may be left behind.
foreach ($t in '0.5', '5.0') {
    $cdir = Join-Path $Out "cancel-$t"
    $log = & $run --load $Song --no-audio --stems-export $cdir --stems-export-ui --stems-export-format flac24 --stems-export-cancel-after $t --exit-after 0.1
    ($log | Select-String 'Cancel|cancel result|left behind|error') | ForEach-Object { "  $_" }
    if ($LASTEXITCODE -ne 0) { throw "cancel after $t s left files (exit $LASTEXITCODE)" }
    if ((Test-Path $cdir) -and (Get-ChildItem $cdir).Count -gt 0) { throw "cancel after $t s left files" }
}

$py = 'C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe'
$ErrorActionPreference = 'Continue'
& $py (Join-Path $PSScriptRoot 'export_check.py') $Out $Song 2>&1 | ForEach-Object { "$_" }
$code = $LASTEXITCODE
Remove-Cache
exit $code
