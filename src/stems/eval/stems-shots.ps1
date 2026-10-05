# Regenerates the stems screenshots in src\stems\eval\shots (1600x900) with build\riffrider.exe.
#   powershell -ExecutionPolicy Bypass -File src\stems\eval\stems-shots.ps1 [-Out <dir>] [-Exe <riffrider.exe>]
# Uses a private RIFFRIDER_CACHE in %TEMP%: the full song's cached stems are COPIED in from the shared
# per-user folder (so nothing is re-separated and the user's saved loops/sections are never touched),
# models/ is a junction (read only). Shot 2 separates a 25 s excerpt into the private cache and is
# captured mid-run (the run is canceled when the app exits). Shot 1 is taken before speed.txt is copied
# (estimate as a range), shot 1b after it (estimate "measured on this computer").
param(
    [string]$Out = (Join-Path $PSScriptRoot 'shots'),
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\..\build\riffrider.exe')
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path (Join-Path $PSScriptRoot '..\..\..')
$run = Join-Path $root 'tools\run-headless.ps1'
New-Item -ItemType Directory -Force $Out | Out-Null
$Out = (Resolve-Path $Out).Path
$env:RM_EXE = (Resolve-Path $Exe).Path
$env:RM_TIMEOUT = '600'
$shared = & (Join-Path $root 'tools\shared-cache.ps1')
$m = 'C:\dev\deps\riffmaster\media'
$mp3 = "$m\bradsucks_bad_sign.mp3"
$ogg = "$m\bradsucks_bad_sign.ogg"            # same song, different bytes: no cached stems
$short = "$m\stemseval\guitar\AlbumDB - Diva\mixture.wav"
$loop = 'start.time=0:58.250,end.time=1:04.125'

$cache = Join-Path $env:TEMP 'riffrider-stems-shots-cache'
function Remove-Cache {
    $j = Join-Path $cache 'models'; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force (Join-Path $cache 'stems') | Out-Null
Get-ChildItem (Join-Path $shared 'stems') -Directory | ForEach-Object { Copy-Item -Recurse $_.FullName (Join-Path $cache 'stems') }
cmd /c mklink /J (Join-Path $cache 'models') (Join-Path $shared 'models') | Out-Null
$env:RIFFRIDER_CACHE = $cache

function Shot($name, [string[]]$argv) {
    Write-Output "== $name"
    & $run --window 1600x900 @argv --exit-after 120 --screenshot (Join-Path $Out "$name.png") |
        Select-String 'error|screenshot|stems: mix|exit=' | ForEach-Object { "   $_" }
}
Shot '1-not-separated' @('--load', $ogg, '--tab', 'stems')
$speed = Join-Path $shared 'stems\speed.txt'
if (Test-Path $speed) { Copy-Item $speed (Join-Path $cache 'stems\speed.txt') }
Shot '1b-estimate-measured' @('--load', $ogg, '--tab', 'stems')
Shot '2-separating' @('--load', $short, '--tab', 'stems', '--stems-separate', '--stems-force', '--screenshot-delay', '15000')
$s = @('--load', $mp3, '--tab', 'stems', '--loop-type', $loop, '--stems-wait')
Shot '3-ready-full-mix' $s
Shot '4-guitar-only' ($s + @('--stems-preset', 'guitar-only'))
Shot '5-play-along' ($s + @('--stems-preset', 'no-guitar'))
Shot '7-guitar-up' ($s + @('--stems-preset', 'guitar-up'))
Shot '6-guitar-only-loop-zoom-1600' ($s + @('--speed', '0.75', '--zoom-loop', '--stems-preset', 'guitar-only'))
Remove-Cache
Write-Output "shots in $Out"
