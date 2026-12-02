#include "library/SongLibrary.h"
#include "app/AppContext.h"
#include "app/Env.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/Overlay.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "isolate/IsolatePanel.h"
#include "loop/LoopControls.h"
#include "loop/LoopStore.h"
#include "stems/StemCache.h"
#include "stems/StemsPanel.h"
#include "stretch/SpeedControl.h"
#include "waveform/WaveformPanel.h"

#include <wx/app.h>
#include <wx/bookctrl.h>
#include <wx/config.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/stopwatch.h>
#include <wx/time.h>
#include <wx/utils.h>

#include <miniaudio.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <system_error>
#include <thread>

namespace rm {
namespace {

wxString W(const std::string& s) { return wxString::FromUTF8(s); }

bool SamePath(const std::string& a, const std::string& b)
{
    if (a.empty() || b.empty()) return false;
#ifdef __WXMSW__
    return W(a).IsSameAs(W(b), false);
#else
    return a == b;
#endif
}

std::string Normalize(const wxString& path)
{
    wxFileName fn(path);
    fn.MakeAbsolute();
    fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
    return fn.GetFullPath().utf8_string();
}

wxString TitleOf(const std::string& path) { return wxFileName(W(path)).GetName(); }

// Length of an audio file without decoding it (miniaudio formats); -1 when unknown.
double ProbeSeconds(const std::string& path)
{
    ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, 44100);
    ma_decoder dec;
#ifdef _WIN32
    if (ma_decoder_init_file_w(W(path).wc_str(), &cfg, &dec) != MA_SUCCESS) return -1;
#else
    if (ma_decoder_init_file(path.c_str(), &cfg, &dec) != MA_SUCCESS) return -1;
#endif
    ma_uint64 frames = 0;
    double s = -1;
    if (ma_decoder_get_length_in_pcm_frames(&dec, &frames) == MA_SUCCESS && frames > 0) s = double(frames) / 44100.0;
    ma_decoder_uninit(&dec);
    return s;
}

size_t BytesOf(const AudioDataPtr& a) { return a ? a->samples.size() * sizeof(float) : 0; }

// Round 13: size and modification time of a file (-1 when it cannot be read); the markers kept in the settings store
// are trusted only while both are unchanged.
void FileStamp(const std::string& path, long long& size, long long& time)
{
    std::error_code ec;
#ifdef _WIN32
    const std::filesystem::path p(W(path).ToStdWstring());
#else
    const std::filesystem::path p(path);
#endif
    const auto sz = std::filesystem::file_size(p, ec);
    size = ec ? -1 : static_cast<long long>(sz);
    const auto t = std::filesystem::last_write_time(p, ec);
    time = ec ? -1 : static_cast<long long>(t.time_since_epoch().count());
}

int ScanThreads()
{
    const unsigned hw = std::thread::hardware_concurrency();
    return std::clamp(int(hw / 2), 2, 6);
}

} // namespace

SongLibrary::SongLibrary(MainFrame* frame) : m_frame(frame)
{
    if (const wxString mb = AppEnv("LIBRARY_MB"); !mb.empty()) {
        double v = 0;
        if (mb.ToCDouble(&v) && v >= 0) setMemoryCapMb(v);
    }
    auto& app = AppContext::Get();
    app.addTrackLeavingListener([this] { onLeaving(); });
    app.addTrackListener([this](const AudioDataPtr& a, const std::string& p) { onTrack(a, p); });
    load();
    m_timer.Bind(wxEVT_TIMER, &SongLibrary::onTimer, this);
    m_timer.Start(500);
}

SongLibrary::~SongLibrary() { m_timer.Stop(); }

void SongLibrary::setMemoryCapMb(double mb) { m_capBytes = size_t(std::max(0.0, mb) * 1024.0 * 1024.0); }

void SongLibrary::notify()
{
    // Two songs with the same file name (stems folders: ".../Song A/mixture.wav", ".../Song B/mixture.wav")
    // are told apart by their folder: "Song A", "Song B" (the tooltip and Open Recent show the full path).
    for (auto& e : m_songs) {
        if (e.path.empty()) continue;
        const wxFileName fn(W(e.path));
        int same = 0;
        for (const auto& o : m_songs)
            if (!o.path.empty() && wxFileName(W(o.path)).GetName().IsSameAs(fn.GetName(), false)) ++same;
        const wxArrayString dirs = fn.GetDirs();
        e.title = same > 1 && !dirs.empty() ? dirs.Last() : fn.GetName();
    }
    for (auto& l : m_listeners) l();
}

int SongLibrary::indexOfPath(const std::string& p) const
{
    for (size_t i = 0; i < m_songs.size(); ++i)
        if (SamePath(m_songs[i].path, p)) return int(i);
    return -1;
}

int SongLibrary::indexOfKey(const std::string& key) const
{
    for (size_t i = 0; i < m_songs.size(); ++i)
        if (m_songs[i].key == key) return int(i);
    return -1;
}

SongEntry* SongLibrary::find(const std::string& key)
{
    const int i = indexOfKey(key);
    return i < 0 ? nullptr : &m_songs[size_t(i)];
}

bool SongLibrary::edited(int i) const
{
    if (i < 0 || i >= int(m_songs.size())) return false;
    if (i == m_current) return m_frame->editor() && m_frame->editor()->modified();
    const auto& p = m_songs[size_t(i)].session.parked;
    return p && Editor::ParkedModified(*p);
}

bool SongLibrary::inMemory(int i) const
{
    return i >= 0 && i < int(m_songs.size()) && (i == m_current || m_songs[size_t(i)].session.audio);
}

size_t SongLibrary::memoryBytes() const
{
    size_t n = 0;
    for (const auto& e : m_songs) n += BytesOf(e.session.audio);
    return n;
}

bool SongLibrary::anyParkedUnsaved(wxString* names) const
{
    bool any = false;
    for (size_t i = 0; i < m_songs.size(); ++i) {
        if (int(i) == m_current || !edited(int(i))) continue;
        if (names) *names += (any ? ", " : "") + m_songs[i].title;
        any = true;
    }
    return any;
}

int SongLibrary::firstParkedUnsaved() const
{
    for (size_t i = 0; i < m_songs.size(); ++i)
        if (int(i) != m_current && edited(int(i))) return int(i);
    return -1;
}

void SongLibrary::touch(SongEntry& e) { e.session.lastUse = ++m_clock; }

// ---------------------------------------------------------------- open / switch

bool SongLibrary::open(const wxString& pathIn)
{
    const std::string path = Normalize(pathIn);
    if (const int i = indexOfPath(path); i >= 0) return switchTo(i);
    const wxString wpath = W(path);
    m_lastError.clear();
    wxBusyCursor busy;
    // Round 13: the window stays as it is under a curtain until the new song is laid out and painted (a loading card
    // on it after 300 ms).
    const bool covered = coverForSwitch(wxFileName(wpath).GetName());
    m_frame->showLoading(wxFileName(wpath).GetName());
    wxStopWatch sw;
    DecodeResult r;
    std::shared_ptr<void> analysis;
    if (m_adopted && SamePath(m_adoptedPath, path)) { r.audio = m_adopted; analysis = m_adoptedAnalysis; }   // decoded while the window was built
    else r = DecodeAudioFile(path);
    m_adopted.reset();
    m_adoptedAnalysis.reset();
    m_adoptedPath.clear();
    if (analysis && r.audio) m_frame->practice()->loopControls()->primeRunningAnalysis(path, r.audio->frames(), analysis);
    if (!r.audio) {
        Log("load failed: %s: %s", path.c_str(), r.error.c_str());
        m_lastError = r.error.empty() ? std::string("could not decode the file") : r.error;
        m_frame->refreshSongInfo();
        if (covered) uncover(true);
        if (!wxFileExists(wpath)) { onMissing(path, true); return false; }
        if (!m_quiet) wxMessageBox("Could not load\n" + wpath + "\n\n" + W(r.error), "RiffRider", wxOK | wxICON_ERROR, m_frame);
        return false;
    }
    const long decodeMs = sw.Time();
    m_frame->practice()->setStemsHint(path, false);
    AppContext::Get().setTrack(r.audio, path);
    if (covered) uncover(false);
    m_stats.maxDecodeMs = std::max(m_stats.maxDecodeMs, double(sw.Time()));   // first open: decode + the new song
    const double secs = r.audio->durationSeconds();
    Log("loaded %s: %.2f s, %lld frames%s, decode %ld ms", path.c_str(), secs, static_cast<long long>(r.audio->frames()),
        r.usedFfmpeg ? " (ffmpeg)" : "", decodeMs);
    evict();
    return true;
}

void SongLibrary::add(const std::vector<wxString>& paths)
{
    bool changed = false;
    for (const wxString& p : paths) {
        const std::string path = Normalize(p);
        if (indexOfPath(path) >= 0 || !wxFileExists(W(path))) continue;
        SongEntry e;
        e.key = e.path = path;
        e.title = TitleOf(path);
        m_songs.push_back(std::move(e));
        scan(int(m_songs.size()) - 1);
        changed = true;
        Log("library: added %s", path.c_str());
    }
    if (!changed) return;
    save();
    notify();
    decodeAhead();
}

bool SongLibrary::switchTo(int i)
{
    if (i < 0 || i >= int(m_songs.size())) return false;
    if (i == m_current) return true;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
    SongEntry* e = &m_songs[size_t(i)];
    const std::string key = e->key;
    AudioDataPtr audio = e->session.audio;
    const bool fromMemory = bool(audio);
    bool usedFfmpeg = false;
    m_lastError.clear();
    if (!audio) {
        if (e->path.empty()) return false;
        if (!wxFileExists(W(e->path))) { onMissing(e->path, false); return false; }
    }
    // Round 13: a curtain (a copy of the window as it is) until the switched-to song is laid out and painted; a
    // loading card on it when the switch takes over 300 ms (decoding a song not in memory).
    const bool covered = coverForSwitch(e->title);
    if (!audio) {
        wxBusyCursor busy;
        m_frame->showLoading(e->title);
        DecodeResult r = DecodeAudioFile(e->path);
        if (!r.audio) {
            Log("load failed: %s: %s", e->path.c_str(), r.error.c_str());
            m_lastError = r.error.empty() ? std::string("could not decode the file") : r.error;
            m_frame->refreshSongInfo();
            if (covered) uncover(true);
            if (!m_quiet) wxMessageBox("Could not load\n" + W(e->path) + "\n\n" + W(r.error), "RiffRider", wxOK | wxICON_ERROR, m_frame);
            return false;
        }
        audio = r.audio;
        usedFfmpeg = r.usedFfmpeg;
        e = &m_songs[size_t(indexOfKey(key))];
        e->session.audio = audio;
        e->seconds = audio->durationSeconds();
    }
    auto& eng = AppContext::Get().engine();
    const bool wasPlaying = eng.isPlaying();
    bool faded = false;
    if (wasPlaying) faded = eng.pauseFaded();   // before the leaving hook: fade, never a cut
    if (e->session.hasAnalysis && !e->path.empty())
        m_frame->practice()->loopControls()->primeAnalysis(e->path, audio->frames(), e->session.analysis);
    else if (e->session.runningAnalysis && !e->path.empty())
        m_frame->practice()->loopControls()->primeRunningAnalysis(e->path, audio->frames(), e->session.runningAnalysis);
    e->session.runningAnalysis.reset();
    m_pendingKey = key;
    m_frame->practice()->setStemsHint(e->path, e->stems);
    const auto t1 = clk::now();
    AppContext::Get().setTrack(audio, e->path);
    m_pendingKey.clear();
    const int idx = indexOfKey(key);
    if (idx < 0) { if (covered) uncover(false); return false; }
    const auto t2 = clk::now();
    restore(m_songs[size_t(idx)]);
    const auto t3 = clk::now();
    auto msOf = [](clk::time_point a, clk::time_point b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
    m_stats.lastParts = {msOf(t0, t1), msOf(t1, t2), msOf(t2, t3)};
    const double ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
    ++m_stats.count;
    m_stats.lastMs = ms;
    m_stats.lastFromMemory = fromMemory;
    m_stats.lastFaded = faded;
    if (fromMemory) {
        ++m_stats.fromMemory;
        m_stats.maxMemoryMs = std::max(m_stats.maxMemoryMs, ms);
        m_stats.memoryMs.push_back(ms);
    } else {
        m_stats.maxDecodeMs = std::max(m_stats.maxDecodeMs, ms);
    }
    Log("library: switched to %d \"%s\" in %.1f ms (%s%s%s; before %.1f, new song %.1f, its state %.1f ms)", idx + 1,
        m_songs[size_t(idx)].title.utf8_str().data(), ms,
        fromMemory ? "in memory" : "decoded", usedFfmpeg ? ", ffmpeg" : "", wasPlaying ? (faded ? ", playback faded out" : ", playback stopped") : "",
        m_stats.lastParts[0], m_stats.lastParts[1], m_stats.lastParts[2]);
    evict();
    m_frame->refreshSongInfo();
    notify();
    if (covered) uncover(false);
    return true;
}

void SongLibrary::adoptDecoded(const std::string& pathUtf8, const AudioDataPtr& audio, std::shared_ptr<void> analysis)
{
    if (!audio) return;
    const std::string path = Normalize(W(pathUtf8));
    if (const int i = indexOfPath(path); i >= 0) {
        SongEntry& e = m_songs[size_t(i)];
        if (!e.session.audio) {
            e.session.audio = audio;
            e.seconds = audio->durationSeconds();
            if (analysis && !e.session.hasAnalysis) e.session.runningAnalysis = std::move(analysis);
        }
        return;
    }
    m_adoptedPath = path;
    m_adopted = audio;
    m_adoptedAnalysis = std::move(analysis);
}

bool SongLibrary::coverForSwitch(const wxString& title)
{
    if (!m_curtain || !m_frame->IsShownOnScreen()) return false;
    wxStopWatch sw;
    if (!overlay::Cover(m_frame)) return false;
    if (sw.Time() > 30) Log("library: the switch curtain took %ld ms to go up", sw.Time());
    // the loading card goes over the waveform on the Practice tab, else over the tab's area
    wxWindow* area = m_frame->notebook();
    if (WaveformPanel* w = m_frame->practice()->waveform(); w && w->IsShownOnScreen()) area = w;
    wxRect r = area->GetScreenRect();
    r.SetPosition(m_frame->ScreenToClient(r.GetPosition()));
    // the card shows 200 ms after the curtain went up: with the click before it and the paint after it, a switch that
    // takes over ~300 ms from the click to the new song on screen has it
    overlay::CoverLoading(m_frame, r, "Loading " + title + wxString::FromUTF8("\xE2\x80\xA6"), 200);
    return true;
}

void SongLibrary::uncover(bool now)
{
    if (now) overlay::Lift(m_frame);
    else m_frame->liftCurtainWhenIdle();
}

bool SongLibrary::switchBy(int delta)
{
    if (m_songs.empty()) return false;
    const int n = int(m_songs.size());
    int i = m_current < 0 ? (delta > 0 ? 0 : n - 1) : m_current + delta;
    if (i < 0 || i >= n) return false;
    return switchTo(i);
}

void SongLibrary::onLeaving()
{
    if (m_current < 0 || m_current >= int(m_songs.size())) return;
    SongEntry& e = m_songs[size_t(m_current)];
    SongSession& s = e.session;
    auto& eng = AppContext::Get().engine();
    if (eng.isPlaying()) eng.pauseFaded();
    PracticePanel* pp = m_frame->practice();
    WaveformPanel* w = pp->waveform();
    LoopControls* lc = pp->loopControls();
    s.visited = true;
    s.playhead = eng.position();
    s.viewStart = w->viewStart();
    s.viewEnd = w->viewEnd();
    s.selA = w->hasSelection() ? w->selectionStart() : 0;
    s.selB = w->hasSelection() ? w->selectionEnd() : 0;
    if (SpeedControl* sc = pp->speedControl()) { s.speed = sc->speed(); s.pitch = sc->pitch(); }
    if (auto* iso = pp->isolate()) { s.iso = iso->params(); s.isoGuiding = iso->guiding(); }
    s.isoShown = pp->isolateShown();
    SongAnalysis a;
    if (lc->analysisForReuse(a)) { s.analysis = std::move(a); s.hasAnalysis = true; s.runningAnalysis.reset(); }
    else if (!s.hasAnalysis) s.runningAnalysis = lc->runningAnalysis();   // left before its analysis finished
    // what the list shows while the song is not on screen
    e.sections = int(lc->sections().size());
    e.savedLoop = lc->hasRegion();
    e.stems = stemsMarker(e);
    e.scanned = true;
    if (Editor* ed = m_frame->editor()) s.parked = ed->park();
    if (e.path.empty() && !s.audio) s.audio = AppContext::Get().track();   // untitled: only in memory
}

void SongLibrary::onTrack(const AudioDataPtr& audio, const std::string& path)
{
    if (!m_isoDefaultsSet) {
        if (auto* iso = m_frame->practice()->isolate()) m_isoDefaults = iso->params();
        m_isoDefaultsSet = true;
    }
    if (!audio) { m_current = -1; notify(); return; }
    int idx = !m_pendingKey.empty() ? indexOfKey(m_pendingKey) : !path.empty() ? indexOfPath(path) : -1;
    const bool viaSwitch = !m_pendingKey.empty();
    if (idx < 0) {
        SongEntry e;
        e.path = path;
        if (path.empty()) {
            e.key = "untitled:" + std::to_string(++m_untitled);
            e.title = wxString::Format("Untitled %d", m_untitled);
        } else {
            e.key = path;
            e.title = TitleOf(path);
        }
        m_songs.push_back(std::move(e));
        idx = int(m_songs.size()) - 1;
        Log("library: added %s (song %d)", path.empty() ? "an untitled song" : path.c_str(), idx + 1);
    }
    SongEntry& e = m_songs[size_t(idx)];
    m_current = idx;
    e.missing = false;
    if (!e.path.empty() && e.fileSize < 0) FileStamp(e.path, e.fileSize, e.fileTime);   // round 13 (kept markers)
    e.seconds = audio->durationSeconds();
    if (!e.session.audio) e.session.audio = audio;
    touch(e);
    if (!path.empty()) addRecent(path);
    if (!viaSwitch) {
        // A song opened (not switched to): it starts like a fresh load, with its own state.
        e.session.parked.reset();
        applyNewSongDefaults();
    }
    save();
    notify();
}

void SongLibrary::applyNewSongDefaults()
{
    PracticePanel* pp = m_frame->practice();
    if (SpeedControl* sc = pp->speedControl()) {
        if (std::abs(sc->speed() - 1.0) > 1e-9) sc->setSpeed(1.0);
        if (std::abs(sc->pitch()) > 1e-9) sc->setPitch(0.0);
    }
    if (pp->isolateShown()) pp->showIsolate(false);
    if (auto* iso = pp->isolate(); iso && m_isoDefaultsSet) {
        const auto& p = iso->params();
        if (p.on || p.lowHz != m_isoDefaults.lowHz || p.highHz != m_isoDefaults.highHz || p.amountDb != m_isoDefaults.amountDb ||
            p.mute != m_isoDefaults.mute || p.panOn != m_isoDefaults.panOn || p.panLo != m_isoDefaults.panLo ||
            p.panHi != m_isoDefaults.panHi || p.useStem != m_isoDefaults.useStem || p.fuller != m_isoDefaults.fuller ||
            p.harmonics != m_isoDefaults.harmonics) {
            isolate::Params d = m_isoDefaults;
            d.on = false;
            iso->setParams(d, false);
        }
    }
}

void SongLibrary::restore(SongEntry& e)
{
    SongSession& s = e.session;
    PracticePanel* pp = m_frame->practice();
    WaveformPanel* w = pp->waveform();
    const bool hadParked = bool(s.parked);
    if (hadParked) {
        if (Editor* ed = m_frame->editor()) ed->unpark(s.parked);
        s.parked.reset();
    }
    if (!s.visited) { applyNewSongDefaults(); return; }
    if (SpeedControl* sc = pp->speedControl()) {
        if (std::abs(sc->speed() - s.speed) > 1e-9) sc->setSpeed(s.speed);
        if (std::abs(sc->pitch() - s.pitch) > 1e-9) sc->setPitch(s.pitch);
    }
    if (auto* iso = pp->isolate()) {
        isolate::Params p = s.iso;
        p.on = s.isoShown && s.iso.on;
        iso->setParams(p, false);
        if (s.isoShown != pp->isolateShown()) pp->showIsolate(s.isoShown);
        iso->setGuiding(s.isoGuiding);
    }
    auto& eng = AppContext::Get().engine();
    const int64_t len = eng.length();
    if (!hadParked) {
        if (s.selB > s.selA && s.selB <= len) w->setSelection(s.selA, s.selB);
        else if (w->hasSelection()) w->clearSelection();
    }
    if (s.viewEnd > s.viewStart && s.viewStart >= 0 && s.viewEnd <= len) w->setView(s.viewStart, s.viewEnd);
    eng.seek(std::clamp<int64_t>(s.playhead, 0, len));
    w->setPlayhead(eng.position());
    // The waveform may settle its layout after this (first paint at a new size): keep the view.
    const std::string key = e.key;
    const int64_t vs = s.viewStart, ve = s.viewEnd;
    m_frame->CallAfter([this, key, vs, ve] {
        if (m_current < 0 || m_songs[size_t(m_current)].key != key) return;
        WaveformPanel* wv = m_frame->practice()->waveform();
        if (ve > vs && vs >= 0 && ve <= AppContext::Get().engine().length() && (wv->viewStart() != vs || wv->viewEnd() != ve))
            wv->setView(vs, ve);
    });
}

// ---------------------------------------------------------------- memory

void SongLibrary::evict()
{
    // Least recently used first; never the current song, one with unsaved edits / history, an untitled one.
    for (;;) {
        size_t total = memoryBytes();
        if (m_current >= 0) total -= std::min(total, BytesOf(m_songs[size_t(m_current)].session.audio));
        if (total <= m_capBytes) return;
        int victim = -1;
        for (size_t i = 0; i < m_songs.size(); ++i) {
            const auto& e = m_songs[i];
            if (int(i) == m_current || !e.session.audio || e.session.parked || e.path.empty() || e.key == m_decoding) continue;
            if (victim < 0 || e.session.lastUse < m_songs[size_t(victim)].session.lastUse) victim = int(i);
        }
        if (victim < 0) return;
        Log("library: memory %.0f MB over the %.0f MB cap: %s leaves memory (decoded again when you switch to it)",
            double(total) / 1048576.0, double(m_capBytes) / 1048576.0, m_songs[size_t(victim)].title.utf8_str().data());
        m_songs[size_t(victim)].session.audio.reset();
    }
}

void SongLibrary::decodeAhead()
{
    // One background decode at a time, songs added but never opened, while it fits under the cap.
    if (!m_decoding.empty()) return;
    for (const auto& e : m_songs) {
        if (e.session.audio || e.path.empty() || e.missing || e.session.visited) continue;
        const double estimate = (e.seconds > 0 ? e.seconds : 240.0) * 44100.0 * 2 * sizeof(float);
        if (double(memoryBytes()) + estimate > double(m_capBytes)) return;
        m_decoding = e.key;
        const std::string key = e.key, path = e.path;
        std::weak_ptr<int> alive = m_alive;
        std::thread([this, alive, key, path] {
            DecodeResult r = DecodeAudioFile(path);
            if (wxTheApp) wxTheApp->CallAfter([this, alive, key, path, r] {
                if (alive.expired()) return;
                m_decoding.clear();
                if (SongEntry* s = find(key); s && r.audio && !s->session.audio) {
                    s->session.audio = r.audio;
                    s->seconds = r.audio->durationSeconds();
                    Log("library: decoded %s ahead (%.1f s)", path.c_str(), s->seconds);
                    notify();
                }
                decodeAhead();
            });
        }).detach();
        return;
    }
}

// ---------------------------------------------------------------- remove / missing / recent

bool SongLibrary::remove(int i, bool force)
{
    if (i < 0 || i >= int(m_songs.size())) return false;
    const bool unsaved = edited(i) || (m_songs[size_t(i)].path.empty());
    const wxString title = m_songs[size_t(i)].title;
    if (unsaved && !force) {
        if (m_quiet) {
            Log("library: not removing \"%s\": it has unsaved edits", title.utf8_str().data());
            return false;
        }
        wxMessageDialog q(m_frame, "Remove " + title + " from the list and discard its unsaved edits?", "RiffRider",
                          wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        q.SetExtendedMessage("The edits are only in memory. The file on disk stays as it is.");
        q.SetYesNoLabels("Discard edits and remove", "Cancel");
        if (q.ShowModal() != wxID_YES) return false;
    }
    const std::string key = m_songs[size_t(i)].key;
    if (i == m_current) {
        // Show a neighbor (or nothing); the leaving hook parks this song first, then it goes.
        const int n = int(m_songs.size());
        int next = i + 1 < n ? i + 1 : i - 1;
        bool shown = false;
        while (next >= 0 && next < n && !shown) {
            shown = switchTo(next);
            if (!shown) next = next > i ? next + 1 : next - 1;
        }
        if (!shown) {
            AppContext::Get().engine().pauseFaded();
            if (Editor* ed = m_frame->editor()) ed->park();   // dropped with the entry
            m_current = -1;
            m_pendingKey = "-";
            AppContext::Get().setTrack(nullptr, "");
            m_pendingKey.clear();
            m_frame->refreshSongInfo();
        }
    }
    const int idx = indexOfKey(key);
    if (idx < 0) return false;
    Log("library: removed \"%s\" from the list%s (the file is not touched)", title.utf8_str().data(), unsaved ? ", edits discarded" : "");
    m_songs.erase(m_songs.begin() + idx);
    if (m_current > idx) --m_current;
    save();
    notify();
    return true;
}

void SongLibrary::addRecent(const std::string& path)
{
    m_recent.erase(std::remove_if(m_recent.begin(), m_recent.end(), [&](const std::string& r) { return SamePath(r, path); }),
                   m_recent.end());
    m_recent.insert(m_recent.begin(), path);
    if (m_recent.size() > size_t(kMaxRecent)) m_recent.resize(size_t(kMaxRecent));
}

void SongLibrary::forgetRecent(const std::string& path)
{
    const size_t n = m_recent.size();
    m_recent.erase(std::remove_if(m_recent.begin(), m_recent.end(), [&](const std::string& r) { return SamePath(r, path); }),
                   m_recent.end());
    if (n != m_recent.size()) { save(); notify(); }
}

void SongLibrary::clearRecent()
{
    m_recent.clear();
    Log("library: recent files cleared");
    save();
    notify();
}

bool SongLibrary::openRecent(int i)
{
    if (i < 0 || i >= int(m_recent.size())) return false;
    const std::string path = m_recent[size_t(i)];
    if (!wxFileExists(W(path)) && indexOfPath(path) < 0) { onMissing(path, true); return false; }
    if (const int s = indexOfPath(path); s >= 0) return switchTo(s);
    return open(W(path));
}

bool SongLibrary::onMissing(const std::string& path, bool fromRecent)
{
    const wxString name = wxFileName(W(path)).GetFullName();
    const int idx = indexOfPath(path);
    if (idx >= 0) { m_songs[size_t(idx)].missing = true; notify(); }
    m_lastMessage = {};
    m_lastMessage.text = ("Can't find \"" + name + "\". It may have been moved, renamed or deleted.\n" + W(path)).utf8_string();
    m_lastMessage.offeredRemoval = true;
    std::string answer = m_missingAnswer;
    if (!m_quiet) {
        wxMessageDialog q(m_frame, "Can't find \"" + name + "\"", "RiffRider", wxYES_NO | wxCANCEL | wxYES_DEFAULT | wxICON_WARNING);
        q.SetExtendedMessage("It may have been moved, renamed or deleted:\n" + W(path) +
                             "\n\nRemove it from the " + (fromRecent ? "recent files" : "song list") +
                             "? Nothing is deleted from your disk.");
        q.SetYesNoCancelLabels("Remove from list", "Locate...", "Keep");
        const int r = q.ShowModal();
        answer = r == wxID_YES ? "remove" : r == wxID_NO ? "locate" : "keep";
    }
    m_lastMessage.answer = answer;
    Log("library: missing file %s (%s); offered to remove it: %s", path.c_str(), fromRecent ? "recent files" : "song list", answer.c_str());
    if (answer == "remove") {
        forgetRecent(path);
        if (const int s = indexOfPath(path); s >= 0) {
            if (s == m_current) m_songs[size_t(s)].missing = true;   // still shown from memory: keep it
            else { m_songs.erase(m_songs.begin() + s); if (m_current > s) --m_current; }
        }
        save();
        notify();
        return true;
    }
    if (answer == "locate") {
        wxFileDialog dlg(m_frame, "Locate " + name, wxFileName(W(path)).GetPath(), name,
                         "Audio files|*.mp3;*.wav;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.aif;*.aiff;*.wma|All files|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() != wxID_OK) return false;
        const std::string now = Normalize(dlg.GetPath());
        forgetRecent(path);
        if (const int s = indexOfPath(path); s >= 0 && s != m_current && indexOfPath(now) < 0) {
            m_songs[size_t(s)].path = m_songs[size_t(s)].key = now;
            m_songs[size_t(s)].title = TitleOf(now);
            m_songs[size_t(s)].missing = false;
            m_songs[size_t(s)].session = SongSession{};
            save();
            return switchTo(s);
        }
        return open(W(now));
    }
    return false;
}

// ---------------------------------------------------------------- background scan

// Round 13: scans wait in a queue and run on a few threads (one detached thread per song made a 60-song list hash
// 60 files at once at startup).
void SongLibrary::scan(int i)
{
    if (i < 0 || i >= int(m_songs.size()) || m_songs[size_t(i)].path.empty()) return;
    const std::string key = m_songs[size_t(i)].key;
    if (std::find(m_scanQueue.begin(), m_scanQueue.end(), key) == m_scanQueue.end()) m_scanQueue.push_back(key);
    pumpScans();
}

void SongLibrary::pumpScans()
{
    while (m_scanRunning < ScanThreads() && !m_scanQueue.empty()) {
        const std::string key = m_scanQueue.front();
        m_scanQueue.erase(m_scanQueue.begin());
        SongEntry* entry = find(key);
        if (!entry || entry->path.empty()) continue;
        const std::string path = entry->path;
        const bool wantSeconds = entry->seconds <= 0;
        // round 13: the file's hash kept with its stamp: an unchanged file is not read again to look up its stems
        const std::string knownHash = entry->fileHash;
        const long long knownSize = entry->fileSize, knownTime = entry->fileTime;
        std::weak_ptr<int> alive = m_alive;
        ++m_scanRunning;
        m_scanActive.push_back(key);
        std::thread([this, alive, key, path, wantSeconds, knownHash, knownSize, knownTime] {
            struct R { bool ok = false; int sections = 0; bool loop = false; bool stems = false; double seconds = -1; long long size = -1, time = -1; std::string hash; } r;
            if (wxFileExists(W(path))) {
                r.ok = true;
                FileStamp(path, r.size, r.time);
                SongLoopState st;
                if (LoadSongLoopState(path, st)) { r.sections = int(st.sections.size()); r.loop = st.loopB > st.loopA; }
                r.hash = !knownHash.empty() && knownSize >= 0 && r.size == knownSize && r.time == knownTime ? knownHash : HashFileSha256(path);
                r.stems = !r.hash.empty() && !StemCache::Find(r.hash, "bs_roformer_sw").empty();
                if (wantSeconds) r.seconds = ProbeSeconds(path);
            }
            if (wxTheApp) wxTheApp->CallAfter([this, alive, key, r] {
                if (alive.expired()) return;
                --m_scanRunning;
                if (auto it = std::find(m_scanActive.begin(), m_scanActive.end(), key); it != m_scanActive.end()) m_scanActive.erase(it);
                SongEntry* e = find(key);
                if (e) {
                    if (!r.ok) e->missing = true;
                    else {
                        if (indexOfKey(key) != m_current) {
                            if (e->sections != r.sections || e->savedLoop != r.loop || e->stems != r.stems) m_saveWanted = true;
                            e->sections = r.sections; e->savedLoop = r.loop; e->stems = r.stems;
                        }
                        if (r.seconds > 0 && e->seconds <= 0) { e->seconds = r.seconds; m_saveWanted = true; }
                        if (e->fileSize != r.size || e->fileTime != r.time) { e->fileSize = r.size; e->fileTime = r.time; m_saveWanted = true; }
                        if (e->fileHash != r.hash) { e->fileHash = r.hash; m_saveWanted = true; }
                        e->scanned = true;
                    }
                }
                pumpScans();
                notifySoon();   // round 13: one notice for a burst of scans (each notice rebuilds menus and rows)
                if (m_scanRunning == 0 && m_scanQueue.empty() && m_saveWanted) { m_saveWanted = false; save(); }
            });
        }).detach();
    }
}

// While scans are still running, at most one change notice every 250 ms; the last scan always gives one.
void SongLibrary::notifySoon()
{
    const long long now = wxGetLocalTimeMillis().GetValue();
    const bool more = m_scanRunning > 0 || !m_scanQueue.empty();
    if (more && now - m_lastNotifyMs < 250) { m_notifyPending = true; return; }
    m_notifyPending = false;
    m_lastNotifyMs = now;
    notify();
}

std::string SongLibrary::startupSong(bool* missing) const
{
    std::string s;
    if (!m_savedCurrent.empty() && indexOfPath(m_savedCurrent) >= 0) s = m_savedCurrent;
    else if (!m_recent.empty() && indexOfPath(m_recent.front()) >= 0) s = m_recent.front();   // settings from before round 13
    if (missing) *missing = !s.empty() && !wxFileExists(W(s));
    return s;
}

std::string SongLibrary::StartupSongFromSettings()
{
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return {};
    std::vector<std::string> list;
    const long n = c->ReadLong("/library/count", 0);
    for (long i = 0; i < n && i < 500; ++i) list.push_back(c->Read(wxString::Format("/library/song%ld/path", i), "").utf8_string());
    auto inList = [&](const std::string& p) {
        return !p.empty() && std::any_of(list.begin(), list.end(), [&](const std::string& q) { return SamePath(p, q); });
    };
    const std::string cur = c->Read("/library/current", "").utf8_string();
    if (inList(cur)) return cur;
    const std::string rec = c->Read("/recent/file0", "").utf8_string();
    return inList(rec) ? rec : std::string();
}

bool SongLibrary::allScanned() const
{
    for (const auto& e : m_songs)
        if (!e.path.empty() && !e.missing && !e.scanned) return false;
    return true;
}

int SongLibrary::scannedCount() const
{
    int n = 0;
    for (const auto& e : m_songs) n += (e.scanned || e.missing || e.path.empty()) ? 1 : 0;
    return n;
}

bool SongLibrary::scanPending(int i) const
{
    if (i < 0 || i >= int(m_songs.size())) return false;
    const std::string& k = m_songs[size_t(i)].key;
    return std::find(m_scanQueue.begin(), m_scanQueue.end(), k) != m_scanQueue.end() ||
           std::find(m_scanActive.begin(), m_scanActive.end(), k) != m_scanActive.end();
}

void SongLibrary::verifyAll()
{
    for (size_t i = 0; i < m_songs.size(); ++i)
        if (!m_songs[i].missing && !m_songs[i].path.empty() && int(i) != m_current) scan(int(i));
}

// Round 13: the current song's "stems" marker: stems found in the cache count while they load, and while the cache is
// still being looked up the row keeps what it showed (the marker never blinks off and on while a song opens).
bool SongLibrary::stemsMarker(const SongEntry& e) const
{
    StemsPanel* s = m_frame->stems();
    if (!s) return false;
    using P = StemsPanel::Phase;
    switch (s->phase()) {
    case P::Ready: return true;
    case P::Loading: return !s->stemsStale();
    case P::Hashing: case P::NoTrack: return e.stems && !s->stemsStale();
    default: return false;
    }
}

// Round 13: the current song's row markers right now (the startup sequence and the switch curtain call this before
// the window is shown / uncovered, so the row never changes a moment later).
void SongLibrary::syncCurrent()
{
    if (m_current < 0 || m_current >= int(m_songs.size())) return;
    SongEntry& e = m_songs[size_t(m_current)];
    LoopControls* lc = m_frame->practice()->loopControls();
    const int secs = int(lc->sections().size());
    const bool loop = lc->hasRegion();
    const bool stems = stemsMarker(e);
    if (secs != e.sections || loop != e.savedLoop || stems != e.stems) {
        e.sections = secs; e.savedLoop = loop; e.stems = stems; e.scanned = true;
        m_saveWanted = true;
        notify();
    }
}

void SongLibrary::onTimer(wxTimerEvent&)
{
    bool changed = false;
    // The current song, live: sections, loop, stems, a Save As that moved it to another file.
    if (m_current >= 0 && m_current < int(m_songs.size())) {
        SongEntry& e = m_songs[size_t(m_current)];
        LoopControls* lc = m_frame->practice()->loopControls();
        const int secs = int(lc->sections().size());
        const bool loop = lc->hasRegion();
        const bool stems = stemsMarker(e);
        if (secs != e.sections || loop != e.savedLoop || stems != e.stems) {
            e.sections = secs; e.savedLoop = loop; e.stems = stems; e.scanned = true; changed = true;
            m_saveWanted = true;   // round 13: the markers are kept in the settings store
        }
        const std::string& tp = AppContext::Get().trackPath();
        if (!tp.empty() && !SamePath(tp, e.path) && indexOfPath(tp) < 0) {   // Save As
            Log("library: song %d is now %s", m_current + 1, tp.c_str());
            e.path = e.key = tp;
            e.title = TitleOf(tp);
            e.missing = false;
            addRecent(tp);
            save();
            changed = true;
        }
    }
    // Files that went missing (or came back), every 2 s.
    if (++m_tick % 4 == 0) {
        for (size_t i = 0; i < m_songs.size(); ++i) {
            auto& e = m_songs[i];
            if (e.path.empty()) continue;
            const bool missing = !wxFileExists(W(e.path));
            if (missing != e.missing) { e.missing = missing; changed = true; if (!missing) scan(int(i)); }
        }
    }
    if (changed) notify();
    if (m_saveWanted && m_scanRunning == 0 && m_scanQueue.empty()) { m_saveWanted = false; save(); }
}

// ---------------------------------------------------------------- settings store

void SongLibrary::load()
{
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return;
    m_songs.clear();
    m_recent.clear();
    const long n = c->ReadLong("/library/count", 0);
    for (long i = 0; i < n && i < 500; ++i) {
        const wxString g = wxString::Format("/library/song%ld/", i);
        const std::string path = c->Read(g + "path", "").utf8_string();
        if (path.empty() || indexOfPath(path) >= 0) continue;
        SongEntry e;
        e.key = e.path = path;
        e.title = TitleOf(path);
        c->Read(g + "seconds", &e.seconds, -1.0);
        e.missing = !wxFileExists(W(path));
        // Round 13: the markers as they were when the app closed, trusted while the file's size and time are unchanged
        // (the row is complete at once; other files are read again in the background).
        wxString size, time;
        if (!e.missing && c->Read(g + "size", &size) && c->Read(g + "time", &time)) {
            long long s0 = -1, t0 = -1, s1 = -1, t1 = -1;
            size.ToLongLong(&s0);
            time.ToLongLong(&t0);
            FileStamp(path, s1, t1);
            if (s0 >= 0 && s0 == s1 && t0 == t1) {
                e.fileSize = s1;
                e.fileTime = t1;
                e.sections = int(c->ReadLong(g + "sections", 0));
                e.savedLoop = c->ReadBool(g + "loop", false);
                e.stems = c->ReadBool(g + "stems", false);
                e.fileHash = c->Read(g + "hash", "").utf8_string();
                e.scanned = true;
            }
        }
        m_songs.push_back(std::move(e));
    }
    m_savedCurrent = c->Read("/library/current", "").utf8_string();
    const long r = c->ReadLong("/recent/count", 0);
    for (long i = 0; i < r && i < kMaxRecent; ++i) {
        const std::string path = c->Read(wxString::Format("/recent/file%ld", i), "").utf8_string();
        if (!path.empty()) m_recent.push_back(path);
    }
    int kept = 0;
    for (const auto& e : m_songs) kept += e.scanned ? 1 : 0;
    if (!m_songs.empty() || !m_recent.empty())
        Log("library: %zu song(s), %zu recent file(s) from the settings (%d with their markers kept)", m_songs.size(), m_recent.size(), kept);
    for (size_t i = 0; i < m_songs.size(); ++i) if (!m_songs[i].missing && !m_songs[i].scanned) scan(int(i));
}

void SongLibrary::save() const
{
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return;
    c->DeleteGroup("/library");
    c->DeleteGroup("/recent");
    long n = 0;
    for (const auto& e : m_songs) {
        if (e.path.empty()) continue;   // untitled songs live for this session only
        const wxString g = wxString::Format("/library/song%ld/", n++);
        c->Write(g + "path", W(e.path));
        c->Write(g + "seconds", e.seconds);
        if (e.scanned && e.fileSize >= 0) {   // round 13: the markers, with the file stamp they belong to
            c->Write(g + "size", wxString::Format("%lld", e.fileSize));
            c->Write(g + "time", wxString::Format("%lld", e.fileTime));
            c->Write(g + "sections", long(e.sections));
            c->Write(g + "loop", e.savedLoop);
            c->Write(g + "stems", e.stems);
            if (!e.fileHash.empty()) c->Write(g + "hash", W(e.fileHash));   // (its stems are looked up without reading it)
        }
    }
    c->Write("/library/count", n);
    // round 13: the song on screen, reopened at the next start
    if (m_current >= 0 && m_current < int(m_songs.size()) && !m_songs[size_t(m_current)].path.empty())
        c->Write("/library/current", W(m_songs[size_t(m_current)].path));
    else if (!m_savedCurrent.empty() && indexOfPath(m_savedCurrent) >= 0)
        c->Write("/library/current", W(m_savedCurrent));
    for (size_t i = 0; i < m_recent.size(); ++i) c->Write(wxString::Format("/recent/file%zu", i), W(m_recent[i]));
    c->Write("/recent/count", long(m_recent.size()));
    c->Flush();
}

} // namespace rm
