# Building RiffRider

RiffRider is a C++20 application built with CMake. These steps are for Windows 10 or 11, 64-bit, which is
the platform RiffRider is developed, tested and released on.

## 1. Tools

| Tool | Version used | Notes |
|---|---|---|
| Visual Studio | 2026 (Community is fine) | Workload **Desktop development with C++** (MSVC x64, Windows SDK). Its CMake and Ninja are used. |
| CMake | 3.24 or later | Included with Visual Studio. |
| Ninja | 1.11 or later | Included with Visual Studio. |
| Git | any | |
| ffmpeg | optional | Only needed at run time, on `PATH`, to open OGG, M4A/AAC and other formats and to export MP3. |

`tools\devenv.ps1` loads the Visual Studio x64 developer environment into PowerShell. It expects Visual Studio
in `C:\dev\tools\VisualStudio\community`; if yours is elsewhere, set `RIFFRIDER_VS` first, for example:

```powershell
$env:RIFFRIDER_VS = 'C:\Program Files\Microsoft Visual Studio\18\Community'
```

## 2. Dependencies

The dependencies are prebuilt once into a folder outside the repository, by default `C:\dev\deps\riffrider`.
Set `RIFFRIDER_DEPS` (environment variable or `-DRIFFRIDER_DEPS=...`) to use another folder. The build expects
this layout:

```
<deps>\
  wx\            wxWidgets 3.3 static libraries and CMake package
  rubberband\    include\rubberband\*.h, lib\rubberband.lib, lib\rubberband-d.lib
  miniaudio\     miniaudio.h
  onnxruntime\   include\*.h, lib\onnxruntime.lib, bin\*.dll, license files
```

| Library | Version | Get it from | License |
|---|---|---|---|
| wxWidgets | 3.3.3 | Source release `wxWidgets-3.3.3.zip`, https://www.wxwidgets.org/downloads/ | wxWindows Library Licence |
| Rubber Band Library | 4.0.0 | Source release, https://breakfastquay.com/rubberband/ | GPL-2.0-or-later |
| miniaudio | 0.11.25 | `miniaudio.h` from the 0.11.25 tag, https://github.com/mackron/miniaudio | Public domain or MIT-0 |
| ONNX Runtime + DirectML | 1.24.4 + 1.15.4 | NuGet packages `Microsoft.ML.OnnxRuntime.DirectML` and `Microsoft.AI.DirectML`, https://www.nuget.org/ | MIT, DirectML license |

Open a PowerShell window in the repository root and load the compiler environment:

```powershell
. .\tools\devenv.ps1
$deps = 'C:\dev\deps\riffrider'          # or your RIFFRIDER_DEPS
$src  = "$deps\src"                       # where you unpacked the downloads
```

### wxWidgets (static, Debug and Release)

The `CL` line keeps the folder of your machine out of the library: wxWidgets stores the source file name in
its assert texts, and with this compiler option it stores `src\msw\app.cpp` instead of the full path.

```powershell
$env:CL = "/d1trimfile:$src\wxWidgets-3.3.3\"
cmake -S "$src\wxWidgets-3.3.3" -B "$deps\build\wx" -G "Ninja Multi-Config" `
  -DCMAKE_CONFIGURATION_TYPES="Debug;Release" -DwxBUILD_SHARED=OFF -DwxBUILD_SAMPLES=OFF `
  -DwxBUILD_TESTS=OFF -DwxBUILD_DEMOS=OFF -DwxBUILD_BENCHMARKS=OFF -DwxUSE_WEBVIEW=OFF `
  -DwxUSE_MEDIACTRL=OFF -DwxBUILD_INSTALL=ON -DCMAKE_INSTALL_PREFIX="$deps\wx"
foreach ($c in 'Release', 'Debug') {
  cmake --build "$deps\build\wx" --config $c
  cmake --install "$deps\build\wx" --config $c
}
```

### Rubber Band Library (static, Debug and Release)

The wrapper in `cmake\rubberband` builds the library from its official single-file source:

```powershell
cmake -S cmake\rubberband -B "$deps\build\rubberband" -G "Ninja Multi-Config" `
  -DCMAKE_CONFIGURATION_TYPES="Debug;Release" -DRB_SRC="$src\rubberband-4.0.0" `
  -DCMAKE_INSTALL_PREFIX="$deps\rubberband"
foreach ($c in 'Release', 'Debug') {
  cmake --build "$deps\build\rubberband" --config $c
  cmake --install "$deps\build\rubberband" --config $c
}
```

### miniaudio

Copy `miniaudio.h` from the 0.11.25 release to `$deps\miniaudio\miniaudio.h`.

### ONNX Runtime with DirectML

Download both NuGet packages (a `.nupkg` is a zip file) and copy from them:

| From | To |
|---|---|
| `Microsoft.ML.OnnxRuntime.DirectML`: `build\native\include\*.h` | `$deps\onnxruntime\include\` |
| `Microsoft.ML.OnnxRuntime.DirectML`: `runtimes\win-x64\native\onnxruntime.lib` | `$deps\onnxruntime\lib\` |
| `Microsoft.ML.OnnxRuntime.DirectML`: `runtimes\win-x64\native\*.dll` | `$deps\onnxruntime\bin\` |
| `Microsoft.AI.DirectML`: `bin\x64-win\DirectML.dll` | `$deps\onnxruntime\bin\` |
| `LICENSE`, `ThirdPartyNotices.txt` and the DirectML license (as `DirectML-LICENSE.txt`) | `$deps\onnxruntime\` |

Without ONNX Runtime RiffRider still builds and runs, but stem separation is unavailable (CMake prints a
warning).

When the dependencies are installed you can delete `$deps\build`.

## 3. Build

```powershell
. .\tools\devenv.ps1
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The result is `build\riffrider.exe`, with the ONNX Runtime DLLs and the `models` folder copied next to it. Run
it from there. A clean Release build takes under a minute.

For a Debug build use a separate folder:

```powershell
cmake -S . -B build-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build-debug
```

## 4. Test

```powershell
cd build
ctest --output-on-failure
```

This runs the American-English and name checks over the sources and the app's settings and file self-tests.
The larger interaction self-tests drive the real window with synthetic input; run them with a song and a
private settings file, so your own settings are never touched:

```powershell
$env:RIFFRIDER_CACHE = "$env:TEMP\riffrider-test-cache"
foreach ($t in 'loop', 'wave', 'edit', 'isolate') {
  .\tools\run-headless.ps1 --load <song.mp3> --settings "$env:TEMP\rr-test.json" `
    --exit-after 300 "--$t-selftest"
}
```

Each prints its passed and failed checks and exits with 0 when everything passed.

### Memory-safety builds

Two CMake options guard against reading or writing outside a buffer:

- `RIFFRIDER_STL_HARDENING` (on by default): the standard library checks every `vector`, `string` and `span`
  index in release builds too. A wrong index stops the app at once instead of touching other memory. Turn it
  off with `-DRIFFRIDER_STL_HARDENING=OFF` only to compare speed.
- `RIFFRIDER_ASAN` (off by default): builds with AddressSanitizer, which reports heap, stack and global
  overflows and use-after-free where they happen. It is a test build, several times slower, never a release:

```powershell
cmake -S . -B build-asan -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DRIFFRIDER_ASAN=ON
cmake --build build-asan
$env:RM_EXE = "build-asan\riffrider.exe"     # then run the self-tests above
```

Run the sanitizer build from a shell set up by `tools\devenv.ps1`, so the sanitizer's runtime DLL is found. A report starts
with `ERROR: AddressSanitizer` in the log and the app exits with a nonzero code.

A third option is for development convenience only:

- `RIFFRIDER_DEV_PATHS` (off by default): compiles this machine's dependency and source folders into the
  executable as fallbacks, so a developer build finds an already downloaded model checkpoint under
  `<deps>\models` without `RIFFRIDER_DEPS` being set. Leave it off for anything you give to others: a release
  executable holds no build-machine path. With it off, set the `RIFFRIDER_DEPS` environment variable
  (`tools\devenv.ps1` does) to get the same behavior.

## 5. Package

```powershell
cd build
cpack
```

This writes `build\RiffRider-<version>-Windows-x64.zip` and its checksum `RiffRider-<version>-Windows-x64.zip.sha256`
(publish both, so a download can be checked with `Get-FileHash`). The zip holds `riffrider.exe`, the ONNX Runtime and DirectML DLLs,
the Visual C++ runtime, the `models` folder (model graphs only; the app downloads the weights on first use),
`README.txt`, `UserGuide.html`, `LICENSE.txt`, `NOTICE.txt` and the `licenses` folder. The version comes from
`project(... VERSION ...)` in `CMakeLists.txt`; `-DRIFFRIDER_RELEASE_TAG=beta1` adds a suffix to the file name.

## Notes

- The application contains no Python. Python scripts under `src\*\eval` and `src\stems\export` are
  development tools for measurements and are never built or shipped.
- The command-line options used for headless runs, tests and screenshots are defined in each module's
  `*Cli.cpp` file under `src`; `tools\run-headless.ps1` runs the app with them and prints its log.
