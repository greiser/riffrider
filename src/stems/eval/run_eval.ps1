# Reproduces the round-2 stems evaluation: RiffMaster's native separator (the app, headless) on the
# guitar set and MUSDB20, scored by the bar's own scorer, then the A/B table against the bar.
#   .\src\stems\eval\run_eval.ps1 [-Out C:\dev\deps\riffmaster\_eval\native] [-Shifts 1] [-Device auto] [-NoMuseval]
# Needs: build\riffmaster.exe (Release), C:\dev\deps\riffmaster\evalvenv (scorer only; the app has no Python).
param(
    [string]$Out = 'C:\dev\deps\riffmaster\_eval\native',
    [int]$Shifts = 1,
    [string]$Device = 'auto',
    [string]$Exe = (Join-Path $PSScriptRoot '..\..\..\build\riffmaster.exe'),
    [switch]$NoMuseval
)
# 'Continue': the app logs to stderr, which Windows PowerShell 5.1 would turn into a terminating error
# under 'Stop' when the output is redirected; exit codes are checked explicitly instead.
$ErrorActionPreference = 'Continue'
$media = 'C:\dev\deps\riffmaster\media\stemseval'
$py = 'C:\dev\deps\riffmaster\evalvenv\Scripts\python.exe'
$score = 'C:\dev\deps\riffmaster\bar\stems\score.py'
foreach ($set in 'guitar', 'musdb20') {
    $dst = Join-Path $Out $set
    New-Item -ItemType Directory -Force $dst | Out-Null
    Write-Host "== separating $set with the app ($Exe)"
    & $Exe --stems-batch (Join-Path $media $set) --stems-batch-out $dst --stems-shifts $Shifts --stems-device $Device `
        --no-audio --exit-after 0.1 --log (Join-Path $Out "$set.log") 2>&1 | Out-String | Write-Host
    if ($LASTEXITCODE -ne 0) { throw "separation failed ($LASTEXITCODE)" }
    Write-Host "== scoring $set"
    $extra = @(); if ($NoMuseval) { $extra += '--no-museval' }
    & $py $score --ref (Join-Path $media $set) --est $dst --name "riffmaster native / $set" @extra 2>&1 | Out-String | Write-Host
    if ($LASTEXITCODE -ne 0) { throw "scoring failed ($LASTEXITCODE)" }
}
& $py (Join-Path $PSScriptRoot 'compare.py') $Out --out (Join-Path $Out 'AB.md')
