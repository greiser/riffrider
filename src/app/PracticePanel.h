#pragma once
// "Practice" tab: transport row (open, play/pause, stop, time, speed, loop)
// above the waveform. Owned by: app shell. Hosts widgets owned by the
// waveform, stretch and loop pieces; exposes them for CLI hooks.
#include <wx/panel.h>

class wxButton;
class wxStaticText;

namespace rm {

class WaveformPanel;
class SpeedControl;
class LoopControls;

class PracticePanel : public wxPanel {
public:
    explicit PracticePanel(wxWindow* parent);

    WaveformPanel* waveform() const { return m_wave; }
    SpeedControl* speedControl() const { return m_speed; }
    LoopControls* loopControls() const { return m_loop; }

    void togglePlay();
    void stop();
    void tick();     // ~30 Hz UI refresh (playhead, time, button state)

private:
    WaveformPanel* m_wave = nullptr;
    SpeedControl* m_speed = nullptr;
    LoopControls* m_loop = nullptr;
    wxButton* m_play = nullptr;
    wxButton* m_stop = nullptr;
    wxStaticText* m_time = nullptr;
    wxStaticText* m_title = nullptr;
    bool m_wasPlaying = false;
};

} // namespace rm
