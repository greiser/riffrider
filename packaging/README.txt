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
  position (top = left, bottom = right).
  When the song has been split into stems (the Stems tab, once), opening
  Isolate plays the whole guitar from its separated stem: press Play and you
  hear the guitar with the rest of the band turned down ("Rest" sets how
  far). Nothing needs clicking first. The map then shows the separated
  guitar itself. Drag a box on it to narrow the guitar to the frequencies
  and the part of the stereo image you choose; the readout says how much of
  the separated guitar your box keeps, measured on the stem through your
  box (it says "measuring..." for a moment while you drag). "Step back" in
  the panel's status card (or Backspace) returns to the box before, and from
  your first box to the whole guitar. A drag that starts on the top
  or bottom row of the full map moves only that edge up or down, even if
  you also move sideways, and stops before the box would lose most of the
  guitar; to draw a box that reaches the top or bottom, start it inside the
  map and drag towards the edge. With the whole guitar on, "Hear removed"
  plays the band without the separated guitar, and the panel says so.
  Without the stems the map shows the built-in analysis's idea of where the
  guitar is in amber and puts box 1, a suggestion from the mix, on as soon as
  the map is ready ("Box 1 is on"). Box 1 is a box over the guitar's whole
  register (its low edge between about 100 and 400 Hz, its top between 1.5
  and 5 kHz), the one whose guess the app can stand behind best (see the
  range below), so it lifts the guitar only a few dB, and on some songs not
  at all. A box then keeps everything in its range, the band too. The
  panel's status card says so ("Now a guess from the mix") and that a clean
  guitar needs the stems separated, with one
  button, "Separate stems": it splits the song right there (or, the first
  time, opens the Stems tab, where the model is downloaded once), and when it
  is done Isolate switches to the whole guitar from its stem by itself, your
  loop kept. While it splits, the same place shows the progress and the time
  left, for example "Separating stems 42%" and "about 6 min left" ("estimating..."
  for the first few percent; the time left is measured from how fast this
  split goes, so it settles after a minute or two). The song keeps playing
  and looping meanwhile. "Cancel" beside it stops the split: nothing is kept,
  and the panel offers "Separate stems" again.
  You can also drag a box on the map; you hear it live while dragging (while
  box 1 is still the app's suggestion, any drag draws your own box, even one
  that starts on box 1's edge; once you pick box 1 by its number, its edges
  can be dragged). For
  box 1 and for a box you draw, the readout gives a RANGE, for example "Lifts
  the guitar over the rest by about +3 to +11 dB": how much louder the guitar
  gets against the rest of the band than in the plain song. It is a guess
  from the mix, so it is a range, not one number. It was set on 29 pieces of
  10 songs and then checked on 13 other excerpts (10 of them other parts of
  those same songs, 3 from other songs). Boxes over the guitar's whole
  register (like box 1, and like most boxes players draw) get a range set
  for them, a little higher at the top, because the guitar is often louder
  there than the guess says. In that check: box 1 held the true value on
  13 of the 13 excerpts and 27 of the 29 pieces; the boxes players
  drew in an earlier test on 13 of 13; boxes drawn at random on about
  97 in 100. A typical range is about 10 dB from end to end. Where the
  range would be wider than 14 dB the readout says the mix does not allow a
  useful guess and shows no number. The range is for the default settings
  (Rest -40 dB, Fuller tone and Overtones off).
  If you widen box 1 (or a box you picked or drew) a lot, the map says so at
  once; "Step back" (or Backspace) returns to that box, "Keep wider" keeps
  your wider box.
- Everything else is in "Refine" (the button next to "ISOLATE SOLO";
  closed at first, and the app remembers whether you left it open), under
  three headings:
  SHAPE THE BOX: "Fit the band to the solo" picks a band from the current
  loop; "Lowest to highest note" and "Only the played notes" (after a fit)
  put the band on the notes the guitar plays; the presets "Solo range",
  "Chord range", "Bass range", "Vocal range"; the Low / High fields in Hz
  and "Snap edges to notes".
  SOUND: "Rest of the band" (how quiet everything outside the box is) and
  "Mute it"; "Fuller tone: add an octave around the box"; "Overtones: add
  the notes' overtones"; "Narrow by left / right position"; and, with the
  stems, "Guitar from its separated stem".
  LISTEN AND VIEW: "Hear what the box removes", "Mark louder sounds" (what
  is louder in this loop than in the rest of the song), "Bigger map",
  "Isolate on" (off: the untouched song, to compare) and Map / Spectrum.
  In a short window (1280x720) the open Refine group takes the waveform's
  place until you close it.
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
  overtones; use "Only the played notes" or drag the band's handles instead.
- Without the stems the range for a box is wide (about 10 dB from end to
  end for a typical box, 11 to 12 dB for a box over the whole register)
  because the guess from the mix is often off by a few dB, and a few boxes
  in 100 still fall outside it, most often a small box on a solo where the
  guitar is even louder than the range says; for a clean, measured result
  split the song into stems.
- Without the stems, box 1 and the amber on the map are guesses from the
  mix, and a box cannot keep the guitar apart from the other parts playing
  in its range: split the song into stems for a clean guitar. The widening
  note is based on that guess too: it can show for a wider box that in fact
  sounds about as isolated, and on a few songs it misses a small widening.
- With the stems, the guitar is only as clean as the separation: a little of
  the band can remain, and the separated stem holds every guitar in the
  song; a box narrows it by frequency and stereo position only, so guitars
  that play in the same register and the same place in the stereo image
  cannot be told apart.

Licenses
--------
See NOTICE.txt and the "licenses" folder for the third-party components
included in this package and their licenses.
