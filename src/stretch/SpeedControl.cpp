#include "stretch/SpeedControl.h"
#include "app/AppContext.h"
#include "stretch/TimeStretch.h"
#include "ui/Widgets.h"

#include <wx/sizer.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace rm {

namespace {
constexpr int kMinPct = int(kMinSpeed * 100 + 0.5);    // 25
constexpr int kMaxPct = int(kMaxSpeed * 100 + 0.5);    // 200
constexpr int kPresets[] = {50, 60, 70, 75, 80, 85, 90, 100, 110, 125, 150, 200};
constexpr int kMaxCents = 50;

ui::Button* SmallIcon(wxWindow* parent, ui::Icon icon, const wxString& tip)
{
    auto* b = new ui::Button(parent, wxID_ANY, "", icon, ui::Button::Kind::Ghost);
    b->setHeight(parent->FromDIP(30));
    b->setIconSize(parent->FromDIP(14));
    b->SetToolTip(tip);
    return b;
}

wxString U(const char* s) { return wxString::FromUTF8(s); }

// "+1 st  +32 c": both units always visible, so a cents-only retune (A=432 recordings) reads as clearly as a
// half-step one (E-flat tuning).
wxString PitchLabel(int semis, int cents)
{
    const wxString st = semis == 0 ? wxString("0 st") : wxString::Format("%+d st", semis);
    const wxString ct = cents == 0 ? U("0 \xC2\xA2") : wxString::Format(U("%+d \xC2\xA2"), cents);
    return st + "  " + ct;
}

// What the shift means for a guitar player, as a short caption.
wxString TuningHint(int semis, int cents)
{
    static const char* kDown[] = {"", "E\xE2\x99\xAD", "D", "C\xE2\x99\xAF", "C"};
    if (semis == 0 && cents == 0) return "ORIGINAL KEY";
    if (cents == 0 && semis >= 1 && semis <= 4) return U(kDown[semis]) + U(" SONG \xE2\x86\x92 E STANDARD");
    if (cents == 0 && semis <= -1 && semis >= -4) return "FOR " + U(kDown[-semis]) + " TUNING";
    if (cents == 0 && std::abs(semis) == 12) return semis > 0 ? "OCTAVE UP" : "OCTAVE DOWN";
    if (semis == 0) {   // reference-pitch fix: the song's A becomes A440
        const double songA = 440.0 * std::pow(2.0, -cents / 1200.0);
        return wxString::Format(U("A%.0f SONG \xE2\x86\x92 A440"), songA);
    }
    return wxString::Format(U("%+d \xC2\xA2 IN ALL"), semis * 100 + cents);
}
} // namespace

SpeedControl::SpeedControl(wxWindow* parent) : wxPanel(parent)
{
    SetBackgroundColour(parent->GetBackgroundColour());
    using ui::Button;

    // --- speed ---------------------------------------------------------------
    m_slower = SmallIcon(this, ui::Icon::Minus, "Slower by 5 % (,)");
    m_slider = new ui::Slider(this, wxID_ANY, 100, kMinPct, kMaxPct, FromDIP(150));
    m_slider->setDefault(100);
    m_faster = SmallIcon(this, ui::Icon::Plus, "Faster by 5 % (.)");
    m_value = new Button(this, wxID_ANY, "100 %", ui::Icon::None, Button::Kind::Toggle);
    m_value->setDropdown(true);
    m_value->setMinWidth(FromDIP(84));
    m_value->setFont(ui::Font(ui::Type::BodyStrong));

    // --- pitch -----------------------------------------------------------------
    m_pitchDown = SmallIcon(this, ui::Icon::Minus, "Pitch down a semitone (Shift+,)");
    m_pitchValue = new Button(this, wxID_ANY, PitchLabel(0, 0), ui::Icon::None, Button::Kind::Toggle);
    m_pitchValue->setDropdown(true);
    m_pitchValue->setMinWidth(FromDIP(124));
    m_pitchValue->setFont(ui::Font(ui::Type::BodyStrong));
    m_pitchUp = SmallIcon(this, ui::Icon::Plus, "Pitch up a semitone (Shift+.)");
    m_reset = SmallIcon(this, ui::Icon::Reset, "Back to 100 % speed and the original pitch (/ resets speed)");
    m_reset->setIconSize(FromDIP(16));

    auto group = [this](const wxString& caption, ui::Caption*& out, std::initializer_list<wxWindow*> row) {
        auto* v = new wxBoxSizer(wxVERTICAL);
        auto* cap = new wxBoxSizer(wxHORIZONTAL);
        out = new ui::Caption(this, caption);
        cap->Add(out, 0, wxALIGN_CENTER_VERTICAL);
        v->Add(cap, 0, wxLEFT, FromDIP(8));
        v->AddSpacer(FromDIP(3));
        auto* h = new wxBoxSizer(wxHORIZONTAL);
        for (wxWindow* w : row) h->Add(w, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(2));
        v->Add(h, 0);
        return v;
    };
    auto* s = new wxBoxSizer(wxHORIZONTAL);
    s->Add(group(wxString::FromUTF8("SPEED  \xC2\xB7  PITCH KEPT"), m_speedCaption, {m_slower, m_slider, m_faster, m_value}), 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(FromDIP(18));
    s->Add(group("PITCH", m_pitchCaption, {m_pitchDown, m_pitchValue, m_pitchUp}), 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(FromDIP(6));
    s->Add(m_reset, 0, wxALIGN_BOTTOM | wxBOTTOM, FromDIP(0));
    SetSizer(s);

    m_slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent& e) { applySpeedPercent(e.GetInt()); });
    m_slower->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { applySpeedPercent(((m_pct - 1) / 5) * 5); });
    m_faster->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { applySpeedPercent((m_pct / 5 + 1) * 5); });
    m_value->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showSpeedPresets(); });
    m_pitchDown->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { applyPitch(m_semis - 1, m_cents); });
    m_pitchUp->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { applyPitch(m_semis + 1, m_cents); });
    m_pitchValue->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showPitchPopover(); });
    m_reset->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setSpeed(1.0); setPitch(0.0); });
    updateUi();
}

void SpeedControl::applySpeedPercent(int pct)
{
    m_pct = std::clamp(pct, kMinPct, kMaxPct);
    AppContext::Get().engine().setSpeed(m_pct / 100.0);
    updateUi();
}

void SpeedControl::setSpeed(double speed)
{
    speed = std::clamp(speed, kMinSpeed, kMaxSpeed);
    m_pct = int(std::lround(speed * 100));
    // Keep the exact value (e.g. 0.333) for the engine; the UI shows whole percent.
    AppContext::Get().engine().setSpeed(speed);
    updateUi();
}

void SpeedControl::setSongTempo(double bpm)
{
    m_bpm = bpm > 0 ? bpm : 0;
    updateUi();
}

double SpeedControl::speed() const { return AppContext::Get().engine().speed(); }

void SpeedControl::setPitch(double semitones)
{
    semitones = std::clamp(semitones, -kMaxPitchSemitones, kMaxPitchSemitones);
    const long totalCents = std::lround(semitones * 100.0);
    m_semis = int(std::lround(totalCents / 100.0));
    m_cents = int(totalCents - m_semis * 100L);
    if (auto* rb = AsRubberBand(AppContext::Get().engine().timeStretch())) rb->setPitchSemitones(semitones);
    updateUi();
}

double SpeedControl::pitch() const
{
    if (auto* rb = AsRubberBand(AppContext::Get().engine().timeStretch())) return rb->pitchSemitones();
    return 0.0;
}

void SpeedControl::applyPitch(int semis, int cents)
{
    m_semis = std::clamp(semis, -int(kMaxPitchSemitones), int(kMaxPitchSemitones));
    m_cents = std::clamp(cents, -kMaxCents, kMaxCents);
    const double st = std::clamp(m_semis + m_cents / 100.0, -kMaxPitchSemitones, kMaxPitchSemitones);
    if (auto* rb = AsRubberBand(AppContext::Get().engine().timeStretch())) rb->setPitchSemitones(st);
    updateUi();
}

void SpeedControl::showSpeedPresets()
{
    auto* pop = new ui::Popover(this);
    wxWindow* p = pop->panel();
    auto* v = new wxBoxSizer(wxVERTICAL);
    auto* title = new ui::Caption(p, "PRACTICE SPEED", ui::pal::text2);
    v->Add(title, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(14));
    v->AddSpacer(FromDIP(10));
    auto* grid = new wxGridSizer(4, FromDIP(6), FromDIP(6));
    for (int pct : kPresets) {
        auto* chip = new ui::Button(p, wxID_ANY, wxString::Format("%d %%", pct), ui::Icon::None, ui::Button::Kind::Chip);
        chip->setChecked(pct == m_pct);
        chip->setMinWidth(FromDIP(64));
        chip->Bind(wxEVT_BUTTON, [this, pop, pct](wxCommandEvent&) {
            applySpeedPercent(pct);
            pop->Dismiss();
        });
        grid->Add(chip, 0, wxEXPAND);
    }
    v->Add(grid, 0, wxLEFT | wxRIGHT, FromDIP(14));
    auto* note = new ui::Caption(p, "Pitch is preserved at every speed (Rubber Band R3).", ui::pal::text3, ui::Type::Small);
    v->Add(note, 0, wxALL, FromDIP(14));
    p->SetSizer(v);
    pop->popupBelow(m_value);
}

void SpeedControl::showPitchPopover()
{
    auto* pop = new ui::Popover(this);
    wxWindow* p = pop->panel();
    auto* v = new wxBoxSizer(wxVERTICAL);
    auto row = [&](const wxString& caption, ui::Slider* slider, ui::Caption* value) {
        auto* h = new wxBoxSizer(wxHORIZONTAL);
        h->Add(new ui::Caption(p, caption, ui::pal::text2), 0, wxALIGN_CENTER_VERTICAL);
        h->AddStretchSpacer();
        h->Add(value, 0, wxALIGN_CENTER_VERTICAL);
        v->Add(h, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(14));
        v->Add(slider, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(8));
    };
    v->AddSpacer(FromDIP(12));
    auto* semis = new ui::Slider(p, wxID_ANY, m_semis, -int(kMaxPitchSemitones), int(kMaxPitchSemitones), FromDIP(300));
    semis->setDefault(0);
    semis->setBipolar(true);
    auto* semisVal = new ui::Caption(p, "", ui::pal::text, ui::Type::BodyStrong);
    row("KEY (SEMITONES)", semis, semisVal);
    auto* cents = new ui::Slider(p, wxID_ANY, m_cents, -kMaxCents, kMaxCents, FromDIP(300));
    cents->setDefault(0);
    cents->setBipolar(true);
    auto* centsVal = new ui::Caption(p, "", ui::pal::text, ui::Type::BodyStrong);
    row("FINE TUNE (CENTS)", cents, centsVal);
    auto* hz = new ui::Caption(p, "", ui::pal::text3, ui::Type::Small);
    v->Add(hz, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(14));

    // Guitar tunings: one click to play along in standard, or to match a down-tuned guitar.
    v->Add(new ui::Caption(p, "GUITAR TUNING", ui::pal::text2), 0, wxLEFT | wxRIGHT, FromDIP(14));
    v->AddSpacer(FromDIP(8));
    struct Preset { const char* label; int semis, cents; const char* tip; };
    static const Preset kTunings[] = {
        {"E\xE2\x99\xAD song \xE2\x86\x92 standard", 1, 0, "The band tuned down a half step: raise it so you can play in standard tuning"},
        {"D song \xE2\x86\x92 standard", 2, 0, "The band tuned down a whole step (D standard): raise it two semitones"},
        {"A432 \xE2\x86\x92 A440", 0, 32, "Recorded at A=432 Hz or slightly flat: +32 cents brings it to concert pitch"},
        {"For E\xE2\x99\xAD tuning", -1, 0, "Your guitar is tuned down a half step: lower the song to match it"},
        {"For D tuning", -2, 0, "Your guitar is tuned to D standard: lower the song a whole step"},
        {"Original", 0, 0, "No pitch change"},
    };
    std::vector<std::pair<ui::Button*, const Preset*>> chips;
    auto* grid = new wxGridSizer(3, FromDIP(6), FromDIP(6));
    for (const Preset& t : kTunings) {
        auto* chip = new ui::Button(p, wxID_ANY, wxString::FromUTF8(t.label), ui::Icon::None, ui::Button::Kind::Chip);
        chip->SetToolTip(wxString::FromUTF8(t.tip));
        grid->Add(chip, 0, wxEXPAND);
        chips.push_back({chip, &t});
    }
    v->Add(grid, 0, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(14));
    v->AddSpacer(FromDIP(14));
    p->SetSizer(v);

    auto sync = [=, this] {
        semis->SetValue(m_semis);
        cents->SetValue(m_cents);
        semisVal->SetLabel(m_semis ? wxString::Format("%+d st", m_semis) : wxString("0 st"));
        centsVal->SetLabel(m_cents ? wxString::Format(wxString::FromUTF8("%+d \xC2\xA2"), m_cents) : wxString::FromUTF8("0 \xC2\xA2"));
        const int total = m_semis * 100 + m_cents;
        hz->SetLabel(total == 0 ? wxString("Original pitch: an A440 in the song sounds at 440.0 Hz")
                                : wxString::Format(wxString::FromUTF8("%+d \xC2\xA2 in all: an A440 in the song now sounds at %.1f Hz"),
                                                   total, 440.0 * std::pow(2.0, total / 1200.0)));
        for (auto& [b, t] : chips) b->setChecked(t->semis == m_semis && t->cents == m_cents);
        p->Layout();
    };
    sync();
    semis->Bind(wxEVT_SLIDER, [this, sync](wxCommandEvent& e) { applyPitch(e.GetInt(), m_cents); sync(); });
    cents->Bind(wxEVT_SLIDER, [this, sync](wxCommandEvent& e) { applyPitch(m_semis, e.GetInt()); sync(); });
    for (auto& [b, t] : chips) {
        const Preset* tp = t;
        b->Bind(wxEVT_BUTTON, [this, sync, tp](wxCommandEvent&) { applyPitch(tp->semis, tp->cents); sync(); });
    }
    pop->popupBelow(m_pitchValue);
}

void SpeedControl::updateUi()
{
    m_slider->SetValue(m_pct);
    m_value->SetLabel(wxString::Format("%d %%", m_pct));
    m_value->setChecked(m_pct != 100);
    m_slower->Enable(m_pct > kMinPct);
    m_faster->Enable(m_pct < kMaxPct);

    auto& ts = AppContext::Get().engine().timeStretch();
    wxString tip = wxString::Format("Playback speed %d %%, pitch preserved. Click for presets.", m_pct);
    if (auto* rb = AsRubberBand(ts))
        tip += wxString::Format("\nRubber Band R3 (finer), real-time, transient restore; latency %.0f ms", rb->latencyMs());
    else
        tip += wxString::Format("\nStretcher: %s", ts.name());
    m_slider->SetToolTip(tip);
    m_value->SetToolTip(tip);

    const bool pitchOk = AsRubberBand(ts) != nullptr;
    m_pitchValue->SetLabel(PitchLabel(m_semis, m_cents));
    m_pitchValue->setChecked(m_semis != 0 || m_cents != 0);
    m_pitchValue->SetToolTip(pitchOk ? "Pitch shift in semitones and cents, independent of speed. Click for guitar tunings "
                                       "(E-flat / D standard, A432) and fine tuning in cents."
                                     : "Pitch shift needs the Rubber Band stretcher");
    m_pitchDown->Enable(pitchOk && m_semis > -int(kMaxPitchSemitones));
    m_pitchUp->Enable(pitchOk && m_semis < int(kMaxPitchSemitones));
    m_pitchValue->Enable(pitchOk);
    m_reset->Enable(m_pct != 100 || m_semis != 0 || m_cents != 0);

    // Captions: the practice tempo a guitarist counts along to, and what the retune means for the guitar.
    const wxString dot = wxString::FromUTF8("  \xC2\xB7  ");
    wxString sc = "SPEED" + dot;
    if (m_bpm > 0 && m_pct != 100) sc += wxString::Format("%.0f OF %.0f BPM", m_bpm * speed(), m_bpm);
    else if (m_bpm > 0) sc += wxString::Format("%.0f BPM", m_bpm) + dot + "PITCH KEPT";
    else sc += "PITCH KEPT";
    m_speedCaption->SetLabel(sc);
    m_speedCaption->setColour(m_pct != 100 ? ui::pal::accent : ui::pal::text3);
    m_pitchCaption->SetLabel("PITCH" + dot + TuningHint(m_semis, m_cents));
    m_pitchCaption->setColour(m_semis || m_cents ? ui::pal::accent : ui::pal::text3);
}

} // namespace rm
