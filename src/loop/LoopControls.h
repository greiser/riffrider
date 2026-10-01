#pragma once
// Loop / section practice UI and logic. Owned by: loop/region piece.
//
// LoopControls is the transport-row widget ([Loop] A-B readout, snap, menu)
// and also the brain of the loop piece: it owns the audio-thread controller,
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

    // ---- sections ----------------------------------------------------------------
    const std::vector<Section>& sections() const { return m_state.sections; }
    int addSection(const std::string& name, int64_t a, int64_t b);
    int addLoopAsSection();
    void renameSection(int i, const std::string& name);
    void removeSection(int i);
    void loopSection(int i, bool seekToStart = true);
    int sectionAt(int64_t f) const;
    int activeSection() const;           // section matching the loop exactly, -1 if none
    void splitSectionAt(int64_t f);
    void detectSections(bool replace);   // (re)create auto sections from the analysis
    std::string nextSectionName() const;

    // ---- operations ----------------------------------------------------------------
    void loopCurrentBar(int nBars = 1);
    void loopCurrentSection();
    void setEdgeAtPlayhead(bool endEdge);
    void nudgeEdge(bool endEdge, int dir, bool fine);
    void scaleLength(bool doubleIt);
    void shiftLoop(int dir);
    // Snap a frame to bars/beats/section edges/playhead within `tolPx` screen pixels.
    int64_t snap(int64_t f, int tolPx = 9) const;
    bool snapEnabled() const;
    double framesPerPixel() const;

    // ---- trainer -------------------------------------------------------------------
    TrainerSettings trainer() const;
    void setTrainer(const TrainerSettings& t);
    void setCrossfadeMs(double ms);

    // Views register here to repaint when anything changes.
    void addListener(std::function<void()> fn) { m_listeners.push_back(std::move(fn)); }
    void notify();
    void commit() { scheduleSave(); }   // persist the current state soon
    // Set by the side panel: start inline renaming of section i.
    std::function<void(int)> onRenameRequest;
    // Context menu for a section (shared by the lane and the sections list).
    void showSectionMenu(wxWindow* where, int section);

private:
    void onTrack(const AudioDataPtr& audio, const std::string& path);
    void onTimer(wxTimerEvent&);
    void onCharHook(wxKeyEvent& e);
    void onAnalysisDone();
    void rebuildGrid();
    void applyTrainer();
    void scheduleSave();
    void sync();
    void showMenu();
    int beatIndexNear(int64_t f, int64_t tol) const;

    std::shared_ptr<ABLoopController> m_ctrl;
    WaveformPanel* m_wave;
    LoopLane* m_lane = nullptr;
    LoopSidePanel* m_side = nullptr;
    ui::Button* m_toggle = nullptr;
    ui::Caption* m_label = nullptr;
    ui::Switch* m_snap = nullptr;
    ui::Button* m_menuBtn = nullptr;
    ui::Button* m_barBtn = nullptr;
    ui::Button* m_saveBtn = nullptr;
    wxTimer m_timer, m_saveTimer;

    AudioDataPtr m_audio;
    std::string m_path;
    int64_t m_a = 0, m_b = 0;
    SongLoopState m_state;
    SongAnalysis m_analysis;
    std::vector<int64_t> m_bars, m_beats;
    bool m_analysisReady = false;
    struct Job;
    std::shared_ptr<Job> m_job;
    std::vector<std::function<void()>> m_listeners;
    int m_lastPasses = -1;
    double m_lastTrainerSpeed = -1;
    bool m_edgeDrag = false;
    bool m_edgeDragB = false;
};

} // namespace rm
