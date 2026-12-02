#pragma once
// Loop / section practice UI and logic. Owned by: loop/region piece.
//
// LoopControls is the brain of the loop piece (a hidden window: since round 4
// polish its controls live in the LOOP RANGE card, so the loop range is shown
// and edited in exactly one place): it owns the audio-thread controller,
// the song analysis (beats/bars/auto sections), the per-song sections list and
// trainer settings, snapping, keyboard shortcuts and the loop operations.
//
// It creates two more windows as siblings (children of the Practice panel),
// which PracticePanel places in its layout:
//   lane()       - bar ruler + section chips + draggable A/B loop handles,
//                  placed directly above the waveform (same width)
//   sidePanel()  - Sections list, trainer (count-in, auto speed-up), tempo
//
// Shortcuts (Practice tab, when no text field has focus):
//   L            loop on/off              [  /  ]     set A / B at playhead
//   B            loop current bar         Shift+B     loop current section
//   Ctrl+Left/Right        nudge A by a beat (Alt: 10 ms)
//   Ctrl+Shift+Left/Right  nudge B by a beat (Alt: 10 ms)
//   Ctrl+Up / Ctrl+Down    double / halve loop length
//   PgUp / PgDn            move the loop back / forward by its length
//   M            save loop as a section    1..9       loop section N
//   T            trainer speed-up on/off   C          count-in on/off
#include "loop/LoopController.h"
#include "loop/LoopRange.h"
#include "loop/LoopStore.h"
#include "loop/SongAnalysis.h"

#include <wx/panel.h>
#include <wx/timer.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>


namespace rm {

namespace ui { class Button; class Caption; class Switch; }
class WaveformPanel;
class LoopLane;
class LoopSidePanel;
class LoopRangePanel;

// One label per section, unique without case ("B1", "B3", "B2" for B, B, B2). Pure; self-tested.
std::vector<std::string> SectionLabels(const std::vector<Section>& secs);

struct TrainerSettings {
    int countInBeats = 0;          // 0 = off
    bool countInEveryPass = false;
    bool speedUp = false;
    int speedStart = 70, speedStep = 5, speedEvery = 2, speedTarget = 100;   // %, passes
};

class LoopControls : public wxPanel {
public:
    LoopControls(wxWindow* parent, WaveformPanel* waveform);
    ~LoopControls() override;

    wxWindow* lane() const;
    wxWindow* sidePanel() const;
    WaveformPanel* waveform() const { return m_wave; }
    std::shared_ptr<ABLoopController> controller() const { return m_ctrl; }

    // ---- loop region (frames) --------------------------------------------------
    void setRegion(int64_t a, int64_t b, bool enable);
    void clear();
    void setEnabled(bool on);
    // Round 9 loop-feel: make the waveform highlight the loop, exactly (zero-cross refinement only when it
    // is on), and turn the loop on; `play` also starts playback at its start (the "Loop this" chip).
    // False when there is no highlight of at least 50 ms.
    bool loopHighlight(bool play);
    // Round 9 loop-feel i3: the highlight was made after the loop last changed or was turned off (so L on loops it);
    // a highlight made while the loop was on (Ctrl+drag) is not, and L off / on brings the loop back instead.
    bool highlightNewerThanLoop() const;
    // What the last turn-on did: none yet, looped the highlight, brought the loop back, looped the bar (live report).
    enum class LastOn { None, Highlight, Restored, Bar };
    LastOn lastOn() const { return m_lastOn; }
    // Round 9 loop-feel i4: what turning the loop on would do NOW (setEnabled(true) follows exactly this), so every
    // tool tip can say it: loop the highlight (a, b = the range it would loop), bring the loop back (KeepHighlight:
    // a highlight of another part stays for editing), loop the bar under the playhead, or nothing (on already / no song).
    enum class TurnOn { AlreadyOn, Highlight, Restore, RestoreKeepHighlight, Bar, Nothing };
    TurnOn turnOnAction(int64_t* a = nullptr, int64_t* b = nullptr) const;
    // The tool tip of both Loop buttons (transport bar, Loop & sections panel): the rule, stated for the state the
    // song is in now (updated while it shows). chipTip / dragTipLoopOffText: the waveform's "Loop this" tip and its lanes' tip
    // line for a drag while the loop is off, likewise for now.
    wxString loopButtonTip() const;
    wxString chipTip() const;
    wxString dragTipLoopOffText() const;
    static const char* turnOnName(TurnOn t);
    // What a press at client x of the waveform / lane grabs of a loop drawn from xa to xb: WaveformPanel::LoopHit
    // (start / end edge within kEdgeTolDip outside and up to a quarter of the loop inside, else move when
    // `moveZone`). The same tolerances on the waveform and on the bar ruler.
    int loopHitX(int x, int xa, int xb, bool moveZone) const;
    int edgeInsidePx(int widthPx) const;   // how far inside a loop of this width its edges are grabbed
    static constexpr int kEdgeTolDip = 8;
    // On the rulers (time ruler, bar ruler) the move grip of a loop is at least WaveformPanel::kLoopMoveMinDip wide,
    // centered on the loop; where it reaches past a narrow loop, its edges are grabbed within kEdgeNearDip of their
    // lines there (on the lanes, from kEdgeTolDip outside as always).
    static constexpr int kEdgeNearDip = 3;
    // --loop-live-report: rewrite this JSON file whenever the loop, the highlight or what the pointer shows changes.
    void setLiveReport(const std::string& path) { m_livePath = path; m_liveLast.clear(); }
    std::string liveStateJson() const;
    bool enabled() const { return m_ctrl->enabled(); }
    bool hasRegion() const { return m_b > m_a; }
    int64_t loopA() const { return m_a; }
    int64_t loopB() const { return m_b; }
    int64_t length() const;              // track length (frames)
    int64_t playhead() const;

    // ---- analysis ----------------------------------------------------------------
    bool analysisReady() const { return m_analysisReady; }
    void waitForAnalysis();              // blocks (CLI use)
    const SongAnalysis& analysis() const { return m_analysis; }
    const std::vector<int64_t>& bars() const { return m_bars; }     // bar starts, cover the song
    const std::vector<int64_t>& beats() const { return m_beats; }   // beat grid, covers the song
    int barIndexAt(int64_t f) const;     // bar containing f (0-based), -1 if no grid
    int barNear(int64_t f, int64_t tol = 441) const;   // bar line within tol frames of f, else -1
    double beatFrames() const;
    void setBarOneAt(int64_t f);         // shift downbeat to the beat nearest f
    // Time signature: beats per bar 2..7, 0 = as detected (3/4 or 4/4). Per song, persisted;
    // drives the bar grid, bar-based loops and the count-in length / accents.
    // `persist` false (CLI --time-sig): this session only, never written to the song's store.
    void setBeatsPerBar(int n, bool persist = true);
    int beatsPerBarOverride() const { return m_sessionBpb >= 0 ? m_sessionBpb : m_state.beatsPerBar; }

    // ---- sections ----------------------------------------------------------------
    const std::vector<Section>& sections() const { return m_state.sections; }
    int addSection(const std::string& name, int64_t a, int64_t b);
    void setSections(std::vector<Section> secs);   // replace the list as given (flags kept; self-tests restore with it)
    int addLoopAsSection();
    void renameSection(int i, const std::string& name);
    void removeSection(int i);
    void clearSections();                // every section of this song, yours and detected (the loop stays)
    // "Clear all sections" as the buttons and menus do it: asks first (no undo), then clears. True when cleared.
    bool clearSectionsAsk(wxWindow* parent);
    void loopSection(int i, bool seekToStart = true);
    int sectionAt(int64_t f) const;
    int activeSection() const;           // section matching the loop exactly, -1 if none
    void splitSectionAt(int64_t f);
    // (Re)create the detected sections from the analysis. Sections you saved or edited are kept as
    // they are (detected ones fill only the time they leave free); replaceAll drops them too.
    void detectSections(bool replaceAll = false);
    std::string nextSectionName() const;

    // ---- operations ----------------------------------------------------------------
    void loopCurrentBar(int nBars = 1);
    void loopCurrentSection();
    void setEdgeAtPlayhead(bool endEdge);
    void nudgeEdge(bool endEdge, int dir, bool fine);
    void scaleLength(bool doubleIt);
    void shiftLoop(int dir);
    // Snap a frame to bars/beats/section edges/playhead within `tolPx` screen pixels.
    // `ignore` (>= 0): targets within one pixel of that frame are skipped (a dragged edge's own start position).
    int64_t snap(int64_t f, int tolPx = 9, bool atPlayhead = false, int64_t ignore = -1, int64_t ignore2 = -1) const;   // atPlayhead: f is the playhead (keys [ ])
    // Snap for a mouse drag of a loop edge that started at `origin` (round 9 loop-feel, precise drags): what sits
    // at the edge's own start position (the playhead after L or Stop, the bar or section it was on) does not pull
    // it back until the pointer has once left that position by more than the snap reach (`armed` remembers that
    // for this drag; start it false). Other targets snap as usual.
    // `other` (>= 0): the loop's other edge; what sits there (the playhead on the loop start) is never a target for this one.
    int64_t snapDrag(int64_t f, int64_t origin, bool& armed, int64_t other = -1) const;
    bool snapEnabled() const;            // the Snap switch is on and Alt is not held
    bool snapOn() const { return m_snapOn; }
    void setSnapOn(bool on) { m_snapOn = on; notify(); }
    // The "Loop tools" menu (every loop action with its shortcut), dropped below `anchor`, or at `at`
    // (client coordinates of `anchor`: a right-click on the bar ruler).
    void showMenu(wxWindow* anchor, wxPoint at = wxDefaultPosition);
    // Unique, informative label of section i for every view: a name used by more than one
    // section is numbered ("B1", "B2", "Verse 1", "Verse 2"); the stored name is unchanged.
    std::string sectionLabel(int i) const;
    // Index of the section whose label (or stored name) is `name`, case-insensitive; -1 if none.
    int sectionByLabel(const std::string& name) const;
    // Length of a range in bars of the beat grid: "8 bars", "1 bar", "4.5 bars" ("" without a grid).
    std::string barsText(int64_t a, int64_t b) const;
    // Loop summary for the Loop range card: "on", "on - pass 3", "off", "" (no loop).
    std::string loopStateText() const;
    double framesPerPixel() const;

    // ---- exact ranges (typed values, nudging, zero crossings) ------------------
    // Snapshot of the bar/beat grid for bars.beats.ticks.
    BeatGrid grid() const;
    // THE code path for every typed range value: the Loop range fields, the
    // Sections list start/end editors and the CLI (--loop-type, --section-type,
    // --loop-range-check) all end here. target -1 = the loop, >= 0 = section
    // index. Parses `text` (see LoopRange.h), applies the zero-crossing snap when
    // it is on, validates and sets. Returns false and an error message when the
    // text does not parse or gives an empty range.
    bool typeRange(int target, RangeEdge edge, RangeUnit unit, const std::string& text, std::string* error = nullptr);
    // Set one edge (Length = new end) of the loop or a section to a resolved frame.
    bool setRangeEdge(int target, RangeEdge edge, int64_t frame, std::string* error = nullptr);
    enum class NudgeStep { Sample = 0, Ms1, Ms10, Beat, Bar };
    NudgeStep nudgeStep() const { return m_nudgeStep; }
    void setNudgeStep(NudgeStep s) { m_nudgeStep = s; notify(); }
    // Move an edge of the loop / a section by `dir` steps (Length moves the end).
    void nudge(int target, RangeEdge edge, int dir, NudgeStep step);
    int64_t nudgedFrame(int64_t f, int dir, NudgeStep step) const;
    bool zeroCross() const { return m_state.zeroCross; }
    void setZeroCross(bool on);
    int64_t zeroCrossNear(int64_t f) const;   // nearest zero crossing within 10 ms (f if none)
    int64_t refineEdge(int64_t f) const { return zeroCross() ? zeroCrossNear(f) : f; }
    int64_t rangeStart(int target) const;
    int64_t rangeEnd(int target) const;
    // Change a section's range; returns its (possibly new, list is sorted) index.
    int setSectionRange(int i, int64_t a, int64_t b);
    int lastEditedSection() const { return m_lastEdited; }   // index after the last setSectionRange
    // What the last typed section edit did to its neighbors (trimmed / followed /
    // clamped), empty when nothing else changed. Shown in the Sections list status.
    const std::string& lastEditNote() const { return m_lastEditNote; }
    // Resolve a typed edit of section i against its neighbors (see LoopControls.cpp);
    // may clamp a/b and trim neighbors; false (+ why) when there is no room.
    bool fitSectionEdit(int i, RangeEdge edge, int64_t& a, int64_t& b, std::string& why);
    LoopRangePanel* rangePanel() const;
    LoopSidePanel* sidePanelImpl() const { return m_side; }

    // ---- trainer -------------------------------------------------------------------
    TrainerSettings trainer() const;
    void setTrainer(const TrainerSettings& t);
    // Test harnesses (--count-in-check): hold the song's saved speed-up off for this session
    // without changing or saving it; false applies the saved trainer again.
    void suspendSpeedTrainer(bool on) { m_speedUpSuspended = on; applyTrainer(); }
    void setCrossfadeMs(double ms);

    // Views register here to repaint when anything changes.
    void addListener(std::function<void()> fn) { m_listeners.push_back(std::move(fn)); }
    void notify();
    void commit() { scheduleSave(); }   // persist the current state soon
    // Set by the side panel: start inline renaming of section i.
    std::function<void(int)> onRenameRequest;
    // Context menu for a section (shared by the lane and the sections list).
    void showSectionMenu(wxWindow* where, int section);

    // ---- audio edits (edit piece) --------------------------------------------------
    // Practice markers that belong to one version of the audio: the edit piece keeps one
    // per undo state, so undo/redo bring back exactly the sections, loop and grid of that state.
    struct EditSnapshot {
        SongLoopState state;
        int64_t a = 0, b = 0;
        bool on = false;
        SongAnalysis analysis;
        bool ready = false;
    };
    EditSnapshot editSnapshot();                     // waits for the analysis first
    void restoreEditSnapshot(const EditSnapshot& s, const AudioDataPtr& audio);
    // The audio changed structurally: move sections, the loop and the beat grid with it
    // (map: old frame -> new frame). Sections and a loop that collapse to nothing are dropped.
    void applyAudioEdit(const AudioDataPtr& audio, const std::function<int64_t(int64_t)>& map);
    // Level-only edit (same length): point at the new audio, keep every marker.
    void setAudioSameTimeline(const AudioDataPtr& audio) { m_audio = audio; }
    // Where the per-song state is saved: "" while the audio has unsaved edits (the markers
    // no longer fit the file on disk), the saved file's path after Save / Save As.
    void setPersistPath(const std::string& path);

    // ---- several songs (library piece, round 8) ------------------------------------
    // The analysis of a song already analyzed this session: the next onTrack for exactly this path
    // and length uses it instead of analyzing again (switching back to a song is instant).
    void primeAnalysis(const std::string& path, int64_t frames, const SongAnalysis& a);
    // ... or the background analysis that was still running when the song was left (it keeps running; the
    // next onTrack for this path and length takes it over instead of starting another one).
    void primeRunningAnalysis(const std::string& path, int64_t frames, std::shared_ptr<void> job);
    // The analysis of the current song's file as decoded (kept through edits of its audio), once finished.
    bool analysisForReuse(SongAnalysis& out);
    // The current song's analysis while it is still running (null when finished or none): hand it to
    // primeRunningAnalysis on the way back.
    std::shared_ptr<void> runningAnalysis() const;
    // Round 13 (startup): starts the beat analysis of `audio` on a thread of its own now (the song the app reopens, as
    // soon as it is decoded, before the window exists); hand it to primeRunningAnalysis. `onThread` runs first on that
    // thread (the startup raises its priority).
    static std::shared_ptr<void> StartAnalysis(const AudioDataPtr& audio, std::function<void()> onThread = {});
    int analysisPasses() const { return m_analysisPassCount; }   // background analysis passes finished this session
    int analysisReuses() const { return m_analysisReuseCount; }  // songs switched back to with their analysis kept
    int analysisTakeovers() const { return m_analysisTakeoverCount; }   // ... with their analysis still running

private:
    void onTrack(const AudioDataPtr& audio, const std::string& path);
    void onTimer(wxTimerEvent&);
    void onCharHook(wxKeyEvent& e);
    void onAnalysisDone();
    void rebuildGrid();
    void applyTrainer();
    void scheduleSave();
    void sync();
    int beatIndexNear(int64_t f, int64_t tol) const;

    std::shared_ptr<ABLoopController> m_ctrl;
    WaveformPanel* m_wave;
    LoopLane* m_lane = nullptr;
    LoopSidePanel* m_side = nullptr;
    bool m_snapOn = true;
    wxTimer m_timer, m_saveTimer;

    AudioDataPtr m_audio;
    std::string m_path;
    int64_t m_a = 0, m_b = 0;
    SongLoopState m_state;
    int m_sessionBpb = -1;
    std::string m_primedPath;
    int64_t m_primedFrames = -1;
    SongAnalysis m_primed;
    bool m_analysisReused = false;
    std::shared_ptr<void> m_primedJob;   // a running analysis handed back (primeRunningAnalysis)
    SongAnalysis m_fileAnalysis;         // the file's analysis as computed (before any meter override or edit)
    bool m_fileAnalysisOk = false;
    int m_analysisPassCount = 0, m_analysisReuseCount = 0, m_analysisTakeoverCount = 0;      // onAnalysisDone is handing over a primed (earlier) result
    int64_t m_fileFrames = -1;           // length of the audio onTrack was given (the file's decode)               // CLI --time-sig for this song only (-1 = none, 0 = detected)
    SongAnalysis m_analysis;
    std::vector<int64_t> m_bars, m_beats;
    bool m_analysisReady = false;
    struct Job;
    std::shared_ptr<Job> m_job;
    std::vector<std::function<void()>> m_listeners;
    int m_lastPasses = -1;
    double m_lastTrainerSpeed = -1;
    bool m_speedUpSuspended = false;
    bool m_edgeDrag = false;
    bool m_edgeDragB = false;
    bool m_edgeDragSel = false;       // the edit selection matched the loop when the edge drag began: it follows
    uint64_t m_selSerialSeen = 0;     // waveform selection serial when the loop last changed or was turned off
    LastOn m_lastOn = LastOn::None;
    wxString fmtRange(int64_t a, int64_t b) const;   // "1:00.071-1:03.952" for messages
    bool m_moveDrag = false, m_movePending = false;   // drag of the whole loop on the waveform's ruler
    int m_moveDownX = 0;
    int64_t m_moveDownFrame = 0, m_moveOrigA = 0, m_moveOrigB = 0;
    bool m_moveWasInside = false;
    int64_t m_dragOrigA = 0, m_dragOrigB = 0;   // the loop when an edge / move drag began (snapDrag)
    bool m_armedA = false, m_armedB = false;
    int64_t m_edgeGrab = 0;           // edge frame minus the frame under the pointer when the edge was grabbed
    bool m_selHiddenWithLoop = false;  // L turned the loop off and took its highlight along: L on brings it back
    std::string m_livePath, m_liveLast;
    wxString m_loopTip;               // loopButtonTip() as last pushed to the Loop buttons (onTimer)
    long long m_liveWallMs = 0;
    void writeLiveReport();
    NudgeStep m_nudgeStep = NudgeStep::Ms10;
    int m_lastEdited = -1;
    std::string m_lastEditNote;
};

} // namespace rm
