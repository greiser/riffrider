RiffRider - beta
================

RiffRider helps guitar players learn songs by ear: load a song, zoom into the
waveform, loop any passage exactly, slow it down without changing the pitch,
isolate the guitar, and split the song into stems (guitar, vocals, drums,
bass, piano/keys, other).

Thank you for testing it. This is a pre-release build; expect rough edges.


Requirements
------------
- Windows 10 or 11, 64-bit.
- About 2 GB of free disk space for the stem-separation model and cached stems.
- An internet connection the first time you split a song into stems.


Install and run
---------------
1. Unzip this folder anywhere you like (for example, your Desktop). Keep all
   files together; the app needs the DLLs and the "models" folder next to it.
2. Double-click riffrider.exe.
3. This beta is not code-signed, so Windows may show "Windows protected your
   PC". Click "More info", then "Run anyway".

Nothing is installed system-wide. To remove RiffRider, delete this folder and
the data folder listed below.


Getting started
---------------
- Open a song with "Open song" or drag an audio file onto the window.
  WAV, MP3 and FLAC open directly.
- Drag across the waveform to set a loop, or type exact start and end times
  in the Loop Range panel.
- Change the speed (pitch is kept) and the pitch at the bottom right.
- "Isolate solo" turns down everything outside a frequency band so a guitar
  solo stands out. "Fit to the solo" picks a band from the current loop.
- The Stems tab splits a song into stems once; after that the stems load
  instantly. Use "Guitar only" or "Play along" (everything but the guitar).
- Press ? in the app to see every keyboard shortcut.


Good to know
------------
- First stem split: the app downloads the separation model (about 700 MB) and
  then splits the song. On a typical laptop CPU a 4-minute song takes roughly
  12 to 20 minutes. Each song is split only once.
- Your data (saved loops and sections, cached stems, downloaded models,
  settings) is stored in %LOCALAPPDATA%\RiffRider.
- Optional: other formats (OGG, M4A/AAC and more) and MP3 export need ffmpeg.
  If ffmpeg is installed and on your PATH, RiffRider uses it automatically.
- Edits are not written to your original file unless you choose Save; Save
  asks before overwriting and keeps a backup by default.


Reporting problems
------------------
Please send:
- what you did, step by step, and what you expected to happen;
- a screenshot if something looks wrong;
- the audio file format and length, and your Windows version.

Known limitations in this beta:
- Stem separation runs on the CPU and is slow on most machines.
- "Fit to the solo" works best after the song has been split into stems once;
  before that its suggestions are weaker.
- When a count-in starts in the middle of a bar, its accent falls on the first
  click rather than on the song's real downbeat. Turning on "Start on the
  nearest bar line" avoids this.


Licenses
--------
See NOTICE.txt and the "licenses" folder for the third-party components
included in this package and their licenses.
