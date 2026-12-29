RiffRider 1.0.3
===============

RiffRider helps guitar players learn songs by ear: load a song, zoom into the
waveform, loop any passage exactly, slow it down without changing the pitch,
tune into any sound in the mix, and split the song into stems (guitar, vocals, drums,
bass, piano/keys, other).

The full user guide is UserGuide.html in this folder (also Help > User Guide
in the app).


Requirements
------------
- Windows 10 or 11, 64-bit.
- About 2 GB of free disk space for the stem-separation model and cached stems.
- An internet connection the first time you split a song into stems.
- Optional: ffmpeg, for more file types and MP3 export. It is NOT included
  in this folder; see the next section.


ffmpeg (optional, not included)
-------------------------------
RiffRider opens WAV, MP3 and FLAC and writes WAV and FLAC on its own. Two
things need ffmpeg, a free audio tool that is a separate download:
- opening other file types (OGG, M4A/AAC, Opus, AIFF, WMA);
- writing MP3 files (Save As, Export and stem export).
Without ffmpeg everything else works.

To get ffmpeg, do one of these:
- With winget (easiest): open the Start menu, type cmd and press Enter.
  Then type this and press Enter:
      winget install Gyan.FFmpeg
- By hand: go to https://ffmpeg.org/download.html, choose Windows and
  download a build (an "essentials" build is enough). Unzip it and copy
  ffmpeg.exe from its "bin" folder into this folder, next to riffrider.exe.

Then close RiffRider and start it again. RiffRider finds ffmpeg next to
riffrider.exe or on your PATH and uses it automatically. If ffmpeg is
somewhere else, set the environment variable RIFFRIDER_FFMPEG to the full
path of ffmpeg.exe.


Install and run
---------------
1. Unzip this folder anywhere you like (for example, your Desktop). Keep all
   files together; the app needs the DLLs and the "models" folder next to it.
2. Double-click riffrider.exe.
3. RiffRider is not code-signed, so Windows may show "Windows protected your
   PC". Click "More info", then "Run anyway".

Nothing is installed system-wide. To remove RiffRider, delete this folder and
the data folder listed below.

When it starts, a small RiffRider window shows what is loading ("Loading 12
songs...", the song it is opening) with a progress bar. The main window
appears once it is complete: your song list, your panels as you left them,
and the song you had open when you last closed the app, ready to play, with
its row in view in the song list. A few things may still fill in where they
belong for a moment (the tempo, bars and song markers show a quiet "..." or
"detecting tempo..." until then). If the song you had open is gone, does not
open, or the settings could not be read, the window says so instead of
opening the song. Switching songs works the same way: the window keeps
showing the current song until the next one is complete, with a small
"Loading..." card when that takes more than a moment. To start without the
small loading window, run: riffrider.exe --no-splash


Getting started
---------------
- Open a song with "Open song" or drag an audio file onto the window.
  WAV, MP3 and FLAC open directly; other types need ffmpeg (see above).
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
  1:30.014-1:35.005". The tip of "Loop this" says the same, and turning
  the loop off while another part is highlighted shows a short note that L
  brings the loop back.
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
  finds the intro, verses, choruses, solo and so on; they start on a bar
  line (a change in the middle of a bar starts on its beat). Sections you edit or save are yours; detecting again never
  overwrites them. Nothing is detected until you ask. To delete sections,
  select one and click "Remove" (or press Del), or click "Clear all" above
  the Sections list.
- "Tune in" (the button at the right of the tool row, or I) lets you hear
  one sound out of the mix: a bass line, a keyboard voicing, a vocal
  harmony, a hi-hat pattern, a second guitar, anything. Its map shows the
  loop's sound (or, without a loop, the highlighted part or the whole song)
  by frequency, low to high from left to right, and stereo position, left
  at the top and right at the bottom; brighter is louder. The map only
  shows the sound: it does not guess where any instrument is, and Tune in
  never picks a range for you. When you open it, everything plays as
  before ("Whole sound: 20 Hz - 20 kHz").
  Tune into a sound the way you would turn a radio dial, while the loop
  plays:
  * Drag a box on the map around where you think the sound is. A flat drag
    (left to right only) takes the whole stereo width.
  * Drag inside the box to move it: its center sweeps through the
    frequencies and across the stereo field, and you hear it as you go.
    Drag an edge or a corner to make it wider or narrower. A click beside
    the box moves the box there; a double-click lets the whole sound
    through again.
  * The mouse wheel over the map moves the box a semitone (Shift: 5 cents,
    Ctrl: an octave); Alt + wheel makes it wider or narrower. Over the
    L / C / R labels the wheel moves the box left or right in the stereo
    field (Alt: wider or narrower there).
  * With the map clicked (it has the keyboard): Left / Right move the box a
    semitone (Shift 5 cents, Ctrl an octave), Alt + Left / Right or - / +
    make it narrower or wider, Up / Down move it in the stereo field,
    PageUp / PageDown widen or narrow it there, Backspace steps back, Home
    lets the whole sound through.
  * Or type the box: Low and High take Hz ("440", "1.2k") or notes ("A4",
    "C#3", "A4+20c"); Left and Right take stereo positions ("L40", "C",
    "R20"). Up / Down in a field step it.
  * Hold the right mouse button on the map to hear only the small spot
    under the pointer; let go to hear your box again.
  Above the map the readout gives the box's center (Hz and note), its width
  (semitones and Hz) and its stereo position and width, and, under it, the
  frequency, note and stereo position under the pointer. "Rest" sets how
  loud everything outside the box stays (0 to -60 dB), "Mute" silences it.
  "Step back" (or Backspace) returns to your box before the last change (a
  quick run of wheel or key steps counts as one change); "Whole sound" lets
  everything through again.
  Across the box's stereo range everything plays at full level right up to
  its top and bottom edges; the sound fades out just beyond them.
  A box keeps everything in its range, so other instruments playing the same
  notes in the same place stay in. With the song's stems you can choose what
  the box listens to: "Listen through" offers the Mix and every part the
  split found (Guitar, Bass, Drums, Vocals, Piano, Other). Tick a part (its
  "+") and the box narrows that part only, the map shows that part, and the
  rest of the song stays down by "Rest" (under that part, so even a quiet
  part stays on top). Tick more than one and they play together: a split
  does not always keep a sound in one part (keyboards, for example, can end
  up partly in Piano and partly in Other), so tick each part you hear it in
  and the box narrows their sum. A ticked part shows a check mark; click it
  again to take it out, or click "Mix" to go back to the whole mix. What
  plays is the parts as the split made them. Nothing switches by itself:
  the box listens to the mix until you tick a part.
  Without the stems the panel offers "Separate stems" (to hear one part by
  itself). A click starts the split right there (or, if the song is still
  being read, as soon as it is; the first time, the Stems tab opens, where
  the model is downloaded once); a click that cannot start says why. While
  it splits, the same place shows the progress and the time left, for
  example "Separating stems 42% · about 6 min left" ("estimating..." for the
  first few percent). The song keeps playing and looping meanwhile.
  "Cancel" stops the split and keeps nothing. When the split is done the
  parts appear under "Listen through" and a short note says so; what you
  hear does not change until you tick a part.
- "Refine" (next to "TUNE IN"; closed at first, and the app remembers
  whether you left it open) holds the extras: "Snap edges to notes" (off at
  first), "Keep octaves above" (your band one, two and three octaves up,
  softer: the octave overtones of the notes in it), "Fuller tone" (an octave
  below and above your band, softer), "Tune in on" (off: the untouched song,
  to compare), "Hear removed" (only what the box turns down, to check that
  nothing you want is outside it) and "Bigger map" (the map takes the
  waveform's room). In a short window (1280x720) the open Refine group stands
  beside the other controls, and the waveform stays.
- The Stems tab splits a song into stems once; after that the stems load
  instantly. Use "Guitar only" or "Play along" (everything but the guitar).
  A stem the split finds nothing for (for example no piano in a rock song)
  is not shown.
- "Mute L" and "Mute R" (under the waveform, or Shift+L / Shift+R) silence the
  left or right channel; click again to hear it. A muted channel's waveform
  is dimmed. Both channels play again each time the app starts.
- Press ? in the app to see every keyboard shortcut.


Good to know
------------
- First stem split: the app downloads the separation model (about 700 MB) and
  then splits the song. On a typical laptop CPU a 4-minute song takes roughly
  12 to 20 minutes. Each song is split only once.
- Your data (saved loops and sections, cached stems, downloaded models,
  settings) is stored in %LOCALAPPDATA%\RiffRider.
- Other formats (OGG, M4A/AAC and more) and MP3 export need ffmpeg, which is
  not included. See "ffmpeg (optional, not included)" near the top.
- Edits are not written to your original file unless you choose Save; Save
  asks before overwriting and keeps a backup by default.


Reporting problems
------------------
Please send:
- what you did, step by step, and what you expected to happen;
- a screenshot if something looks wrong;
- the audio file format and length, and your Windows version.

Known limitations:
- Stem separation runs on the CPU and is slow on most machines.
- Tune in turns down what is outside the box; it cannot pull apart two sounds
  in the same box (the same notes in the same stereo place). Listening through
  a separated part helps there, and that part is only as clean as the
  separation: a little of the rest of the song can remain in it.
- What you change in Tune in (the box, by mouse, wheel, keys or typing) is
  heard almost at once: on our test laptop about 10-30 ms after the wheel
  notch or key press. Changing the speed, the
  pitch or the part you listen through still takes a moment (about 0.2 s):
  the playback path keeps a short buffer so it never stutters.

Licenses
--------
RiffRider is free software under the GNU General Public License, version 3
or later (LICENSE.txt). Source code: https://github.com/greiser/riffrider
See NOTICE.txt and the "licenses" folder for the third-party components
included in this package and their licenses.
