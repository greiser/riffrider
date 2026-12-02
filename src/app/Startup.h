#pragma once
// A clean startup (round 13). Owned by: app shell (startup piece).
//
// What the player sees when the app starts (an interactive start, or a scripted run with --startup):
//
//  1. Within a few ms the splash (app/Overlay.h): name, icon, "Loading 12 songs...", a progress bar.
//  2. The main window is built and shown CLOAKED (DWM: shown to the app and to Windows, painted, never composed on
//     screen): the song list, the right column in its saved state, the song reopened (the one open when the app was
//     last closed, or the file given on the command line), the module flags of a scripted run.
//  3. It is uncloaked only when its layout is final: the song decoded and drawn, the stems found in the cache (the
//     guitar focus strip in its final form), every row of the song list with its markers, the beat analysis done,
//     and the layout unchanged over two checks. At the latest 1.4 s after the song's decode (1.5 s after the frame
//     is built without a song): what is still running then (beat analysis, stems still loading, rows still being
//     read) fills in place, in areas already laid out (listed as `indicators` in the report), never by re-laying
//     out the window. The splash closes after the main window is on screen.
//  4. A song that cannot be reopened (file gone, not decodable) or settings that could not be read: the window
//     opens anyway, with the "no song" view and a notice saying what happened (interactive: also a message box for
//     settings errors when a song is shown).
//
// The report (--startup-report <json>, rewritten every 250 ms while the app runs) gives the times (ms since the
// process was created), what was waited for and what was deferred, the in-place indicator areas, every layout
// change after the window was shown (expected: none), the song list rows' screen rects (for real clicks) and the
// song-switch statistics (curtain, loading card).
#include "audio/AudioDecoder.h"

#include <wx/gdicmn.h>
#include <wx/string.h>

#include <atomic>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <vector>

namespace rm {

class MainFrame;

// The song to reopen, decoded on a worker thread while the main window is built.
struct PreDecode {
    std::string path;
    std::shared_future<DecodeResult> result;
    std::atomic<double> startMs{-1}, endMs{-1};   // MsSinceLaunch (the decode)
    std::atomic<double> peaksMs{-1};               // its waveform peaks built (WaveformPeaks::Prepare)
    // its beat analysis, started on a thread of its own as soon as the decode ended (set before esult is ready)
    std::shared_ptr<void> analysis;
};
// Starts decoding `pathUtf8` now ("" or a missing file: null).
std::shared_ptr<PreDecode> StartPreDecode(const std::string& pathUtf8);

struct StartupOptions {
    std::shared_ptr<PreDecode> pre;    // the song, already decoding
    bool splash = true;                // false: --no-splash (the main window still appears only when final)
    bool scripted = false;             // a --startup run (--exit-after ...): never a modal dialog
    wxString file;                     // the song from the command line; empty = the song open last time
    wxString reportPath;               // --startup-report
    wxSize clientSize{-1, -1};         // --window
    wxSize frameSize{-1, -1};          // --window-frame
    std::vector<wxString> notices;     // errors / warnings logged before the window existed (settings)
    std::function<bool()> afterSong;   // the scripted run's module flags, before the window is shown (false: stop)
    std::function<void()> onShown;     // the window is on screen (scripted: the exit timer starts)
};

// Starts the sequence for `frame` (created, not shown yet). Runs from the event loop; frees itself.
void BeginStartup(MainFrame* frame, StartupOptions opts);
bool StartupRunning();   // until the main window is on screen

// Startup log capture: errors and warnings logged while the app starts are kept here (and logged) instead of
// opening message boxes before the main window exists.
void CaptureStartupLog(bool on);
std::vector<wxString> StartupLogMessages();

} // namespace rm
