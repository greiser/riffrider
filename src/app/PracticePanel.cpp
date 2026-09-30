#include "app/PracticePanel.h"
#include "app/AppContext.h"
#include "loop/LoopControls.h"
#include "stretch/SpeedControl.h"
#include "waveform/WaveformPanel.h"

#include <wx/button.h>
#include <wx/filename.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace rm {
namespace {
wxString Clock(double s)
{
    if (s < 0) s = 0;
    const int m = int(s / 60);
    return wxString::Format("%d:%04.1f", m, s - m * 60);
}
} // namespace

PracticePanel::PracticePanel(wxWindow* parent) : wxPanel(parent)
{
    auto& app = AppContext::Get();
    m_wave = new WaveformPanel(this);

    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    auto* open = new wxButton(this, wxID_OPEN, "Open...");
    m_play = new wxButton(this, wxID_ANY, "Play");
    m_stop = new wxButton(this, wxID_STOP, "Stop");
    m_time = new wxStaticText(this, wxID_ANY, "0:00.0 / 0:00.0", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
    m_time->SetFont(wxFont(wxFontInfo(11).Family(wxFONTFAMILY_TELETYPE)));
    m_time->SetMinSize(wxSize(m_time->GetTextExtent("00:00.0 / 00:00.0 ").x, -1));
    m_speed = new SpeedControl(this);
    m_loop = new LoopControls(this, m_wave);

    const int gap = FromDIP(6);
    bar->Add(open, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap * 2);
    bar->Add(m_play, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    bar->Add(m_stop, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap * 2);
    bar->Add(m_time, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap * 3);
    bar->Add(m_speed, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap * 3);
    bar->Add(m_loop, 0, wxALIGN_CENTER_VERTICAL);

    m_title = new wxStaticText(this, wxID_ANY, "No file loaded");
    m_title->SetFont(m_title->GetFont().Bold());

    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(bar, 0, wxEXPAND | wxALL, gap);
    s->Add(m_title, 0, wxLEFT | wxRIGHT | wxBOTTOM, gap);
    // Loop piece: bar/section lane above the waveform, sections panel at the right.
    auto* waveCol = new wxBoxSizer(wxVERTICAL);
    waveCol->Add(m_loop->lane(), 0, wxEXPAND);
    waveCol->Add(m_wave, 1, wxEXPAND);
    auto* body = new wxBoxSizer(wxHORIZONTAL);
    body->Add(waveCol, 1, wxEXPAND);
    body->Add(m_loop->sidePanel(), 0, wxEXPAND | wxLEFT, gap);
    s->Add(body, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, gap);
    SetSizer(s);

    // The Open button is handled by the frame's File>Open handler.
    open->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxCommandEvent ev(wxEVT_MENU, wxID_OPEN);
        wxPostEvent(wxGetTopLevelParent(this), ev);
    });
    m_play->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { togglePlay(); });
    m_stop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { stop(); });
    m_wave->onSeek = [](int64_t f) { AppContext::Get().engine().seek(f); };

    app.addTrackListener([this](const AudioDataPtr& audio, const std::string& path) {
        m_wave->setAudio(audio);
        m_title->SetLabel(audio ? wxFileName(wxString::FromUTF8(path)).GetFullName() : wxString("No file loaded"));
        tick();
        Layout();
    });
}

void PracticePanel::togglePlay()
{
    auto& e = AppContext::Get().engine();
    if (e.isPlaying()) e.pause(); else e.play();
    tick();
}

void PracticePanel::stop()
{
    AppContext::Get().engine().stop();
    tick();
}

void PracticePanel::tick()
{
    auto& e = AppContext::Get().engine();
    const bool playing = e.isPlaying();
    if (playing != m_wasPlaying || m_play->GetLabel().empty()) {
        m_play->SetLabel(playing ? "Pause" : "Play");
        m_wasPlaying = playing;
    }
    m_wave->setPlayhead(e.position());
    const wxString t = Clock(e.positionSeconds()) + " / " + Clock(FramesToSeconds(e.length(), e.sampleRate()));
    if (m_time->GetLabel() != t) m_time->SetLabel(t);
}

} // namespace rm
