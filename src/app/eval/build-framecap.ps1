# Builds the dev-only frame capture helper (framecap.exe) used by startup_check.py. Not part of the app.
#   .\src\app\eval\build-framecap.ps1 -Out <folder>
param([Parameter(Mandatory = $true)][string]$Out)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..\..')).Path
. (Join-Path $root 'tools\devenv.ps1')
New-Item -ItemType Directory -Force $Out | Out-Null
Push-Location $Out
try {
    & cl /nologo /O2 /EHsc /std:c++20 /W3 /DUNICODE /D_UNICODE /D_CRT_SECURE_NO_WARNINGS (Join-Path $PSScriptRoot 'framecap.cpp') /Fe:framecap.exe /link /SUBSYSTEM:CONSOLE
    if ($LASTEXITCODE -ne 0) { throw "framecap build failed" }
} finally { Pop-Location }
