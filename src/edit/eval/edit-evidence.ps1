# Edit piece evidence: 1600x900 screenshots of the editing UI, the Audition bar images on the other side,
# the numeric check (edit_eval.py) and the self-test log. Ours is side A when the PROJECT round is even
# (r4 -> A), B when it is odd; the folder is named after the builder iteration (i1, i2, ...).
#   powershell -File src\edit\eval\edit-evidence.ps1 -Iteration 2 [-Round 4] [-Out C:\dev\git\riffmaster-judge\r4\edit]
# Uses a private RIFFRIDER_CACHE (junctions to the shared stems/models, so cached stems are reused and
# no stored loop from another branch shows up). App logo/name are painted over (blind comparison).
param(
    [int]$Iteration = 1,
    [int]$Round = 4,
    [string]$Out = 'C:\dev\git\riffmaster-judge\r4\edit',
    [string]$Song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$exe = Join-Path $root 'build\riffrider.exe'
$shared = & (Join-Path $root 'tools\shared-cache.ps1')
$py = 'C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe'
$bar = 'C:\dev\deps\riffmaster\bar\audition-edit'
$dir = Join-Path $Out "i$Iteration"
if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
New-Item -ItemType Directory -Force $dir | Out-Null
$ours = if ($Round % 2 -eq 0) { 'A' } else { 'B' }
$theirs = if ($ours -eq 'A') { 'B' } else { 'A' }

$cache = Join-Path $env:TEMP "rm_edit_evidence_cache"
if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }   # rmdir does not follow junctions
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') { cmd /c mklink /J "$cache\$d" (Join-Path $shared $d) | Out-Null }
$env:RIFFRIDER_CACHE = $cache
$env:RM_EXE = $exe
$env:RM_TIMEOUT = '180'

function Shot([string]$name, [string[]]$appArgs, [int]$menuTop = -1, [int]$maskTo = 150) {
    $png = Join-Path $dir "${ours}_$name.png"
    $log = & (Join-Path $root 'tools\run-headless.ps1') --load $Song @appArgs --screenshot $png
    if ($LASTEXITCODE -ne 0) { $log | Write-Output; throw "shot $name failed ($LASTEXITCODE)" }
    # paint over the logo + name left of an open menu (a menu that starts at x = 0 already covers them)
    if ($maskTo -gt 0) { & $py (Join-Path $PSScriptRoot 'mask_logo.py') $png ([Math]::Max(0, $menuTop)) $maskTo }
    Write-Output "shot $name"
}

# menu bar height at 100 % scale (20 px) -> client 880 so the image is 1600x900 with the menu bar
$mb = 20
Shot '01_selection_edit_menu_open' @('--window', "1600x$(900 - $mb)", '--screenshot-menubar', '--edit', 'cut 10 12.5; select 1:00 1:15',
    '--edit-show', 'menu', '--screenshot-delay', '1500') $mb 32
Shot '02_amplify_dialog_live_preview' @('--window', '1600x900', '--zoom', '10:50', '--edit', 'select 20 35', '--edit-show', 'amplify:4.5',
    '--screenshot-delay', '1200')
Shot '03_normalize_dialog' @('--window', '1600x900', '--zoom', '10:50', '--edit', 'select 20 35', '--edit-show', 'normalize',
    '--screenshot-delay', '900')
Shot '04_level_hud_knob_live' @('--window', '1600x900', '--zoom', '15:40', '--edit', 'select 20 35', '--edit-show', 'hud:4.5',
    '--screenshot-delay', '1200')
Shot '05_history_panel' @('--window', '1600x900', '--edit', 'cut 10 12.5; amplify -2 in 30 40; fade-in 0 3; copy 60 64; paste 1:30; normalize -1; undo',
    '--edit-show', 'history', '--screenshot-delay', '900')
Shot '06_save_as_dialog' @('--window', '1600x900', '--edit', 'cut 10 12.5; amplify -2', '--edit-show', 'save-as:flac24', '--screenshot-delay', '900')
Shot '07_export_dialog_selection' @('--window', '1600x900', '--edit', 'cut 10 12.5; select 20 35', '--edit-show', 'export:wav24',
    '--screenshot-delay', '900')
Shot '08_file_menu_save_export' @('--window', "1600x$(900 - $mb)", '--screenshot-menubar', '--edit', 'cut 10 12.5', '--edit-show', 'file-menu',
    '--screenshot-delay', '1500') $mb 0
Shot '09_after_paste_pasted_span_selected' @('--window', '1600x900', '--zoom', '40:95', '--edit', 'copy 30 40; paste 1:00', '--screenshot-delay', '700')
Shot '10_fade_in_cosine_zoomed' @('--window', '1600x900', '--zoom', '19:27', '--edit', 'fade-in 20 25 cosine', '--screenshot-delay', '700')
Shot '11_effects_menu' @('--window', "1600x$(900 - $mb)", '--screenshot-menubar', '--edit', 'select 20 35', '--edit-show', 'effects-menu',
    '--screenshot-delay', '1500') $mb 70
Shot '12_stems_out_of_date_after_edit' @('--window', '1600x900', '--stems-wait', '--edit', 'cut 10 12.5', '--tab', 'stems', '--screenshot-delay', '900')

# the other side: Audition (bar) images, renamed by topic
$map = [ordered]@{
    '01_edit_menu_undo_cut_copy_paste' = 'nerdyprof-edit-menu-undo-cut-copy-paste.png'
    '01_edit_menu_delete'              = 'nerdyprof-edit-menu-full-delete-ripple.png'
    '01_edit_menu_crop_select_all'     = 'nerdyprof-edit-menu-crop-select-all.png'
    '01_time_selection_ruler'          = 'nerdyprof-time-selection-ruler-band-1.8-4.2s.png'
    '02_amplify_dialog'                = 'helpx-amplify-dialog-gain-link.png'
    '02_amplify_left_right'            = 'uwmadison-amplify-left-right-gain.png'
    '03_normalize_dialog'              = 'helpx-normalize-dialog.png'
    '04_hud_knob_on_waveform'          = 'helpx-cc-stereo-wave-hud-knob-fade-squares-transport.png'
    '04_hud_drag_volume_change'        = 'helpx-cs-hud-volume-change.png'
    '04_hud_typed_value'               = 'nerdyprof-hud-knob-typed-minus5db.png'
    '05_history_panel'                 = 'uwmadison-history-panel-undos.png'
    '05_undo_names_the_action'         = 'nerdyprof-edit-menu-undo-paste-audio.png'
    '06_save_as_dialog'                = 'slugfilm-save-as-dialog-format-sampletype.jpg'
    '07_export_dialog'                 = 'nerdyprof-export-mixdown-dialog-format-sampletype.png'
    '07_export_format_list'            = 'nerdyprof-export-format-list.png'
    '08_file_menu_save_as'             = 'slugfilm-file-menu-save-as.jpg'
    '09_after_paste_selection'         = 'nerdyprof-after-paste-longer-file-selection.png'
    '09_selection_before_crop'         = 'nerdyprof-select-all-but-tail-before-crop.png'
    '10_fade_curves'                   = 'helpx-cs-fade-curves.png'
    '10_fade_handles'                  = 'helpx-cs-fade-and-gain-handles-on-clip.png'
    '11_effects_menu_amplify'          = 'nerdyprof-effects-amplitude-compression-amplify-menu.png'
}
foreach ($k in $map.Keys) {
    $src = Join-Path $bar $map[$k]
    Copy-Item $src (Join-Path $dir ("${theirs}_$k" + [IO.Path]::GetExtension($src)))
}

# numbers: edit_eval.py (headless edits checked sample by sample) + the in-app self-test
$evalDir = Join-Path $env:TEMP 'rm_edit_eval'
if (Test-Path $evalDir) { cmd /c rmdir /s /q "$evalDir" | Out-Null }
& $py (Join-Path $PSScriptRoot 'edit_eval.py') --exe $exe --song $Song --out $evalDir --stems | Out-File -Encoding utf8 (Join-Path $dir "${ours}_numeric_checks.txt")
Copy-Item (Join-Path $evalDir 'edit_eval.json') (Join-Path $dir "${ours}_numeric_checks.json")
foreach ($f in 'fmt_wav16.wav', 'fmt_flac24.flac', 'fmt_48k.flac', 'fmt.mp3') {
    $p = Join-Path $evalDir $f
    if (Test-Path $p) {
        $info = ffprobe -v error -show_entries stream=codec_name,sample_rate,channels,bits_per_raw_sample,sample_fmt -show_entries format=size,duration -of compact $p
        Add-Content -Encoding utf8 (Join-Path $dir "${ours}_saved_file_headers.txt") "$f  $info"
    }
}
$st = (& (Join-Path $root 'tools\run-headless.ps1') --load $Song --no-audio --edit-selftest --edit-keytest --exit-after 0.1) -split "`r?`n"
$st | Where-Object { $_ -match 'edit-selftest|edit: ' } | Out-File -Encoding utf8 (Join-Path $dir "${ours}_selftest.txt")
cmd /c rmdir /s /q "$evalDir" | Out-Null
cmd /c rmdir /s /q "$cache" | Out-Null

$readme = @"
EDIT PIECE: waveform editing on the practice screen, in the style of a professional audio editor. Blind comparison,
iteration $Iteration. Focus: a guitar player selects part of the song, cuts / copies / pastes it, changes its level
(amplify with live preview, normalize, fades, an on-waveform level knob), steps back through the edit history,
and saves the result in a chosen format - without losing the practice loop and sections.

Side ${theirs} (images only; no audio, files or numbers available for this side)
  ${theirs}_01  Edit menu: Undo <action>, Cut/Copy/Paste/Paste to New; Delete; Crop / Select All; a time selection on the ruler
  ${theirs}_02  Amplify dialog (gain slider, link sliders, preview button) and the left/right gain version
  ${theirs}_03  Normalize dialog (level in % or dB, all channels equally, DC adjust)
  ${theirs}_04  On-waveform level knob (HUD): floating over the waveform, dragged on a selection, a typed value
  ${theirs}_05  History panel (states, undo count, trash) and an Undo menu item naming the action
  ${theirs}_06  Save As dialog (file name, location, format, sample type, format settings, estimated size)
  ${theirs}_07  Export dialog with format / sample type, and the format list
  ${theirs}_08  File menu with Save As
  ${theirs}_09  After a paste (pasted span selected); a selection before Crop
  ${theirs}_10  Fade curves and fade/gain handles
  ${theirs}_11  Effects menu > Amplitude > Amplify

Side ${ours} (screenshots from the build at 1600x900; song: 232 s full-length rock song, 44.1 kHz; hot master that
peaks at 0 dBFS, so +dB previews reach the top of the scale)
  ${ours}_01  Selection 1:00-1:15 with the Edit menu open (after a Cut: "Undo Cut", Paste enabled), menu bar included
  ${ours}_02  Amplify dialog over a zoomed selection, +4.5 dB live preview (selection drawn louder), peak warning
  ${ours}_03  Normalize dialog (target dBFS peak, all channels equally / per channel, current peaks and gains)
  ${ours}_04  Level knob on the waveform at +4.5 dB, preview applied live to the selection (release applies it)
  ${ours}_05  History panel: Open, Cut, Amplify, Fade In, Paste (current), Normalize (undone, dimmed); "4 Undos"
  ${ours}_06  Save As dialog set to FLAC 24-bit, sample rate, estimated size
  ${ours}_07  Export dialog (copy) set to WAV 24-bit, "only the selection" option
  ${ours}_08  File menu: Save / Save As / Export
  ${ours}_09  After copying 0:30-0:40 and pasting at 1:00: song is 10 s longer, pasted span selected, "*" edited marker
  ${ours}_10  Cosine fade-in over 0:20-0:25, zoomed
  ${ours}_11  Effects menu (Amplify, Normalize, Fade In, Fade Out)
  ${ours}_12  Stems tab after an edit: the stems made before the edit are flagged out of date with a re-split offer
  ${ours}_numeric_checks.txt / .json   checks run headless on the song and verified sample by sample: cut, copy+paste,
        paste over a selection, delete, crop, amplify x2 / +6 dB / overs kept in float / 16-bit clipping, normalize
        (linked, per channel), fades (sample-exact, monotonic), undo and History bit-identical, Save As WAV 16/24/32f,
        FLAC 16/24, FLAC 48 kHz, MP3 (headers + reloading), Save over an MP3 keeping its bit rate, sections shifting
        after a cut / paste, stale-stems flag, and the time each edit takes on the full song (logged by the app).
  ${ours}_saved_file_headers.txt   ffprobe of saved files
  ${ours}_selftest.txt   the in-app self-test (operations, undo, markers, mouse gestures, menu commands, and every
        shortcut typed as key messages through the app's message loop, plus a mouse drag of the level knob)
"@
$readme | Out-File -Encoding utf8 (Join-Path $dir 'README.txt')
Write-Output "evidence -> $dir (ours = side $ours)"
