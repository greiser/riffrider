# Builds Rubber Band's own command-line tool (main/main.cpp, unmodified) from
# the shared source tree, for the "bar" side of the stretch evaluation.
# Output: C:\dev\deps\riffmaster\rubberband\bin\rubberband.exe (+ libsndfile DLL).
#   . C:\dev\git\riffmaster\tools\devenv.ps1; .\src\stretch\eval\rbcli\build.ps1
$ErrorActionPreference = 'Stop'
$deps = if ($env:RIFFMASTER_DEPS) { $env:RIFFMASTER_DEPS } else { 'C:\dev\deps\riffmaster' }
$rb = "$deps\src\rubberband-4.0.0"
$bin = "$deps\rubberband\bin"
$dll = "$deps\venv\Lib\site-packages\_soundfile_data\libsndfile_x64.dll"
$tmp = Join-Path $env:TEMP 'rm-rbcli'
New-Item -ItemType Directory -Force $bin, $tmp | Out-Null
Copy-Item $dll $bin -Force
Push-Location $tmp
try {
    lib /nologo /def:"$PSScriptRoot\sndfile.def" /machine:x64 /out:sndfile.lib | Out-Null
    cl /nologo /O2 /EHsc /MD /fp:fast /std:c++14 /DNOMINMAX /D_USE_MATH_DEFINES /DNDEBUG /I"$PSScriptRoot" /I"$rb" `
       "$rb\main\main.cpp" "$rb\single\RubberBandSingle.cpp" /Tc"$rb\src\ext\getopt\getopt.c" /Tc"$rb\src\ext\getopt\getopt_long.c" `
       /Fe"$bin\rubberband.exe" /link sndfile.lib
    if ($LASTEXITCODE -ne 0) { throw "cl failed" }
} finally { Pop-Location; Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue }
& "$bin\rubberband.exe" --version
