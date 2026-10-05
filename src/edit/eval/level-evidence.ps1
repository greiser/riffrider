# Level control evidence (edit piece, dev-only): Practice screenshots at 1600x900 and 1280x720 with no selection,
# with an edit selection (+4.5 dB live preview) and while the Amplify dialog previews -6 dB, plus 2x crops of the
# status strip under the waveform; the Audition bar images (level HUD knob, Amplify, waveform editor bottom bar,
# Selection/View panel) on the other side; the in-app self-test log. Logos / product names are painted over.
#   powershell -File src\edit\eval\level-evidence.ps1 [-Iteration 2] [-Ours A] [-Out C:\dev\git\riffmaster-judge]
# Writes <Out>\r5\level\i<Iteration>. Uses a private RIFFRIDER_CACHE (junctions to the shared stems/models).
param(
    [int]$Iteration = 1,
    [ValidateSet('A', 'B')][string]$Ours = 'B',
    [string]$Out = 'C:\dev\git\riffmaster-judge',
    [string]$Song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$exe = Join-Path $root 'build\riffrider.exe'
$shared = & (Join-Path $root 'tools\shared-cache.ps1')
$py = 'C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe'
$barEdit = 'C:\dev\deps\riffmaster\bar\audition-edit'
$bar = 'C:\dev\deps\riffmaster\bar\audition'
$dir = Join-Path $Out "r5\level\i$Iteration"
if (Test-Path $dir) { Get-ChildItem $dir -File | Remove-Item -Force }
New-Item -ItemType Directory -Force $dir | Out-Null
$theirs = if ($Ours -eq 'A') { 'B' } else { 'A' }

# private cache: stems / models are junctions to the shared folders (never deleted here)
$cache = Join-Path $env:TEMP 'rm_level_evidence_cache'
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') {
    $j = Join-Path $cache $d
    if (-not (Test-Path $j)) { New-Item -ItemType Junction -Path $j -Target (Join-Path $shared $d) | Out-Null }
}
$loops = Join-Path $cache 'loops'
if (Test-Path $loops) { Get-ChildItem $loops -File | Remove-Item -Force }
$env:RIFFRIDER_CACHE = $cache
$env:RM_EXE = $exe
$env:RM_TIMEOUT = '180'

$tool = Join-Path $PSScriptRoot 'level_evidence.py'
function Shot([string]$name, [string]$size, [string[]]$appArgs) {
    $png = Join-Path $dir "${Ours}_$name.png"
    $log = & (Join-Path $root 'tools\run-headless.ps1') --load $Song --window $size --no-audio --stems-wait @appArgs --screenshot $png --screenshot-delay 1200
    if ($LASTEXITCODE -ne 0) { $log | Write-Output; throw "shot $name failed ($LASTEXITCODE)" }
    & $py $tool mask $png
    & $py $tool strip $png (Join-Path $dir "${Ours}_${name}_strip_2x.png")
    Write-Output "shot $name"
}

foreach ($size in '1600x900', '1280x720') {
    Shot "${size}_1_no_selection" $size @()
    Shot "${size}_2_selection" $size @('--zoom', '10:50', '--edit', 'select 20 35')
    Shot "${size}_3_selection_level_plus4.5_preview" $size @('--zoom', '10:50', '--edit', 'select 20 35', '--edit-show', 'level:4.5')
    Shot "${size}_4_amplify_dialog_minus6_preview" $size @('--zoom', '10:50', '--edit', 'select 20 35', '--edit-show', 'amplify:-6')
    # Amplify dialog with Link off (different left / right gains): the control shows both, inside its field
    Shot "${size}_6_amplify_unlinked_L-12.5_R+10.5_preview" $size @('--zoom', '10:50', '--edit', 'select 20 35', '--edit-show', 'amplify:-12.5/10.5')
    # fullest strip: Split view, pointer over the spectrum (cursor sample #, note readout, Spectrum range)
    Shot "${size}_5_split_pointer_on_spectrum_note_readout" $size @('--zoom', '10:50', '--wave-view', 'split', '--wave-hover', '27.3@440', '--edit', 'select 20 35')
}

# the other side: Audition (bar) images
$map = [ordered]@{
    '1_level_hud_knob_on_waveform'       = Join-Path $barEdit 'helpx-cc-stereo-wave-hud-knob-fade-squares-transport.png'
    '2_level_hud_dragged_on_selection'   = Join-Path $barEdit 'helpx-cs-hud-volume-change.png'
    '3_level_hud_typed_value'            = Join-Path $barEdit 'nerdyprof-hud-knob-typed-minus5db.png'
    '4_amplify_dialog'                   = Join-Path $barEdit 'helpx-amplify-dialog-gain-link.png'
    '5_amplify_left_right'               = Join-Path $barEdit 'uwmadison-amplify-left-right-gain.png'
    '6_waveform_editor_full_ui'          = Join-Path $bar 'helpx-waveform-editor-full-ui-zoomed-2.8-3.5s.png'
    '7_editor_bottom_bar_zoom_buttons'   = Join-Path $bar 'nerdyprof-zoom-buttons-row.png'
    '8_selection_view_panel'             = Join-Path $bar 'nerdyprof-selection-view-panel-start-end-duration.png'
}
foreach ($k in $map.Keys) {
    $src = $map[$k]
    $dst = Join-Path $dir ("${theirs}_$k" + [IO.Path]::GetExtension($src))
    Copy-Item $src $dst
    & $py $tool bar $dst
}

# the in-app self-test (placement at both sizes, labels, knob drag / typed value with the gain checked on the samples,
# undo, mirroring the Amplify dialog, clip warning) + the keystroke test
$st = (& (Join-Path $root 'tools\run-headless.ps1') --load $Song --no-audio --edit-selftest --edit-keytest --exit-after 0.1) -split "`r?`n"
$st | Where-Object { $_ -match 'edit-selftest' } | Out-File -Encoding utf8 (Join-Path $dir "${Ours}_selftest.txt")

$readme = @"
LEVEL CONTROL: changing the level of part of a song (or the whole song) while practicing, in the style of a
professional audio editor's level knob. Blind comparison, iteration $Iteration. Question: is the level control
easy to find, clearly labeled and out of the way of the waveform (it must never cover it), and does it agree
with the Amplify dialog while that dialog previews?

Side ${theirs} (images only)
  ${theirs}_1  Level knob floating over the waveform (+0 dB)
  ${theirs}_2  The knob dragged over a selection (live level change)
  ${theirs}_3  A value typed into the knob (-5)
  ${theirs}_4/5  Amplify dialog (gain, link sliders), left/right gain version
  ${theirs}_6  The whole waveform editor (knob over the waveform, bottom bar with time and zoom buttons, Selection/View panel)
  ${theirs}_7  The bottom bar's zoom buttons
  ${theirs}_8  Selection/View panel

Side ${Ours} (screenshots of the build; full-length rock song, 3:52; hot master peaking at 0 dBFS)
  ${Ours}_<size>_1  Practice screen, no selection: the Level control (knob + "+0.0 dB" field, "whole song") sits in
                  the strip under the waveform next to the Selection/View table; nothing is drawn over the waveform
  ${Ours}_<size>_2  An edit selection (0:20-0:35): the control says "selection"
  ${Ours}_<size>_3  The same selection previewed at +4.5 dB with the Level control: the selection is drawn
                  louder, the control reads +4.5 dB, still says "selection", and adds "over 0 dBFS" under the value
                  (amber: peaks would go over full scale)
  ${Ours}_<size>_4  The Amplify dialog previewing -6 dB on the same selection: the Level control shows -6.0 dB too
  ${Ours}_<size>_6  The Amplify dialog with Link off, left -12.5 dB / right +10.5 dB: the control shows "-12.5/+10.5 dB"
                  inside its field (smaller type when both values are shown); on the knob the long needle / outer arc
                  is left, the short needle / inner arc right
  ${Ours}_<size>_5  Split view, pointer over the spectrum at 0:27.3 / 440 Hz: the strip's fullest content (zoom with samples/px,
                  cursor time + sample number + note and Hz, Amplitude, Spectrum range, "Zoom to" button with its text). In the
                  1280x720 window the strip grows one row and these readouts get that row to themselves; nothing is dropped
  *_strip_2x       the strip under the waveform, cropped and enlarged 2x
  Sizes: 1600x900 and 1280x720 windows.
  ${Ours}_selftest.txt  in-app checks: the control lies in the strip under the waveform at 1280x720 and 1600x900 with and
        without a selection, its labels fit, no window covers the waveform, every readout token and the "Zoom to" label
        are drawn whole beside it (Split view, pointer on the spectrum); a knob drag (+6 dB) and a typed value
        (-6 dB, whole song) applied with the gain checked on every sample, one undo step each, undo bit-identical;
        the control shows the Amplify dialog's -6 dB preview and returns to +0.0 after Cancel; clip warning (scope label kept);
        unlinked left / right previews (-12.5/+10.5, -40/+40, +40/-40, and the real dialog with Link off) fit the value field.
"@
$readme | Out-File -Encoding utf8 (Join-Path $dir 'README.txt')
Write-Output "evidence -> $dir (ours = side $Ours)"
