# Isolate solo: repeatable checks (dev-only).
#   .\src\isolate\eval\isolate-check.ps1 -RefExe <riffrider.exe of the base commit> [-Out <dir>] [-SkipBench]
# 1. --isolate-selftest (numeric: bypass bit-exact, reconstruction, band/mute/stereo levels, no clicks on a
#    sine while toggling and jumping; Fit to the solo on a known part, Fuller tone level; UI: handle/band drags,
#    typed Hz, presets, mute, stereo window, on/off, Snap + arrow keys).
# 2. Bit-identical renders with Isolate OFF vs the reference build: never switched on, and with settings
#    applied but switched off (--isolate-off), at 50/75/100/125 %, in a loop, with a count-in, guitar stem soloed;
#    and a fit that must not switch it back on: --isolate-off / --isolate-panel closed with --isolate-fit, and
#    the Lead guitar solo preset (which fits to the loop) with --isolate-panel closed.
# 3. No clicks while the box moves during playback: renders with a scripted sweep (jumps every 0.5 s,
#    continuous drags, stereo window moving, on/off), at 100 %, at 75 % in a loop and at 50 % with a count-in,
#    checked against the dry render (click_check.py), also with Fuller tone on and with the semitone steps of
#    Snap (a handle stepping a semitone every 0.25 s, what holding an arrow key does) and with Keep harmonics,
#    plain and following the guitar (after a fit from the mix alone); the detector is proven on injected clicks.
# 4. --rt-bench with Isolate on (zero over-budget callbacks, no underruns): 50 %, 125 % in a loop with the
#    stereo window, guitar stem inside the band, live UI changes, and Fuller tone while Fit to the solo's
#    guitar finder runs on all cores (an excerpt with no stems).
# Round 7 (the solo map): 2b. a region of the whole stereo width (--isolate-region LO-HI@-1..1) renders exactly
#    like the reference build's band alone (Isolate ON, same band), at 100 % and at 75 % in a loop; 3b. no clicks
#    while a region sweeps (band and stereo window moving together) and while only the stereo range sweeps;
#    3c. live map drags during playback (--isolate-drag-test region / stereo): every move reaches the audio
#    thread in under 50 ms, and what the paced callbacks played is click-free against a dry render
#    (drag_check.py); 4. --rt-bench also while the map builds (all cores), with Hear what's removed, and a narrow
#    region. Iteration 5: 3c also toggles Hear removed every 30 ms and moves the spot listening (right button held,
#    released and pressed again) during playback, and paints the map (the live readout) after every change.
# Private RIFFRIDER_CACHE: a junction to the shared stems (cached stems reused, never re-split) and a private
# models folder (weights hard-linked, graphs copied), so nothing is written into the shared folders.
# -Exe: our build (default build\riffrider.exe); -Shared: the folder whose models\ (and stems\) are linked
# (default the user's shared folder, tools\shared-cache.ps1).
# Round 10 ("iso-stem"): pass -Shared as a PRIVATE cache (never the user's folder). -StemSong: a song whose stems the app has
# cached in it (default the main test song) for the cases that need the guitar stem; 3c also drags the box in the stem state
# while the stem switch goes off and on ("stem", on -StemExcerpt, an eval excerpt with cached stems), and 4 benches the stem
# mask (the whole guitar, and a box with a stereo window by the stem's own position).
param([Parameter(Mandatory = $true)][string]$RefExe, [string]$Exe = '', [string]$Shared = '', [string]$Out = '', [switch]$SkipBench,
      [string]$StemSong = '', [string]$StemExcerpt = 'C:\dev\deps\riffrider\media\stemseval\guitar\Surplus Stems - Harkee\mixture.wav')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Out) { $Out = Join-Path $root 'build\isolate-check' }
New-Item -ItemType Directory -Force $Out | Out-Null
$exe = if ($Exe) { (Resolve-Path $Exe).Path } else { Join-Path $root 'build\riffrider.exe' }
$py = 'C:\dev\deps\riffrider\evalvenv\Scripts\python.exe'
$song = 'C:\dev\deps\riffrider\media\bradsucks_bad_sign.mp3'
if (-not $StemSong) { $StemSong = $song }
$shared = if ($Shared) { $Shared } else { & (Join-Path $PSScriptRoot '..\..\..\tools\shared-cache.ps1') }
if ($Shared) { New-Item -ItemType Directory -Force (Join-Path $shared 'stems') | Out-Null }   # never in the user's folder
$cache = Join-Path $env:TEMP 'riffrider-isolate-check-cache'
function Remove-Cache {
    $j = Join-Path $cache 'stems'; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force $cache | Out-Null
cmd /c mklink /J (Join-Path $cache 'stems') (Join-Path $shared 'stems') | Out-Null
foreach ($m in Get-ChildItem (Join-Path $shared 'models') -Directory -ErrorAction SilentlyContinue) {
    $dst = Join-Path $cache "models\$($m.Name)"
    New-Item -ItemType Directory -Force $dst | Out-Null
    foreach ($f in Get-ChildItem $m.FullName -File) {
        if ($f.Extension -eq '.weights') { New-Item -ItemType HardLink -Path (Join-Path $dst $f.Name) -Target $f.FullName | Out-Null }
        else { Copy-Item $f.FullName $dst }
    }
}
$env:RIFFRIDER_CACHE = $cache
$env:RIFFMASTER_CACHE = $cache   # names-check: legacy (a reference build from before the rename reads this name)
$fails = @()

$script:runNo = 0
function Run([string]$exePath, [string[]]$argv) {
    # round 9 iteration 2: every run gets its own fresh private settings file (never the user's settings; a scripted run
    # without one already uses an empty in-memory store, this makes it explicit) and always --exit-after
    $script:runNo++
    $ini = Join-Path $Out ("run-settings-{0}.ini" -f $script:runNo)
    if (Test-Path $ini) { Remove-Item $ini }
    $argv = @($argv) + @('--settings', $ini)
    if (-not ($argv -contains '--exit-after')) { $argv += @('--exit-after', '0.1') }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exePath
    $psi.Arguments = ($argv | ForEach-Object { if ("$_" -match '[\s"]') { '"' + $_ + '"' } else { "$_" } }) -join ' '
    $psi.UseShellExecute = $false
    $psi.RedirectStandardError = $true
    $psi.RedirectStandardOutput = $true
    $p = [Diagnostics.Process]::Start($psi)
    $err = $p.StandardError.ReadToEndAsync()
    $null = $p.StandardOutput.ReadToEnd()
    $p.WaitForExit()
    if (Test-Path $ini) { Remove-Item $ini }
    return @{ code = $p.ExitCode; log = $err.Result }
}

# ---- 1. self-test
Write-Output '== 1. self-test'
$r = Run $exe @('--load', $song, '--window', '1600x900', '--isolate-selftest', '--exit-after', '0.1')
$r.log | Out-File (Join-Path $Out 'selftest.txt') -Encoding utf8
$r.log -split "`n" | Select-String 'isolate-selftest' | ForEach-Object { "   $_" }
if ($r.code -ne 0) { $fails += 'selftest' }

# ---- 2. bit-identical renders with Isolate off
Write-Output '== 2. bit-identical renders with Isolate off vs the reference build'
$cases = [ordered]@{
    'full-100'      = @('--seek', '0')
    'speed-50'      = @('--seek', '60', '--speed', '0.5', '--render-seconds', '30')
    'speed-75-loop' = @('--loop', '58.25:64.125', '--speed', '0.75', '--render-seconds', '30')
    'speed-125'     = @('--seek', '100', '--speed', '1.25', '--render-seconds', '30')
    'countin-70'    = @('--seek', '150', '--speed', '0.7', '--count-in', '1bar', '--render-seconds', '20')
    'guitar-stem'   = @('--seek', '140', '--stems-wait', '--stem-solo', 'guitar', '--speed', '0.8', '--render-seconds', '25')
}
$ident = @()
foreach ($k in $cases.Keys) {
    $a = $cases[$k]
    $refWav = Join-Path $Out "ident-$k-ref.wav"
    $offWav = Join-Path $Out "ident-$k-never.wav"
    $setWav = Join-Path $Out "ident-$k-isolate-off.wav"
    $s = if ($k -eq 'guitar-stem') { $StemSong } else { $song }
    $r1 = Run $RefExe (@('--load', $s) + $a + @('--render-wav', $refWav, '--render-float'))
    $r2 = Run $exe (@('--load', $s) + $a + @('--render-wav', $offWav, '--render-float'))
    $r3 = Run $exe (@('--load', $s) + $a + @('--isolate', 'f=300-3000,amount=-60,pan=-0.5..0.5', '--isolate-off', '--render-wav', $setWav, '--render-float'))
    $h1 = (Get-FileHash $refWav).Hash; $h2 = (Get-FileHash $offWav).Hash; $h3 = (Get-FileHash $setWav).Hash
    $ok = ($r1.code -eq 0) -and ($r2.code -eq 0) -and ($r3.code -eq 0) -and ($h1 -eq $h2) -and ($h1 -eq $h3)
    $ident += [pscustomobject]@{ case = $k; ref = $h1.Substring(0, 16); never_on = $h2.Substring(0, 16); settings_but_off = $h3.Substring(0, 16); bytes = (Get-Item $refWav).Length; identical = $ok }
    Write-Output ("   {0,-14} {1}  ref {2}  ours {3}  ours+settings-off {4}" -f $k, $(if ($ok) { 'IDENTICAL' } else { 'DIFFERENT' }), $h1.Substring(0, 12), $h2.Substring(0, 12), $h3.Substring(0, 12))
    if (-not $ok) { $fails += "ident-$k" }
    Remove-Item $refWav, $offWav, $setWav -ErrorAction SilentlyContinue
}
# a fit (or the Lead preset's fit) together with --isolate-off / --isolate-panel closed: still bypassed
$fitOff = [ordered]@{
    'fit-isolate-off'    = @(@('--seek', '60', '--render-seconds', '20'), @('--isolate-off', '--isolate-fit', '60:70'))
    'fit-panel-closed'   = @(@('--seek', '60', '--render-seconds', '20'), @('--isolate-panel', 'closed', '--isolate-fit', '60:70'))
    'lead-panel-closed'  = @(@('--loop', '60:70', '--render-seconds', '20'), @('--isolate-preset', 'lead', '--isolate-panel', 'closed'))
    'fit-off-75-loop'    = @(@('--loop', '60:70', '--speed', '0.75', '--render-seconds', '20'), @('--isolate', 'harm=on,fuller=on', '--isolate-fit', 'auto', '--isolate-off'))
}
foreach ($k in $fitOff.Keys) {
    $base, $extra = $fitOff[$k]
    $refWav = Join-Path $Out "ident-$k-ref.wav"
    $ourWav = Join-Path $Out "ident-$k-ours.wav"
    $rep = Join-Path $Out "ident-$k.json"
    $r1 = Run $RefExe (@('--load', $song) + $base + @('--render-wav', $refWav, '--render-float'))
    $r2 = Run $exe (@('--load', $song) + $base + $extra + @('--isolate-report', $rep, '--render-wav', $ourWav, '--render-float'))
    $h1 = (Get-FileHash $refWav).Hash; $h2 = (Get-FileHash $ourWav).Hash
    $j = Get-Content $rep -Raw | ConvertFrom-Json
    $ok = ($r1.code -eq 0) -and ($r2.code -eq 0) -and ($h1 -eq $h2) -and (-not $j.params.on) -and ($null -ne $j.fit)
    if ($k -match 'closed') { $ok = $ok -and (-not $j.panelOpen) }
    $ident += [pscustomobject]@{ case = $k; ref = $h1.Substring(0, 16); never_on = $h2.Substring(0, 16); settings_but_off = "on=$($j.params.on) panelOpen=$($j.panelOpen) fitted=$($null -ne $j.fit)"; bytes = (Get-Item $refWav).Length; identical = $ok }
    Write-Output ("   {0,-17} {1}  ref {2}  ours {3}  on={4} panelOpen={5} fitted={6}" -f $k, $(if ($ok) { 'IDENTICAL' } else { 'DIFFERENT' }), $h1.Substring(0, 12), $h2.Substring(0, 12), $j.params.on, $j.panelOpen, ($null -ne $j.fit))
    if (-not $ok) { $fails += "ident-$k" }
    Remove-Item $refWav, $ourWav -ErrorAction SilentlyContinue
}
$ident | ConvertTo-Json | Out-File (Join-Path $Out 'bit-identical.json') -Encoding utf8

# ---- 2b. round 7: a region of the whole stereo width = the band alone, bit for bit (Isolate ON)
Write-Output '== 2b. full-width region renders exactly like the reference build''s band (Isolate on)'
$full = [ordered]@{
    'full-width-100'     = @(@('--seek', '60', '--render-seconds', '20'), '400-2500')
    'full-width-75-loop' = @(@('--loop', '150:166', '--speed', '0.75', '--render-seconds', '25'), '700-5000')
}
foreach ($k in $full.Keys) {
    $base, $band = $full[$k]
    $refWav = Join-Path $Out "ident-$k-ref.wav"
    $ourWav = Join-Path $Out "ident-$k-ours.wav"
    $r1 = Run $RefExe (@('--load', $song) + $base + @('--isolate', "f=$band,amount=-40", '--render-wav', $refWav, '--render-float'))
    $r2 = Run $exe (@('--load', $song) + $base + @("--isolate-region=$band@-1..1", '--isolate-map-background', '--render-wav', $ourWav, '--render-float'))
    $h1 = (Get-FileHash $refWav).Hash; $h2 = (Get-FileHash $ourWav).Hash
    $ok = ($r1.code -eq 0) -and ($r2.code -eq 0) -and ($h1 -eq $h2)
    $ident += [pscustomobject]@{ case = $k; ref = $h1.Substring(0, 16); never_on = $h2.Substring(0, 16); settings_but_off = "Isolate ON, band $band, ours as a full-width region"; bytes = (Get-Item $refWav).Length; identical = $ok }
    Write-Output ("   {0,-19} {1}  ref band {2}  ours region {3}" -f $k, $(if ($ok) { 'IDENTICAL' } else { 'DIFFERENT' }), $h1.Substring(0, 12), $h2.Substring(0, 12))
    if (-not $ok) { $fails += "ident-$k" }
    Remove-Item $refWav, $ourWav -ErrorAction SilentlyContinue
}
$ident | ConvertTo-Json | Out-File (Join-Path $Out 'bit-identical.json') -Encoding utf8

# ---- 3. clicks while the box moves
Write-Output '== 3. no clicks while the box moves during playback'
# song seconds: jumps every 0.5 s (outside <-> inside the main guitar register), continuous drags,
# a moving stereo window; then Isolate is toggled by a second render with --isolate-off segments is not
# possible, so on/off toggling is covered by the self-test's sine check.
$sweep = '150=700-5000,150.5=150-1000,151=2000-8000,151.5=300-1200@-1..-0.2,152=1000-4000@0.2..1,152.5=80-400,' +
         '153=700-5000,155=200-1000,157=2000-8000,159=400-2500@-1..1,161=400-2500@-0.4..0.4,163=400-2500@0.5..1,' +
         '163.5=100-6000,164=1500-2000,164.5=120-8000,165=600-3000@-1..0,165.3=600-3000@0..1,165.6=600-3000@-1..0'
# instant handle jumps (what a preset click does), 1 s apart
$jumps = '150=700-5000,151=700-5000,151.001=100-800,152=100-800,152.001=2000-8000,153=2000-8000,153.001=600-3000,' +
         '154=600-3000,154.001=700-5000,155=700-5000,155.001=80-300,156=80-300,156.001=1500-2000,157=1500-2000,157.001=700-5000'
# semitone steps every 0.25 s (snap + arrow keys held), both handles
$steps = (0..23 | ForEach-Object { $t = 150 + 0.25 * $_; $lo = 440 * [math]::Pow(2, ($_ - 12) / 12.0); '{0}={1:F3}-{2:F3},{3}={1:F3}-{2:F3}' -f $t, $lo, ($lo * 4), ($t + 0.2499) }) -join ','
$clickCases = [ordered]@{
    'sweep-100'        = @('--seek', '150', '--render-seconds', '16')
    'sweep-100-fuller' = @('--seek', '150', '--render-seconds', '16')
    'sweep-100-harmonics' = @('--seek', '150', '--render-seconds', '16')
    # Keep harmonics following the guitar: a fit from the mix alone over the swept seconds hands its share per
    # cell to the filter (the comb opens and closes over time), then the same sweep
    'sweep-100-harm-follows' = @('--seek', '150', '--render-seconds', '16')
    'semitone-steps'   = @('--seek', '150', '--render-seconds', '7')
    'jumps-100'        = @('--seek', '150', '--render-seconds', '9')
    # limiter off at other speeds: its level-dependent gain would make the louder dry render the odd one out
    'sweep-75-loop'    = @('--loop', '150:166', '--speed', '0.75', '--stretch-config', 'limiter=off', '--render-seconds', '30')
    'sweep-50-countin' = @('--seek', '150', '--speed', '0.5', '--stretch-config', 'limiter=off', '--count-in', '1bar', '--render-seconds', '34')
    # round 7: a region on the map dragged around (band and stereo window together), and the stereo range alone
    'region-sweep'     = @('--seek', '150', '--render-seconds', '16')
    'stereo-sweep'     = @('--seek', '150', '--render-seconds', '16')
}
# region sweep: a 7-semitone box of 0.5 stereo width traveling across the map and back, plus a few grabs
$regionSweep = (0..32 | ForEach-Object {
    $t = 150 + 0.45 * $_; $u = 0.5 - 0.5 * [math]::Cos([math]::PI * $_ / 16)
    $lo = 200 * [math]::Pow(15, $u); $pl = -1 + 1.5 * $u
    '{0:F3}={1:F2}-{2:F2}@{3:F3}..{4:F3}' -f $t, $lo, ($lo * 1.498), $pl, ($pl + 0.5) }) -join ','
# stereo sweep: band fixed at 400-2500 Hz, a 0.3 wide stereo window sliding L -> R -> L, then widening to the full width
$stereoSweep = (0..30 | ForEach-Object {
    $t = 150 + 0.45 * $_; $u = 0.5 - 0.5 * [math]::Cos([math]::PI * $_ / 15)
    $pl = -1 + 1.7 * $u
    '{0:F3}=400-2500@{1:F3}..{2:F3}' -f $t, $pl, ($pl + 0.3) }) -join ','
$stereoSweep += ',164.5=400-2500@-0.2..0.4,165.5=400-2500@-1..1'
$clicks = @()
foreach ($k in $clickCases.Keys) {
    $a = $clickCases[$k]
    $dry = Join-Path $Out "click-$k-dry.wav"
    $wet = Join-Path $Out "click-$k-sweep.wav"
    $null = Run $exe (@('--load', $song) + $a + @('--render-wav', $dry, '--render-float'))
    # The sweep is keyed on the SONG timeline; in the loop it returns to its first setting before B, so the
    # wrap B -> A is not also a jump of the handles (a user's handle moves are continuous in time, also across
    # a loop seam; instant jumps are covered by the jumps every 0.5 s and by the self-test).
    $sw = if ($k -eq 'sweep-75-loop') { $sweep + ',165.9=700-5000' } elseif ($k -eq 'jumps-100') { $jumps } elseif ($k -eq 'semitone-steps') { $steps } elseif ($k -eq 'region-sweep') { $regionSweep } elseif ($k -eq 'stereo-sweep') { $stereoSweep } else { $sweep }
    $spec = if ($k -eq 'sweep-100-fuller') { 'f=700-5000,amount=-40,fuller=on' } elseif ($k -eq 'sweep-100-harmonics') { 'f=700-5000,amount=-40,harm=on,notes=E3+A3+B3+E4+G4' } elseif ($k -eq 'sweep-100-harm-follows') { 'amount=-40,harm=on' } else { 'f=700-5000,amount=-40' }
    $fit = if ($k -eq 'sweep-100-harm-follows') { @('--isolate-finder', 'off', '--isolate-fit', '150:166') } else { @() }
    $null = Run $exe (@('--load', $song) + $a + @('--isolate', $spec) + $fit + @('--isolate-sweep', $sw, '--render-wav', $wet, '--render-float'))
    $j = Join-Path $Out "click-$k.json"
    & $py (Join-Path $PSScriptRoot 'click_check.py') $dry $wet --json $j | Out-Null
    $c = Get-Content $j | ConvertFrom-Json
    $ok = $c.clicks -eq 0
    Write-Output ("   {0,-17} {1}  edge clicks {2}, HF bursts {3}, worst edge ratio {4:N2} (1.0 = threshold)" -f $k, $(if ($ok) { 'CLEAN' } else { 'CLICKS' }), $c.edge_clicks, $c.hf_bursts, $c.edge_worst_ratio)
    if (-not $ok) { $fails += "click-$k" }
    if ($k -eq 'sweep-100') {
        & $py (Join-Path $PSScriptRoot 'click_check.py') $dry $wet --inject --json (Join-Path $Out "click-$k-injected.json") | Out-Null
        $ci = Get-Content (Join-Path $Out "click-$k-injected.json") | ConvertFrom-Json
        $det = ($ci.edge_clicks -ge 3) -or ($ci.hf_bursts -ge 3)
        Write-Output ("   detector check: 3 injected -30 dBFS clicks -> edge {0}, HF {1}: {2}" -f $ci.edge_clicks, $ci.hf_bursts, $(if ($det) { 'DETECTED' } else { 'MISSED' }))
        if (-not $det) { $fails += 'click-detector' }
    }
    $clicks += [pscustomobject]@{ case = $k; edge_clicks = $c.edge_clicks; hf_bursts = $c.hf_bursts; worst_edge_ratio = $c.edge_worst_ratio; clean = $ok }
    if ($k -ne 'sweep-100') { Remove-Item $dry, $wet -ErrorAction SilentlyContinue }
}
# ---- 3c. round 7: live map drags during playback (render-ahead thread paced like a device)
Write-Output '== 3c. live map drags: input to the audio thread under 50 ms, click-free'
$dragDry = Join-Path $Out 'drag-dry.wav'
$null = Run $exe @('--load', $song, '--seek', '150', '--render-seconds', '9', '--render-wav', $dragDry, '--render-float')
$drags = @()
foreach ($k in @('region', 'stereo', 'removed', 'spot')) {   # iteration 5: Hear removed toggling, the spot listening
    $wav = Join-Path $Out "drag-$k.wav"
    $r = Run $exe @('--load', $song, '--loop', '150:166', '--isolate-drag-test', $k, '--isolate-drag-wav', $wav, '--exit-after', '0.1')
    $line = ($r.log -split "`n" | Select-String 'isolate-drag-test: .*RESULT' | Select-Object -First 1) -as [string]
    $j = Join-Path $Out "drag-$k.json"
    & $py (Join-Path $PSScriptRoot 'drag_check.py') $dragDry $wav --json $j | Out-Null
    $c = Get-Content $j | ConvertFrom-Json
    $m = [regex]::Match($line, 'mean ([\d.]+) ms, p95 ([\d.]+) ms, max ([\d.]+) ms')
    $ok = ($r.code -eq 0) -and ($c.clicks -eq 0)
    Write-Output ("   {0,-7} {1}  {2}; clicks: edge {3}, HF {4}" -f $k, $(if ($ok) { 'PASS' } else { 'FAIL' }), $line.Trim(), $c.edge_clicks, $c.hf_bursts)
    if (-not $ok) { $fails += "drag-$k" }
    $drags += [pscustomobject]@{ kind = $k; exit = $r.code; mean_ms = $m.Groups[1].Value; p95_ms = $m.Groups[2].Value; max_ms = $m.Groups[3].Value; edge_clicks = $c.edge_clicks; hf_bursts = $c.hf_bursts; clean = ($c.clicks -eq 0); log = $line.Trim() }
    Remove-Item $wav -ErrorAction SilentlyContinue
}
Remove-Item $dragDry -ErrorAction SilentlyContinue
# round 10: the box dragged in the stem state while the stem switch goes off and on (every 15th step), on an excerpt with stems
$dragDry = Join-Path $Out 'drag-stem-dry.wav'
$null = Run $exe @('--load', $StemExcerpt, '--stems-wait', '--seek', '0', '--render-seconds', '9', '--render-wav', $dragDry, '--render-float')
foreach ($k in @('stem')) {
    $wav = Join-Path $Out "drag-$k.wav"
    $r = Run $exe @('--load', $StemExcerpt, '--stems-wait', '--loop', '0:25', '--isolate-drag-test', $k, '--isolate-drag-wav', $wav, '--exit-after', '0.1')
    $line = ($r.log -split "`n" | Select-String 'isolate-drag-test: .*RESULT' | Select-Object -First 1) -as [string]
    $j = Join-Path $Out "drag-$k.json"
    & $py (Join-Path $PSScriptRoot 'drag_check.py') $dragDry $wav --json $j | Out-Null
    $c = Get-Content $j | ConvertFrom-Json
    $m = [regex]::Match($line, 'mean ([\d.]+) ms, p95 ([\d.]+) ms, max ([\d.]+) ms')
    $ok = ($r.code -eq 0) -and ($c.clicks -eq 0)
    Write-Output ("   {0,-7} {1}  {2}; clicks: edge {3}, HF {4}" -f $k, $(if ($ok) { 'PASS' } else { 'FAIL' }), "$line".Trim(), $c.edge_clicks, $c.hf_bursts)
    if (-not $ok) { $fails += "drag-$k" }
    $drags += [pscustomobject]@{ kind = $k; exit = $r.code; mean_ms = $m.Groups[1].Value; p95_ms = $m.Groups[2].Value; max_ms = $m.Groups[3].Value; edge_clicks = $c.edge_clicks; hf_bursts = $c.hf_bursts; clean = ($c.clicks -eq 0); log = "$line".Trim() }
    Remove-Item $wav -ErrorAction SilentlyContinue
}
Remove-Item $dragDry -ErrorAction SilentlyContinue
$drags | ConvertTo-Json | Out-File (Join-Path $Out 'drag-latency.json') -Encoding utf8
$clicks | ConvertTo-Json | Out-File (Join-Path $Out 'clicks.json') -Encoding utf8

# ---- 4. real-time benchmark with Isolate on
if (-not $SkipBench) {
    Write-Output '== 4. --rt-bench with Isolate on'
    $bench = [ordered]@{
        'lead-50'             = @('--seek', '140', '--speed', '0.5', '--isolate-preset', 'lead')
        'box-125-loop'        = @('--loop', '150:166', '--speed', '1.25', '--isolate', 'f=400-2500,amount=-60,pan=0.2..1')
        'guitar-stem-75'      = @('--seek', '140', '--speed', '0.75', '--stems-wait', '--isolate', 'f=300-4000,amount=-30,stem=on')
        'live-ui-changes'     = @('--loop', '150:166', '--speed', '0.75', '--isolate', 'f=700-5000,pan=-1..0.5', '--rt-bench-live')
        'fuller-fit-running'  = @('--loop', '2:20', '--speed', '0.75', '--isolate', 'fuller=on', '--isolate-fit', 'auto', '--isolate-fit-background')
        'harm-listen-ahead'   = @('--loop', '2:20', '--speed', '1', '--isolate', 'harm=on,notes=E3+A3+E4', '--isolate-prefetch', 'on')
        # Keep harmonics following the guitar (the no-model fit's share per cell, read every hop)
        'harm-follows-guitar' = @('--loop', '2:20', '--speed', '0.75', '--isolate', 'harm=on', '--isolate-finder', 'off', '--isolate-fit', 'auto')
        # round 7: the solo map building on all cores while playing; Hear what's removed; a narrow region
        'map-building'        = @('--loop', '2:20', '--speed', '0.75', '--isolate', 'f=400-2500', '--isolate-map-background')
        'region-removed'      = @('--loop', '150:166', '--speed', '1', '--isolate', 'f=1000-2600,pan=-0.6..0.1,removed=on')
        'narrow-region-125'   = @('--loop', '150:166', '--speed', '1.25', '--isolate-region=1500-2000@0.2..0.5', '--isolate-map-background')
        # round 10: the guitar from its stem (the stem's share per bin), the whole guitar, and a box with a stereo window by the
        # stem's own position (three more FFTs per hop), with the stem map building
        'stem-mask-75'        = @('--loop', '0:25', '--speed', '0.75', '--stems-wait', '--isolate', 'f=20-20000,amount=-40,stem=mask')
        'stem-mask-box-125'   = @('--loop', '0:25', '--speed', '1.25', '--stems-wait', '--isolate', 'f=200-3000,amount=-40,pan=-0.5..0.3,stem=mask', '--isolate-map-background')
    # round 10 iteration 2: a narrowed box with the null steering (the window leaves out the hard left: the box from the right channel)
    'stem-mask-steer-100' = @('--loop', '0:25', '--stems-wait', '--isolate', 'f=200-5000,amount=-40,pan=-0.88..1,stem=mask', '--isolate-map-background')
        # round 10 iteration 3: a box with a NAMED null (Params::nullPan), as spot 1 sets it for a guitar panned to -0.66
        'stem-mask-null-100' = @('--loop', '0:25', '--stems-wait', '--isolate', 'f=250-5000,amount=-40,pan=-0.54..1,stem=mask', '--isolate-null=-0.66', '--isolate-map-background')
    }
    $excerpt = 'C:\dev\deps\riffrider\media\stemseval\guitar\Surplus Stems - Harkee\mixture.wav'
    $rows = @()
    foreach ($k in $bench.Keys) {
        $file = if ($k -eq 'fuller-fit-running' -or $k -eq 'harm-listen-ahead' -or $k -eq 'harm-follows-guitar' -or $k -eq 'map-building') { $excerpt } elseif ($k -like 'stem-mask*') { $StemExcerpt } elseif ($k -eq 'guitar-stem-75') { $StemSong } else { $song }
        $r = Run $exe (@('--load', $file) + $bench[$k] + @('--rt-bench', '--rt-bench-runs', '3', '--rt-bench-seconds', '20', '--exit-after', '0.1'))
        $r.log | Out-File (Join-Path $Out "rtbench-$k.txt") -Encoding utf8
        $res = ($r.log -split "`n" | Select-String 'rt-bench: (RESULT|render thread)' | ForEach-Object { "$_".Trim() }) -join ' | '
        Write-Output ("   {0,-16} exit {1}  {2}" -f $k, $r.code, $res)
        if ($r.code -ne 0) { $fails += "rtbench-$k" }
        $rows += [pscustomobject]@{ case = $k; exit = $r.code; summary = $res }
    }
    $rows | ConvertTo-Json | Out-File (Join-Path $Out 'rtbench.json') -Encoding utf8
}

Remove-Cache
if ($fails.Count) { Write-Output ("FAILED: " + ($fails -join ', ')); exit 1 }
Write-Output "ALL PASS (results in $Out)"
