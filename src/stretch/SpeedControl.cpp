#include "stretch/SpeedControl.h"
#include "app/AppContext.h"
#include "stretch/TimeStretch.h"

#include <wx/button.h>
#include <wx/menu.h>
#include <wx/sizer.h>
#include <wx/slider.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>

namespace rm {

namespace {
constexpr int kMinPct = int(kMinSpeed * 100 + 0.5);    // 25
constexpr int kMaxPct = int(kMaxSpeed * 100 + 0.5);    // 200
constexpr int kPresets[] = {25, 40, 50, 60, 70, 75, 80, 85, 90, 100, 110, 125, 150, 200};
} // namespace

SpeedControl::SpeedControl(wxWindow* parent) : wxPanel(parent)
{
    const int gap = FromDIP(4);
    auto* s = new wxBoxSizer(wxHORIZONTAL);

    s->Add(new wxStaticText(this, wxID_ANY, "Speed"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, gap);
    m_slider = new wxSlider(this, wxID_ANY, 100, kMinPct, kMaxPct, wxDefaultPosition, FromDIP(wxSize(150, -1)));
    m_slider->SetLineSize(1);
    m_slider->SetPageSize(5);
    s->Add(m_slider, 0, wxALIGN_CENTER_VERTICAL);
    m_percent = new wxSpinCtrl(this, wxID_ANY, "100", wxDefaultPosition, FromDIP(wxSize(62, -1)),
                               wxSP_ARROW_KEYS | wxALIGN_RIGHT | wxTE_PROCESS_ENTER, kMinPct, kMaxPct, 100);
    s->Add(m_percent, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    s->Add(new wxStaticText(this, wxID_ANY, "%"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(2));
    m_presets = new wxButton(this, wxID_ANY, wxString::FromUTF8("\xE2\x96\xBE"), wxDefaultPosition,
                             FromDIP(wxSize(24, -1)), wxBU_EXACTFIT);
    m_presets->SetToolTip("Speed presets");
    s->Add(m_presets, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);

    s->Add(new wxStaticText(this, wxID_ANY, "Pitch"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, gap * 3);
    s->GetItem(s->GetItemCount() - 1)->SetBorder(gap);
    m_semis = new wxSpinCtrl(this, wxID_ANY, "0", wxDefaultPosition, FromDIP(wxSize(52, -1)),
                             wxSP_ARROW_KEYS | wxALIGN_RIGHT | wxTE_PROCESS_ENTER,
                             -int(kMaxPitchSemitones), int(kMaxPitchSemitones), 0);
    m_semis->SetToolTip("Pitch shift in semitones (independent of speed)");
    s->Add(m_semis, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(new wxStaticText(this, wxID_ANY, "st"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(2));
    m_cents = new wxSpinCtrl(this, wxID_ANY, "0", wxDefaultPosition, FromDIP(wxSize(52, -1)),
                             wxSP_ARROW_KEYS | wxALIGN_RIGHT | wxTE_PROCESS_ENTER, -50, 50, 0);
    m_cents->SetToolTip("Fine tuning in cents (e.g. to match a detuned recording)");
    s->Add(m_cents, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    s->Add(new wxStaticText(this, wxID_ANY, "ct"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(2));
    m_reset = new wxButton(this, wxID_ANY, "Reset", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    m_reset->SetToolTip("Back to 100 % speed, original pitch");
    s->Add(m_reset, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap * 2);
    SetSizer(s);

    m_slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { applySpeedPercent(m_slider->GetValue()); });
    m_percent->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { applySpeedPercent(m_percent->GetValue()); });
    m_percent->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { applySpeedPercent(m_percent->GetValue()); });
    m_presets->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showPresets(); });
    m_semis->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { applyPitchFromUi(); });
    m_semis->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { applyPitchFromUi(); });
    m_cents->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { applyPitchFromUi(); });
    m_cents->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { applyPitchFromUi(); });
    m_reset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setSpeed(1.0); setPitch(0.0); });
    updateTooltips();
}

void SpeedControl::applySpeedPercent(int pct)
{
    pct = std::clamp(pct, kMinPct, kMaxPct);
    if (m_slider->GetValue() != pct) m_slider->SetValue(pct);
    if (m_percent->GetValue() != pct) m_percent->SetValue(pct);
    AppContext::Get().engine().setSpeed(pct / 100.0);
    updateTooltips();
}

void SpeedControl::setSpeed(double speed)
{
    speed = std::clamp(speed, kMinSpeed, kMaxSpeed);
    const int pct = int(std::lround(speed * 100));
    m_slider->SetValue(pct);
    m_percent->SetValue(pct);
    // Keep the exact value (e.g. 0.333) for the engine; the UI shows whole percent.
    AppContext::Get().engine().setSpeed(speed);
    updateTooltips();
}

double SpeedControl::speed() const { return AppContext::Get().engine().speed(); }

void SpeedControl::setPitch(double semitones)
{
    semitones = std::clamp(semitones, -kMaxPitchSemitones, kMaxPitchSemitones);
    const long totalCents = std::lround(semitones * 100.0);
    const int st = int(std::lround(totalCents / 100.0));
    const int ct = int(totalCents - st * 100L);
    m_semis->SetValue(st);
    m_cents->SetValue(ct);
    if (auto* rb = AsRubberBand(AppContext::Get().engine().timeStretch())) rb->setPitchSemitones(semitones);
    updateTooltips();
}

double SpeedControl::pitch() const
{
    if (auto* rb = AsRubberBand(AppContext::Get().engine().timeStretch())) return rb->pitchSemitones();
    return 0.0;
}

void SpeedControl::applyPitchFromUi()
{
    const double semis = m_semis->GetValue() + m_cents->GetValue() / 100.0;
    if (auto* rb = AsRubberBand(AppContext::Get().engine().timeStretch())) rb->setPitchSemitones(semis);
    updateTooltips();
}

void SpeedControl::showPresets()
{
    wxMenu menu;
    const int cur = m_slider->GetValue();
    for (int p : kPresets) {
        auto* item = menu.AppendCheckItem(wxID_ANY, wxString::Format("%d %%", p));
        item->Check(p == cur);
        menu.Bind(wxEVT_MENU, [this, p](wxCommandEvent&) { applySpeedPercent(p); }, item->GetId());
    }
    PopupMenu(&menu, m_presets->GetPosition() + wxPoint(0, m_presets->GetSize().y));
}

void SpeedControl::updateTooltips()
{
    auto& ts = AppContext::Get().engine().timeStretch();
    wxString tip = wxString::Format("Playback speed %d %%, pitch preserved", m_slider->GetValue());
    if (auto* rb = AsRubberBand(ts))
        tip += wxString::Format("\nRubber Band R3 (finer), real-time, transient restore; latency %.0f ms", rb->latencyMs());
    else
        tip += wxString::Format("\nStretcher: %s", ts.name());
    m_slider->SetToolTip(tip);
    m_percent->SetToolTip(tip);
    const bool pitchOk = AsRubberBand(ts) != nullptr;
    m_semis->Enable(pitchOk);
    m_cents->Enable(pitchOk);
}

} // namespace rm
