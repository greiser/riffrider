#pragma once
// Count-in before playback. Owned by: count-in piece.
//
// One setting for every count-in in the app: from Play, from a seek while
// playing, from the start of a loop, and (trainer) before every loop pass.
//
//  * CountInSettings      what the user chose (on/off, 1 bar / 2 bars / N beats,
//                         volume, every loop pass, start on the nearest bar line).
//  * CountInGenerator     the engine's ICountIn: plans and renders the clicks in
//                         the OUTPUT domain (after the stretcher), at the detected
//                         tempo AT the practice speed (110 BPM at 70 % counts at
//                         77 BPM). Round 9: the clicks are the song's own beat grid
//                         continued backwards from where the music comes in (the
//                         entry): g = the song's beat at or before the entry, P = the
//                         song's mean beat over the N beats the count-in counts (from
//                         the detected beat N before g to g; the median beat if those
//                         are not steady), clicks at source positions g, g - P, g - 2P,
//                         ... The beat AT the entry is never clicked (the music plays
//                         it), and a beat less than kSkipMs (50 ms) of the song before
//                         the entry is skipped, at any speed. Click k is at output
//                         frame musicStart - round((entry - pos_k) / speed): within half
//                         a sample of the grid at any speed. The accent (higher, louder
//                         click) is on the clicks that are beat 1 of a bar of the song's
//                         own bar grid, whatever beat the entry is on. The entry is never
//                         moved (except by "start on the nearest bar line"), so the music
//                         starts exactly where it was asked to. RT-safe render.
//  * CountIn (singleton)  UI-thread owner: settings (persisted globally in
//                         wxConfig), the generator installed in the engine,
//                         tempo/bar grid feed, change listeners, status for the
//                         visual countdown.
#include "audio/Processors.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace rm {

struct CountInSettings {
    bool enabled = false;
    int bars = 1;              // 1 or 2 bars; 0 = use `beats`
    int beats = 2;             // beats when bars == 0 (1..8)
    int volume = 80;           // percent, separate from the music
    bool everyPass = false;    // also before every loop pass (trainer)
    bool alignToBar = false;   // starting mid-bar: start on the nearest bar line instead
                               // (otherwise the music starts exactly where asked, the clicks on the song's beats before it)

    int totalBeats(int beatsPerBar) const { return bars > 0 ? bars * std::max(1, beatsPerBar) : std::max(1, beats); }
    std::string lengthLabel() const;               // "1 bar", "2 bars", "3 beats"
    // CLI / text form: "off", "0", "1bar", "2bars", "4" (beats), "beats:3", "bars:2".
    static bool parseLength(const std::string& s, CountInSettings& io, std::string* err);
    bool operator==(const CountInSettings&) const = default;
};

// What the last plan was (UI thread readable; written by plan()).
struct CountInPlanInfo {
    double bpm = 0;            // song tempo used
    double speed = 1;          // practice speed used
    int beats = 0;             // clicks
    int beatsPerBar = 4;
    int64_t beatFrames = 0;    // output frames per beat
    int64_t frames = 0;        // count-in length (beats * beatFrames)
    int64_t requestedPos = 0;  // where playback was asked to start (source frames)
    int64_t startPos = 0;      // where the music starts (source frames)
    int trigger = 0;           // ICountIn::Trigger
};

// Where the clicks of one count-in are (round 9): on the song's beat grid continued backwards from
// the entry. Output frames are relative to the count-in's first click (frame 0).
struct CountInLayout {
    static constexpr int kMax = 16;
    int n = 0;                         // clicks
    int64_t frames = 0;                // count-in length = output frame of the music's first sample
    int64_t entry = 0;                 // source frame the music starts at
    double speed = 1;
    double period = 22050;             // source frames per beat (the song's tempo)
    int64_t beatOut = 22050;           // nominal output frames per beat, round(period / speed)
    int64_t clickLen = 1764;           // output frames of one click
    int64_t anchor = 0;                // the song's beat at or before the entry (source frame)
    bool entryOnBeat = false;          // the entry is a beat of the song's grid
    bool gridKnown = false;            // false: no beat analysis, the entry is taken as a downbeat
    int periodBeats = 0;               // beats the period was measured over (the N beats before the entry), 0 = the median beat
    double skipSource = 0;             // a beat less than this (source frames) before the entry is not clicked
    int beatsPerBar = 4;
    int64_t at[kMax] = {};             // output frame of click k
    double src[kMax] = {};             // its position on the song's grid (source frames, may be < 0)
    int64_t index[kMax] = {};          // its beat index on the song's grid (may be < 0 or past the end)
    int beatOfBar[kMax] = {};          // 1..beatsPerBar
    bool accent[kMax] = {};            // beat 1 of a bar of the song
};

class CountInGenerator final : public ICountIn {
public:
    // ---- UI thread
    void setSettings(const CountInSettings& s);
    // Tempo: source frames per beat at 100 % (0 = unknown: 120 BPM), beats per
    // bar, the bar starts (source frames: "start on the nearest bar line", and which
    // beats are bar lines) and the beat grid (source frames) the clicks are placed on.
    void setTempo(double beatFramesSource, int beatsPerBar, std::vector<int64_t> bars, std::vector<int64_t> beats = {});
    // Never moved by alignment (the enabled loop's start), -1 = none.
    void setLoopStart(int64_t a) { m_loopStart = a; }
    // The same, asked at plan time (UI thread) so a loop set and seeked to in one
    // handler (or by the CLI before a render) is known without waiting for a UI tick.
    void setLoopStartQuery(std::function<int64_t()> q) { m_loopStartQuery = std::move(q); }
    // Display-only countdown (screenshots): beat 0..n-1 shown as counting, -1 = live.
    void setPreview(int beat) { m_preview = beat; }
    bool previewing() const { return m_preview.load() >= 0; }

    // ---- ICountIn
    Plan plan(Trigger t, int64_t pos, double speed) noexcept override;
    void render(float* dst, int64_t offset, size_t frames) noexcept override;
    void cancel() noexcept override { m_curBeat = -1; }

    // ---- status (any thread)
    // Current count-in beat 0..beats-1, or -1 when not counting.
    int currentBeat() const { const int p = m_preview.load(); return p >= 0 ? p : m_curBeat.load(); }
    // The click sounding at output frame `f` of the count-in being played (or the last plan): 0..n-1.
    int clickAt(int64_t f) const noexcept;
    // Click `i` of the count-in being played (or the last plan): beat of the bar (1-based), accent.
    int clickBeatOfBar(int i) const noexcept;
    bool clickAccent(int i) const noexcept;
    // The layout a count-in entering at `entry` at `speed` gets now (UI thread; what plan() renders).
    CountInLayout layoutFor(int64_t entry, double speed) const;
    // The layout of the count-in being played (or the last plan).
    CountInLayout currentLayout() const;
    // The grid the clicks are placed on (UI thread; for reports).
    void gridSnapshot(std::vector<int64_t>& beats, std::vector<int64_t>& bars, int64_t& barIndex0) const;
    int beats() const { return m_planBeats.load(); }
    int beatsPerBar() const { return m_planBpb.load(); }
    CountInPlanInfo lastPlan() const;
    // The last plan made by Play (what a render or playback started with); later seek and
    // every-pass loop-pass plans do not replace it.
    CountInPlanInfo startPlan() const;
    double bpm() const;                                  // song tempo in use
    int64_t beatFramesAt(double speed) const;             // output frames per beat at `speed`

    // Is click `click` (0-based) of a `beats`-click count-in that enters ON A DOWNBEAT accented?
    // Counted back from the music (the general case: CountInLayout::accent).
    static bool Accented(int click, int beats, int beatsPerBar) noexcept;
    // A start less than this many ms of the song after a beat does not click that beat (at any speed up to
    // 125 %; faster, the threshold is one click of output so no click is cut off by the music).
    static constexpr int kSkipMs = 50;
    static float ClickSample(int64_t offsetInBeat, bool accent, float gain, int64_t beatFrames) noexcept;

private:
    // settings (UI -> audio)
    std::atomic<bool> m_enabled{false}, m_everyPass{false}, m_align{false};
    std::atomic<int> m_bars{1}, m_beatsN{2};
    std::atomic<float> m_gain{0.8f};
    std::atomic<double> m_beatSrc{22050.0};
    std::atomic<int> m_bpb{4};
    std::atomic<int64_t> m_loopStart{-1};
    std::function<int64_t()> m_loopStartQuery;            // UI thread only
    mutable std::mutex m_barsMutex;                       // setTempo / layoutFor (UI); try_lock on the audio thread
    std::vector<int64_t> m_barStarts, m_beatGrid;
    int64_t m_barIndex0 = -1;                             // index in m_beatGrid of a bar line (-1 = none known)
    // Layout for a count-in entering at `entry`; the caller holds m_barsMutex (or the grid is not used).
    void layoutLocked(int64_t entry, double speed, int clicks, int bpb, bool useGrid, CountInLayout& out) const noexcept;
    // Layouts: slots 0..2 are written by the UI thread, 3 by the audio thread (loop passes). m_pub is the
    // latest plan, m_cur the one being rendered (taken from m_pub when a count-in starts, at offset 0).
    CountInLayout m_slots[4];
    std::atomic<int> m_pub{-1}, m_cur{-1};
    const CountInLayout* shown() const noexcept;

    // current plan (written by plan(): UI thread before the engine picks it up,
    // or the audio thread for LoopPass)
    std::atomic<int64_t> m_planBeatFrames{22050};
    std::atomic<int> m_planBeats{0}, m_planBpb{4};
    std::atomic<int> m_curBeat{-1};
    std::atomic<int> m_preview{-1};

    mutable std::mutex m_infoMutex;                       // try_lock on the audio thread
    CountInPlanInfo m_info;
    CountInPlanInfo m_startInfo;
};

class CountIn {
public:
    static CountIn& Get();

    // UI thread.
    const CountInSettings& settings() const { return m_settings; }
    void setSettings(const CountInSettings& s);          // persists, notifies
    void setEnabled(bool on) { auto s = m_settings; s.enabled = on; setSettings(s); }
    std::shared_ptr<CountInGenerator> generator() const { return m_gen; }
    void addListener(std::function<void()> fn) { m_listeners.push_back(std::move(fn)); }
    // Automated runs (--screenshot, --render-wav, --exit-after): start from the
    // defaults (count-in off) and never save, so renders do not depend on, or
    // change, what the user chose in the app.
    void useDefaultsForAutomation();

private:
    CountIn();
    void load();
    void save() const;
    CountInSettings m_settings;
    std::shared_ptr<CountInGenerator> m_gen;
    std::vector<std::function<void()>> m_listeners;
    bool m_persist = true;
};

// Logs the last count-in plan (no-op while count-in is off):
// "count-in: <what>: N clicks, beat B frames (X BPM = song Y BPM x speed S), accent every K,
//  clicks at output frames 0,B,..; music at output frame F = source frame P".
// `start`: log the plan playback/the render started with (startPlan()) instead of the last one.
void LogCountInPlan(const char* what, bool start = false);
// The same facts as JSON (an object).
std::string CountInPlanJson();
// --count-in-report <json>: written by LogCountInPlan(.., true) after --render-wav. Every count-in of the
// render with each click's output frame, grid position, beat of the bar and accent, plus the song's grid.
void SetCountInReportPath(std::string path);
// One layout as JSON (an object); `outBase` = the render's output frame of its first click.
std::string CountInLayoutJson(const CountInLayout& l, int64_t outBase, const std::vector<int64_t>* beatGrid = nullptr);

// Test helper: positions of count-in clicks in rendered output (exact match of
// the synthesized click's first 48 samples on both channels, so music never
// matches by chance). `gain` = volume / 100, `beatFrames` = output frames per beat.
struct FoundClick { int64_t frame; bool accent; float peak; };
std::vector<FoundClick> FindCountInClicks(const std::vector<float>& interleaved, int64_t beatFrames, float gain);

} // namespace rm
