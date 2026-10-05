# One screenshot (or any headless run) of the app with a private RIFFRIDER_CACHE whose stems/ and models/
# folders are junctions to the shared %LOCALAPPDATA%\RiffRider ones (cached stems are reused, never re-split;
# loops saved by other branches' runs never show up).
#   .\tools\polish-shot.ps1 <args for riffrider.exe ...>
$ErrorActionPreference = 'Stop'
$shared = & (Join-Path $PSScriptRoot 'shared-cache.ps1')
$cache = Join-Path $env:TEMP 'riffrider-polish-cache'
foreach ($d in 'stems', 'models') { $j = Join-Path $cache $d; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null } }
if (Test-Path $cache) { cmd /c rmdir /s /q "$cache" | Out-Null }
New-Item -ItemType Directory -Force $cache | Out-Null
foreach ($d in 'stems', 'models') {
    New-Item -ItemType Directory -Force (Join-Path $shared $d) | Out-Null
    cmd /c mklink /J (Join-Path $cache $d) (Join-Path $shared $d) | Out-Null
}
$env:RIFFRIDER_CACHE = $cache
& (Join-Path $PSScriptRoot 'run-headless.ps1') @args
$code = $LASTEXITCODE
foreach ($d in 'stems', 'models') { $j = Join-Path $cache $d; if (Test-Path $j) { cmd /c rmdir "$j" | Out-Null } }
cmd /c rmdir /s /q "$cache" | Out-Null
exit $code
