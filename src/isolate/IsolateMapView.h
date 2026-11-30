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
//     the map; spot 1 says its notes ("start here: E7 - G7").
//   - iteration 5: guided and good-sounding. The spots keep the guitar's tone (SoloMap.h). A fresh load (no box chosen
//     for the song yet) shows that guidance at once, not a box for the default band (outlined faintly); the line above
//     the map gives box 1's estimate; spot 1's caption is placed where it covers no other spot or number. While a box
//     is drawn, resized or moved a readout next to it estimates how much it isolates and how much of the guitar it
//     keeps, warning when it gets thin or too wide (painted here, no re-layout during the drag). Between cells the
//     picture blends only near their borders, and lit spots keep their colors (brighter, not whiter). "Bigger map"
//     (panel chip) lets the map take the waveform's place.
//   - iteration 6: nothing crowds. Numbers and spot 1's caption go where they cover no other spot, number or handle (least
//     overlap); the caption is a short "start here" and the guidance line above the plot gives box 1's edges (notes, Hz,
//     stereo range) and estimate; the spots appear with the finished map (they never move once shown); once a box is drawn
//     the spot it covers is not drawn over its handles, and while it is being drawn the spots are faint, unnumbered
//     outlines. Bigger map also takes the panel's width (IsolatePanel::applyWide).
//   - round 9 ("iso-guided"): the guidance says to use box 1 as it is (its caption "start here"; the line above the plot gives
//     its edges, its estimate and what an octave wider costs; the panel's guidance card says it too, with "Use box 1"). A box
//     widened so far that it lets the band back in is flagged at once in the readout during the drag and, after it, in a
//     callout with Step back (Backspace) and Keep wider (IsolatePanel::widenWarning / stepBack / keepWider). Iteration 2: the
//     box is measured against an anchor (box 1 or the box last picked, drawn elsewhere or kept), not the box before each
//     step, by a score of the readout's drop (capped) and the plain share's (IsolatePanel.cpp kWarnScoreDb); a readout or
//     callout with no free place in the plot goes to the map's title row (it never covers a spot or a number).
#include <wx/bitmap.h>
#include <wx/graphics.h>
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
    // Iteration 5 (screenshots, self-test): draw the live readout as during a drag; where the readout and spot 1's
    // caption were last painted (empty = not shown).
    void setForceReadout(bool on) { m_forceReadout = on; Refresh(false); }
    wxRect readoutRect() const { return m_readout; }
    // Iteration 8: where the fine-adjust hint and the drawn box were last painted (empty = not shown / no box drawn).
    wxRect hintRect() const { return m_hint; }
    wxRect boxRect() const { return m_box; }
    // Round 9: the widening warning's callout after the gesture and its two buttons (empty = not shown); a click on
    // Step back / Keep wider through the mouse handler (false: the button is not shown).
    wxRect warnRect() const { return m_warn; }
    wxRect stepButtonRect() const { return m_stepBtn; }
    wxRect keepButtonRect() const { return m_keepBtn; }
    bool simulateWarnClick(bool stepBack);
    // Paint once at `size` into a bitmap (self-test); plotAt() is that paint's plot rectangle.
    void paintAt(wxSize size);
    wxRect plotAt() const { return m_lastPlot; }
    bool captionClear() const { return m_captionClear; }   // spot 1's caption covers no other spot and no number
    wxRect captionRect() const { return m_caption; }
    const std::vector<wxRect>& badgeRects() const { return m_badges; }   // empty rect = that spot's number not drawn
    const std::vector<wxRect>& spotRects() const { return m_spotRects; }  // iteration 6 (layout checks)
    const std::vector<wxString>& paintedTexts() const { return m_texts; }
    const std::vector<wxString>& clippedTexts() const { return m_clipped; }   // round 11 iteration 2: painted past the window's edge   // round 10: what the last paint wrote (the report)

private:
    Drag hit(int x, int y) const;
    // round 11 iteration 2: in the stem state, on a box as wide as the map, a press in the top (L) or bottom (R) row or on
    // that edge inside the box's band: PanLo / PanHi (that stereo edge only, never a new box); else Drag::None
    Drag stemBorderAt(int x, int y) const;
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
    // Round 11 ("iso-trim"): a drag that started on a full-width box's top or bottom edge (the map's border, the L / R rows):
    // the stereo edge it moves while the pointer goes up or down (stopped, in the stem state, before the box holds less than
    // kBorderMinKeepDb of the separated guitar through its mask), a new box from the press point once it moves sideways off the border row (m_newFromBorder).
    Drag m_borderEdge = Drag::None;
    bool m_newFromBorder = false;
    // round 12 iteration 2: pressed on one edge of box 1 while the map still guides: a drag across that edge's direction
    // (up or down from a frequency edge, sideways from a stereo edge) draws a new box from the press point instead
    bool m_guideEdge = false;
    bool m_stemBorder = false;   // round 11 iteration 2: this drag is a stem-state border drag (stays an edge move)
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
    bool m_forceReadout = false;
    wxRect m_readout, m_caption, m_lastPlot, m_hint, m_box;
    wxRect m_warn, m_stepBtn, m_keepBtn;   // round 9
    bool m_captionClear = true;
    std::vector<wxRect> m_spotRects;   // iteration 6: the spots' boxes as last painted (empty = not drawn)
    int spotAt(int x, int y) const;
    std::vector<wxString> m_texts, m_clipped;
    // round 11 iteration 2: a text that runs past the map window's edge is recorded as cut off (the report's layout)
    void drawText(wxGraphicsContext* g, const wxString& t, double x, double y)
    {
        m_texts.push_back(t);
        double w = 0, h = 0;
        g->GetTextExtent(t, &w, &h);
        if (x < -0.5 || x + w > GetClientSize().x + 0.5 || y < -0.5 || y + h > GetClientSize().y + 0.5) m_clipped.push_back(t);
        g->DrawText(t, x, y);
    }
};

} // namespace rm::isolate
