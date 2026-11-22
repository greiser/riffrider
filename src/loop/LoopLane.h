#pragma once
// LoopLane: a strip directly above the waveform (same width and zoom) showing
// section chips, a bar ruler, and the loop bracket with draggable A/B handles.
// Owned by: loop/region piece.
//
// Mouse: drag a handle to move an edge, drag inside the bracket to move the
// whole loop, drag anywhere else to select a new loop, click a section chip to
// loop it, double-click a chip to rename, right-click for a menu. Snapping as
// in LoopControls::snap (hold Alt to bypass). With no sections the chip row
// shows a "Detect sections" chip (sections are only ever detected on request).
#include "audio/AudioTypes.h"

#include <wx/colour.h>
#include <wx/string.h>
#include <wx/window.h>

#include <string>

namespace rm {

class LoopControls;

wxString FormatClock(int64_t frames, bool fine);          // "1:23.45" / "1:23"
wxColour SectionColor(const std::string& name);          // stable color per name

class LoopLane : public wxWindow {
public:
    LoopLane(wxWindow* parent, LoopControls* loop);
    void tick();                                          // UI timer: repaint on view/playhead change
    // Section whose chip is drawn on top at client x (-1 = none). Paint, clicks and
    // the self-test all use this one rule, so what you see is what you hit.
    int chipAtX(int x) const;
    // The empty strip's "Detect sections" chip (empty while there are sections or no bar grid yet),
    // in client coordinates.
    wxRect detectRect() const;

private:
    enum class Drag { None, Pending, NewLoop, EdgeA, EdgeB, Move };
    void onPaint(wxPaintEvent&);
    void onDown(wxMouseEvent&);
    void onMove(wxMouseEvent&);
    void onUp(wxMouseEvent&);
    void onDClick(wxMouseEvent&);
    void onRight(wxMouseEvent&);
    int64_t xToFrame(int x) const;
    int frameToX(int64_t f) const;
    int sectionAtX(int x, int y) const;
    int chipHeight() const;
    Drag hitTest(int x, int y) const;

    LoopControls* m_loop;
    int64_t m_lastVs = -1, m_lastVe = -1, m_lastPh = -1;
    int64_t m_lastPreviewA = -1, m_lastPreviewB = -1;   // the waveform drag drawn as the loop (round 9)
    Drag m_drag = Drag::None;
    Drag m_pendingKind = Drag::None;
    int m_downX = 0, m_downY = 0;
    int64_t m_downFrame = 0, m_origA = 0, m_origB = 0;
    bool m_armedA = false, m_armedB = false;   // LoopControls::snapDrag
    int64_t m_guide = -1;                                 // snapped position being dragged
    int m_hoverSection = -1;
    bool m_hoverDetect = false;
    bool m_downOnDetect = false;
};

} // namespace rm
