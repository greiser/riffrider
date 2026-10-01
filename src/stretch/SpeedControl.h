#pragma once
// Speed + pitch control placed in the Practice tab's transport row.
// Owned by: time-stretch/speed piece. Talks to PlaybackEngine::setSpeed() and,
// for pitch, to the Rubber Band stretcher (AsRubberBand(engine.timeStretch())).
//
//   Speed [----slider----] [ 75 %] [v]   Pitch [ 0 st] [ 0 ct]  [Reset]
//
// Speed: 25..200 % in 1 % steps (slider, spin box, arrow keys / wheel), plus a
// preset menu. Pitch: -12..+12 semitones and -50..+50 cents, independent of
// speed. Changes apply live during playback (no restart, no glitch).
#include <wx/panel.h>

class wxButton;
class wxSlider;
class wxSpinCtrl;
class wxSpinEvent;

namespace rm {

class SpeedControl : public wxPanel {
public:
    explicit SpeedControl(wxWindow* parent);
    void setSpeed(double speed);          // updates UI + engine (0.25..2.0)
    double speed() const;
    void setPitch(double semitones);      // updates UI + engine (-12..12, fraction = cents)
    double pitch() const;                 // semitones incl. cents

private:
    void applySpeedPercent(int pct);
    void applyPitchFromUi();
    void showPresets();
    void updateTooltips();

    wxSlider* m_slider = nullptr;
    wxSpinCtrl* m_percent = nullptr;
    wxButton* m_presets = nullptr;
    wxSpinCtrl* m_semis = nullptr;
    wxSpinCtrl* m_cents = nullptr;
    wxButton* m_reset = nullptr;
};

} // namespace rm
