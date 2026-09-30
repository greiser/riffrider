#include "app/MainFrame.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "stems/StemsPanel.h"

#include <wx/aboutdlg.h>
#include <wx/dnd.h>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/stopwatch.h>
#include <wx/utils.h>

namespace rm {
namespace {

enum { ID_PlayPause = wxID_HIGHEST + 1, ID_Stop };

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

} // namespace

MainFrame::MainFrame()
    : wxFrame(nullptr, wxID_ANY, "RiffMaster", wxDefaultPosition, wxDefaultSize), m_timer(this)
{
    SetMinSize(FromDIP(wxSize(720, 420)));
    buildMenu();
    CreateStatusBar();
    SetStatusText("Ready");

    auto* root = new wxPanel(this);
    m_book = new wxNotebook(root, wxID_ANY);
    m_practice = new PracticePanel(m_book);
    m_stems = new StemsPanel(m_book);
    m_book->AddPage(m_practice, "Practice", true);
    m_book->AddPage(m_stems, "Stems");
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(m_book, 1, wxEXPAND);
    root->SetSizer(s);

    SetDropTarget(new DropTarget(this));
    SetClientSize(FromDIP(wxSize(1280, 720)));

    Bind(wxEVT_TIMER, &MainFrame::onTimer, this);
    m_timer.Start(33);
}

MainFrame::~MainFrame() { m_timer.Stop(); }

void MainFrame::buildMenu()
{
    auto* file = new wxMenu;
    file->Append(wxID_OPEN, "&Open...\tCtrl+O");
    file->AppendSeparator();
    file->Append(wxID_EXIT, "E&xit");
    auto* play = new wxMenu;
    play->Append(ID_PlayPause, "&Play / Pause\tSpace");
    play->Append(ID_Stop, "&Stop");
    auto* help = new wxMenu;
    help->Append(wxID_ABOUT, "&About RiffMaster");
    auto* bar = new wxMenuBar;
    bar->Append(file, "&File");
    bar->Append(play, "&Playback");
    bar->Append(help, "&Help");
    SetMenuBar(bar);

    Bind(wxEVT_MENU, &MainFrame::onOpen, this, wxID_OPEN);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { Close(); }, wxID_EXIT);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_practice->togglePlay(); }, ID_PlayPause);
    Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_practice->stop(); }, ID_Stop);
    Bind(wxEVT_MENU, [](wxCommandEvent&) {
        wxAboutDialogInfo info;
        info.SetName("RiffMaster");
        info.SetVersion(RIFFMASTER_VERSION);
        info.SetDescription("Learn songs by ear: waveform, loops, slow-down, stems.");
        wxAboutBox(info);
    }, wxID_ABOUT);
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
    wxBusyCursor busy;
    SetStatusText("Loading " + path + " ...");
    wxStopWatch sw;
    DecodeResult r = DecodeAudioFile(path.utf8_string());
    if (!r.audio) {
        Log("load failed: %s: %s", path.utf8_str().data(), r.error.c_str());
        SetStatusText("Failed to load file");
        if (!m_quiet) wxMessageBox("Could not load\n" + path + "\n\n" + wxString::FromUTF8(r.error), "RiffMaster", wxOK | wxICON_ERROR, this);
        return false;
    }
    AppContext::Get().setTrack(r.audio, path.utf8_string());
    const double secs = r.audio->durationSeconds();
    Log("loaded %s: %.2f s, %lld frames%s, decode %ld ms", path.utf8_str().data(), secs,
        static_cast<long long>(r.audio->frames()), r.usedFfmpeg ? " (ffmpeg)" : "", sw.Time());
    SetTitle(wxFileName(path).GetFullName() + " - RiffMaster");
    SetStatusText(wxString::Format("Loaded %s (%d:%02d)", wxFileName(path).GetFullName(), int(secs) / 60, int(secs) % 60));
    return true;
}

bool MainFrame::selectTab(const wxString& name)
{
    for (size_t i = 0; i < m_book->GetPageCount(); ++i) {
        if (m_book->GetPageText(i).IsSameAs(name, false)) { m_book->SetSelection(i); return true; }
    }
    return false;
}

void MainFrame::onTimer(wxTimerEvent&) { m_practice->tick(); }

} // namespace rm
