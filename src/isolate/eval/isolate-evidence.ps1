# Isolate solo: screenshots at 1600x900 (dev-only).
#   .\src\isolate\eval\isolate-evidence.ps1 -Eval <isolate_eval.json> [-Out build\isolate-shots]
# Private RIFFRIDER_CACHE with junctions to the shared stems/models (Bad Sign's cached stems load, so
# "Use the guitar stem" reads "stems ready"; nothing is re-separated). No audio device is opened.
param([Parameter(Mandatory = $true)][string]$Eval, [string]$Out = '')
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
if (-not $Out) { $Out = Join-Path $root 'build\isolate-shots' }
New-Item -ItemType Directory -Force $Out | Out-Null
Get-ChildItem $Out -Filter *.png | Remove-Item
$run = Join-Path $root 'tools\run-headless.ps1'
$song = 'C:\dev\deps\riffmaster\media\bradsucks_bad_sign.mp3'
$harkee = 'C:\dev\deps\riffmaster\media\stemseval\guitar\Surplus Stems - Harkee\mixture.wav'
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

# Harkee's tuned box (handles + stereo window) from the evaluation
$rows = Get-Content $Eval -Raw | ConvertFrom-Json
$hk = ($rows | Where-Object { $_.track -eq 'Surplus Stems - Harkee' }).b2.spec
if (-not $hk) { $hk = 'f=600-1500,amount=-40,pan=0..1' }

function Shot($name, [string[]]$argv) {
    Write-Output "== $name"
    & $run --window 1600x900 --no-audio @argv --screenshot (Join-Path $Out "$name.png") --screenshot-delay 900 |
        Select-String 'error|isolate:|screenshot|exit=' | ForEach-Object { "   $_" }
}
# Bad Sign, guitar-heavy outro (2:36): handles on the solo's register (1-4 kHz: the band where the guitar
# stem most outweighs the rest in 2:30-2:55, kept within 7 dB)
Shot '01_handles-on-the-guitar-solo-2m36' @('--load', $song, '--stems-wait', '--seek', '156', '--isolate', 'f=1000-4000,amount=-40')
Shot '02_stereo-window-on-guitar-right' @('--load', $song, '--stems-wait', '--seek', '156', '--isolate', 'f=1000-4000,amount=-40,pan=0.3..1')
Shot '03_slowed-75-in-a-loop' @('--load', $song, '--stems-wait', '--loop', '150:166', '--speed', '0.75', '--seek', '156', '--isolate', 'f=1000-4000,amount=-40,pan=0.3..1')
Shot '04_excerpt-harkee-tuned-box' @('--load', $harkee, '--seek', '17.2', '--isolate', $hk)
Shot '05_lead-guitar-solo-preset-rest-muted' @('--load', $song, '--stems-wait', '--seek', '156', '--isolate-preset', 'lead', '--isolate', 'preset=lead,amount=mute')
Remove-Cache
Write-Output "screenshots in $Out"
