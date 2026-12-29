# Changelog

## Unreleased

- The executable no longer contains the source folder paths of the machine that built wxWidgets and the app
  (the library and the app are compiled with the file names in assert texts stored relative to their folders).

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
