# Checks the one-time move of the per-user data folder from the app's pre-rename name to RiffRider, on a
# COPY in a scratch LOCALAPPDATA (the user's real profile is never touched):
#   1. only the old folder exists: it is moved (fake stems for a short song + a loops file with two named
#      sections and a loop + a models folder), and the app finds the stems, sections and loop there;
#   2. both folders exist: the new one is used and the old one is left byte-for-byte as it was;
#   3. only the pre-rename cache variable is set: it is still honored;
#   4. the settings merge (--settings-migration-selftest, on scratch registry keys).
#   .\tools\check-migration.ps1 [-Exe build\riffrider.exe] [-Work <scratch dir>]     # exit 0 = all passed
param([string]$Exe = '', [string]$Work = '')
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
if (-not $Exe) { $Exe = Join-Path $root 'build\riffrider.exe' }
if (-not $Work) { $Work = Join-Path $env:TEMP 'riffrider-migration-check' }
$oldName = 'RiffMaster'          # names-check: legacy (the folder name this check migrates from)
$oldVar = 'RIFFMASTER_CACHE'     # names-check: legacy (pre-rename variable)
$song = 'C:\dev\deps\riffmaster\media\stemseval\guitar\Surplus Stems - Harkee\mixture.wav'
$songFrames = 1102500            # 25.00 s at 44.1 kHz
$run = Join-Path $PSScriptRoot 'run-headless.ps1'
$env:RM_EXE = (Resolve-Path $Exe).Path
if (Test-Path $Work) { Remove-Item -Recurse -Force $Work }
New-Item -ItemType Directory -Force $Work | Out-Null
Remove-Item Env:RIFFRIDER_CACHE, "Env:$oldVar" -ErrorAction SilentlyContinue
$realLad = $env:LOCALAPPDATA
$fails = @()
function Check([bool]$ok, [string]$what) {
    Write-Output ("  {0}  {1}" -f ($(if ($ok) { 'PASS' } else { 'FAIL' })), $what)
    if (-not $ok) { $script:fails += $what }
}
function App([string[]]$argv) { $o = & $run @argv; $o | Where-Object { $_ -match 'cache:|loop: restored|loop: on|stems: (cache hit|loaded|no cached)|exit=' } | ForEach-Object { "    $_" } | Write-Host; ($o -join "`n") }

# the song's loop-store file name: from a seed run in a private cache
$seed = Join-Path $Work 'seed'
$env:RIFFRIDER_CACHE = $seed
& $run --load $song --no-audio --exit-after 1 | Out-Null
Remove-Item Env:RIFFRIDER_CACHE
$ini = (Get-ChildItem (Join-Path $seed 'loops') -Filter *.ini | Select-Object -First 1).Name

# the fake pre-rename tree
$lad = Join-Path $Work 'LocalAppData'
$old = Join-Path $lad $oldName
$new = Join-Path $lad 'RiffRider'
New-Item -ItemType Directory -Force (Join-Path $old 'loops') | Out-Null
@"
[song]
path=$($song.Replace('\', '/'))
analyzed=0
downbeat=-1
[loop]
a=88200
b=264600
on=1
zeroCross=0
[sections]
count=2
[section0]
name=MovedIntro
a=0
b=441000
[section1]
name=MovedRiff
a=441000
b=882000
"@ | Set-Content -Encoding ascii (Join-Path $old "loops\$ini")
$hash = (Get-FileHash $song -Algorithm SHA256).Hash.ToLower()
$var = Join-Path $old "stems\$hash\bs_roformer_sw"
New-Item -ItemType Directory -Force $var | Out-Null
$src = Split-Path $song
foreach ($s in 'guitar', 'vocals', 'drums', 'bass', 'other') { Copy-Item (Join-Path $src "$s.wav") (Join-Path $var "$s.wav") }
Copy-Item (Join-Path $src 'other.wav') (Join-Path $var 'piano.wav')
Copy-Item $song (Join-Path $var 'mix.wav')
@"
{
  "model": "bs_roformer_sw",
  "sources": ["guitar", "vocals", "drums", "bass", "piano", "other"],
  "frames": $songFrames,
  "sample_rate": 44100,
  "shifts": 1,
  "seconds": 1.0,
  "reconstruction_db": 30.0,
  "hash": "$hash",
  "created": "2026-10-04 00:00:00"
}
"@ | Set-Content -Encoding ascii (Join-Path $var 'stems.json')
New-Item -ItemType Directory -Force (Join-Path $old 'models\bs_roformer_sw') | Out-Null
Set-Content -Encoding ascii (Join-Path $old 'models\bs_roformer_sw\marker.txt') 'model folder'
$nOld = (Get-ChildItem -Recurse -File $old | Measure-Object).Count

Write-Output "1. only the pre-rename folder exists"
$env:LOCALAPPDATA = $lad
try { $log = App @('--load', $song, '--no-audio', '--stems-wait', '--exit-after', '3') } finally { $env:LOCALAPPDATA = $realLad }
Check ($log -match 'cache: moved') 'the app logs the move'
Check ((Test-Path $new) -and -not (Test-Path $old)) 'the folder was moved (new name exists, old name gone)'
Check (((Get-ChildItem -Recurse -File $new | Measure-Object).Count) -ge $nOld) "all $nOld files arrived"
Check ($log -match 'loop: restored 2 sections') 'the saved sections are found'
Check ($log -match 'loop: on A=88200 B=264600') 'the saved loop is found'
Check ($log -match 'stems: loaded 6 stems from .*RiffRider') 'the cached stems are used from the new folder (no re-split)'
Check (Test-Path (Join-Path $new 'models\bs_roformer_sw\marker.txt')) 'the models folder came along'

Write-Output "2. both folders exist"
New-Item -ItemType Directory -Force (Join-Path $old 'loops') | Out-Null
Set-Content -Encoding ascii (Join-Path $old 'loops\keep.txt') 'old'
$snap = { (Get-ChildItem -Recurse -File $old | ForEach-Object { $_.FullName + ':' + $_.Length + ':' + $_.LastWriteTimeUtc.Ticks }) -join '|' }
$before = & $snap
$env:LOCALAPPDATA = $lad
try { $log = App @('--load', $song, '--no-audio', '--exit-after', '2') } finally { $env:LOCALAPPDATA = $realLad }
Check ($log -notmatch 'cache: moved') 'nothing is moved'
Check ($log -match "cache: .*\\RiffRider") 'the new folder is used'
Check ((& $snap) -eq $before) 'the old folder is left untouched'

Write-Output "3. only the pre-rename cache variable is set"
$leg = Join-Path $Work 'legacy-variable-cache'
Set-Item "Env:$oldVar" $leg
try { $log = App @('--load', $song, '--no-audio', '--exit-after', '1') } finally { Remove-Item "Env:$oldVar" }
Check ($log -match [regex]::Escape("cache: $leg")) 'the pre-rename variable is honored'

Write-Output "4. settings merge from the pre-rename name (scratch registry keys, never the real ones)"
$slf = Join-Path $Work "settings-selftest.txt"
$sp = Start-Process $env:RM_EXE -ArgumentList "--settings-migration-selftest" -Wait -PassThru -NoNewWindow -RedirectStandardError $slf
$sl = @(Get-Content $slf)
$sl | Where-Object { $_ -match "settings-selftest: (PASS|FAIL)" } | ForEach-Object { "    $_" } | Write-Host
Check (($sp.ExitCode -eq 0) -and (($sl -join "`n") -match "settings-selftest: ALL PASS")) "the old settings are merged although the new key exists, once"

if ($fails.Count) { Write-Output "check-migration: FAIL ($($fails.Count))"; exit 1 }
Write-Output "check-migration: PASS (scratch profile $lad)"
exit 0
