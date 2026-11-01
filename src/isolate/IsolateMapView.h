#pragma once
// The solo map view of the Isolate panel (round 7). Owned by: isolate piece.
//
// Frequency (log axis, labeled with notes and Hz) across, stereo position (left at the top, center,
// right at the bottom) down. Brightness = where the loop's sound sits; amber = likely guitar (the guitar
// stem when the song is split, else the built-in analysis; SoloMap.h). The kept region is a rectangle:
//   - drag on the map to draw a new region; drag its edges (or corners) to resize, inside it to move it (inside a
//     region of the whole stereo width, or with Ctrl, a drag draws a new one);
//     with Snap the frequency edges land on notes (Shift: free)
//   - click an edge to select it; Left/Right move a frequency edge a semitone (Shift 5 cents, Ctrl+Shift
//     1 cent), Up/Down move a stereo edge 0.04 (Shift 0.01); Tab selects the next edge
//   - right button held (or Alt + left button): hear just that small spot of the loop (a semitone and a
//     half around the pointer, +-0.12 in stereo position), following the pointer, until released
//   - the cells sounding at the playhead are outlined (a time slice that follows playback)
//   - iteration 2: the numbered spots (SoloMap.h: where the guitar sounds most alone, 1 = the best guess) are
//     outlined with their number; a click on the number (or keys 1 / 2 / 3) makes that spot the region, to hear
//     and fine-tune from there. While a region is drawn its estimated gain is shown ("about +N dB").
//     Iteration 3: a press on a number that turns into a drag (the pointer moves more than a few pixels before
//     the release) draws a new region from there instead; only a click picks the spot.
//   - iteration 3: "Louder here" (panel chip) hatches the cells louder in the loop than in the rest of the song.
//   - iteration 4: the spots are lit. While no region is drawn the map outside the spots is veiled (kSpotVeil) and
//     the pixels inside each spot are brighter (spot 1 the most), so the cleanest guitar is the brightest thing on
//     the map; spot 1 says its notes ("start here: E7 - G7") and the legend says to keep the box tight.
#include <wx/bitmap.h>
#include <wx/dc.h>
#include <wx/window.h>

#include <cstdint>
#include <memory>
#include <vector>

namespace rm::isolate {

class IsolatePanel;
struct SoloMap;

class MapView : public wxWindow {
public:
    enum class Drag { None, New, Move, Low, High, PanLo, PanHi, LowPanLo, LowPanHi, HighPanLo, HighPanHi, SpotListen };

    MapView(IsolatePanel* owner, wxWindow* parent);
    bool AcceptsFocus() const override { return true; }

    wxRect plot() const;
    double xOf(double hz) const;
    double hzOf(double x) const;
    double yOf(double pan) const;
    double panOf(double y) const;

    // Synthetic gestures for the self-test / CLI (the same code as the mouse handlers).
    void simulatePress(double hz, double pan, bool shift = false, bool right = false);
    void simulateMove(double hz, double pan, bool shift = false);
    void simulateRelease();
    bool simulateSpotClick(int i);   // a click on spot i's number (false: no such spot on the map)
    bool simulateSpotDrag(int i, int dx, int dy);   // a drag that starts on spot i's number (dx, dy pixels, 8 moves)
    Drag lastDrag() const { return m_lastDrag; }
    void mapChanged() { m_imgSerial = ~0ull; Refresh(false); }   // rebuild the picture
    void setSliceOn(bool on) { m_slice = on; Refresh(false); }
    // What the map shows (for the CLI report): 0 = no map yet, 1 = energy only, 2 = with the guitar highlight.
    int shownStage() const { return m_stage; }
    // The map alone at a given size as a PNG (the window's own drawing code; screenshots of the map).
    bool saveImage(const wxString& path, wxSize size);
    void setShowFocus(bool on) { m_showFocus = on; Refresh(false); }   // draw the selected edge as if focused
    // Iteration 4 (self-test): paint at `size` and measure the mean brightness (0..255) inside spot 1 and over the
    // rest of the plot outside every spot; false without spots.
    bool measureSpotLight(wxSize size, double& inside, double& outside);

private:
    Drag hit(int x, int y) const;
    void onDown(wxMouseEvent& e);
    void onRightDown(wxMouseEvent& e);
    void onMotion(wxMouseEvent& e);
    void onUp(wxMouseEvent& e);
    void endDrag();
    void onPaint(wxPaintEvent&);
    void paint(wxDC& dc);
    wxSize size() const;
    void buildImage(const SoloMap& m, const wxRect& pr);
    void region(double& lo, double& hi, double& pl, double& ph) const;

    IsolatePanel* m_owner;
    Drag m_drag = Drag::None, m_lastDrag = Drag::None;
    int m_downX = 0, m_downY = 0;
    double m_downLo = 0, m_downHi = 0, m_downPl = -1, m_downPh = 1;
    int m_hoverX = -1, m_hoverY = -1;
    wxBitmap m_img;
    uint64_t m_imgSerial = ~0ull;
    wxSize m_imgSize;
    bool m_slice = true;
    int m_stage = 0;
    wxSize m_forced;           // saveImage(): paint at this size instead of the window's
    bool m_showFocus = false;
    std::vector<wxRect> m_badges;   // the numbered spots' click targets (as last painted)
    int m_pendingSpot = -1;         // pressed on this spot's number: a click picks it, a drag draws a region
    int spotAt(int x, int y) const;
};

} // namespace rm::isolate
