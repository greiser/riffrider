<p align="center"><img src="docs/images/icon.png" width="112" alt=""></p>

<h1 align="center">RiffRider</h1>

<p align="center"><b>Learn any part of any song by ear.</b><br>
Loop it to the sample, slow it down without changing the pitch, tune into one sound in the mix,<br>
or split the song into guitar, vocals, drums, bass, keys and the rest.</p>

<p align="center">
  <a href="https://github.com/greiser/riffrider/releases/latest"><b>Download for Windows</b></a> ·
  <a href="docs/USER_GUIDE.md">User guide</a> ·
  <a href="docs/BUILDING.md">Build from source</a>
</p>

<p align="center"><img src="docs/images/main.png" alt="RiffRider with a song loaded: song list, waveform with bars and sections, an eight-bar loop and the Loop and sections panel"></p>

RiffRider is a practice tool for musicians who learn from recordings, built first for guitar players. Open a
song and it finds the tempo, the bars and the song's sections, so you can loop "the second chorus" or "bars
33 to 40" in one move, slow it to 70%, and play along until you have it. It is a native Windows app written in
C++, so it stays responsive and keeps playing smoothly while you drag, zoom and change the speed, and it
works offline.

## Features

**Loop exactly what you want to learn**
- Drag across the waveform or the bar ruler to loop a passage; edges snap to bars and beats, or set them to
  the sample by typing times, bars or sample numbers.
- Tempo, bars and time signature are detected when a song opens. **Detect sections** marks the intro,
  verses, choruses and solo, on bar lines; save your own sections with <kbd>M</kbd>.
- A count-in plays the song's own beats leading into your start, at your practice speed.
- The practice trainer raises the speed step by step as you repeat a loop, up to the tempo you set.

**Slow down, transpose, focus**
- Speed from 25% to 200% with the pitch kept (Rubber Band R3 engine); pitch ±12 semitones with cents.
- Mute the left or right channel (<kbd>Shift+L</kbd> / <kbd>Shift+R</kbd>) for recordings with guitars panned
  hard.
- Focus mode gives the waveform the whole window while play, loop, speed and pitch stay at hand.

**See the notes**
- Waveform, split and spectrum views. The spectrum shows the notes on a piano scale, so you can read a
  bass line or a chord voicing off the screen.

<p align="center"><img src="docs/images/spectrum.png" width="49%" alt="Spectrum view of a loop with a note scale">
<img src="docs/images/focus.png" width="49%" alt="Focus mode: the waveform takes the whole window"></p>

**Tune in: hear one sound out of the mix**
- A map of the sound shows the loop by pitch (left to right) and stereo position (top to bottom). Drag a
  box around a bass line, a keyboard voicing or a second guitar and hear just that, live, while the loop
  plays; move the box like a radio dial until the part pops out.
- Type exact edges as frequencies or notes (`A4`, `C#3+20c`), and choose how far the rest of the mix stays
  down.

<p align="center"><img src="docs/images/tunein.png" alt="Tune in: a box on the sound map picks out a range of pitches on the left side of the stereo field"></p>

**Split a song into stems**
- One click separates a song into guitar, vocals, drums, bass, piano/keys and other, with a BS-RoFormer
  model running natively on ONNX Runtime, on your own computer. Each song is split once; after that its
  stems load instantly.
- **Guitar only**, **Play along** (everything but the guitar), or your own mix with volume, pan, mute and solo
  per stem. Export stems as WAV, FLAC or MP3, at the original or your practice speed.

<p align="center"><img src="docs/images/stems.png" alt="The Stems tab: guitar, vocals, drums, bass and other, each with volume, pan, mute and solo, and quick mixes such as Guitar only and Play along"></p>

**Edit and save**
- Cut, copy, paste, crop, silence, amplify, normalize and fade, with full undo and a history panel. Save the
  song, or export the whole song or a selection as WAV, FLAC or MP3.

**Made for practice**
- A song list that remembers every song's loop, sections, zoom, speed, pitch and position.
- Keyboard shortcuts for everything; press <kbd>?</kbd> in the app to see them all.
- Your files are never changed unless you choose **Save**, and Save keeps a backup.

The [user guide](docs/USER_GUIDE.md) describes every feature, with screenshots.

## Install

1. Download `RiffRider-1.0.3-Windows-x64.zip` from the
   [latest release](https://github.com/greiser/riffrider/releases/latest).
2. Unzip it anywhere and run `riffrider.exe`. Nothing is installed system-wide.
3. RiffRider is not code-signed yet, so Windows may show "Windows protected your PC": click **More info**,
   then **Run anyway**.

Requirements: Windows 10 or 11, 64-bit. The first stem split downloads the separation model (about 700 MB)
once.

### ffmpeg (optional, not included)

WAV, MP3 and FLAC open directly, and WAV and FLAC export is built in. Opening other file types (OGG, M4A/AAC,
Opus, AIFF, WMA) and exporting MP3 need [ffmpeg](https://ffmpeg.org/), which is **not part of the zip**. To
get it, do one of these, then restart RiffRider:

- Run `winget install Gyan.FFmpeg` in a command window, or
- download a Windows build from [ffmpeg.org/download.html](https://ffmpeg.org/download.html), unzip it, and
  copy `bin\ffmpeg.exe` into the RiffRider folder next to `riffrider.exe`.

RiffRider finds ffmpeg next to `riffrider.exe` or on your `PATH` automatically. To use a copy somewhere else,
set the `RIFFRIDER_FFMPEG` environment variable to the full path of `ffmpeg.exe`.

## Building from source

Windows, Visual Studio 2026, CMake and Ninja. See [docs/BUILDING.md](docs/BUILDING.md) for the dependencies
(wxWidgets, Rubber Band, miniaudio, ONNX Runtime) and the exact commands. In short:

```powershell
. .\tools\devenv.ps1                                     # Visual Studio x64 environment
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build                                      # build\riffrider.exe
cd build; ctest; cpack                                   # tests, then the release zip
```

## Repository layout

| Path | Contents |
|---|---|
| `src/app` | Application start-up, main window, menus, command line |
| `src/audio` | Decoding, the playback engine and the real-time output path |
| `src/waveform` | Waveform and spectrum views |
| `src/loop` | Loops, the bar grid, tempo and section detection, the practice trainer |
| `src/stretch` | Speed and pitch (Rubber Band) |
| `src/countin` | Count-in |
| `src/isolate` | Tune in: the sound map and the box filter |
| `src/stems` | Stem separation (ONNX Runtime), the stem mixer and stem export |
| `src/edit` | Audio editing, undo, save and export |
| `src/library` | The song list and per-song state |
| `src/ui` | Theme, controls and shared UI pieces |
| `tools` | Build environment, headless runner, checks, icon generator |
| `cmake` | Dependency lookup and the Rubber Band build wrapper |
| `docs` | User guide (Markdown with screenshots, and the HTML copy shipped in the zip), build guide, end-user README and notices |
| `resources` | Application icon and Windows resources |

## License

RiffRider is free software, released under the [GNU General Public License v3.0 or later](LICENSE). The
third-party components it includes and their licenses are listed in [docs/NOTICE.txt](docs/NOTICE.txt). The
stem-separation model weights are not part of RiffRider; the app downloads them from their public source on
first use (see `src/stems/MODELS.md`).

The song in the screenshots is "Bad Sign" by Brad Sucks, licensed under
[CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/).
