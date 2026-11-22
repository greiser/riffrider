// Command-line hooks of the library piece (round 8: several songs, the song list, Open Recent, the
// right column). Owned by: library piece. See ARCHITECTURE.md for the flag table.
//
//   --song-list open|closed           the song list expanded / collapsed to its rail (this run)
//   --right-column open|closed        the Loop range and Sections column (this run)
//   --focus on|off                    focus mode (this run, not saved)
//   --library-answer remove|keep      the answer scripted runs give to "file missing, remove it?"
//   --library-cache-mb <MB>           memory cap for decoded songs (default 1024)
//   --library-script "<cmd>; ..."     a sequence of song-list actions (see Run below)
//   --library-report <json>           the song list and every song's state as JSON (after the script)
//   --library-show <what>             for screenshots: file-menu | recent-menu | song-menu:N
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Env.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "app/Screenshot.h"
#include "audio/AudioDecoder.h"
#include "edit/Editor.h"
#include "isolate/IsolatePanel.h"
#include "library/LibraryPanel.h"
#include "library/SongLibrary.h"
#include "loop/LoopControls.h"
#include "loop/LoopLane.h"
#include "loop/LoopRangePanel.h"
#include "loop/LoopSidePanel.h"
#include "loop/LoopStore.h"
#include "rt/RtThread.h"
#include "stretch/SpeedControl.h"
#include "ui/EdgeStrip.h"
#include "ui/Shell.h"
#include "waveform/WaveformPanel.h"

#include <wx/app.h>
#include <wx/bookctrl.h>
#include <wx/config.h>
#include <wx/dialog.h>
#include <wx/cmdline.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/timer.h>
#include <wx/tokenzr.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>

#ifdef __WXMSW__
#include <windows.h>
#include <wx/msw/private.h>
#endif

namespace rm {
namespace {

std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s) {
        switch (c) {
        case '"': o += "\\\""; break;
        case '\\': o += "\\\\"; break;
        case '\n': o += "\\n"; break;
        case '\r': break;
        case '\t': o += "\\t"; break;
        default: o += c;
        }
    }
    return o;
}
std::string Q(const std::string& s) { return "\"" + Esc(s) + "\""; }
std::string Q(const wxString& s) { return Q(s.utf8_string()); }
std::string B(bool b) { return b ? "true" : "false"; }
std::string N(double v, int prec = 6)
{
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

// FNV-1a over the float bits of every 7th sample (cheap identity of the audio on screen).
std::string AudioHash(const AudioDataPtr& a)
{
    if (!a) return "";
    uint64_t h = 1469598103934665603ULL;
    const auto& s = a->samples;
    for (size_t i = 0; i < s.size(); i += 7) {
        uint32_t v;
        std::memcpy(&v, &s[i], 4);
        for (int k = 0; k < 4; ++k) { h ^= (v >> (8 * k)) & 0xFF; h *= 1099511628211ULL; }
    }
    char out[24];
    std::snprintf(out, sizeof out, "%016llx", static_cast<unsigned long long>(h));
    return out;
}

std::string IsoJson(const isolate::Params& p, bool shown)
{
    std::ostringstream o;
    o << "{\"on\":" << B(p.on) << ",\"shown\":" << B(shown) << ",\"lowHz\":" << N(p.lowHz, 2) << ",\"highHz\":" << N(p.highHz, 2)
      << ",\"amountDb\":" << N(p.amountDb, 2) << ",\"mute\":" << B(p.mute) << ",\"panOn\":" << B(p.panOn)
      << ",\"panLo\":" << N(p.panLo, 3) << ",\"panHi\":" << N(p.panHi, 3) << "}";
    return o.str();
}

std::string SectionsJson(const std::vector<Section>& secs)
{
    std::ostringstream o;
    o << "[";
    for (size_t i = 0; i < secs.size(); ++i)
        o << (i ? "," : "") << "{\"name\":" << Q(secs[i].name) << ",\"a\":" << secs[i].a << ",\"b\":" << secs[i].b
          << ",\"detected\":" << B(secs[i].detected) << "}";
    o << "]";
    return o.str();
}

// Switches made by the script, timed from outside the switch itself: from the click until the window has
// drawn the new song and the message queue is empty (every follow-up the switch posted has run). This is
// the wait a user sees; switch.memoryMs is only the switch call.
struct Settled { double ms; bool fromMemory; };
std::vector<Settled> g_settled;

// Round 8 focus mode: where a window is, in the frame's client pixels (= a --screenshot without the menu bar),
// and whether it is on screen.
std::string RectJson(MainFrame& f, wxWindow* w)
{
    if (!w) return "null";
    const wxPoint p = f.ScreenToClient(w->GetScreenPosition());
    const wxSize s = w->GetSize();
    std::ostringstream o;
    o << "{\"shown\":" << B(w->IsShownOnScreen()) << ",\"x\":" << p.x << ",\"y\":" << p.y << ",\"w\":" << s.x << ",\"h\":" << s.y << "}";
    return o.str();
}

// Round 8 focus i2: the layout choices as the settings store has them now (what the next start restores).
std::string SavedLayoutJson()
{
    std::ostringstream o;
    auto* c = wxConfigBase::Get();
    if (!c) return "null";
    o << "{\"songList\":" << (c->HasEntry("/layout/songList") ? B(c->ReadBool("/layout/songList", true)) : "null")
      << ",\"songListWidthDip\":" << (c->HasEntry("/layout/songListWidth") ? std::to_string(c->ReadLong("/layout/songListWidth", 0)) : "null")
      << ",\"rightColumn\":" << (c->HasEntry("/layout/rightColumn") ? B(c->ReadBool("/layout/rightColumn", false)) : "null")
      << ",\"focus\":" << (c->HasEntry("/layout/focus") ? B(c->ReadBool("/layout/focus", false)) : "null") << "}";
    return o.str();
}

// Round 8 focus i2: every control on screen inside `root` (the transport bar) that is not wholly inside it, inside
// its own parent and inside the frame's client rect (a control cut off at the window's edge), as "Class 'label'".
void ClippedUnder(MainFrame& f, wxWindow* root, wxWindow* w, std::vector<std::string>& out)
{
    const wxRect client(wxPoint(0, 0), f.GetClientSize());
    for (wxWindow* ch : w->GetChildren()) {
        if (!ch->IsShownOnScreen() || ch->IsTopLevel()) continue;
        const wxRect r(f.ScreenToClient(ch->GetScreenPosition()), ch->GetSize());
        const wxRect pr(f.ScreenToClient(w->GetScreenPosition()), w->GetClientSize());
        const wxRect rr(f.ScreenToClient(root->GetScreenPosition()), root->GetClientSize());
        if (r.width > 0 && r.height > 0 && (!pr.Contains(r) || !rr.Contains(r) || !client.Contains(r))) {
            wxString label = ch->GetLabel();
            if (label.empty()) label = ch->GetToolTipText().BeforeFirst('(').Trim();
            out.push_back(wxString(ch->GetClassInfo()->GetClassName()).utf8_string() + " '" + label.utf8_string() + "' "
                          + std::to_string(r.x) + "," + std::to_string(r.y) + " " + std::to_string(r.width) + "x"
                          + std::to_string(r.height));
        }
        ClippedUnder(f, root, ch, out);
    }
}

// The layout as the player sees it: which pieces are on screen, the waveform against the window's inner (client)
// rect, and the controls a player needs while practicing (focus mode keeps them).
std::string FocusJson(MainFrame& f)
{
    PracticePanel* pp = f.practice();
    WaveformPanel* w = pp->waveform();
    ui::TransportBar* t = f.transport();
    const wxSize client = f.GetClientSize();
    const wxRect wr(f.ScreenToClient(w->GetScreenPosition()), w->GetSize());
    wxRect area = w->waveArea();
    area.Offset(wr.GetPosition());
    bool saved = false;
    if (auto* c = wxConfigBase::Get()) c->Read("/layout/focus", &saved, false);
    const wxRect screen = f.GetScreenRect();
    const wxPoint clientOnScreen = f.ClientToScreen(wxPoint(0, 0));
    std::ostringstream o;
    o << "{\"on\":" << B(f.focusMode()) << ",\"saved\":" << B(saved) << ",\"tab\":" << f.notebook()->GetSelection()
      << ",\"pieces\":{\"songList\":" << B(f.songListShown() && f.songList()->IsShownOnScreen())
      << ",\"songListRail\":" << B(f.songList()->IsShownOnScreen() && f.songList()->collapsed())
      << ",\"rightColumn\":" << B(pp->loopControls()->sidePanel()->IsShownOnScreen())
      << ",\"tools\":" << B(pp->toolsVisible() && pp->editBar() && pp->editBar()->IsShownOnScreen())
      << ",\"viewControls\":" << B(!w->statusHidden()) << ",\"edgeStrip\":" << B(f.edgeStrip()->IsShownOnScreen())
      << ",\"topBar\":" << B(f.topBar()->IsShownOnScreen()) << ",\"transport\":" << B(t->IsShownOnScreen())
      << ",\"loopLane\":" << B(pp->loopControls()->lane()->IsShownOnScreen()) << ",\"isolatePanel\":" << B(pp->isolateShown()) << "}"
      << ",\n \"edge\":{\"songs\":" << B(f.edgeStrip()->checked(MainFrame::Edge_Songs)) << ",\"loop\":"
      << B(f.edgeStrip()->checked(MainFrame::Edge_Loop)) << ",\"tools\":" << B(f.edgeStrip()->checked(MainFrame::Edge_Tools))
      << ",\"view\":" << B(f.edgeStrip()->checked(MainFrame::Edge_View)) << ",\"songsNote\":" << Q(f.edgeStrip()->note(MainFrame::Edge_Songs)) << "}"
      << ",\n \"songTitleShown\":" << Q(f.topBar()->songTitle()) << ",\"windowTitle\":" << Q(f.GetTitle())
      << ",\n \"client\":{\"w\":" << client.x << ",\"h\":" << client.y << "},\"window\":{\"x\":" << screen.x << ",\"y\":" << screen.y
      << ",\"w\":" << screen.width << ",\"h\":" << screen.height << "},\"clientOnScreen\":{\"x\":" << clientOnScreen.x << ",\"y\":"
      << clientOnScreen.y << "}"
      << ",\n \"waveform\":" << RectJson(f, w) << ",\"waveArea\":{\"x\":" << area.x << ",\"y\":" << area.y << ",\"w\":" << area.width
      << ",\"h\":" << area.height << "},\"waveformWidthOfClient\":" << N(client.x > 0 ? double(wr.width) / client.x : 0.0, 4)
      << ",\"waveformHeightOfClient\":" << N(client.y > 0 ? double(wr.height) / client.y : 0.0, 4)
      << ",\n \"rects\":{\"edgeStrip\":" << RectJson(f, f.edgeStrip()) << ",\"songList\":" << RectJson(f, f.songList())
      << ",\"topBar\":" << RectJson(f, f.topBar()) << ",\"songBadge\":" << RectJson(f, f.topBar()->songBadge())
      << ",\"focusToggle\":" << RectJson(f, f.focusToggle()) << ",\"rightColumn\":" << RectJson(f, pp->loopControls()->sidePanel())
      << ",\"toolRow\":" << RectJson(f, pp->editBar()) << ",\"loopLane\":" << RectJson(f, pp->loopControls()->lane())
      << ",\"transport\":" << RectJson(f, t) << ",\"play\":" << RectJson(f, t->control("play")) << ",\"stop\":"
      << RectJson(f, t->control("stop")) << ",\"loop\":" << RectJson(f, t->control("loop")) << ",\"position\":"
      << RectJson(f, t->control("clock")) << ",\"scrubber\":" << RectJson(f, t->control("scrubber")) << ",\"speedPitch\":"
      << RectJson(f, t->control("speed")) << "}";
    {   // Round 8 focus i2: the transport laid out for the width it has (also after the window was resized)
        std::vector<std::string> clipped;
        ClippedUnder(f, t, t, clipped);
        wxWindow* sp = t->control("speed");
        const int tr = f.ScreenToClient(t->GetScreenPosition()).x + t->GetClientSize().x;
        const int sr = sp ? f.ScreenToClient(sp->GetScreenPosition()).x + sp->GetSize().x : 0;
        o << ",\n \"transportFit\":{\"w\":" << t->GetClientSize().x << ",\"contentMinW\":" << t->contentMinWidth()
          << ",\"fits\":" << B(t->contentMinWidth() <= t->GetClientSize().x) << ",\"speedPitchRightMarginPx\":" << (tr - sr)
          << ",\"countInLabel\":" << Q(t->countInLabelShown()) << ",\"countInArrow\":" << B(t->countInArrowShown())
          << ",\"clipped\":[";
        for (size_t i = 0; i < clipped.size(); ++i) o << (i ? "," : "") << Q(clipped[i]);
        o << "]}";
    }
    o << "}";
    return o.str();
}

std::string Report(MainFrame& f)
{
    SongLibrary* lib = f.library();
    PracticePanel* pp = f.practice();
    auto& app = AppContext::Get();
    auto& eng = app.engine();
    const int sr = eng.sampleRate();
    std::ostringstream o;
    const auto& st = lib->stats();
    o << "{\n\"settings\":" << Q(SettingsLocation()) << ",\n\"cache\":" << Q(app.cacheDir())
      << ",\n\"current\":" << (lib->current() + 1) << ",\n\"songList\":{\"shown\":" << B(f.songListShown())
      << ",\"widthDip\":" << f.songList()->expandedWidthDip() << ",\"widthPx\":" << f.songList()->GetSize().x
      << ",\"ellipsized\":" << f.songList()->lastEllipsized() << ",\"cursor\":" << (f.songList()->cursor() + 1)
      << ",\"focused\":" << B(f.songList()->HasFocus()) << "},\n\"rightColumn\":{\"shown\":" << B(pp->sideColumnShown())
      << ",\"panelOnScreen\":" << B(pp->loopControls()->sidePanel()->IsShownOnScreen()) << "},\n\"waveformWidthPx\":"
      << pp->waveform()->GetSize().x << ",\"waveformHeightPx\":" << pp->waveform()->waveArea().height
      << ",\n\"statusStrip\":{\"mode\":"
      << Q(std::string(pp->waveform()->statusStacked() ? "stacked" : pp->waveform()->statusTwoTier() ? "two-tier" : "one-tier"))
      << ",\"levelSlotShown\":" << B(!pp->waveform()->statusSlotRect().IsEmpty()) << ",\"readoutsDropped\":"
      << pp->waveform()->statusReadoutsDropped() << "},\n\"focus\":" << FocusJson(f) << ",\n\"transportState\":{\"playing\":"
      << B(eng.isPlaying()) << ",\"positionSec\":" << N(eng.positionSeconds(), 3) << ",\"loopOn\":" << B(pp->loopControls()->enabled())
      << ",\"speed\":" << N(pp->speedControl()->speed(), 4) << ",\"pitch\":" << N(pp->speedControl()->pitch(), 4)
      << "},\n\"rightColumnVisible\":" << B(pp->sideColumnVisible()) << ",\"songListWidthDip\":" << f.songList()->expandedWidthDip()
      << ",\"songListUserCollapsed\":" << B(f.songList()->userCollapsed()) << ",\"songListLayoutHeld\":"
      << B(f.songList()->layoutHeld()) << ",\"saved\":" << SavedLayoutJson() << ",\n\"memoryMB\":" << N(double(lib->memoryBytes()) / 1048576.0, 1) << ",\"capMB\":"
      << N(double(lib->memoryCapBytes()) / 1048576.0, 0) << ",\n\"switch\":{\"count\":" << st.count << ",\"fromMemory\":"
      << st.fromMemory << ",\"lastMs\":" << N(st.lastMs, 2) << ",\"lastFromMemory\":" << B(st.lastFromMemory)
      << ",\"lastFaded\":" << B(st.lastFaded) << ",\"maxMemoryMs\":" << N(st.maxMemoryMs, 2) << ",\"maxDecodeMs\":"
      << N(st.maxDecodeMs, 2) << ",\"memoryMs\":[";
    for (size_t i = 0; i < st.memoryMs.size(); ++i) o << (i ? "," : "") << N(st.memoryMs[i], 2);
    {
        double mx = 0, sum = 0;
        int n = 0;
        o << "],\"settledMemoryMs\":[";
        for (const Settled& x : g_settled) {
            if (!x.fromMemory) continue;
            o << (n ? "," : "") << N(x.ms, 2);
            mx = std::max(mx, x.ms);
            sum += x.ms;
            ++n;
        }
        o << "],\"maxSettledMemoryMs\":" << N(mx, 2) << ",\"meanSettledMemoryMs\":" << N(n ? sum / n : 0.0, 2);
    }
    o << ",\"analysisPasses\":" << pp->loopControls()->analysisPasses() << ",\"analysisReused\":"
      << pp->loopControls()->analysisReuses() << ",\"analysisTakenOver\":" << pp->loopControls()->analysisTakeovers();
    o << "},\n\"lastMessage\":{\"text\":" << Q(lib->lastMessage().text) << ",\"offeredRemoval\":" << B(lib->lastMessage().offeredRemoval)
      << ",\"answer\":" << Q(lib->lastMessage().answer) << "},\n\"recent\":[";
    for (size_t i = 0; i < lib->recent().size(); ++i) o << (i ? "," : "") << Q(lib->recent()[i]);
    o << "],\n\"songs\":[";
    const auto& songs = lib->songs();
    for (size_t i = 0; i < songs.size(); ++i) {
        const SongEntry& e = songs[i];
        const bool cur = int(i) == lib->current();
        o << (i ? ",\n" : "\n") << "{\"index\":" << (i + 1) << ",\"title\":" << Q(e.title) << ",\"path\":" << Q(e.path)
          << ",\"current\":" << B(cur) << ",\"missing\":" << B(e.missing) << ",\"fileExists\":"
          << B(!e.path.empty() && wxFileExists(wxString::FromUTF8(e.path))) << ",\"seconds\":" << N(e.seconds, 3)
          << ",\"inMemory\":" << B(lib->inMemory(int(i))) << ",\"edited\":" << B(lib->edited(int(i)))
          << ",\"listSections\":" << e.sections << ",\"listLoop\":" << B(e.savedLoop) << ",\"listStems\":" << B(e.stems);
        if (cur) {
            LoopControls* lc = pp->loopControls();
            WaveformPanel* w = pp->waveform();
            Editor* ed = f.editor();
            o << ",\"state\":{\"live\":true,\"frames\":" << eng.length() << ",\"audioHash\":" << Q(AudioHash(app.track()))
              << ",\"playhead\":" << eng.position() << ",\"playheadSec\":" << N(FramesToSeconds(eng.position(), sr), 3)
              << ",\"viewStart\":" << w->viewStart() << ",\"viewEnd\":" << w->viewEnd() << ",\"selA\":"
              << (w->hasSelection() ? w->selectionStart() : 0) << ",\"selB\":" << (w->hasSelection() ? w->selectionEnd() : 0)
              << ",\"speed\":" << N(pp->speedControl()->speed(), 4) << ",\"pitch\":" << N(pp->speedControl()->pitch(), 4)
              << ",\"isolate\":" << IsoJson(pp->isolate()->params(), pp->isolateShown()) << ",\"loop\":{\"a\":" << lc->loopA()
              << ",\"b\":" << lc->loopB() << ",\"on\":" << B(lc->enabled()) << "},\"sections\":" << SectionsJson(lc->sections())
              << ",\"analysisReady\":" << B(lc->analysisReady()) << ",\"history\":{\"count\":" << ed->historyCount()
              << ",\"index\":" << ed->historyIndex() << ",\"modified\":" << B(ed->modified()) << ",\"undo\":" << Q(ed->undoLabel())
              << ",\"names\":[";
            for (int k = 0; k < ed->historyCount(); ++k) o << (k ? "," : "") << Q(ed->state(k).name);
            o << "]}}";
        } else if (e.session.visited) {
            const SongSession& s = e.session;
            o << ",\"state\":{\"live\":false,\"playhead\":" << s.playhead << ",\"playheadSec\":" << N(FramesToSeconds(s.playhead, sr), 3)
              << ",\"viewStart\":" << s.viewStart << ",\"viewEnd\":" << s.viewEnd << ",\"selA\":" << s.selA << ",\"selB\":" << s.selB
              << ",\"speed\":" << N(s.speed, 4) << ",\"pitch\":" << N(s.pitch, 4) << ",\"isolate\":" << IsoJson(s.iso, s.isoShown)
              << ",\"analysisKept\":" << B(s.hasAnalysis);
            if (s.parked) {
                o << ",\"history\":{\"count\":" << Editor::ParkedHistoryCount(*s.parked) << ",\"index\":"
                  << Editor::ParkedHistoryIndex(*s.parked) << ",\"modified\":" << B(Editor::ParkedModified(*s.parked))
                  << ",\"undo\":" << Q(Editor::ParkedUndoLabel(*s.parked)) << "},\"audioHash\":" << Q(AudioHash(Editor::ParkedAudio(*s.parked)));
                if (const auto* m = Editor::ParkedMarkers(*s.parked))
                    o << ",\"loop\":{\"a\":" << m->a << ",\"b\":" << m->b << ",\"on\":" << B(m->on) << "},\"sections\":" << SectionsJson(m->state.sections);
            } else if (!e.path.empty()) {
                SongLoopState ls;
                if (LoadSongLoopState(e.path, ls))
                    o << ",\"loop\":{\"a\":" << ls.loopA << ",\"b\":" << ls.loopB << ",\"on\":" << B(ls.loopOn) << "},\"sections\":" << SectionsJson(ls.sections);
                o << ",\"audioHash\":" << Q(AudioHash(s.audio));
            }
            o << "}";
        }
        o << "}";
    }
    o << "\n]\n}\n";
    return o.str();
}

bool WriteText(const std::string& path, const std::string& text)
{
    std::ofstream f(wxString::FromUTF8(path).fn_str(), std::ios::binary);
    if (!f) return false;
    f << text;
    return bool(f);
}

void Pump(int ms)
{
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    do {
        if (wxTheApp) wxTheApp->Yield(true);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    } while (std::chrono::steady_clock::now() < end);
}

// A switch as the user sees it: the switch, then every event it posted and the repaint of the window.
bool TimedSwitch(MainFrame& f, int index)
{
    const auto t0 = std::chrono::steady_clock::now();
    const int before = f.library()->stats().count;
    const bool ok = f.library()->switchTo(index);
    const auto t1 = std::chrono::steady_clock::now();
    double rounds[4][2] = {};
#ifdef __WXMSW__
    if (getenv("RIFFRIDER_PROFILE_SWITCH")) {   // dev: which events take the time after a switch
        for (int k = 0; k < 200; ++k) {
            const auto a = std::chrono::steady_clock::now();
            if (wxTheApp) wxTheApp->ProcessPendingEvents();
            const double pe = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count();
            if (pe > 5) Log("profile: pending events %.1f ms", pe);
            MSG m;
            if (!PeekMessage(&m, nullptr, 0, 0, PM_REMOVE)) { if (pe < 0.5) break; continue; }
            const auto b = std::chrono::steady_clock::now();
            TranslateMessage(&m);
            DispatchMessage(&m);
            const double dm = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b).count();
            if (dm > 5) {
                wxWindow* w = wxFindWinFromHandle(m.hwnd);
                Log("profile: msg 0x%04x to %s %.1f ms", m.message, w ? (w->GetClassInfo()->GetClassName() + wxString(" ") + w->GetName()).utf8_str().data() : "?", dm);
            }
        }
    }
#endif
    for (int i = 0; i < 4; ++i) {   // CallAfter chains: a few rounds of events + paint
        const auto a = std::chrono::steady_clock::now();
        if (wxTheApp) wxTheApp->Yield(true);
        const auto b = std::chrono::steady_clock::now();
        f.Update();
        rounds[i][0] = std::chrono::duration<double, std::milli>(b - a).count();
        rounds[i][1] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - b).count();
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    Log("library: after the switch call (%.1f ms): events / paint %.1f/%.1f %.1f/%.1f %.1f/%.1f %.1f/%.1f ms",
        std::chrono::duration<double, std::milli>(t1 - t0).count(), rounds[0][0], rounds[0][1], rounds[1][0], rounds[1][1],
        rounds[2][0], rounds[2][1], rounds[3][0], rounds[3][1]);
    if (ok && f.library()->stats().count > before) {
        g_settled.push_back({ms, f.library()->stats().lastFromMemory});
        Log("library: switch settled (drawn, queue empty) after %.1f ms", ms);
    }
    return ok;
}

// Plays the current song through the real device path (render-ahead thread + a device-paced consumer
// thread of 441-frame callbacks, as a sound card would call), switches to song `to` after `before`
// seconds and keeps "listening" for `after` seconds; writes what a listener would have heard.
bool SwitchRender(MainFrame& f, const std::string& wav, double before, double after, int to, std::string& summary)
{
    auto& eng = AppContext::Get().engine();
    SongLibrary* lib = f.library();
    if (!AppContext::Get().track()) { summary = "no song"; return false; }
    if (eng.hasDevice()) { summary = "an audio device is open: run with --no-audio"; return false; }
    const bool hadAhead = eng.renderAheadRunning();
    if (!hadAhead) eng.startRenderAhead();
    constexpr uint32_t kBlock = 441;
    const size_t cap = size_t((before + after + 2.0) * 44100.0) + kBlock;
    std::vector<float> out(cap * kChannels, 0.0f);
    std::atomic<size_t> frames{0};
    std::atomic<bool> stop{false};
    std::thread dev([&] {
        rt::AudioThreadScope prio;
        float buf[kBlock * kChannels];
        auto next = std::chrono::steady_clock::now();
        while (!stop.load()) {
            eng.renderBlock(buf, kBlock);
            const size_t n = frames.load();
            if (n + kBlock <= cap) {
                std::memcpy(out.data() + n * kChannels, buf, sizeof buf);
                frames.store(n + kBlock);
            }
            next += std::chrono::microseconds(10000);
            std::this_thread::sleep_until(next);
        }
    });
    eng.play();
    std::this_thread::sleep_for(std::chrono::milliseconds(int(before * 1000)));
    const size_t switchAt = frames.load();
    const auto t0 = std::chrono::steady_clock::now();
    const bool ok = lib->switchTo(to);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::this_thread::sleep_for(std::chrono::milliseconds(int(after * 1000)));
    stop = true;
    dev.join();
    if (!hadAhead) eng.stopRenderAhead();
    const size_t n = frames.load();
    WriteWavFile(wav, out.data(), int64_t(n), 44100, kChannels, true);
    // Analysis: the largest sample-to-sample step around the switch vs. in the music before it.
    auto stepAt = [&](size_t i) {
        float m = 0;
        for (int c = 0; c < kChannels; ++c) m = std::max(m, std::abs(out[i * kChannels + c] - out[(i - 1) * kChannels + c]));
        return m;
    };
    size_t lastSound = 0;
    for (size_t i = 0; i < n; ++i)
        if (out[i * kChannels] != 0.0f || out[i * kChannels + 1] != 0.0f) lastSound = i;
    float musicStep = 0, switchStep = 0;
    const size_t win = 4410;   // 100 ms
    for (size_t i = std::max<size_t>(1, switchAt > 2 * 44100 ? switchAt - 2 * 44100 : 1); i + 1 < switchAt && i < n; ++i)
        musicStep = std::max(musicStep, stepAt(i));
    for (size_t i = std::max<size_t>(1, switchAt > win ? switchAt - win : 1); i < std::min(n, switchAt + 3 * win); ++i)
        switchStep = std::max(switchStep, stepAt(i));
    size_t nonzeroAfter = 0;
    for (size_t i = lastSound + 1; i < n; ++i) if (out[i * kChannels] != 0.0f || out[i * kChannels + 1] != 0.0f) ++nonzeroAfter;
    // the last 256 frames before silence: a fade (monotone envelope), not a cut
    float lastPeak = 0;
    for (size_t i = lastSound > 8 ? lastSound - 8 : 0; i <= lastSound && i < n; ++i)
        lastPeak = std::max({lastPeak, std::abs(out[i * kChannels]), std::abs(out[i * kChannels + 1])});
    const bool click = switchStep > musicStep * 1.05f + 1e-4f;
    char b[512];
    std::snprintf(b, sizeof b,
                  "{\"ok\":%s,\"switchMs\":%.2f,\"switchAtFrame\":%zu,\"lastSoundFrame\":%zu,\"silenceAfterSwitchMs\":%.1f,"
                  "\"maxStepMusic\":%.5f,\"maxStepAroundSwitch\":%.5f,\"peakLast8Frames\":%.5f,\"click\":%s,\"faded\":%s,\"frames\":%zu,"
                  "\"wav\":\"%s\"}",
                  ok ? "true" : "false", ms, switchAt, lastSound, (double(lastSound) - double(switchAt)) / 44.1, musicStep, switchStep,
                  lastPeak, click ? "true" : "false", lib->stats().lastFaded ? "true" : "false", n, Esc(wav).c_str());
    summary = b;
    return ok;
}

// "ctrl+r", "alt+down", "ctrl+b": posted as key messages to the focused window (or the waveform) with
// the modifier state set for this thread only, so they go through the same accelerator translation
// and char hooks as typing, and reach no other application.
bool PressKeys(MainFrame& f, const std::string& spec)
{
#ifdef __WXMSW__
    bool ctrl = false, shift = false, alt = false;
    std::string key = spec;
    for (;;) {
        const size_t plus = key.find('+');
        if (plus == std::string::npos) break;
        const std::string mod = key.substr(0, plus);
        if (mod == "ctrl") ctrl = true; else if (mod == "shift") shift = true; else if (mod == "alt") alt = true; else return false;
        key = key.substr(plus + 1);
    }
    UINT vk = 0;
    if (key.size() == 1 && std::isalnum(static_cast<unsigned char>(key[0]))) vk = UINT(std::toupper(static_cast<unsigned char>(key[0])));
    else if (key == "up") vk = VK_UP; else if (key == "down") vk = VK_DOWN; else if (key == "enter") vk = VK_RETURN;
    else if (key == "delete") vk = VK_DELETE; else if (key == "home") vk = VK_HOME; else if (key == "end") vk = VK_END;
    else if (key == "escape") vk = VK_ESCAPE;
    else if (key == "space") vk = VK_SPACE; else if (key == "comma") vk = VK_OEM_COMMA; else if (key == "period") vk = VK_OEM_PERIOD;
    else if (key.size() >= 2 && key[0] == 'f' && std::isdigit(static_cast<unsigned char>(key[1])) && std::atoi(key.c_str() + 1) >= 1 &&
             std::atoi(key.c_str() + 1) <= 12)
        vk = UINT(VK_F1 + std::atoi(key.c_str() + 1) - 1);   // f1 .. f12 (f11 = focus mode)
    else return false;
    f.Raise();
    wxWindow* focus = wxWindow::FindFocus();
    if (!focus || wxGetTopLevelParent(focus) != &f) { f.practice()->waveform()->SetFocus(); focus = f.practice()->waveform(); }
    HWND target = HWND(focus->GetHWND());
    BYTE saved[256], ks[256];
    GetKeyboardState(saved);
    std::memcpy(ks, saved, sizeof ks);
    if (ctrl) ks[VK_CONTROL] = ks[VK_LCONTROL] = 0x80;
    if (shift) ks[VK_SHIFT] = ks[VK_LSHIFT] = 0x80;
    if (alt) ks[VK_MENU] = ks[VK_LMENU] = 0x80;
    SetKeyboardState(ks);
    const LPARAM scan = LPARAM(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16;
    const LPARAM ext = (vk == VK_UP || vk == VK_DOWN || vk == VK_DELETE || vk == VK_HOME || vk == VK_END) ? (LPARAM(1) << 24) : 0;
    const LPARAM altBit = alt ? (LPARAM(1) << 29) : 0;
    PostMessageW(target, alt ? WM_SYSKEYDOWN : WM_KEYDOWN, vk, 1 | scan | ext | altBit);
    Pump(80);
    PostMessageW(target, alt ? WM_SYSKEYUP : WM_KEYUP, vk, 1 | scan | ext | altBit | (LPARAM(1) << 30) | (LPARAM(1) << 31));
    Pump(40);
    SetKeyboardState(saved);
    Log("press: %s to %s", spec.c_str(), focus->GetName().utf8_str().data());
    return true;
#else
    (void)f; (void)spec;
    return false;
#endif
}

#ifdef __WXMSW__
void OpenMenuForShot(MainFrame& f, bool recent)
{
    f.Raise();
    f.CallAfter([&f, recent] {
        ::SetForegroundWindow(static_cast<HWND>(f.GetHWND()));
        ::PostMessage(static_cast<HWND>(f.GetHWND()), WM_SYSCOMMAND, SC_KEYMENU, 'f');
        if (recent) {
            // The menu loop reads the thread's keyboard messages: R = Open &Recent opens the submenu.
            auto* t = new wxTimer;
            t->Bind(wxEVT_TIMER, [&f, t](wxTimerEvent&) {
                ::PostMessage(static_cast<HWND>(f.GetHWND()), WM_KEYDOWN, 'R', 0);
                ::PostMessage(static_cast<HWND>(f.GetHWND()), WM_KEYUP, 'R', 0xC0000001);
                t->CallAfter([t] { delete t; });
            });
            t->StartOnce(150);
        }
    });
    Log("library-show: opening the File menu%s", recent ? " and Open Recent" : "");
}
#endif

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("song-list", "the song list at the left: open | closed (this run)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("right-column", "the Loop range and Sections column: open | closed (this run)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("focus", "focus mode: on | off (this run, not saved)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("library-answer", "scripted runs answer \"file missing, remove it from the list?\" with: remove | keep", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("library-cache-mb", "memory cap for decoded songs in MB (default 1024)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("library-script", "song list actions: \"open F; add F; select N; next; prev; loop A B; section NAME A B; speed X; "
                                      "pitch ST; isolate LO HI [DB]; isolate-off; cut A B; amplify DB [A B]; undo; redo; zoom A B; seek T; "
                                      "selection A B; remove N; recent N; clear-recent; song-list open|closed; right-column open|closed; "
                                      "key up|down|enter|delete|home|end; wait-analysis; wait MS; report FILE; shot PNG; "
                                      "switch-render WAV BEFORE AFTER N; focus on|off|toggle; click focus-toggle|edge NAME; "
                                      "transport play|stop|loop|back|forward; window WxH; press f11\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("library-report", "write the song list and every song's state as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("library-show", "for screenshots: file-menu | recent-menu", wxCMD_LINE_VAL_STRING);
}

bool Run(CliContext& c, const std::string& script)
{
    MainFrame& f = c.frame;
    SongLibrary* lib = f.library();
    PracticePanel* pp = f.practice();
    auto& eng = AppContext::Get().engine();
    const int sr = kEngineSampleRate;
    auto fr = [sr](double s) { return int64_t(std::llround(s * sr)); };
    wxStringTokenizer cmds(wxString::FromUTF8(script), ";");
    while (cmds.HasMoreTokens()) {
        const wxString line = cmds.GetNextToken().Trim().Trim(false);
        if (line.empty()) continue;
        std::vector<std::string> a;
        {   // words; a quoted "..." is one word (paths with spaces)
            const std::string s = line.utf8_string();
            std::string w;
            bool q = false;
            for (char ch : s) {
                if (ch == '"') { q = !q; continue; }
                if (!q && (ch == ' ' || ch == '\t')) { if (!w.empty()) a.push_back(w), w.clear(); continue; }
                w += ch;
            }
            if (!w.empty()) a.push_back(w);
        }
        const std::string& cmd = a[0];
        // open / add / report / shot take the rest of the line as one path (spaces allowed, no quotes needed)
        if ((cmd == "open" || cmd == "add" || cmd == "report") && a.size() > 2) {
            const std::string s = line.utf8_string();
            std::string rest = s.substr(s.find(cmd) + cmd.size());
            rest.erase(0, rest.find_first_not_of(" \t\""));
            while (!rest.empty() && (rest.back() == '"' || rest.back() == ' ')) rest.pop_back();
            a.resize(2);
            a[1] = rest;
        }
        auto num = [&](size_t i, double def = 0) { return i < a.size() ? std::atof(a[i].c_str()) : def; };
        auto need = [&](size_t n) {
            if (a.size() >= n + 1) return true;
            c.fail("--library-script: \"" + line.utf8_string() + "\" needs " + std::to_string(n) + " argument(s)");
            return false;
        };
        Log("library-script: %s", line.utf8_str().data());
        bool ok = true;
        if (cmd == "open") { if (!need(1)) return false; ok = lib->open(wxString::FromUTF8(a[1])); }
        else if (cmd == "add") { if (!need(1)) return false; lib->add({wxString::FromUTF8(a[1])}); }
        else if (cmd == "select") { if (!need(1)) return false; ok = TimedSwitch(f, int(num(1)) - 1); }
        else if (cmd == "next") ok = lib->current() + 1 < int(lib->songs().size()) && TimedSwitch(f, lib->current() + 1);
        else if (cmd == "prev") ok = lib->current() > 0 && TimedSwitch(f, lib->current() - 1);
        else if (cmd == "remove") { if (!need(1)) return false; ok = lib->remove(int(num(1)) - 1); }
        else if (cmd == "remove-force") { if (!need(1)) return false; ok = lib->remove(int(num(1)) - 1, true); }
        else if (cmd == "recent") { if (!need(1)) return false; ok = lib->openRecent(int(num(1)) - 1); }
        else if (cmd == "clear-recent") lib->clearRecent();
        else if (cmd == "loop") { if (!need(2)) return false; pp->loopControls()->setRegion(fr(num(1)), fr(num(2)), true); pp->loopControls()->commit(); }
        else if (cmd == "section") {
            if (!need(3)) return false;
            pp->loopControls()->waitForAnalysis();
            ok = pp->loopControls()->addSection(a[1], fr(num(2)), fr(num(3))) >= 0;
        }
        else if (cmd == "speed") {
            if (!need(1)) return false;
            double x = num(1);
            if (a[1].back() == '%' || x > 4) x /= 100.0;
            pp->speedControl()->setSpeed(x);
        }
        else if (cmd == "pitch") { if (!need(1)) return false; pp->speedControl()->setPitch(num(1)); }
        else if (cmd == "isolate") {
            if (!need(2)) return false;
            pp->showIsolate(true);
            isolate::Params p = pp->isolate()->params();
            p.on = true;
            p.lowHz = num(1);
            p.highHz = num(2);
            if (a.size() > 3) p.amountDb = num(3);
            pp->isolate()->setParams(p, false);
        }
        else if (cmd == "isolate-off") pp->showIsolate(false);
        else if (cmd == "cut") { if (!need(2)) return false; pp->loopControls()->waitForAnalysis(); ok = f.editor()->cutRange(fr(num(1)), fr(num(2))); }
        else if (cmd == "delete") { if (!need(2)) return false; pp->loopControls()->waitForAnalysis(); ok = f.editor()->deleteRange(fr(num(1)), fr(num(2))); }
        else if (cmd == "amplify") {
            if (!need(1)) return false;
            pp->loopControls()->waitForAnalysis();
            const int64_t x0 = a.size() > 3 ? fr(num(2)) : 0, x1 = a.size() > 3 ? fr(num(3)) : f.editor()->length();
            ok = f.editor()->amplifyRange(x0, x1, num(1), num(1));
        }
        else if (cmd == "undo") ok = f.editor()->undo();
        else if (cmd == "redo") ok = f.editor()->redo();
        else if (cmd == "zoom") { if (!need(2)) return false; pp->waveform()->setView(fr(num(1)), fr(num(2))); }
        else if (cmd == "seek") { if (!need(1)) return false; eng.seekSeconds(num(1)); }
        else if (cmd == "selection") { if (!need(2)) return false; pp->waveform()->setSelection(fr(num(1)), fr(num(2))); }
        else if (cmd == "song-list") { if (!need(1)) return false; f.showSongList(a[1] == "open"); }
        else if (cmd == "right-column") { if (!need(1)) return false; pp->showSideColumn(a[1] == "open"); }
        else if (cmd == "width") { if (!need(1)) return false; f.songList()->setExpandedWidthDip(int(num(1))); }
        else if (cmd == "focus") {
            // Round 8 focus mode as the toggle sets it (the choice is saved in the settings store)
            if (!need(1)) return false;
            if (a[1] != "on" && a[1] != "off" && a[1] != "toggle") { c.fail("--library-script: focus on|off|toggle"); return false; }
            f.setFocusMode(a[1] == "toggle" ? !f.focusMode() : a[1] == "on");
        }
        else if (cmd == "transport") {
            // a click on a transport button: play (play / pause), stop, loop, back, forward
            if (!need(1)) return false;
            wxWindow* b = f.transport()->control(wxString::FromUTF8(a[1]));
            if (!b || a[1] == "clock" || a[1] == "scrubber" || a[1] == "speed") { c.fail("--library-script: transport play|stop|loop|back|forward"); return false; }
            wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
            ev.SetEventObject(b);
            b->GetEventHandler()->ProcessEvent(ev);
        }
        else if (cmd == "window") {
            // the visible window W x H (as --window-frame), e.g. to measure 1600x900 and 1280x720 in one run
            if (!need(1)) return false;
            int ww = 0, hh = 0;
            if (std::sscanf(a[1].c_str(), "%dx%d", &ww, &hh) != 2 || ww < 200 || hh < 200) { c.fail("--library-script: window WxH"); return false; }
            SetVisibleFrameSize(&f, ww, hh);
            Pump(150);
            f.Layout();
        }
        else if (cmd == "key") {
            if (!need(1)) return false;
            const std::string& k = a[1];
            const int code = k == "up" ? WXK_UP : k == "down" ? WXK_DOWN : k == "enter" ? WXK_RETURN : k == "delete" ? WXK_DELETE
                           : k == "home" ? WXK_HOME : k == "end" ? WXK_END : 0;
            if (!code) { c.fail("--library-script: unknown key " + k); return false; }
            f.songList()->SetFocus();
            ok = f.songList()->sendKey(code);
        }
        else if (cmd == "focus-list") f.songList()->SetFocus();
        else if (cmd == "dump-side") {
            wxWindow* sp = pp->loopControls()->sidePanel();
            const wxRect r = sp->GetRect();
            Log("dump-side: panel %d,%d %dx%d shown %d", r.x, r.y, r.width, r.height, int(sp->IsShownOnScreen()));
            for (wxWindow* ch : sp->GetChildren()) {
                const wxRect cr = ch->GetRect();
                Log("dump-side:   %s %d,%d %dx%d shown %d", ch->GetClassInfo()->GetClassName(), cr.x, cr.y, cr.width, cr.height,
                    int(ch->IsShown()));
            }
        }
        else if (cmd == "hook-key") {
            // The window's own key handler (wxEVT_CHAR_HOOK, what a typed character reaches first): period, comma,
            // slash, space or one character, with shift+ (e.g. shift+period = pitch up). For the character keys a
            // posted keystroke cannot type (they need the real keyboard layout).
            if (!need(1)) return false;
            std::string k = a[1];
            const bool shift = k.rfind("shift+", 0) == 0;
            if (shift) k = k.substr(6);
            const int code = k == "period" ? '.' : k == "comma" ? ',' : k == "slash" ? '/' : k == "space" ? WXK_SPACE
                           : k.size() == 1 ? std::toupper(static_cast<unsigned char>(k[0])) : 0;
            if (!code) { c.fail("--library-script: hook-key period|comma|slash|space|<char>"); return false; }
            wxKeyEvent ev(wxEVT_CHAR_HOOK);
            ev.m_keyCode = code;
            ev.m_uniChar = code;
            ev.SetShiftDown(shift);
            ev.SetEventObject(&f);
            f.GetEventHandler()->ProcessEvent(ev);
            Log("hook-key: %s", a[1].c_str());
        }
        else if (cmd == "press") {
            // A real keystroke through the message loop (accelerators, char hooks), e.g. ctrl+r, ctrl+b, alt+down.
            if (!need(1)) return false;
            ok = PressKeys(f, a[1]);
            if (!ok) { c.fail("--library-script: cannot press " + a[1]); return false; }
        }
        else if (cmd == "click") {
            if (!need(1)) return false;
            if (a[1] == "side-toggle") {
                wxCommandEvent ev(wxEVT_BUTTON, pp->sideToggle()->GetId());
                ev.SetEventObject(pp->sideToggle());
                pp->sideToggle()->GetEventHandler()->ProcessEvent(ev);
            } else if (a[1] == "song-list-chevron" || a[1] == "row") {
                LibraryPanel* lp = f.songList();
                lp->Refresh();
                lp->Update();   // paint once: the button rects are laid out while painting
                const wxRect r = a[1] == "row" ? lp->rowRectOf(int(num(2, 1)) - 1) : lp->collapseButtonRect();
                wxMouseEvent ev(wxEVT_LEFT_DOWN);
                ev.SetPosition(wxPoint(r.x + r.width / 2, r.y + r.height / 2));
                ev.SetEventObject(lp);
                lp->GetEventHandler()->ProcessEvent(ev);
            } else if (a[1] == "focus-toggle") {   // the top bar's Focus button
                wxWindow* b = f.focusToggle();
                wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
                ev.SetEventObject(b);
                b->GetEventHandler()->ProcessEvent(ev);
            } else if (a[1] == "edge") {
                // the focus mode edge strip: a press and release at the item's center, through its mouse handler
                if (!need(2)) return false;
                const std::string& n = a[2];
                const int id = n == "exit" ? MainFrame::Edge_Exit : n == "songs" ? MainFrame::Edge_Songs : n == "loop" ? MainFrame::Edge_Loop
                             : n == "tools" ? MainFrame::Edge_Tools : n == "view" ? MainFrame::Edge_View : 0;
                ui::EdgeStrip* es = f.edgeStrip();
                if (!id) { c.fail("--library-script: click edge exit|songs|loop|tools|view"); return false; }
                if (!es->IsShownOnScreen()) { Log("library-script: the edge strip is not shown (focus mode off)"); ok = false; }
                else {
                    const wxRect r = es->itemRect(id);
                    for (auto type : {wxEVT_MOTION, wxEVT_LEFT_DOWN, wxEVT_LEFT_UP}) {
                        wxMouseEvent ev(type);
                        ev.SetPosition(wxPoint(r.x + r.width / 2, r.y + r.height / 2));
                        ev.SetEventObject(es);
                        if (type == wxEVT_LEFT_DOWN) ev.SetLeftDown(true);
                        es->GetEventHandler()->ProcessEvent(ev);
                    }
                }
            } else if (a[1] == "loop-clear" || a[1] == "section-remove" || a[1] == "sections-clear-all") {
                // the Loop pane's "Clear loop" button / the Sections' "Remove section" button (a click, as a user's);
                // "Clear all" without its question (a script cannot answer it): what Yes does
                auto* side = static_cast<LoopSidePanel*>(pp->loopControls()->sidePanel());
                wxWindow* b = a[1] == "loop-clear" ? side->range()->clearButton()
                              : a[1] == "section-remove" ? side->removeSectionButton() : side->clearSectionsButton();
                if (!b->IsShownOnScreen() || !b->IsEnabled()) {
                    Log("library-script: %s is not shown or not enabled (shown %d, enabled %d)", a[1].c_str(), int(b->IsShownOnScreen()),
                        int(b->IsEnabled()));
                    ok = false;
                } else if (a[1] == "sections-clear-all") pp->loopControls()->clearSections();
                else {
                    wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
                    ev.SetEventObject(b);
                    b->GetEventHandler()->ProcessEvent(ev);
                }
            } else if (a[1] == "detect-sections") {
                // the empty strip's "Detect sections" chip: a press and release at its center, through the lane's mouse handlers
                auto* lane = static_cast<LoopLane*>(pp->loopControls()->lane());
                const wxRect r = lane->detectRect();
                if (r.IsEmpty() || !lane->IsShownOnScreen()) { Log("library-script: %s is not shown", a[1].c_str()); ok = false; }
                else
                    for (auto type : {wxEVT_MOTION, wxEVT_LEFT_DOWN, wxEVT_LEFT_UP}) {
                        wxMouseEvent ev(type);
                        ev.SetPosition(wxPoint(r.x + r.width / 2, r.y + r.height / 2));
                        ev.SetEventObject(lane);
                        if (type == wxEVT_LEFT_DOWN) ev.SetLeftDown(true);
                        lane->GetEventHandler()->ProcessEvent(ev);
                    }
            } else { c.fail("--library-script: unknown click target " + a[1]); return false; }
        }
        else if (cmd == "menu") {
            // "menu View/Loop Range and Sections": the menu item's command, as a click on it.
            if (!need(1)) return false;
            std::string rest = line.utf8_string().substr(line.utf8_string().find("menu") + 4);
            rest.erase(0, rest.find_first_not_of(' '));
            const size_t slash = rest.find('/');
            const int id = slash == std::string::npos ? wxNOT_FOUND
                           : f.GetMenuBar()->FindMenuItem(wxString::FromUTF8(rest.substr(0, slash)), wxString::FromUTF8(rest.substr(slash + 1)));
            if (id == wxNOT_FOUND) { c.fail("--library-script: no menu item " + rest); return false; }
            wxCommandEvent ev(wxEVT_MENU, id);
            ev.SetEventObject(&f);
            f.GetEventHandler()->ProcessEvent(ev);
        }
        else if (cmd == "wait-analysis") pp->loopControls()->waitForAnalysis();
        else if (cmd == "wait") Pump(int(num(1, 100)));
        else if (cmd == "report") {
            if (!need(1)) return false;
            Pump(30);
            ok = WriteText(a[1], Report(f));
            Log("library-report: %s -> %s", ok ? "wrote" : "FAILED to write", a[1].c_str());
        }
        else if (cmd == "shot") {
            if (!need(1)) return false;
            f.Layout();
            Pump(250);
            const std::string mode = a.size() > 2 ? a[2] : "";
            ok = mode == "frame" ? SaveFrameScreenshot(&f, wxString::FromUTF8(a[1]))
                                 : SaveWindowScreenshot(&f, wxString::FromUTF8(a[1]), mode == "menubar");
        }
        else if (cmd == "shortcuts-shot") {
            // the keyboard shortcuts sheet (F1) over the window, captured and closed again
            if (!need(1)) return false;
            const wxString png = wxString::FromUTF8(a[1]);
            auto* t = new wxTimer;
            t->Bind(wxEVT_TIMER, [&f, png, t](wxTimerEvent&) {
                const bool saved = SaveWindowScreenshot(&f, png, true, true);
                Log("shortcuts-shot: %s", saved ? "saved" : "FAILED");
                for (wxWindow* w : wxTopLevelWindows)
                    if (auto* d = dynamic_cast<wxDialog*>(w); d && d->IsModal()) {
                        // round 8 focus i2: the sheet against the window it opens over
                        const wxRect dr = d->GetScreenRect(), fr = f.GetScreenRect();
                        Log("shortcuts-shot: sheet %d,%d %dx%d, window %d,%d %dx%d, inside the window: %s", dr.x, dr.y, dr.width,
                            dr.height, fr.x, fr.y, fr.width, fr.height, fr.Contains(dr) ? "yes" : "no");
                        d->EndModal(wxID_OK);
                    }
                t->CallAfter([t] { delete t; });
            });
            t->StartOnce(600);
            f.showShortcuts();
        }
        else if (cmd == "switch-render") {
            if (!need(4)) return false;
            std::string summary;
            ok = SwitchRender(f, a[1], num(2), num(3), int(num(4)) - 1, summary);
            Log("switch-render: %s", summary.c_str());
            WriteText(a[1] + ".json", summary + "\n");
        }
        else { c.fail("--library-script: unknown command \"" + cmd + "\""); return false; }
        if (!ok) Log("library-script: \"%s\" did not succeed", line.utf8_str().data());
        Pump(20);
    }
    return true;
}

void Apply(CliContext& c)
{
    MainFrame& f = c.frame;
    SongLibrary* lib = f.library();
    if (!lib) return;
    if (auto a = c.str("library-answer")) {
        if (*a != "remove" && *a != "keep") { c.fail("--library-answer expects remove | keep"); return; }
        lib->setMissingAnswer(*a);
    }
    if (auto mb = c.number("library-cache-mb")) lib->setMemoryCapMb(*mb);
    if (c.exitCode) return;
    if (auto v = c.str("song-list")) {
        if (*v != "open" && *v != "closed") { c.fail("--song-list expects open | closed"); return; }
        f.songList()->setCollapsed(*v == "closed", false);
    }
    if (auto v = c.str("right-column")) {
        if (*v != "open" && *v != "closed") { c.fail("--right-column expects open | closed"); return; }
        f.practice()->showSideColumn(*v == "open", false);
    }
    if (auto v = c.str("focus")) {
        if (*v != "on" && *v != "off") { c.fail("--focus expects on | off"); return; }
        f.setFocusMode(*v == "on", false);
    }
    if (auto s = c.str("library-script")) {
        std::string script = *s;
        if (!script.empty() && script[0] == '@') {   // @file: one command per line (or ; separated)
            std::ifstream in(wxString::FromUTF8(script.substr(1)).fn_str(), std::ios::binary);
            if (!in) { c.fail("--library-script: cannot read " + script.substr(1)); return; }
            std::stringstream ss;
            ss << in.rdbuf();
            script = ss.str();
            for (char& ch : script) if (ch == 0x0A || ch == 0x0D) ch = ';';
        }
        if (!Run(c, script)) { if (!c.exitCode) c.exitCode = 3; return; }
    }
    if (auto r = c.str("library-report")) {
        Pump(30);
        if (!WriteText(*r, Report(f))) { c.fail("--library-report: cannot write " + *r); return; }
        Log("library-report: wrote %s", r->c_str());
    }
    if (auto s = c.str("library-show")) {
#ifdef __WXMSW__
        if (*s == "file-menu" || *s == "recent-menu") OpenMenuForShot(f, *s == "recent-menu");
        else c.fail("--library-show: unknown state " + *s);
#else
        c.fail("--library-show is Windows-only");
#endif
    }
}

} // namespace

const CliModule kLibraryCli{"library", &Register, &Apply};

} // namespace rm
