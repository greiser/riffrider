# Regenerates the polish piece's screenshots at 1600x900 (the critic's evidence set).
#   .\tools\polish-evidence.ps1 [-Out <dir>]
# Uses a private RIFFRIDER_CACHE (so loops saved by other branches' runs never show up) whose
# stems/ and models/ folders are junctions to the shared %LOCALAPPDATA%\RiffRider ones: the full
# song's cached stems are reused, nothing is re-separated. Shot 4 separates a 25 s excerpt and is
# captured mid-run (the run is canceled when the app exits).
param([string]$Out = (Join-Path $PSScriptRoot '..\build\polish-shots'))
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$run = Join-Path $PSScriptRoot 'run-headless.ps1'
$song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
$short = 'C:\dev\deps\riffmaster\media\stemseval\guitar\AlbumDB - Diva\mixture.wav'
New-Item -ItemType Directory -Force $Out | Out-Null
$shared = & (Join-Path $PSScriptRoot 'shared-cache.ps1')
$cache = Join-Path $env:TEMP 'riffrider-polish-cache'
function Remove-Cache {
    # Unlink the junctions first (rmdir without /s removes only the link), then the private rest.
    foreach ($d in 'stems', 'models') { $j = Join-Path $cache $d; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null } }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') {
    New-Item -ItemType Directory -Force (Join-Path $shared $d) | Out-Null
    cmd /c mklink /J (Join-Path $cache $d) (Join-Path $shared $d) | Out-Null
}
$env:RIFFRIDER_CACHE = $cache
$loop = 'start.time=0:58.250,end.time=1:04.125'   # the guitar riff after the first chorus
$common = @('--window', '1600x900')

function Shot($name, [string[]]$argv) {
    Write-Output "== $name"
    & $run @common @argv --screenshot (Join-Path $Out "$name.png") | Select-String 'error|screenshot|zoom-loop|loop-type|stems: mix|exit=' | ForEach-Object { "   $_" }
}

Shot '1-empty' @()
Shot '2-practice-loop-70-zoomed' @('--load', $song, '--loop-type', $loop, '--speed', '0.7', '--zoom-loop', '--stems-wait')
Shot '2b-practice-guitar-only' @('--load', $song, '--loop-type', $loop, '--speed', '0.7', '--zoom-loop', '--stems-preset', 'guitar-only', '--tab', 'practice', '--cents', '32')
Shot '3-stems-guitar-solo' @('--load', $song, '--tab', 'stems', '--loop-type', $loop, '--speed', '0.7', '--zoom-loop', '--stem-solo', 'guitar')
Shot '4-separating' @('--load', $short, '--tab', 'stems', '--stems-separate', '--stems-force', '--screenshot-delay', '15000')
Shot '5-stems-empty' @('--tab', 'stems')
Shot '6-stems-not-separated' @('--load', 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.ogg', '--tab', 'stems')
Remove-Cache
Write-Output "shots in $Out"
