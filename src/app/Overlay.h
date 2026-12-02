#pragma once
// Startup splash and the song-switch curtain. Owned by: app shell (startup piece, round 13).
//
// Both are plain windows on a UI thread of their own (Windows), so they appear and animate while the main
// thread is busy (building the main window, decoding a song, laying out and painting the new song):
//
//  * Splash: a small branded window (icon, name, a status line such as "Loading 12 songs...", a progress bar),
//    centered on the work area of the display the main window opens on, shown within a few ms of the call,
//    sized for that display's DPI, in the app's palette (system colors under Windows high contrast; a still bar
//    when Windows animations are off). Closed once the main window is on screen with its final layout.
//  * Curtain: switching songs, a copy of the main window's client area (as it is on screen) goes over it, so
//    the window never shows a half-painted or half-laid-out frame; the switch happens under it and the curtain
//    comes down once everything is painted. When the switch takes longer than ~300 ms (decoding a song that is
//    not in memory, a heavy repaint) a small loading card appears on the curtain over the waveform area,
//    animated by the overlay thread.
//
// Elsewhere (macOS, GTK) the splash is a simple wx frame on the main thread and the curtain is a no-op
// (Freeze / Thaw does the job there).
#include <wx/gdicmn.h>
#include <wx/string.h>

class wxWindow;

namespace rm::overlay {

// Milliseconds since the process was created (the clock every startup time is reported in).
double MsSinceLaunch();
// The calling thread runs above normal priority (on) or at normal priority again (off): the start's critical path (the
// main thread until the window is on screen, the song's decode, the splash) keeps going on a busy machine.
void BoostThread(bool on);

// ---- splash
bool StartSplash(const wxString& status);    // false: not available here
void SplashStatus(const wxString& status, double progress = -1);   // progress 0..1, < 0 = indeterminate
void CloseSplash();
bool SplashOpen();
double SplashShownMs();                     // first painted frame on screen (MsSinceLaunch), < 0 = never
wxRect SplashScreenRect();                  // physical screen pixels

// The rectangle the main window should be centered in (the work area of the display the splash is on /
// the primary display), in physical screen pixels.
wxRect MainDisplayWorkArea();

// ---- curtain (song switches)
// Puts the curtain over `frame`'s client area (a copy of what is shown). False when the frame is not on screen
// (hidden, minimized, cloaked) or the platform has no curtain; then nothing needs lifting.
bool Cover(wxWindow* frame);
// A loading card centered in `clientArea` (frame client coordinates) with `text`, shown `delayMs` after Cover if
// the curtain is still up.
void CoverLoading(wxWindow* frame, const wxRect& clientArea, const wxString& text, int delayMs = 300);
// Paints everything pending in `frame` now, waits for the compositor and takes the curtain down.
void Lift(wxWindow* frame);
// Paints everything pending in `w` and its children now (no-op elsewhere than Windows).
void PaintNow(wxWindow* w);
bool Covered();
struct CurtainStats {
    int covers = 0;            // curtains put up
    int cards = 0;             // ... of which showed the loading card
    double lastUpMs = 0;       // how long the last one was up
    double maxUpMs = 0;
    double lastCaptureMs = 0;  // copying the window for it
};
CurtainStats Stats();

// Ends the overlay thread (app exit).
void Shutdown();

} // namespace rm::overlay
