#include "app/MainFrame.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "countin/CountInControls.h"
#include "edit/EditController.h"
#include "edit/Editor.h"
#include "loop/LoopControls.h"
#include "stems/StemsPanel.h"
#include "stretch/SpeedControl.h"
#include "stretch/TimeStretch.h"
#include "ui/Shell.h"
#include "ui/Theme.h"

#include <wx/aboutdlg.h>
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
#include <wx/stopwatch.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>

namespace rm {
namespace {

enum {
    ID_PlayPause = wxID_HIGHEST + 1, ID_Stop, ID_Slower, ID_Faster, ID_NormalSpeed, ID_PitchDown, ID_PitchUp,
    ID_TabPractice, ID_TabStems, ID_Shortcuts, ID_CountIn, ID_CountInSettings,
};

class DropTarget : public wxFileDropTarget {
public:
    explicit DropTarget(MainFrame* f) : m_frame(f) {}
    bool OnDropFiles(wxCoord, wxCoord, const wxArrayString& files) override
    {
        if (files.empty()) return false;
        const wxString f = files[0];
        m_frame->CallAfter([fr = m_frame, f] { fr->loadFile(f); });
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

    auto* root = new wxPanel(this);
    root->SetBackgroundColour(ui::C(ui::pal::bg0));
    m_top = new ui::TopBar(root);
    m_book = new wxSimplebook(root, wxID_ANY);
    m_book->SetBackgroundColour(ui::C(ui::pal::bg0));
    m_transport = new ui::TransportBar(root);
    m_speed = new SpeedControl(m_transport);
    m_transport->setRightControl(m_speed);

    m_practice = new PracticePanel(m_book);
    m_practice->setSpeedControl(m_speed);
    m_stems = new StemsPanel(m_book);
    m_book->AddPage(m_practice, "Practice", true);
    m_book->AddPage(m_stems, "Stems");

    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(m_top, 0, wxEXPAND);
    s->Add(m_book, 1, wxEXPAND);
    s->Add(m_transport, 0, wxEXPAND);
    root->SetSizer(s);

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

    AppContext::Get().addTrackListener([this](const AudioDataPtr&, const std::string&) {
        m_metaHasTempo = false;
        updateSongInfo();
    });
    AppContext::Get().addEditListener([this](const AudioDataPtr&, const AppContext::TrackEdit&) { updateSongInfo(); }, "title");

    // Waveform editing (edit piece): document + history, then its toolbar, menus and dialogs.
    m_editor = new Editor(this, m_practice, m_stems);
    m_editUi = new EditController(this, m_editor);
    m_editUi->populateMenus(GetMenuBar());
    updateSongInfo();

    SetDropTarget(new DropTarget(this));
    SetClientSize(FromDIP(wxSize(1440, 860)));

    Bind(wxEVT_CHAR_HOOK, &MainFrame::onCharHook, this);
    Bind(wxEVT_TIMER, &MainFrame::onTimer, this);
    m_timer.Start(33);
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
    play->Append(ID_Slower, "S&lower 5 %  (,)");
    play->Append(ID_Faster, "&Faster 5 %  (.)");
    play->Append(ID_NormalSpeed, "&Normal speed  (/)");
    play->AppendSeparator();
    play->Append(ID_PitchDown, "Pitch &down a semitone  (Shift+,)");
    play->Append(ID_PitchUp, "Pitch &up a semitone  (Shift+.)");
    auto* view = new wxMenu;
    view->Append(ID_TabPractice, "&Practice\tCtrl+1");
    view->Append(ID_TabStems, "&Stems\tCtrl+2");
    auto* help = new wxMenu;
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
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { togglePlay(); }, ID_PlayPause);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { stop(); }, ID_Stop);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_countIn) m_countIn->toggle(); }, ID_CountIn);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { if (m_countIn) m_countIn->showSettings(m_transport->countInButton()); }, ID_CountInSettings);
    Bind(wxEVT_MENU, [speedBy](wxCommandEvent&) { speedBy(-5); }, ID_Slower);
    Bind(wxEVT_MENU, [speedBy](wxCommandEvent&) { speedBy(5); }, ID_Faster);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_speed->setSpeed(1.0); }, ID_NormalSpeed);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_speed->setPitch(std::round(m_speed->pitch()) - 1); }, ID_PitchDown);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_speed->setPitch(std::round(m_speed->pitch()) + 1); }, ID_PitchUp);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { selectTab(0); }, ID_TabPractice);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { selectTab(1); }, ID_TabStems);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { showShortcuts(); }, ID_Shortcuts);
    Bind(wxEVT_MENU, [](wxCommandEvent&) {
        wxAboutDialogInfo info;
        info.SetName("RiffRider");
        info.SetVersion(RIFFRIDER_VERSION);
        info.SetDescription("Learn songs by ear: waveform, loops, slow-down, stems.");
        wxAboutBox(info);
    }, wxID_ABOUT);
}

void MainFrame::onCharHook(wxKeyEvent& e)
{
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
    if (m_editUi && !m_editUi->confirmDiscard("opening another song")) return false;
    wxBusyCursor busy;
    m_top->setSong(wxFileName(path).GetName(), "Loading...");
    m_top->Update();
    wxStopWatch sw;
    DecodeResult r = DecodeAudioFile(path.utf8_string());
    if (!r.audio) {
        Log("load failed: %s: %s", path.utf8_str().data(), r.error.c_str());
        updateSongInfo();
        if (!m_quiet) wxMessageBox("Could not load\n" + path + "\n\n" + wxString::FromUTF8(r.error), "RiffRider", wxOK | wxICON_ERROR, this);
        return false;
    }
    AppContext::Get().setTrack(r.audio, path.utf8_string());
    const double secs = r.audio->durationSeconds();
    Log("loaded %s: %.2f s, %lld frames%s, decode %ld ms", path.utf8_str().data(), secs,
        static_cast<long long>(r.audio->frames()), r.usedFfmpeg ? " (ffmpeg)" : "", sw.Time());
    SetTitle(wxFileName(path).GetFullName() + " - RiffRider");
    return true;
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
    }
    if (lc && lc->analysisReady()) m_metaHasTempo = true;
    if (!fn.GetExt().empty()) meta += wxString::FromUTF8("  \xC2\xB7  ") + fn.GetExt().Upper();
    // Unsaved waveform edits (edit piece): "*" on the name (as desktop audio editors mark a modified file) and in the title bar.
    const bool edited = m_editor && m_editor->modified();
    const wxString name = app.trackPath().empty() ? wxString("Untitled") : fn.GetName();
    if (edited) meta += wxString::FromUTF8("  \xC2\xB7  EDITED, NOT SAVED");
    m_top->setSong(edited ? name + " *" : name, meta);
    const wxString title = (edited ? "*" : "") + (app.trackPath().empty() ? wxString("Untitled") : fn.GetFullName()) + " - RiffRider";
    if (GetTitle() != title) SetTitle(title);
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
    m_practice->tick();
    auto& app = AppContext::Get();
    auto& e = app.engine();
    LoopControls* lc = m_practice->loopControls();
    const bool has = bool(app.track());
    m_transport->update(has, e.isPlaying(), e.positionSeconds(), FramesToSeconds(e.length(), e.sampleRate()),
                        lc->enabled(), lc->hasRegion() || lc->analysisReady());
    if (has && !m_metaHasTempo && lc->analysisReady()) updateSongInfo();

    // Stems tab badge: live separation progress, or the stem count once they are ready.
    wxString badge;
    ui::Rgb badgeColor = ui::pal::accent;
    if (m_stems->phase() == StemsPanel::Phase::Separating) {
        badge = wxString::Format("%d%%", int(m_stems->separationProgress() * 100));
        badgeColor = ui::pal::loop;
    } else if (m_stems->phase() == StemsPanel::Phase::Ready && m_stems->mixer()) {
        badge = wxString::Format("%d", m_stems->mixer()->stemCount());
    }
    m_top->setTabBadge(1, badge, badgeColor);
}

} // namespace rm
