# Isolate solo: screenshots at 1600x900 (and one at 1280x720) (dev-only).
#   .\src\isolate\eval\isolate-evidence.ps1 [-Out build\isolate-shots] [-Shared <folder with models\ and stems\>]
#   (RM_EXE picks the build, see tools\run-headless.ps1)
# Private RIFFRIDER_CACHE: a junction to the shared stems (Bad Sign's cached stems load, so the guitar stem
# shot fits from the stem and the edit toolbar is shown with stems loaded; the excerpts have no stems, so
# their fits run the guitar listener) and a private models folder (weights hard-linked). No audio device.
param([string]$Out = '', [string]$Shared = '')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Out) { $Out = Join-Path $root 'build\isolate-shots' }
New-Item -ItemType Directory -Force $Out | Out-Null
Get-ChildItem $Out -Filter *.png | Remove-Item
$run = Join-Path $root 'tools\run-headless.ps1'
$song = 'C:\dev\deps\riffrider\media\bradsucks_bad_sign.mp3'
$set = 'C:\dev\deps\riffrider\media\stemseval\guitar'
$shared = if ($Shared) { $Shared } else { & (Join-Path $PSScriptRoot '..\..\..\tools\shared-cache.ps1') }
if ($Shared) { New-Item -ItemType Directory -Force (Join-Path $shared 'stems') | Out-Null }   # never in the user's folder
$cache = Join-Path $env:TEMP 'riffrider-isolate-shots-cache'
function Remove-Cache {
    $j = Join-Path $cache 'stems'; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null }
    if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
}
Remove-Cache
New-Item -ItemType Directory -Force $cache | Out-Null
cmd /c mklink /J (Join-Path $cache 'stems') (Join-Path $shared 'stems') | Out-Null
foreach ($m in Get-ChildItem (Join-Path $shared 'models') -Directory -ErrorAction SilentlyContinue) {
    $dst = Join-Path $cache "models\$($m.Name)"
    New-Item -ItemType Directory -Force $dst | Out-Null
    foreach ($f in Get-ChildItem $m.FullName -File) {
        if ($f.Extension -eq '.weights') { New-Item -ItemType HardLink -Path (Join-Path $dst $f.Name) -Target $f.FullName | Out-Null }
        else { Copy-Item $f.FullName $dst }
    }
}
$env:RIFFRIDER_CACHE = $cache
if (-not $env:RM_TIMEOUT) { $env:RM_TIMEOUT = 600 }

function Shot($name, [string]$size, [string[]]$argv) {
    Write-Output "== $name"
    & $run --window $size --no-audio @argv --screenshot (Join-Path $Out "$name.png") --screenshot-delay 900 |
        Select-String 'error|isolate-fit:|isolate-keys:|screenshot|exit=' | ForEach-Object { "   $_" }
}
$solo = Join-Path $set 'AlbumDB - No More Mr Nice Guy\mixture.wav'     # lead solo + harmony over the band
$acoustic = Join-Path $set 'AlbumDB - Take On The Seas\mixture.wav'    # acoustic + electric solo parts
# 1. Fit to the solo on a guitar solo passage (no stems: the guitar listener hears the loop in 2 s pieces)
Shot '01_fit-to-the-solo_lead-solo-loop' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-fit', 'auto')
# 2. Fit with Snap and the loop's notes inside the band
Shot '02_fit_snap_notes-in-band' '1600x900' @('--load', $acoustic, '--loop', '4:17', '--seek', '10', '--isolate-fit', 'auto')
# 3. Fine adjustment: High handle selected, a semitone up then 5 cents down (arrow keys), hint shown
Shot '03_fine-adjust_arrow-keys' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-fit', 'auto', '--isolate-keys', 'high,right,shift+left')
# 4. The same fit with Keep harmonics (the kept notes' other harmonics at -12 dB, outside the band too)
Shot '04_fit_keep-harmonics' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate', 'harm=on', '--isolate-fit', 'auto')
# 5. Stems loaded: fit from the guitar stem (instant); the edit toolbar keeps Amplify / Normalize labels
Shot '05_stems-loaded_fit-from-guitar-stem_toolbar-labels' '1600x900' @('--load', $song, '--stems-wait', '--loop', '150:163', '--seek', '156', '--isolate-fit', 'auto')
# 6. Lead guitar solo preset with a loop = the fit; compact panel at 1280x720
Shot '06_lead-preset-fits_1280x720' '1280x720' @('--load', $song, '--stems-wait', '--loop', '150:163', '--seek', '156', '--isolate-preset', 'lead')
# 7. Note range after the fit: the handles on the loop's own notes (wider, fuller, less isolation)
Shot '07_note-range' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-fit', 'auto', '--isolate-line')
# 8. Fit to the solo with no model (what a fresh install gets before any song was split): the learned guitar
#    share of the mix (compiled-in trees), Snap on, the notes readout
Shot '08_no-model-fit_lead-solo-loop' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-finder', 'off', '--isolate-fit', 'auto')
# 9. The same, then fine adjustment: Low handle selected, a semitone down, then 5 cents up (arrow keys)
Shot '09_no-model-fit_fine-adjust' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-finder', 'off', '--isolate-fit', 'auto', '--isolate-keys', 'low,left,shift+right')
# 10. The same no-model fit with Keep harmonics (the tone-keeping option)
Shot '10_no-model-fit_keep-harmonics' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate', 'harm=on', '--isolate-finder', 'off', '--isolate-fit', 'auto')
# 11. Played notes after the no-model fit: the best band that holds the loop's notes (named under the handles)
Shot '11_no-model-fit_played-notes' '1600x900' @('--load', $solo, '--loop', '4:16', '--seek', '9', '--isolate-finder', 'off', '--isolate-fit', 'auto', '--isolate-played')
# 12. The no-model fit on a second song (acoustic + electric parts)
Shot '12_no-model-fit_second-song' '1600x900' @('--load', $acoustic, '--loop', '4:17', '--seek', '10', '--isolate-finder', 'off', '--isolate-fit', 'auto')
Remove-Cache
Write-Output "screenshots in $Out"
