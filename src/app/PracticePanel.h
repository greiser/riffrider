#pragma once
// "Practice" view: loop toolbar, then the bar/section lane + waveform with the
// Sections panel at the right; an empty state ("drop a song") until a song is
// loaded. Transport, clock and speed/pitch live in the frame's shared transport
// bar. Owned by: app shell (layout restyled by the polish piece). Hosts widgets
// owned by the waveform, stretch and loop pieces; exposes them for CLI hooks.
#include <wx/panel.h>

#include <functional>

namespace rm {

class WaveformPanel;
class SpeedControl;
class LoopControls;
namespace ui { class EmptyState; }

class PracticePanel : public wxPanel {
public:
    explicit PracticePanel(wxWindow* parent);

    WaveformPanel* waveform() const { return m_wave; }
    SpeedControl* speedControl() const { return m_speed; }
    LoopControls* loopControls() const { return m_loop; }
    void setSpeedControl(SpeedControl* s) { m_speed = s; }   // lives in the frame's transport bar

    void togglePlay();
    void stop();
    void tick();     // ~30 Hz UI refresh (playhead)

    std::function<void()> onOpenRequest;   // empty state's "Open audio file"

private:
    void showEmpty(bool empty);

    WaveformPanel* m_wave = nullptr;
    SpeedControl* m_speed = nullptr;
    LoopControls* m_loop = nullptr;
    ui::EmptyState* m_empty = nullptr;
    wxSizer* m_content = nullptr;
};

} // namespace rm
