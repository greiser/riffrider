# Blind A/B evidence for the polish piece: our 1600x900 screenshots (logo blanked) on side A, the bar
# (Audition / Moises reference images, names and logos cropped) on side B, one numbered pair per screen.
#   .\tools\polish-judge-evidence.ps1 -Out C:\dev\git\riffmaster-judge\r4\polish\i2
# Needs the build (build\riffmaster.exe) and the dev-only eval venv (Pillow) for cropping.
param([Parameter(Mandatory)][string]$Out)
$ErrorActionPreference = 'Stop'
$py = 'C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe'
$crop = Join-Path $PSScriptRoot 'eval\judge_crop.py'
$shot = Join-Path $PSScriptRoot 'polish-shot.ps1'
$bar = 'C:\dev\deps\riffmaster\bar'
$song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
$loop = 'start.time=0:58.250,end.time=1:04.125'
New-Item -ItemType Directory -Force $Out | Out-Null
$tmp = Join-Path $env:TEMP 'rm-polish-judge'
New-Item -ItemType Directory -Force $tmp | Out-Null

function Ours($name, [string[]]$argv) {
    $raw = Join-Path $tmp "$name.png"
    & $shot --window 1600x900 @argv | Select-String 'exit=' | ForEach-Object { "  ours $name $_" }
    if (-not (Test-Path $raw)) { throw "no screenshot for $name" }
    & $py $crop ours $raw (Join-Path $Out "A_$name.png")
}
function Bar($name, $src, [int[]]$box) {
    & $py $crop crop $src (Join-Path $Out "B_$name.png") @box
}

# 1 Practice: loop + edit selection + count-in (zoomed around the loop) vs Audition's editor / Moises' loop + sections
Ours '01_practice_loop_selection_countin' @('--load', $song, '--loop-type', $loop, '--count-in', '1bar', '--wave-select', '60.0:62.5', '--zoom', '52:70', '--stems-wait', '--screenshot', (Join-Path $tmp '01_practice_loop_selection_countin.png'))
Bar '01_practice_loop_selection_countin' "$bar\audition\helpx-waveform-editor-full-ui-zoomed-2.8-3.5s.png" @(435, 40, 1920, 1125)
# 2 Practice, whole song (section chips, Sections list) vs Moises' loop + sections panel
Ours '02_practice_song_sections' @('--load', $song, '--loop-type', $loop, '--count-in', '1bar', '--wave-select', '60.0:62.5', '--stems-wait', '--screenshot', (Join-Path $tmp '02_practice_song_sections.png'))
Bar '02_practice_song_sections' "$bar\moises\msstore-desktop-loop-sections-panel.png" @(20, 200, 640, 750)
# 3 Sections list close-up vs Moises' Sections panel (their labels repeat: C, C, D, D)
Bar '03_sections_panel' "$bar\moises\help-web-sections-panel-loop-rename.png" @(2390, 125, 2850, 1520)
& $py $crop crop (Join-Path $tmp '02_practice_song_sections.png') (Join-Path $Out 'A_03_sections_panel.png') 1224 400 1584 800
# 4 Stems tab, guitar soloed, zoomed to the loop vs Moises' stem mixer
Ours '04_stems_guitar_soloed' @('--load', $song, '--tab', 'stems', '--loop-type', $loop, '--stem-solo', 'guitar', '--zoom-loop', '--screenshot', (Join-Path $tmp '04_stems_guitar_soloed.png'))
Bar '04_stems_guitar_soloed' "$bar\moises\msstore-desktop-stems-mixer-multitrack-waveforms.png" @(765, 205, 1346, 750)
# 5 Export dialog vs Audition's Export Multitrack Mixdown
$exp = Join-Path $env:TEMP 'rm-judge-export'
& $shot --window 1600x900 --load $song --tab stems --loop-type $loop --stem-solo guitar --stems-export-ui --stems-export-stems guitar-only --stems-export-folder $exp --stems-export-shot (Join-Path $tmp '05_export_dialog.png') --exit-after 0.1 | Select-String 'exit=' | ForEach-Object { "  ours 05 $_" }
& $py $crop ours (Join-Path $tmp '05_export_dialog.png') (Join-Path $Out 'A_05_export_dialog.png')
Bar '05_export_dialog' "$bar\audition-edit\nerdyprof-export-mixdown-dialog-format-sampletype.png" @(0, 0, 9999, 9999)
# 6 Empty state vs Moises' empty library (logo sidebar cropped)
Ours '06_empty_state' @('--screenshot', (Join-Path $tmp '06_empty_state.png'))
Bar '06_empty_state' "$bar\moises\help-web-home-track-separation-empty.png" @(240, 0, 1440, 758)
Remove-Item -Recurse -Force $tmp, $exp -ErrorAction SilentlyContinue
Get-ChildItem $Out | ForEach-Object { "  $($_.Name)" }
