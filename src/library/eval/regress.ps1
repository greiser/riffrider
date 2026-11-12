# Round 8 regression checks (dev-only): self-tests, ctest, the real-time benchmark and bit-identical
# Isolate-off renders against a reference build. Private cache and settings for our build; the reference
# build gets a private cache and a private settings file too (afb2b4b has --settings).
#   .\src\library\eval\regress.ps1 -RefExe <riffrider.exe of the base commit> -Work <scratch dir> [-Exe build\riffrider.exe]
param([Parameter(Mandatory = $true)][string]$RefExe, [Parameter(Mandatory = $true)][string]$Work,
      [string]$Exe = 'build\riffrider.exe', [int]$BenchRuns = 5, [switch]$SkipBench, [switch]$OnlyRenders)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
$Exe = (Resolve-Path $Exe).Path
$RefExe = (Resolve-Path $RefExe).Path
New-Item -ItemType Directory -Force $Work | Out-Null
$song = 'C:\dev\deps\riffrider\media\bradsucks_bad_sign.mp3'
$results = [ordered]@{}

function Run-App([string]$exe, [string[]]$a, [string]$cache, [int]$timeoutS = 900) {
    $env:RIFFRIDER_CACHE = $cache
    Remove-Item Env:RIFFRIDER_SETTINGS -ErrorAction SilentlyContinue
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $psi.Arguments = ($a | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $p = [System.Diagnostics.Process]::Start($psi)
    $err = $p.StandardError.ReadToEndAsync(); $out = $p.StandardOutput.ReadToEndAsync()
    if (-not $p.WaitForExit($timeoutS * 1000)) { $p.Kill(); return @{ code = 124; log = 'TIMEOUT' } }
    $p.WaitForExit()
    return @{ code = $p.ExitCode; log = ($out.Result + $err.Result) }
}

$ourCache = Join-Path $Work 'cache-ours'
$refCache = Join-Path $Work 'cache-ref'
$S = Join-Path $Work 'settings.ini'

# 1. self-tests (our build)
if (-not $OnlyRenders) {
foreach ($t in @(@('isolate-selftest', @('--isolate-selftest')), @('loop-selftest', @('--loop-selftest')), @('edit-selftest', @('--edit-selftest')))) {
    $r = Run-App $Exe (@('--settings', $S, '--no-audio', '--load', $song) + $t[1] + @('--exit-after', '1')) $ourCache
    Set-Content -Encoding utf8 (Join-Path $Work "$($t[0]).log") $r.log
    $fails = ([regex]::Matches($r.log, 'FAIL')).Count
    $passes = ([regex]::Matches($r.log, 'PASS')).Count
    $results[$t[0]] = [ordered]@{ exit = $r.code; pass = $passes; failLines = $fails }
    Write-Output ("{0}: exit {1}, {2} PASS, {3} FAIL" -f $t[0], $r.code, $passes, $fails)
}

# 2. ctest
Push-Location (Split-Path $Exe)
$ErrorActionPreference = 'Continue'
$ct = & ctest --output-on-failure 2>&1 | Out-String
$ErrorActionPreference = 'Stop'
Pop-Location
Set-Content -Encoding utf8 (Join-Path $Work 'ctest.log') $ct
$results['ctest'] = ($ct -split "`n" | Where-Object { $_ -match 'tests passed|tests failed' }) -join ' '
Write-Output "ctest: $($results['ctest'])"
}

# 3. bit-identical renders with Isolate off (never on, and switched off after settings)
$cases = @(
    @('speed050', @('--speed', '0.5', '--seek', '30', '--render-seconds', '12')),
    @('speed075', @('--speed', '0.75', '--seek', '30', '--render-seconds', '12')),
    @('speed100', @('--seek', '30', '--render-seconds', '12')),
    @('speed125', @('--speed', '1.25', '--seek', '30', '--render-seconds', '12')),
    @('loop075', @('--speed', '0.75', '--loop', '61.5:76.3', '--render-seconds', '30')),
    @('countin', @('--count-in', '1bar', '--seek', '60', '--render-seconds', '10')),
    @('pitch', @('--pitch', '-2', '--seek', '40', '--render-seconds', '10')),
    @('isooff', @('--isolate', 'f=400-2500,amount=-30', '--isolate-off', '--seek', '30', '--render-seconds', '10')),
    @('speed200', @('--speed', '2.0', '--seek', '20', '--render-seconds', '10')),
    @('pitch3speed090', @('--speed', '0.9', '--pitch', '3', '--seek', '100', '--render-seconds', '10')),
    # round 8 focus mode: the same render with focus mode on (this run) and with focus mode saved in the settings store
    @('focus-loop080', @('--speed', '0.8', '--loop', '61.5:76.3', '--render-seconds', '20'), @('--focus', 'on')),
    @('focus-saved100', @('--seek', '45', '--render-seconds', '10'), @(), 'focus-saved.ini')
)
$bit = [ordered]@{}
# focus mode saved in a private settings file (as the Focus toggle saves it)
$fs = Join-Path $Work 'focus-saved.ini'
if (Test-Path $fs) { Remove-Item $fs }
$null = Run-App $Exe @('--settings', $fs, '--no-audio', '--library-script', 'focus on', '--exit-after', '0.3') (Join-Path $Work 'cache-render-ours')
foreach ($c in $cases) {
    $a = Join-Path $Work "$($c[0])-ours.wav"; $b = Join-Path $Work "$($c[0])-ref.wav"
    $common = @('--no-audio', '--load', $song, '--render-float') + $c[1]
    # fresh private caches for both builds (the self-tests above save loops / sections for this song in theirs)
    # every run ends by itself (--exit-after) even if a render did not start; the render itself is unaffected
    $ini = if ($c.Count -gt 3) { Join-Path $Work $c[3] } else { Join-Path $Work 'render.ini' }
    $oursExtra = if ($c.Count -gt 2) { $c[2] } else { @() }
    $ra = Run-App $Exe (@('--settings', $ini) + $common + $oursExtra + @('--render-wav', $a, '--exit-after', '600')) (Join-Path $Work 'cache-render-ours')
    $rb = Run-App $RefExe (@('--settings', (Join-Path $Work 'ref.ini')) + $common + @('--render-wav', $b, '--exit-after', '600')) $refCache
    $same = (Test-Path $a) -and (Test-Path $b) -and ((Get-FileHash $a).Hash -eq (Get-FileHash $b).Hash)
    $bit[$c[0]] = [ordered]@{ identical = $same; bytes = (Get-Item $a -ErrorAction SilentlyContinue).Length; exitOurs = $ra.code; exitRef = $rb.code }
    Write-Output ("render {0}: {1}" -f $c[0], $(if ($same) { 'bit-identical' } else { 'DIFFERENT' }))
    Remove-Item $a, $b -ErrorAction SilentlyContinue
}
$results['renders'] = $bit

# 4. real-time benchmark (default scenario, then 75 % in a loop with Isolate on)
if (-not $SkipBench -and -not $OnlyRenders) {
    foreach ($bcase in @(@('bench-default', @()), @('bench-loop-isolate', @('--speed', '0.75', '--loop', '61.5:76.3', '--isolate', 'f=400-2500,amount=-30')))) {
        $r = Run-App $Exe (@('--settings', $S, '--no-audio', '--load', $song, '--rt-bench', '--rt-bench-runs', "$BenchRuns") + $bcase[1] + @('--exit-after', '0.1')) $ourCache 1800
        Set-Content -Encoding utf8 (Join-Path $Work "$($bcase[0]).log") $r.log
        $over = ($r.log -split "`n" | Where-Object { $_ -match 'over budget|over-budget|underrun' }) -join ' | '
        $results[$bcase[0]] = [ordered]@{ exit = $r.code; summary = $over }
        Write-Output ("{0}: exit {1}  {2}" -f $bcase[0], $r.code, $over)
    }
}

# 5. text checks
$results['check-american'] = (& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'tools\check-american.ps1') 2>&1 | Out-String).Trim()
$results['check-names'] = (& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $root 'tools\check-names.ps1') 2>&1 | Out-String).Trim()
Write-Output "check-american: $($results['check-american'])"
Write-Output "check-names: $($results['check-names'])"
$results | ConvertTo-Json -Depth 5 | Set-Content -Encoding utf8 (Join-Path $Work 'regress.json')
