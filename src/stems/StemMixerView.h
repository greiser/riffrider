#pragma once
// StemMixerView: the custom-drawn body of the Stems tab. Owned by: stems piece.
//
//  * Mixer mode: a header strip (what is playing + quick-mix presets + compare
//    / reset), a time ruler, and one row per stem: color tag, name, M / S
//    buttons, volume fader (0-150 %), pan, and the stem's waveform lane with the
//    shared playhead. Click a lane to seek. Double-click a fader to reset it,
//    wheel to nudge, Ctrl+click S for exclusive solo.
//    The practice A-B loop shows as an amber band across the ruler and every lane. Drag on the
//    ruler (or Shift+drag on a lane) to set a loop; drag either edge to move it.
//  * Progress mode: dimmed placeholder lanes for the stems being made with a
//    progress card on top (bar, percent, stage, elapsed / remaining).
//  * Message mode: a centered card (no track, separation needed, errors...).
#include "stems/StemMixer.h"

#include <wx/window.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rm {

struct LanePeaks {
    int bucket = 128;                    // frames per entry (fine enough for a loop-zoomed lane)
    std::vector<float> mn, mx;           // mono-folded min/max per bucket
    static LanePeaks Build(const AudioData& a, int bucket = 128);
};

class StemMixerView : public wxWindow {
public:
    explicit StemMixerView(wxWindow* parent);

    // Card with a title, body text and (optionally) placeholder lanes behind it.
    // `action` (optional) adds a primary button to the card that fires onAction.
    void showMessage(const wxString& title, const wxString& body, const std::vector<std::string>& placeholderStems = {},
                     bool error = false, const wxString& action = wxString());
    // Separation in progress over placeholder lanes.
    void showProgress(const std::vector<std::string>& stems, double progress, const wxString& stage,
                      const wxString& detail);
    // Live mixer. `peaks` are parallel to the mixer's stems.
    void showMixer(std::shared_ptr<StemMixer> mixer, std::vector<LanePeaks> peaks);
    const StemMixer* shownMixer() const { return m_mode == Mode::Mixer ? m_mixer.get() : nullptr; }
    void setPlayhead(int64_t frame);                  // timeline frames
    void refreshMixer() { Refresh(false); }           // after external changes (CLI)
    // The practice loop (timeline frames). b <= a: no loop.
    void setLoop(int64_t a, int64_t b, bool on);
    // Zoom the lanes to the loop (with a little context either side) so pick attacks in the phrase
    // being learned are visible; follows the loop while on. Off = the whole song.
    void setZoomToLoop(bool on);
    bool zoomToLoop() const { return m_zoomLoop; }
    // Geometry for the self-test (--stems-selftest drives the real mouse handlers).
    int xForFrame(int64_t f) const { return frameToX(f); }
    wxRect rulerRect() const { return m_ruler; }
    wxRect laneRect(int i) const { return i >= 0 && size_t(i) < m_lanes.size() ? m_lanes[size_t(i)] : wxRect(); }

    std::function<void()> onMixChanged;               // user changed any mixer control
    std::function<void(int64_t)> onSeek;              // user clicked a lane
    std::function<void()> onAction;                   // card button clicked
    // Loop gestures: called while dragging (final = false) and on release (final = true).
    std::function<void(int64_t a, int64_t b, bool final)> onLoopDrag;
    // Optional beat snapping for loop edges: frame -> snapped frame (tolerance in frames).
    std::function<int64_t(int64_t frame, int64_t tolerance)> snapFrame;

    static wxString DisplayName(const std::string& stem, size_t stemCount);
    static wxColour StemColor(const std::string& stem);

    // Quick-mix presets (also used by the CLI): "full", "guitar-only", "guitar-up" (band at 25 %), "no-guitar" (play along),
    // "no-vocals", "no-drums", "no-bass", "no-other", "no-piano", "vocals-only", "rhythm" (drums + bass).
    static bool ApplyPreset(StemMixer& m, const std::string& id);
    // The preset the mixer currently matches exactly, or "" (custom mix).
    static std::string ActivePreset(const StemMixer& m);

private:
    enum class Mode { Message, Progress, Mixer };
    enum class Hit { None, Action, Chip, Compare, Reset, Mute, Solo, Volume, Pan, Lane, Ruler, LoopEdge };
    struct HitInfo { Hit what = Hit::None; int index = -1; };
    struct Chip { std::string id; wxString label; wxRect rect; };

    void onPaint(wxPaintEvent&);
    void onSize(wxSizeEvent&);
    void onMouse(wxMouseEvent&);

    void layoutMixer();
    HitInfo hitTest(wxPoint p) const;
    void drawHeader(wxDC& dc);
    void drawRuler(wxDC& dc);
    void drawRow(wxDC& dc, int i);
    void drawLanes(wxDC& dc, const std::vector<std::string>& names, bool placeholder);
    void drawCard(wxDC& dc, const wxRect& area);
    std::vector<wxString> wrap(wxDC& dc, const wxString& text, int width) const;
    void drawPlaceholderLane(wxDC& dc, const wxRect& r, const wxColour& c);
    void buildColumns();
    void setVolumeFromX(int i, int x);
    void setPanFromX(int i, int x);
    void changed();
    std::string activePreset() const;

    Mode m_mode = Mode::Message;
    wxString m_title, m_body, m_stage, m_detail, m_action;
    wxRect m_actionRect;
    bool m_error = false;
    double m_progress = 0;
    std::vector<std::string> m_placeholder;

    std::shared_ptr<StemMixer> m_mixer;
    std::vector<LanePeaks> m_peaks;
    std::vector<std::vector<std::pair<float, float>>> m_cols;   // per lane, per pixel column
    int m_colsWidth = -1;
    int64_t m_playhead = 0;

    // layout (mixer mode)
    wxRect m_header, m_ruler, m_compare, m_reset;
    std::vector<Chip> m_chips;
    std::vector<wxRect> m_rows, m_lanes, m_mute, m_solo, m_vol, m_pan;
    std::vector<bool> m_compact;                                // row uses the one-line layout
    HitInfo m_drag;

    // loop overlay + gestures
    void drawLoop(wxDC& dc);
    wxRect playheadBubble(wxString* text = nullptr) const;   // playhead time on the ruler, clear of the A / B tabs
    int frameToX(int64_t f) const;
    int64_t xToFrame(int x) const;
    int loopEdgeAt(wxPoint p) const;                 // 0 = A, 1 = B, -1 = none
    int64_t m_loopA = 0, m_loopB = 0;
    bool m_zoomLoop = false;
    int64_t m_v0 = 0, m_v1 = 0;                       // visible timeline range (frames); m_v1 <= m_v0: whole song
    int m_colsV0 = -1, m_colsV1 = -1;
    int64_t viewStart() const;
    int64_t viewEnd() const;
    void updateView();
    bool m_loopOn = false;
    int64_t m_dragAnchor = 0;                         // ruler / shift-lane drag: fixed end
    int m_dragStartX = 0;
    bool m_dragMoved = false;
    int m_edge = -1;                                  // edge being dragged
};

} // namespace rm
