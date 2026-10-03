#include "edit/Editor.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "audio/AudioSource.h"
#include "stems/StemsPanel.h"
#include "waveform/WaveformPanel.h"

#include <wx/config.h>
#include <wx/filename.h>
#include <wx/timer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <set>

namespace rm {

using namespace edit;

namespace {

wxString W(const std::string& s) { return wxString::FromUTF8(s); }

std::string DbText(double db)
{
    char b[32];
    std::snprintf(b, sizeof b, "%+.1f dB", db);
    return b;
}

// Plays a buffer with a live gain on [a, b): the Amplify / HUD preview. Real-time safe.
class GainSource final : public IAudioSource {
public:
    GainSource(AudioDataPtr data, int64_t a, int64_t b) : m_data(std::move(data)), m_a(a), m_b(b) {}
    int sampleRate() const noexcept override { return m_data->sampleRate; }
    int64_t length() const noexcept override { return m_data->frames(); }
    size_t read(int64_t pos, float* dst, size_t frames) noexcept override
    {
        const int64_t len = m_data->frames();
        if (pos < 0 || pos >= len) return 0;
        const size_t n = size_t(std::min<int64_t>(int64_t(frames), len - pos));
        std::memcpy(dst, m_data->samples.data() + pos * kChannels, n * kChannels * sizeof(float));
        const float gl = m_gl.load(), gr = m_gr.load();
        const int64_t s = std::max(pos, m_a), e = std::min(pos + int64_t(n), m_b);
        for (int64_t f = s; f < e; ++f) {
            dst[(f - pos) * 2] *= gl;
            dst[(f - pos) * 2 + 1] *= gr;
        }
        return n;
    }
    void setGain(float l, float r) { m_gl = l; m_gr = r; }

private:
    AudioDataPtr m_data;
    int64_t m_a, m_b;
    std::atomic<float> m_gl{1.f}, m_gr{1.f};
};

} // namespace

struct Editor::Preview {
    std::shared_ptr<GainSource> source;
    AudioSourcePtr previous;
    int64_t a = 0, b = 0;
    double dbL = 0, dbR = 0;
    bool waveDirty = false;
    std::chrono::steady_clock::time_point lastWave{};
    wxTimer timer;
};

const char* EditKindIconName(Editor::Kind k)
{
    switch (k) {
    case Editor::Kind::Open: return "open";
    case Editor::Kind::Cut: return "cut";
    case Editor::Kind::Paste: return "paste";
    case Editor::Kind::Delete: return "delete";
    case Editor::Kind::Crop: return "crop";
    case Editor::Kind::Silence: return "silence";
    case Editor::Kind::Amplify: return "amplify";
    case Editor::Kind::Normalize: return "normalize";
    case Editor::Kind::FadeIn: return "fade-in";
    case Editor::Kind::FadeOut: return "fade-out";
    case Editor::Kind::New: return "new";
    }
    return "";
}

Editor::Editor(MainFrame* frame, PracticePanel* practice, StemsPanel* stems)
    : m_frame(frame), m_practice(practice), m_stems(stems)
{
    AppContext::Get().addTrackListener([this](const AudioDataPtr& a, const std::string& p) { onTrack(a, p); });
    waveform()->onSelectionChanged = [this](int64_t, int64_t) { notify(); };
    bool link = false;
    if (auto* cfg = wxConfigBase::Get()) cfg->Read("edit/linkLoop", &link, false);
    waveform()->setSelectionLinkedToLoop(link);
}

WaveformPanel* Editor::waveform() const { return m_practice->waveform(); }
LoopControls* Editor::loops() const { return m_practice->loopControls(); }

std::string Editor::displayName() const
{
    if (m_path.empty()) return "Untitled";
    return wxFileName(W(m_path)).GetFullName().utf8_string();
}

void Editor::notify()
{
    for (auto& l : m_listeners) l();
}

// ---------------------------------------------------------------- track / history

void Editor::onTrack(const AudioDataPtr& audio, const std::string& path)
{
    if (m_preview) { m_preview->timer.Stop(); m_preview.reset(); }
    m_states.clear();
    m_audio = audio;
    m_path = path;
    m_persist = audio ? path : std::string();   // LoopControls::onTrack already persists under this path
    m_index = 0;
    m_fileFmt = ProbeResult{};
    if (audio) {
        State s;
        s.kind = m_applying ? Kind::New : Kind::Open;
        s.name = m_applying ? "Paste to New" : "Open";
        s.timeline = Timeline(audio);
        m_states.push_back(std::move(s));
        if (!path.empty()) m_fileFmt = ProbeAudioFile(path);
    }
    m_savedIndex = path.empty() ? -1 : 0;
    m_fileIndex = m_savedIndex;
    notify();
}

void Editor::refreshCurrentMarkers()
{
    if (m_states.empty()) return;
    State& cur = m_states[size_t(m_index)];
    cur.markers = std::make_shared<LoopControls::EditSnapshot>(loops()->editSnapshot());
    cur.selA = hasSelection() ? selA() : 0;
    cur.selB = hasSelection() ? selB() : 0;
}

bool Editor::commit(State st, int64_t playheadAfter)
{
    if (m_preview) endPreview(false);
    refreshCurrentMarkers();
    m_states.resize(size_t(m_index) + 1);
    if (m_savedIndex > m_index) m_savedIndex = -1;
    if (m_fileIndex > m_index) m_fileIndex = -1;
    const auto t0 = std::chrono::steady_clock::now();
    AudioDataPtr audio = st.timeline.materialize();
    const double matMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const bool structural = !st.splices.empty();
    const std::vector<Splice> splices = st.splices;
    const std::string name = st.name;
    const int64_t sa = st.selA, sb = st.selB;
    m_states.push_back(std::move(st));
    m_index = int(m_states.size()) - 1;
    m_audio = audio;

    auto& engine = AppContext::Get().engine();
    const int64_t ph = playheadAfter >= 0 ? playheadAfter : MapFrame(engine.position(), splices);
    AppContext::TrackEdit te;
    te.structural = structural;
    te.matchesFile = m_index == m_fileIndex;
    te.label = name;
    m_applying = true;
    AppContext::Get().replaceTrackAudio(audio, ph, te);
    if (structural) loops()->applyAudioEdit(audio, [&splices](int64_t f) { return MapFrame(f, splices); });
    else loops()->setAudioSameTimeline(audio);
    m_states[size_t(m_index)].markers = std::make_shared<LoopControls::EditSnapshot>(loops()->editSnapshot());
    if (sb > sa) waveform()->setSelection(sa, sb);
    else waveform()->clearSelection();
    m_applying = false;
    const double totalMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    Log("edit: %s -> %lld frames (%.3f s), %zu segment(s); materialize %.0f ms, applied in %.0f ms; history %d/%d",
        name.c_str(), static_cast<long long>(audio->frames()), audio->durationSeconds(), m_states.back().timeline.segments().size(),
        matMs, totalMs, m_index + 1, int(m_states.size()));
    prune();
    syncPersistPath();
    notify();
    return true;
}

void Editor::applyIndex(int target, const std::vector<Splice>*, const std::string& label)
{
    if (target < 0 || target >= int(m_states.size()) || target == m_index) return;
    if (m_preview) endPreview(false);
    refreshCurrentMarkers();
    // Playhead mapping old -> new through the transitions between the two states.
    std::vector<Splice> path;
    if (target < m_index) {
        for (int k = m_index; k > target; --k) {
            const auto& sp = m_states[size_t(k)].splices;
            for (auto it = sp.rbegin(); it != sp.rend(); ++it) path.push_back({it->at, it->inserted, it->removed});
        }
    } else {
        for (int k = m_index + 1; k <= target; ++k)
            for (const auto& s : m_states[size_t(k)].splices) path.push_back(s);
    }
    m_index = target;
    const State& st = m_states[size_t(target)];
    AudioDataPtr audio = st.timeline.materialize();
    m_audio = audio;
    AppContext::TrackEdit te;
    te.structural = !path.empty();
    te.matchesFile = target == m_fileIndex;
    te.label = label;
    m_applying = true;
    auto& engine = AppContext::Get().engine();
    AppContext::Get().replaceTrackAudio(audio, MapFrame(engine.position(), path), te);
    if (st.markers) loops()->restoreEditSnapshot(*st.markers, audio);
    else loops()->applyAudioEdit(audio, [&path](int64_t f) { return MapFrame(f, path); });
    if (st.selB > st.selA) waveform()->setSelection(st.selA, st.selB);
    else waveform()->clearSelection();
    m_applying = false;
    Log("edit: %s -> state %d/%d \"%s\", %lld frames", label.c_str(), m_index + 1, int(m_states.size()), st.name.c_str(),
        static_cast<long long>(audio->frames()));
    syncPersistPath();
    notify();
}

bool Editor::undo()
{
    if (!canUndo()) { m_error = "nothing to undo"; return false; }
    applyIndex(m_index - 1, nullptr, "Undo " + m_states[size_t(m_index)].name);
    return true;
}

bool Editor::redo()
{
    if (!canRedo()) { m_error = "nothing to redo"; return false; }
    applyIndex(m_index + 1, nullptr, "Redo " + m_states[size_t(m_index) + 1].name);
    return true;
}

bool Editor::goTo(int index)
{
    if (index < 0 || index >= int(m_states.size())) { m_error = "no such history state"; return false; }
    if (index == m_index) return true;
    applyIndex(index, nullptr, "History: " + m_states[size_t(index)].name);
    return true;
}

void Editor::clearHistory()
{
    if (m_states.size() <= 1) return;
    State cur = m_states[size_t(m_index)];
    cur.splices.clear();
    const bool saved = m_savedIndex == m_index, file = m_fileIndex == m_index;
    m_states.clear();
    m_states.push_back(std::move(cur));
    m_index = 0;
    m_savedIndex = saved ? 0 : -1;
    m_fileIndex = file ? 0 : -1;
    Log("edit: history cleared (current state kept)");
    notify();
}

std::string Editor::undoLabel() const { return canUndo() ? "Undo " + m_states[size_t(m_index)].name : "Undo"; }
std::string Editor::redoLabel() const { return canRedo() ? "Redo " + m_states[size_t(m_index) + 1].name : "Redo"; }

void Editor::prune()
{
    // Keep at most 200 states and ~2.5 GB of distinct audio buffers in the history.
    auto bytes = [this] {
        std::set<const AudioData*> seen;
        double total = 0;
        for (const State& s : m_states)
            for (const Segment& g : s.timeline.segments())
                if (seen.insert(g.buf.get()).second) total += double(g.buf->samples.size()) * sizeof(float);
        return total;
    };
    while (m_states.size() > 2 && m_index > 0 && (m_states.size() > 200 || bytes() > 2.5e9)) {
        m_states.erase(m_states.begin());
        --m_index;
        m_savedIndex = m_savedIndex > 0 ? m_savedIndex - 1 : -1;
        m_fileIndex = m_fileIndex > 0 ? m_fileIndex - 1 : -1;
        Log("edit: history full, dropped the oldest state");
    }
}

void Editor::syncPersistPath()
{
    // Practice markers are saved per file: only while the audio is what that file holds.
    const std::string want = modified() || m_path.empty() ? std::string() : m_path;
    if (want == m_persist) return;
    m_persist = want;
    loops()->setPersistPath(want);
}

// ---------------------------------------------------------------- selection

bool Editor::hasSelection() const { return waveform()->hasSelection(); }
int64_t Editor::selA() const { return waveform()->selectionStart(); }
int64_t Editor::selB() const { return waveform()->selectionEnd(); }

void Editor::setSelection(int64_t a, int64_t b)
{
    if (!m_audio) return;
    a = std::clamp<int64_t>(a, 0, length());
    b = std::clamp<int64_t>(b, 0, length());
    if (b < a) std::swap(a, b);
    if (b > a) waveform()->setSelection(a, b);
    else waveform()->clearSelection();
    notify();
}

void Editor::selectAll() { setSelection(0, length()); }

void Editor::targetRange(int64_t& a, int64_t& b) const
{
    if (hasSelection()) { a = selA(); b = selB(); }
    else { a = 0; b = length(); }
}

bool Editor::loopSelection()
{
    if (!hasSelection()) { m_error = "select part of the waveform first"; return false; }
    LoopControls* lc = loops();
    lc->setRegion(selA(), selB(), true);
    const int64_t ph = AppContext::Get().engine().position();
    if (ph < selA() || ph > selB()) AppContext::Get().engine().seek(selA());
    lc->commit();
    Log("edit: loop = selection %.3f..%.3f s", FramesToSeconds(selA()), FramesToSeconds(selB()));
    notify();
    return true;
}

bool Editor::selectLoop()
{
    LoopControls* lc = loops();
    if (!lc->hasRegion()) { m_error = "there is no loop yet"; return false; }
    setSelection(lc->loopA(), lc->loopB());
    return true;
}

bool Editor::linkedToLoop() const { return waveform()->selectionLinkedToLoop(); }

void Editor::setLinkedToLoop(bool on)
{
    waveform()->setSelectionLinkedToLoop(on);
    if (auto* cfg = wxConfigBase::Get()) { cfg->Write("edit/linkLoop", on); cfg->Flush(); }
    notify();
}

// ---------------------------------------------------------------- operations

bool Editor::needAudio()
{
    if (!m_audio || m_states.empty()) { m_error = "open a song first"; return false; }
    return true;
}

bool Editor::needRange(int64_t& a, int64_t& b, const char* what)
{
    if (!needAudio()) return false;
    a = std::clamp<int64_t>(a, 0, length());
    b = std::clamp<int64_t>(b, 0, length());
    if (b < a) std::swap(a, b);
    if (b <= a) { m_error = std::string("select the part to ") + what + " first"; return false; }
    return true;
}

bool Editor::cut() { return hasSelection() ? cutRange(selA(), selB()) : (m_error = "select the part to cut first", false); }
bool Editor::copy() { return hasSelection() ? copyRange(selA(), selB()) : (m_error = "select the part to copy first", false); }
bool Editor::deleteSelection() { return hasSelection() ? deleteRange(selA(), selB()) : (m_error = "select the part to delete first", false); }
bool Editor::crop() { return hasSelection() ? cropRange(selA(), selB()) : (m_error = "select the part to keep first", false); }
bool Editor::silence() { int64_t a, b; targetRange(a, b); return silenceRange(a, b); }
bool Editor::amplify(double dbL, double dbR) { int64_t a, b; targetRange(a, b); return amplifyRange(a, b, dbL, dbR); }
bool Editor::normalize(double peakDb, bool perChannel) { int64_t a, b; targetRange(a, b); return normalizeRange(a, b, peakDb, perChannel); }
bool Editor::fade(bool in, FadeCurve c) { int64_t a, b; targetRange(a, b); return fadeRange(a, b, in, c); }

bool Editor::paste()
{
    if (hasSelection()) return pasteAt(selA(), selA(), selB());
    return pasteAt(-1, 0, 0);
}

bool Editor::cutRange(int64_t a, int64_t b)
{
    if (!needRange(a, b, "cut")) return false;
    const Timeline& cur = m_states[size_t(m_index)].timeline;
    m_clip = cur.slice(a, b);
    State st;
    st.kind = Kind::Cut;
    st.name = "Cut";
    st.timeline = cur;
    st.timeline.erase(a, b);
    st.splices = {{a, b - a, 0}};
    return commit(std::move(st), a);
}

bool Editor::copyRange(int64_t a, int64_t b)
{
    if (!needRange(a, b, "copy")) return false;
    m_clip = m_states[size_t(m_index)].timeline.slice(a, b);
    Log("edit: Copy %.3f..%.3f s (%lld frames) to the clipboard", FramesToSeconds(a), FramesToSeconds(b),
        static_cast<long long>(b - a));
    notify();
    return true;
}

bool Editor::pasteAt(int64_t at, int64_t ra, int64_t rb)
{
    if (!needAudio()) return false;
    if (m_clip.length() <= 0) { m_error = "the clipboard is empty (Copy or Cut first)"; return false; }
    const Timeline& cur = m_states[size_t(m_index)].timeline;
    ra = std::clamp<int64_t>(ra, 0, length());
    rb = std::clamp<int64_t>(rb, ra, length());
    State st;
    st.kind = Kind::Paste;
    st.name = "Paste";
    st.timeline = cur;
    if (rb > ra) {
        at = ra;
        st.timeline.replace(ra, rb, m_clip);
        st.splices = {{ra, rb - ra, m_clip.length()}};
    } else {
        if (at < 0) at = AppContext::Get().engine().position();
        at = std::clamp<int64_t>(at, 0, length());
        st.timeline.insert(at, m_clip);
        st.splices = {{at, 0, m_clip.length()}};
    }
    st.selA = at;
    st.selB = at + m_clip.length();
    return commit(std::move(st), at);
}

bool Editor::pasteToNew()
{
    if (!needAudio()) return false;
    if (m_clip.length() <= 0) { m_error = "the clipboard is empty (Copy or Cut first)"; return false; }
    AudioDataPtr audio = m_clip.materialize();
    std::const_pointer_cast<AudioData>(audio)->sourcePath.clear();
    m_applying = true;
    AppContext::Get().setTrack(audio, "");
    m_applying = false;
    Log("edit: Paste to New: untitled, %.3f s", audio->durationSeconds());
    return true;
}

bool Editor::deleteRange(int64_t a, int64_t b)
{
    if (!needRange(a, b, "delete")) return false;
    State st;
    st.kind = Kind::Delete;
    st.name = "Delete";
    st.timeline = m_states[size_t(m_index)].timeline;
    st.timeline.erase(a, b);
    st.splices = {{a, b - a, 0}};
    return commit(std::move(st), a);
}

bool Editor::cropRange(int64_t a, int64_t b)
{
    if (!needRange(a, b, "keep")) return false;
    const int64_t len = length();
    State st;
    st.kind = Kind::Crop;
    st.name = "Crop";
    st.timeline = m_states[size_t(m_index)].timeline.slice(a, b);
    st.splices = {{b, len - b, 0}, {0, a, 0}};
    st.selA = 0;
    st.selB = b - a;
    const int64_t ph = std::clamp<int64_t>(AppContext::Get().engine().position() - a, 0, b - a);
    return commit(std::move(st), ph);
}

bool Editor::levelEdit(int64_t a, int64_t b, Kind kind, const std::string& name, const std::function<void(float*, int64_t)>& process)
{
    if (!needRange(a, b, "change")) return false;
    auto buf = std::make_shared<AudioData>();
    buf->sampleRate = m_audio->sampleRate;
    buf->channels = kChannels;
    buf->samples.assign(m_audio->samples.begin() + a * kChannels, m_audio->samples.begin() + b * kChannels);
    process(buf->samples.data(), b - a);
    State st;
    st.kind = kind;
    st.name = name;
    st.timeline = m_states[size_t(m_index)].timeline;
    st.timeline.replace(a, b, Timeline(buf));
    if (hasSelection()) { st.selA = selA(); st.selB = selB(); }
    return commit(std::move(st), -1);
}

bool Editor::silenceRange(int64_t a, int64_t b)
{
    return levelEdit(a, b, Kind::Silence, "Silence", [](float* x, int64_t n) { std::fill(x, x + n * kChannels, 0.0f); });
}

bool Editor::amplifyRange(int64_t a, int64_t b, double dbL, double dbR)
{
    if (std::fabs(dbL) > 96 || std::fabs(dbR) > 96) { m_error = "gain must be within +-96 dB"; return false; }
    const std::string name = std::fabs(dbL - dbR) < 1e-9 ? "Amplify " + DbText(dbL)
                                                       : "Amplify L " + DbText(dbL) + " / R " + DbText(dbR);
    const double gl = DbToGain(dbL), gr = DbToGain(dbR);
    return levelEdit(a, b, Kind::Amplify, name, [gl, gr](float* x, int64_t n) { ApplyGain(x, n, gl, gr); });
}

bool Editor::normalizeRange(int64_t a, int64_t b, double peakDb, bool perChannel)
{
    if (!needRange(a, b, "normalize")) return false;
    if (peakDb > 6 || peakDb < -96) { m_error = "the peak level must be between -96 and +6 dBFS"; return false; }
    float pl = 0, pr = 0;
    MeasurePeak(m_audio->samples.data() + a * kChannels, b - a, pl, pr);
    if (std::max(pl, pr) <= 0.f) { m_error = "the selection is silent; there is nothing to normalize"; return false; }
    const double target = DbToGain(peakDb);
    double gl, gr;
    if (perChannel) {
        gl = pl > 0 ? target / pl : 1.0;
        gr = pr > 0 ? target / pr : 1.0;
    } else {
        gl = gr = target / std::max(pl, pr);
    }
    char nm[96];
    std::snprintf(nm, sizeof nm, "Normalize to %.1f dB%s", peakDb, perChannel ? " (per channel)" : "");
    Log("edit: normalize peak L %.6f R %.6f -> gain L %.4f dB R %.4f dB", pl, pr, GainToDb(gl), GainToDb(gr));
    return levelEdit(a, b, Kind::Normalize, nm, [gl, gr](float* x, int64_t n) { ApplyGain(x, n, gl, gr); });
}

bool Editor::fadeRange(int64_t a, int64_t b, bool fadeIn, FadeCurve curve)
{
    char nm[64];
    std::snprintf(nm, sizeof nm, "%s (%s)", fadeIn ? "Fade In" : "Fade Out", FadeCurveName(curve));
    return levelEdit(a, b, fadeIn ? Kind::FadeIn : Kind::FadeOut, nm,
                     [fadeIn, curve](float* x, int64_t n) { ApplyFade(x, n, fadeIn, curve); });
}

// ---------------------------------------------------------------- live preview

void Editor::beginPreview()
{
    if (!m_audio || m_preview) return;
    auto p = std::make_shared<Preview>();
    targetRange(p->a, p->b);
    auto& engine = AppContext::Get().engine();
    p->previous = engine.source();
    p->source = std::make_shared<GainSource>(m_audio, p->a, p->b);
    engine.swapSource(p->source, -1);
    Preview* raw = p.get();
    p->timer.Bind(wxEVT_TIMER, [this, raw](wxTimerEvent&) {
        if (!m_preview || m_preview.get() != raw || !raw->waveDirty) return;
        raw->waveDirty = false;
        raw->lastWave = std::chrono::steady_clock::now();
        auto copy = std::make_shared<AudioData>(*m_audio);
        ApplyGain(copy->samples.data() + raw->a * kChannels, raw->b - raw->a, DbToGain(raw->dbL), DbToGain(raw->dbR));
        waveform()->replaceAudio(copy, false);
    });
    m_preview = p;
}

void Editor::setPreviewGain(double dbL, double dbR)
{
    if (!m_preview) beginPreview();
    if (!m_preview) return;
    m_preview->dbL = dbL;
    m_preview->dbR = dbR;
    m_preview->source->setGain(float(DbToGain(dbL)), float(DbToGain(dbR)));
    m_preview->waveDirty = true;
    // The waveform redraw copies the song: at most ~12 per second, the last value always lands.
    const auto since = std::chrono::steady_clock::now() - m_preview->lastWave;
    const int wait = std::max(1, 80 - int(std::chrono::duration_cast<std::chrono::milliseconds>(since).count()));
    if (!m_preview->timer.IsRunning()) m_preview->timer.StartOnce(wait);
}

void Editor::endPreview(bool commitIt)
{
    if (!m_preview) return;
    auto p = m_preview;
    m_preview.reset();
    p->timer.Stop();
    auto& engine = AppContext::Get().engine();
    if (engine.source() == p->source) engine.swapSource(p->previous ? p->previous : std::make_shared<BufferSource>(m_audio), -1);
    const bool change = std::fabs(p->dbL) > 1e-6 || std::fabs(p->dbR) > 1e-6;
    if (commitIt && change) {
        amplifyRange(p->a, p->b, p->dbL, p->dbR);
    } else {
        waveform()->replaceAudio(m_audio, false);
        notify();
    }
}

// ---------------------------------------------------------------- files

ExportFormat Editor::defaultFormat() const
{
    ExportFormat f;
    if (m_fileFmt.writable) {
        f.container = m_fileFmt.container;
        f.sample = m_fileFmt.sample;
        f.sampleRate = m_fileFmt.ok ? m_fileFmt.sampleRate : kEngineSampleRate;
    }
    if (f.container == Container::Flac && f.sample == SampleType::F32) f.sample = SampleType::S24;
    return f;
}

std::string Editor::backupPathFor(const std::string& path) const
{
    wxFileName fn(W(path));
    fn.SetName(fn.GetName() + " (backup)");
    return fn.GetFullPath().utf8_string();
}

bool Editor::save(bool backup, bool* needsSaveAs)
{
    if (needsSaveAs) *needsSaveAs = false;
    if (!needAudio()) return false;
    if (m_path.empty() || !m_fileFmt.writable) {
        if (needsSaveAs) *needsSaveAs = true;
        m_error = m_path.empty() ? "this audio has no file yet: use Save As"
                                 : "RiffMaster can't write this file type: use Save As (WAV, FLAC or MP3)";
        return false;
    }
    const ExportFormat fmt = defaultFormat();
    if (fmt.container == Container::Mp3 && !FfmpegAvailable()) {
        if (needsSaveAs) *needsSaveAs = true;
        m_error = "saving MP3 needs ffmpeg: use Save As WAV or FLAC instead";
        return false;
    }
    if (backup) {
        const std::string bak = backupPathFor(m_path);
        if (!wxFileExists(W(bak)) && wxFileExists(W(m_path))) {
            if (wxCopyFile(W(m_path), W(bak), false)) Log("edit: backup of the original -> %s", bak.c_str());
            else { m_error = "could not make the backup copy " + bak; return false; }
        }
    }
    m_lastWrite = WriteAudioFile(m_path, *m_audio, fmt);
    if (!m_lastWrite.ok) { m_error = m_lastWrite.error; return false; }
    Log("edit: saved %s (%s, %lld frames, %lld clipped samples, %.0f ms)", m_path.c_str(), fmt.describe().c_str(),
        static_cast<long long>(m_lastWrite.framesWritten), static_cast<long long>(m_lastWrite.clippedSamples), m_lastWrite.ms);
    m_savedIndex = m_index;
    m_fileIndex = (fmt.container == Container::Wav && fmt.sample == SampleType::F32 && fmt.sampleRate == m_audio->sampleRate) ? m_index : -1;
    syncPersistPath();
    notify();
    return true;
}

bool Editor::saveAs(const std::string& path, const ExportFormat& fmt, bool changeDocument, bool selectionOnly)
{
    if (!needAudio()) return false;
    AudioDataPtr data = m_audio;
    if (selectionOnly && hasSelection()) data = m_states[size_t(m_index)].timeline.slice(selA(), selB()).materialize();
    m_lastWrite = WriteAudioFile(path, *data, fmt);
    if (!m_lastWrite.ok) { m_error = m_lastWrite.error; return false; }
    Log("edit: %s %s (%s, %lld frames, %lld clipped samples, %.0f ms)", changeDocument ? "saved as" : "exported",
        path.c_str(), fmt.describe().c_str(), static_cast<long long>(m_lastWrite.framesWritten),
        static_cast<long long>(m_lastWrite.clippedSamples), m_lastWrite.ms);
    if (changeDocument) {
        m_path = path;
        m_fileFmt = ProbeAudioFile(path);
        m_savedIndex = m_index;
        m_fileIndex = (fmt.container == Container::Wav && fmt.sample == SampleType::F32 && fmt.sampleRate == m_audio->sampleRate) ? m_index : -1;
        AppContext::Get().setTrackPath(path);
        syncPersistPath();
    }
    notify();
    return true;
}

} // namespace rm
