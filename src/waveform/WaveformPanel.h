#pragma once
// WaveformPanel: the Practice tab's waveform editor view.
// Owned by: waveform piece (drawing, zoom/scroll UX, gestures).
//
// Layout (top to bottom): zoom navigator (overview of the whole song with the
// visible range boxed between two drag handles), adaptive time ruler (minutes
// down to 0.1 ms, plus sample numbers at sample level), the main area, and a
// status strip. The main area shows one of three views:
//   Waveform  one lane per channel (L/R) with a dB scale in the right gutter
//   Split     waveform lanes on top, spectral display below (drag the divider)
//   Spectrum  spectral display only
// The spectral display is a log-frequency heat map (A0..20 kHz, multi-
// resolution STFT, see WaveformSpectrum.h) with a piano-key / note-name scale
// in the gutter (the guitar's open strings E2 A2 D3 G3 B3 E4 are marked).
// The status strip holds an audio-editor-style Selection/View table (Start, End,
// Duration; click a value to type an exact time), zoom/cursor readouts and the
// zoom buttons (amplitude -/+, time -/+, full, to selection, zoom-to-time menu).
//
// Contract used by other modules:
//   setAudio(), setPlayhead()             - shell (PracticePanel) drives these
//   setView()/zoomToFit()/viewStart/End   - zoom API (also --zoom)
//   setLoopOverlay()                      - loop piece paints its region
//   onSeek(frame)                         - fired on click
//   onRangeSelected(a, b)                 - fired on drag-select (loop piece listens)
//   onRangeTyped(a, b)                    - fired when an exact selection is typed;
//                                           falls back to onRangeSelected when unset
//
// Interaction:
//   wheel / Ctrl+wheel / pinch   zoom around the pointer (animated)
//   Shift+wheel, horizontal wheel, middle/right drag, ruler drag  pan
//   Alt+wheel                    amplitude zoom (waveform) / frequency zoom (spectrum)
//   navigator: click to jump, drag the box to pan, drag its handles to zoom,
//             double-click to show the whole song
//   keys: + / - (or Up/Down) zoom, Shift+Up/Down amplitude, Left/Right pan,
//         Home/End, 0 or F full, Z zoom to selection/loop, S cycle
//         Waveform/Split/Spectrum, Shift+C center on playhead, P toggle follow
// During playback the view pages to keep the playhead visible (follow mode).
#include "audio/AudioTypes.h"
#include "waveform/WaveformPeaks.h"
#include "waveform/WaveformRaster.h"
#include "waveform/WaveformSpectrum.h"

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
class wxTextCtrl;

namespace rm {

enum class WaveView { Wave, Split, Spectrum };

class WaveformPanel : public wxWindow {
public:
    explicit WaveformPanel(wxWindow* parent);
    ~WaveformPanel() override;

    void setAudio(AudioDataPtr audio);
    // Same song, edited audio (edit piece): keeps the view (clamped), selection, loop overlay,
    // amplitude zoom and playhead. `pieces` (how the audio is made of buffers) lets the peaks reuse
    // every buffer's cached pyramid; `keep` (unchanged runs vs. the previous audio) lets the
    // spectrum move its analysis instead of redoing it. Null = rebuild from scratch.
    void replaceAudio(AudioDataPtr audio, const std::vector<AudioPiece>* pieces = nullptr,
                      const std::vector<AudioKeep>* keep = nullptr);
    // Live level preview (edit piece): [a, b) drawn with these gains, no audio copied; b <= a clears.
    void setDisplayGain(int64_t a, int64_t b, double gainL, double gainR);
    // Cost of the last replaceAudio: [0] peaks, [1] spectrum (ms).
    double lastReplaceMs(int i) const { return m_lastReplaceMs[i & 1]; }
    const WaveformPeaks& peaks() const { return m_peaks; }
    void setPlayhead(int64_t frame);
    int64_t playhead() const { return m_playhead; }

    // Visible window in source frames, [start, end). Clamped to the track.
    // Immediate (no animation).
    void setView(int64_t startFrame, int64_t endFrame);
    void zoomToFit();
    int64_t viewStart() const { return int64_t(m_vs); }
    int64_t viewEnd() const { return int64_t(std::ceil(m_ve)); }

    // Loop overlay (drawn semi-transparent). enabled=false (the loop is off) draws nothing.
    void setLoopOverlay(int64_t a, int64_t b, bool enabled);

    std::function<void(int64_t frame)> onSeek;
    std::function<void(int64_t a, int64_t b)> onRangeSelected;
    std::function<void(int64_t a, int64_t b)> onRangeTyped;
    // Drawn last, on top of everything (e.g. the count-in countdown); `area` = waveArea().
    std::function<void(wxDC& dc, const wxRect& area)> onPaintOverlay;
    // The edit selection changed (drag, Shift+click extend, typed fields, click = cleared:
    // a == b). Fired for every change, linked to the loop or not.
    std::function<void(int64_t a, int64_t b)> onSelectionChanged;
    // Linked: a drag / typed selection also sets the practice loop (onRangeSelected /
    // onRangeTyped, the pre-edit behavior). Unlinked (default): a drag sets the loop only while
    // the loop is on (round 9 loop-feel: the loop follows the highlight; Ctrl+drag highlights
    // without moving it); with the loop off the selection is only the edit selection and the
    // "Loop this" chip on it (or L, the Loop button) makes it the loop.
    void setSelectionLinkedToLoop(bool on) { m_linkLoop = on; }
    bool selectionLinkedToLoop() const { return m_linkLoop; }
    bool hasSelection() const { return m_hasSel; }
    int64_t selectionStart() const { return m_selA; }
    int64_t selectionEnd() const { return m_selB; }
    void clearSelection();
    // Bumped on every change of the edit selection, so the loop piece can tell whether the
    // selection is newer than its loop (turning the loop on then loops what is highlighted).
    uint64_t selectionSerial() const { return m_selSerial; }
    // Set by the loop piece: what a press at `p` grabs of the loop (LoopHit), so hovering there
    // shows the resize / move cursor and a tip instead of the I-beam.
    enum LoopHit { LoopHitNone = 0, LoopHitStart = 1, LoopHitEnd = 2, LoopHitMove = 3 };
    std::function<int(const wxPoint& p)> loopHitAt;
    // Round 9 loop-feel i2: on the time ruler and the bar ruler, a loop narrower than this is moved by a grip
    // this wide, centered on it (drawn as a pill); a wider loop is moved by its whole bar between the edges.
    static constexpr int kLoopMoveMinDip = 40;
    void loopMoveGripX(int xa, int xb, int& x0, int& x1) const;   // that ruler span (client x) for a loop xa..xb
    // Round 9 loop-feel: the "Loop this" chip drawn on a highlight that is not the loop. A click on
    // it calls onLoopHighlight (the loop piece loops exactly the highlight and plays it).
    std::function<void()> onLoopHighlight;
    // Round 9 loop-feel i4: set by the loop piece, the "Loop this" chip's tip and the lanes' tip line for a drag
    // while the loop is off, both saying what L does NOW (empty function: the built-in text).
    std::function<wxString()> chipTipText;
    // Recompute the tip (and cursor) under a pointer that rests on the waveform: the state changed without the
    // mouse moving (L, a click elsewhere, the loop timer). The tip shown is updated in place.
    void refreshHoverTip();
    wxRect loopChipRect() const;          // client rect of the chip (empty = not shown)
    // A short message over the lanes for a few seconds (e.g. "the loop moved to your highlight").
    void showToast(const wxString& text, int ms = 3500);
    // Mute the left (0) or right (1) output channel on / off (Mute L / Mute R buttons, Shift+L / Shift+R). The engine keeps
    // the state; the buttons show it and a muted channel's lane is dimmed.
    void toggleChannelMute(int channel);
    void syncChannelMute();   // redraw after the engine's mute changed elsewhere
    wxString toastText() const;           // the message shown now (empty = none)
    // What a drag started now would do: true = it becomes the loop (Link on, or the loop is on and
    // Ctrl is not held); the drag is then previewed as the new loop.
    bool dragSetsLoop(bool ctrl) const { return !ctrl && (m_linkLoop || m_loopOn); }
    // Live state for --loop-live-report: the cursor and tool tip the pointer shows now, the drag.
    wxString hoverCursorName() const { return m_cursorName; }
    wxString hoverTip() const { return m_tipNow; }
    bool selectDragActive() const { return m_drag == Drag::Select && m_dragMoved; }
    bool selectDragSetsLoop() const { return m_dragSetsLoop; }
    // The range a select drag in progress will make the loop (false when none): the loop lane draws it as the loop too.
    bool loopPreview(int64_t& a, int64_t& b) const
    {
        if (!(m_drag == Drag::Select && m_dragMoved && m_dragSetsLoop && m_selB > m_selA)) return false;
        a = m_selA; b = m_selB;
        return true;
    }

    // Coordinate helpers (client pixels <-> source frames).
    int64_t xToFrame(int x) const;
    int frameToX(int64_t f) const;
    // Client rect of the main area (waveform lanes and/or spectral display):
    // the area whose x maps to frames via xToFrame/frameToX. The navigator,
    // ruler, gutter and status strip lie outside.
    wxRect waveArea() const;
    // Client rect of the time ruler above the lanes (where the loop handles are drawn).
    wxRect rulerArea() const;
    // A slot in the status strip under the waveform for a control another piece owns (the edit
    // piece's Level control): reserves `width` px right of the Selection/View table (0 = none).
    // statusSlotRect() is the client rect to put that child window in (empty while the panel is too
    // small); the readouts move right of it and the strip never draws under it.
    void setStatusSlot(int width);
    wxRect statusSlotRect() const;
    static wxColour StatusBackground();   // ground color of the status strip
    // When the slot leaves too little room beside it for the full readouts (a 1280 px window), the strip
    // grows one row and the readouts (Zoom, Cursor + note, Amplitude, Spectrum) move to that row, whole.
    // Narrower still (a 1280 px window with the song list and the right column open), the buttons cannot
    // share a row with the table and the slot either: the strip stacks two tiers, table + slot on top,
    // readouts + buttons below (statusStacked()).
    bool statusTwoTier() const;
    bool statusStacked() const;
    // Round 8 focus mode: no status strip at all (no Selection/View table, Level slot, readouts or view /
    // zoom buttons); the lanes take its height. The keys (S, F, Z, +/-, P...) keep working.
    void setStatusHidden(bool hidden);
    bool statusHidden() const { return m_statusHidden; }
    int statusReadoutsDropped() const { return m_statusDropped; }   // tokens left out at the last paint (0 = all shown)
    wxString statusButtonLabel(int index) const;                   // for the self-test: button labels as laid out

    // ---- waveform-piece API (CLI, keys, buttons)
    void setViewExact(double start, double end, bool animate);   // fractional frames
    void zoomBy(double factor, double anchorFrame, bool animate); // factor > 1 zooms in
    void zoomToSelection();
    void zoomToSpan(double seconds, bool animate);                // keep the anchor (playhead/center)
    void zoomAround(double frame, double seconds, bool animate);
    void panBy(double fractionOfView, bool animate);
    void centerOnPlayhead();
    void setStyle(WaveStyle s);
    // Peak color of the lanes and overview (invalid = default cyan). Presentation only: the Practice tab
    // draws the guitar stem in the guitar color when "Guitar only" is on.
    void setPeakColor(const wxColour& c);
    WaveStyle style() const { return m_style; }
    void setViewMode(WaveView v);
    WaveView viewMode() const { return m_viewMode; }
    void setFreqRange(double lo, double hi);
    double freqLo() const { return m_fLo; }
    double freqHi() const { return m_fHi; }
    bool waitSpectrum(double timeoutSec) { return m_spec.wait(timeoutSec); }
    const Spectrogram& spectrogram() const { return m_spec; }
    void setFollowPlayhead(bool on) { m_follow = on; Refresh(false); }
    bool followPlayhead() const { return m_follow; }
    void setVerticalZoom(double z);
    double verticalZoom() const { return m_vzoom; }
    void setSelection(int64_t a, int64_t b);
    // Simulated pointer for screenshots: hover at `frame` (and `hz` over the spectrum, <= 0: none).
    void setHover(double frame, double hz);
    double minSpanFrames() const;

    // Timing of the most recent paint (for the --wave-bench log).
    struct PaintStats {
        double rasterMs = 0;      // lane raster (0 when served from cache)
        double specMs = 0;        // spectral columns + raster (0 when cached)
        double overviewMs = 0;    // overview raster (0 when cached)
        double composeMs = 0;     // whole off-screen compose incl. raster
        double blitMs = 0, textMs = 0, overlayMs = 0;   // compose breakdown
        bool rasterized = false;
        bool lineMode = false;
        bool specDetail = false;
    };
    const PaintStats& lastPaint() const { return m_stats; }
    // Runs a scripted zoom/pan/playhead sweep with synchronous repaints and
    // returns human-readable summary lines; optional per-frame CSV.
    std::vector<std::string> runBenchmark(const std::string& csvPath);
    // Drives the real mouse / wheel / key handlers with synthetic events
    // and checks the resulting view; returns PASS/FAIL lines.
    std::vector<std::string> runSelfTest(bool& allPassed);

    // Time text used by the Selection/View fields; parsing accepts
    // "m:ss.fff", "h:mm:ss.fff", seconds ("83.25", "83.25s"), "120ms" and
    // sample numbers ("3672000smp" or "#3672000").
    static wxString FormatClock(double seconds, int decimals);
    static bool ParseClock(const wxString& text, int sampleRate, double& framesOut);

private:
    struct Layout {
        wxRect overview, ruler, lanes, divider, spec, main, gutter, status;
        int waveW = 1;
    };
    enum class Drag { None, Select, Pan, RulerPan, OvMove, OvLeft, OvRight, Divider };
    enum class Hit { None, Overview, Ruler, Lanes, Spec, Divider, Gutter, Status };
    enum class Field { None = -1, SelStart, SelEnd, SelDur, ViewStart, ViewEnd, ViewDur };
    struct Button { wxRect r; int id; wxString label; bool active; int glyph; wxString tip; };

    Layout layout() const;
    Hit hitTest(const wxPoint& p) const;
    double fpp() const;                       // frames per pixel of the lanes
    double xToFrameD(double x) const;
    double frameToXD(double f) const;
    double ovFrameToX(double f, const Layout& L) const;
    double ovXToFrame(double x, const Layout& L) const;
    void ovBox(const Layout& L, int& x0, int& x1, wxRect& leftHandle, wxRect& rightHandle) const;
    double specYToFreq(double y, const Layout& L) const;
    double specFreqToY(double f, const Layout& L) const;
    void clampView(double& s, double& e) const;
    void applyView(double s, double e);       // sets current (no target change)
    void zoomFreq(double factor, double anchorHz);

    void render(wxDC& dc);
    bool ensureWave(const Layout& L);        // true when re-rasterized
    bool ensureSpec(const Layout& L);
    bool ensureOverview(const Layout& L);
    void buildGridAndTint(int width, std::vector<uint8_t>& grid, std::vector<uint8_t>* tint) const;
    void drawRuler(wxDC& dc, const Layout& L);
    void drawGutter(wxDC& dc, const Layout& L);
    void drawMuteShade(wxDC& dc, const Layout& L);
    void drawSpecGutter(wxDC& dc, const Layout& L);
    void drawStatus(wxDC& dc, const Layout& L);
    void drawButtons(wxDC& dc, const Layout& L);
    void drawOverlays(wxDC& dc, const Layout& L);   // static (cached in m_base)
    void drawDynamic(wxDC& dc, const Layout& L);    // per frame: status, hover, playhead
    std::vector<Button> buttons(const Layout& L) const;
    void onButton(int id);
    void showZoomMenu(const wxPoint& at);

    // Selection/View table
    struct FieldRect { Field f; wxRect r; };
    std::vector<FieldRect> fieldRects(const Layout& L) const;
    void selectionShown(int64_t& a, int64_t& b, bool& isLoop, bool& isPoint) const;
    int fieldDecimals() const;
    wxString fieldText(Field f) const;
    void beginEdit(Field f);
    void commitEdit();
    void cancelEdit();
    bool applyField(Field f, double frames);

    void OnPaint(wxPaintEvent&);
    void OnSize(wxSizeEvent&);
    void OnMouseDown(wxMouseEvent&);
    void OnMouseMove(wxMouseEvent&);
    void updateHover(const wxPoint& p, bool fromTimer);   // cursor + tip for a pointer at rest at p (no drag)
    void onDragMotion(wxMouseEvent& e, const wxPoint& p, const Layout& L);
    int m_cursorNow = -1;
    void OnMouseUp(wxMouseEvent&);
    void OnDoubleClick(wxMouseEvent&);
    void OnOtherDown(wxMouseEvent&);
    void OnOtherUp(wxMouseEvent&);
    void OnLeave(wxMouseEvent&);
    void OnWheel(wxMouseEvent&);
    void OnKey(wxKeyEvent&);
    void OnCaptureLost(wxMouseCaptureLostEvent&);
    void OnAnimTimer(wxTimerEvent&);
    void OnSpecTimer(wxTimerEvent&);
    void stepAnimation(double dt);
    void OnZoomGesture(wxZoomGestureEvent&);
    void OnPanGesture(wxPanGestureEvent&);
    void endDrag();

    AudioDataPtr m_audio;
    WaveformPeaks m_peaks;
    double m_lastReplaceMs[2] = {0, 0};
    Spectrogram m_spec;
    WaveStyle m_style = WaveStyle::Classic;
    wxColour m_peakColor;
    WaveView m_viewMode = WaveView::Wave;
    double m_splitFrac = 0.42;                // waveform share of the main area in Split
    double m_fLo = 50, m_fHi = 10000;         // spectral display range (Hz)
    double m_vs = 0, m_ve = 0;                // current view (fractional frames)
    double m_ts = 0, m_te = 0;                // animation target
    double m_as = 0, m_ae = 0;                // animation start
    double m_animT = 0;                       // seconds into the current animation
    bool m_animating = false;
    wxTimer m_anim, m_specTimer;
    long long m_animLastUs = 0;
    double m_vzoom = 1.0;
    bool m_follow = true;
    int64_t m_playhead = 0;
    int64_t m_loopA = 0, m_loopB = 0;
    bool m_loopOn = false;
    int64_t m_selA = 0, m_selB = 0;
    bool m_hasSel = false;
    uint64_t m_selSerial = 0;
    bool m_linkLoop = false;
    // round 9 loop-feel
    bool m_dragSetsLoop = false;              // the select drag in progress becomes the loop on release
    bool m_chipDown = false;                  // pressed on the "Loop this" chip (acts on release)
    bool m_chipHover = false;
    wxString m_toast;
    long long m_toastUntilMs = 0;
    wxTimer m_toastTimer;
    wxString m_cursorName, m_tipNow;
    // The loop and selection as drawn: a select drag that will become the loop is drawn as the loop.
    void shownRanges(int64_t& la, int64_t& lb, int& loopMode, int64_t& sa, int64_t& sb) const;

    Drag m_drag = Drag::None;
    int m_dragX0 = 0, m_dragY0 = 0;
    double m_dragVs0 = 0, m_dragVe0 = 0, m_dragFrame0 = 0, m_dragSplit0 = 0;
    bool m_dragMoved = false;
    int m_hoverX = -1, m_hoverY = -1;
    Hit m_hoverHit = Hit::None;
    int m_hoverButton = -1;
    double m_gestureSpan0 = 0, m_gestureAnchor = 0, m_gestureFx = 0.5;

    wxTextCtrl* m_edit = nullptr;
    Field m_editField = Field::None;

    // caches
    wxBitmap m_back, m_base, m_waveBmp, m_specBmp, m_ovBmp, m_ovDim;
    struct WaveKey {
        double vs = -1, ve = -1; int w = 0, h = 0; int style = -1; double vz = 0; const void* audio = nullptr;
        int64_t loopA = 0, loopB = 0; int loopMode = 0; int64_t selA = 0, selB = 0;
        bool operator==(const WaveKey&) const = default;
    };
    WaveKey m_waveKey;
    WaveKey overlayKey(int w, int h) const;   // view + loop/selection tint state for a raster
    struct SpecKey {
        WaveKey wave; double fLo = 0, fHi = 0; int gen = -1;
        bool operator==(const SpecKey&) const = default;
    };
    SpecKey m_specKey;
    struct ColKey {
        double vs = -1, fpp = -1; int w = 0, gen = -1;
        bool operator==(const ColKey&) const = default;
    };
    ColKey m_colKey;
    std::vector<uint8_t> m_specCols;
    struct OvKey { int w = 0, h = 0; int style = -1; const void* audio = nullptr; };
    OvKey m_ovKey;
    PaintStats m_stats;
    bool m_baseDirty = true;                  // static layer must be redrawn
    wxBitmap m_btnBmp;                        // status-strip buttons (cached)
    int m_btnKey = -1;
    wxSize m_btnSize;
    mutable std::vector<Button> m_btnCache;    // buttons() layout, keyed by status rect + state
    mutable wxRect m_btnCacheRect;
    mutable int m_btnCacheKey = -1;
    // Status strip geometry: Selection/View columns, the reserved slot, where the readouts start.
    struct StatusGeom {
        int col[3] = {0, 0, 0};
        int fieldW = 0;
        wxRect slot;
        int readX = 0;
        bool twoTier = false;   // readouts on their own row under the table / slot / buttons
        int readRowY = 0;
        bool stacked = false;   // narrow panel: table + slot on top, readouts + buttons on a tier below
        int tierY = 0;          // top of that lower tier
    };
    StatusGeom statusGeom(const Layout& L) const;
    int m_slotW = 0;
    bool m_statusHidden = false;
    bool twoTierFor(int width) const;
    bool stackedFor(int width) const;
    mutable int m_oneTierMinW = -1, m_oneTierKey = -1;
    mutable int m_stackMinW = -1;   // below this panel width the buttons cannot share the table's tier   // panel width the one-tier strip needs (lazy)
    mutable int m_statusDropped = 0;
};

} // namespace rm
