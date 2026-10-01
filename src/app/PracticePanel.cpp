#include "app/PracticePanel.h"
#include "app/AppContext.h"
#include "loop/LoopControls.h"
#include "stretch/SpeedControl.h"
#include "ui/Shell.h"
#include "ui/Theme.h"
#include "waveform/WaveformPanel.h"

#include <wx/sizer.h>

namespace rm {

PracticePanel::PracticePanel(wxWindow* parent) : wxPanel(parent)
{
    SetBackgroundColour(ui::C(ui::pal::bg0));
    auto& app = AppContext::Get();
    m_wave = new WaveformPanel(this);
    // LoopControls must be a direct child (it creates the lane and side panel as siblings).
    m_loop = new LoopControls(this, m_wave);
    m_empty = new ui::EmptyState(this);
    m_empty->onOpen = [this] { if (onOpenRequest) onOpenRequest(); };

    const int pad = FromDIP(ui::sp::l);
    auto* content = new wxBoxSizer(wxVERTICAL);
    // Loop toolbar (loop toggle, A-B readout, snap, loop menu).
    content->Add(m_loop, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
    content->AddSpacer(FromDIP(10));
    // Loop piece: bar/section lane directly above the waveform (shared x axis), sections panel at the right.
    auto* waveCol = new wxBoxSizer(wxVERTICAL);
    waveCol->Add(m_loop->lane(), 0, wxEXPAND);
    waveCol->Add(m_wave, 1, wxEXPAND);
    auto* body = new wxBoxSizer(wxHORIZONTAL);
    body->Add(waveCol, 1, wxEXPAND);
    body->AddSpacer(pad);
    body->Add(m_loop->sidePanel(), 0, wxEXPAND);
    content->Add(body, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
    m_content = content;

    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(content, 1, wxEXPAND);
    s->Add(m_empty, 1, wxEXPAND);
    SetSizer(s);

    m_wave->onSeek = [](int64_t f) { AppContext::Get().engine().seek(f); };

    app.addTrackListener([this](const AudioDataPtr& audio, const std::string&) {
        m_wave->setAudio(audio);
        showEmpty(!audio);
        tick();
    });
    showEmpty(true);
}

void PracticePanel::showEmpty(bool empty)
{
    GetSizer()->Show(m_content, !empty, true);
    GetSizer()->Show(m_empty, empty);
    Layout();
}

void PracticePanel::togglePlay()
{
    auto& e = AppContext::Get().engine();
    if (!AppContext::Get().track()) return;
    if (e.isPlaying()) e.pause();
    else {
        if (e.position() >= e.length()) e.seek(0);
        e.play();
    }
    tick();
}

void PracticePanel::stop()
{
    AppContext::Get().engine().stop();
    tick();
}

void PracticePanel::tick()
{
    m_wave->setPlayhead(AppContext::Get().engine().position());
}

} // namespace rm
