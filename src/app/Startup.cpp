// See Startup.h.
#include "app/Startup.h"
#include "app/AppContext.h"
#include "app/Env.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/Overlay.h"
#include "app/PracticePanel.h"
#include "app/Screenshot.h"
#include "library/LibraryPanel.h"
#include "library/SongLibrary.h"
#include "loop/LoopControls.h"
#include "stems/StemsPanel.h"
#include "ui/Shell.h"
#include "waveform/WaveformPanel.h"
#include "waveform/WaveformPeaks.h"

#include <wx/app.h>
#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/msgdlg.h>
#include <wx/time.h>
#include <wx/timer.h>
#include <wx/weakref.h>

#ifdef __WXMSW__
#include <windows.h>
#include <dwmapi.h>
#endif

#include <algorithm>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <typeinfo>

namespace rm {

// ---------------------------------------------------------------- log capture

namespace {

std::mutex g_logMutex;
std::vector<wxString> g_logMessages;

class CaptureLog : public wxLog {
protected:
    void DoLogRecord(wxLogLevel level, const wxString& msg, const wxLogRecordInfo&) override
    {
        Log("wx %s: %s", level <= wxLOG_Error ? "error" : level == wxLOG_Warning ? "warning" : "message", msg.utf8_str().data());
        if (level <= wxLOG_Warning) {
            std::lock_guard<std::mutex> lk(g_logMutex);
            g_logMessages.push_back(msg);
        }
    }
};

wxLog* g_prevLog = nullptr;
bool g_capturing = false;

} // namespace

void CaptureStartupLog(bool on)
{
    if (on == g_capturing) return;
    g_capturing = on;
    if (on) g_prevLog = wxLog::SetActiveTarget(new CaptureLog);
    else delete wxLog::SetActiveTarget(g_prevLog);
}

std::vector<wxString> StartupLogMessages()
{
    std::lock_guard<std::mutex> lk(g_logMutex);
    return g_logMessages;
}

// ---------------------------------------------------------------- the sequence

namespace {

bool g_running = false;

std::string Esc(const wxString& s)
{
    std::string o;
    for (unsigned char c : std::string(s.utf8_str().data())) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return "\"" + o + "\"";
}

std::string RectJson(const wxRect& r)
{
    char b[96];
    std::snprintf(b, sizeof b, "{\"x\":%d,\"y\":%d,\"w\":%d,\"h\":%d}", r.x, r.y, r.width, r.height);
    return b;
}

std::string Num(double v)
{
    if (v < -0.5) return "null";
    char b[32];
    std::snprintf(b, sizeof b, "%.1f", v);
    return b;
}

struct WinRect {
    wxWindow* w;
    wxRect r;
    long long v1 = 0, v2 = 0;   // what scrolls inside it: the song list's scroll, the waveform's view
    bool operator==(const WinRect& o) const { return w == o.w && r == o.r && v1 == o.v1 && v2 == o.v2; }
};

// Every shown window of the frame with its rect in screen pixels and what it shows scrolled: the layout. Equal =
// nothing moved, resized, appeared, disappeared or scrolled.
void Collect(wxWindow* w, std::vector<WinRect>& out)
{
    for (wxWindow* c : w->GetChildren()) {
        if (!c->IsShown() || c->IsTopLevel()) continue;
        WinRect wr{c, c->GetScreenRect()};
        if (auto* lp = dynamic_cast<LibraryPanel*>(c)) wr.v1 = lp->scrollPos();
        else if (auto* wp = dynamic_cast<WaveformPanel*>(c)) { wr.v1 = wp->viewStart(); wr.v2 = wp->viewEnd(); }
        out.push_back(wr);
        Collect(c, out);
    }
}

std::vector<WinRect> Layout(wxWindow* frame)
{
    std::vector<WinRect> v;
    if (frame) Collect(frame, v);
    return v;
}

wxString NameOf(wxWindow* w)
{
    wxString n = typeid(*w).name();
    if (!w->GetName().empty()) n += "/" + w->GetName();
    if (!w->GetLabel().empty()) n += " '" + w->GetLabel().Left(24) + "'";
    if (w->GetParent()) n += " in " + wxString(w->GetParent()->GetClassInfo()->GetClassName()) + (w->GetParent()->GetLabel().empty() ? wxString() : " '" + w->GetParent()->GetLabel().Left(16) + "'");
    return n;
}

wxString Ellipsis() { return wxString::FromUTF8("\xE2\x80\xA6"); }

void SetCloaked(wxWindow* w, bool on)
{
#ifdef __WXMSW__
    const BOOL v = on ? TRUE : FALSE;
    // no compositor animation when it appears (a zoom / fade-in would show the window in frames that are not final)
    const BOOL noAnim = TRUE;
    DwmSetWindowAttribute(static_cast<HWND>(w->GetHWND()), DWMWA_TRANSITIONS_FORCEDISABLED, &noAnim, sizeof noAnim);
    DwmSetWindowAttribute(static_cast<HWND>(w->GetHWND()), DWMWA_CLOAK, &v, sizeof v);
#else
    (void)w;
    (void)on;
#endif
}

void Compose()
{
#ifdef __WXMSW__
    GdiFlush();
    DwmFlush();
#endif
}

class Sequence : public wxEvtHandler {
public:
    Sequence(MainFrame* f, StartupOptions o) : m_frame(f), m_o(std::move(o)), m_tick(this), m_watch(this), m_live(this)
    {
        Bind(wxEVT_TIMER, [this](wxTimerEvent& e) {
            if (e.GetTimer().GetId() == m_tick.GetId()) onTick();
            else if (e.GetTimer().GetId() == m_watch.GetId()) onWatch();
            else onLive();
        });
    }

    void start()
    {
        g_running = true;
        m_frame->Bind(wxEVT_DESTROY, [this](wxWindowDestroyEvent& e) {
            e.Skip();
            if (e.GetEventObject() == m_frame.get()) { m_tick.Stop(); m_watch.Stop(); m_live.Stop(); }
        });
        step("frame built");
        SongLibrary* lib = m_frame->library();
        const int n = lib ? int(lib->songs().size()) : 0;
        overlay::SplashStatus(n == 0 ? wxString("Starting") + Ellipsis()
                                     : wxString::Format("Loading %d song%s", n, n == 1 ? "" : "s") + Ellipsis(), 0.15);
        if (lib) { m_wasQuiet = m_o.scripted; lib->setQuiet(true); }   // no dialog before the window is up
        // Every row kept from the last session is checked again now, while the window is built (its loop file and its
        // stems in the cache, with the file's hash kept with the row: a few ms a row), so a row never changes after
        // the window is shown because the cache changed while the app was closed.
        if (lib) lib->verifyAll();
        // The window shown cloaked (laid out and painted as on screen, never composed) at its final size, centered on
        // the display, while it is still empty and cheap to lay out (no paint runs before the song is in: the event
        // loop does not run in between); then the song, laid out and painted once; then the command line's flags and
        // the wait for a final layout.
        if (m_o.clientSize.x > 0) m_frame->SetClientSize(m_o.clientSize);
        SetCloaked(m_frame, true);
        m_cloaked = true;
        m_frame->Show();
        if (m_o.frameSize.x > 0) SetVisibleFrameSize(m_frame, m_o.frameSize.x, m_o.frameSize.y);
        const wxRect wa = overlay::MainDisplayWorkArea();
        wxRect r = m_frame->GetRect();
        m_frame->Move(wa.x + std::max(0, (wa.width - r.width) / 2), wa.y + std::max(0, (wa.height - r.height) / 2));
        step("shown cloaked");
        openSong();
        if (!m_frame) return finishNow();
        m_frame->CallAfter([this] { applyFlags(); });
    }

private:
    void step(const char* name)
    {
        m_steps.emplace_back(name, overlay::MsSinceLaunch());
        Log("startup: %s at %.0f ms", name, m_steps.back().second);
    }

    void notice(const wxString& title, const wxString& detail)
    {
        if (m_noticeTitle.empty()) { m_noticeTitle = title; m_noticeDetail = detail; }
        Log("startup: message: %s %s", title.utf8_str().data(), detail.utf8_str().data());
    }

    void openSong()
    {
        if (!m_frame) return finishNow();
        SongLibrary* lib = m_frame->library();
        bool missing = false;
        std::string song;
        if (!m_o.file.empty()) {
            wxFileName fn(m_o.file);
            fn.MakeAbsolute();
            song = fn.GetFullPath().utf8_string();
            missing = !wxFileExists(fn.GetFullPath());
        } else if (lib) {
            song = lib->startupSong(&missing);
        }
        m_song = song;
        const wxString title = wxFileName(wxString::FromUTF8(song)).GetName();
        if (!song.empty() && missing) {
            notice(wxString::FromUTF8("Couldn\xE2\x80\x99t find \xE2\x80\x9C") + title + wxString::FromUTF8("\xE2\x80\x9D, the song you had open"),
                   wxString::FromUTF8("It may have been moved, renamed or deleted: ") + wxString::FromUTF8(song));
        } else if (!song.empty()) {
            overlay::SplashStatus("Opening " + title + Ellipsis(), 0.3);
            m_decodeStart = overlay::MsSinceLaunch();
            // decoded on a worker thread since before the window was built (StartPreDecode): wait for it, hand it over
            bool preFailed = false;
            std::string preError;
            if (m_o.pre && wxFileName(wxString::FromUTF8(m_o.pre->path)).SameAs(wxFileName(wxString::FromUTF8(song)))) {
                const DecodeResult& r = m_o.pre->result.get();
                m_decodeStart = m_o.pre->startMs;
                m_decodeEnd = m_o.pre->endMs;
                step("song decoded (worker)");
                if (r.audio && lib) lib->adoptDecoded(song, r.audio, m_o.pre->analysis);
                // it does not decode: said at once (loading it would decode it again, as long once more)
                if (!r.audio) { preFailed = true; preError = r.error.empty() ? std::string("could not decode the file") : r.error; }
            } else {
                step("decode start");
            }
            const bool ok = !preFailed && m_frame->loadFile(wxString::FromUTF8(song));
            if (!m_frame) return finishNow();
            if (m_decodeEnd < 0) m_decodeEnd = overlay::MsSinceLaunch();
            m_loaded = overlay::MsSinceLaunch();
            step(ok ? "song open" : "song failed");
            m_songOk = ok;
            if (!ok)
                notice(wxString::FromUTF8("Couldn\xE2\x80\x99t open \xE2\x80\x9C") + title + wxString::FromUTF8("\xE2\x80\x9D"),
                       wxString::FromUTF8(preFailed ? preError : lib ? lib->lastError() : std::string()) + "  " + wxString::FromUTF8(song));
        }
        for (const wxString& m : m_o.notices) {
            notice("Some settings could not be read", "RiffRider started with its defaults for them: " + m);
            break;
        }
        // the "no song" view says why
        if (!m_noticeTitle.empty() && !AppContext::Get().track())
            m_frame->practice()->emptyState()->setNotice(m_noticeTitle, m_noticeDetail);
    }

    void applyFlags()
    {
        if (!m_frame) return finishNow();
        if (m_o.afterSong) {
            if (!m_o.afterSong()) return finishNow();
            if (!m_frame) return finishNow();
            step("command-line flags applied");
        }
        const double now = overlay::MsSinceLaunch();
        // The limit: the window is on screen at the latest 1.5 s after the song's decode, counted either way (after the
        // decode ended, and from the launch minus the decode's duration), with a margin for the process start and the
        // last paint; without a song 1.5 s after the window was built. What is not done then fills in place.
        // dev: RIFFRIDER_STARTUP_BUDGET_MS changes it (to see deferred work fill in place).
        long budget = 1300;
        if (const wxString b = AppEnv("STARTUP_BUDGET_MS"); !b.empty()) b.ToLong(&budget);
        if (m_decodeEnd > 0) m_hardDeadline = std::min(m_decodeEnd + budget + 50, (m_decodeEnd - std::max(0.0, m_decodeStart)) + budget);
        else m_hardDeadline = (m_steps.empty() ? now : m_steps.front().second) + budget + 100;
        m_deadline = m_hardDeadline - 250;   // from here on what is not done but changes nothing's place is deferred
        Log("startup: deadline %.0f ms, at the latest %.0f ms (decode %.0f..%.0f ms)", m_deadline, m_hardDeadline, m_decodeStart, m_decodeEnd);
        m_tick.Start(15);
    }

    // What the window is still waiting for (empty = final); `must` = would change the layout.
    std::vector<std::string> pending(bool& must) const
    {
        std::vector<std::string> p;
        must = false;
        SongLibrary* lib = m_frame->library();
        const bool track = bool(AppContext::Get().track());
        if (lib && (!lib->allScanned() || lib->scansRunning())) p.push_back("songList");
        if (track) {
            const auto ph = m_frame->stems()->phase();
            if (ph == StemsPanel::Phase::Hashing || ph == StemsPanel::Phase::NoTrack) { p.push_back("stemsLookup"); must = true; }
            // stems found in the cache and loading: the guitar focus toggle already has its place and the Stems tab's badge
            // (the stem count) a reserved one, so they fill in place (waited for until the deadline, not longer)
            else if (ph == StemsPanel::Phase::Loading) p.push_back("stemsLoading");
            if (!m_frame->practice()->loopControls()->analysisReady()) p.push_back("beatAnalysis");
        }
        return p;
    }

    void onTick()
    {
        if (!m_frame) return finishNow();
        const double now = overlay::MsSinceLaunch();
        bool must = false;
        const auto p = pending(must);
        // what the frame's 30 Hz refresh would put on screen next (the tempo in the top bar and the speed caption once
        // the beat analysis is done, the guitar focus strip once the stems are in): now, before the layout is weighed
        const bool analysisNow = m_frame->practice()->loopControls()->analysisReady();
        if (analysisNow != m_analysisSeen) { m_analysisSeen = analysisNow; m_frame->refreshSongInfo(); }
        m_frame->refreshNow();
        if (SongLibrary* l = m_frame->library()) l->syncCurrent();
        const auto lay = Layout(m_frame);
        if (lay != m_lastLayout) m_stableSince = now;
        m_lastLayout = lay;
        for (const auto& s : p)
            if (std::find(m_waited.begin(), m_waited.end(), s) == m_waited.end()) m_waited.push_back(s);
        {
            std::string all;
            for (const auto& s : p) all += s + " ";
            if (all != m_lastPending) {
                Log("startup: waiting for: %s(%.0f ms)", all.empty() ? "nothing " : all.c_str(), now);
                m_lastPending = all;
            }
        }
        // splash line
        SongLibrary* lib = m_frame->library();
        const wxString title = wxFileName(wxString::FromUTF8(m_song)).GetName();
        double prog = 0.5;
        wxString line;
        if (std::find(p.begin(), p.end(), "songList") != p.end() && lib) {
            line = wxString::Format("Reading the song list (%d of %zu)", lib->scannedCount(), lib->songs().size()) + Ellipsis();
            prog = 0.5 + 0.2 * lib->scannedCount() / std::max<size_t>(1, lib->songs().size());
        } else if (std::find(p.begin(), p.end(), "stemsLoading") != p.end() || std::find(p.begin(), p.end(), "stemsLookup") != p.end()) {
            line = "Loading the stems of " + title + Ellipsis();
            prog = 0.75;
        } else if (std::find(p.begin(), p.end(), "beatAnalysis") != p.end()) {
            line = "Finding the beat of " + title + Ellipsis();
            prog = 0.85;
        } else {
            line = "Almost ready" + Ellipsis();
            prog = 0.97;
        }
        overlay::SplashStatus(line, prog);
        const bool stable = now - m_stableSince >= 80;   // no window moved for 80 ms (more than two 30 Hz refreshes)
        if (p.empty() && stable) return present(p, false);
        // the beat analysis is waited for up to the limit (its bars, tempo and the speed caption fill in place, but every
        // fill-in after the window is shown is one more change on screen); the song list's rows and stems still loading
        // only up to the earlier deadline
        const bool onlyLate = std::all_of(p.begin(), p.end(), [](const std::string& s) { return s == "songList" || s == "stemsLoading"; });
        if (now >= m_deadline && !must && onlyLate && stable) return present(p, true);
        if (now >= m_hardDeadline - 20) return present(p, true);   // never later than this (what is left fills in place)
    }

    // Row i's meta line (length and markers) on screen, if it is in view (empty otherwise).
    wxRect markerScreenRect(int i) const
    {
        LibraryPanel* lp = m_frame->songList();
        if (!lp || !lp->IsShownOnScreen() || i < 0) return {};
        wxRect r = lp->markerRectOf(i);
        if (r.IsEmpty() || r.y < lp->listTop() || r.GetBottom() >= lp->listBottom()) return {};
        r.SetPosition(lp->ClientToScreen(r.GetPosition()));
        return r;
    }

    // The in-place areas of what was deferred: only the small places that fill in (never a whole panel).
    std::vector<std::pair<std::string, wxRect>> indicatorsFor(const std::vector<std::string>& p) const
    {
        std::vector<std::pair<std::string, wxRect>> v;
        auto has = [&](const char* s) { return std::find(p.begin(), p.end(), s) != p.end(); };
        auto add = [&](const char* name, wxWindow* w) { if (w && w->IsShownOnScreen()) v.push_back({name, w->GetScreenRect()}); };
        PracticePanel* pp = m_frame->practice();
        SongLibrary* lib = m_frame->library();
        if (has("beatAnalysis")) {
            add("songBadge", m_frame->topBar()->songBadge());          // "detecting tempo..." -> the tempo and meter
            add("loopLane", pp->loopControls()->lane());               // the bar numbers
            add("loopButton", m_frame->transport()->control("loop"));  // enabled once bars are known
            add("speedTempo", m_frame->transport()->control("speed")); // the speed caption's tempo
            if (lib) if (wxRect r = markerScreenRect(lib->current()); !r.IsEmpty()) v.push_back({"currentRowMarkers", r});
        }
        if (has("songList") && lib) {
            for (size_t i = 0; i < lib->songs().size(); ++i) {
                const auto& e = lib->songs()[i];
                if (e.missing || e.path.empty() || (e.scanned && !lib->scanPending(int(i)))) continue;
                if (wxRect r = markerScreenRect(int(i)); !r.IsEmpty()) v.push_back({"rowMarkers", r});   // the faint "..." / its markers
            }
        }
        if (has("stemsLoading")) {
            add("guitarFocusToggle", pp->focusStrip());                // enabled once the stems are in
            add("stemsTabBadge", m_frame->topBar()->tabSwitcher());    // the stem count (its place reserved)
        }
        return v;
    }
    void present(const std::vector<std::string>& p, bool deadline)
    {
        m_tick.Stop();
        m_deferred = p;
        m_deadlineHit = deadline;
        m_indicators = indicatorsFor(p);
        m_frame->Layout();
        overlay::PaintNow(m_frame);
        Compose();
        SetCloaked(m_frame, false);
        m_cloaked = false;
        Compose();   // composed on screen ...
        m_shown = overlay::MsSinceLaunch();
        step("main window on screen");
        overlay::BoostThread(false);   // the main thread at normal priority again (App::OnInit raised it for the start)
        overlay::CloseSplash();   // ... before the splash goes
        m_splashClosed = overlay::MsSinceLaunch();
        m_shownLayout = Layout(m_frame);
        if (SongLibrary* lib = m_frame->library(); lib && m_frame->songList()) {
            const int cur = lib->current();
            char b[160];
            std::snprintf(b, sizeof b, "{\"scroll\":%d,\"current\":%d,\"currentInView\":%s}", m_frame->songList()->scrollPos(), cur + 1,
                          cur >= 0 && !markerScreenRect(cur).IsEmpty() ? "true" : "false");
            m_listViewAtShow = b;
        }
        if (SongLibrary* lib = m_frame->library()) m_switchesAtShow = lib->stats().count;
        m_frame->Raise();
        if (SongLibrary* lib = m_frame->library()) lib->setQuiet(m_wasQuiet);
        CaptureStartupLog(false);
        Log("startup: main window shown at %.0f ms (decode %.0f ms, %s), splash %.0f ms; deferred: %s", m_shown,
            m_decodeEnd > 0 ? m_decodeEnd - m_decodeStart : 0.0, deadline ? "deadline" : "everything ready",
            overlay::SplashShownMs(), p.empty() ? "nothing" : [&] { std::string s; for (auto& x : p) s += x + " "; return s; }().c_str());
        g_running = false;
        if (m_o.onShown) m_o.onShown();
        // A settings problem while a song is shown: interactive starts also say it in a message box.
        if (!m_noticeTitle.empty() && AppContext::Get().track() && !m_o.scripted) {
            wxWeakRef<MainFrame> f(m_frame);
            const wxString t = m_noticeTitle, d = m_noticeDetail;
            m_frame->CallAfter([f, t, d] { if (f) wxMessageBox(t + "\n\n" + d, "RiffRider", wxOK | wxICON_WARNING, f.get()); });
        }
        m_watchStart = m_shown;
        m_watch.Start(40);
        m_live.Start(250);
        writeReport();
        // (every row's markers were read again while the window was built: start())
    }

    void onWatch()
    {
        if (!m_frame) return finishNow();
        const double now = overlay::MsSinceLaunch();
        const auto lay = Layout(m_frame);
        if (lay != m_shownLayout && !overlay::Covered() && m_frame->library() && m_frame->library()->stats().count == m_switchesAtShow) {
            // what moved, resized, appeared or disappeared since the window was shown (expected: nothing; a change wholly
            // inside a documented in-place area of something deferred is "in place")
            std::string what;
            int n = 0;
            bool outside = false;
            auto inPlace = [&](const wxRect& r) {
                return std::any_of(m_indicators.begin(), m_indicators.end(), [&](const auto& ind) { return r.IsEmpty() || ind.second.Contains(r); });
            };
            for (const auto& a : lay) {
                auto it = std::find_if(m_shownLayout.begin(), m_shownLayout.end(), [&](const WinRect& b) { return b.w == a.w; });
                if (it == m_shownLayout.end() || it->r != a.r) {
                    const wxRect before = it == m_shownLayout.end() ? wxRect() : it->r;
                    if (!inPlace(before) || !inPlace(a.r)) outside = true;
                    if (n++ < 6) what += std::string(NameOf(a.w).utf8_str().data()) + " " + RectJson(before) + "->" + RectJson(a.r) + "; ";
                } else if (it->v1 != a.v1 || it->v2 != a.v2) {   // scrolled (the song list) or zoomed / panned (the waveform)
                    outside = true;
                    if (n++ < 6) what += std::string(NameOf(a.w).utf8_str().data()) + " scrolled " + std::to_string(it->v1) + "," +
                                        std::to_string(it->v2) + "->" + std::to_string(a.v1) + "," + std::to_string(a.v2) + "; ";
                }
            }
            for (const auto& b : m_shownLayout)
                if (std::find_if(lay.begin(), lay.end(), [&](const WinRect& a) { return a.w == b.w; }) == lay.end()) {
                    if (!inPlace(b.r)) outside = true;
                    if (n++ < 8) what += std::string(NameOf(b.w).utf8_str().data()) + " hidden; ";
                }
            if (outside) {
                m_changes.push_back({now - m_shown, what});
                Log("startup: LAYOUT CHANGED %.0f ms after the window was shown: %s", now - m_shown, what.c_str());
            } else {
                ++m_inPlaceChanges;
                Log("startup: filled in place %.0f ms after the window was shown: %s", now - m_shown, what.c_str());
            }
            m_shownLayout = lay;
        }
        bool must = false;
        if (m_settled < 0 && pending(must).empty()) {
            m_settled = now;
            Log("startup: everything filled in at %.0f ms", now);
        }
#ifdef __WXMSW__
        if (!m_transitionsBack && now - m_shown > 500) {   // minimize / restore animate as usual again
            m_transitionsBack = true;
            const BOOL anim = FALSE;
            DwmSetWindowAttribute(static_cast<HWND>(m_frame->GetHWND()), DWMWA_TRANSITIONS_FORCEDISABLED, &anim, sizeof anim);
        }
#endif
        if (m_verifyAt > 0 && now >= m_verifyAt) {
            m_verifyAt = -1;
            if (SongLibrary* lib = m_frame->library()) lib->verifyAll();
        }
        if (now - m_watchStart > 6000 && m_settled >= 0) m_watch.Stop();
    }

    void onLive()
    {
        if (!m_frame) return finishNow();
        writeReport();
    }

    void writeReport()
    {
        if (m_o.reportPath.empty() || !m_frame) return;
        std::string j = "{\n";
        auto kv = [&](const char* k, const std::string& v, bool comma = true) { j += std::string("  \"") + k + "\": " + v + (comma ? ",\n" : "\n"); };
        kv("wallMs", std::to_string(wxGetUTCTimeMillis().GetValue()));
        kv("nowMs", Num(overlay::MsSinceLaunch()));
        kv("splash", std::string("{\"enabled\":") + (m_o.splash ? "true" : "false") + ",\"shownMs\":" + Num(overlay::SplashShownMs()) +
                         ",\"closedMs\":" + Num(m_splashClosed) + ",\"rect\":" + RectJson(overlay::SplashScreenRect()) + "}");
        kv("frameBuiltMs", Num(m_steps.empty() ? -1 : m_steps.front().second));
        kv("mainShownMs", Num(m_shown));
        kv("settledMs", Num(m_settled));
        kv("song", m_song.empty() ? "null" : Esc(wxString::FromUTF8(m_song)));
        kv("songOpened", m_songOk ? "true" : "false");
        kv("decodeStartMs", Num(m_decodeStart));
        kv("decodeEndMs", Num(m_decodeEnd));
        kv("decodeMs", m_decodeEnd > 0 ? Num(m_decodeEnd - m_decodeStart) : "null");
        kv("songOpenMs", Num(m_loaded));
        kv("preDecoded", m_o.pre ? "true" : "false");
        kv("deadlineMs", Num(m_deadline));
        kv("hardDeadlineMs", Num(m_hardDeadline));
        kv("deadlineHit", m_deadlineHit ? "true" : "false");
        auto list = [](const std::vector<std::string>& v) {
            std::string s = "[";
            for (size_t i = 0; i < v.size(); ++i) s += (i ? "," : "") + Esc(v[i]);
            return s + "]";
        };
        kv("waitedFor", list(m_waited));
        kv("deferred", list(m_deferred));
        kv("message", m_noticeTitle.empty() ? "null" : "{\"title\":" + Esc(m_noticeTitle) + ",\"detail\":" + Esc(m_noticeDetail) + "}");
        {
            std::string s = "[";
            for (size_t i = 0; i < m_indicators.size(); ++i)
                s += (i ? "," : "") + RectJson(m_indicators[i].second).insert(1, "\"name\":" + Esc(m_indicators[i].first) + ",");
            kv("indicators", s + "]");
        }
        kv("layoutChangesAfterShow", std::to_string(m_changes.size()));
        kv("inPlaceChangesAfterShow", std::to_string(m_inPlaceChanges));
        {
            std::string s = "[";
            for (size_t i = 0; i < m_changes.size(); ++i) s += (i ? "," : "") + std::string("{\"ms\":") + Num(m_changes[i].first) + ",\"what\":" + Esc(m_changes[i].second) + "}";
            kv("changes", s + "]");
        }
        {
            std::string s = "[";
            for (size_t i = 0; i < m_steps.size(); ++i) s += (i ? "," : "") + std::string("{\"name\":") + Esc(m_steps[i].first) + ",\"ms\":" + Num(m_steps[i].second) + "}";
            kv("steps", s + "]");
        }
        kv("window", RectJson(m_frame->GetScreenRect()));
        kv("client", RectJson(wxRect(m_frame->ClientToScreen(wxPoint(0, 0)), m_frame->GetClientSize())));
        if (SongLibrary* lib = m_frame->library()) {
            LibraryPanel* lp = m_frame->songList();
            std::string s = "[";
            for (size_t i = 0; i < lib->songs().size(); ++i) {
                const auto& e = lib->songs()[i];
                wxRect r = lp && lp->IsShownOnScreen() ? lp->rowRectOf(int(i)) : wxRect();
                const bool visible = lp && r.height > 0 && r.y >= lp->listTop() && r.GetBottom() < lp->GetClientSize().y - lp->FromDIP(28);
                if (visible) r.SetPosition(lp->ClientToScreen(r.GetPosition()));
                s += (i ? "," : "") + std::string("{\"i\":") + std::to_string(i + 1) + ",\"title\":" + Esc(e.title) +
                     ",\"seconds\":" + Num(e.seconds) + ",\"missing\":" + (e.missing ? "true" : "false") +
                     ",\"scanned\":" + (e.scanned ? "true" : "false") + ",\"inMemory\":" + (lib->inMemory(int(i)) ? "true" : "false") +
                     ",\"current\":" + (int(i) == lib->current() ? "true" : "false") + ",\"rect\":" + (visible ? RectJson(r) : "null") + "}";
            }
            kv("rows", s + "]");
            if (lp) {   // the list's scroll and whether the current song's row is in view (expected: always, from the first frame)
                const int cur = lib->current();
                char b[200];
                std::snprintf(b, sizeof b, "{\"scroll\":%d,\"current\":%d,\"currentInView\":%s,\"shown\":%s}", lp->scrollPos(), cur + 1,
                              cur >= 0 && !markerScreenRect(cur).IsEmpty() ? "true" : "false", lp->IsShownOnScreen() ? "true" : "false");
                kv("songListView", b);
                kv("songListViewAtShow", m_listViewAtShow.empty() ? "null" : m_listViewAtShow);
            }
            const auto& st = lib->stats();
            char b[256];
            std::snprintf(b, sizeof b, "{\"count\":%d,\"fromMemory\":%d,\"lastMs\":%.1f,\"lastFromMemory\":%s,\"maxMemoryMs\":%.1f,\"maxDecodeMs\":%.1f}",
                          st.count, st.fromMemory, st.lastMs, st.lastFromMemory ? "true" : "false", st.maxMemoryMs, st.maxDecodeMs);
            kv("switch", b);
        }
        {
            const auto cs = overlay::Stats();
            char b[256];
            std::snprintf(b, sizeof b, "{\"covers\":%d,\"cards\":%d,\"lastUpMs\":%.1f,\"maxUpMs\":%.1f,\"lastCaptureMs\":%.1f,\"up\":%s}",
                          cs.covers, cs.cards, cs.lastUpMs, cs.maxUpMs, cs.lastCaptureMs, overlay::Covered() ? "true" : "false");
            kv("curtain", b);
        }
        {   // the in-place areas of the window now (what a song's background work fills after a start or a switch)
            std::vector<std::pair<std::string, wxRect>> a;
            PracticePanel* pp = m_frame->practice();
            if (m_frame->songList() && m_frame->songList()->IsShownOnScreen()) a.push_back({"songList", m_frame->songList()->GetScreenRect()});
            if (wxWindow* b = m_frame->topBar()->songBadge()) a.push_back({"songBadge", b->GetScreenRect()});
            if (wxWindow* t = m_frame->topBar()->tabSwitcher()) a.push_back({"stemsTabBadge", t->GetScreenRect()});
            if (pp->loopControls()->lane()->IsShownOnScreen()) a.push_back({"loopLane", pp->loopControls()->lane()->GetScreenRect()});
            if (pp->sideColumnVisible()) a.push_back({"rightColumn", pp->loopControls()->sidePanel()->GetScreenRect()});
            if (wxWindow* l = m_frame->transport()->control("loop")) a.push_back({"loopButton", l->GetScreenRect()});
            if (wxWindow* s = m_frame->transport()->control("speed")) a.push_back({"speed", s->GetScreenRect()});
            if (pp->focusStrip()->IsShownOnScreen()) a.push_back({"guitarFocusStrip", pp->focusStrip()->GetScreenRect()});
            std::string s = "[";
            for (size_t i = 0; i < a.size(); ++i) s += (i ? "," : "") + RectJson(a[i].second).insert(1, "\"name\":" + Esc(a[i].first) + ",");
            kv("areas", s + "]");
        }
        kv("track", AppContext::Get().trackPath().empty() ? "null" : Esc(wxString::FromUTF8(AppContext::Get().trackPath())));
        kv("emptyNotice", Esc(m_frame->practice()->emptyState()->notice()));
        kv("waveform", RectJson(m_frame->practice()->waveform()->GetScreenRect()), false);
        j += "}\n";
        const wxString tmp = m_o.reportPath + ".tmp";
        {
            wxFFile f(tmp, "wb");
            if (!f.IsOpened()) return;
            f.Write(j.data(), j.size());
        }
        wxRenameFile(tmp, m_o.reportPath, true);
    }

    void finishNow()
    {
        m_tick.Stop();
        m_watch.Stop();
        m_live.Stop();
        g_running = false;
        overlay::BoostThread(false);
        overlay::CloseSplash();
        CaptureStartupLog(false);
    }

    wxWeakRef<MainFrame> m_frame;
    StartupOptions m_o;
    wxTimer m_tick, m_watch, m_live;
    bool m_cloaked = false, m_wasQuiet = false, m_songOk = false, m_deadlineHit = false;
    std::string m_song, m_lastPending = "?", m_listViewAtShow;
    wxString m_noticeTitle, m_noticeDetail;
    double m_decodeStart = -1, m_decodeEnd = -1, m_loaded = -1, m_deadline = 0, m_hardDeadline = 0, m_shown = -1, m_splashClosed = -1, m_settled = -1;
    double m_watchStart = 0, m_verifyAt = -1;
    int m_switchesAtShow = 0, m_inPlaceChanges = 0;
    double m_stableSince = 1e18;
    bool m_analysisSeen = false, m_transitionsBack = false;
    std::vector<WinRect> m_lastLayout, m_shownLayout;
    std::vector<std::pair<std::string, double>> m_steps;
    std::vector<std::string> m_waited, m_deferred;
    std::vector<std::pair<std::string, wxRect>> m_indicators;
    std::vector<std::pair<double, std::string>> m_changes;
};

} // namespace

std::shared_ptr<PreDecode> StartPreDecode(const std::string& pathUtf8)
{
    if (pathUtf8.empty() || !wxFileExists(wxString::FromUTF8(pathUtf8))) return nullptr;
    auto pre = std::make_shared<PreDecode>();
    pre->path = pathUtf8;
    pre->startMs = overlay::MsSinceLaunch();
    PreDecode* raw = pre.get();   // the future is part of *pre, which outlives the task (get() is waited for)
    pre->result = std::async(std::launch::async, [raw, pathUtf8] {
        overlay::BoostThread(true);   // on the start's critical path (std::async may run it on a pool thread: reset below)
        DecodeResult r = DecodeAudioFile(pathUtf8);
        raw->endMs = overlay::MsSinceLaunch();
        // the beat analysis starts now, while the window is still being built (it used to start when the song was
        // handed to the window: most of it ran after the window was otherwise ready)
        if (r.audio) raw->analysis = LoopControls::StartAnalysis(r.audio, [] { overlay::BoostThread(true); });
        // ... and its waveform peaks are built here, not on the UI thread when the song is handed to the window
        if (r.audio) WaveformPeaks::Prepare(r.audio);
        raw->peaksMs = overlay::MsSinceLaunch();
        overlay::BoostThread(false);
        return r;
    }).share();
    return pre;
}

void BeginStartup(MainFrame* frame, StartupOptions opts)
{
    auto* s = new Sequence(frame, std::move(opts));   // lives as long as the app (the live report)
    s->start();
}

bool StartupRunning() { return g_running; }

} // namespace rm
