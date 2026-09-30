#include "stretch/SpeedControl.h"
#include "app/AppContext.h"

#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/stattext.h>

#include <cmath>
#include <cstring>

namespace rm {

SpeedControl::SpeedControl(wxWindow* parent) : wxPanel(parent)
{
    auto* s = new wxBoxSizer(wxHORIZONTAL);
    s->Add(new wxStaticText(this, wxID_ANY, "Speed"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    m_slider = new wxSlider(this, wxID_ANY, 100, 25, 150, wxDefaultPosition, FromDIP(wxSize(160, -1)));
    s->Add(m_slider, 0, wxALIGN_CENTER_VERTICAL);
    m_label = new wxStaticText(this, wxID_ANY, "100%", wxDefaultPosition, FromDIP(wxSize(44, -1)));
    s->Add(m_label, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    SetSizer(s);
    m_slider->Bind(wxEVT_SLIDER, &SpeedControl::onSlider, this);
    if (std::strcmp(AppContext::Get().engine().timeStretch().name(), "passthrough") == 0)
        m_slider->SetToolTip("Placeholder: pitch-preserving time-stretch not implemented yet");
}

void SpeedControl::onSlider(wxCommandEvent&)
{
    AppContext::Get().engine().setSpeed(m_slider->GetValue() / 100.0);
    updateLabel();
}

void SpeedControl::setSpeed(double speed)
{
    m_slider->SetValue(int(std::lround(speed * 100)));
    AppContext::Get().engine().setSpeed(speed);
    updateLabel();
}

double SpeedControl::speed() const { return m_slider->GetValue() / 100.0; }

void SpeedControl::updateLabel() { m_label->SetLabel(wxString::Format("%d%%", m_slider->GetValue())); }

} // namespace rm
