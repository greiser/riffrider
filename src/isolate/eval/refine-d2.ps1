# Round 12 ("iso-refine") D2: the separation's progress, time left and Cancel with REAL mouse input (dev-only).
#   .\src\isolate\eval\refine-d2.ps1 -Exe build\riffrider.exe -Song <song> -Out <dir> -Tag <name> [-Loop 60:85] [-ModelCache <cache with the prepared model>]
#   [-Mode separate|cancel|nomodel]
# separate: the app starts with the song, a loop, playback ON (--play: the original mix plays and loops while the stems are
#   made) and the Isolate panel open, no stems in a private cache that holds only the prepared model (copied from
#   -ModelCache, never a download). The window is brought to the front (an Alt key press, then SetForegroundWindow) and
#   "Separate stems" is clicked with SendInput at the rect the live report gives (--isolate-live-report). Every 2 s the
#   control's text as painted (progressShown), the progress, the app's own time left (etaSec), playback and the loop are
#   logged; a screen copy of the control at about 30 % for the contrast. When Isolate switches to the stem state by itself
#   the actual time left of every logged moment is known: at 25 / 50 / 75 % the shown time left is compared with it.
# cancel: the same start; at about 10 % (or 45 s) "Cancel" is clicked with SendInput; then the card must offer "Separate
#   stems" again (the no-stem state) and the private cache may hold no stems of the song (no variant dir, no .tmp-*).
# nomodel: RIFFRIDER_DEPS = an empty folder with models\: the click must show the Stems tab and start nothing.
# Every run: private settings file, --exit-after; the window is closed with WM_CLOSE at the end.
param([Parameter(Mandatory = $true)][string]$Exe, [Parameter(Mandatory = $true)][string]$Song, [Parameter(Mandatory = $true)][string]$Out,
      [Parameter(Mandatory = $true)][string]$Tag, [string]$Loop = '60:85', [string]$ModelCache = '', [string]$Mode = 'separate',
      [int]$TimeoutSec = 3600)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$exe = (Resolve-Path $Exe).Path
$tmpDir = Join-Path $Out 'tmp'
New-Item -ItemType Directory -Force $tmpDir | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class D2 {
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int c);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint m, IntPtr w, IntPtr l);
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern IntPtr WindowFromPoint(POINT p);
    [DllImport("user32.dll")] public static extern IntPtr GetAncestor(IntPtr h, uint flags);
    [DllImport("user32.dll")] public static extern bool BringWindowToTop(IntPtr h);
    public static IntPtr RootAt(int x, int y) { POINT p; p.X = x; p.Y = y; return GetAncestor(WindowFromPoint(p), 2); }
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    public static uint PidAt(int x, int y) { POINT p; p.X = x; p.Y = y; uint pid; GetWindowThreadProcessId(WindowFromPoint(p), out pid); return pid; }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint data, flags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public MOUSEINPUT mi; }
    [DllImport("user32.dll", SetLastError = true)] public static extern uint SendInput(uint n, INPUT[] inputs, int size);
    public static uint Click() {
        INPUT[] a = new INPUT[2];
        a[0].type = 0; a[0].mi.flags = 0x0002;
        a[1].type = 0; a[1].mi.flags = 0x0004;
        return SendInput(2, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
"@
[D2]::SetProcessDPIAware() | Out-Null

function Read-Live([string]$path) {
    for ($i = 0; $i -lt 5; $i++) {
        try { if (Test-Path $path) { return Get-Content $path -Raw | ConvertFrom-Json } } catch { Start-Sleep -Milliseconds 50 }
    }
    return $null
}
function Shot-Rect([int[]]$r, [string]$png) {
    $bmp = New-Object System.Drawing.Bitmap $r[2], $r[3]
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r[0], $r[1], 0, 0, $bmp.Size)
    $g.Dispose()
    $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}
function Start-App([string]$deps, [string]$cache) {
    $live = Join-Path $Out "$Tag-live.json"
    $ini = Join-Path $tmpDir "$Tag-settings.ini"
    $log = Join-Path $Out "$Tag.log"
    foreach ($f in @($live, $ini, $log)) { if (Test-Path $f) { Remove-Item $f } }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $args = @('--load', $Song, '--loop', $Loop, '--isolate-panel', 'open', '--window-frame', '1600x900', '--isolate-live-report', $live,
              '--play', '--settings', $ini, '--log', $log, '--exit-after', [string]$TimeoutSec)
    $psi.Arguments = ($args | ForEach-Object { if ("$_" -match '[\s"]') { '"' + $_ + '"' } else { "$_" } }) -join ' '
    $psi.UseShellExecute = $false; $psi.WorkingDirectory = $tmpDir
    $psi.EnvironmentVariables['RIFFRIDER_DEPS'] = $deps
    $psi.EnvironmentVariables['RIFFRIDER_CACHE'] = $cache
    foreach ($k in @('RIFFRIDER_MODEL_DIR', 'RIFFRIDER_SETTINGS')) { if ($psi.EnvironmentVariables.ContainsKey($k)) { $psi.EnvironmentVariables.Remove($k) } }
    $p = [Diagnostics.Process]::Start($psi)
    return @{ p = $p; live = $live; ini = $ini; log = $log }
}
function Wait-Live([hashtable]$app, [scriptblock]$cond, [int]$sec) {
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt $sec) {
        if ($app.p.HasExited) { throw "the app exited (code $($app.p.ExitCode))" }
        $l = Read-Live $app.live
        if ($l -and (& $cond $l)) { return $l }
        Start-Sleep -Milliseconds 100
    }
    throw "timed out waiting"
}
function Click-At([hashtable]$app, [object]$r) {
    $x = [int]($r[0] + $r[2] / 2); $y = [int]($r[1] + $r[3] / 2)
    $app.p.Refresh()
    $h = $app.p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { throw "the app has no main window handle" }
    $fg = $false
    for ($try = 0; $try -lt 15 -and -not $fg; $try++) {
        [D2]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)
        [D2]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
        [D2]::ShowWindow($h, 9) | Out-Null
        [D2]::BringWindowToTop($h) | Out-Null
        [D2]::SetForegroundWindow($h) | Out-Null
        Start-Sleep -Milliseconds 400
        $fg = ([D2]::GetForegroundWindow() -eq $h) -and (([D2]::RootAt($x, $y) -eq $h) -or ([D2]::PidAt($x, $y) -eq [uint32]$app.p.Id))
    }
    if (-not $fg) { throw "the app window is not in front at ($x, $y): no click sent" }
    [D2]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 150
    if (([D2]::RootAt($x, $y) -ne $h) -and ([D2]::PidAt($x, $y) -ne [uint32]$app.p.Id)) { throw "the pointer is not over the app window: no click sent" }
    $sent = [D2]::Click()
    if ($sent -ne 2) { throw "SendInput sent $sent of 2 events" }
    [D2]::SetCursorPos($x + 400, $y - 300) | Out-Null   # off the control (no hover look in the shots)
    return @{ x = $x; y = $y; at = Get-Date }
}
function Close-App([hashtable]$app) {
    if (-not $app.p.HasExited) {
        [D2]::PostMessage($app.p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # WM_CLOSE
        if (-not $app.p.WaitForExit(30000)) { $app.p.Kill() }   # our own scripted instance only
    }
    if (Test-Path $app.ini) { Remove-Item $app.ini }
}
function New-Cache([string]$name) {
    $c = Join-Path $Out $name
    if (Test-Path $c) { Remove-Item -Recurse -Force $c }
    New-Item -ItemType Directory -Force $c | Out-Null
    if ($ModelCache) { Copy-Item -Recurse (Join-Path $ModelCache 'models') (Join-Path $c 'models') }
    return $c
}
function Parse-Left([string]$t) {
    if (-not $t) { return $null }
    if ($t -match 'almost done') { return 5.0 }
    if ($t -match 'about (\d+) min (\d+) s left') { return 60.0 * [double]$matches[1] + [double]$matches[2] }
    if ($t -match 'about (\d+) min left') { return 60.0 * [double]$matches[1] }
    if ($t -match 'about (\d+) s left') { return [double]$matches[1] }
    return $null
}

$result = [ordered]@{ tag = $Tag; song = $Song; loop = $Loop; mode = $Mode; exe = $exe }
if ($Mode -eq 'nomodel') {
    $empty = Join-Path $Out 'emptydeps'
    New-Item -ItemType Directory -Force (Join-Path $empty 'models') | Out-Null
    $cache = New-Cache "cache-$Tag"
    Remove-Item -Recurse -Force (Join-Path $cache 'models') -ErrorAction SilentlyContinue
    $app = Start-App $empty $cache
    try {
        $l0 = Wait-Live $app { param($l) $l.sepButton -ne $null -and $l.mapDone -and $l.sepAction -eq 'getModel' } 120
        Start-Sleep -Milliseconds 1500
        $l0 = Read-Live $app.live
        $result.sepAction = $l0.sepAction; $result.sepLabel = $l0.sepLabel
        $c = Click-At $app $l0.sepButton
        Start-Sleep -Seconds 10
        $l1 = Read-Live $app.live
        $result.panelShownAfter = $l1.panelShown    # false: the Stems tab is shown instead of the Practice tab
        $result.separatingAfter = $l1.separating
        $result.stemsPhaseAfter = $l1.stemsPhase
        $result.modelFilesAfter = @(Get-ChildItem (Join-Path $cache 'models') -Recurse -File -ErrorAction SilentlyContinue).Count
        $result.stemsTabShown = (Select-String -Path $app.log -Pattern 'showing the Stems tab' -Quiet)
        $result.pass = (-not $l1.separating) -and ($l1.stemsPhase -ne 'separating') -and ($result.modelFilesAfter -eq 0) -and $result.stemsTabShown -and (-not $l1.panelShown)
    } finally { Close-App $app }
    $result | ConvertTo-Json -Depth 6 | Set-Content -Encoding utf8 (Join-Path $Out "$Tag.json")
    $result | ConvertTo-Json -Depth 6
    exit 0
}

$cache = New-Cache "cache-$Tag"
$app = Start-App 'C:\dev\deps\riffrider' $cache
$rows = New-Object System.Collections.Generic.List[object]
try {
    $l0 = Wait-Live $app { param($l) $l.sepButton -ne $null -and $l.sepAction -eq 'start' -and $l.mapDone -and $l.playing } 180
    Start-Sleep -Milliseconds 800
    $l0 = Read-Live $app.live
    $result.before = @{ sepLabel = $l0.sepLabel; playing = $l0.playing; loop = $l0.loop; rangeText = $l0.rangeText }
    $click = Click-At $app $l0.sepButton
    $t0 = $click.at
    $l1 = Wait-Live $app { param($l) $l.separating } 30
    $result.clickToSeparatingSec = ((Get-Date) - $t0).TotalSeconds
    $shotTaken = $false
    $canceled = $false
    while ($true) {
        if ($app.p.HasExited) { throw "the app exited" }
        $l = Read-Live $app.live
        $now = ((Get-Date) - $t0).TotalSeconds
        if ($l) {
            $rows.Add([ordered]@{ t = [math]::Round($now, 2); progress = $l.progress; shown = $l.progressShown; etaSec = $l.etaSec; separating = $l.separating;
                                  stemState = $l.stemState; switched = $l.switched; playing = $l.playing; posSec = $l.posSec; loop = $l.loop; phase = $l.stemsPhase })
            if (-not $shotTaken -and $l.progressControl -and $l.progress -ge 0.3) {
                Shot-Rect ([int[]]$l.progressControl) (Join-Path $Out "$Tag-progress-control.png")
                Shot-Rect ([int[]]$l.window) (Join-Path $Out "$Tag-window-separating.png")
                $result.progressShotText = $l.progressShown
                $shotTaken = $true
            }
            if ($Mode -eq 'cancel' -and -not $canceled -and $l.cancelButton -and ($l.progress -ge 0.1 -or $now -ge 45)) {
                Shot-Rect ([int[]]$l.window) (Join-Path $Out "$Tag-before-cancel.png")
                $cc = Click-At $app $l.cancelButton
                $result.cancelClickedAtSec = [math]::Round(((Get-Date) - $t0).TotalSeconds, 2)
                $result.cancelAtProgress = $l.progress
                $canceled = $true
                $l2 = Wait-Live $app { param($q) -not $q.separating -and $q.sepButton -ne $null } 60
                Start-Sleep -Seconds 2
                $l2 = Read-Live $app.live
                Shot-Rect ([int[]]$l2.window) (Join-Path $Out "$Tag-after-cancel.png")
                $result.afterCancel = @{ separating = $l2.separating; phase = $l2.stemsPhase; sepLabel = $l2.sepLabel; stemState = $l2.stemState; playing = $l2.playing;
                                         loop = $l2.loop; cancelToIdleSec = [math]::Round(((Get-Date) - $cc.at).TotalSeconds, 2) }
                $stemsDir = Join-Path $cache 'stems'
                $left = @()
                if (Test-Path $stemsDir) { $left = @(Get-ChildItem $stemsDir -Recurse -Force | Where-Object { $_.Name -like '.tmp*' -or $_.Name -like '*.wav' -or $_.Name -eq 'stems.json' } | ForEach-Object { $_.FullName }) }
                $result.cacheLeftovers = $left
                $result.pass = (-not $l2.separating) -and $l2.sepLabel -eq 'Separate stems' -and -not $l2.stemState -and $left.Count -eq 0 -and $l2.playing
                break
            }
            if ($l.stemState -and $l.switched) {
                $result.switchAtSec = [math]::Round($now, 2)
                $result.after = @{ stemState = $l.stemState; switched = $l.switched; loop = $l.loop; playing = $l.playing; guiding = $l.guiding; region = $l.region }
                Shot-Rect ([int[]]$l.window) (Join-Path $Out "$Tag-window-switched.png")
                break
            }
        }
        if ($now -gt $TimeoutSec) { throw "timed out" }
        Start-Sleep -Seconds 2
    }
} finally {
    Close-App $app
}
$result.rows = $rows
if ($Mode -eq 'separate' -and $result.switchAtSec) {
    $T = [double]$result.switchAtSec
    $checks = @()
    foreach ($q in @(0.25, 0.5, 0.75)) {
        $r = $rows | Where-Object { $_.progress -ge $q -and $_.separating } | Select-Object -First 1
        if (-not $r) { $checks += [ordered]@{ at = $q; found = $false }; continue }
        $shownLeft = Parse-Left $r.shown
        $actual = $T - [double]$r.t
        $err = if ($shownLeft -ne $null -and $actual -gt 0) { [math]::Abs($shownLeft - $actual) / $actual } else { $null }
        $checks += [ordered]@{ at = $q; progress = $r.progress; t = $r.t; shown = $r.shown; shownLeftSec = $shownLeft; actualLeftSec = [math]::Round($actual, 1);
                               relError = $err; within35 = ($err -ne $null -and $err -le 0.35) }
    }
    $result.checks = $checks
    $result.playedAndLoopedThroughout = -not ($rows | Where-Object { -not $_.playing -or -not $_.loop.on })
    $result.pass = -not ($checks | Where-Object { -not $_.within35 })
}
$result | ConvertTo-Json -Depth 8 | Set-Content -Encoding utf8 (Join-Path $Out "$Tag.json")
$result.Remove('rows')
$result | ConvertTo-Json -Depth 8
if (Test-Path $cache) { Remove-Item -Recurse -Force $cache }
