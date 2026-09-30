#pragma once
// WaveformPanel: draws the loaded track, time ruler, playhead and an optional
// loop-region overlay; click to seek, drag to select a range.
// Owned by: waveform piece (zoom/scroll UX lives here).
//
// Contract used by other modules:
//   setAudio(), setPlayhead()             - shell (PracticePanel) drives these
//   setView()/zoomToFit()/viewStart/End   - zoom API (also --zoom)
//   setLoopOverlay()                      - loop piece paints its region
//   onSeek(frame)                         - fired on click
//   onRangeSelected(a, b)                 - fired on drag-select (loop piece listens)
#include "audio/AudioTypes.h"
#include "waveform/WaveformPeaks.h"

#include <wx/window.h>

#include <functional>

namespace rm {

class WaveformPanel : public wxWindow {
public:
    explicit WaveformPanel(wxWindow* parent);

    void setAudio(AudioDataPtr audio);
    void setPlayhead(int64_t frame);
    int64_t playhead() const { return m_playhead; }

    // Visible window in source frames, [start, end). Clamped to the track.
    void setView(int64_t startFrame, int64_t endFrame);
    void zoomToFit();
    int64_t viewStart() const { return m_viewStart; }
    int64_t viewEnd() const { return m_viewEnd; }

    // Loop overlay (drawn semi-transparent). enabled=false hides it.
    void setLoopOverlay(int64_t a, int64_t b, bool enabled);

    std::function<void(int64_t frame)> onSeek;
    std::function<void(int64_t a, int64_t b)> onRangeSelected;

    // Coordinate helpers (client pixels <-> source frames).
    int64_t xToFrame(int x) const;
    int frameToX(int64_t f) const;

private:
    void OnPaint(wxPaintEvent&);
    void OnSize(wxSizeEvent&);
    void OnMouseDown(wxMouseEvent&);
    void OnMouseMove(wxMouseEvent&);
    void OnMouseUp(wxMouseEvent&);
    void OnCaptureLost(wxMouseCaptureLostEvent&);
    void drawRuler(wxDC& dc, const wxRect& r);
    void drawWave(wxDC& dc, const wxRect& r);

    AudioDataPtr m_audio;
    WaveformPeaks m_peaks;
    int64_t m_viewStart = 0, m_viewEnd = 0;
    int64_t m_playhead = 0;
    int64_t m_loopA = 0, m_loopB = 0;
    bool m_loopOn = false;
    bool m_dragging = false;
    int m_dragX0 = 0;
    int64_t m_dragA = 0, m_dragB = 0;
};

} // namespace rm
