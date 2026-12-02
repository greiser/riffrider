#include "loop/LoopControls.h"
#include <wx/msgdlg.h>
#include "app/AppContext.h"
#include "app/Log.h"
#include "app/PracticePanel.h"
#include "countin/CountIn.h"
#include "loop/LoopLane.h"
#include "loop/LoopRangePanel.h"
#include "loop/LoopSidePanel.h"
#include "stretch/SpeedControl.h"
#include "ui/Widgets.h"
#include "waveform/WaveformPanel.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/utils.h>
#include <wx/filefn.h>
#include <wx/time.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <atomic>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <thread>

namespace rm {

struct LoopControls::Job {
    std::atomic<bool> done{false};
    SongAnalysis result;
};

namespace {
enum {
    ID_Toggle = wxID_HIGHEST + 400, ID_SetA, ID_SetB, ID_Bar, ID_Bars2, ID_Bars4, ID_Section, ID_NudgeAL, ID_NudgeAR,
    ID_NudgeBL, ID_NudgeBR, ID_Double, ID_Halve, ID_Prev, ID_Next, ID_AddSection, ID_Detect, ID_DetectAll, ID_BarOne, ID_ClearLoop, ID_ClearSections,
};
constexpr int64_t kMinLoop = kEngineSampleRate / 20;   // 50 ms
} // namespace

LoopControls::LoopControls(wxWindow* parent, WaveformPanel* waveform)
    : wxPanel(parent), m_ctrl(std::make_shared<ABLoopController>(&AppContext::Get().engine())), m_wave(waveform),
      m_timer(this), m_saveTimer(this)
{
    CountIn::Get().addListener([this] { applyTrainer(); sync(); });
    // No toolbar of its own any more: loop on/off, Snap, Loop tools and Save as section are in the
    // LOOP RANGE card (LoopRangePanel), the one place that shows and edits the loop range.
    SetBackgroundColour(parent->GetBackgroundColour());
    Hide();

    m_lane = new LoopLane(parent, this);
    m_side = new LoopSidePanel(parent, this);

    auto& engine = AppContext::Get().engine();
    engine.setLoopController(m_ctrl);


    // A drag on the waveform that becomes the loop (Link on, or the loop is on: round 9 loop-feel, the
    // loop follows the highlight) loops EXACTLY the dragged part: no grid snap, so the loop and the
    // highlight are one range (zero-crossing refinement only when the user switched it on).
    m_wave->onRangeSelected = [this](int64_t a, int64_t b) {
        if (!m_wave->hasSelection() || m_wave->selectionStart() != a || m_wave->selectionEnd() != b) m_wave->setSelection(a, b);
        loopHighlight(false);
    };
    // A selection typed into the waveform's Selection fields is exact: no grid snap
    // (zero-crossing refinement only when the user switched it on, as for typed loop fields).
    m_wave->onRangeTyped = [this](int64_t a, int64_t b) {
        a = std::clamp<int64_t>(refineEdge(a), 0, length());
        b = std::clamp<int64_t>(refineEdge(b), 0, length());
        if (b - a < 1) return;
        setRegion(a, b, true);
        const int64_t ph = playhead();
        if (ph < a || ph > b) AppContext::Get().engine().seek(a);
        scheduleSave();
    };
    m_wave->onLoopHighlight = [this] { loopHighlight(true); };
    // Round 9 loop-feel i4: the waveform's tips say what L does now (the same rule as setEnabled).
    m_wave->chipTipText = [this] { return chipTip(); };
    m_wave->dragTipLoopOffText = [this] { return dragTipLoopOffText(); };

    // Grab the loop directly on the waveform: its edges on the lanes and on the time ruler, the
    // whole loop (move) on the ruler between them. These handlers are bound after the waveform's
    // own, so wx calls them first; we only consume the events when the mouse is on the loop.
    auto hitAt = [this](const wxPoint& p) {
        // Only a loop that is on is drawn, so only it can be grabbed; the overview and the status
        // strip keep their own gestures, and the "Loop this" chip stays a button.
        if (!hasRegion() || !enabled()) return int(WaveformPanel::LoopHitNone);
        const bool onRuler = m_wave->rulerArea().Contains(p);
        if (!onRuler && !m_wave->waveArea().Contains(p)) return int(WaveformPanel::LoopHitNone);
        if (const wxRect chip = m_wave->loopChipRect(); !chip.IsEmpty() && chip.Contains(p)) return int(WaveformPanel::LoopHitNone);
        return loopHitX(p.x, m_wave->frameToX(m_a), m_wave->frameToX(m_b), onRuler);
    };
    // A second press soon after a click is a double-click to wx: on the loop's edges or grip it grabs them all the
    // same (round 9 loop-feel i2: a quick re-grab of an edge never zooms instead).
    const auto grab = [this, hitAt](wxMouseEvent& e) {
        const int hit = hitAt(e.GetPosition());
        if (hit == WaveformPanel::LoopHitNone) { e.Skip(); return; }
        const int64_t down = m_wave->xToFrame(e.GetX());
        if (hit == WaveformPanel::LoopHitMove) {
            m_movePending = true;
            m_moveDownX = e.GetX();
            m_moveDownFrame = down;
            m_moveOrigA = m_a;
            m_moveOrigB = m_b;
            const int64_t ph = playhead();
            m_moveWasInside = ph >= m_a && ph <= m_b;
        } else {
            m_edgeDrag = true;
            m_edgeDragB = hit == WaveformPanel::LoopHitEnd;
            // keep the grab offset: the edge moves by what the pointer moves, it never jumps to the pointer
            m_edgeGrab = (m_edgeDragB ? m_b : m_a) - down;
        }
        m_dragOrigA = m_a;
        m_dragOrigB = m_b;
        m_armedA = m_armedB = false;
        m_edgeDragSel = m_wave->hasSelection() && m_wave->selectionStart() == m_a && m_wave->selectionEnd() == m_b;
        m_wave->SetFocus();
        if (!m_wave->HasCapture()) m_wave->CaptureMouse();
    };
    m_wave->Bind(wxEVT_LEFT_DOWN, grab);
    m_wave->Bind(wxEVT_LEFT_DCLICK, grab);
    m_wave->Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (m_edgeDrag) {
            int64_t f = std::clamp<int64_t>(m_wave->xToFrame(e.GetX()) + m_edgeGrab, 0, length());
            f = m_edgeDragB ? snapDrag(f, m_dragOrigB, m_armedB, m_a) : snapDrag(f, m_dragOrigA, m_armedA, m_b);
            if (m_edgeDragB) setRegion(m_a, std::max(f, m_a + kMinLoop), enabled());
            else setRegion(std::min(f, m_b - kMinLoop), m_b, enabled());
            if (m_edgeDragSel) m_wave->setSelection(m_a, m_b);
            return;
        }
        if (m_movePending && std::abs(e.GetX() - m_moveDownX) >= FromDIP(3)) { m_movePending = false; m_moveDrag = true; }
        if (m_moveDrag) {
            const int64_t w = m_moveOrigB - m_moveOrigA, len = length();
            const int64_t a0 = std::clamp<int64_t>(m_moveOrigA + (m_wave->xToFrame(e.GetX()) - m_moveDownFrame), 0, len - w);
            // snap whichever edge lands nearer a snap target
            const int64_t sa = snapDrag(a0, m_dragOrigA, m_armedA), sb = snapDrag(a0 + w, m_dragOrigB, m_armedB);
            const int64_t da = sa - a0, db = sb - (a0 + w);
            int64_t a = a0;
            if (da != 0 && (db == 0 || std::llabs(da) <= std::llabs(db))) a = sa;
            else if (db != 0) a = sb - w;
            a = std::clamp<int64_t>(a, 0, len - w);
            setRegion(a, a + w, enabled());
            if (m_edgeDragSel) m_wave->setSelection(m_a, m_b);
            return;
        }
        if (m_movePending) return;
        e.Skip();   // the waveform shows the resize / move cursor through loopHitAt
    });
    m_wave->loopHitAt = hitAt;
    m_wave->Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        if (!m_edgeDrag && !m_moveDrag && !m_movePending) { e.Skip(); return; }
        if (m_wave->HasCapture()) m_wave->ReleaseMouse();
        if (m_movePending) {
            // a click on the loop's ruler bar: play from there, as a click on the ruler does
            AppContext::Get().engine().seek(std::clamp<int64_t>(m_wave->xToFrame(e.GetX()), 0, length()));
        } else if (m_moveDrag) {
            m_ctrl->resetPasses();
            const int64_t ph = playhead();
            if (m_moveWasInside && (ph < m_a || ph > m_b)) AppContext::Get().engine().seek(m_a);
        }
        m_edgeDrag = m_moveDrag = m_movePending = false;
        scheduleSave();
    });
    m_wave->Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent& e) {
        if (m_edgeDrag || m_moveDrag || m_movePending) m_edgeDrag = m_moveDrag = m_movePending = false; else e.Skip();
    });

    AppContext::Get().addTrackListener([this](const AudioDataPtr& a, const std::string& p) { onTrack(a, p); });

    if (wxWindow* top = wxGetTopLevelParent(this)) top->Bind(wxEVT_CHAR_HOOK, &LoopControls::onCharHook, this);
    Bind(wxEVT_TIMER, &LoopControls::onTimer, this, m_timer.GetId());
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        if (m_path.empty()) return;
        m_state.loopA = m_a;
        m_state.loopB = m_b;
        m_state.loopOn = enabled();
        SaveSongLoopState(m_path, m_state);
    }, m_saveTimer.GetId());
    m_timer.Start(50);
    sync();
}

LoopControls::~LoopControls()
{
    m_timer.Stop();
    if (m_saveTimer.IsRunning()) {
        m_saveTimer.Stop();
        if (!m_path.empty()) {
            m_state.loopA = m_a; m_state.loopB = m_b; m_state.loopOn = enabled();
            SaveSongLoopState(m_path, m_state);
        }
    }
    if (wxWindow* top = wxGetTopLevelParent(this)) top->Unbind(wxEVT_CHAR_HOOK, &LoopControls::onCharHook, this);
}

wxWindow* LoopControls::lane() const { return m_lane; }
wxWindow* LoopControls::sidePanel() const { return m_side; }

int64_t LoopControls::length() const { return m_audio ? m_audio->frames() : 0; }
int64_t LoopControls::playhead() const { return AppContext::Get().engine().position(); }

void LoopControls::notify()
{
    for (auto& l : m_listeners) l();
}

// ---------------------------------------------------------------------------
// Track / analysis
// ---------------------------------------------------------------------------
void LoopControls::onTrack(const AudioDataPtr& audio, const std::string& path)
{
    if (m_saveTimer.IsRunning()) {
        // A song left within 0.4 s of a loop change keeps that loop (the pending save had only the sections).
        m_saveTimer.Stop();
        if (!m_path.empty()) {
            m_state.loopA = m_a; m_state.loopB = m_b; m_state.loopOn = enabled();
            SaveSongLoopState(m_path, m_state);
        }
    }
    m_audio = audio;
    if ((audio ? path : std::string()) != m_path) m_sessionBpb = -1;   // a CLI time signature belongs to its song
    m_path = audio ? path : std::string();
    m_a = m_b = 0;
    m_ctrl->setRegion(0, 0);
    m_ctrl->setEnabled(false);
    m_ctrl->resetPasses();
    m_analysis = SongAnalysis{};
    m_bars.clear();
    m_beats.clear();
    m_analysisReady = false;
    m_state = SongLoopState{};
    if (!m_path.empty()) {
        if (LoadSongLoopState(m_path, m_state)) Log("loop: restored %zu sections for this song", m_state.sections.size());
        const int64_t len = audio->frames();
        if (m_state.loopB > m_state.loopA && m_state.loopB <= len) {
            m_a = m_state.loopA;
            m_b = m_state.loopB;
            m_ctrl->setRegion(m_a, m_b);
            m_ctrl->setEnabled(m_state.loopOn);
        }
    }
    m_fileFrames = audio ? audio->frames() : -1;
    m_fileAnalysisOk = false;
    m_fileAnalysis = SongAnalysis{};
    const bool primed = audio && !m_primedPath.empty() && m_primedPath == path && m_primedFrames == audio->frames();
    if (primed && m_primedJob) {
        // Its analysis was still running when the song was left: take it over (no second pass).
        m_job = std::static_pointer_cast<Job>(m_primedJob);
        m_primedJob.reset();
        ++m_analysisTakeoverCount;
        Log("loop: the analysis started earlier for this song is still running: taken over (no new pass)");
        m_primedPath.clear();
        m_primedFrames = -1;
        if (m_job->done.load()) onAnalysisDone();
    } else if (primed) {
        // Analyzed earlier this session (library): the same result, without the background pass.
        auto job = std::make_shared<Job>();
        job->result = std::move(m_primed);
        job->done = true;
        m_job = job;
        m_primedPath.clear();
        m_primedFrames = -1;
        m_primed = SongAnalysis{};
        m_analysisReused = true;
        onAnalysisDone();
        m_analysisReused = false;
    } else if (audio) {
        m_primedPath.clear();
        m_primedJob.reset();
        auto job = std::make_shared<Job>();
        m_job = job;
        std::thread([job, audio] {
            job->result = AnalyzeSong(*audio);
            job->done = true;
        }).detach();
    } else {
        m_job.reset();
    }
    applyTrainer();
    sync();
    CallAfter([this] { sync(); });   // the waveform resets its overlay in its own track listener
}

// ---------------------------------------------------------------------------
// Audio edits (called by the edit piece)
// ---------------------------------------------------------------------------
LoopControls::EditSnapshot LoopControls::editSnapshot()
{
    waitForAnalysis();
    EditSnapshot s;
    s.state = m_state;
    s.a = m_a;
    s.b = m_b;
    s.on = enabled();
    s.analysis = m_analysis;
    s.ready = m_analysisReady;
    return s;
}

void LoopControls::restoreEditSnapshot(const EditSnapshot& s, const AudioDataPtr& audio)
{
    m_audio = audio;
    m_state = s.state;
    m_analysis = s.analysis;
    m_analysisReady = s.ready;
    if (s.ready) m_job.reset();
    rebuildGrid();
    m_a = s.a;
    m_b = s.b;
    m_ctrl->setRegion(m_a, m_b);
    m_ctrl->setEnabled(s.on && m_b > m_a);
    applyTrainer();
    sync();
    scheduleSave();
}

void LoopControls::applyAudioEdit(const AudioDataPtr& audio, const std::function<int64_t(int64_t)>& map)
{
    waitForAnalysis();
    m_audio = audio;
    std::vector<Section> kept;
    for (Section s : m_state.sections) {
        s.a = map(s.a);
        s.b = map(s.b);
        if (s.b > s.a) kept.push_back(s);
    }
    m_state.sections = std::move(kept);
    auto mapList = [&](std::vector<int64_t>& v) {
        for (auto& f : v) f = map(f);
        v.erase(std::unique(v.begin(), v.end()), v.end());
    };
    mapList(m_analysis.beats);
    std::vector<AutoSection> autos;
    for (AutoSection s : m_analysis.sections) {
        s.a = map(s.a);
        s.b = map(s.b);
        if (s.b > s.a) autos.push_back(s);
    }
    m_analysis.sections = std::move(autos);
    rebuildGrid();
    if (hasRegion()) {
        const int64_t a = map(m_a), b = map(m_b);
        const bool on = enabled();
        if (b > a) setRegion(a, b, on);
        else setRegion(0, 0, false);
    }
    m_lastEdited = -1;
    sync();
    scheduleSave();
}

void LoopControls::primeAnalysis(const std::string& path, int64_t frames, const SongAnalysis& a)
{
    m_primedPath = path;
    m_primedFrames = frames;
    m_primed = a;
    m_primedJob.reset();
}

void LoopControls::primeRunningAnalysis(const std::string& path, int64_t frames, std::shared_ptr<void> job)
{
    m_primedPath = path;
    m_primedFrames = frames;
    m_primed = SongAnalysis{};
    m_primedJob = std::move(job);
}

std::shared_ptr<void> LoopControls::StartAnalysis(const AudioDataPtr& audio, std::function<void()> onThread)
{
    if (!audio) return nullptr;
    auto job = std::make_shared<Job>();
    std::thread([job, audio, onThread = std::move(onThread)] {
        if (onThread) onThread();
        job->result = AnalyzeSong(*audio);
        job->done = true;
    }).detach();
    return job;
}

std::shared_ptr<void> LoopControls::runningAnalysis() const
{
    if (m_analysisReady || !m_job) return nullptr;
    return m_job;
}

bool LoopControls::analysisForReuse(SongAnalysis& out)
{
    // a background pass that finished since the last UI tick counts (a quick switch must not lose it)
    if (m_job && !m_analysisReady && m_job->done.load()) onAnalysisDone();
    if (!m_fileAnalysisOk) return false;
    out = m_fileAnalysis;
    return true;
}

void LoopControls::setPersistPath(const std::string& path)
{
    m_saveTimer.Stop();
    m_path = path;
    if (!m_path.empty()) {
        m_state.loopA = m_a;
        m_state.loopB = m_b;
        m_state.loopOn = enabled();
        SaveSongLoopState(m_path, m_state);
    }
}

void LoopControls::waitForAnalysis()
{
    if (m_analysisReady || !m_job) return;
    while (!m_job->done.load()) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    onAnalysisDone();
}

void LoopControls::onAnalysisDone()
{
    if (!m_job || m_analysisReady) return;
    m_analysis = std::move(m_job->result);
    m_job.reset();
    m_analysisReady = true;
    // Every analysis job is of the file as decoded (onTrack starts it; edits wait for it first).
    m_fileAnalysis = m_analysis;
    m_fileAnalysisOk = true;
    if (const int ov = beatsPerBarOverride(); ov >= 2 && ov <= 7 && ov != m_analysis.beatsPerBar) {
        m_analysis.beatsPerBar = ov;
        m_analysis.downbeat %= m_analysis.beatsPerBar;
    }
    if (m_state.downbeat >= 0) m_analysis.downbeat = m_state.downbeat % std::max(1, m_analysis.beatsPerBar);
    rebuildGrid();
    ++(m_analysisReused ? m_analysisReuseCount : m_analysisPassCount);
    if (m_analysisReused)
        Log("loop: analysis reused from earlier this session (no new pass): %.1f BPM, %zu beats, %zu bars", m_analysis.bpm,
            m_analysis.beats.size(), m_bars.size());
    else Log("loop: analysis %.2f s: %.1f BPM (onset cal %+.1f ms), %zu beats, %zu bars, %zu auto sections", m_analysis.seconds, m_analysis.bpm, m_analysis.onsetOffsetMs,
        m_analysis.beats.size(), m_bars.size(), m_analysis.sections.size());
    Log("loop: meter %d/4%s (detected %d/4, accent score 3/4 %.3f, 4/4 %.3f)", m_analysis.beatsPerBar,
        m_analysis.beatsPerBar != m_analysis.detectedBeatsPerBar ? " (set by you)" : "", m_analysis.detectedBeatsPerBar,
        m_analysis.meterScore3, m_analysis.meterScore4);
    if (!m_state.analyzed) {
        // Sections are never detected on their own (user feedback 2026-11-12: players mark their own): the bar grid
        // is ready now, and Detect sections (the strip's chip, the panel's button or the loop menu) finds them on request.
        m_state.analyzed = true;
        scheduleSave();
    }
    applyTrainer();
    sync();
}

void LoopControls::rebuildGrid()
{
    const int64_t len = length();
    m_bars = m_analysis.bars(len);
    m_beats = m_analysis.gridBeats(len);
}

double LoopControls::beatFrames() const
{
    return m_analysisReady && m_analysis.bpm > 0 ? m_analysis.beatFrames() : kEngineSampleRate / 2.0;
}

int LoopControls::barIndexAt(int64_t f) const
{
    if (m_bars.empty()) return -1;
    auto it = std::upper_bound(m_bars.begin(), m_bars.end(), f);
    return std::max(0, int(it - m_bars.begin()) - 1);
}

int LoopControls::barNear(int64_t f, int64_t tol) const
{
    if (m_bars.empty()) return -1;
    auto it = std::lower_bound(m_bars.begin(), m_bars.end(), f);
    int best = -1;
    int64_t bestD = tol + 1;
    for (auto j : {it - 1, it}) {
        if (j < m_bars.begin() || j >= m_bars.end()) continue;
        const int64_t d = std::abs(*j - f);
        if (d < bestD) { bestD = d; best = int(j - m_bars.begin()); }
    }
    return best;
}

int LoopControls::beatIndexNear(int64_t f, int64_t tol) const
{
    if (m_beats.empty()) return -1;
    auto it = std::lower_bound(m_beats.begin(), m_beats.end(), f);
    int best = -1;
    int64_t bestD = tol + 1;
    for (auto j : {it - 1, it}) {
        if (j < m_beats.begin() || j >= m_beats.end()) continue;
        const int64_t d = std::abs(*j - f);
        if (d < bestD) { bestD = d; best = int(j - m_beats.begin()); }
    }
    return best;
}

void LoopControls::setBarOneAt(int64_t f)
{
    if (!m_analysisReady || m_analysis.beats.empty()) return;
    auto& bt = m_analysis.beats;
    auto it = std::lower_bound(bt.begin(), bt.end(), f);
    size_t i = size_t(it - bt.begin());
    if (i > 0 && (i == bt.size() || f - bt[i - 1] < bt[i] - f)) --i;
    const int bpb = m_analysis.beatsPerBar;
    m_analysis.downbeat = int(i % size_t(bpb));
    m_state.downbeat = m_analysis.downbeat;
    rebuildGrid();
    scheduleSave();
    sync();
}

void LoopControls::setBeatsPerBar(int n, bool persist)
{
    n = (n >= 2 && n <= 7) ? n : 0;
    if (persist) { m_state.beatsPerBar = n; m_sessionBpb = -1; }
    else m_sessionBpb = n;
    if (m_analysisReady && !m_analysis.beats.empty()) {
        const int bpb = n ? n : m_analysis.detectedBeatsPerBar;
        if (bpb != m_analysis.beatsPerBar) {
            // Keep the first downbeat where it is; bars now span `bpb` beats from there.
            m_analysis.downbeat %= bpb;
            m_analysis.beatsPerBar = bpb;
            if (m_state.downbeat >= 0) m_state.downbeat = m_analysis.downbeat;
            rebuildGrid();
            Log("loop: meter %d/4%s", bpb, n ? " (set by you)" : " (detected)");
        }
    }
    applyTrainer();
    if (persist) scheduleSave();
    sync();
}

// ---------------------------------------------------------------------------
// Region
// ---------------------------------------------------------------------------
void LoopControls::setRegion(int64_t a, int64_t b, bool enable)
{
    const int64_t len = length();
    if (len > 0) { a = std::clamp<int64_t>(a, 0, len); b = std::clamp<int64_t>(b, 0, len); }
    if (b < a) std::swap(a, b);
    // A highlight that is the loop stays the loop: it follows every change of the region (edge and move
    // drags, keys, typed values), so the screen never shows it and the loop as two ranges.
    const bool selFollows = m_b > m_a && b > a && m_wave->hasSelection() && m_wave->selectionStart() == m_a &&
                            m_wave->selectionEnd() == m_b && (a != m_a || b != m_b);
    m_a = a;
    m_b = b;
    m_ctrl->setRegion(a, b);
    m_ctrl->setEnabled(enable && b > a);
    if (selFollows) m_wave->setSelection(a, b);
    m_selSerialSeen = m_wave->selectionSerial();   // a selection made before this loop is not newer than it
    sync();
}

void LoopControls::clear()
{
    // The highlight that was this loop goes with it (Clear loop / Esc remove what was drawn for the loop);
    // a highlight of another part stays (it is the edit selection).
    const bool selIsLoop = hasRegion() && m_wave->hasSelection() && m_wave->selectionStart() == m_a && m_wave->selectionEnd() == m_b;
    setRegion(0, 0, false);
    if (selIsLoop) m_wave->clearSelection();
    scheduleSave();
}

bool LoopControls::loopHighlight(bool play)
{
    if (!m_wave->hasSelection()) return false;
    const int64_t a = std::clamp<int64_t>(refineEdge(m_wave->selectionStart()), 0, length());
    const int64_t b = std::clamp<int64_t>(refineEdge(m_wave->selectionEnd()), 0, length());
    if (b - a < kMinLoop) return false;
    if (a != m_wave->selectionStart() || b != m_wave->selectionEnd()) m_wave->setSelection(a, b);   // one range, never two
    setRegion(a, b, true);
    m_ctrl->resetPasses();
    auto& engine = AppContext::Get().engine();
    const int64_t ph = playhead();
    // Playing: stay where it is when that is inside the new loop, else jump to its start at once.
    // Stopped: the cursor goes to the start, so Space plays the loop from its beginning.
    if (!engine.isPlaying() || ph < a || ph > b) engine.seek(a);
    if (play && !engine.isPlaying()) engine.play();
    scheduleSave();
    return true;
}

bool LoopControls::highlightNewerThanLoop() const
{
    return m_wave->hasSelection() && m_wave->selectionSerial() > m_selSerialSeen;
}

LoopControls::TurnOn LoopControls::turnOnAction(int64_t* pa, int64_t* pb) const
{
    // Exactly what setEnabled(true) does (it asks this): the tool tips state it for the state the song is in.
    const auto out = [&](int64_t a, int64_t b) { if (pa) *pa = a; if (pb) *pb = b; };
    out(m_a, m_b);
    if (!m_audio || length() <= 0) return TurnOn::Nothing;
    if (enabled()) return TurnOn::AlreadyOn;
    if (m_wave->hasSelection() && (!hasRegion() || highlightNewerThanLoop())) {
        const int64_t a = std::clamp<int64_t>(refineEdge(m_wave->selectionStart()), 0, length());
        const int64_t b = std::clamp<int64_t>(refineEdge(m_wave->selectionEnd()), 0, length());
        if (b - a >= kMinLoop) { out(a, b); return TurnOn::Highlight; }
    }
    if (!hasRegion()) return TurnOn::Bar;
    const bool other = m_wave->hasSelection() && (m_wave->selectionStart() != m_a || m_wave->selectionEnd() != m_b);
    return other ? TurnOn::RestoreKeepHighlight : TurnOn::Restore;
}

const char* LoopControls::turnOnName(TurnOn t)
{
    switch (t) {
    case TurnOn::AlreadyOn: return "alreadyOn";
    case TurnOn::Highlight: return "highlight";
    case TurnOn::Restore: return "restore";
    case TurnOn::RestoreKeepHighlight: return "restoreKeepHighlight";
    case TurnOn::Bar: return "bar";
    case TurnOn::Nothing: break;
    }
    return "nothing";
}

wxString LoopControls::loopButtonTip() const
{
    // The rule, said for NOW (round 9 loop-feel i4): the tip shows what a click (or L) does to this song's loop.
    int64_t a = 0, b = 0;
    const TurnOn t = turnOnAction(&a, &b);
    const wxString sel = m_wave->hasSelection() ? fmtRange(m_wave->selectionStart(), m_wave->selectionEnd()) : wxString();
    // The first line is what a click does (a tip near the screen edge may show only that much).
    wxString s;
    switch (t) {
    case TurnOn::AlreadyOn:
        s = "Click (or L): turn the loop " + fmtRange(m_a, m_b) + " off. Turning it on again brings this same loop back.\n"
            "Off, the waveform looks as usual. While the loop is on, dragging a new part on the waveform moves the loop "
            "there. Ctrl+drag only highlights (for cutting or copying): the loop stays, also through off and on; click "
            "Loop this on that highlight to loop it.";
        break;
    case TurnOn::Highlight:
        s = "Click (or L): loop exactly your highlight " + fmtRange(a, b) +
            (hasRegion() ? wxString(", in place of the loop ") + fmtRange(m_a, m_b) : wxString()) + ".\n"
            "A part you highlight while the loop is off becomes the loop when you turn it on.";
        break;
    case TurnOn::RestoreKeepHighlight:
        s = "Click (or L): bring back the loop " + fmtRange(m_a, m_b) + ". Your highlight " + sel + " stays as it is.\n"
            "That highlight was made while the loop was on (or before the loop last changed), so it is kept for editing "
            "and does not become the loop. To loop it, click Loop this on it.";
        break;
    case TurnOn::Restore:
        s = "Click (or L): bring back the loop " + fmtRange(m_a, m_b) + ".\n"
            "To loop another part instead, highlight it on the waveform first, then click (or press L).";
        break;
    case TurnOn::Bar:
        s = "Click (or L): loop the bar under the playhead (there is no loop yet).\n"
            "To loop exactly a part, highlight it on the waveform first, then click (or press L).";
        break;
    case TurnOn::Nothing:
        s = "Loop on/off (L).\nHighlight a part on the waveform, then click (or L) to loop exactly it.";
        break;
    }
    return s;
}

wxString LoopControls::chipTip() const
{
    wxString s = "Loop exactly this highlight and play it.\n";
    switch (turnOnAction()) {
    case TurnOn::AlreadyOn:
        s += "L (or the Loop button) would turn the loop " + fmtRange(m_a, m_b) + " off; it does not loop this highlight.";
        break;
    case TurnOn::Highlight:
        s += "L (or the Loop button) also loops it, without starting playback.";
        break;
    case TurnOn::RestoreKeepHighlight:
    case TurnOn::Restore:
        s += "L (or the Loop button) brings back the loop " + fmtRange(m_a, m_b) +
             " instead: this highlight was made while the loop was on (or before the loop last changed).";
        break;
    default:
        break;
    }
    return s;
}

wxString LoopControls::dragTipLoopOffText() const
{
    wxString s = "Drag: highlight a part, then click Loop this (or press L) to loop exactly it";
    switch (turnOnAction()) {
    case TurnOn::Highlight:
        if (hasRegion()) s += " (L now loops the highlight, in place of the loop " + fmtRange(m_a, m_b) + ")";
        break;
    case TurnOn::RestoreKeepHighlight:
        s = "Drag: highlight a new part, then click Loop this (or press L) to loop exactly it.\n"
            "Now L brings back the loop " + fmtRange(m_a, m_b) + ": the highlight shown was made while the "
            "loop was on (Loop this loops it)";
        break;
    case TurnOn::Restore:
        s += ". Without a new highlight, L brings back the loop " + fmtRange(m_a, m_b);
        break;
    default:
        break;
    }
    return s;
}

wxString LoopControls::fmtRange(int64_t a, int64_t b) const
{
    auto t = [](int64_t f) {
        const int64_t ms = (f * 1000 + kEngineSampleRate / 2) / kEngineSampleRate;
        return wxString::Format("%lld:%02lld.%03lld", (long long)(ms / 60000), (long long)(ms / 1000 % 60), (long long)(ms % 1000));
    };
    return t(a) + wxString::FromUTF8("\xE2\x80\x93") + t(b);
}

int LoopControls::edgeInsidePx(int widthPx) const
{
    // Inside the loop an edge reaches a quarter of what the loop has beyond 16 px (1 px for a loop narrower than
    // 20 px, at most kEdgeTolDip): a 12 px loop (4 s of a 7-minute song at 1280x720) is 10 px of move zone, its
    // edges are grabbed from outside.
    return std::clamp((widthPx - FromDIP(16)) / 4, 1, FromDIP(kEdgeTolDip));
}

int LoopControls::loopHitX(int x, int xa, int xb, bool moveZone) const
{
    // Outside the loop an edge is grabbed up to kEdgeTolDip away; inside, see edgeInsidePx (a narrow loop keeps
    // its middle for moving it).
    const int tol = FromDIP(kEdgeTolDip);
    const int inner = edgeInsidePx(xb - xa);
    if (moveZone) {
        // Round 9 loop-feel i2: on the rulers a narrow loop has a move grip of at least kLoopMoveMinDip, centered
        // on it (drawn as a pill). Inside that grip the edges are grabbed near their lines only.
        int g0 = xa, g1 = xb;
        m_wave->loopMoveGripX(xa, xb, g0, g1);
        if (g1 - g0 > xb - xa) {
            const int nearPx = FromDIP(kEdgeNearDip);
            if (x >= xb - inner && x <= xb + nearPx) return WaveformPanel::LoopHitEnd;
            if (x >= xa - nearPx && x <= xa + inner) return WaveformPanel::LoopHitStart;
            if (x >= g0 && x <= g1) return WaveformPanel::LoopHitMove;
        }
    }
    if (x >= xb - inner && x <= xb + tol) return WaveformPanel::LoopHitEnd;
    if (x >= xa - tol && x <= xa + inner) return WaveformPanel::LoopHitStart;
    if (moveZone && x > xa && x < xb) return WaveformPanel::LoopHitMove;
    return WaveformPanel::LoopHitNone;
}

void LoopControls::setEnabled(bool on)
{
    // Turning the loop on loops exactly the highlight (no grid snap; the zero-cross refinement only when it is
    // switched on) when that highlight is NEWER than the loop: made after the loop last changed or was turned off,
    // or there is no loop yet. A highlight made while the loop was on (Ctrl+drag: highlight only, the loop stays)
    // is an edit selection: L off / L on then brings the same loop back and keeps that highlight (round 9
    // loop-feel i3; "Loop this" on it makes it the loop).
    // Round 9 loop-feel i4: the decision is turnOnAction(), which the tool tips also state.
    if (on && !enabled() && turnOnAction() == TurnOn::Highlight) {
        const bool replaced = hasRegion();
        const int64_t oldA = m_a, oldB = m_b;
        if (loopHighlight(false)) {
            m_selHiddenWithLoop = false;
            m_lastOn = LastOn::Highlight;
            if (replaced && (oldA != m_a || oldB != m_b))
                m_wave->showToast(wxString::FromUTF8("Looping your highlight  \xC2\xB7  it replaced the loop ") + fmtRange(oldA, oldB), 4000);
            return;
        }
    }
    // Off: the waveform looks as if there were no loop, so the highlight that was the loop goes too (L brings
    // both back exactly).
    if (!on && enabled() && hasRegion() && m_wave->hasSelection() && m_wave->selectionStart() == m_a && m_wave->selectionEnd() == m_b) {
        m_wave->clearSelection();
        m_selHiddenWithLoop = true;
    }
    if (!on && enabled()) m_selSerialSeen = m_wave->selectionSerial();   // a highlight already shown is not newer
    // Round 9 loop-feel i4: turning the loop off with a highlight of another part on screen says, on screen, what L
    // will do next (bring this loop back) and how to loop the highlight instead.
    if (!on && enabled() && hasRegion() && m_wave->hasSelection() &&
        (m_wave->selectionStart() != m_a || m_wave->selectionEnd() != m_b))
        m_wave->showToast(wxString::FromUTF8("Loop off  \xC2\xB7  L brings back the loop ") + fmtRange(m_a, m_b) +
                              wxString::FromUTF8("  \xC2\xB7  Loop this loops your highlight"), 4000);
    const bool keptHighlight = on && !enabled() && hasRegion() && m_wave->hasSelection() &&
                               (m_wave->selectionStart() != m_a || m_wave->selectionEnd() != m_b);
    if (on && !hasRegion()) {
        // Nothing selected yet: loop the bar under the playhead.
        loopCurrentBar(1);
        m_lastOn = LastOn::Bar;
        return;
    }
    if (on) m_lastOn = LastOn::Restored;
    m_ctrl->setEnabled(on && hasRegion());
    if (keptHighlight)
        m_wave->showToast(wxString::FromUTF8("Loop back on: ") + fmtRange(m_a, m_b) +
                              wxString::FromUTF8("  \xC2\xB7  your highlight stays (Loop this loops it)"), 4000);
    if (on) m_ctrl->resetPasses();
    if (on && m_selHiddenWithLoop && hasRegion() && !m_wave->hasSelection()) m_wave->setSelection(m_a, m_b);
    if (on) m_selHiddenWithLoop = false;
    const int64_t ph = playhead();
    if (on && (ph < m_a || ph > m_b)) AppContext::Get().engine().seek(m_a);
    sync();
    scheduleSave();
}

void LoopControls::sync()
{
    m_wave->setLoopOverlay(m_a, m_b, enabled());
    notify();
}

void LoopControls::scheduleSave()
{
    if (!m_path.empty()) m_saveTimer.StartOnce(400);
}

// ---------------------------------------------------------------------------
// Sections
// ---------------------------------------------------------------------------
std::string LoopControls::nextSectionName() const
{
    for (char c = 'A'; c <= 'Z'; ++c) {
        const std::string n(1, c);
        bool used = false;
        for (auto& s : m_state.sections) if (s.name == n) used = true;
        if (!used) return n;
    }
    return "Section " + std::to_string(m_state.sections.size() + 1);
}

int LoopControls::addSection(const std::string& name, int64_t a, int64_t b)
{
    if (b <= a) return -1;
    Section s{name.empty() ? nextSectionName() : name, a, b};
    auto it = std::upper_bound(m_state.sections.begin(), m_state.sections.end(), s,
                               [](const Section& x, const Section& y) { return x.a < y.a; });
    const int idx = int(it - m_state.sections.begin());
    m_state.sections.insert(it, s);
    m_lastEdited = idx;
    scheduleSave();
    sync();
    return idx;
}

void LoopControls::setSections(std::vector<Section> secs)
{
    std::stable_sort(secs.begin(), secs.end(), [](const Section& x, const Section& y) { return x.a < y.a; });
    m_state.sections = std::move(secs);
    m_lastEdited = -1;
    scheduleSave();
    sync();
}

int LoopControls::addLoopAsSection()
{
    if (!hasRegion()) return -1;
    const int existing = activeSection();
    if (existing >= 0) {
        // Saving the loop of a detected section (M, "Save as section") makes it yours: re-detect keeps it.
        if (m_state.sections[size_t(existing)].detected) {
            m_state.sections[size_t(existing)].detected = false;
            scheduleSave();
            sync();
        }
        return existing;
    }
    return addSection("", m_a, m_b);
}

void LoopControls::renameSection(int i, const std::string& name)
{
    if (i < 0 || i >= int(m_state.sections.size()) || name.empty()) return;
    m_state.sections[size_t(i)].name = name;
    m_state.sections[size_t(i)].detected = false;
    scheduleSave();
    sync();
}

void LoopControls::removeSection(int i)
{
    if (i < 0 || i >= int(m_state.sections.size())) return;
    m_state.sections.erase(m_state.sections.begin() + i);
    scheduleSave();
    sync();
}

void LoopControls::clearSections()
{
    if (m_state.sections.empty()) return;
    m_state.sections.clear();
    scheduleSave();
    sync();
}

bool LoopControls::clearSectionsAsk(wxWindow* parent)
{
    const size_t n = m_state.sections.size();
    if (n == 0) return false;
    const wxString q = n == 1 ? wxString("Remove the song's only section?")
                              : wxString::Format("Remove all %zu sections of this song, also the ones you made?", n);
    if (wxMessageBox(q + "\n\nThis can't be undone. Your loop stays.", "Clear all sections",
                     wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, parent ? parent : this) != wxYES)
        return false;
    clearSections();
    return true;
}

void LoopControls::loopSection(int i, bool seekToStart)
{
    if (i < 0 || i >= int(m_state.sections.size())) return;
    const auto& s = m_state.sections[size_t(i)];
    setRegion(s.a, s.b, true);
    m_ctrl->resetPasses();
    if (seekToStart) AppContext::Get().engine().seek(s.a);
    scheduleSave();
}

int LoopControls::sectionAt(int64_t f) const
{
    int best = -1;     // innermost section containing f
    for (size_t i = 0; i < m_state.sections.size(); ++i) {
        const auto& s = m_state.sections[i];
        if (f >= s.a && f < s.b && (best < 0 || s.b - s.a < m_state.sections[size_t(best)].b - m_state.sections[size_t(best)].a))
            best = int(i);
    }
    return best;
}

int LoopControls::activeSection() const
{
    if (!hasRegion()) return -1;
    for (size_t i = 0; i < m_state.sections.size(); ++i)
        if (m_state.sections[i].a == m_a && m_state.sections[i].b == m_b) return int(i);   // exact: sections keep exact times
    return -1;
}

void LoopControls::splitSectionAt(int64_t f)
{
    const int i = sectionAt(f);
    if (i < 0) return;
    int64_t cut = f;
    const int bi = barIndexAt(f);
    if (bi >= 0) {
        // nearest bar line
        int64_t best = m_bars[size_t(bi)];
        if (size_t(bi + 1) < m_bars.size() && m_bars[size_t(bi + 1)] - f < f - best) best = m_bars[size_t(bi + 1)];
        cut = best;
    }
    Section& s = m_state.sections[size_t(i)];
    if (cut - s.a < kMinLoop || s.b - cut < kMinLoop) return;
    Section second{s.name + "'", cut, s.b};
    s.b = cut;
    s.detected = false;
    m_state.sections.insert(m_state.sections.begin() + i + 1, second);
    scheduleSave();
    sync();
}

void LoopControls::detectSections(bool replaceAll)
{
    if (!m_analysisReady) return;
    auto& secs = m_state.sections;
    if (replaceAll) secs.clear();
    else secs.erase(std::remove_if(secs.begin(), secs.end(), [](const Section& s) { return s.detected; }), secs.end());
    // Yours stay exactly as they are: detected sections only fill the time no section of yours covers.
    std::vector<std::pair<int64_t, int64_t>> mine;
    for (const auto& s : secs) mine.push_back({s.a, s.b});
    std::sort(mine.begin(), mine.end());
    const int64_t minLen = 2 * int64_t(kEngineSampleRate);     // drop slivers of a detected section shorter than 2 s
    std::vector<Section> add;
    for (const auto& s : m_analysis.sections) {
        int64_t a = s.a;
        for (const auto& [ma, mb] : mine) {
            if (mb <= a || ma >= s.b) continue;
            if (ma > a && std::min(ma, s.b) - a >= minLen) add.push_back({s.label, a, std::min(ma, s.b), true});
            a = std::max(a, mb);
            if (a >= s.b) break;
        }
        // A detected section none of yours touches stays whatever its length (a lead-in Intro before bar 1).
        if (s.b - a >= minLen || (a == s.a && s.b > s.a)) add.push_back({s.label, a, s.b, true});
    }
    secs.insert(secs.end(), add.begin(), add.end());
    std::sort(m_state.sections.begin(), m_state.sections.end(), [](const Section& x, const Section& y) { return x.a < y.a; });
    m_state.analyzed = true;
    scheduleSave();
    sync();
}

// ---------------------------------------------------------------------------
// Operations
// ---------------------------------------------------------------------------
double LoopControls::framesPerPixel() const
{
    const int w = std::max(1, m_wave->waveArea().width);
    return double(std::max<int64_t>(1, m_wave->viewEnd() - m_wave->viewStart())) / w;
}

bool LoopControls::snapEnabled() const { return m_snapOn && !wxGetKeyState(WXK_ALT); }

int64_t LoopControls::snapDrag(int64_t f, int64_t origin, bool& armed, int64_t other) const
{
    // The farthest a target pulls is tol / 0.5 (bar lines); past that from the start position the edge has
    // left it, and the start position snaps again like any other target.
    if (!armed && std::abs(double(f - origin)) > FromDIP(9) * 2.0 * framesPerPixel()) armed = true;
    return snap(f, 9, false, armed ? -1 : origin, other);
}

int64_t LoopControls::snap(int64_t f, int tolPx, bool atPlayhead, int64_t ignore, int64_t ignore2) const
{
    if (!snapEnabled()) return refineEdge(f);
    const double fpp = framesPerPixel();
    const double tol = FromDIP(tolPx) * fpp;
    int64_t best = f;
    double bestScore = tol;
    auto consider = [&](int64_t c, double weight) {
        if (ignore >= 0 && std::abs(double(c - ignore)) <= std::max(1.0, fpp)) return;
        if (ignore2 >= 0 && std::abs(double(c - ignore2)) <= std::max(1.0, fpp)) return;
        const double d = std::abs(double(c - f)) * weight;
        if (d < bestScore) { bestScore = d; best = c; }
    };
    auto nearIn = [&](const std::vector<int64_t>& v, double weight) {
        auto it = std::lower_bound(v.begin(), v.end(), f);
        if (it != v.end()) consider(*it, weight);
        if (it != v.begin()) consider(*(it - 1), weight);
    };
    const double bf = beatFrames();
    if (bf / fpp >= FromDIP(4) * 4) nearIn(m_bars, 0.5);
    if (bf / fpp >= FromDIP(6)) nearIn(m_beats, 1.0);
    for (auto& s : m_state.sections) { consider(s.a, 0.6); consider(s.b, 0.6); }
    // The playhead is a snap target only while stopped: during playback it runs through the loop, and an edge
    // being dragged would jump to it (round 9 loop-feel: precise drags while the loop plays).
    if (atPlayhead || !AppContext::Get().engine().isPlaying()) consider(atPlayhead ? f : playhead(), 0.8);
    consider(0, 0.8);
    consider(length(), 0.8);
    return refineEdge(best);
}

void LoopControls::loopCurrentBar(int nBars)
{
    const int64_t ph = playhead();
    const int bi = barIndexAt(ph);
    int64_t a, b;
    if (bi < 0) {
        a = ph;
        b = ph + int64_t(beatFrames() * 4 * nBars);
    } else {
        a = m_bars[size_t(bi)];
        const size_t j = size_t(bi + nBars);
        b = j < m_bars.size() ? m_bars[j] : length();
    }
    if (b - a < kMinLoop) return;
    setRegion(a, b, true);
    m_ctrl->resetPasses();
    scheduleSave();
}

void LoopControls::loopCurrentSection()
{
    const int i = sectionAt(playhead());
    if (i >= 0) loopSection(i, false);
    else loopCurrentBar(4);
}

void LoopControls::setEdgeAtPlayhead(bool endEdge)
{
    const int64_t ph = snap(playhead(), 9, true);
    if (endEdge) {
        if (ph - m_a < kMinLoop) return;
        setRegion(m_a, ph, true);
    } else {
        const int64_t b = (m_b - ph >= kMinLoop) ? m_b : ph + int64_t(beatFrames() * 4);
        setRegion(ph, b, true);
    }
    scheduleSave();
}

void LoopControls::nudgeEdge(bool endEdge, int dir, bool fine)
{
    if (!hasRegion()) return;
    int64_t e = endEdge ? m_b : m_a;
    if (fine || m_beats.empty()) {
        e += dir * (fine ? kEngineSampleRate / 100 : int64_t(beatFrames()));
    } else {
        const int i = beatIndexNear(e, kEngineSampleRate / 500);   // on a beat (2 ms)?
        if (i >= 0) {
            const int j = std::clamp(i + dir, 0, int(m_beats.size()) - 1);
            e = m_beats[size_t(j)];
        } else {
            auto it = std::lower_bound(m_beats.begin(), m_beats.end(), e);
            if (dir > 0) e = it != m_beats.end() ? *it : e + int64_t(beatFrames());
            else e = it != m_beats.begin() ? *(it - 1) : 0;
        }
    }
    if (endEdge) { if (e - m_a >= kMinLoop) setRegion(m_a, e, enabled()); }
    else if (m_b - e >= kMinLoop) setRegion(e, m_b, enabled());
    scheduleSave();
}

void LoopControls::scaleLength(bool doubleIt)
{
    if (!hasRegion()) return;
    const int64_t tol = kEngineSampleRate / 500;
    const int ia = beatIndexNear(m_a, tol), ib = beatIndexNear(m_b, tol);
    int64_t b;
    if (ia >= 0 && ib > ia) {
        const int n = ib - ia;
        const int nb = doubleIt ? n * 2 : std::max(1, n / 2);
        if (!doubleIt && n == 1) b = m_a + (m_b - m_a) / 2;
        else if (size_t(ia + nb) < m_beats.size()) b = m_beats[size_t(ia + nb)];
        else b = m_a + (m_b - m_a) * nb / n;
    } else {
        b = doubleIt ? m_a + (m_b - m_a) * 2 : m_a + (m_b - m_a) / 2;
    }
    b = std::min(b, length());
    if (b - m_a < kMinLoop) return;
    setRegion(m_a, b, enabled());
    scheduleSave();
}

void LoopControls::shiftLoop(int dir)
{
    if (!hasRegion()) return;
    const int64_t tol = kEngineSampleRate / 500;
    const int ia = beatIndexNear(m_a, tol), ib = beatIndexNear(m_b, tol);
    int64_t a, b;
    if (ia >= 0 && ib > ia) {
        const int n = ib - ia;
        const int na = ia + dir * n, nb = ib + dir * n;
        if (na < 0 || size_t(nb) >= m_beats.size()) return;
        a = m_beats[size_t(na)];
        b = m_beats[size_t(nb)];
    } else {
        const int64_t len = m_b - m_a;
        a = m_a + dir * len;
        b = m_b + dir * len;
    }
    if (a < 0 || b > length()) return;
    const bool wasInside = playhead() >= m_a && playhead() <= m_b;
    setRegion(a, b, enabled());
    m_ctrl->resetPasses();
    if (wasInside) AppContext::Get().engine().seek(a);
    scheduleSave();
}

// ---------------------------------------------------------------------------
// Exact ranges
// ---------------------------------------------------------------------------
BeatGrid LoopControls::grid() const
{
    BeatGrid g;
    g.beats = m_beats;
    g.bars = m_bars;
    g.beatsPerBar = m_analysisReady ? std::max(1, m_analysis.beatsPerBar) : 4;
    g.beatFrames = beatFrames();
    g.length = length();
    return g;
}

LoopRangePanel* LoopControls::rangePanel() const { return m_side ? m_side->range() : nullptr; }

int64_t LoopControls::rangeStart(int target) const
{
    if (target < 0) return m_a;
    return target < int(m_state.sections.size()) ? m_state.sections[size_t(target)].a : 0;
}

int64_t LoopControls::rangeEnd(int target) const
{
    if (target < 0) return m_b;
    return target < int(m_state.sections.size()) ? m_state.sections[size_t(target)].b : 0;
}

void LoopControls::setZeroCross(bool on)
{
    if (m_state.zeroCross == on) return;
    m_state.zeroCross = on;
    scheduleSave();
    notify();
}

int64_t LoopControls::zeroCrossNear(int64_t f) const
{
    if (!m_audio) return f;
    const int64_t len = m_audio->frames();
    const float* x = m_audio->samples.data();
    auto mid = [&](int64_t n) { return x[n * kChannels] + x[n * kChannels + 1]; };
    const int64_t W = kEngineSampleRate / 100;   // search +-10 ms
    for (int64_t d = 0; d <= W; ++d) {
        for (int64_t n : {f + d, f - d}) {
            if (n < 1 || n >= len) continue;
            const float m0 = mid(n - 1), m1 = mid(n);
            if (m1 == 0.0f) return n;
            if ((m0 < 0.0f && m1 > 0.0f) || (m0 > 0.0f && m1 < 0.0f)) return std::abs(m0) < std::abs(m1) ? n - 1 : n;
            if (d == 0) break;
        }
    }
    return f;
}

int LoopControls::setSectionRange(int i, int64_t a, int64_t b)
{
    m_lastEdited = i;
    if (i < 0 || i >= int(m_state.sections.size()) || b <= a) return i;
    Section s = m_state.sections[size_t(i)];
    s.a = a;
    s.b = b;
    s.detected = false;
    m_state.sections.erase(m_state.sections.begin() + i);
    auto it = std::upper_bound(m_state.sections.begin(), m_state.sections.end(), s,
                               [](const Section& x, const Section& y) { return x.a < y.a; });
    const int idx = int(it - m_state.sections.begin());
    m_state.sections.insert(it, s);
    m_lastEdited = idx;
    scheduleSave();
    sync();
    return idx;
}

bool LoopControls::setRangeEdge(int target, RangeEdge edge, int64_t f, std::string* error)
{
    auto fail = [&](const std::string& m) { if (error) *error = m; return false; };
    const int64_t len = length();
    if (len <= 0) return fail("no song loaded");
    if (target >= int(m_state.sections.size())) return fail("no such section");
    f = refineEdge(std::clamp<int64_t>(f, 0, len));
    const bool had = target >= 0 || hasRegion();
    int64_t a = had ? rangeStart(target) : playhead();
    int64_t b = had ? rangeEnd(target) : a;
    const int64_t defLen = int64_t(std::llround(beatFrames() * 4));
    if (edge == RangeEdge::Start) {
        if (!had) b = std::min(len, f + defLen);
        else if (f > b - kMinLoop) b = std::min(len, f + (b - a));   // typed past the end: move the range
        a = f;
        if (b - a < kMinLoop) return fail("start is too close to the end of the song");
    } else {
        if (!had && f - a < kMinLoop) a = std::max<int64_t>(0, f - defLen);
        if (f - a < kMinLoop) return fail("end must be at least 50 ms after the start");
        b = f;
    }
    if (target < 0) {
        const bool on = hasRegion() ? enabled() : true;
        setRegion(a, b, on);
        const int64_t ph = playhead();
        if (ph < a || ph > b) AppContext::Get().engine().seek(a);
    } else {
        const bool linked = activeSection() == target;
        std::string why;
        if (!fitSectionEdit(target, edge, a, b, why)) return fail(why);
        setSectionRange(target, a, b);
        if (linked) setRegion(a, b, enabled());
    }
    scheduleSave();
    return true;
}

// A typed section edit never swallows, hides or cuts across another section, so
// the colored strip (nested sections drawn on top) and the Sections list always
// show the same boundaries. Sections may be disjoint or nested (a riff inside a
// verse), never partially overlapping. Relative to the section's old range:
//  Resize (the new range overlaps the old one):
//  - neighbors (disjoint before): an edge that crosses into one trims it (the
//    shared boundary moves); one that shared the edited boundary exactly follows
//    it (contiguous song structure stays contiguous); the edge is clamped so
//    every neighbor keeps at least kMinLoop - nothing is ever removed;
//  - a section that contained it (its parent) keeps containing it: the edge is
//    held at the parent's edge;
//  - a section it contained (a child) stays inside it: the edge is held there.
//  Move (the new range does not touch the old one, e.g. a start typed past the
//  end): allowed inside another section; a section it would cut across is
//  trimmed if it keeps kMinLoop; covering a section completely is refused.
// m_lastEditNote says what happened (Sections list status, CLI log).
bool LoopControls::fitSectionEdit(int i, RangeEdge edge, int64_t& a, int64_t& b, std::string& why)
{
    m_lastEditNote.clear();
    auto& secs = m_state.sections;
    const int64_t oldA = secs[size_t(i)].a, oldB = secs[size_t(i)].b;
    const std::string me = secs[size_t(i)].name;
    auto q = [](const std::string& n) { return "'" + n + "'"; };
    auto join = [](std::string& acc, const std::string& s) { acc += (acc.empty() ? "" : "; ") + s; };
    std::string clampNote, changed;
    const bool moved = b <= oldA || a >= oldB;

    if (!moved) {
        int64_t loA = 0, hiB = length();
        std::string loWhy, hiWhy;
        auto lower = [&](int64_t v, const std::string& w) { if (v > loA) { loA = v; loWhy = w; } };
        auto upper = [&](int64_t v, const std::string& w) { if (v < hiB) { hiB = v; hiWhy = w; } };
        for (size_t k = 0; k < secs.size(); ++k) {
            if (int(k) == i) continue;
            const Section& s = secs[k];
            if (s.b <= oldA) lower(s.a + kMinLoop, q(s.name) + " keeps 50 ms");
            else if (s.a >= oldB) upper(s.b - kMinLoop, q(s.name) + " keeps 50 ms");
            else if (s.a <= oldA && oldB <= s.b) { lower(s.a, "stays inside " + q(s.name)); upper(s.b, "stays inside " + q(s.name)); }
            else if (oldA <= s.a && s.b <= oldB) {                       // a child stays inside
                if (a > s.a) { a = s.a; join(clampNote, "start held at " + FormatTime(s.a) + " (" + q(s.name) + " stays inside)"); }
                if (b < s.b) { b = s.b; join(clampNote, "end held at " + FormatTime(s.b) + " (" + q(s.name) + " stays inside)"); }
            }
            // sections that already overlapped it partially (legacy data) are left alone
        }
        if (a < loA) {
            join(clampNote, "start held at " + FormatTime(loA) + " (" + loWhy + ")");
            a = loA;
        }
        if (b > hiB) {
            join(clampNote, "end held at " + FormatTime(hiB) + " (" + hiWhy + ")");
            b = hiB;
        }
        if (b - a < kMinLoop) {
            why = "no room for " + q(me) + " there without removing another section";
            return false;
        }
        for (size_t k = 0; k < secs.size(); ++k) {
            if (int(k) == i) continue;
            Section& s = secs[k];
            if (s.b <= oldA && (s.b > a || s.b == oldA) && s.b != a) {
                s.b = a;
                join(changed, q(s.name) + " now ends at " + FormatTime(a));
            } else if (s.a >= oldB && (s.a < b || s.a == oldB) && s.a != b) {
                s.a = b;
                join(changed, q(s.name) + " now starts at " + FormatTime(b));
            }
        }
    } else {
        // Validate everything first, then trim: a refused move changes nothing.
        std::vector<std::pair<size_t, bool>> trims;   // (section, true = trim its end)
        for (size_t k = 0; k < secs.size(); ++k) {
            if (int(k) == i) continue;
            const Section& s = secs[k];
            if (s.b <= a || s.a >= b) continue;                       // disjoint
            if (s.a <= a && b <= s.b) continue;                        // nested inside s
            if (a <= s.a && s.b <= b) { why = "that range would cover " + q(s.name) + " completely"; return false; }
            const bool trimEnd = s.a < a;                              // s sticks out on the left
            if ((trimEnd ? a - s.a : s.b - b) < kMinLoop) { why = "that range would leave " + q(s.name) + " shorter than 50 ms"; return false; }
            trims.push_back({k, trimEnd});
        }
        for (auto [k, trimEnd] : trims) {
            Section& s = secs[k];
            if (trimEnd) { s.b = a; join(changed, q(s.name) + " now ends at " + FormatTime(a)); }
            else { s.a = b; join(changed, q(s.name) + " now starts at " + FormatTime(b)); }
        }
    }
    if (!clampNote.empty()) m_lastEditNote = q(me) + ": " + clampNote;
    if (!changed.empty()) join(m_lastEditNote, changed);
    return true;
}

bool LoopControls::typeRange(int target, RangeEdge edge, RangeUnit unit, const std::string& text, std::string* error)
{
    if (target >= int(m_state.sections.size())) { if (error) *error = "no such section"; return false; }
    int64_t a = rangeStart(target), b = rangeEnd(target);
    if (target < 0 && !hasRegion()) a = b = playhead();
    auto f = ParseRangeField(text, edge, unit, a, b, grid(), error);
    if (!f) return false;
    return setRangeEdge(target, edge, *f, error);
}

int64_t LoopControls::nudgedFrame(int64_t f, int dir, NudgeStep step) const
{
    switch (step) {
    case NudgeStep::Sample: return f + dir;
    case NudgeStep::Ms1:
    case NudgeStep::Ms10: {
        const int64_t ms = std::llround(double(f) * 1000.0 / kEngineSampleRate) + dir * (step == NudgeStep::Ms1 ? 1 : 10);
        return (ms * kEngineSampleRate * 2 + (ms >= 0 ? 1000 : -1000)) / 2000;
    }
    case NudgeStep::Beat:
    case NudgeStep::Bar: {
        const BeatGrid g = grid();
        if (!g.valid()) return f + dir * int64_t(std::llround(beatFrames() * (step == NudgeStep::Bar ? 4 : 1)));
        if (step == NudgeStep::Bar) {
            const auto it = std::lower_bound(m_bars.begin(), m_bars.end(), f);
            if (it != m_bars.end() && *it == f) {
                const int64_t j = int64_t(it - m_bars.begin()) + dir;
                if (j >= 0 && j < int64_t(m_bars.size())) return m_bars[size_t(j)];
            }
            return g.frameAtBeat(g.beatPos(f) + dir * g.beatsPerBar);
        }
        return g.frameAtBeat(g.beatPos(f) + dir);
    }
    }
    return f;
}

void LoopControls::nudge(int target, RangeEdge edge, int dir, NudgeStep step)
{
    if (target < 0 && !hasRegion()) return;
    if (target >= int(m_state.sections.size())) return;
    const int64_t e = edge == RangeEdge::Start ? rangeStart(target) : rangeEnd(target);
    int64_t f = nudgedFrame(e, dir, step);
    // Fine steps move freely; musical steps land on the nearest zero crossing when that is on.
    const bool fine = step == NudgeStep::Sample || step == NudgeStep::Ms1 || step == NudgeStep::Ms10;
    const bool zc = m_state.zeroCross;
    if (fine) m_state.zeroCross = false;
    if (edge == RangeEdge::Start && f > rangeEnd(target) - kMinLoop) f = rangeEnd(target) - kMinLoop;   // nudging never moves the range
    setRangeEdge(target, edge, f);
    m_state.zeroCross = zc;
}

// ---------------------------------------------------------------------------
// Trainer
// ---------------------------------------------------------------------------
TrainerSettings LoopControls::trainer() const
{
    TrainerSettings t;
    // The count-in is one app-wide setting (count-in piece); the trainer shows it.
    const CountInSettings& ci = CountIn::Get().settings();
    t.countInBeats = ci.enabled ? ci.totalBeats(m_analysisReady ? m_analysis.beatsPerBar : 4) : 0;
    t.countInEveryPass = ci.everyPass;
    t.speedUp = m_state.speedUp;
    t.speedStart = m_state.speedStart;
    t.speedStep = m_state.speedStep;
    t.speedEvery = m_state.speedEvery;
    t.speedTarget = m_state.speedTarget;
    return t;
}

void LoopControls::setTrainer(const TrainerSettings& t)
{
    const bool speedTurnedOn = t.speedUp && !m_state.speedUp;
    const bool speedParamsChanged = t.speedStart != m_state.speedStart;
    {
        // Count-in fields write through to the app-wide count-in setting, only when they changed
        // (the side panel offers 1 bar / 2 bars / 2 beats; other lengths come from the transport).
        const TrainerSettings cur = trainer();
        CountInSettings ci = CountIn::Get().settings();
        const int bpb = m_analysisReady ? m_analysis.beatsPerBar : 4;
        const int n = std::clamp(t.countInBeats, 0, 16);
        if (n != cur.countInBeats) {
            ci.enabled = n > 0;
            if (n > 0) {
                if (n == bpb) ci.bars = 1;
                else if (n == 2 * bpb) ci.bars = 2;
                else { ci.bars = 0; ci.beats = std::min(n, 16); }
            }
        }
        if (t.countInEveryPass != cur.countInEveryPass) ci.everyPass = t.countInEveryPass;
        CountIn::Get().setSettings(ci);
        m_state.countInBeats = n;
        m_state.countInEveryPass = t.countInEveryPass;
    }
    m_state.speedUp = t.speedUp;
    m_state.speedStart = std::clamp(t.speedStart, 25, 150);
    m_state.speedStep = std::clamp(t.speedStep, -50, 50);
    m_state.speedEvery = std::clamp(t.speedEvery, 1, 99);
    m_state.speedTarget = std::clamp(t.speedTarget, 25, 150);
    applyTrainer();
    if (t.speedUp && (speedTurnedOn || speedParamsChanged)) {
        m_ctrl->resetPasses();
        if (auto* pp = dynamic_cast<PracticePanel*>(GetParent()); pp && pp->speedControl())
            pp->speedControl()->setSpeed(m_state.speedStart / 100.0);
        else
            AppContext::Get().engine().setSpeed(m_state.speedStart / 100.0);
    }
    scheduleSave();
    sync();
}

void LoopControls::applyTrainer()
{
    const TrainerSettings ti = trainer();
    m_ctrl->setCountIn(ti.countInBeats, ti.countInEveryPass);
    const bool speedUp = m_state.speedUp && !m_speedUpSuspended;
    const bool keepSpeed = m_ctrl->speedTrainerOn() && speedUp;
    const double cur = keepSpeed ? m_ctrl->trainerSpeed() : m_state.speedStart / 100.0;
    m_ctrl->setSpeedTrainer(speedUp, cur, m_state.speedStep / 100.0, m_state.speedEvery, m_state.speedTarget / 100.0);
}

void LoopControls::setCrossfadeMs(double ms)
{
    m_ctrl->setCrossfadeFrames(int(std::lround(ms * kEngineSampleRate / 1000.0)));
}

// ---------------------------------------------------------------------------
// Timer, keyboard, menu
// ---------------------------------------------------------------------------
void LoopControls::onTimer(wxTimerEvent&)
{
    if (m_job && !m_analysisReady && m_job->done.load()) onAnalysisDone();
    const int passes = m_ctrl->passes();
    if (passes != m_lastPasses) { m_lastPasses = passes; sync(); }
    if (m_ctrl->speedTrainerOn()) {
        const double sp = m_ctrl->trainerSpeed();
        if (std::abs(sp - m_lastTrainerSpeed) > 1e-6) {
            m_lastTrainerSpeed = sp;
            if (auto* pp = dynamic_cast<PracticePanel*>(GetParent()); pp && pp->speedControl() &&
                std::abs(pp->speedControl()->speed() - sp) > 0.004)
                pp->speedControl()->setSpeed(sp);
        }
    }
    m_lane->tick();
    m_side->tick();
    // Round 9 loop-feel i4: tips that state what L / the Loop buttons do follow the state while they show.
    if (const wxString tip = loopButtonTip(); tip != m_loopTip) {
        m_loopTip = tip;
        if (LoopRangePanel* rp = rangePanel()) rp->setLoopTip(tip);
    }
    m_wave->refreshHoverTip();
    writeLiveReport();
}

// ---------------------------------------------------------------------------
// --loop-live-report: the live state as JSON (for checks driven by real mouse / keyboard input)
// ---------------------------------------------------------------------------
std::string LoopControls::liveStateJson() const
{
    auto& engine = AppContext::Get().engine();
    char b[512];
    std::string j = "{\n";
    auto rect = [&](const char* name, const wxRect& r, const wxPoint& org) {
        std::snprintf(b, sizeof b, "    \"%s\": {\"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d, \"screenX\": %d, \"screenY\": %d},\n", name, r.x, r.y,
                      r.width, r.height, r.x + org.x, r.y + org.y);
        j += b;
    };
    auto esc = [](const wxString& s) {
        std::string o;
        for (char c : s.utf8_string()) {
            if (c == '"' || c == '\\') { o += '\\'; o += c; }
            else if (c == '\n') o += "\\n";
            else if (static_cast<unsigned char>(c) >= 0x20) o += c;
        }
        return o;
    };
    std::snprintf(b, sizeof b, "  \"sampleRate\": %d,\n  \"trackFrames\": %lld,\n  \"playing\": %s,\n  \"playhead\": %lld,\n  \"speed\": %.4f,\n",
                  int(kEngineSampleRate), (long long)length(), engine.isPlaying() ? "true" : "false", (long long)playhead(), engine.speed());
    j += b;
    std::snprintf(b, sizeof b, "  \"loop\": {\"hasRegion\": %s, \"on\": %s, \"drawn\": %s, \"a\": %lld, \"b\": %lld, \"passes\": %d},\n",
                  hasRegion() ? "true" : "false", enabled() ? "true" : "false", hasRegion() && enabled() ? "true" : "false", (long long)m_a,
                  (long long)m_b, m_ctrl->passes());
    j += b;
    const bool sel = m_wave->hasSelection();
    std::snprintf(b, sizeof b, "  \"selection\": {\"has\": %s, \"a\": %lld, \"b\": %lld, \"isLoop\": %s, \"newerThanLoop\": %s},\n",
                  sel ? "true" : "false", (long long)(sel ? m_wave->selectionStart() : 0), (long long)(sel ? m_wave->selectionEnd() : 0),
                  sel && hasRegion() && m_wave->selectionStart() == m_a && m_wave->selectionEnd() == m_b ? "true" : "false",
                  highlightNewerThanLoop() ? "true" : "false");
    j += b;
    {
        // what turning the loop on did last (round 9 loop-feel i3): "highlight", "restored", "bar" or "none"
        static const char* kOn[] = {"none", "highlight", "restored", "bar"};
        j += std::string("  \"lastTurnOn\": \"") + kOn[int(m_lastOn)] + "\",\n";
        // round 9 loop-feel i4: what turning the loop on would do now, and the tips that say it
        int64_t wa = 0, wb = 0;
        const TurnOn t = turnOnAction(&wa, &wb);
        std::snprintf(b, sizeof b, "  \"turnOnWould\": {\"action\": \"%s\", \"a\": %lld, \"b\": %lld},\n", turnOnName(t), (long long)wa,
                      (long long)wb);
        j += b;
        j += "  \"tips\": {\"loopButton\": \"" + esc(loopButtonTip()) + "\", \"chip\": \"" + esc(chipTip()) +
             "\", \"dragLoopOff\": \"" + esc(dragTipLoopOffText()) + "\"},\n";
        // the two Loop buttons as the user sees them: where they are and the tool tip each carries now
        j += "  \"loopButtons\": {\n";
        auto btn = [&](const char* name, wxWindow* w) {
            const bool shown = w && w->IsShownOnScreen();
            if (w) rect(name, wxRect(wxPoint(0, 0), w->GetClientSize()), w->ClientToScreen(wxPoint(0, 0)));
            j += std::string("    \"") + name + "Shown\": " + (shown ? "true" : "false") + ",\n";
            j += std::string("    \"") + name + "Tip\": \"" + (w ? esc(w->GetToolTipText()) : std::string()) + "\",\n";
        };
        btn("transport", wxWindow::FindWindowByName("transportLoop", wxGetTopLevelParent(m_wave)));
        LoopRangePanel* rp = rangePanel();
        btn("panel", rp ? rp->loopButton() : nullptr);
        j += "    \"end\": 0\n  },\n";
    }
    std::snprintf(b, sizeof b, "  \"link\": %s,\n  \"snapOn\": %s,\n  \"zeroCross\": %s,\n  \"sections\": %zu,\n",
                  m_wave->selectionLinkedToLoop() ? "true" : "false", m_snapOn ? "true" : "false", zeroCross() ? "true" : "false",
                  m_state.sections.size());
    j += b;
    std::snprintf(b, sizeof b, "  \"analysisReady\": %s,\n  \"beatFrames\": %.3f,\n  \"beatsPerBar\": %d,\n  \"bars\": %zu,\n",
                  m_analysisReady ? "true" : "false", beatFrames(), m_analysisReady ? m_analysis.beatsPerBar : 4, m_bars.size());
    j += b;
    {
        // the bar lines around the loop (for "move by one bar" checks)
        j += "  \"barsNearLoop\": [";
        const int i0 = hasRegion() ? std::max(0, barIndexAt(m_a) - 2) : 0;
        for (int k = 0; k < 8 && size_t(i0 + k) < m_bars.size(); ++k) j += (k ? ", " : "") + std::to_string(m_bars[size_t(i0 + k)]);
        j += "],\n";
    }
    j += "  \"song\": \"" + esc(wxString::FromUTF8(m_path)) + "\",\n";
    j += "  \"pointer\": {\"cursor\": \"" + esc(m_wave->hoverCursorName()) + "\", \"tip\": \"" + esc(m_wave->hoverTip()) + "\"},\n";
    j += "  \"toast\": \"" + esc(m_wave->toastText()) + "\",\n";
    std::snprintf(b, sizeof b, "  \"drag\": {\"active\": %s, \"setsLoop\": %s},\n", m_wave->selectDragActive() ? "true" : "false",
                  m_wave->selectDragSetsLoop() ? "true" : "false");
    j += b;
    const wxPoint wo = m_wave->ClientToScreen(wxPoint(0, 0));
    const int xa = m_wave->frameToX(m_a), xb = m_wave->frameToX(m_b);
    const int tol = FromDIP(kEdgeTolDip), inner = edgeInsidePx(xb - xa);
    int g0 = xa, g1 = xb;
    m_wave->loopMoveGripX(xa, xb, g0, g1);
    j += "  \"waveform\": {\n";
    rect("client", wxRect(wxPoint(0, 0), m_wave->GetClientSize()), wo);
    rect("lanes", m_wave->waveArea(), wo);
    rect("ruler", m_wave->rulerArea(), wo);
    rect("chip", m_wave->loopChipRect(), wo);
    std::snprintf(b, sizeof b,
                  "    \"chipShown\": %s,\n    \"viewStart\": %lld,\n    \"viewEnd\": %lld,\n    \"framesPerPixel\": %.4f,\n"
                  "    \"loopX\": {\"a\": %d, \"b\": %d, \"screenA\": %d, \"screenB\": %d},\n"
                  "    \"hit\": {\"edgeOutsidePx\": %d, \"edgeInsidePx\": %d, \"moveOnRulerPx\": [%d, %d], \"moveGripPx\": [%d, %d], "
                  "\"edgeNearOnGripPx\": %d}\n  },\n",
                  m_wave->loopChipRect().IsEmpty() ? "false" : "true", (long long)m_wave->viewStart(), (long long)m_wave->viewEnd(),
                  framesPerPixel(), xa, xb, xa + wo.x, xb + wo.x, tol, inner, xa + inner + 1, xb - inner - 1, g0, g1,
                  g1 - g0 > xb - xa ? FromDIP(kEdgeNearDip) : tol);
    j += b;
    if (m_lane) {
        const wxPoint lo = m_lane->ClientToScreen(wxPoint(0, 0));
        const wxSize ls = m_lane->GetClientSize();
        std::snprintf(b, sizeof b, "  \"lane\": {\"screenX\": %d, \"screenY\": %d, \"w\": %d, \"h\": %d, \"shown\": %s}\n", lo.x, lo.y, ls.x, ls.y,
                      m_lane->IsShownOnScreen() ? "true" : "false");
        j += b;
    } else {
        j += "  \"lane\": null\n";
    }
    j += "}\n";
    return j;
}

void LoopControls::writeLiveReport()
{
    if (m_livePath.empty()) return;
    std::string s = liveStateJson();
    // Round 9 loop-feel i3: "wallMs" (Unix ms when written) lets a driver wait for a report written after its input
    // (input is handled before the timer that writes this); unchanged state is rewritten at most every 200 ms.
    const long long now = wxGetUTCTimeMillis().GetValue();
    if (s == m_liveLast && now - m_liveWallMs < 200) return;
    std::string body = s;
    s.insert(2, "  \"wallMs\": " + std::to_string(now) + ",\n");
    const wxString path = wxString::FromUTF8(m_livePath), tmp = path + ".tmp";
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(tmp.wc_str(), L"wb");
#else
    f = std::fopen(tmp.utf8_string().c_str(), "wb");
#endif
    if (!f) return;
    const bool ok = std::fwrite(s.data(), 1, s.size(), f) == s.size();
    std::fclose(f);
    if (ok && wxRenameFile(tmp, path, true)) { m_liveLast = std::move(body); m_liveWallMs = now; }
}

void LoopControls::onCharHook(wxKeyEvent& e)
{
    wxWindow* focus = wxWindow::FindFocus();
    if (!m_lane || !m_lane->IsShownOnScreen() || !m_audio || dynamic_cast<wxTextCtrl*>(focus) || dynamic_cast<wxSpinCtrl*>(focus) ||
        (focus && dynamic_cast<wxSpinCtrl*>(focus->GetParent()))) {
        e.Skip();
        return;
    }
    const int k = e.GetKeyCode();
    const bool ctrl = e.ControlDown(), shift = e.ShiftDown(), alt = e.AltDown();
    const bool plain = !ctrl && !alt;
    if (plain && !shift && (k == 'L')) setEnabled(!enabled());
    else if (plain && !shift && k == WXK_ESCAPE && hasRegion()) clear();   // the loop and everything drawn for it go away
    else if (plain && !shift && k == WXK_ESCAPE && m_wave->hasSelection()) m_wave->clearSelection();   // no loop: Esc drops the highlight
    else if (plain && k == '[') setEdgeAtPlayhead(false);
    else if (plain && k == ']') setEdgeAtPlayhead(true);
    else if (plain && k == 'B') { if (shift) loopCurrentSection(); else loopCurrentBar(1); }
    else if (ctrl && (k == WXK_LEFT || k == WXK_RIGHT)) nudgeEdge(shift, k == WXK_LEFT ? -1 : 1, alt);
    else if (ctrl && !shift && (k == WXK_UP || k == WXK_DOWN)) scaleLength(k == WXK_UP);
    else if (plain && !shift && (k == WXK_PAGEUP || k == WXK_PAGEDOWN)) shiftLoop(k == WXK_PAGEUP ? -1 : 1);
    else if (plain && !shift && k == 'M') addLoopAsSection();
    else if (plain && !shift && k >= '1' && k <= '9') loopSection(k - '1');
    else if (plain && !shift && k == 'T') { auto t = trainer(); t.speedUp = !t.speedUp; setTrainer(t); }
    else if (plain && !shift && k == 'C') CountIn::Get().setEnabled(!CountIn::Get().settings().enabled);   // keeps the chosen length
    else e.Skip();
}

void LoopControls::showMenu(wxWindow* anchor, wxPoint at)
{
    if (!anchor) anchor = this;
    wxMenu m;
    m.AppendCheckItem(ID_Toggle, "Loop on/off\tL")->Check(enabled());
    m.Append(ID_ClearLoop, "Clear loop\tEsc")->Enable(hasRegion());
    m.AppendSeparator();
    m.Append(ID_Bar, "Loop current bar\tB");
    m.Append(ID_Bars2, "Loop 2 bars from here");
    m.Append(ID_Bars4, "Loop 4 bars from here");
    m.Append(ID_Section, "Loop current section\tShift+B");
    m.Append(ID_SetA, "Set start (A) at playhead\t[");
    m.Append(ID_SetB, "Set end (B) at playhead\t]");
    m.AppendSeparator();
    m.Append(ID_NudgeAL, "Nudge start earlier\tCtrl+Left");
    m.Append(ID_NudgeAR, "Nudge start later\tCtrl+Right");
    m.Append(ID_NudgeBL, "Nudge end earlier\tCtrl+Shift+Left");
    m.Append(ID_NudgeBR, "Nudge end later\tCtrl+Shift+Right");
    m.Append(ID_Double, "Double loop length\tCtrl+Up");
    m.Append(ID_Halve, "Halve loop length\tCtrl+Down");
    m.Append(ID_Prev, "Move loop back\tPgUp");
    m.Append(ID_Next, "Move loop forward\tPgDn");
    m.AppendSeparator();
    // Song grid and sections (saving the loop as a section is the card's "Save as section" button, M).
    m.Append(ID_BarOne, "Bar 1 starts at playhead");
    m.Append(ID_Detect, "Detect sections (keeps yours)")->Enable(m_analysisReady);
    m.Append(ID_DetectAll, "Replace all sections with detected ones...");
    m.Append(ID_ClearSections, "Clear all sections...")->Enable(!m_state.sections.empty());
    m.Bind(wxEVT_MENU, [this](wxCommandEvent& ev) {
        switch (ev.GetId()) {
        case ID_Toggle: setEnabled(!enabled()); break;
        case ID_ClearLoop: clear(); break;
        case ID_SetA: setEdgeAtPlayhead(false); break;
        case ID_SetB: setEdgeAtPlayhead(true); break;
        case ID_Bar: loopCurrentBar(1); break;
        case ID_Bars2: loopCurrentBar(2); break;
        case ID_Bars4: loopCurrentBar(4); break;
        case ID_Section: loopCurrentSection(); break;
        case ID_NudgeAL: nudgeEdge(false, -1, false); break;
        case ID_NudgeAR: nudgeEdge(false, 1, false); break;
        case ID_NudgeBL: nudgeEdge(true, -1, false); break;
        case ID_NudgeBR: nudgeEdge(true, 1, false); break;
        case ID_Double: scaleLength(true); break;
        case ID_Halve: scaleLength(false); break;
        case ID_Prev: shiftLoop(-1); break;
        case ID_Next: shiftLoop(1); break;
        case ID_Detect: detectSections(); break;
        case ID_DetectAll:
            if (wxMessageBox("Replace every section of this song, also the ones you saved or edited, with detected sections?",
                             "Replace all sections", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) == wxYES)
                detectSections(true);
            break;
        case ID_BarOne: setBarOneAt(playhead()); break;
        case ID_ClearSections: clearSectionsAsk(this); break;
        }
    });
    anchor->PopupMenu(&m, at == wxDefaultPosition ? wxPoint(0, anchor->GetClientSize().y) : at);
}

std::string LoopControls::sectionLabel(int i) const
{
    const auto& secs = m_state.sections;
    if (i < 0 || i >= int(secs.size())) return {};
    return SectionLabels(secs)[size_t(i)];
}

std::vector<std::string> SectionLabels(const std::vector<Section>& secs)
{
    // Every section gets a label no other section has (compared without case):
    //  - a name used once keeps it as typed ("B2", "Riff 1");
    //  - a repeated name is numbered in time order, skipping any label that is already some other
    //    section's name or an earlier label: B, B, B2 -> "B1", "B3", "B2";
    //    Verse, Verse, Verse 2 -> "Verse 1", "Verse 3", "Verse 2".
    // Single letters (auto sections: same letter = same music) read "B1"; words read "Verse 1";
    // names that already end in a digit read "Riff 1 (2)"; an empty name reads "Section 1".
    auto key = [](const std::string& s) { return wxString::FromUTF8(s).Lower(); };
    std::map<wxString, int> uses;
    for (const auto& s : secs) ++uses[key(s.name)];
    std::set<wxString> taken;
    for (const auto& s : secs)
        if (uses[key(s.name)] == 1 && !s.name.empty()) taken.insert(key(s.name));
    std::map<wxString, int> next;
    std::vector<std::string> out(secs.size());
    for (size_t i = 0; i < secs.size(); ++i) {
        const std::string& name = secs[i].name;
        const wxString k = key(name);
        if (uses[k] == 1 && !name.empty()) { out[i] = name; continue; }
        const std::string base = name.empty() ? std::string("Section") : name;
        const bool letter = base.size() == 1 && std::isalpha(static_cast<unsigned char>(base[0]));
        const bool endsDigit = std::isdigit(static_cast<unsigned char>(base.back())) != 0;
        int& n = next[k];
        std::string cand;
        do {
            ++n;
            cand = endsDigit ? base + " (" + std::to_string(n) + ")" : base + (letter ? "" : " ") + std::to_string(n);
        } while (taken.count(key(cand)));
        taken.insert(key(cand));
        out[i] = cand;
    }
    return out;
}

int LoopControls::sectionByLabel(const std::string& name) const
{
    const wxString want = wxString::FromUTF8(name);
    for (int i = 0; i < int(m_state.sections.size()); ++i)
        if (wxString::FromUTF8(sectionLabel(i)).IsSameAs(want, false)) return i;
    for (int i = 0; i < int(m_state.sections.size()); ++i)
        if (wxString::FromUTF8(m_state.sections[size_t(i)].name).IsSameAs(want, false)) return i;
    return -1;
}

std::string LoopControls::barsText(int64_t a, int64_t b) const
{
    if (m_bars.size() < 2 || b <= a) return {};
    // Fractional bar position on the grid (extrapolated past the last bar line).
    auto pos = [&](int64_t f) {
        int i = std::clamp(barIndexAt(f), 0, int(m_bars.size()) - 2);
        const double len = double(m_bars[size_t(i) + 1] - m_bars[size_t(i)]);
        return i + double(f - m_bars[size_t(i)]) / std::max(1.0, len);
    };
    // A section from the song start before bar 1 (a pickup) or to the song end after the last bar line
    // counts the bars from / to the bar line: "Intro · 8 bars"; a lead-in alone is "pickup", a tail alone "tail".
    double pa = pos(a), pb = pos(b);
    if (a == 0 && m_bars.front() > 0) pa = std::min(pb, std::ceil(pa - 1e-6));
    if (b >= length() && b > m_bars.back()) pb = std::max(pa, std::floor(pb + 1e-6));
    const double n = pb - pa;
    if (n < 0.06 && (a == 0 || b >= length())) return a == 0 ? "pickup" : "tail";
    const double whole = std::round(n);
    char buf[32];
    if (std::abs(n - whole) < 0.06 && whole >= 1) std::snprintf(buf, sizeof buf, "%d bar%s", int(whole), whole == 1 ? "" : "s");
    else std::snprintf(buf, sizeof buf, "%.1f bars", std::max(0.1, n));
    return buf;
}

std::string LoopControls::loopStateText() const
{
    if (!hasRegion()) return {};
    if (!enabled()) return "off";
    const int p = m_ctrl->passes();
    return p > 0 ? "on \xC2\xB7 pass " + std::to_string(p + 1) : std::string("on");
}

void LoopControls::showSectionMenu(wxWindow* where, int i)
{
    if (i < 0 || i >= int(m_state.sections.size())) return;
    enum { M_Loop = wxID_HIGHEST + 500, M_Rename, M_Delete, M_Split, M_Seek, M_Preset0 };
    static const char* kPresets[] = {"Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Solo", "Instrumental", "Outro"};
    wxMenu m;
    m.Append(M_Loop, wxString::FromUTF8("⟳ Loop this section"));
    m.Append(M_Seek, "Play from here");
    auto* names = new wxMenu;
    for (int k = 0; k < int(std::size(kPresets)); ++k) names->Append(M_Preset0 + k, kPresets[k]);
    names->AppendSeparator();
    names->Append(M_Rename, "Custom name...\tF2");
    m.AppendSubMenu(names, "Rename");
    m.Append(M_Split, "Split at playhead");
    m.Append(M_Delete, "Delete\tDel");
    m.Bind(wxEVT_MENU, [this, i](wxCommandEvent& ev) {
        const int id = ev.GetId();
        if (id == M_Loop) loopSection(i);
        else if (id == M_Seek) AppContext::Get().engine().seek(m_state.sections[size_t(i)].a);
        else if (id == M_Rename) { if (onRenameRequest) onRenameRequest(i); }
        else if (id == M_Delete) removeSection(i);
        else if (id == M_Split) splitSectionAt(playhead());
        else if (id >= M_Preset0 && id < M_Preset0 + int(std::size(kPresets))) renameSection(i, kPresets[id - M_Preset0]);
    });
    where->PopupMenu(&m);
}

} // namespace rm
