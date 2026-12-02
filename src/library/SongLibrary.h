#pragma once
// The song list ("library"): the songs a guitarist keeps at hand, switching between them, and the
// File > Open Recent list. Owned by: library piece (round 8).
//
// Model + controller; the sidebar (LibraryPanel) and the menus only draw it and call it.
//
//  * Songs: every song opened (Open, drag and drop, Open Recent, the command line, Paste to New)
//    joins the list; the list (paths and lengths) is kept in the settings store across restarts
//    (untitled songs only for the session). Removing a song from the list never touches its file.
//  * Switching: AppContext::setTrack() with the song's decoded audio. Before the outgoing song is
//    replaced (AppContext's track-leaving hook, so every way of changing the song is covered) its
//    state is kept in memory: playhead, zoom, selection, speed, pitch, Isolate settings, the beat
//    analysis, and the edit document with its whole undo history (Editor::park). After the switch
//    the incoming song's state is put back (Editor::unpark for edits). Loops and sections stay
//    saved per song by the loop piece as before. Playback stops with a 5.8 ms fade
//    (PlaybackEngine::pauseFaded), never a cut.
//  * Memory: decoded songs stay in memory (most recently used first) up to a cap (default
//    1024 MB, RIFFRIDER_LIBRARY_MB); the current song, songs with unsaved edits and untitled songs
//    are never evicted. A song in memory switches back without decoding.
//  * Markers in the list: length, sections and a saved loop (the loop piece's per-song store),
//    stems split (the stems cache), unsaved edits, and "missing" when the file is gone. Read in
//    the background.
#include "audio/AudioTypes.h"
#include "edit/Editor.h"
#include "isolate/IsolateFilter.h"
#include "loop/SongAnalysis.h"

#include <wx/string.h>
#include <wx/timer.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rm {

class MainFrame;

// What is kept of a song while another one is shown (this session only).
struct SongSession {
    AudioDataPtr audio;                 // the decoded file (or the untitled audio); null = not in memory
    uint64_t lastUse = 0;
    bool visited = false;               // shown this session: the fields below are its last state
    int64_t playhead = 0;
    int64_t viewStart = -1, viewEnd = -1;
    int64_t selA = 0, selB = 0;
    double speed = 1.0, pitch = 0.0;
    isolate::Params iso;
    bool isoShown = false, isoFresh = true;   // round 13: isoFresh = the whole sound, nothing tuned yet
    bool hasAnalysis = false;
    std::shared_ptr<void> runningAnalysis;   // its beat analysis, still running when the song was left
    SongAnalysis analysis;
    std::shared_ptr<Editor::Parked> parked;   // edits + history while switched away
};

struct SongEntry {
    std::string key;                    // the path (UTF-8), or "untitled:N"
    std::string path;                   // "" = untitled (Paste to New)
    wxString title;
    double seconds = -1;                // -1 = not known yet
    bool missing = false;
    // read in the background (the current song: live)
    bool scanned = false;
    int sections = 0;
    bool savedLoop = false;
    bool stems = false;
    // round 13: the file's size and time when the markers were read (kept in the settings store with them, so a
    // start shows every row's markers at once and reads again only the files that changed)
    long long fileSize = -1;
    long long fileTime = -1;
    std::string fileHash;   // its SHA-256 (the stem cache key), kept with the stamp
    SongSession session;
};

class SongLibrary {
public:
    explicit SongLibrary(MainFrame* frame);
    ~SongLibrary();

    // ---- list
    const std::vector<SongEntry>& songs() const { return m_songs; }
    int current() const { return m_current; }
    int indexOfPath(const std::string& pathUtf8) const;
    bool edited(int i) const;           // unsaved waveform edits (live for the current song)
    bool inMemory(int i) const;

    // Open a file: switch to it when it is in the list, else decode it and add it. On failure shows
    // a message (unless quiet) and returns false. The single way songs are opened (menu, drop, CLI).
    bool open(const wxString& path);
    // Add files to the list without switching (decoded in the background, within the memory cap).
    void add(const std::vector<wxString>& paths);
    // Switch to song i (0-based). A missing file asks what to do (see onMissing). Returns success.
    bool switchTo(int i);
    bool switchBy(int delta);           // previous / next song in the list
    // Remove song i from the list (never deletes the file). With unsaved edits asks first (quiet:
    // refuses unless force). The current song: the next one is shown (or none).
    bool remove(int i, bool force = false);

    // ---- recent files (most recent first, at most kMaxRecent, kept across restarts)
    static constexpr int kMaxRecent = 10;
    const std::vector<std::string>& recent() const { return m_recent; }
    bool openRecent(int i);             // a missing file: message + offer to remove it from the list
    void clearRecent();
    void forgetRecent(const std::string& pathUtf8);

    // A file that is gone: tell the user and offer to remove it from the list(s). Interactive: a
    // dialog (Remove from list / Locate... / Keep). Quiet runs answer with missingAnswer().
    // Returns true when the entry was removed.
    bool onMissing(const std::string& pathUtf8, bool fromRecent);
    void setMissingAnswer(const std::string& a) { m_missingAnswer = a; }   // "remove" | "keep"
    struct Message { std::string text; bool offeredRemoval = false; std::string answer; };
    const Message& lastMessage() const { return m_lastMessage; }

    // ---- measurements (CLI report)
    struct SwitchStats {
        int count = 0, fromMemory = 0;
        double lastMs = 0, maxMemoryMs = 0, maxDecodeMs = 0;
        bool lastFromMemory = false;
        bool lastFaded = false;
        std::vector<double> memoryMs;
        std::array<double, 3> lastParts{};   // before the switch (fade, decode), the new song (listeners), its state
    };
    const SwitchStats& stats() const { return m_stats; }
    size_t memoryBytes() const;
    size_t memoryCapBytes() const { return m_capBytes; }
    void setMemoryCapMb(double mb);

    void setQuiet(bool q) { m_quiet = q; }
    bool anyParkedUnsaved(wxString* names = nullptr) const;
    int firstParkedUnsaved() const;

    // Change notifications (sidebar, menus).
    void addListener(std::function<void()> fn) { m_listeners.push_back(std::move(fn)); }
    void notify();

    // Settings store.
    void load();
    void save() const;

    // ---- round 13 (startup)
    // The song to reopen at startup: the song shown when the app was last closed (else the most recent file in the
    // list); "" = none. `missing` = its file is gone.
    std::string startupSong(bool* missing = nullptr) const;
    // The same, read straight from the settings store before the library exists (to decode it while the window
    // is built).
    static std::string StartupSongFromSettings();
    // Every row's markers are known (read in the background, or kept from the last session for unchanged files).
    bool allScanned() const;
    int scannedCount() const;
    // Marker reads (scans or a verifyAll) still running or queued.
    bool scansRunning() const { return m_scanRunning > 0 || !m_scanQueue.empty(); }
    bool scanPending(int i) const;   // row i's markers are being read (queued or running)
    // Read every row's markers again in the background (files changed while the app was closed, stems split or
    // deleted elsewhere); rows change in place only where something differs.
    void verifyAll();
    // The error of the last open / switch that could not decode its file ("" = none).
    const std::string& lastError() const { return m_lastError; }
    // Song switches put a curtain over the window (app/Overlay.h) unless held (startup: the window is not on screen).
    void setCurtain(bool on) { m_curtain = on; }
    // Startup: the song to reopen was decoded on a worker thread while the window was being built; the next open()
    // / switchTo() of that path uses this audio instead of decoding it again.
    // `analysis`: its beat analysis, started as soon as it was decoded (LoopControls::StartAnalysis): taken over.
    void adoptDecoded(const std::string& pathUtf8, const AudioDataPtr& audio, std::shared_ptr<void> analysis = nullptr);
    // The current song's row markers (sections, loop, stems) from the live state now, not at the next 2 Hz tick.
    void syncCurrent();

private:
    void pumpScans();
    void notifySoon();
    bool m_notifyPending = false;
    long long m_lastNotifyMs = 0;
    bool stemsMarker(const SongEntry& e) const;
    bool coverForSwitch(const wxString& title);
    void uncover(bool now);
    void onLeaving();
    void onTrack(const AudioDataPtr& audio, const std::string& path);
    void restore(SongEntry& e);
    void applyNewSongDefaults();
    void touch(SongEntry& e);
    void evict();
    void addRecent(const std::string& pathUtf8);
    void scan(int i);
    void decodeAhead();
    void onTimer(wxTimerEvent&);
    SongEntry* find(const std::string& key);
    int indexOfKey(const std::string& key) const;

    MainFrame* m_frame;
    std::vector<SongEntry> m_songs;
    std::vector<std::string> m_recent;
    int m_current = -1;
    std::string m_pendingKey;          // the song a switch is putting up
    int m_untitled = 0;
    uint64_t m_clock = 0;
    size_t m_capBytes = size_t(1024) << 20;
    bool m_quiet = false;
    std::string m_missingAnswer = "keep";
    Message m_lastMessage;
    SwitchStats m_stats;
    isolate::Params m_isoDefaults;
    bool m_isoDefaultsSet = false;
    std::vector<std::function<void()>> m_listeners;
    wxTimer m_timer;
    int m_tick = 0;
    std::shared_ptr<int> m_alive = std::make_shared<int>(0);
    std::string m_decoding;            // key being decoded in the background ("" = none)
    std::string m_savedCurrent;        // the settings' current song at load
    std::string m_adoptedPath;         // adoptDecoded() for a song not in the list yet
    AudioDataPtr m_adopted;
    std::shared_ptr<void> m_adoptedAnalysis;
    std::string m_lastError;
    std::vector<std::string> m_scanQueue;   // keys waiting for a marker scan (bounded pool, round 13)
    int m_scanRunning = 0;
    std::vector<std::string> m_scanActive;   // keys being read now
    bool m_saveWanted = false;         // markers changed: written with the next save
    bool m_curtain = true;
};

} // namespace rm
