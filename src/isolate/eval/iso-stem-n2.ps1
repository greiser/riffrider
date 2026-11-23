# Round 10 ("iso-stem") N2: the separation control with REAL mouse input (dev-only).
#   .\src\isolate\eval\iso-stem-n2.ps1 -Exe build\riffrider.exe -Song <2-3 minute song> -Out <dir> [-Loop 60:85]
# 1. With the model available (RIFFRIDER_DEPS = C:\dev\deps\riffrider: the local checkpoint, never a download; a private
#    RIFFRIDER_CACHE that has no stems for the song): the app starts with the song, a loop and the Isolate panel open
#    (no stems: box 1 from the mix and the card's one line with "Separate stems"). The window is brought to the front
#    (an Alt key press, then SetForegroundWindow) and the control is clicked with SendInput at the rect the app's live
#    report gives (--isolate-live-report). Then the report is polled: the separation runs into the private cache, and
#    when it is done Isolate must show the guided stem state by itself (stemState, the guidance, the whole guitar on),
#    with the same loop, without a reload. Timed from the click. Screenshots: before, during, after (screen copies of
#    the window).
# 2. With an EMPTY models folder (RIFFRIDER_DEPS = an empty folder with models\): the same click must show the app's
#    existing way to get the model (the Stems tab with its Separate stems and the download size), and start nothing.
# Every run: private settings file, --exit-after; the window is closed with WM_CLOSE at the end.
param([Parameter(Mandatory = $true)][string]$Exe, [Parameter(Mandatory = $true)][string]$Song, [Parameter(Mandatory = $true)][string]$Out,
      [string]$Loop = '60:85', [string]$Cache = '', [int]$TimeoutSec = 1800, [switch]$NoModelOnly)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $Out | Out-Null
$exe = (Resolve-Path $Exe).Path
Add-Type -AssemblyName System.Drawing
Add-Type @"
using System;
using System.Runtime.InteropServices;
public static class N2 {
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
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr h, System.Text.StringBuilder s, int n);
    public static string ClassAt(int x, int y) { var s = new System.Text.StringBuilder(256); GetClassName(RootAt(x, y), s, 256); return s.ToString(); }
    public static IntPtr RootAt(int x, int y) { POINT p; p.X = x; p.Y = y; return GetAncestor(WindowFromPoint(p), 2); }
    [StructLayout(LayoutKind.Sequential)] public struct MOUSEINPUT { public int dx, dy; public uint data, flags, time; public IntPtr extra; }
    [StructLayout(LayoutKind.Sequential)] public struct INPUT { public uint type; public MOUSEINPUT mi; }   // 40 bytes on x64 (MOUSEINPUT is the largest member of the union)
    [DllImport("user32.dll", SetLastError = true)] public static extern uint SendInput(uint n, INPUT[] inputs, int size);
    public static uint Click() {
        INPUT[] a = new INPUT[2];
        a[0].type = 0; a[0].mi.flags = 0x0002;   // left down
        a[1].type = 0; a[1].mi.flags = 0x0004;   // left up
        return SendInput(2, a, Marshal.SizeOf(typeof(INPUT)));
    }
}
"@
[N2]::SetProcessDPIAware() | Out-Null

function Read-Live([string]$path) {
    for ($i = 0; $i -lt 5; $i++) {
        try { if (Test-Path $path) { return Get-Content $path -Raw | ConvertFrom-Json } } catch { Start-Sleep -Milliseconds 50 }
    }
    return $null
}
function Shot([object]$live, [string]$png) {
    $w = $live.window
    $bmp = New-Object System.Drawing.Bitmap ([int]$w[2]), ([int]$w[3])
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen([int]$w[0], [int]$w[1], 0, 0, $bmp.Size)
    $g.Dispose()
    $bmp.Save($png, [System.Drawing.Imaging.ImageFormat]::Png)
    $bmp.Dispose()
}
function Start-App([string]$deps, [string]$cache, [string]$tag) {
    $live = Join-Path $Out "$tag-live.json"
    $ini = Join-Path $Out "$tag-settings.ini"
    $log = Join-Path $Out "$tag.log"
    foreach ($f in @($live, $ini, $log)) { if (Test-Path $f) { Remove-Item $f } }
    $psi = New-Object System.Diagnostics.ProcessStartInfo
    $psi.FileName = $exe
    $args = @('--load', $Song, '--loop', $Loop, '--isolate-panel', 'open', '--window-frame', '1600x900', '--isolate-live-report', $live,
              '--settings', $ini, '--log', $log, '--exit-after', [string]$TimeoutSec)
    $psi.Arguments = ($args | ForEach-Object { if ("$_" -match '[\s"]') { '"' + $_ + '"' } else { "$_" } }) -join ' '
    $psi.UseShellExecute = $false
    $psi.EnvironmentVariables['RIFFRIDER_DEPS'] = $deps
    $psi.EnvironmentVariables['RIFFRIDER_CACHE'] = $cache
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
function Click-Control([hashtable]$app, [object]$l, [string]$Before = '') {
    $r = $l.sepButton
    $x = [int]($r[0] + $r[2] / 2); $y = [int]($r[1] + $r[3] / 2)
    $app.p.Refresh()
    $h = $app.p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { throw "the app has no main window handle" }
    $fg = $false
    for ($try = 0; $try -lt 15 -and -not $fg; $try++) {   # (iteration 2: more tries; a busy machine can take seconds)
        [N2]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero)      # Alt down / up: lets this process bring the window to the front
        [N2]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)
        [N2]::ShowWindow($h, 9) | Out-Null
        [N2]::BringWindowToTop($h) | Out-Null
        [N2]::SetForegroundWindow($h) | Out-Null
        Start-Sleep -Milliseconds 400
        $fg = ([N2]::GetForegroundWindow() -eq $h) -and ([N2]::RootAt($x, $y) -eq $h)
    }
    # never click anything but the app: the window must be in front and own the pixel under the control
    if (-not $fg) { throw ("the app window is not in front at the control ({0}, {1}): no click sent (in front: {2}; at the point: {3})" -f $x, $y, ([N2]::GetForegroundWindow() -eq $h), [N2]::ClassAt($x, $y)) }
    if ($Before) { Shot $l $Before }   # the screen as the player sees it, the app in front, before the click
    [N2]::SetCursorPos($x, $y) | Out-Null
    Start-Sleep -Milliseconds 150
    if ([N2]::RootAt($x, $y) -ne $h) { throw "the pointer is not over the app window: no click sent" }
    $sent = [N2]::Click()
    if ($sent -ne 2) { throw "SendInput sent $sent of 2 events" }
    $at = Get-Date
    Start-Sleep -Milliseconds 300
    Shot $l (Join-Path $Out ("click-{0}-{1}.png" -f $x, $y))   # what the screen showed right after the click (the app in front)
    return @{ x = $x; y = $y; foreground = $fg; sent = $sent; at = $at }
}
function Close-App([hashtable]$app) {
    if (-not $app.p.HasExited) {
        [N2]::PostMessage($app.p.MainWindowHandle, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null   # WM_CLOSE
        if (-not $app.p.WaitForExit(20000)) { $app.p.Kill() }   # our own scripted instance only
    }
    if (Test-Path $app.ini) { Remove-Item $app.ini }
}

$result = [ordered]@{ song = $Song; loop = $Loop }
if ($NoModelOnly -and (Test-Path (Join-Path $Out 'n2-model.json'))) {   # iteration 2: part 2 again on its own, part 1 from its file
    $prev = Get-Content (Join-Path $Out 'n2-model.json') -Raw | ConvertFrom-Json
    foreach ($p in $prev.PSObject.Properties) { $result[$p.Name] = $p.Value }
}
# ---- 1. the model available
if (-not $NoModelOnly) {
$cache = if ($Cache) { $Cache } else { Join-Path $Out 'cache' }
New-Item -ItemType Directory -Force $cache | Out-Null
$app = Start-App 'C:\dev\deps\riffrider' $cache 'model'
try {
    $l0 = Wait-Live $app { param($l) $l.sepButton -ne $null -and $l.sepAction -eq 'start' -and $l.mapDone } 120
    Start-Sleep -Milliseconds 500
    $l0 = Read-Live $app.live
    $click = Click-Control $app $l0 (Join-Path $Out 'n2-1-before.png')
    $l1 = Wait-Live $app { param($l) $l.separating } 30
    $result.clickToSeparatingSec = ((Get-Date) - $click.at).TotalSeconds
    Wait-Live $app { param($l) $l.progress -ge 0.3 } $TimeoutSec | Out-Null
    $mid = Read-Live $app.live
    Shot $mid (Join-Path $Out 'n2-2-separating.png')
    $l2 = Wait-Live $app { param($l) $l.stemState -and $l.guiding -and $l.guideBoxOn -and $l.mapSource -eq 'guitar stem parts' -and $l.mapDone } $TimeoutSec
    $result.clickToGuidedStemSec = ((Get-Date) - $click.at).TotalSeconds
    Start-Sleep -Milliseconds 700
    $l3 = Read-Live $app.live
    Shot $l3 (Join-Path $Out 'n2-3-switched.png')
    $result.click = @{ x = $click.x; y = $click.y; foreground = $click.foreground; sendInput = $click.sent; label = $l0.sepLabel; rect = $l0.sepButton }
    $result.before = @{ loop = $l0.loop; stemState = $l0.stemState; region = $l0.region; cardLines = $l0.cardLines }
    $result.after = @{ loop = $l3.loop; stemState = $l3.stemState; guiding = $l3.guiding; guideBoxOn = $l3.guideBoxOn; switched = $l3.switched; on = $l3.on;
                       region = $l3.region; stemMask = $l3.stemMask; mapSource = $l3.mapSource; spots = $l3.spots; cardLines = $l3.cardLines; track = $l3.track }
    $result.sameLoop = ($l0.loop.a -eq $l3.loop.a) -and ($l0.loop.b -eq $l3.loop.b) -and ($l0.loop.on -eq $l3.loop.on)
    $result.noReload = (Select-String -Path $app.log -Pattern 'loaded .* frames, decode' | Measure-Object).Count -eq 1
    $result.modelPass = $l3.stemState -and $l3.guiding -and $l3.guideBoxOn -and $l3.switched -and $result.sameLoop -and $result.noReload
} finally { Close-App $app }
$result | ConvertTo-Json -Depth 6 | Out-File -Encoding utf8 (Join-Path $Out 'n2-model.json')   # iteration 2: kept if part 2 stops
}

# ---- 2. an empty models folder: the app's existing way to get the model, nothing downloaded
$empty = Join-Path $Out 'emptydeps'
New-Item -ItemType Directory -Force (Join-Path $empty 'models') | Out-Null
$cache2 = Join-Path $Out 'cache-empty'
New-Item -ItemType Directory -Force $cache2 | Out-Null
$app = Start-App $empty $cache2 'nomodel'
try {
    $m0 = Wait-Live $app { param($l) $l.sepButton -ne $null -and $l.sepAction -eq 'getModel' -and $l.mapDone } 120
    Start-Sleep -Milliseconds 500
    $m0 = Read-Live $app.live
    $click2 = Click-Control $app $m0 (Join-Path $Out 'n2-4-nomodel-before.png')
    $m1 = Wait-Live $app { param($l) -not $l.panelShown } 20
    Start-Sleep -Milliseconds 800
    $m1 = Read-Live $app.live
    Shot $m1 (Join-Path $Out 'n2-5-nomodel-stems-tab.png')
    $logText = Get-Content $app.log -Raw
    $result.noModel = @{ label = $m0.sepLabel; action = $m0.sepAction; panelHidden = -not $m1.panelShown; stemsPhase = $m1.stemsPhase;
                         separating = $m1.separating; downloadStarted = ($logText -match 'stems: downloading') ; click = @{ x = $click2.x; y = $click2.y; foreground = $click2.foreground } }
    $result.noModelPass = (-not $m1.panelShown) -and (-not $m1.separating) -and -not ($logText -match 'stems: downloading')
} finally { Close-App $app }
$result | ConvertTo-Json -Depth 6 | Out-File -Encoding utf8 (Join-Path $Out 'n2.json')
$result | ConvertTo-Json -Depth 6
