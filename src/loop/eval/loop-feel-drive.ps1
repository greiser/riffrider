# Round 9 loop-feel: drive the app with REAL mouse and keyboard input (SetCursorPos + mouse_event, keybd_event)
# through tasks T1-T6 and the hit-zone sweep; screenshot every step (whole window) and record the app's live
# state (--loop-live-report) after each step. Dev-only; never ships.
#
#   .\src\loop\eval\loop-feel-drive.ps1 -Exe build\riffrider.exe -Song <mp3> -Size 1600x900 -Out <dir> [-Prefix B]
#
# User data: the app runs with a private settings file (--settings) and a private cache (RIFFRIDER_CACHE) under
# -Out, always with --exit-after. The window is put topmost while driven (other windows can not take the input).
param(
    [Parameter(Mandatory)] [string]$Exe,
    [Parameter(Mandatory)] [string]$Song,
    [string]$Size = "1600x900",
    [Parameter(Mandatory)] [string]$Out,
    [string]$Prefix = "B",
    [switch]$Reference,          # the 5999bbf build: no chip / live report; L is the loop step
    [string]$Tasks = "T1,T2,T3,T4,X2,TT,T5,T6,P,H"
)
$ErrorActionPreference = "Stop"
New-Item -ItemType Directory -Force $Out | Out-Null
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Text;
public static class U {
  [DllImport("user32.dll")] public static extern bool SetCursorPos(int x, int y);
  [DllImport("user32.dll")] public static extern void mouse_event(uint f, int dx, int dy, uint d, UIntPtr e);
  [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint f, UIntPtr e);
  [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int cx, int cy, uint f);
  [DllImport("dwmapi.dll")] public static extern int DwmGetWindowAttribute(IntPtr h, int a, out RECT r, int s);
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
  [StructLayout(LayoutKind.Sequential)] public struct CURSORINFO { public int cbSize; public int flags; public IntPtr hCursor; public POINT pt; }
  [DllImport("user32.dll")] public static extern bool GetCursorInfo(ref CURSORINFO ci);
  [DllImport("user32.dll")] public static extern IntPtr LoadCursor(IntPtr inst, int id);
  [DllImport("user32.dll")] public static extern IntPtr GetCursor();
  [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr h, IntPtr pid);
  [DllImport("kernel32.dll")] public static extern uint GetCurrentThreadId();
  [DllImport("user32.dll")] public static extern bool AttachThreadInput(uint a, uint b, bool attach);
  // The system cursor; when it is hidden (no mouse attached / remote session: flags 0, hCursor 0) the cursor the
  // app's UI thread has set, read with AttachThreadInput + GetCursor.
  public static IntPtr Cursor(IntPtr hwnd) {
    var c = new CURSORINFO(); c.cbSize = Marshal.SizeOf(c); GetCursorInfo(ref c);
    if (c.hCursor != IntPtr.Zero || hwnd == IntPtr.Zero) return c.hCursor;
    uint me = GetCurrentThreadId(), app = GetWindowThreadProcessId(hwnd, IntPtr.Zero);
    AttachThreadInput(me, app, true); IntPtr h = GetCursor(); AttachThreadInput(me, app, false); return h;
  }
}
'@
$cursorNames = @{}
foreach ($p in @(@(32512,"arrow"),@(32513,"ibeam"),@(32644,"resize"),@(32646,"move"),@(32649,"hand"),@(32645,"resize-vertical"))) {
    $cursorNames[[int64][U]::LoadCursor([IntPtr]::Zero, $p[0])] = $p[1]
}
function CursorNow { $h = [int64][U]::Cursor($script:hwnd); if ($cursorNames.ContainsKey($h)) { $cursorNames[$h] } else { "other" } }

$live = Join-Path $Out "live.json"
$log = Join-Path $Out "app.log"
$settings = Join-Path $Out "settings.ini"
$env:RIFFRIDER_CACHE = Join-Path $Out "cache"
Remove-Item $live, $settings -ErrorAction SilentlyContinue
$appArgs = @("--settings", $settings, "--load", $Song, "--window-frame", $Size, "--exit-after", "600", "--audio", "--log", $log)
if (-not $Reference) { $appArgs += @("--loop-live-report", $live) } else { $appArgs = $appArgs | Where-Object { $_ -ne "--audio" } }
$proc = Start-Process -FilePath $Exe -ArgumentList $appArgs -PassThru
$steps = [System.Collections.ArrayList]::new()

# The live report carries wallMs (when the app wrote it); State waits for one written after the last input, so a step
# never reads the state from before its own action on a loaded machine (up to 4 s, then the newest there is).
$script:lastInput = 0
function NowMs { [DateTimeOffset]::UtcNow.ToUnixTimeMilliseconds() }
function Touch { $script:lastInput = NowMs }
function State {
    if ($Reference) { return $null }
    $t0 = NowMs; $s = $null
    while ($true) {
        try { $s = Get-Content $live -Raw -Encoding UTF8 | ConvertFrom-Json } catch { $s = $null }
        if ($s -and (-not $s.wallMs -or [int64]$s.wallMs -ge $script:lastInput + 30)) { return $s }
        if ((NowMs) - $t0 -gt 4000) { return $s }
        Start-Sleep -Milliseconds 40
    }
}
function Front {
    [U]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [U]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)   # Alt, so the foreground lock lets go
    [U]::SetForegroundWindow($script:hwnd) | Out-Null
    [U]::SetWindowPos($script:hwnd, [IntPtr](-1), 0, 0, 0, 0, 0x0003) | Out-Null                     # topmost, no move / size
    Start-Sleep -Milliseconds 120
}
function Shot([string]$name) {
    $r = New-Object U+RECT
    [U]::DwmGetWindowAttribute($script:hwnd, 9, [ref]$r, 16) | Out-Null
    $bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.L, $r.T, 0, 0, $bmp.Size)
    $g.Dispose()
    $file = Join-Path $Out "$Prefix-$name.png"
    $bmp.Save($file, [System.Drawing.Imaging.ImageFormat]::Png); $bmp.Dispose()
    $file
}
function MoveTo([int]$x, [int]$y) { [U]::SetCursorPos($x, $y) | Out-Null; [U]::mouse_event(0x0001, 0, 0, 0, [UIntPtr]::Zero); Touch; Start-Sleep -Milliseconds 40 }
function Down { [U]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero); Touch; Start-Sleep -Milliseconds 40 }
function Up { [U]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero); Touch; Start-Sleep -Milliseconds 60 }
function Click([int]$x, [int]$y) { MoveTo $x $y; Down; Up }
function Key([byte]$vk, [switch]$Ctrl) {
    if ($Ctrl) { [U]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero) }
    [U]::keybd_event($vk, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 30; [U]::keybd_event($vk, 0, 2, [UIntPtr]::Zero)
    if ($Ctrl) { [U]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero) }
    Touch
    Start-Sleep -Milliseconds 150
}
# drag with the button held (absolute moves in small steps so the app sees a drag); -Hold leaves the button down
function Drag([int]$x0, [int]$y0, [int]$x1, [int]$y1, [int]$n = 12, [switch]$Hold, [switch]$Ctrl) {
    MoveTo $x0 $y0
    if ($Ctrl) { [U]::keybd_event(0x11, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60 }   # Ctrl held through the drag
    Down
    for ($k = 1; $k -le $n; ++$k) { MoveTo ([int]($x0 + ($x1 - $x0) * $k / $n)) ([int]($y0 + ($y1 - $y0) * $k / $n)) }
    if (-not $Hold) { Up }
    if ($Ctrl) { [U]::keybd_event(0x11, 0, 2, [UIntPtr]::Zero); Start-Sleep -Milliseconds 60 }
}
function Step([string]$task, [string]$kind, [string]$what) {
    $s = State
    $f = Shot ("{0}-{1}" -f $task, ($script:shotNo[$task] = 1 + [int]$script:shotNo[$task]))
    $o = [ordered]@{ task = $task; n = $script:shotNo[$task]; action = $kind; what = $what; shot = (Split-Path $f -Leaf); cursorOs = (CursorNow) }
    if ($s) {
        $o.loop = $s.loop; $o.selection = $s.selection; $o.playing = $s.playing; $o.playhead = $s.playhead
        $o.chipShown = $s.waveform.chipShown; $o.toast = $s.toast; $o.cursorApp = $s.pointer.cursor; $o.tip = $s.pointer.tip
        $o.trackFrames = $s.trackFrames; $o.turnOnWould = $s.turnOnWould; $o.transportTip = $s.loopButtons.transportTip
    }
    [void]$steps.Add([pscustomobject]$o)
}
$script:shotNo = @{}

# wait for the window and the analysis
for ($i = 0; $i -lt 200 -and $proc.MainWindowHandle -eq 0; ++$i) { Start-Sleep -Milliseconds 100; $proc.Refresh() }
$script:hwnd = $proc.MainWindowHandle
if (-not $Reference) { for ($i = 0; $i -lt 300; ++$i) { $s = State; if ($s -and $s.analysisReady -and $s.waveform.lanes.w -gt 0) { break }; Start-Sleep -Milliseconds 100 } }
else { Start-Sleep -Seconds 6 }
Start-Sleep -Milliseconds 800
Front
$s = State
$sr = 44100
function XAt([double]$sec) { $w = (State).waveform; [int][math]::Round($w.lanes.screenX + ($sec * $sr - $w.viewStart) / $w.framesPerPixel) }
function XFrame([double]$f) { $w = (State).waveform; [int][math]::Round($w.lanes.screenX + ($f - $w.viewStart) / $w.framesPerPixel) }
$w = $s.waveform
$laneY = [int]($w.lanes.screenY + $w.lanes.h * 0.55)
$rulerY = [int]($w.ruler.screenY + $w.ruler.h / 2)
function Park { MoveTo ([int]($w.lanes.screenX / 2)) ([int]($w.lanes.screenY + $w.lanes.h * 0.8)); Start-Sleep -Milliseconds 100 }
$result = [ordered]@{ size = $Size; song = $Song; tasks = [ordered]@{} }

$T = $Tasks.Split(",")
if ($T -contains "T1") {
    Park
    Step "T1" "none" "fresh load"
    Drag (XAt 30) $laneY (XAt 36) $laneY
    Step "T1" "drag" "dragged 0:30-0:36 on the waveform"
    $s = State
    $chip = $s.waveform.chip
    MoveTo ($chip.screenX + [int]($chip.w / 2)) ($chip.screenY + [int]($chip.h / 2))
    Start-Sleep -Milliseconds 700
    Step "T1" "hover" "pointer on the Loop this chip (tool tip)"
    Down; Up
    Start-Sleep -Milliseconds 400
    MoveTo ($chip.screenX + [int]($chip.w / 2)) ($w.lanes.screenY + $w.lanes.h - 30)
    Step "T1" "click" "clicked Loop this: loop on, playing"
    $t0 = Get-Date
    while (((Get-Date) - $t0).TotalSeconds -lt 30) { $s = State; if ($s.loop.passes -ge 3) { break }; Start-Sleep -Milliseconds 200 }
    Park
    Step "T1" "none" "after 3 passes"
    $s = State
    $result.tasks.T1 = [ordered]@{ steps = 2; actions = "drag, click Loop this"; loopA = $s.loop.a; loopB = $s.loop.b; selA = $s.selection.a; selB = $s.selection.b;
        loopEqualsHighlight = ($s.loop.a -eq $s.selection.a -and $s.loop.b -eq $s.selection.b); on = $s.loop.on; playing = $s.playing; passes = $s.loop.passes;
        playheadInside = ($s.playhead -ge $s.loop.a -and $s.playhead -le $s.loop.b) }
}
if ($T -contains "T2") {
    $before = (State).loop
    Drag (XAt 60) $laneY (XAt 64) $laneY -Hold
    Start-Sleep -Milliseconds 300
    Step "T2" "drag (held)" "dragging 1:00-1:04 while the loop plays, button still down"
    $held = State
    Up
    Start-Sleep -Milliseconds 300
    Step "T2" "release" "released: the loop follows"
    Park
    Start-Sleep -Seconds 5
    Step "T2" "none" "5 s later"
    $s = State
    $result.tasks.T2 = [ordered]@{ steps = 1; actions = "drag"; loopBefore = $before; loopWhileHeld = $held.loop; dragPreviewSetsLoop = $held.drag.setsLoop;
        loopA = $s.loop.a; loopB = $s.loop.b; selA = $s.selection.a; selB = $s.selection.b;
        loopEqualsHighlight = ($s.loop.a -eq $s.selection.a -and $s.loop.b -eq $s.selection.b); playing = $s.playing;
        playheadInside = ($s.playhead -ge $s.loop.a -and $s.playhead -le $s.loop.b); toastShown = $(if ($s) { "" } else { "" }) }
}
if ($T -contains "T3") {
    $s = State; $a0 = $s.loop.a; $b0 = $s.loop.b
    $xb = XFrame $b0
    MoveTo ($xb + 3) $laneY; Start-Sleep -Milliseconds 700
    Step "T3" "hover" "pointer 3 px right of the loop end"
    $xTarget = XFrame ($b0 + $sr)
    Drag ($xb + 3) $laneY ($xTarget + 3) $laneY
    Step "T3" "drag" "dragged the loop end about 1 s right"
    $s = State; $a1 = $s.loop.a; $b1 = $s.loop.b
    $bar = [double]$s.beatFrames * [int]$s.beatsPerBar
    $mid = [int](((XFrame $a1) + (XFrame $b1)) / 2)
    MoveTo $mid $rulerY; Start-Sleep -Milliseconds 700
    Step "T3" "hover" "pointer on the loop in the time ruler"
    $dx = (XFrame ($a1 + $bar)) - (XFrame $a1)
    Drag $mid $rulerY ($mid + $dx) $rulerY
    Step "T3" "drag" "dragged the whole loop about one bar right on the ruler"
    $s = State
    $result.tasks.T3 = [ordered]@{ steps = 2; actions = "drag end edge, drag loop on ruler"; before = @($a0, $b0); afterWiden = @($a1, $b1);
        widenedSeconds = ($b1 - $b0) / $sr; startKept = ($a1 -eq $a0); after = @($s.loop.a, $s.loop.b); movedSeconds = ($s.loop.a - $a1) / $sr;
        barSeconds = $bar / $sr; lengthKept = (($s.loop.b - $s.loop.a) -eq ($b1 - $a1)); highlightFollows = $s.selection.isLoop; playing = $s.playing;
        playheadInside = ($s.playhead -ge $s.loop.a -and $s.playhead -le $s.loop.b) }
}
if ($T -contains "T4") {
    $s0 = State
    Park
    Key 0x4C
    Step "T4" "key L" "loop off"
    $off = State
    Start-Sleep -Seconds 2
    Key 0x4C
    Step "T4" "key L" "loop on again"
    $s = State
    $result.tasks.T4 = [ordered]@{ steps = 2; actions = "L, L"; offOn = $off.loop.on; offDrawn = $off.loop.drawn; offPlaying = $off.playing;
        backOn = $s.loop.on; same = ($s.loop.a -eq $s0.loop.a -and $s.loop.b -eq $s0.loop.b); playing = $s.playing;
        playheadInside = ($s.playhead -ge $s.loop.a -and $s.playhead -le $s.loop.b) }
}
if ($T -contains "X2") {
    # Round 9 loop-feel i3: with the loop on (and playing), Ctrl+drag a separate highlight 1:30-1:35 (an edit selection),
    # then L off and L on: the loop must come back unchanged and the highlight must stay. Steps are part of T4's images.
    $s0 = State
    if (-not $s0.playing) { Key 0x20; Start-Sleep -Milliseconds 300; $s0 = State }
    Drag (XAt 90) $laneY (XAt 95) $laneY -Ctrl
    Start-Sleep -Milliseconds 300
    Park
    Step "T4" "Ctrl+drag" "Ctrl+dragged 1:30-1:35 while the loop plays: highlight only, the loop stays"
    $hl = State
    Key 0x4C; Start-Sleep -Milliseconds 300
    Step "T4" "key L" "loop off with the separate highlight shown"
    $off = State
    Start-Sleep -Seconds 1
    Key 0x4C; Start-Sleep -Milliseconds 300
    Step "T4" "key L" "loop on again: the same loop, the highlight kept"
    $on = State
    $result.tasks.X2 = [ordered]@{ steps = 3; actions = "Ctrl+drag, L, L"; loopBefore = @($s0.loop.a, $s0.loop.b, $s0.loop.on);
        loopAfterCtrlDrag = @($hl.loop.a, $hl.loop.b, $hl.loop.on); selAfterCtrlDrag = @($hl.selection.a, $hl.selection.b); ctrlDragToast = $hl.toast;
        offLoop = @($off.loop.a, $off.loop.b, $off.loop.on, $off.loop.drawn); offSel = @($off.selection.has, $off.selection.a, $off.selection.b); offPlaying = $off.playing;
        onLoop = @($on.loop.a, $on.loop.b, $on.loop.on); onSel = @($on.selection.has, $on.selection.a, $on.selection.b); lastTurnOn = $on.lastTurnOn;
        oldLoopBack = ($on.loop.a -eq $s0.loop.a -and $on.loop.b -eq $s0.loop.b -and $on.loop.on);
        highlightKept = ($on.selection.a -eq $hl.selection.a -and $on.selection.b -eq $hl.selection.b); toast = $on.toast;
        playheadInside = ($on.playhead -ge $on.loop.a -and $on.playhead -le $on.loop.b); playing = $on.playing }
}
if ($T -contains "TT") {
    # Round 9 loop-feel i4: the tool tips the user sees say what turning the loop on does NOW. Loop on and playing at
    # 1:00-1:04, Ctrl+drag a highlight 1:30-1:35, then rest the pointer on the transport Loop button (tool tip shown),
    # click it off, read its tip again, click it on; then on the Loop this chip with the loop off, L; then a click on it.
    function Has($s, $txt) { return ([string]$s).Contains($txt) }
    Key 0x1B; Start-Sleep -Milliseconds 200
    Drag (XAt 60) $laneY (XAt 64) $laneY
    Start-Sleep -Milliseconds 250
    if (-not (State).loop.on) { Key 0x4C; Start-Sleep -Milliseconds 200 }
    if (-not (State).playing) { Key 0x20; Start-Sleep -Milliseconds 300 }
    $s0 = State
    Drag (XAt 90) $laneY (XAt 95) $laneY -Ctrl
    Start-Sleep -Milliseconds 300
    $hl = State
    $tb = $hl.loopButtons.transport
    $bx = $tb.screenX + [int]($tb.w / 2); $by = $tb.screenY + [int]($tb.h / 2)
    MoveTo $bx $by; Start-Sleep -Milliseconds 1500
    Step "TT" "hover" "loop on and playing, Ctrl+drag highlight 1:30-1:35; pointer on the transport Loop button (tool tip)"
    $tip1 = (State).loopButtons.transportTip
    Down; Up; Start-Sleep -Milliseconds 400
    MoveTo ($bx + 1) $by; Start-Sleep -Milliseconds 1500
    Step "TT" "click" "clicked Loop: off; the tool tip again (pointer still on the button)"
    $off = State; $tip2 = $off.loopButtons.transportTip
    Down; Up; Start-Sleep -Milliseconds 500
    MoveTo ($bx - 1) $by; Start-Sleep -Milliseconds 1500
    Step "TT" "click" "clicked Loop: on again"
    $on = State
    Key 0x4C; Start-Sleep -Milliseconds 300
    $s = State; $chip = $s.waveform.chip
    MoveTo ($chip.screenX + [int]($chip.w / 2)) ($chip.screenY + [int]($chip.h / 2)); Start-Sleep -Milliseconds 1500
    Step "TT" "hover" "L: loop off; pointer on the Loop this chip (tool tip)"
    $chipState = State
    Key 0x4C; Start-Sleep -Milliseconds 400
    Step "TT" "key L" "L with the pointer on the chip: loop on"
    $onChipL = State
    Key 0x4C; Start-Sleep -Milliseconds 300
    MoveTo ($chip.screenX + [int]($chip.w / 2)) ($laneY + 60); Start-Sleep -Milliseconds 1500
    Step "TT" "hover" "L: loop off; pointer on the lanes (their tool tip)"
    $laneState = State
    Key 0x4C; Start-Sleep -Milliseconds 300
    $s = State; $chip = $s.waveform.chip
    Click ($chip.screenX + [int]($chip.w / 2)) ($chip.screenY + [int]($chip.h / 2)); Start-Sleep -Milliseconds 400
    Park
    Step "TT" "click" "clicked Loop this: the highlight is the loop"
    $fin = State
    $old = "{0}" -f $s0.loop.a
    $result.tasks.TT = [ordered]@{
        loopBefore = @($s0.loop.a, $s0.loop.b); highlight = @($hl.selection.a, $hl.selection.b); loopKeptByCtrlDrag = ($hl.loop.a -eq $s0.loop.a -and $hl.loop.b -eq $s0.loop.b);
        tipOn = $tip1; tipOnSaysTurnOff = (Has $tip1 "Click (or L): turn the loop");
        tipOff = $tip2; offWould = $off.turnOnWould; tipOffSaysBringBack = (Has $tip2 "bring back the loop"); tipOffDoesNotPromiseHighlight = -not (Has $tip2 "loop exactly your highlight");
        afterClickOn = @($on.loop.a, $on.loop.b, $on.loop.on); lastTurnOn = $on.lastTurnOn; clickOnMatchesTip = ($on.loop.a -eq $off.turnOnWould.a -and $on.loop.b -eq $off.turnOnWould.b -and $on.loop.on);
        highlightKept = ($on.selection.a -eq $hl.selection.a -and $on.selection.b -eq $hl.selection.b);
        chipTip = $chipState.pointer.tip; chipTipSaysBringsBack = (Has $chipState.pointer.tip "brings back the loop"); chipTipNoFalseL = -not (Has $chipState.pointer.tip "also loops it");
        afterLOnChip = @($onChipL.loop.a, $onChipL.loop.b, $onChipL.loop.on); lOnChipMatchesTip = ($onChipL.loop.a -eq $chipState.turnOnWould.a -and $onChipL.loop.b -eq $chipState.turnOnWould.b);
        laneTip = $laneState.pointer.tip; laneTipSaysBringsBack = (Has $laneState.pointer.tip "Now L brings back the loop");
        afterChipClick = @($fin.loop.a, $fin.loop.b, $fin.loop.on); chipClickLoopsHighlight = ($fin.loop.a -eq $hl.selection.a -and $fin.loop.b -eq $hl.selection.b -and $fin.loop.on) }
}
if ($T -contains "T5") {
    Key 0x1B
    Step "T5" "key Esc" "loop cleared"
    $s = State
    $result.tasks.T5 = [ordered]@{ steps = 1; actions = "Esc"; hasRegion = $s.loop.hasRegion; highlight = $s.selection.has; playing = $s.playing }
    Key 0x20   # Space: stop playback before editing
}
if ($T -contains "T6") {
    $s0 = State
    Drag (XAt 10) $laneY (XAt 12) $laneY
    Step "T6" "drag" "highlighted 0:10-0:12 (no loop)"
    $sel = State
    Key 0x58 -Ctrl
    Start-Sleep -Milliseconds 500
    Park
    Step "T6" "Ctrl+X" "cut"
    $cut = State
    Key 0x5A -Ctrl
    Start-Sleep -Milliseconds 500
    Step "T6" "Ctrl+Z" "undo"
    $s = State
    $result.tasks.T6 = [ordered]@{ steps = 3; actions = "drag, Ctrl+X, Ctrl+Z"; link = $s.link; loopAfterDrag = $sel.loop.hasRegion; selA = $sel.selection.a; selB = $sel.selection.b;
        framesBefore = $s0.trackFrames; framesAfterCut = $cut.trackFrames; cutFrames = $s0.trackFrames - $cut.trackFrames;
        selectionFrames = $sel.selection.b - $sel.selection.a; framesAfterUndo = $s.trackFrames }
}
if ($T -contains "P") {
    # Precise edge drags with Snap on (the default): grab 3 px outside an edge, drag d px, record how far the edge
    # moved against how far the pointer moved. Stopped with the playhead on the loop start (a drag that becomes
    # the loop while stopped puts it there), then while playing.
    $prec = @()
    foreach ($mode in "stopped", "playing") {
        foreach ($edge in "start", "end") {
            foreach ($d in 3, 6, 9, 12, -6) {
                $s = State
                if ($s.playing) { Key 0x20; Start-Sleep -Milliseconds 200 }
                Key 0x1B; Start-Sleep -Milliseconds 200   # Esc: no loop, so the drag below can not grab an old edge
                Drag (XAt 60) $laneY (XAt 64) $laneY
                Start-Sleep -Milliseconds 250
                $s = State
                if (-not $s.loop.on) { Key 0x4C; Start-Sleep -Milliseconds 200; $s = State }
                if ($mode -eq "playing" -and -not $s.playing) { Key 0x20; Start-Sleep -Milliseconds 300; $s = State }
                $a0 = $s.loop.a; $b0 = $s.loop.b; $ph0 = $s.playhead
                $fpp = $s.waveform.framesPerPixel
                $x0 = if ($edge -eq "start") { (XFrame $a0) - 3 } else { (XFrame $b0) + 3 }
                MoveTo $x0 $laneY; Start-Sleep -Milliseconds 150
                $cur = (State).pointer.cursor; $curOs = CursorNow
                Drag $x0 $laneY ($x0 + $d) $laneY 6
                Start-Sleep -Milliseconds 150
                $s = State
                $moved = if ($edge -eq "start") { $s.loop.a - $a0 } else { $s.loop.b - $b0 }
                $pointer = [math]::Round($d * $fpp)
                $prec += [pscustomobject]@{ mode = $mode; edge = $edge; dPx = $d; cursorApp = $cur; cursorOs = $curOs; playheadOnStart = ($ph0 -eq $a0);
                    pointerSec = [math]::Round($pointer / $sr, 3); edgeMovedSec = [math]::Round($moved / $sr, 3);
                    errPx = [math]::Round(($moved - $pointer) / $fpp, 2);
                    otherEdgeKept = $(if ($edge -eq "start") { $s.loop.b -eq $b0 } else { $s.loop.a -eq $a0 }) }
            }
        }
    }
    if ((State).playing) { Key 0x20 }
    $prec | Export-Csv (Join-Path $Out "$Prefix-precision.csv") -NoTypeInformation
    $result.precision = $prec
}
if ($T -contains "H") {
    # hit zones: put a loop on at 1:00-1:04, sweep the pointer across each edge on the lanes and the ruler,
    # and record what the app and the OS cursor say at every pixel
    Key 0x1B; Start-Sleep -Milliseconds 200
    Drag (XAt 60) $laneY (XAt 64) $laneY
    Start-Sleep -Milliseconds 300
    if (-not (State).loop.on) { Key 0x4C }
    Start-Sleep -Milliseconds 300
    $s = State
    $xa = XFrame $s.loop.a; $xb = XFrame $s.loop.b
    $sweep = @()
    $ln = $s.lane; $barY = [int]($ln.screenY + 18 + ($ln.h - 18) / 2)
    foreach ($row in @(@("lanes", $laneY), @("ruler", $rulerY), @("bar", $barY))) {
        for ($x = $xa - 30; $x -le $xb + 30; ++$x) {
            MoveTo $x $row[1]; Start-Sleep -Milliseconds 30
            $sweep += [pscustomobject]@{ row = $row[0]; dx = $x - $xa; dxB = $x - $xb; os = (CursorNow); app = (State).pointer.cursor }
        }
    }
    MoveTo ($xb + 4) $laneY; Start-Sleep -Milliseconds 600
    Step "H" "hover" "4 px right of the loop end (resize cursor)"
    MoveTo ([int](($xa + $xb) / 2)) $rulerY; Start-Sleep -Milliseconds 600
    Step "H" "hover" "middle of the loop on the ruler (move cursor)"
    function Zone($rows, $kinds) { $z = $rows | Where-Object { $kinds -contains $_.os }; if ($z) { @(($z | Measure-Object dx -Minimum).Minimum, ($z | Measure-Object dx -Maximum).Maximum) } else { $null } }
    $lan = $sweep | Where-Object row -eq "lanes"; $rul = $sweep | Where-Object row -eq "ruler"; $bar = $sweep | Where-Object row -eq "bar"
    $result.hit = [ordered]@{ loopPx = $xb - $xa; edgeOutsidePx = $s.waveform.hit.edgeOutsidePx; edgeInsidePx = $s.waveform.hit.edgeInsidePx;
        lanesResizeAtDx = (Zone $lan @("resize")); rulerResizeAtDx = (Zone $rul @("resize")); rulerMoveAtDx = (Zone $rul @("move"));
        barResizeAtDx = (Zone $bar @("resize")); barMoveAtDx = (Zone $bar @("move"));
        lanesResizePx = @($lan | Where-Object { $_.os -eq "resize" }).Count; lanesMovePx = @($lan | Where-Object { $_.os -eq "move" }).Count;
        rulerResizePx = @($rul | Where-Object { $_.os -eq "resize" }).Count; rulerMovePx = @($rul | Where-Object { $_.os -eq "move" }).Count;
        barResizePx = @($bar | Where-Object { $_.os -eq "resize" }).Count; barMovePx = @($bar | Where-Object { $_.os -eq "move" }).Count;
        rulerH = $s.waveform.ruler.h; barRulerH = $s.lane.h - 18;
        osAgreesWithApp = (($sweep | Where-Object { $_.os -ne $_.app }).Count) }
    $sweep | Export-Csv (Join-Path $Out "$Prefix-hit-sweep.csv") -NoTypeInformation
}
[U]::SetWindowPos($script:hwnd, [IntPtr](-2), 0, 0, 0, 0, 0x0003) | Out-Null
$result.steps = $steps
$result | ConvertTo-Json -Depth 6 | Out-File -Encoding utf8 (Join-Path $Out "$Prefix-result.json")
if (-not $proc.HasExited) { $proc.CloseMainWindow() | Out-Null; if (-not $proc.WaitForExit(4000)) { $proc.Kill() } }
Get-Content (Join-Path $Out "$Prefix-result.json") -Raw
