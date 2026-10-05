# Real-time safety check of the playback path (the rt piece's evidence), repeatable.
#
#   .\src\rt\eval\rt-check.ps1 [-Exe build\riffrider.exe] [-RefExe <riffrider.exe of a reference build>]
#                              [-Runs 5] [-Seconds 30] [-SkipBench] [-SkipRenders]
#
# 1. Deadline benchmark (--rt-bench, see src/rt/RtBench.h) in six scenarios, each -Runs runs of
#    -Seconds seconds of device-paced 10 ms callbacks: 50 %, 125 % with a loop, the guitar stem
#    soloed, a live --speed-schedule (0.25 .. 2.0), live UI changes (speed, slider drags, pitch,
#    seeks, loop on/off) on the soloed guitar stem inside a loop, and 200 %. A scenario fails on
#    any device callback over its 10 ms budget, any underrun or any graph-lock miss (exit 7).
# 2. With -RefExe: bit-identity of --render-wav --render-float (the offline render path) against
#    the reference build, full song at 50 / 75 / 100 / 125 % and the guitar stem soloed at the same
#    speeds; byte-for-byte (SHA-256 of the float WAVs). Any difference fails.
#
# Uses a private RIFFRIDER_CACHE (no loops saved by other runs; nothing written to the shared
# per-song store) whose stems/ and models/ are junctions to the shared %LOCALAPPDATA%\RiffRider
# ones, so the cached stems are reused and nothing is re-separated. Exit code 0 = all passed.
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\..\build\riffrider.exe'),
    [string]$RefExe = '',
    [int]$Runs = 5,
    [double]$Seconds = 30,
    [switch]$SkipBench,
    [switch]$SkipRenders,
    [string]$Out = (Join-Path $env:TEMP 'riffrider-rt-check')
)
$ErrorActionPreference = 'Stop'
$song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
$Exe = (Resolve-Path $Exe).Path
if ($RefExe) { $RefExe = (Resolve-Path $RefExe).Path }
New-Item -ItemType Directory -Force $Out | Out-Null

$shared = & (Join-Path $PSScriptRoot '..\..\..\tools\shared-cache.ps1')
$cache = Join-Path $env:TEMP 'riffrider-rt-cache'
function Remove-Cache {
    foreach ($d in 'stems', 'models') { $j = Join-Path $cache $d; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null } }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') {
    New-Item -ItemType Directory -Force (Join-Path $shared $d) | Out-Null
    cmd /c mklink /J (Join-Path $cache $d) (Join-Path $shared $d) | Out-Null
}
$env:RIFFRIDER_CACHE = $cache
$env:RIFFMASTER_CACHE = $cache   # names-check: legacy (a reference build from before the rename reads this name)

function Start-App([string]$exe, [string[]]$argv) {
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($argv | ForEach-Object { if ("$_" -match '\s') { '"' + $_ + '"' } else { "$_" } }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    return @{ p = $p; err = $p.StandardError.ReadToEndAsync(); out = $p.StandardOutput.ReadToEndAsync() }
}
function Wait-App($h, [int]$timeoutSec) {
    if (-not $h.p.WaitForExit($timeoutSec * 1000)) { $h.p.Kill(); return @{ code = 124; log = 'TIMEOUT' } }
    $h.p.WaitForExit()
    return @{ code = $h.p.ExitCode; log = ($h.out.Result + $h.err.Result) }
}

$failures = @()
$summary = @()

if (-not $SkipBench) {
    $loop = '44:52'
    $sched = '0=0.5,3=0.75,6=1.0,9=1.25,12=0.33,15=2.0,18=0.6,21=1.0,24=0.25,27=0.8'
    $scenarios = [ordered]@{
        'speed 50%'                                   = @('--speed', '0.5')
        'speed 125% in a loop'                        = @('--speed', '1.25', '--loop', $loop)
        'guitar stem soloed, 50%'                     = @('--speed', '0.5', '--stem-solo', 'guitar')
        'live speed schedule 0.25..2.0'               = @('--speed-schedule', $sched)
        'live UI changes, guitar soloed, loop, 75%'   = @('--speed', '0.75', '--stem-solo', 'guitar', '--loop', $loop, '--rt-bench-live')
        'speed 200%'                                  = @('--speed', '2.0')
    }
    $timeout = [int]($Runs * $Seconds * 1.5) + 180
    foreach ($name in $scenarios.Keys) {
        $argv = @('--load', $song, '--no-audio') + $scenarios[$name] +
                @('--rt-bench', '--rt-bench-runs', "$Runs", '--rt-bench-seconds', "$Seconds", '--exit-after', '0.1')
        Write-Output "== bench: $name"
        $r = Wait-App (Start-App $Exe $argv) $timeout
        $lines = $r.log -split "`r?`n" | Where-Object { $_ -match 'rt-bench: (run |RESULT|render thread)|error' }
        $lines | ForEach-Object { "   $_" }
        $ok = $r.code -eq 0 -and ($r.log -match 'rt-bench: RESULT PASS')
        if (-not $ok) { $failures += "bench '$name' (exit $($r.code))" }
        $res = ($lines | Where-Object { $_ -match 'RESULT' }) -replace '^\[riffrider\] rt-bench: ', ''
        $summary += ('{0,-46} {1}' -f $name, $res)
    }
}

if ($RefExe -and -not $SkipRenders) {
    $cases = @()
    foreach ($sp in '0.5', '0.75', '1.0', '1.25') { $cases += , @("song-$sp", @('--speed', $sp)) }
    foreach ($sp in '0.5', '0.75', '1.0', '1.25') { $cases += , @("guitar-$sp", @('--speed', $sp, '--stem-solo', 'guitar')) }
    foreach ($c in $cases) {
        $tag = $c[0]
        $a = Join-Path $Out "ours-$tag.wav"
        $b = Join-Path $Out "ref-$tag.wav"
        $common = @('--load', $song, '--no-audio') + $c[1] + @('--render-float', '--render-wav')
        $ha = Start-App $Exe ($common + @($a))
        $hb = Start-App $RefExe ($common + @($b))
        $ra = Wait-App $ha 900
        $rb = Wait-App $hb 900
        $same = $false
        if ($ra.code -eq 0 -and $rb.code -eq 0 -and (Test-Path $a) -and (Test-Path $b)) {
            $same = (Get-FileHash $a -Algorithm SHA256).Hash -eq (Get-FileHash $b -Algorithm SHA256).Hash
        }
        $size = if (Test-Path $a) { (Get-Item $a).Length } else { 0 }
        $verdict = if ($same) { 'IDENTICAL' } else { 'DIFFERENT' }
        Write-Output ("== render {0,-12} {1} ({2:N0} bytes, exit {3}/{4})" -f $tag, $verdict, $size, $ra.code, $rb.code)
        if (-not $same) { $failures += "render $tag differs from the reference" }
        $summary += ('{0,-46} {1}' -f "render $tag vs reference", $verdict)
        Remove-Item -Force -ErrorAction SilentlyContinue $a, $b
    }
}

Remove-Cache
Write-Output ''
Write-Output '== summary'
$summary | ForEach-Object { "   $_" }
if ($failures.Count) {
    Write-Output "FAIL: $($failures -join '; ')"
    exit 1
}
Write-Output 'ALL PASS'
exit 0
