# Scripted check (dev-only): re-detecting sections never replaces or cuts a section you saved or typed,
# also across restarts (the per-song store keeps which sections are detected).
#   .\src\loop\eval\sections-keep-check.ps1 [-Exe build\riffrider.exe] [-Song <audio>]
# Uses a private RIFFRIDER_CACHE (deleted afterwards); exit 0 = pass, 1 = fail.
param(
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\..\build\riffrider.exe'),
    [string]$Song = 'C:\dev\deps\riffrider\media\bradsucks_bad_sign.mp3'
)
$ErrorActionPreference = 'Stop'
$work = Join-Path ([IO.Path]::GetTempPath()) ("rr-sections-keep-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
New-Item -ItemType Directory -Force $work | Out-Null
$env:RIFFRIDER_CACHE = Join-Path $work 'cache'
$env:RM_EXE = (Resolve-Path $Exe).Path
$env:RM_TIMEOUT = 180
$run = Join-Path $PSScriptRoot '..\..\..\tools\run-headless.ps1'
$fails = 0
function Check([bool]$ok, [string]$what) {
    if ($ok) { Write-Output "PASS $what" } else { Write-Output "FAIL $what"; $script:fails++ }
}
function Report([string]$name, [string[]]$extra) {
    $rep = Join-Path $work "$name.json"
    $null = & $run --load $Song --no-audio @extra --loop-report $rep --exit-after 0.1
    if (-not (Test-Path $rep)) { Write-Output "FAIL ${name}: no report"; $script:fails++; return $null }
    return (Get-Content $rep -Raw | ConvertFrom-Json)
}
function Mine($r) { @($r.sections | Where-Object { -not $_.detected }) }
function Overlaps($r) {
    $mine = Mine $r; $n = 0
    foreach ($s in @($r.sections | Where-Object { $_.detected })) {
        foreach ($m in $mine) { if ($s.a -lt $m.b -and $m.a -lt $s.b) { $n++ } }
    }
    return $n
}
try {
    # 1. first load: everything detected
    $r1 = Report 'r1' @()
    Check ($r1.sections.Count -ge 3 -and (Mine $r1).Count -eq 0) "first load: $($r1.sections.Count) sections, all detected"
    # 2. two sections of yours (typed), then re-detect in the same run
    $r2 = Report 'r2' @('--sections', 'My riff@20.5:41.25,Solo@120:150', '--detect-sections')
    $m2 = Mine $r2
    Check ($m2.Count -eq 2) "re-detect keeps both of yours ($($m2.Count))"
    $riff = $m2 | Where-Object { $_.name -eq 'My riff' }
    $solo = $m2 | Where-Object { $_.name -eq 'Solo' }
    Check ($riff -and [math]::Abs($riff.aSec - 20.5) -lt 1e-4 -and [math]::Abs($riff.bSec - 41.25) -lt 1e-4) "'My riff' is exactly 0:20.500-0:41.250"
    Check ($solo -and [math]::Abs($solo.aSec - 120) -lt 1e-4 -and [math]::Abs($solo.bSec - 150) -lt 1e-4) "'Solo' is exactly 2:00-2:30"
    Check ((Overlaps $r2) -eq 0) 'detected sections do not overlap yours'
    Check (@($r2.sections | Where-Object { $_.detected }).Count -ge 2) 'detected sections fill the rest'
    # 3. restart: the store remembers which sections are yours; re-detect again
    $r3 = Report 'r3' @('--detect-sections')
    $m3 = Mine $r3
    $same = ($m3.Count -eq 2)
    foreach ($m in $m2) { $same = $same -and @($m3 | Where-Object { $_.name -eq $m.name -and $_.a -eq $m.a -and $_.b -eq $m.b }).Count -eq 1 }
    Check $same 'after a restart re-detect still keeps yours unchanged'
    Check ((Overlaps $r3) -eq 0) 'after a restart: no overlap'
    Check ($r3.sections.Count -eq $r2.sections.Count) "after a restart: same list ($($r3.sections.Count) / $($r2.sections.Count))"
    # 4. a typed edit makes a detected section yours (kept by the next re-detect, also after a restart)
    $idx = 0; $end = ''
    for ($i = 0; $i -lt $r3.sections.Count; $i++) {
        $s = $r3.sections[$i]
        if ($s.detected -and $s.aSec -gt 45 -and ($s.bSec - $s.aSec) -gt 6) {
            $idx = $i + 1; $t = $s.bSec - 2.0
            $end = '{0}:{1:00.000}' -f [math]::Floor($t / 60), ($t - 60 * [math]::Floor($t / 60))
            break
        }
    }
    Check ($idx -gt 0) "picked detected section $idx to edit (end -> $end)"
    $r4 = Report 'r4' @('--section-type', "$idx.end=$end")
    $edited = $r4.sections[$idx - 1]
    Check ((Mine $r4).Count -eq 3 -and -not $edited.detected) "the typed edit made section $idx yours"
    $r5 = Report 'r5' @('--detect-sections')
    $kept = @($r5.sections | Where-Object { -not $_.detected -and $_.a -eq $edited.a -and $_.b -eq $edited.b }).Count
    Check ((Mine $r5).Count -eq 3 -and $kept -eq 1) 're-detect after a restart keeps the edited section exactly'
    Check ((Overlaps $r5) -eq 0) 'after the edit: no overlap'
    # 5. looping a detected section and saving the loop (M / "Save as section", --loop-save-section) makes it
    #    yours: no copy, same range, kept by re-detect after a restart
    $pick = 0
    for ($i = 0; $i -lt $r5.sections.Count; $i++) { if ($r5.sections[$i].detected) { $pick = $i + 1; break } }
    Check ($pick -gt 0) "picked detected section $pick to loop and save"
    $before = $r5.sections[$pick - 1]
    $r6 = Report 'r6' @('--loop-section', "$pick", '--loop-save-section')
    $s6 = $r6.sections[$pick - 1]
    Check ($r6.sections.Count -eq $r5.sections.Count -and -not $s6.detected -and $s6.a -eq $before.a -and $s6.b -eq $before.b) "saving the loop of detected section $pick made it yours (no copy)"
    $r7 = Report 'r7' @('--detect-sections')
    $kept7 = @($r7.sections | Where-Object { -not $_.detected -and $_.a -eq $before.a -and $_.b -eq $before.b }).Count
    Check ((Mine $r7).Count -eq 4 -and $kept7 -eq 1) 're-detect after a restart keeps the section saved from a detected loop'
    Check ((Overlaps $r7) -eq 0) 'after saving the loop: no overlap'
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
}
if ($fails) { Write-Output "sections-keep-check: $fails FAILED"; exit 1 }
Write-Output 'sections-keep-check: ALL PASS'
exit 0
