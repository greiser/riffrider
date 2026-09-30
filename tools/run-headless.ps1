# Runs riffmaster.exe with the given arguments, waits with a timeout, prints its
# log (stderr) and exit code, and kills it if it hangs. Exit code is the app's
# (124 on timeout).
#   .\tools\run-headless.ps1 --load song.mp3 --screenshot out.png
# Env: RM_EXE (default build\riffmaster.exe), RM_TIMEOUT seconds (default 120).
$exe = if ($env:RM_EXE) { $env:RM_EXE } else { Join-Path $PSScriptRoot '..\build\riffmaster.exe' }
$timeout = if ($env:RM_TIMEOUT) { [int]$env:RM_TIMEOUT } else { 120 }
$quoted = ($args | ForEach-Object { $s = "$_"; if ($s -match '\s') { '"' + $s + '"' } else { $s } }) -join ' '
$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = (Resolve-Path $exe).Path
$psi.Arguments = $quoted
$psi.UseShellExecute = $false
$psi.RedirectStandardError = $true
$psi.RedirectStandardOutput = $true
$sw = [Diagnostics.Stopwatch]::StartNew()
$p = [System.Diagnostics.Process]::Start($psi)
$errTask = $p.StandardError.ReadToEndAsync()
$outTask = $p.StandardOutput.ReadToEndAsync()
if (-not $p.WaitForExit($timeout * 1000)) {
    $p.Kill()
    Write-Output "TIMEOUT after $timeout s (killed)"
    exit 124
}
$p.WaitForExit()
Write-Output ($outTask.Result + $errTask.Result).TrimEnd()
Write-Output ("exit={0} ({1} ms)" -f $p.ExitCode, [int]$sw.Elapsed.TotalMilliseconds)
exit $p.ExitCode
