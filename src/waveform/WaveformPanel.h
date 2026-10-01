#pragma once
// WaveformPanel: the Practice tab's waveform editor view.
// Owned by: waveform piece (drawing, zoom/scroll UX, gestures).
//
// Layout (top to bottom): overview/minimap of the whole song with the visible
// window highlighted, time ruler, one lane per channel (L/R) with a dB scale
// gutter on the right, and a status strip with the visible range, zoom level
// and zoom buttons.
//
// Contract used by other modules:
//   setAudio(), setPlayhead()             - shell (PracticePanel) drives these
//   setView()/zoomToFit()/viewStart/End   - zoom API (also --zoom)
//   setLoopOverlay()                      - loop piece paints its region
//   onSeek(frame)                         - fired on click
//   onRangeSelected(a, b)                 - fired on drag-select (loop piece listens)
//
// Interaction:
//   wheel / Ctrl+wheel / pinch   zoom around the pointer (animated)
//   Shift+wheel, horizontal wheel, middle/right drag, ruler drag  pan
//   Alt+wheel                    amplitude (vertical) zoom
//   overview: click to jump, drag the window to pan, drag its edges to zoom,
//             double-click to fit
//   keys: + / - (or Up/Down) zoom, Left/Right pan, Home/End, 0 or F fit,
//         Z zoom to selection/loop, Shift+C centre on playhead (plain C is
//         the loop piece's count-in toggle), P toggle follow
// During playback the view pages to keep the playhead visible (follow mode).
#include "audio/AudioTypes.h"
#include "waveform/WaveformPeaks.h"
#include "waveform/WaveformRaster.h"

#include <wx/bitmap.h>
#include <wx/timer.h>
#include <wx/window.h>

#include <cmath>
#include <functional>
#include <string>
#include <vector>

class wxGestureEvent;
class wxZoomGestureEvent;
class wxPanGestureEvent;

namespace rm {

class WaveformPanel : public wxWindow {
public:
    explicit WaveformPanel(wxWindow* parent);
    ~WaveformPanel() override;

    void setAudio(AudioDataPtr audio);
    void setPlayhead(int64_t frame);
    int64_t playhead() const { return m_playhead; }

    // Visible window in source frames, [start, end). Clamped to the track.
    // Immediate (no animation).
    void setView(int64_t startFrame, int64_t endFrame);
    void zoomToFit();
    int64_t viewStart() const { return int64_t(m_vs); }
    int64_t viewEnd() const { return int64_t(std::ceil(m_ve)); }

    // Loop overlay (drawn semi-transparent). enabled=false hides it.
    void setLoopOverlay(int64_t a, int64_t b, bool enabled);

    std::function<void(int64_t frame)> onSeek;
    std::function<void(int64_t a, int64_t b)> onRangeSelected;

    // Coordinate helpers (client pixels <-> source frames).
    int64_t xToFrame(int x) const;
    int frameToX(int64_t f) const;
    // Client rect of the channel lanes (the area whose x maps to frames via
    // xToFrame/frameToX). The overview, ruler, dB gutter and status strip lie outside.
    wxRect waveArea() const;

    // ---- waveform-piece API (CLI, keys, buttons)
    void setViewExact(double start, double end, bool animate);   // fractional frames
    void zoomBy(double factor, double anchorFrame, bool animate); // factor > 1 zooms in
    void zoomToSelection();
    void panBy(double fractionOfView, bool animate);
    void centerOnPlayhead();
    void setStyle(WaveStyle s);
    WaveStyle style() const { return m_style; }
    void setFollowPlayhead(bool on) { m_follow = on; Refresh(false); }
    bool followPlayhead() const { return m_follow; }
    void setVerticalZoom(double z);
    double verticalZoom() const { return m_vzoom; }
    void setSelection(int64_t a, int64_t b);
    double minSpanFrames() const;

    // Timing of the most recent paint (for the --wave-bench log).
    struct PaintStats {
        double rasterMs = 0;      // lane raster (0 when served from cache)
        double overviewMs = 0;    // overview raster (0 when cached)
        double composeMs = 0;     // whole off-screen compose incl. raster
        double blitMs = 0, textMs = 0, overlayMs = 0;   // compose breakdown
        bool rasterized = false;
        bool lineMode = false;
    };
    const PaintStats& lastPaint() const { return m_stats; }
    // Runs a scripted zoom/pan/playhead sweep with synchronous repaints and
    // returns human-readable summary lines; optional per-frame CSV.
    std::vector<std::string> runBenchmark(const std::string& csvPath);
    // Drives the real mouse / wheel / key handlers with synthetic events
    // (wheel zoom, drag-select, zoom-to-selection, overview drag, click-seek,
    // fit) and checks the resulting view; returns PASS/FAIL lines.
    std::vector<std::string> runSelfTest(bool& allPassed);

private:
    struct Layout {
        wxRect overview, ruler, lanes, gutter, status;
        int waveW = 1;
    };
    enum class Drag { None, Select, Pan, RulerPan, OvMove, OvLeft, OvRight };
    enum class Hit { None, Overview, Ruler, Lanes, Status };
    struct Button { wxRect r; int id; wxString label; bool active; };

    Layout layout() const;
    Hit hitTest(const wxPoint& p) const;
    double fpp() const;                       // frames per pixel of the lanes
    double xToFrameD(double x) const;
    double frameToXD(double f) const;
    double ovFrameToX(double f, const Layout& L) const;
    double ovXToFrame(double x, const Layout& L) const;
    void clampView(double& s, double& e) const;
    void applyView(double s, double e);       // sets current (no target change)

    void render(wxDC& dc);
    bool ensureWave(const Layout& L);        // true when re-rasterized
    bool ensureOverview(const Layout& L);
    void drawRuler(wxDC& dc, const Layout& L);
    void drawGutter(wxDC& dc, const Layout& L);
    void drawStatus(wxDC& dc, const Layout& L);
    void drawOverlays(wxDC& dc, const Layout& L);   // static (cached in m_base)
    void drawDynamic(wxDC& dc, const Layout& L);    // per frame: status, hover, playhead
    std::vector<Button> buttons(const Layout& L) const;
    void onButton(int id);

    void OnPaint(wxPaintEvent&);
    void OnSize(wxSizeEvent&);
    void OnMouseDown(wxMouseEvent&);
    void OnMouseMove(wxMouseEvent&);
    void OnMouseUp(wxMouseEvent&);
    void OnDoubleClick(wxMouseEvent&);
    void OnOtherDown(wxMouseEvent&);
    void OnOtherUp(wxMouseEvent&);
    void OnLeave(wxMouseEvent&);
    void OnWheel(wxMouseEvent&);
    void OnKey(wxKeyEvent&);
    void OnCaptureLost(wxMouseCaptureLostEvent&);
    void OnAnimTimer(wxTimerEvent&);
    void stepAnimation(double dt);
    void OnZoomGesture(wxZoomGestureEvent&);
    void OnPanGesture(wxPanGestureEvent&);
    void endDrag();

    AudioDataPtr m_audio;
    WaveformPeaks m_peaks;
    WaveStyle m_style = WaveStyle::Spectral;
    double m_vs = 0, m_ve = 0;                // current view (fractional frames)
    double m_ts = 0, m_te = 0;                // animation target
    double m_as = 0, m_ae = 0;                // animation start
    double m_animT = 0;                       // seconds into the current animation
    bool m_animating = false;
    wxTimer m_anim;
    long long m_animLastUs = 0;
    double m_vzoom = 1.0;
    bool m_follow = true;
    int64_t m_playhead = 0;
    int64_t m_loopA = 0, m_loopB = 0;
    bool m_loopOn = false;
    int64_t m_selA = 0, m_selB = 0;
    bool m_hasSel = false;

    Drag m_drag = Drag::None;
    int m_dragX0 = 0;
    double m_dragVs0 = 0, m_dragVe0 = 0, m_dragFrame0 = 0;
    bool m_dragMoved = false;
    int m_hoverX = -1;
    Hit m_hoverHit = Hit::None;
    double m_gestureSpan0 = 0, m_gestureAnchor = 0, m_gestureFx = 0.5;

    // caches
    wxBitmap m_back, m_base, m_waveBmp, m_ovBmp, m_ovDim;
    struct WaveKey {
        double vs = -1, ve = -1; int w = 0, h = 0; int style = -1; double vz = 0; const void* audio = nullptr;
        int64_t loopA = 0, loopB = 0; int loopMode = 0; int64_t selA = 0, selB = 0;
    };
    WaveKey m_waveKey;
    struct OvKey { int w = 0, h = 0; int style = -1; const void* audio = nullptr; };
    OvKey m_ovKey;
    PaintStats m_stats;
};

} // namespace rm
