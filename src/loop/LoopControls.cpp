#include "loop/LoopControls.h"
#include "app/AppContext.h"
#include "waveform/WaveformPanel.h"

#include <wx/checkbox.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace rm {

LoopControls::LoopControls(wxWindow* parent, WaveformPanel* waveform)
    : wxPanel(parent), m_ctrl(std::make_shared<ABLoopController>()), m_wave(waveform)
{
    auto* s = new wxBoxSizer(wxHORIZONTAL);
    m_check = new wxCheckBox(this, wxID_ANY, "Loop");
    m_check->SetToolTip("Drag on the waveform to select a loop region");
    s->Add(m_check, 0, wxALIGN_CENTER_VERTICAL);
    m_label = new wxStaticText(this, wxID_ANY, "no region", wxDefaultPosition, FromDIP(wxSize(130, -1)));
    s->Add(m_label, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    SetSizer(s);

    AppContext::Get().engine().setLoopController(m_ctrl);
    m_check->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { m_ctrl->setEnabled(m_check->GetValue()); sync(); });
    m_wave->onRangeSelected = [this](int64_t a, int64_t b) { setRegion(a, b, true); };
    AppContext::Get().addTrackListener([this](const AudioDataPtr&, const std::string&) { clear(); });
}

void LoopControls::setRegion(int64_t a, int64_t b, bool enable)
{
    m_ctrl->setRegion(a, b);
    m_ctrl->setEnabled(enable);
    m_check->SetValue(enable);
    sync();
}

void LoopControls::clear() { setRegion(0, 0, false); }

void LoopControls::sync()
{
    const int64_t a = m_ctrl->start(), b = m_ctrl->end();
    if (b > a)
        m_label->SetLabel(wxString::Format("%.2fs - %.2fs", FramesToSeconds(a), FramesToSeconds(b)));
    else
        m_label->SetLabel("no region");
    m_wave->setLoopOverlay(a, b, m_ctrl->enabled());
}

} // namespace rm
