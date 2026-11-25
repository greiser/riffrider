# Round 11 ("iso-trim") S6: drags that START on the full-width box's top edge, bottom edge, the L row and the R row of the
# map in the stem state, with REAL mouse input (dev-only).
#   .\src\isolate\eval\iso-trim-s6.ps1 -Exe <riffrider.exe> -Cache <private cache with the app's stems of the excerpts> -Out <dir>
# For each guitar eval excerpt (C:\dev\deps\riffrider\media\stemseval\guitar) the app starts with the excerpt, the whole
# excerpt as the loop and the Isolate panel open (the stems cached: the whole guitar from its stem), --isolate-live-report
# giving the map's plot on the screen (mapPlot) and the region. For each drag in $Drags the window is brought to the front
# (an Alt key press, then SetForegroundWindow), the pointer is put on the start point with SetCursorPos and the left button
# pressed and released with SendInput (moves in 12 steps between), and the region the app reports after it is read; each
# drag gets a fresh app (an Alt key press, needed to bring the window to the front, takes the keyboard focus to the menu, so
# Backspace is not used here; Step back is checked by trim_eval.py and the self-test). Each region is then scored with the
# TRUE stems through the app's own mask (a second run: --isolate-stem mask --isolate-region <region> --isolate-apply) by
# trim_s6_score.py. Every run: private settings file, a log, --exit-after; the window is closed with WM_CLOSE.
param([Parameter(Mandatory = $true)][string]$Exe, [Parameter(Mandatory = $true)][string]$Cache, [Parameter(Mandatory = $true)][string]$Out,
      [string]$Only = '')
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$exe = (Resolve-Path $Exe).Path
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class S6 {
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
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, System.Text.StringBuilder s, int n);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
    public static uint PidAt(int x, int y) { POINT p; p.X = x; p.Y = y; uint pid; GetWindowThreadProcessId(WindowFromPoint(p), out pid); return pid; }
    public static string ClassAt(int x, int y) { var s = new System.Text.StringBuilder(256); POINT p; p.X = x; p.Y = y; GetClassName(WindowFromPoint(p), s, 256); return s.ToString(); }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint data, flags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public MOUSEINPUT mi; }
    [DllImport("user32.dll", SetLastError = true)] public static extern uint SendInput(uint n, INPUT[] inputs, int size);
    public static uint Button(bool down) {
        INPUT[] a = new INPUT[1];
        a[0].type = 0; a[0].mi.flags = down ? 0x0002u : 0x0004u;
        return SendInput(1, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
"@
[S6]::SetProcessDPIAware() | Out-Null
$set = 'C:\dev\deps\riffrider\media\stemseval\guitar'
# (name, from [hz, pan], to [hz, pan]); pan -1 = the map's top edge (the L row's top), +1 the bottom edge; the L row's middle -0.96
$Drags = @(
    @('top edge straight down to the R row', 1000, -1.0, 1000, 0.98),
    @('top edge down a quarter', 1000, -1.0, 1000, -0.5),
    @('top edge to the bottom right (full height)', 200, -1.0, 4000, 1.0),
    @('top edge to the middle', 200, -1.0, 3000, 0.0),
    @('bottom edge straight up to the L row', 1000, 1.0, 1000, -0.98),
    @('bottom edge to the top right (full height)', 200, 1.0, 4000, -1.0),
    @('L row straight down', 1000, -0.96, 1000, 0.96),
    @('L row to the R row, across', 250, -0.96, 4000, 0.96),
    @('R row straight up', 1000, 0.96, 1000, -0.96),
    @('R row to the L row, across', 250, 0.96, 4000, -0.96),
    # round 11 iteration 2: the round 11 verifier's diagonal drags (34 of 179 of these kinds failed in iteration 1)
    @('top edge diagonal to -0.3', 150, -1.0, 5000, -0.3),
    @('top edge diagonal to +0.2', 400, -1.0, 2500, 0.2),
    @('bottom edge diagonal to +0.3', 150, 1.0, 5000, 0.3),
    @('bottom edge to the middle', 200, 1.0, 3000, 0.0),
    @('L row diagonal to the middle', 200, -0.96, 3000, 0.0),
    @('R row diagonal to the middle', 200, 0.96, 3000, 0.0),
    @('top edge straight down to the middle', 1500, -1.0, 1500, 0.0),
    @('top edge to 1 kHz at -0.2', 800, -1.0, 1000, -0.2)
)
function Read-Live([string]$path) {
    for ($i = 0; $i -lt 5; $i++) {
        try { if (Test-Path $path) { return Get-Content $path -Raw | ConvertFrom-Json } } catch { Start-Sleep -Milliseconds 50 }
    }
    return $null
}
function Start-App([string]$song, [string]$tag) {
    $live = Join-Path $Out "$tag-live.json"; $ini = Join-Path $Out "$tag-settings.ini"; $log = Join-Path $Out "$tag.log"
    foreach ($f in @($live, $ini, $log)) { if (Test-Path $f) { Remove-Item $f } }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $args = @('--load', $song, '--loop', '0:25', '--isolate-panel', 'open', '--window-frame', '1600x900', '--isolate-live-report', $live,
              '--settings', $ini, '--log', $log, '--exit-after', '600')
    $psi.Arguments = ($args | ForEach-Object { if ("$_" -match '[\s"]') { '"' + $_ + '"' } else { "$_" } }) -join ' '
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['RIFFRIDER_DEPS'] = 'C:\dev\deps\riffrider'
    $psi.EnvironmentVariables['RIFFRIDER_CACHE'] = $Cache
    return @{ p = [Diagnostics.Process]::Start($psi); live = $live; ini = $ini; log = $log }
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
function Close-App([hashtable]$app) {
    if (-not $app.p.HasExited) {
        [S6]::PostMessage($app.p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        if (-not $app.p.WaitForExit(20000)) { $app.p.Kill() }   # our own scripted instance only
    }
    foreach ($f in @($app.ini, $app.live)) { if (Test-Path $f) { Remove-Item $f } }
}
function Front([hashtable]$app, [int]$x, [int]$y) {
    $app.p.Refresh()
    $h = $app.p.MainWindowHandle
    for ($try = 0; $try -lt 40; $try++) {
        [S6]::SetCursorPos(8, 8) | Out-Null   # the pointer off the map: no tool tip or hover popup over the start point
        [S6]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [S6]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
        [S6]::ShowWindow($h, 9) | Out-Null; [S6]::BringWindowToTop($h) | Out-Null; [S6]::SetForegroundWindow($h) | Out-Null
        Start-Sleep -Milliseconds 300
        # the app in front and the pixel under the start point the app's own (its main window, or a window of the same
        # process such as a hint popup over the map)
        if (([S6]::GetForegroundWindow() -eq $h) -and (([S6]::RootAt($x, $y) -eq $h) -or ([S6]::PidAt($x, $y) -eq [uint32]$app.p.Id))) { return $h }
    }
    throw ("the app window is not in front at ({0}, {1}): no input sent (in front: {2}; at the point: {3})" -f $x, $y, ([S6]::GetForegroundWindow() -eq $h), [S6]::ClassAt($x, $y))
}
function XOf($plot, [double]$hz) { return $plot[0] + [math]::Log([math]::Min([math]::Max($hz, 20.0), 25803.0) / 40.0) / [math]::Log(12901.59 / 40.0) * $plot[2] }
function YOf($plot, [double]$pan) { return $plot[1] + ($pan + 1.0) / 2.0 * $plot[3] }
function Drag([hashtable]$app, $plot, $d) {
    $x0 = [int][math]::Round((XOf $plot $d[1])); $y0 = [int][math]::Round((YOf $plot $d[2]))
    $x1 = [int][math]::Round((XOf $plot $d[3])); $y1 = [int][math]::Round((YOf $plot $d[4]))
    if ($d[2] -ge 1.0) { $y0 = $plot[1] + $plot[3] - 1 }   # the bottom edge's last pixel row
    if ($d[4] -ge 1.0) { $y1 = $plot[1] + $plot[3] - 1 }
    $h = Front $app $x0 $y0
    [S6]::SetCursorPos($x0, $y0) | Out-Null
    Start-Sleep -Milliseconds 120
    if (([S6]::RootAt($x0, $y0) -ne $h) -and ([S6]::PidAt($x0, $y0) -ne [uint32]$app.p.Id)) { throw "the pointer is not over the app window" }
    if ([S6]::Button($true) -ne 1) { throw "SendInput failed" }
    Start-Sleep -Milliseconds 60
    for ($k = 1; $k -le 12; $k++) {
        [S6]::SetCursorPos([int]($x0 + ($x1 - $x0) * $k / 12), [int]($y0 + ($y1 - $y0) * $k / 12)) | Out-Null
        Start-Sleep -Milliseconds 25
    }
    Start-Sleep -Milliseconds 60
    [S6]::Button($false) | Out-Null
    return @($x0, $y0, $x1, $y1)
}
$rows = @()
foreach ($dir in Get-ChildItem $set -Directory | Sort-Object Name) {
    if ($Only -and $dir.Name -notlike "*$Only*") { continue }
    $song = Join-Path $dir.FullName 'mixture.wav'
    foreach ($d in $Drags) {
        # a fresh app per drag (the whole guitar from its stem, as on opening Isolate)
        $app = Start-App $song 's6'
        try {
            $l = Wait-Live $app { param($l) $l.stemState -and $l.mapDone -and $l.mapPlot -ne $null -and $l.region[0] -le 20.5 -and $l.region[1] -ge 19999 -and $l.region[2] -le -1 -and $l.region[3] -ge 1 } 90
            Start-Sleep -Milliseconds 800
            $l = Read-Live $app.live
            $px = Drag $app $l.mapPlot $d
            Start-Sleep -Milliseconds 1300   # the live report is rewritten every 200 ms
            $a = Read-Live $app.live
            $rows += [ordered]@{ track = $dir.Name; drag = $d[0]; from = @($d[1], $d[2]); to = @($d[3], $d[4]); px = $px; region = $a.region; stemState = $a.stemState; on = $a.on }
            "{0,-34} {1,-44} -> {2:N0}-{3:N0} Hz, stereo {4:N2}..{5:N2}" -f $dir.Name.Substring(0, [math]::Min(34, $dir.Name.Length)), $d[0], $a.region[0], $a.region[1], $a.region[2], $a.region[3]
        } finally { Close-App $app }
        Start-Sleep -Milliseconds 500
    }
}
$rows | ConvertTo-Json -Depth 5 | Out-File -Encoding utf8 (Join-Path $Out 's6-drags.json')
