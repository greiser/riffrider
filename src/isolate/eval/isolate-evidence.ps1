# Isolate solo: screenshots at 1600x900 (and one at 1280x720) (dev-only).
#   .\src\isolate\eval\isolate-evidence.ps1 [-Out build\isolate-shots]
# Private RIFFRIDER_CACHE with junctions to the shared stems/models (Bad Sign's cached stems load, so the
# guitar stem shot fits from the stem and the edit toolbar is shown with stems loaded; the excerpts have no
# stems, so their fits run the guitar finder). No audio device is opened.
param([string]$Out = '')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Out) { $Out = Join-Path $root 'build\isolate-shots' }
New-Item -ItemType Directory -Force $Out | Out-Null
Get-ChildItem $Out -Filter *.png | Remove-Item
$run = Join-Path $root 'tools\run-headless.ps1'
$song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
$set = 'C:\dev\deps\riffmaster\media\stemseval\guitar'
$shared = & (Join-Path $PSScriptRoot '..\..\..\tools\shared-cache.ps1')
$cache = Join-Path $env:TEMP 'riffrider-isolate-shots-cache'
function Remove-Cache {
    foreach ($d in 'stems', 'models') { $j = Join-Path $cache $d; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null } }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') { cmd /c mklink /J (Join-Path $cache $d) (Join-Path $shared $d) | Out-Null }
$env:RIFFRIDER_CACHE = $cache
if (-not $env:RM_TIMEOUT) { $env:RM_TIMEOUT = 600 }

function Shot($name, [string]$size, [string[]]$argv) {
    Write-Output "== $name"
    & $run --window $size --no-audio @argv --screenshot (Join-Path $Out "$name.png") --screenshot-delay 900 |
        Select-String 'error|isolate-fit:|isolate-keys:|screenshot|exit=' | ForEach-Object { "   $_" }
}
$solo = Join-Path $set 'AlbumDB - No More Mr Nice Guy\mixture.wav'     # lead solo + harmony over the band
$acoustic = Join-Path $set 'AlbumDB - Take On The Seas\mixture.wav'    # acoustic + electric solo parts
# 1. Fit to the solo on a guitar solo passage (no stems: the guitar finder listens to the loop)
Shot '01_fit-to-the-solo_lead-solo-loop' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-fit', 'auto')
# 2. Fit with Snap and the loop's notes inside the band
Shot '02_fit_snap_notes-in-band' '1600x900' @('--load', $acoustic, '--loop', '4:17', '--seek', '10', '--isolate-fit', 'auto')
# 3. Fine adjustment: High handle selected, a semitone up then 5 cents down (arrow keys), hint shown
Shot '03_fine-adjust_arrow-keys' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-fit', 'auto', '--isolate-keys', 'high,right,shift+left')
# 4. The same fit with Fuller tone (an octave either side kept at -24 dB)
Shot '04_fit_fuller-tone' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate', 'fuller=on', '--isolate-fit', 'auto')
# 5. Stems loaded: fit from the guitar stem (instant); the edit toolbar keeps Amplify / Normalize labels
Shot '05_stems-loaded_fit-from-guitar-stem_toolbar-labels' '1600x900' @('--load', $song, '--stems-wait', '--loop', '150:163', '--seek', '156', '--isolate-fit', 'auto')
# 6. Lead guitar solo preset with a loop = the fit; compact panel at 1280x720
Shot '06_lead-preset-fits_1280x720' '1280x720' @('--load', $song, '--stems-wait', '--loop', '150:163', '--seek', '156', '--isolate-preset', 'lead')
Remove-Cache
Write-Output "screenshots in $Out"
