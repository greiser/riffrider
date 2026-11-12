# Screenshots of the song list, Open Recent and the right column (round 8, library piece). Dev-only.
# Always a PRIVATE cache and PRIVATE settings files under -Work, so the user's own settings and data are
# never read or written.
#   .\src\library\eval\library-shots.ps1 -Exe build\riffrider.exe -Out <dir> -Work <scratch dir>
# Writes <Out>\layout-<W>x<H>-list-<open|closed>-right-<open|closed>.png (whole window: title bar, menu bar,
# client) and the states for the blind comparison: state-1-list.png, state-2-switched.png,
# state-3-open-recent.png, state-4-fresh-default.png, state-5-right-column-open.png.
param(
    [string]$Exe = "build\riffrider.exe",
    [Parameter(Mandatory = $true)][string]$Out,
    [Parameter(Mandatory = $true)][string]$Work,
    [string]$Media = "C:\dev\deps\riffrider\media",
    [switch]$LayoutOnly
)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
if (Test-Path $Work) { Remove-Item -Recurse -Force $Work }   # a fresh private cache + settings every time
New-Item -ItemType Directory -Force $Out, $Work | Out-Null
$env:RIFFRIDER_CACHE = Join-Path $Work 'cache'
Remove-Item Env:RIFFRIDER_SETTINGS -ErrorAction SilentlyContinue
$g = Join-Path $Media 'stemseval\guitar'
$songs = @(
    (Join-Path $Media 'bradsucks_bad_sign.mp3'),
    (Join-Path $g 'AlbumDB - Diva\mixture.wav'),
    (Join-Path $g 'AlbumDB - Extraordinary\mixture.wav'),
    (Join-Path $g 'AlbumDB - Karma\mixture.wav'),
    (Join-Path $g 'AlbumDB - An Evening To Myself\mixture.wav'),
    (Join-Path $Media 'sections\audio\1000.mp3')
)

function Run([string]$name, [string[]]$lines, [string[]]$extra, [string]$cache = $name) {
    $env:RIFFRIDER_CACHE = Join-Path $Work "cache-$cache"   # one private cache per scenario (sections added once)
    $script = Join-Path $Work "$name.txt"
    Set-Content -Encoding ascii $script ($lines -join "`n")
    $log = Join-Path $Work "$name.log"
    $args = @('--no-audio', '--library-script', "@$script", '--log', $log) + $extra
    $p = Start-Process -FilePath $Exe -ArgumentList ($args | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -PassThru -WindowStyle Normal
    if (-not $p.WaitForExit(240000)) { $p.Kill(); throw "$name timed out" }
    Write-Output ("{0}: exit {1}" -f $name, $p.ExitCode)
}

# A practiced song list: six songs, the first one with a loop, a section and slowed down.
$setup = @()
foreach ($s in $songs) { $setup += "open $s" }
$setup += @('select 1', 'wait-analysis', 'loop 61.5 76.3', 'section Riff 61.5 76.3', 'speed 80', 'seek 64', 'zoom 55 90')

# ---- layout: 1600x900 and 1280x720, song list open / collapsed, right column open / closed
foreach ($size in @('1600x900', '1280x720')) {
    $lines = $setup.Clone()
    foreach ($list in @('open', 'closed')) {
        foreach ($right in @('closed', 'open')) {
            $png = Join-Path $Out "layout-$size-list-$list-right-$right.png"
            # the right column first: asking for the list afterwards shows it expanded even where it would be a rail
            $lines += @("right-column $right", "song-list $list", "wait 300", "shot $png frame")
        }
    }
    Run "layout-$size" $lines @('--settings', (Join-Path $Work "layout-$size.ini"), '--window-frame', $size, '--exit-after', '0.5')
}

if ($LayoutOnly) { Get-ChildItem $Out -Filter layout-*.png | ForEach-Object { $_.Name }; return }

# ---- states for the blind comparison (1600x900 whole window)
$S = Join-Path $Work 'states.ini'
$lines = $setup.Clone() + @('song-list open', 'right-column closed', 'wait 400', "shot $(Join-Path $Out 'state-1-list.png') frame",
                            'select 2', 'wait 400', "shot $(Join-Path $Out 'state-2-switched.png') frame")
Run 'states' $lines @('--settings', $S, '--window-frame', '1600x900', '--exit-after', '0.5')
# File menu with Open Recent (same settings: the recent list of the run above)
Run 'recent' @('select 1', 'wait-analysis') @('--settings', $S, '--window-frame', '1600x900', '--library-show', 'recent-menu',
    '--screenshot', (Join-Path $Out 'state-3-open-recent.png'), '--screenshot-frame', '--screenshot-delay', '900') 'states'
# Fresh install: an empty settings file, one song opened; then the right column opened with its toggle
$F = Join-Path $Work 'fresh.ini'
if (Test-Path $F) { Remove-Item $F }
Run 'fresh' @("open $($songs[0])", 'wait-analysis', 'wait 400', "shot $(Join-Path $Out 'state-4-fresh-default.png') frame",
             'click side-toggle', 'wait 400', "shot $(Join-Path $Out 'state-5-right-column-open.png') frame") @('--settings', $F, '--window-frame', '1600x900', '--exit-after', '0.5')
Get-ChildItem $Out -Filter *.png | ForEach-Object { "{0}  {1} KB" -f $_.Name, [int]($_.Length / 1KB) }
