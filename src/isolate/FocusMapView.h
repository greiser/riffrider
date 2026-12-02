#pragma once
// Round 13 ("focus-any"): the Tune in map. Owned by: isolate piece.
//
// Draws the loop's sound energy (FocusMap.h) by frequency (across, 20 Hz - 20 kHz) and stereo position (down, left at the
// top) in one neutral color ramp, the box the player tuned, the live spectrum at the playhead as a thin line, and above the
// plot two readouts: the box (center Hz and note, width in semitones and Hz, stereo position and width) and the pointer
// (Hz, note, stereo position). Gestures (all through the panel, so the CLI and the self-test drive the same code):
//   - drag outside the box (or anywhere while the box is the whole sound, or with Ctrl): draw a new box
//   - drag inside the box: move it (its center sweeps through the spectrum and the stereo field)
//   - drag an edge or a corner: resize
//   - click (no drag) outside the box: the box's center jumps there
//   - double-click: the whole sound again
//   - wheel: move the center a semitone (Shift 5 cents, Ctrl an octave); Alt+wheel: wider / narrower; over the stereo
//     axis (left of the plot) the same for the stereo position and width
//   - hold the right button (or Alt + press): hear only the spot under the pointer
//   - keys (the map focused): Left / Right move, Alt+Left / Alt+Right or - / + narrower / wider, Up / Down the stereo
//     position, PageUp / PageDown the stereo width, Backspace Step back, Home the whole sound.
#include <wx/bitmap.h>
#include <wx/window.h>

#include <cstdint>
#include <memory>

namespace rm::isolate {

class IsolatePanel;
struct EnergyMap;

class FocusMapView : public wxWindow {
public:
    FocusMapView(IsolatePanel* owner, wxWindow* parent);

    wxRect plot() const;                 // the plot area in client pixels
    double xOf(double hz) const;
    double hzOf(double x) const;
    double yOf(double pan) const;
    double panOf(double y) const;
    int edgeX(int x) const;   // the plot's last column / row and beyond are its edge (20 kHz, R100)
    int edgeY(int y) const;
    void mapChanged();                   // a new energy map: re-render the picture

    // Synthetic input through the same handlers as the mouse (self-test, CLI).
    void simulatePress(double hz, double pan, bool shift = false, bool right = false, bool ctrl = false);
    void simulateMove(double hz, double pan, bool shift = false, bool ctrl = false);
    void simulateRelease();
    void simulateClick(double hz, double pan);
    void simulateDoubleClick(double hz, double pan);
    void simulateWheel(double hz, double pan, int steps, bool shift = false, bool ctrl = false, bool alt = false);
    void setHover(double hz, double pan);   // a simulated pointer (readout, screenshots)

    enum Drag : int { None = 0, Low = 1, High = 2, Top = 4, Bottom = 8, Move = 16, New = 32 };
    int lastDrag() const { return m_lastDrag; }
    int hitAt(int x, int y) const;
    // What the readouts said when last painted (report / audit).
    const wxString& boxReadout() const { return m_boxText; }
    const wxString& hoverReadout() const { return m_hoverText; }
    bool hoverShown() const { return m_hoverX >= 0; }
    double hoverHz() const { return m_hoverHz; }
    double hoverPan() const { return m_hoverPan; }
    wxRect boxRect() const;              // the box on screen (client pixels), empty while it is the whole sound

private:
    void onPaint(wxPaintEvent&);
    void drawStill(wxDC& dc, const wxRect& p, bool havePic);   // the still layer of the map
    void onDown(wxMouseEvent& e);
    void onMotion(wxMouseEvent& e);
    void onUp(wxMouseEvent& e);
    void onRightDown(wxMouseEvent& e);
    void onWheel(wxMouseEvent& e);
    void onDouble(wxMouseEvent& e);
    void press(int x, int y, bool shift, bool ctrl, bool right, bool alt);
    void move(int x, int y, bool shift, bool ctrl);
    void release();
    void wheel(int x, int y, int steps, bool shift, bool ctrl, bool alt);
    void updateHover(int x, int y);
    void renderPicture(const EnergyMap& m);

    IsolatePanel* m_owner;
    wxImage m_picImg;                    // the energy map, one pixel per cell
    wxBitmap m_pic;                      // ... scaled to the plot (rebuilt when either changes)
    wxSize m_picSize;
    wxBitmap m_static;                   // the still layer (ground, picture, grid, labels), redrawn when these change
    wxSize m_staticSize;
    uint64_t m_staticSerial = ~uint64_t(0);
    bool m_staticPic = false;
    uint64_t m_picSerial = ~uint64_t(0);
    int m_drag = None, m_lastDrag = None;
    bool m_listening = false;
    int m_downX = 0, m_downY = 0;
    bool m_moved = false;
    double m_lo0 = 0, m_hi0 = 0, m_pl0 = -1, m_ph0 = 1;   // the box at the press
    double m_hz0 = 0, m_pan0 = 0;                          // the press point
    int m_hoverX = -1, m_hoverY = -1;
    double m_hoverHz = 0, m_hoverPan = 0;
    wxString m_boxText, m_hoverText;
};

} // namespace rm::isolate
