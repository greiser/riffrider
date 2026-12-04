#include "app/MainFrame.h"
#include "app/Env.h"
// dev (RIFFRIDER_PROFILE_STARTUP=1): where building the window spends its time, in the log
#define PMARK(what) do { static const bool p_ = !rm::AppEnv("PROFILE_STARTUP").empty(); if (p_) rm::Log("profile: %s at %.0f ms", what, rm::overlay::MsSinceLaunch()); } while (0)
#include "app/AppContext.h"
#include "app/Log.h"
#include "app/Overlay.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "countin/CountInControls.h"
#include "edit/EditController.h"
#include "edit/Editor.h"
#include "library/LibraryPanel.h"
#include "library/SongLibrary.h"
#include "loop/LoopControls.h"
#include "stems/StemsPanel.h"
#include "stretch/SpeedControl.h"
#include "stretch/TimeStretch.h"
#include "ui/EdgeStrip.h"
#include "ui/Shell.h"
#include "ui/Widgets.h"
#include "ui/Theme.h"
#include "waveform/WaveformPanel.h"

#include <wx/aboutdlg.h>
#include <wx/app.h>
#include <wx/time.h>
#include <wx/config.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/iconbndl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/simplebook.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stdpaths.h>
#include <wx/stopwatch.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>

namespace rm {
namespace {

enum {
    ID_PlayPause = wxID_HIGHEST + 1, ID_Stop, ID_Slower, ID_Faster, ID_NormalSpeed, ID_PitchDown, ID_PitchUp,
    ID_TabPractice, ID_TabStems, ID_Shortcuts, ID_UserGuide, ID_CountIn, ID_CountInSettings, ID_ClearLoop, ID_DetectSections, ID_RemoveSection, ID_ClearSections,
    ID_SongList, ID_RightColumn, ID_FocusMode, ID_PrevSong, ID_NextSong, ID_AddSongs, ID_ClearRecent, ID_NoRecent,
    ID_Recent0,   // .. ID_Recent0 + SongLibrary::kMaxRecent - 1
};

class DropTarget : public wxFileDropTarget {
public:
    explicit DropTarget(MainFrame* f) : m_frame(f) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override
    {
        if (files.empty()) return false;
        // Round 8: the first file is opened, every dropped file joins the song list.
        std::vector<wxString> all(files.begin(), files.end());
        m_frame->CallAfter([fr = m_frame, all] {
            if (fr->loadFile(all[0]) && all.size() > 1 && fr->library())
                fr->library()->add(std::vector<wxString>(all.begin() + 1, all.end()));
        });
        return true;
    }
private:
    MainFrame* m_frame;
};

bool TypingInto(wxWindow* focus)
{
    return dynamic_cast<wxTextCtrl*>(focus) || dynamic_cast<wxSpinCtrl*>(focus) ||
           (focus && dynamic_cast<wxSpinCtrl*>(focus->GetParent()));
}

wxString Duration(double s)
{
    const int t = int(s + 0.5);
    return wxString::Format("%d:%02d", t / 60, t % 60);
}

} // namespace

MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, "RiffRider", wxDefaultPosition, wxDefaultSize), m_timer(this)
{
    SetMinSize(FromDIP(wxSize(1040, 600)));
#ifdef __WXMSW__
    SetIcons(wxIconBundle("riffrider", nullptr));   // every size of the icon in resources/riffrider.rc
#endif
    ui::StyleTopLevel(this);
    buildMenu();

    auto* root = m_root = new wxPanel(this);
    root->SetBackgroundColour(ui::C(ui::pal::bg0));
    m_top = new ui::TopBar(root);
    m_book = new wxSimplebook(root, wxID_ANY);
    m_book->SetBackgroundColour(ui::C(ui::pal::bg0));
    m_transport = new ui::TransportBar(root);
    m_speed = new SpeedControl(m_transport);
    m_transport->setRightControl(m_speed);

    PMARK("frame: top bar, transport, speed"); m_practice = new PracticePanel(m_book); PMARK("frame: practice panel");
    m_practice->setSpeedControl(m_speed);
    m_stems = new StemsPanel(m_book); PMARK("frame: stems panel");
    m_book->AddPage(m_practice, "Practice", true);
    m_book->AddPage(m_stems, "Stems");

    // Round 8: the song list at the left of both tabs.
    m_library = std::make_unique<SongLibrary>(this); PMARK("frame: song library");
    m_songList = new LibraryPanel(root, m_library.get()); PMARK("frame: song list");
    m_songList->SetMinSize(m_songList->GetBestSize());
    // Round 8 focus mode: the edge strip at the far left (hidden outside focus mode).
    m_edge = new ui::EdgeStrip(root);
    m_edge->setItems({
        {Edge_Exit, ui::Icon::Focus, "Exit", "Leave focus mode: everything back as it was (F11)", true},
        {Edge_Songs, ui::Icon::PanelLeft, "Songs", "Show or hide the song list without leaving focus mode (Ctrl+B)"},
        {Edge_Loop, ui::Icon::PanelRight, "Loop", "Show or hide the Loop range and Sections panel (Ctrl+R)"},
        {Edge_Tools, ui::Icon::PanelTop, "Tools", "Show or hide the tool row: edit tools, History, Save audio, Split into stems, "
                                                  "Tune in"},
        {Edge_View, ui::Icon::PanelBottom, "View", "Show or hide the waveform's controls: Selection / View times, Level, "
                                                   "Waveform / Split / Spectrum, zoom buttons"},
    });
    m_edge->onClick = [this](int id) { onEdgeClick(id); };
    m_edge->Hide();
    auto* mid = m_mid = new wxBoxSizer(wxHORIZONTAL);
    mid->Add(m_edge, 0, wxEXPAND);
    mid->Add(m_songList, 0, wxEXPAND);
    mid->Add(m_book, 1, wxEXPAND);

    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(m_top, 0, wxEXPAND);
    s->Add(mid, 1, wxEXPAND);
    s->Add(m_transport, 0, wxEXPAND);
    root->SetSizer(s);
    m_songList->onOpen = [this] { wxCommandEvent ev; onOpen(ev); };
    m_songList->onLayoutWanted = [this, root, mid] {
        mid->SetItemMinSize(m_songList, m_songList->GetMinSize());
        root->Layout();
        m_practice->Layout();
    };
    m_songList->onCollapsedChanged = [this](bool) { syncViewMenu(); };
    m_songList->onToggleRequested = [this] { showSongList(!songListShown()); };
    m_practice->onIsolateShown = [this] { updateAutoRail(); };
    m_practice->onToolRowChanged = [this] { updateAutoRail(); };   // round 10 iteration 2
    m_practice->onSideColumnChanged = [this](bool) {
        if (!m_focus) m_autoRailSuppressed = false;
        syncViewMenu();
        updateAutoRail();
        syncFocusUi();
        if (m_focus) keepKeyboardFocus();
    };
    m_practice->onFocusPiecesChanged = [this] { syncFocusUi(); keepKeyboardFocus(); };
    {   // the right column's toggle, in the top bar (visible on both tabs; it opens the Practice tab's column)
        auto* side = new ui::Button(m_top, wxID_ANY, "Loop & sections", ui::Icon::PanelRight, ui::Button::Kind::Toggle);
        side->SetToolTip("Show or hide the Loop range and Sections panel at the right of the Practice tab (Ctrl+R). Hidden, the "
                         "waveform gets the room; the loop lane, the loop button and the loop keys keep working.");
        side->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (m_book->GetSelection() != 0) selectTab(0);
            m_practice->showSideColumn(!m_practice->sideColumnVisible());
        });
        m_top->insertAction(side);
        m_practice->setSideToggle(side);
        // Round 8 focus mode: one toggle for the whole layout.
        m_focusBtn = new ui::Button(m_top, wxID_ANY, "Focus", ui::Icon::Focus, ui::Button::Kind::Toggle);
        m_focusBtn->SetToolTip("Focus mode (F11): the waveform takes the window. The song, play / stop, loop, position, speed "
                               "and pitch stay; the strip at the left brings back the song list or any other panel. Again: "
                               "everything back as it was.");
        m_focusBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setFocusMode(!m_focus); });
        m_top->insertAction(m_focusBtn);
    }
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { e.Skip(); CallAfter([this] { updateAutoRail(); }); });
    m_library->addListener([this] { rebuildRecentMenu(); updateSongInfo(); syncFocusUi(); });

    // --- chrome wiring --------------------------------------------------------
    m_top->onTab = [this](int i) { selectTab(i); };
    m_top->onOpen = [this] { wxCommandEvent ev; onOpen(ev); };
    m_top->onShortcuts = [this] { showShortcuts(); };
    m_practice->onOpenRequest = [this] { wxCommandEvent ev; onOpen(ev); };
    m_practice->setStems(m_stems);
    m_practice->onShowStems = [this] { selectTab(1); };
    m_stems->onOpenRequest = [this] { wxCommandEvent ev; onOpen(ev); };

    auto& engine = AppContext::Get().engine();
    m_transport->onPlayPause = [this] { togglePlay(); };
    m_transport->onStop = [this] { stop(); };
    m_transport->onSkip = [&engine](double d) {
        const double len = FramesToSeconds(engine.length(), engine.sampleRate());
        engine.seekSeconds(std::clamp(engine.positionSeconds() + d, 0.0, std::max(0.0, len - 0.05)));
    };
    m_transport->onSeekFraction = [&engine](double f) { engine.seek(int64_t(f * double(engine.length()))); };
    m_transport->onLoop = [this] {
        LoopControls* lc = m_practice->loopControls();
        lc->setEnabled(!lc->enabled());
    };
    m_countIn = std::make_unique<CountInControls>(m_transport, m_practice->loopControls(), m_practice->waveform());

    AppContext::Get().addTrackListener([this](const AudioDataPtr& audio, const std::string&) {
        m_metaHasTempo = false;
        updateSongInfo();
        // Focus mode with the song list put away: the song badge lights up, so a switch (Alt+Up / Alt+Down) is seen.
        if (m_focus && !m_peekList && audio) m_top->flashSong();
        CallAfter([this] { updateAutoRail(); syncFocusUi(); });
    });
    AppContext::Get().addEditListener([this](const AudioDataPtr&, const AppContext::TrackEdit&) { updateSongInfo(); }, "title");

    // Waveform editing (edit piece): document + history, then its toolbar, menus and dialogs.
    PMARK("frame: before editor"); m_editor = new Editor(this, m_practice, m_stems); PMARK("frame: editor");
    m_editUi = new EditController(this, m_editor); PMARK("frame: edit controller");
    m_editUi->populateMenus(GetMenuBar());
    {   // File > Open Recent and Add Songs, right after Open (the edit piece put Save / Save As / Export there)
        wxMenu* file = GetMenuBar()->GetMenu(0);
        m_recentMenu = new wxMenu;
        file->Insert(1, wxID_ANY, "Open &Recent", m_recentMenu, "Songs you opened lately, most recent first");
        file->Insert(2, ID_AddSongs, "A&dd Songs to the List...", "Add audio files to the song list without opening them");
        m_menuOpen = true;   // (built now, before the window is shown)
        rebuildRecentMenu();
        m_menuOpen = false;
        // Round 13: a change of the recent list while the menus are closed is applied when the File menu opens.
        Bind(wxEVT_MENU_OPEN, [this](wxMenuEvent& e) { e.Skip(); m_menuOpen = true; if (m_recentDirty) rebuildRecentMenu(); });
        Bind(wxEVT_MENU_CLOSE, [this](wxMenuEvent& e) { e.Skip(); m_menuOpen = false; });
    }
    syncViewMenu();
    {   // Round 8 focus mode: remembered across restarts
        bool focus = false;
        if (auto* c = wxConfigBase::Get()) c->Read("/layout/focus", &focus, false);
        if (focus) setFocusMode(true, false);
    }
    // Before the edit piece's close check (handlers bound later run first): edits of songs not on screen.
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
        wxString names;
        if (e.CanVeto() && !m_quiet && m_library && m_library->anyParkedUnsaved(&names)) {
            wxMessageDialog q(this, "Other songs in the list have unsaved edits: " + names, "RiffRider",
                              wxYES_NO | wxCANCEL | wxYES_DEFAULT | wxICON_QUESTION);
            q.SetExtendedMessage("Their edits are only in memory. Go to the first one to save it, or close and lose them.");
            q.SetYesNoCancelLabels("Go to it", "Close without saving them", "Cancel");
            const int r = q.ShowModal();
            if (r == wxID_CANCEL) { e.Veto(); return; }
            if (r == wxID_YES) { e.Veto(); m_library->switchTo(m_library->firstParkedUnsaved()); return; }
        }
        e.Skip();
    });
    updateSongInfo();

    SetDropTarget(new DropTarget(this));
    SetClientSize(FromDIP(wxSize(1440, 860)));

    Bind(wxEVT_CHAR_HOOK, &MainFrame::onCharHook, this);
    Bind(wxEVT_TIMER, &MainFrame::onTimer, this);
    // Round 13: the song-switch curtain comes down when the queue is empty and everything is painted.
    Bind(wxEVT_IDLE, [this](wxIdleEvent& e) {
        e.Skip();
        if (!m_liftPending) return;
        overlay::PaintNow(this);
        // ... and the new song's stems looked up (the guitar focus strip takes its form from that: the toggle or the
        // "Split into stems" button), a few ms on a worker thread
        const bool lookup = m_stems && m_stems->phase() == StemsPanel::Phase::Hashing;
        if ((lookup || ++m_liftIdles < 2) && wxGetLocalTimeMillis().GetValue() < m_liftDeadlineMs) {   // one more pass: what the
            if (lookup) wxMilliSleep(2);                                                                   // first one queued
            e.RequestMore();
            return;
        }
        refreshNow();   // what the 30 Hz refresh would change next (badges, strip), before the curtain goes
        if (m_library) m_library->syncCurrent();
        overlay::PaintNow(this);
        m_liftPending = false;
        const wxString title = m_heldTitle;
        m_heldTitle.clear();
        overlay::Lift(this);
        if (!title.empty() && GetTitle() != title) SetTitle(title);   // the same composed frame as the curtain going
    });
    m_timer.Start(33);
}

void MainFrame::refreshNow()
{
    wxTimerEvent e(m_timer);
    onTimer(e);
}

void MainFrame::liftCurtainWhenIdle()
{
    if (!overlay::Covered()) return;
    m_liftPending = true;
    m_liftIdles = 0;
    m_liftDeadlineMs = wxGetLocalTimeMillis().GetValue() + 2000;
}

MainFrame::~MainFrame()
{
    m_timer.Stop();
    m_countIn.reset();
    delete m_editUi;
    delete m_editor;
}

void MainFrame::setQuiet(bool quiet)
{
    m_quiet = quiet;
    if (m_editUi) m_editUi->setQuiet(quiet);
    if (m_library) m_library->setQuiet(quiet);
}

void MainFrame::showLoading(const wxString& title)
{
    m_top->setSong(title, "Loading...");
    m_top->Update();
}

bool MainFrame::songListShown() const
{
    if (!m_songList) return false;
    return m_focus ? m_peekList : !m_songList->collapsed();
}

void MainFrame::showSongList(bool show)
{
    if (!m_songList) return;
    if (m_focus) {
        // Focus mode: the list comes back expanded (the rail it may have been is put back on the way out); the normal
        // layout's open / collapsed choice is not touched.
        if (show == m_peekList) { syncFocusUi(); return; }
        Freeze();
        m_peekList = show;
        if (show && m_songList->userCollapsed()) { m_songList->setCollapsed(false, false); m_peekExpanded = true; }
        if (!show && m_peekExpanded) { m_songList->setCollapsed(true, false); m_peekExpanded = false; }
        m_mid->Show(m_songList, show);
        m_mid->SetItemMinSize(m_songList, m_songList->GetMinSize());
        m_root->Layout();
        m_practice->Layout();
        Thaw();
        if (!show) keepKeyboardFocus();
        syncViewMenu();
        syncFocusUi();
        return;
    }
    if (show && m_songList->autoRail()) m_autoRailSuppressed = true;   // asked for: show it although the window is narrow
    m_songList->setCollapsed(!show);
    updateAutoRail();
    syncViewMenu();
}

// A narrow window with the right column open: the song list shows as its rail of numbered songs, so the
// waveform keeps at least ~800 DIP (the edit strip under it needs that); it opens again with room.
wxWindow* MainFrame::focusToggle() const { return m_focusBtn; }

void MainFrame::setFocusMode(bool on, bool persist)
{
    if (persist) if (auto* c = wxConfigBase::Get()) { c->Write("/layout/focus", on); c->Flush(); }
    if (!m_edge || !m_practice || on == m_focus) { syncFocusUi(); return; }
    Freeze();
    if (!on && m_peekExpanded) { m_songList->setCollapsed(true, false); m_peekExpanded = false; }
    // The song list's width: a list brought back in focus mode may be resized (its edge, the script's `width`), for
    // now only; leaving puts back the width the normal layout had, and nothing of it reaches the settings store.
    if (on) { m_preFocusListWidthDip = m_songList->expandedWidthDip(); m_songList->holdLayout(true); }
    else {
        m_songList->holdLayout(false);
        if (m_preFocusListWidthDip > 0) m_songList->setExpandedWidthDip(m_preFocusListWidthDip, false);
        m_preFocusListWidthDip = 0;
    }
    m_focus = on;
    m_peekList = false;
    m_mid->Show(m_edge, on);
    m_mid->Show(m_songList, !on);
    m_practice->setFocusMode(on);
    updateAutoRail();
    m_mid->SetItemMinSize(m_songList, m_songList->GetMinSize());
    m_root->Layout();
    m_practice->Layout();
    Thaw();
    syncViewMenu();
    syncFocusUi();
    updateSongInfo();
    // The keys go on working: in focus mode the waveform takes the keyboard (its own keys and the loop keys); a
    // control put away never keeps it.
    if (on && m_book->GetSelection() == 0 && AppContext::Get().track()) m_practice->waveform()->SetFocus();
    else keepKeyboardFocus();
    Log("focus: %s", on ? "on" : "off");
}

void MainFrame::keepKeyboardFocus()
{
    wxWindow* fw = wxWindow::FindFocus();
    if (fw && fw->IsShownOnScreen()) return;
    if (m_book->GetSelection() == 0 && AppContext::Get().track()) m_practice->waveform()->SetFocus();
    else SetFocus();
}

void MainFrame::onEdgeClick(int id)
{
    switch (id) {
    case Edge_Exit: setFocusMode(false); break;
    case Edge_Songs: showSongList(!songListShown()); break;
    case Edge_Loop:
        if (m_book->GetSelection() != 0) selectTab(0);
        m_practice->showSideColumn(!m_practice->sideColumnVisible());
        break;
    case Edge_Tools:
        if (m_book->GetSelection() != 0) selectTab(0);
        m_practice->showTools(!m_practice->toolsVisible());
        break;
    case Edge_View:
        if (m_book->GetSelection() != 0) selectTab(0);
        m_practice->showViewControls(!m_practice->viewControlsVisible());
        break;
    default: break;
    }
}

void MainFrame::syncFocusUi()
{
    if (!m_edge || !m_practice) return;
    if (m_focusBtn) m_focusBtn->setChecked(m_focus);
    if (m_viewMenu) m_viewMenu->Check(ID_FocusMode, m_focus);
    m_edge->setChecked(Edge_Songs, m_focus && m_peekList);
    m_edge->setChecked(Edge_Loop, m_focus && m_practice->sideColumnVisible());
    m_edge->setChecked(Edge_Tools, m_focus && m_practice->toolsVisible());
    m_edge->setChecked(Edge_View, m_focus && m_practice->viewControlsVisible());
    const int n = m_library ? int(m_library->songs().size()) : 0, cur = m_library ? m_library->current() : -1;
    m_edge->setNote(Edge_Songs, n > 0 && cur >= 0 ? wxString::Format("%d / %d", cur + 1, n) : wxString());
}

void MainFrame::updateAutoRail()
{
    if (!m_songList || !m_practice) return;
    if (m_focus) {   // focus mode: a list brought back is the list asked for, never the rail
        if (m_songList->autoRail()) { m_songList->setAutoRail(false); syncViewMenu(); }
        return;
    }
    const bool sideOpen = m_practice->sideColumnShown() && AppContext::Get().track() && m_book->GetSelection() == 0;
    int sideW = m_practice->loopControls()->sidePanel()->GetBestSize().x;
    if (sideW <= 0) sideW = FromDIP(360);
    const int pad = FromDIP(16);
    const int waveW = GetClientSize().x - FromDIP(m_songList->expandedWidthDip()) - 3 * pad - sideW;
    // ... and a short window with the Isolate panel open: rather than give the guitar focus strip a row of its own
    // (the waveform would get too low), the list shows as its rail and the strip stays in the tool row.
    const int listW = FromDIP(m_songList->expandedWidthDip()), railW = FromDIP(48);
    const bool shortIso = m_practice->isolateShown() && m_book->GetSelection() == 0 && GetClientSize().y < FromDIP(800) &&
                          GetClientSize().x - listW < m_practice->toolRowNeed() && GetClientSize().x - railW >= m_practice->toolRowNeed();
    const bool want = (sideOpen && waveW < FromDIP(800) || shortIso) && !m_songList->userCollapsed() && !m_autoRailSuppressed;
    if (want != m_songList->autoRail()) {
        m_songList->setAutoRail(want);
        syncViewMenu();
    }
}

void MainFrame::syncViewMenu()
{
    if (!m_viewMenu) return;
    m_viewMenu->Check(ID_SongList, songListShown());
    m_viewMenu->Check(ID_RightColumn, m_practice && m_practice->sideColumnVisible());
    m_viewMenu->Check(ID_FocusMode, m_focus);
}

void MainFrame::rebuildRecentMenu()
{
    if (!m_recentMenu || !m_library) return;
    // Round 13: only when the list changed (changing a menu of the menu bar redraws the whole bar: on every song list
    // notice that was a visible flicker of the menu bar, e.g. on every song switch); a change while the menus are
    // closed waits for the File menu to open.
    if (m_library->recent() == m_recentBuilt) return;
    if (!m_menuOpen) { m_recentDirty = true; return; }
    m_recentDirty = false;
    m_recentBuilt = m_library->recent();
    while (m_recentMenu->GetMenuItemCount() > 0) m_recentMenu->Destroy(m_recentMenu->FindItemByPosition(0));
    const auto& rec = m_library->recent();
    if (rec.empty()) m_recentMenu->Append(ID_NoRecent, "No recent songs")->Enable(false);
    for (size_t i = 0; i < rec.size(); ++i) {
        const wxFileName fn(wxString::FromUTF8(rec[i]));
        wxString dir = fn.GetPath();
        if (dir.length() > 46) dir = dir.Left(18) + wxString::FromUTF8("\xE2\x80\xA6") + dir.Right(27);
        wxString name = fn.GetFullName();
        int same = 0;   // the same file name in two folders (stems folders: mixture.wav): show its folder too
        for (const auto& r : rec) same += wxFileName(wxString::FromUTF8(r)).GetFullName().IsSameAs(name, false) ? 1 : 0;
        if (same > 1 && !fn.GetDirs().empty()) name = fn.GetDirs().Last() + "\\" + name;
        name.Replace("&", "&&");
        dir.Replace("&", "&&");
        const wxString num = i < 9 ? wxString::Format("&%zu", i + 1) : wxString("1&0");
        wxString label = num + "   " + name + "      " + dir;
        if (!fn.FileExists()) label += "   (missing)";
        m_recentMenu->Append(ID_Recent0 + int(i), label, wxString::FromUTF8(rec[i]));
    }
    m_recentMenu->AppendSeparator();
    m_recentMenu->Append(ID_ClearRecent, "&Clear List", "Forget the recent songs (the files and the song list stay)")->Enable(!rec.empty());
}

wxBookCtrlBase* MainFrame::notebook() const { return m_book; }

void MainFrame::buildMenu()
{
    auto* file = new wxMenu;
    file->Append(wxID_OPEN, "&Open...\tCtrl+O");
    file->AppendSeparator();
    file->Append(wxID_EXIT, "E&xit");
    auto* play = new wxMenu;
    play->Append(ID_PlayPause, "&Play / Pause  (Space)");
    play->Append(ID_Stop, "&Stop");
    play->AppendSeparator();
    play->Append(ID_CountIn, "&Count-in on / off  (C)");
    play->Append(ID_CountInSettings, "Count-in se&ttings...");
    play->AppendSeparator();
    play->Append(ID_ClearLoop, "Clear L&oop  (Esc)", "Remove the loop and its marks from the waveform");
    play->Append(ID_DetectSections, "Detect S&ections", "Find the song's sections automatically; sections you made stay as they are");
    play->Append(ID_RemoveSection, "&Remove Selected Section", "Remove the section that is selected (looping)");
    play->Append(ID_ClearSections, "Clear &All Sections...", "Remove every section of this song (asks first; the loop stays)");
    play->AppendSeparator();
    play->Append(ID_Slower, "S&lower 5 %  (,)");
    play->Append(ID_Faster, "&Faster 5 %  (.)");
    play->Append(ID_NormalSpeed, "&Normal speed  (/)");
    play->AppendSeparator();
    play->Append(ID_PitchDown, "Pitch &down a semitone  (Shift+,)");
    play->Append(ID_PitchUp, "Pitch &up a semitone  (Shift+.)");
    auto* view = new wxMenu;
    m_viewMenu = view;
    view->AppendCheckItem(ID_SongList, "Song &List\tCtrl+B", "Show the song list at the left, or collapse it to a narrow rail");
    view->AppendCheckItem(ID_RightColumn, "Loop &Range and Sections\tCtrl+R", "Show the Loop range and Sections panel at the right");
    view->AppendCheckItem(ID_FocusMode, "&Focus Mode\tF11",
                          "The waveform takes the window; the song, transport, speed and pitch stay. Again: the layout from before");
    view->AppendSeparator();
    view->Append(ID_PrevSong, "Pre&vious Song\tAlt+Up");
    view->Append(ID_NextSong, "&Next Song\tAlt+Down");
    view->AppendSeparator();
    view->Append(ID_TabPractice, "&Practice\tCtrl+1");
    view->Append(ID_TabStems, "&Stems\tCtrl+2");
    auto* help = new wxMenu;
    help->Append(ID_UserGuide, "&User Guide", "Open the user guide in your web browser");
    help->Append(ID_Shortcuts, "&Keyboard shortcuts\tF1");
    help->Append(wxID_ABOUT, "&About RiffRider");
    auto* bar = new wxMenuBar;
    bar->Append(file, "&File");
    bar->Append(play, "&Playback");
    bar->Append(view, "&View");
    bar->Append(help, "&Help");
    SetMenuBar(bar);

    auto speedBy = [this](int dpct) {
        const int pct = int(std::lround(m_speed->speed() * 100)) + dpct;
        m_speed->setSpeed(std::clamp(pct, int(kMinSpeed * 100 + 0.5), int(kMaxSpeed * 100 + 0.5)) / 100.0);
    };
    Bind(wxEVT_MENU, &MainFrame::onOpen, this, wxID_OPEN);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { showSongList(!songListShown()); }, ID_SongList);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        if (m_book->GetSelection() != 0) selectTab(0);
        m_practice->showSideColumn(!m_practice->sideColumnVisible());
    }, ID_RightColumn);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { setFocusMode(!m_focus); }, ID_FocusMode);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_library) m_library->switchBy(-1); }, ID_PrevSong);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_library) m_library->switchBy(1); }, ID_NextSong);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_library) m_library->clearRecent(); }, ID_ClearRecent);
    Bind(wxEVT_MENU, [this](wxCommandEvent& e) { if (m_library) m_library->openRecent(e.GetId() - ID_Recent0); },
         ID_Recent0, ID_Recent0 + SongLibrary::kMaxRecent - 1);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        wxFileDialog dlg(this, "Add songs to the list", "", "",
                         "Audio files|*.mp3;*.wav;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.aif;*.aiff;*.wma|All files|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
        if (dlg.ShowModal() != wxID_OK) return;
        wxArrayString paths;
        dlg.GetPaths(paths);
        if (m_library) m_library->add(std::vector<wxString>(paths.begin(), paths.end()));
    }, ID_AddSongs);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { togglePlay(); }, ID_PlayPause);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { stop(); }, ID_Stop);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_countIn) m_countIn->toggle(); }, ID_CountIn);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_countIn) m_countIn->showSettings(m_transport->countInButton()); }, ID_CountInSettings);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (LoopControls* lc = m_practice->loopControls(); lc->hasRegion()) lc->clear(); }, ID_ClearLoop);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_practice->loopControls()->detectSections(); }, ID_DetectSections);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        LoopControls* lc = m_practice->loopControls();
        if (const int i = lc->activeSection(); i >= 0) lc->removeSection(i);
    }, ID_RemoveSection);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_practice->loopControls()->clearSectionsAsk(this); }, ID_ClearSections);
    Bind(wxEVT_MENU, [speedBy](wxCommandEvent&) { speedBy(-5); }, ID_Slower);
    Bind(wxEVT_MENU, [speedBy](wxCommandEvent&) { speedBy(5); }, ID_Faster);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_speed->setSpeed(1.0); }, ID_NormalSpeed);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_speed->setPitch(std::round(m_speed->pitch()) - 1); }, ID_PitchDown);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_speed->setPitch(std::round(m_speed->pitch()) + 1); }, ID_PitchUp);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { selectTab(0); }, ID_TabPractice);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { selectTab(1); }, ID_TabStems);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { showShortcuts(); }, ID_Shortcuts);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) {
        // UserGuide.html sits next to riffrider.exe in the package (in a build tree: the source's packaging folder).
        const wxString dir = wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath();
        for (const wxString& rel : {wxString("UserGuide.html"), wxString("../packaging/UserGuide.html")}) {
            wxFileName f(dir + wxFileName::GetPathSeparator() + rel);
            f.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
            if (f.FileExists()) { wxLaunchDefaultBrowser(wxFileName::FileNameToURL(f)); return; }
        }
        wxMessageBox("The user guide (UserGuide.html) is missing from the RiffRider folder.", "RiffRider",
                     wxOK | wxICON_INFORMATION, this);
    }, ID_UserGuide);
    Bind(wxEVT_MENU, [](wxCommandEvent&) {
        wxAboutDialogInfo info;
        info.SetName("RiffRider");
        info.SetVersion(RIFFRIDER_VERSION);
        info.SetDescription("Waveform, loops, slow-down, stems.");
        wxAboutBox(info);
    }, wxID_ABOUT);
}

void MainFrame::onCharHook(wxKeyEvent& e)
{
    // Round 8: Alt+Up / Alt+Down switch songs from anywhere (also while a text field has the focus).
    if (e.AltDown() && !e.ControlDown() && !e.ShiftDown() && (e.GetKeyCode() == WXK_UP || e.GetKeyCode() == WXK_DOWN)) {
        if (m_library) m_library->switchBy(e.GetKeyCode() == WXK_UP ? -1 : 1);
        return;
    }
    if (TypingInto(wxWindow::FindFocus())) { e.Skip(); return; }
    const int k = e.GetKeyCode();
    const bool ctrl = e.ControlDown() || e.CmdDown(), alt = e.AltDown(), shift = e.ShiftDown();
    if (ctrl || alt) { e.Skip(); return; }
    wxCommandEvent none;
    switch (k) {
    case WXK_SPACE: if (!shift) { togglePlay(); return; } break;
    case ',': case '<': ProcessCommand(shift || k == '<' ? ID_PitchDown : ID_Slower); return;
    case '.': case '>': ProcessCommand(shift || k == '>' ? ID_PitchUp : ID_Faster); return;
    case '/': case '?': if (shift || k == '?') showShortcuts(); else m_speed->setSpeed(1.0); return;
    case WXK_F1: showShortcuts(); return;
    case 'L': case 'R':
        // Mute the left / right channel (Shift+L / Shift+R), on either tab
        if (shift && m_practice && m_practice->waveform()) { m_practice->waveform()->toggleChannelMute(k == 'L' ? 0 : 1); return; }
        break;
    case 'I': case 'i':
        // Isolate solo panel (Practice tab): open = on, close = off.
        if (!shift && m_book->GetSelection() == 0) { m_practice->toggleIsolate(); return; }
        break;
    case 'G': case 'g':
        // Guitar focus from the Practice tab too (the Stems tab handles G itself).
        if (!shift && m_book->GetSelection() == 0 && m_stems->guitarReady()) { m_stems->cycleFocus(); m_practice->tick(); return; }
        break;
    default: break;
    }
    e.Skip();
}

void MainFrame::onOpen(wxCommandEvent&)
{
    wxFileDialog dlg(this, "Open audio file", "", "",
                     "Audio files|*.mp3;*.wav;*.flac;*.ogg;*.m4a;*.aac;*.opus;*.aif;*.aiff;*.wma|All files|*.*",
                     wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (dlg.ShowModal() == wxID_OK) loadFile(dlg.GetPath());
}

bool MainFrame::loadFile(const wxString& path)
{
    // Round 8: through the song list. The song on screen is not discarded: its edits and their
    // history stay in memory (the list marks it "edited") until you save them or close the app.
    return m_library && m_library->open(path);
}

void MainFrame::updateSongInfo()
{
    auto& app = AppContext::Get();
    if (!app.track()) { m_top->setSong("", ""); m_speed->setSongTempo(0); return; }
    const wxFileName fn(wxString::FromUTF8(app.trackPath()));
    wxString meta = Duration(app.track()->durationSeconds());
    LoopControls* lc = m_practice ? m_practice->loopControls() : nullptr;
    if (lc && lc->analysisReady() && lc->analysis().bpm > 0) {
        meta += wxString::Format(wxString::FromUTF8("  \xC2\xB7  %.0f BPM  \xC2\xB7  %d/4  \xC2\xB7  %zu bars"), lc->analysis().bpm,
                                 lc->analysis().beatsPerBar, lc->bars().size());
        m_metaHasTempo = true;
        m_speed->setSongTempo(lc->analysis().bpm);
    } else if (lc && !lc->analysisReady()) {
        meta += wxString::FromUTF8("  \xC2\xB7  detecting tempo...");
        m_speed->setSongTempo(0);   // round 8: not the previous song's tempo after a switch
    }
    if (lc && lc->analysisReady()) m_metaHasTempo = true;
    if (!fn.GetExt().empty()) meta += wxString::FromUTF8("  \xC2\xB7  ") + fn.GetExt().Upper();
    // Unsaved waveform edits (edit piece): "*" on the name (as desktop audio editors mark a modified file) and in the title bar.
    const bool edited = m_editor && m_editor->modified();
    wxString name = app.trackPath().empty() ? wxString("Untitled") : fn.GetName();
    // Round 8: the song list's name for it ("AlbumDB - Diva" for .../AlbumDB - Diva/mixture.wav next to other mixtures)
    if (m_library && m_library->current() >= 0) name = m_library->songs()[size_t(m_library->current())].title;
    if (edited) meta += wxString::FromUTF8("  \xC2\xB7  EDITED, NOT SAVED");
    // Focus mode (the song list put away): where this song is in the list.
    if (m_focus && m_library && m_library->current() >= 0 && m_library->songs().size() > 1)
        meta = wxString::Format(wxString::FromUTF8("Song %d of %zu  \xC2\xB7  "), m_library->current() + 1, m_library->songs().size()) + meta;
    m_top->setSong(edited ? name + " *" : name, meta);
    const wxString title = (edited ? "*" : "") + (app.trackPath().empty() ? wxString("Untitled") : fn.GetFullName()) + " - RiffRider";
    // Round 13: under the song-switch curtain the title bar (not covered: the system draws it) keeps the old song's
    // name until the curtain comes down with the new song.
    if (overlay::Covered()) m_heldTitle = title;
    else if (GetTitle() != title) SetTitle(title);
}

bool MainFrame::selectTab(const wxString& name)
{
    for (size_t i = 0; i < m_book->GetPageCount(); ++i) {
        if (m_book->GetPageText(i).IsSameAs(name, false)) { selectTab(int(i)); return true; }
    }
    return false;
}

void MainFrame::selectTab(int index)
{
    if (index < 0 || index >= int(m_book->GetPageCount())) return;
    m_book->SetSelection(size_t(index));
    m_top->setTab(index);
    updateAutoRail();
}

void MainFrame::togglePlay() { m_practice->togglePlay(); }

void MainFrame::stop()
{
    // Stop returns to the loop start when a loop is on (the natural "again from the top").
    LoopControls* lc = m_practice->loopControls();
    m_practice->stop();
    if (lc->enabled() && lc->hasRegion()) AppContext::Get().engine().seek(lc->loopA());
}

void MainFrame::showShortcuts() { ui::ShowShortcuts(this); }

void MainFrame::onTimer(wxTimerEvent&)
{
    if (++m_ticks % 8 == 0) updateAutoRail();   // the Isolate panel opened / closed, the strip changed width
    m_practice->tick();
    auto& app = AppContext::Get();
    auto& e = app.engine();
    LoopControls* lc = m_practice->loopControls();
    const bool has = bool(app.track());
    m_transport->update(has, e.isPlaying(), e.positionSeconds(), FramesToSeconds(e.length(), e.sampleRate()),
                        lc->enabled(), lc->hasRegion() || lc->analysisReady());
    m_transport->setLoopTip(lc->loopButtonTip());   // round 9 loop-feel i4: what a click on Loop does now
    if (has && !m_metaHasTempo && lc->analysisReady()) updateSongInfo();

    // Stems tab badge: live separation progress, or the stem count once they are ready.
    wxString badge;
    ui::Rgb badgeColor = ui::pal::accent;
    if (m_stems->phase() == StemsPanel::Phase::Separating) {
        // round 12 iteration 3: rounded as the Isolate card rounds it (it truncated: 16 % next to the card's 17 %)
        badge = wxString::Format("%d%%", int(std::lround(m_stems->separationProgress() * 100.0)));
        // round 13 iteration 3: while the model is prepared the Focus card shows no percent; neither does the badge
        if (m_stems->separationStage().rfind("Preparing", 0) == 0) badge = wxString::FromUTF8("\xE2\x80\xA6");
        badgeColor = ui::pal::loop;
    } else if (m_stems->phase() == StemsPanel::Phase::Ready && m_stems->mixer()) {
        badge = wxString::Format("%d", m_stems->mixer()->stemCount());
    }
    m_top->setTabBadge(1, badge, badgeColor);
}

} // namespace rm
