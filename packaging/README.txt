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
- Every song you open is added to the song list on the left; click a song
  (or press Alt+Up / Alt+Down) to switch. Each song keeps its own loop,
  sections, zoom, speed, pitch and position. Ctrl+B hides or shows the list.
- File > Open Recent lists the songs you opened lately.
- Drag across the waveform to highlight a part, then click "Loop this" on
  the highlight (loops it and plays it) or press L (or click the Loop
  button) to loop exactly that part.
- While the loop is on, dragging a new part on the waveform moves the loop
  there at once, also while it plays (a short note says so). Hold Ctrl
  while dragging to highlight a part without moving the loop, for example
  to cut or copy it.
- Drag the loop's edges (on the waveform or the handles on the time ruler)
  to resize it, and drag the loop's bar on the time ruler or the bar ruler
  to move the whole loop (a short loop gets a wider grip there, so it is
  easy to hit); the pointer shows a resize or move arrow where you can grab.
  Edges snap to bars and beats when Snap is on (hold Alt to move freely);
  an edge always follows a small drag and is never pulled back to where it
  started.
- L turns the loop off and on. A loop that is off is not drawn, so the
  waveform looks as usual; press L again to bring it back. A part you
  highlighted with Ctrl+drag while the loop was on stays highlighted and
  never replaces the loop (a short note says so); click "Loop this" on it
  to loop it. Only a part you highlight while the loop is off becomes the
  loop when you press L.
- Not sure what L will do? Rest the pointer on the Loop button: its tip
  says what a click (or L) does right now, with the times, for example
  "bring back the loop 1:00.071-1:03.952" or "loop exactly your highlight
  1:30.014-1:35.005". The tips of "Loop this" and of the waveform say the
  same, and turning the loop off while another part is highlighted shows
  a short note that L brings the loop back.
- For exact start and end times and the list of sections, open the Loop &
  sections panel (button at the top right, or Ctrl+R); it starts hidden to
  give the waveform room.
- To remove the loop, click "Clear loop" in the Loop & sections panel,
  press Esc, or use Playback > Clear Loop.
- Focus mode (the Focus button, View > Focus Mode, or F11) hides the panels
  and toolbars so the waveform gets the window, while play, loop, position,
  speed and pitch stay. The strip at the left edge brings back one piece at
  a time; press F11 again to get your previous layout back.
- Change the speed (pitch is kept) and the pitch at the bottom right.
- The metronome button (or C) turns on a count-in before playback. The clicks
  are the song's own beats leading up to where you start, at your practice
  speed, with beat 1 of each bar of the song accented, so starting on beat 3
  in 4/4 counts "3 4 1 2". The music comes in exactly where you start, also
  between two beats: the beat you start in is clicked too, unless you start
  less than 50 ms of the song after it (the same at every speed up to 125%).
  "Start on the nearest bar line" in its settings moves a start in the
  middle of a bar to the closest downbeat instead.
- Mark your own song sections: loop a part and press M (Save as section),
  then double-click its name to rename it. If you'd like a head start,
  "Detect sections" (above the bar ruler, or Playback > Detect Sections)
  finds the intro, verses, choruses, solo and so on; they always start on a
  bar line. Sections you edit or save are yours; detecting again never
  overwrites them. Nothing is detected until you ask. To delete sections,
  select one and click "Remove" (or press Del), or click "Clear all" above
  the Sections list.
- "Isolate solo" turns down everything outside a region so a guitar solo
  stands out. Its map shows the loop by frequency (left to right) and stereo
  position (top = left, bottom = right), with the likely guitar in amber.
  When you open it, the app puts box 1, its best box, on as soon as the map
  is ready ("Box 1 is on"): press Play to hear it. The panel gives its edges
  in Hz and stereo position, about how much it isolates and what an octave
  wider would cost. Box 1 is often narrow on purpose, and a narrow box can
  still sound full, so hear it as it is before widening it. "Keep box 1"
  keeps it and shows its edges; if you switch Isolate off while the map
  guides, box 1 is not put on again ("Use box 1" does it). You can also drag a box on
  the map; you hear it live while dragging, and a readout shows roughly how
  much it isolates and how much of the guitar it keeps. The numbers on the
  panel and in the readout are estimates and can be about 4 dB off, so
  trust your ears. If you widen box 1
  (or a box you picked or drew) so far that it lets the band back in, the
  map says so at once, also when you widen it a little at a time; "Step
  back" (or Backspace) returns to that box, "Keep wider" keeps your wider
  box. "Presets, Hz"
  shows the presets and the Low / High fields instead of the suggestion.
  "Bigger map" enlarges the map, and "Hear removed" plays only what the box
  takes away.
- "Fit to the solo" picks a band from the current loop, "Played notes" puts
  the band on the notes the guitar plays, and "Keep harmonics" keeps more of
  the guitar's tone.
- The Stems tab splits a song into stems once; after that the stems load
  instantly. Use "Guitar only" or "Play along" (everything but the guitar).
  A stem the split finds nothing for (for example no piano in a rock song)
  is not shown.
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
- "Fit to the solo" is a little stronger after the song has been split into
  stems once. On some songs it picks a narrow, thin-sounding band of
  overtones; use "Played notes" or drag the band's handles instead.
- The isolation map's numbers (the readout, box 1's description and the
  widening warning) are estimates and can be off by several dB. The warning
  can show for a wider box that in fact sounds about as isolated, and on a
  few songs it misses a small widening that does let the band back in.


Licenses
--------
See NOTICE.txt and the "licenses" folder for the third-party components
included in this package and their licenses.
