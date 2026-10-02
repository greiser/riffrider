#pragma once
// Speed + pitch control, hosted at the right of the shared transport bar.
// Owned by: time-stretch/speed piece (look by the polish piece). Talks to
// PlaybackEngine::setSpeed() and, for pitch, to the Rubber Band stretcher
// (AsRubberBand(engine.timeStretch())).
//
//   SPEED                                  PITCH
//   [-] [=====o=======] [ 75 % v] [+]      [-] [ +0 st v] [+]   [reset]
//
// Speed: 25..200 % in 1 % steps (slider, -/+ in 5 % steps, wheel, presets
// popover; ", ." keys in the frame). Pitch: -12..+12 semitones plus -50..+50
// cents (fine tune in the popover), independent of speed. Changes apply live
// during playback (no restart, no glitch).
#include <wx/panel.h>

namespace rm {

namespace ui { class Button; class Caption; class Slider; }

class SpeedControl : public wxPanel {
public:
    explicit SpeedControl(wxWindow* parent);
    void setSpeed(double speed);          // updates UI + engine (0.25..2.0)
    double speed() const;
    void setPitch(double semitones);      // updates UI + engine (-12..12, fraction = cents)
    double pitch() const;                 // semitones incl. cents
    // Song tempo from the beat grid (0 = unknown): the speed caption then shows the practice tempo.
    void setSongTempo(double bpm);

private:
    void applySpeedPercent(int pct);
    void applyPitch(int semis, int cents);
    void showSpeedPresets();
    void showPitchPopover();
    void updateUi();

    ui::Slider* m_slider = nullptr;
    ui::Button* m_value = nullptr;
    ui::Button* m_slower = nullptr;
    ui::Button* m_faster = nullptr;
    ui::Button* m_pitchDown = nullptr;
    ui::Button* m_pitchValue = nullptr;
    ui::Button* m_pitchUp = nullptr;
    ui::Button* m_reset = nullptr;
    ui::Caption* m_speedCaption = nullptr;
    ui::Caption* m_pitchCaption = nullptr;
    double m_bpm = 0;
    int m_pct = 100;
    int m_semis = 0, m_cents = 0;
};

} // namespace rm
