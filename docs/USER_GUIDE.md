# RiffRider User Guide

*Version 1.0.3. The same guide ships with the app as `UserGuide.html` (Help > User Guide).*

RiffRider helps you learn songs by ear. Open a song, zoom in on the part you want, loop it exactly, slow it down without changing the pitch, pick one sound out of the mix, and split the song into stems.

## Welcome

RiffRider is built for practicing with recordings, mostly by guitar players. These are the things it does most often:

- **Loop any passage exactly** and play it over and over, with an optional count-in before each pass.
- **Slow it down** to 25% without changing the pitch, or speed it up to 200%. A trainer can raise the speed for you as you go.
- **Change the pitch** by semitones and cents, for example to play along with a song tuned to E♭ or D.
- **See the music** as a waveform or a spectrum that shows the notes, with bars, beats and sections marked.
- **Tune in** to one sound in the mix (a bass line, a keyboard voicing, a second guitar) by framing it on a map of the sound.
- **Split a song into stems** (guitar, vocals, drums, bass, piano/keys, other) and mix them: play just the guitar, or play along with everything but the guitar.
- **Edit audio**: cut, copy, paste, change the level and fade, then save or export.

Press <kbd>?</kbd> or <kbd>F1</kbd> in the app at any time to see every keyboard shortcut.

## Install and start

### Requirements

- Windows 10 or 11, 64-bit.
- About 2 GB of free disk space for the stem-separation model and the stems it makes.
- An internet connection the first time you split a song into stems (to download the model).
- Optional: **ffmpeg**, for more file types and for MP3 export. It is not included in the RiffRider folder; see [ffmpeg](#ffmpeg-optional) below.

### ffmpeg (optional)

RiffRider opens WAV, MP3 and FLAC files and writes WAV and FLAC files on its own. Two things need **ffmpeg**, a free audio tool that is not part of the RiffRider download:

- Opening other file types: OGG, M4A/AAC, Opus, AIFF and WMA.
- Writing MP3 files (**Save As...**, **Export...** and stem export).

Without ffmpeg, everything else works; those files do not open, and the MP3 choice in the save and export windows says that it needs ffmpeg.

To get ffmpeg, do one of these:

- **With winget (easiest).** Open the Start menu, type <kbd>cmd</kbd> and press <kbd>Enter</kbd>. Type <kbd>winget install Gyan.FFmpeg</kbd> and press <kbd>Enter</kbd>.
- **By hand.** Go to [ffmpeg.org/download.html](https://ffmpeg.org/download.html), choose **Windows**, and download a build (an "essentials" build is enough). Unzip it and copy **ffmpeg.exe** from its **bin** folder into the RiffRider folder, next to **riffrider.exe**.

Then close RiffRider and start it again. RiffRider finds ffmpeg next to **riffrider.exe** or on your PATH and uses it automatically; there is nothing to set up in the app.

> **Tip:** To check a winget install, open a new command window and run <kbd>ffmpeg -version</kbd>. If ffmpeg is somewhere else, set the environment variable <kbd>RIFFRIDER_FFMPEG</kbd> to the full path of **ffmpeg.exe**.

### Install

1. Unzip the RiffRider folder anywhere you like, for example on your Desktop. Keep all its files together: the app needs the files and the **models** folder next to it.
2. Double-click **riffrider.exe**.
3. RiffRider is not code-signed, so Windows may show "Windows protected your PC". Click **More info**, then **Run anyway**.

Nothing is installed system-wide. To remove RiffRider, delete its folder and the data folder described in [Your data and settings](#your-data-and-settings).

### Starting up

A small RiffRider window shows what is loading, with a progress bar. The main window appears when it is complete, with your song list, your panels as you left them, and the song you had open last time, ready to play. A few details, such as the tempo and bar numbers, may fill in a moment later; they show "..." until then. If the last song is missing or cannot be opened, the window says so instead.

> **Tip:** To start without the small loading window, run <kbd>riffrider.exe --no-splash</kbd>.

## A quick tour

![The main window: song list, waveform with bars and sections, a loop, and the Loop & sections panel](images/main.png)

The main window has two views, **Practice** and **Stems**, switched at the top left (<kbd>Ctrl+1</kbd> / <kbd>Ctrl+2</kbd>). The Practice view, from top to bottom:

| Area | What it is for |
|---|---|
| Top bar | The song's name, length, tempo, time signature and bar count; buttons for **Loop & sections**, **Focus**, the keyboard sheet and **Open song**. |
| Song list (left) | Every song you have opened. Click one to switch. |
| Tool row | Edit tools (cut, copy, paste, delete, crop), undo / redo, **History**, **Amplify**, **Normalize**, fades, **Loop it**, **Link**, **Save audio**, **Split into stems** and **Tune in**. A note says whether edits and effects apply to the selection or the whole song. |
| Bar ruler | Bar numbers, song sections and the loop. Drag here to make a loop. |
| Overview | The whole song in one strip, with a box showing the part you are zoomed in on. |
| Time ruler | Minutes and seconds. Click to jump; the loop's edges and grip are here too. |
| Waveform | The song itself, one lane per channel (L and R), or a spectrum. |
| Status strip | Exact times of the selection and the view, the **Level** knob, readouts, and the view, zoom and mute buttons. |
| Transport (bottom) | Stop, back 5 s, play / pause, forward 5 s, loop, count-in, the position bar, practice speed and pitch. |

Every button tells you what it does when you rest the pointer on it. Tips disappear on their own after a few seconds.

## Songs and the song list

### Opening songs

- Click **Open song** or press <kbd>Ctrl+O</kbd>, or drag an audio file onto the window. If you drop several files, the first one opens and the rest are added to the list.
- **File > Add Songs to the List...** adds songs without opening them.
- **File > Open Recent** lists up to 10 songs you opened lately (**Clear List** forgets them; the files stay).
- WAV, MP3 and FLAC open directly. OGG, M4A/AAC, Opus, AIFF and WMA need ffmpeg, which is a separate download (see [ffmpeg](#ffmpeg-optional)).

### The song list

- Click a song, or press <kbd>Alt+↑</kbd> / <kbd>Alt+↓</kbd> from anywhere, to switch songs. With the list clicked, <kbd>↑</kbd> <kbd>↓</kbd>, <kbd>Home</kbd> <kbd>End</kbd> and <kbd>PgUp</kbd> <kbd>PgDn</kbd> move and <kbd>Enter</kbd> switches.
- Each row shows the song's number, title and length, and marks such as *n sections*, *loop*, *stems* and *edited* (unsaved edits, in amber).
- Right-click a song for **Switch to this song**, **Show in folder**, **Locate the file...** (when it is missing) and **Remove from the list**. <kbd>Del</kbd> also removes it. Removing a song never touches the file; RiffRider asks first only if the song has unsaved edits.
- If a file has been moved or deleted, its row says *File missing*. Opening it offers **Remove from list**, **Locate...** or **Keep**.
- <kbd>Ctrl+B</kbd> (or the « button) collapses the list to a narrow numbered rail, and back. Drag its right edge to make it wider or narrower. In a narrow window it collapses by itself.

### What each song remembers

Your loop, sections, trainer settings and time signature are saved with each song and come back next time, even if you rename or move the file. While the app is open each song also keeps its position, zoom, selection, speed, pitch and edits, so you can switch back and forth freely. Switching songs while one plays fades it out smoothly; a small *Loading...* card shows if the next song takes a moment.

## Playing, speed and pitch

### Transport

- <kbd>Space</kbd> or the large button plays and pauses.
- The stop button stops and returns to the start of the song, or to the loop start when a loop is on.
- The back and forward buttons jump 5 seconds.
- Click or drag the position bar, or click the waveform or the time ruler, to jump anywhere.

### Practice speed

- Use the **Speed** slider and its − / + buttons at the bottom right. The pitch stays the same at any speed from 25% to 200%.
- The buttons, and the <kbd>,</kbd> and <kbd>.</kbd> keys, step 5% at a time. <kbd>/</kbd> goes back to 100%.
- The speed menu offers 50, 60, 70, 75, 80, 85, 90, 100, 110, 125, 150 and 200%. The caption shows the tempo you are practicing at, for example "88 OF 110 BPM".

### Pitch and tuning

- The **Pitch** control changes the key up or down 12 semitones, with a fine tune of ±50 cents. <kbd>Shift+,</kbd> and <kbd>Shift+.</kbd> step a semitone.
- Its menu has guitar tuning shortcuts: **E♭ song → standard** (+1), **D song → standard** (+2), **A432 → A440**, **For E♭ tuning** (−1), **For D tuning** (−2) and **Original**.
- The reset button returns both speed and pitch to the original.

### Muting a channel

- **Mute L** and **Mute R** under the waveform silence the left or right channel. <kbd>Shift+L</kbd> and <kbd>Shift+R</kbd> do the same from either view.
- This is useful when a song has one guitar hard left and another hard right.
- A muted channel's lane is dimmed and marked *muted*. Click again to hear it. Both channels always play again when the app starts.

## Count-in

![Count-in settings](images/countin.png)

A count-in plays clicks before the music so you can come in on time. Turn it on with the metronome button in the transport bar or <kbd>C</kbd>. The small arrow next to the button opens its settings (also **Playback > Count-in settings...**):

- **Length**: 1 bar (the default), 2 bars, or 1 to 8 beats. Choosing a length turns the count-in on.
- **Click volume**: 0 to 100%.
- **Before every loop pass**: count in again before each repeat of the loop, not only the first.
- **Start on the nearest bar line**: if you start in the middle of a bar, start on the closest downbeat instead, so the music comes in on beat 1.

The clicks follow the song's own beats at your practice speed, with beat 1 of each bar accented. Starting on beat 3 in 4/4 counts "3 4 1 2", and the music comes in exactly where you start. The count-in plays when you press Play, when you jump while playing, and when a loop starts. Your choices are remembered.

## The waveform

![Spectrum view with the loop](images/spectrum.png)

### Views

- **Waveform**, **Split** and **Spectrum** (cycle with <kbd>S</kbd>).
- Split shows the waveform above the spectrum. Drag the divider between them; double-click it to reset.
- The spectrum shows the notes. The open strings of a guitar (E2, A2, D3, G3, B3, E4) are marked at the left, and the readout under the pointer gives the note, cents and Hz.
- **Band tint** lightly colors the waveform by its bass, mid and treble balance.
- **Follow** (<kbd>P</kbd>) pages the view along with the playhead while the song plays.

### Zooming and moving around

| Do this | To |
|---|---|
| Mouse wheel, <kbd>+</kbd> / <kbd>−</kbd>, <kbd>↑</kbd> / <kbd>↓</kbd> | Zoom in and out in time, at the pointer |
| <kbd>Shift</kbd>+wheel, right-drag or middle-drag, <kbd>←</kbd> / <kbd>→</kbd> | Scroll (<kbd>Shift+←</kbd> / <kbd>Shift+→</kbd>: a page) |
| <kbd>Alt</kbd>+wheel, <kbd>Shift+↑</kbd> / <kbd>Shift+↓</kbd> | Zoom the amplitude (in the spectrum: the frequency range) |
| <kbd>F</kbd> or <kbd>0</kbd>, the **Full** button | Show the whole song |
| <kbd>Z</kbd>, the **Selection** button | Zoom to the selection or the loop |
| <kbd>Home</kbd> / <kbd>End</kbd> | Go to the start or end of the song |
| <kbd>Shift+C</kbd> | Center the view on the playhead |
| Double-click the waveform | Inside the loop: zoom to the loop. Elsewhere: zoom in 2× there. |
| **Zoom to ▾** | Zoom to a fixed span (30 s down to 5 ms, enough to see single cycles and sample points), or to 100 ms around the loop start, loop end or playhead |

### The overview and the rulers

- **Overview**: drag the box to move the view and its edges to resize it, click outside it to center the view there, and double-click to see the whole song.
- **Time ruler**: click to jump, drag to scroll. While a loop is on, drag its edges here to resize it and its middle grip to move it.
- **Bar ruler**: click to jump, click a section to loop it, drag to make a new loop, double-click a section to rename it, and right-click for the section or loop menus.

### Selecting and exact times

- Drag on the waveform to highlight a part; <kbd>Shift</kbd>+click extends it. A single click jumps there. See [Loops](#loops) for how a drag relates to the loop.
- The status strip shows the **Selection** (or the playhead when nothing is selected) and the **View**, each with start, end and duration. Click a value to type an exact time: *1:04.700*, seconds (*83.25*), *120ms* or a sample number (*#123456*). <kbd>Enter</kbd> applies, <kbd>Esc</kbd> cancels and <kbd>Tab</kbd> moves to the next field.

## Loops

### Making a loop

- **Highlight and loop**: drag across a part of the waveform, then click **Loop this** on the highlight (it loops and plays), or press <kbd>L</kbd>, or click the loop button.
- **Drag on the bar ruler** to make a loop directly. Edges snap to bars and beats; hold <kbd>Alt</kbd> to place them freely.
- **Quick loops**: <kbd>B</kbd> loops the current bar, <kbd>Shift+B</kbd> the current section, and <kbd>1</kbd>–<kbd>9</kbd> loop sections 1 to 9. <kbd>[</kbd> and <kbd>]</kbd> set the loop start and end at the playhead.

### Changing a loop

- While the loop is on, dragging a new part on the waveform moves the loop there at once, even while it plays; a short note says so.
- Hold <kbd>Ctrl</kbd> while dragging to highlight a part without moving the loop, for example to copy it.
- Drag the loop's edges (on the waveform or the handles on the rulers) to resize it, and its grip on the time or bar ruler to move it. The pointer turns into a resize or move arrow where you can grab. A short loop gets a wider grip, so it is easy to hit.
- <kbd>Ctrl+←</kbd> / <kbd>Ctrl+→</kbd> nudge the start a beat (add <kbd>Shift</kbd> for the end); <kbd>Ctrl+↑</kbd> / <kbd>Ctrl+↓</kbd> double or halve the loop; <kbd>PgUp</kbd> / <kbd>PgDn</kbd> move the whole loop back or forward by its length.

### Turning it off and on

- <kbd>L</kbd> turns the loop off and on. A loop that is off is not drawn, so the waveform looks as usual; press <kbd>L</kbd> again to bring the same loop back.
- A part you highlight while the loop is off becomes the loop when you press <kbd>L</kbd>. A part you highlighted with <kbd>Ctrl</kbd>+drag while the loop was on never replaces it; click **Loop this** on it to loop it.
- Not sure what <kbd>L</kbd> will do? Rest the pointer on the loop button: its tip says what a click does right now, with the times.
- <kbd>Esc</kbd>, **Clear loop**, or **Playback > Clear Loop** removes the loop.

### Link

**Link** in the tool row makes every drag on the waveform set the loop, even when the loop is off. With Link on, <kbd>Ctrl</kbd>+drag still only highlights. Your choice is remembered. <kbd>Ctrl+L</kbd> loops the current selection and <kbd>Ctrl+Shift+L</kbd> selects the loop.

> **Tip:** The right-click menu on the bar ruler (and the loop tools button in the Loop & sections panel) lists every loop action with its shortcut, including **Loop 2 bars from here**, **Loop 4 bars from here** and **Bar 1 starts at playhead** (use this when the bar numbers are off).

## The Loop & sections panel

Open it with the **Loop & sections** button at the top right or <kbd>Ctrl+R</kbd>. It starts hidden to give the waveform room.

### Loop range

The start, end and length of the loop in three units: **time**, **bars** and **samples**. Type into any field.

  - Time: *1:04.7*, *64.7* or *1m4.7s*.
  - Bars: *33*, *33.2* (bar 33, beat 2) or *33.2.480* (with ticks, 960 per beat).
  - Any field also takes another unit: *b33.2*, *2853270smp* or *1:04.7*. A leading + or − moves the value by that much.
- <kbd>↑</kbd> / <kbd>↓</kbd>, the small arrows and the mouse wheel nudge a field by the **Step** you choose (1 sample, 1 ms, 10 ms, a beat or a bar). <kbd>Shift</kbd> moves a bar, <kbd>Alt</kbd> one sample.
- **Snap** makes dragged loop edges land on bars, beats, sections and the playhead (hold <kbd>Alt</kbd> to bypass).
- **Zero-cross** moves edges to the nearest zero crossing within 10 ms, which can soften a click at the loop seam.
- **Save as section** (<kbd>M</kbd>) keeps the loop as a named section; **Clear loop** (<kbd>Esc</kbd>) removes it.
- The time signature menu (2/4 to 7/4) corrects the bar grid if the song is not in 4/4.

## Song sections

- **Make your own**: loop a part and press <kbd>M</kbd> (Save as section). The new section opens for renaming.
- **Detect them**: **Detect sections** (above the bar ruler, in the panel, or **Playback > Detect Sections**) finds the intro, verses, choruses, solo and so on. They start on a bar line; a change in the middle of a bar starts on its beat. Nothing is detected until you ask, and detecting again never overwrites sections you made or edited.
- **Use them**: click a section (in the list or on the bar ruler) to loop it, or press its number <kbd>1</kbd>–<kbd>9</kbd>. In the list, <kbd>Enter</kbd> loops the selected section.
- **Rename**: double-click the name, or press <kbd>F2</kbd>. The right-click menu offers common names (Intro, Verse, Pre-Chorus, Chorus, Bridge, Solo, Instrumental, Outro) or a custom one.
- **Adjust**: click a section's start or end time to type it, and use **Split at playhead** from the right-click menu to cut one in two.
- **Remove**: select one and click **Remove** or press <kbd>Del</kbd>. **Clear all** removes every section of the song after asking; your loop stays.

## The practice trainer

The trainer, in the Loop & sections panel, speeds you up gradually while a loop repeats. Click the arrow next to **PRACTICE TRAINER** to show or hide its settings.

- **Speed up from** *70*% **to** *100*% **by +** *5*% **every** *2* passes. Set each number to suit you (25–200% for the speeds).
- Turn it on or off with its switch or <kbd>T</kbd>, then turn the loop on and play. The status line shows the pass and how many passes until the target speed.
- The count-in switch here is the same setting as the metronome button; **every pass** counts in before each repeat.
- Trainer settings are saved with each song.

## Tune in: hear one sound

![Tune in: a box on the sound map isolates a range of frequencies and stereo positions](images/tunein.png)

**Tune in** (the button at the right of the tool row, or <kbd>I</kbd>) lets you hear one sound out of the mix: a bass line, a keyboard voicing, a vocal harmony, a hi-hat pattern, a second guitar, anything.

### The map

The map shows the sound of the loop (or, without a loop, the highlighted part or the whole song). Frequency runs from low at the left to high at the right, and stereo position from left at the top to right at the bottom. Brighter means louder. The map only shows the sound: RiffRider never guesses where an instrument is or picks a range for you. When you open Tune in, everything plays as before ("Whole sound: 20 Hz – 20 kHz").

### Tuning in, like turning a radio dial

Do this while the loop plays:

- **Draw a box** on the map around where you think the sound is. A flat drag (left to right) takes the whole stereo width.
- **Move it**: drag inside the box. You hear it change as you go. Drag an edge or a corner to make the box wider or narrower. A click beside the box moves it there; a double-click lets the whole sound through again.
- **Wheel** over the map: move the box a semitone (<kbd>Shift</kbd>: 5 cents, <kbd>Ctrl</kbd>: an octave). <kbd>Alt</kbd>+wheel makes it wider or narrower. Over the L / C / R labels the wheel moves it across the stereo field.
- **Keys** (click the map first): <kbd>←</kbd> / <kbd>→</kbd> move a semitone (<kbd>Shift</kbd> 5 cents, <kbd>Ctrl</kbd> an octave); <kbd>Alt+←</kbd> / <kbd>Alt+→</kbd> or <kbd>−</kbd> / <kbd>+</kbd> narrow or widen; <kbd>↑</kbd> / <kbd>↓</kbd> move across the stereo field; <kbd>PgUp</kbd> / <kbd>PgDn</kbd> widen or narrow it there; <kbd>Backspace</kbd> steps back; <kbd>Home</kbd> lets the whole sound through.
- **Type it**: **Low** and **High** take Hz (*440*, *1.2k*) or notes (*A4*, *C#3*, *A4+20c*); **Left** and **Right** take stereo positions (*L40*, *C*, *R20*).
- **Spot listen**: hold the right mouse button on the map to hear only the small spot under the pointer; let go to hear your box again.

Above the map, the readout gives the box's center (Hz and note), width (semitones and Hz) and stereo position, and the frequency, note and position under the pointer.

### Controls

- **Rest** sets how loud everything outside the box stays (0 to −60 dB); **Mute** silences it.
- **Step back** (<kbd>Backspace</kbd>) returns to the box before your last change; **Whole sound** lets everything through.
- **Refine** holds the extras: **Snap edges to notes**, **Keep octaves above** (the octave overtones of the notes in your band), **Fuller tone** (an octave below and above, softer), **Tune in on** (off: the untouched song, to compare), **Hear removed** (only what the box turns down, to check nothing you want is outside it) and **Bigger map**.

### Listening through a separated part

A box keeps everything in its range, so another instrument playing the same notes in the same place stays in. If the song has stems, **Listen through** lets the box work on one or more parts instead of the whole mix: tick **Guitar**, **Bass**, **Drums**, **Vocals**, **Piano** or **Other**. The map then shows those parts, and the rest of the song stays down by the **Rest** amount. A split does not always keep a sound in one part (keyboards can end up partly in Piano and partly in Other), so tick each part you hear it in. Click **Mix** to go back. Nothing switches by itself.

Without stems, the panel offers **Separate stems**, which starts the split right there and shows its progress and time left (**Cancel** stops it). The song keeps playing meanwhile.

## Stems: split a song into parts

![The Stems tab](images/stems.png)

### Splitting

- Open the **Stems** view (<kbd>Ctrl+2</kbd>) and click **Separate stems**, or use **Split into stems** on the Practice view.
- The first time, RiffRider downloads the separation model (about 700 MB); the progress shows how much is left. After that it works offline.
- Splitting runs on your computer. On a typical laptop a 4-minute song takes roughly 12 to 20 minutes, with the progress and the time left shown. Each song is split only once: next time its stems load instantly, even if you rename or move the file.
- The quality menu next to the button offers **Standard** (6 stems: guitar, vocals, drums, bass, keys, other) and **Max quality** (a second pass and a dedicated vocal model, about 4 times as long, plus another download of about 640 MB). It also chooses the hardware: automatic, CPU only, GPU + CPU, or GPU only.
- A stem the split finds nothing for (for example no piano in a rock song) is not shown.
- The trash button deletes this song's stems right away (without asking) and plays the original again.
- If you edit the song's audio, its stems are marked out of date until you split it again; undoing the edits brings them back.

### The stem mixer

- **Guitar only** plays just the guitar so you can learn it; **Play along** plays everything except the guitar; **Full mix** plays all. <kbd>G</kbd> cycles them, also from the Practice view.
- Each stem has a volume fader (0–150%; double-click for 100%), a pan control (double-click to center), **Mute** and **Solo**. <kbd>Ctrl</kbd>+click a Solo button to solo only that stem.
- Quick mixes: **Guitar up, band quiet**, **No vocals**, **No drums**, **No bass**, **No keys**, **Vocals only**, **Drums + bass**.
- **Compare original** switches between your stem mix and the original recording; **Reset** puts every stem back to 100%, centered, with nothing muted or soloed.

### Looping on the Stems view

- Drag on the ruler above the lanes, or <kbd>Shift</kbd>+drag on a lane, to make a loop. A click jumps there.
- The loop row has start and end fields (*1:02.35* or *62.35*), **A at playhead** and **B at playhead**, the loop switch, **Zoom to loop** (<kbd>Z</kbd>) and a button to clear it. It is the same loop as on the Practice view.

## Exporting stems

Click **Export** on the Stems view when the stems are ready.

- **Which stems**: tick them one by one, or use **Guitar only**, **Everything but guitar**, **All stems** or **As heard in the mixer**.
- **Output**: **One file per stem** or **Combined into one file**. **Use the mixer's volume, pan and mute** exports what you hear; off, every stem is at 100% and centered.
- **Range and speed**: the whole song or the loop, and optionally your practice speed and pitch.
- **Format**: WAV (16-bit, 24-bit or 32-bit float), FLAC (16 or 24-bit) or MP3 (320 kbps, needs ffmpeg). **Lower the level so it does not clip** turns a file down only as much as needed.
- **Save to**: a folder (by default *Documents\RiffRider exports*) and a name that starts every file. Existing files are never overwritten; a number is added instead.

After the export, **Show in folder** opens the folder. **Cancel** during an export leaves no files behind.

## Editing audio

Edits happen in memory. Your original file is not changed unless you save (see [Saving](#saving-and-exporting-audio)). Edits and effects apply to the selection, or to the whole song when nothing is selected; the tool row always says which.

### Cut, copy and paste

- <kbd>Ctrl+X</kbd> cut, <kbd>Ctrl+C</kbd> copy.
- <kbd>Ctrl+V</kbd> pastes at the playhead, replacing the selection if there is one.
- <kbd>Ctrl+Alt+V</kbd> (**Paste to New**) starts a new untitled song from the clipboard.
- <kbd>Del</kbd> deletes the selection; <kbd>Ctrl+T</kbd> crops to it.
- **Edit > Silence** replaces it with silence and keeps the length.
- <kbd>Ctrl+A</kbd> selects the whole song; <kbd>Ctrl+Shift+A</kbd> deselects.

### Level and fades

- **Level knob** (under the waveform): drag up or right to make it louder (<kbd>Shift</kbd> for fine steps). You hear it live, and letting go applies it. Click the value to type dB.
- **Amplify**: left and right gain (−40 to +40 dB, linked or separate), with a live preview, quick −6 / −3 / +3 / +6 dB choices and the peak level before and after.
- **Normalize**: bring the peak to a level (default −1 dBFS), all channels equally or each on its own.
- **Fade in / fade out**: the tool row buttons fade linearly; the Edit menu also offers logarithmic and S-curve fades.

### Undo and history

<kbd>Ctrl+Z</kbd> undoes and <kbd>Ctrl+Y</kbd> (or <kbd>Ctrl+Shift+Z</kbd>) redoes. **History** lists every edit; click one to go back to that point. Each song keeps its own edits and history while the app is open.

> **Note:** When a level goes over 0 dBFS, RiffRider warns you. The extra level is kept in memory and in 32-bit float WAV files; 16- and 24-bit WAV, FLAC and MP3 files clip it.

## Saving and exporting audio

- An edited song shows *edited* in the song list, a * after its name and in the window title, and *Edited, not saved* in the top bar.
- **Save** (<kbd>Ctrl+S</kbd> or **Save audio**) writes over the file. The first time, RiffRider asks, and by default keeps a backup of the original as *name (backup).ext*. An existing backup is never overwritten.
- **Save As...** (<kbd>Ctrl+Shift+S</kbd>) and **Export...** (<kbd>Ctrl+Shift+E</kbd>) write a new file. Choose WAV, FLAC or MP3, the sample rate, the bit depth (16-bit, 24-bit or 32-bit float), the MP3 bit rate (128–320 kbps or variable), and dithering. Export can write only the selection. The dialog estimates the file size and warns about clipping.
- MP3 is re-encoded each time you save it, which loses a little quality; FLAC or WAV keeps it all. Writing MP3 needs ffmpeg (see [ffmpeg](#ffmpeg-optional)).
- Closing the app with unsaved edits, or removing a song that has them, asks first. Unsaved edits live only in memory.

## Focus mode and layout

![Focus mode](images/focus.png)

- **Focus mode** (the **Focus** button, **View > Focus Mode** or <kbd>F11</kbd>) hides the panels and toolbars so the waveform gets the window. Play, loop, position, speed and pitch stay. The strip at the left edge brings back one piece at a time; press <kbd>F11</kbd> again to restore your layout.
- <kbd>Ctrl+B</kbd> shows or hides the song list, and <kbd>Ctrl+R</kbd> the Loop & sections panel.
- RiffRider remembers your layout, the song list's width, and whether Refine was open.
- RiffRider fits a 1280×720 window. In a smaller window some areas rearrange themselves rather than cut anything off.

## Keyboard shortcuts

Single-key shortcuts work whenever you are not typing in a field. Press <kbd>?</kbd> or <kbd>F1</kbd> in the app for the same list.

### Playback

| <kbd>Space</kbd> | Play / pause |
|---|---|
| <kbd>,</kbd> / <kbd>.</kbd> | Slower / faster (5%) |
| <kbd>/</kbd> | Back to 100% speed |
| <kbd>Shift+,</kbd> / <kbd>Shift+.</kbd> | Pitch down / up a semitone |
| <kbd>Shift+L</kbd> / <kbd>Shift+R</kbd> | Mute the left / right channel |
| <kbd>C</kbd> | Count-in on / off |
| <kbd>T</kbd> | Trainer speed-up on / off |
| <kbd>Ctrl+O</kbd> | Open a song |
| <kbd>Alt+↑</kbd> / <kbd>Alt+↓</kbd> | Previous / next song |
| <kbd>Ctrl+1</kbd> / <kbd>Ctrl+2</kbd> | Practice / Stems view |
| <kbd>Ctrl+B</kbd> / <kbd>Ctrl+R</kbd> | Song list / Loop & sections panel |
| <kbd>F11</kbd> | Focus mode |
| <kbd>F1</kbd> or <kbd>?</kbd> | Keyboard shortcuts |

### Waveform

| <kbd>+</kbd> / <kbd>−</kbd>, <kbd>↑</kbd> / <kbd>↓</kbd> | Zoom in / out |
|---|---|
| <kbd>Shift+↑</kbd> / <kbd>Shift+↓</kbd> | Amplitude zoom (spectrum: frequency) |
| <kbd>←</kbd> / <kbd>→</kbd> | Scroll (<kbd>Shift</kbd>: a page) |
| <kbd>Home</kbd> / <kbd>End</kbd> | Start / end of the song |
| <kbd>0</kbd> or <kbd>F</kbd> | Whole song |
| <kbd>Z</kbd> | Zoom to the selection or loop |
| <kbd>Shift+C</kbd> | Center on the playhead |
| <kbd>P</kbd> | Follow the playhead on / off |
| <kbd>S</kbd> | Waveform / Split / Spectrum |

### Loop and sections

| <kbd>L</kbd> | Loop on / off |
|---|---|
| <kbd>Esc</kbd> | Clear the loop (or the highlight) |
| <kbd>[</kbd> / <kbd>]</kbd> | Loop start / end at the playhead |
| <kbd>B</kbd> / <kbd>Shift+B</kbd> | Loop this bar / this section |
| <kbd>Ctrl+←</kbd> / <kbd>Ctrl+→</kbd> | Nudge the start a beat (<kbd>Shift</kbd>: the end) |
| <kbd>Ctrl+↑</kbd> / <kbd>Ctrl+↓</kbd> | Double / halve the loop |
| <kbd>PgUp</kbd> / <kbd>PgDn</kbd> | Move the loop back / forward |
| <kbd>M</kbd> | Save the loop as a section |
| <kbd>1</kbd> – <kbd>9</kbd> | Loop section 1 – 9 |
| <kbd>Alt</kbd>+drag | Place loop edges without snapping |

### Tune in and stems

| <kbd>I</kbd> | Open / close Tune in |
|---|---|
| <kbd>G</kbd> | Guitar only → Play along → Full mix |
| <kbd>Z</kbd> (Stems view) | Zoom the lanes to the loop |
| <kbd>Ctrl</kbd>+click Solo | Solo one stem only |
| <kbd>Shift</kbd>+drag a lane | New loop on the Stems view |

### Editing

| <kbd>Ctrl+X</kbd> / <kbd>C</kbd> / <kbd>V</kbd> | Cut / copy / paste |
|---|---|
| <kbd>Ctrl+Alt+V</kbd> | Paste to a new song |
| <kbd>Del</kbd> / <kbd>Ctrl+T</kbd> | Delete / crop to the selection |
| <kbd>Ctrl+Z</kbd> / <kbd>Ctrl+Y</kbd> | Undo / redo |
| <kbd>Ctrl+A</kbd> / <kbd>Ctrl+Shift+A</kbd> | Select all / deselect |
| <kbd>Ctrl+L</kbd> / <kbd>Ctrl+Shift+L</kbd> | Loop the selection / select the loop |
| <kbd>Ctrl+S</kbd> | Save |
| <kbd>Ctrl+Shift+S</kbd> / <kbd>Ctrl+Shift+E</kbd> | Save As / Export |

## Your data and settings

- Everything RiffRider keeps is in *%LOCALAPPDATA%\RiffRider*: each song's loop and sections, the stems it made, and the downloaded models. Paste that path into File Explorer's address bar to open it.
- Settings (layout, count-in, Link, the song list and recent songs) are stored in your Windows user profile.
- Stems take the most space. To free it, delete a song's stems with the trash button on the Stems view, or delete the *stems* folder there.
- Exported stems go to *Documents\RiffRider exports* unless you choose another folder.

| Remembered between runs | Only while the app is open |
|---|---|
| The song list and the song you had open, recent songs, each song's loop, sections, trainer and time signature, stems, count-in settings, layout, Link, Normalize settings, the Refine group. | Position, zoom and waveform view, speed and pitch, Mute L / Mute R, unsaved edits and their history, the stem mixer, stem quality, export choices. |

## Troubleshooting and limits

### Common questions

- **Windows will not start it**: click **More info**, then **Run anyway**. Keep all files of the folder together.
- **A file type will not open** (OGG, M4A/AAC and others), or MP3 cannot be saved: these need ffmpeg, which is not included. Follow the steps in [ffmpeg](#ffmpeg-optional), then restart RiffRider.
- **The bar numbers are off**: play to the first downbeat and choose **Bar 1 starts at playhead** from the loop tools menu, and set the time signature if the song is not in 4/4.
- **I hear nothing**: check that **Mute L** and **Mute R** are off, that Tune in is not set to a narrow box with **Mute** on, and on the Stems view that no stem is soloed.
- **Splitting is slow**: it runs on your computer and can take 12 to 20 minutes for a 4-minute song on a typical laptop. Try **Hardware: automatic** or a GPU choice if your computer has one. Each song is split only once.

### Known limitations

- Tune in turns down what is outside the box. It cannot pull apart two sounds in the same box (the same notes in the same stereo place). Listening through a separated part helps there, but that part is only as clean as the split: a little of the rest of the song can remain in it.
- Changes in Tune in are heard almost at once (about 10–30 ms on our test laptop). Changing the speed, the pitch or the part you listen through takes a moment (about 0.2 s), because playback keeps a short buffer so it never stutters.

### Reporting a problem

Please include what you did, step by step, and what you expected; a screenshot if something looks wrong; and the audio file's format and length and your Windows version.

### Licenses

See *NOTICE.txt* and the *licenses* folder next to the app for the third-party components included and their licenses.
