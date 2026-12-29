# Changelog

## 1.0.3 - 2026-12-29

- ffmpeg opens a song as an audio file only (`-format_whitelist`): a playlist or script file with a song's file
  extension (HLS, concat) is refused and can no longer make ffmpeg read other files, on this computer or on a
  network share.
- The 6-hour limit also covers files read through ffmpeg: a file refused as too long is not handed to ffmpeg,
  and the decoded copy ffmpeg writes ends just past the limit.

## 1.0.2 - 2026-12-29

- The executable no longer contains the source folder paths of the machine that built wxWidgets and the app
  (the library and the app are compiled with the file names in assert texts stored relative to their folders).
- Security hardening after a source review:
  - "Show in folder" and "Show folder" open the folder through the Windows shell directly. No program is started
    by its bare name any more, and a folder is always opened as a folder (never a program of the same name
    beside it).
  - Libraries named without a path (ONNX Runtime, DirectML, system libraries) are loaded from the app's folder
    or the system folder only, never from the current folder or `PATH`.
  - Loading a song: the length a file's header claims is no longer trusted when memory is set aside, a file that
    decodes to more than 6 hours is refused, and running out of memory while loading gives an error message
    instead of ending the app.
  - ffmpeg reads local files only (`-protocol_whitelist file`): a playlist or container that points to a network
    address is not followed. Paths are passed to ffmpeg as quoted single arguments, and intermediate files go to
    a temp folder of their own.
  - The model download stops when the server sends more data than the model has.
  - The model checkpoint reader, the saved loop/section files and the stem cache's manifest check sizes, counts
    and names they read (they were only ever given the app's own files).
  - The executable is built with Control Flow Guard and marked compatible with hardware shadow stacks (CET).
  - `cpack` writes a SHA-256 file next to the release zip.

## 1.0.1 - 2026-12-29

- Detect sections: section starts are found by a small neural network that listens to the whole song (compiled
  into the app, runs locally in under a second, nothing downloaded). Measured against hand-marked sections,
  starts within half a second of the marked change rose from 32% to 41% (F-measure) on live recordings; on 114
  studio pop and rock test songs the network alone reaches 61%. The bar ruler's first beat of the bar also
  follows the network. A change in the middle of a bar now starts on its beat instead of the nearest bar line.
- Security: ffmpeg is now started only from a full path: the file `RIFFRIDER_FFMPEG` names, the RiffRider
  folder, or a folder on `PATH`. Before, a file named `ffmpeg.exe` in the folder the app was started from (for
  example next to a downloaded song) could be run instead. `ffmpeg.exe` placed next to `riffrider.exe` is now
  found without any setup.
- Security: the standard library's bounds checks are on in release builds, so a wrong index stops the app
  instead of touching other memory.
- The executable no longer contains folder paths of the machine it was built on, and never looks for model
  files outside its own folder and its data folder.
- The guides say clearly that ffmpeg is not included and how to get it.

## 1.0.0 - 2026-12-04

First public release.

- Practice view: waveform, split and spectrum views; detected tempo, bars, time signature and song sections;
  loops set by dragging, by bars or by typing exact times; count-in; practice trainer.
- Speed 25% to 200% with the pitch kept, and pitch shift with cents.
- Tune in: hear one sound out of the mix by framing it on a map of pitch and stereo position.
- Stems: native six-stem separation (guitar, vocals, drums, bass, piano/keys, other), stem mixer and stem
  export.
- Audio editing with undo and history; save and export as WAV, FLAC or MP3.
- Song list with per-song loops, sections, zoom, speed, pitch and position.
- Mute L / Mute R (Shift+L / Shift+R).
- Focus mode, keyboard shortcuts for everything, and a complete user guide.
