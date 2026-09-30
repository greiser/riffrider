# Dot-source this to import the Visual Studio x64 developer environment
# (cl, link, cmake, ninja) into the current PowerShell session:
#   . C:\dev\git\riffmaster\tools\devenv.ps1
$vs = if ($env:RIFFMASTER_VS) { $env:RIFFMASTER_VS } else { 'C:\dev\tools\VisualStudio\community' }
$vsdev = Join-Path $vs 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path $vsdev)) { throw "VsDevCmd.bat not found at $vsdev (set RIFFMASTER_VS)" }
$installer = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer"
if ((Test-Path "$installer\vswhere.exe") -and ($env:PATH -notlike "*$installer*")) { $env:PATH = "$installer;$env:PATH" }
if (-not $env:VSCMD_VER -or $env:VSCMD_ARG_TGT_ARCH -ne 'x64') {
    cmd /c "`"$vsdev`" -arch=x64 -host_arch=x64 -no_logo && set" | ForEach-Object {
        if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($matches[1])" -Value $matches[2] }
    }
}
if (-not $env:RIFFMASTER_DEPS) { $env:RIFFMASTER_DEPS = 'C:\dev\deps\riffmaster' }
