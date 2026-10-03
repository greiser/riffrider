#pragma once
// Count-in UI: the transport's metronome toggle + settings popover, the
// visual countdown (transport label and a large badge over the waveform),
// and the feed of the detected tempo / bar grid / loop start into the
// generator. Owned by: count-in piece. Created by MainFrame.
#include <wx/event.h>
#include <wx/timer.h>

class wxDC;
class wxRect;
class wxWindow;

namespace rm {

class LoopControls;
class WaveformPanel;
namespace ui { class TransportBar; class Popover; }

class CountInControls : public wxEvtHandler {
public:
    CountInControls(ui::TransportBar* transport, LoopControls* loop, WaveformPanel* wave);
    ~CountInControls() override;

    void toggle();                                  // C key / transport button
    ui::Popover* showSettings(wxWindow* anchor);    // the popover (destroys itself when dismissed)
    ui::Popover* showSettings();                    // under the transport's count-in button
    void tick();                                    // ~30 Hz (own timer)
    // Feed the tempo / grid now (CLI: after the analysis finished).
    void syncTempo();

private:
    void paintOverlay(wxDC& dc, const wxRect& area);
    void refreshTransport();

    ui::TransportBar* m_transport;
    LoopControls* m_loop;
    WaveformPanel* m_wave;
    wxTimer m_timer;
    int m_lastBeat = -2;
    double m_fedBeat = -1;
    size_t m_fedBars = 0;
    int m_fedBpb = 0;
    const void* m_fedTrack = nullptr;
};

} // namespace rm
