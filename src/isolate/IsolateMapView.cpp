#include "isolate/IsolateMapView.h"

#include "app/AppContext.h"
#include "isolate/IsolatePanel.h"
#include "isolate/SoloFit.h"
#include "isolate/SoloMap.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/dcmemory.h>
#include <wx/geometry.h>
#include <wx/image.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <vector>

namespace rm::isolate {

namespace {
const ui::Rgb kLikely{255, 178, 72};       // "likely guitar" on the map (amber: stands apart from the accent)
const ui::Rgb kSpotC{255, 236, 200};       // the numbered spots' outline
const ui::Rgb kSpotGlow{255, 226, 150};    // iteration 4: the light inside the spots
constexpr float kSpotLit1 = 1.75f, kSpotLit = 1.35f;   // iteration 4: brightness inside spot 1 / spots 2, 3
constexpr int kSpotVeil = 125;             // iteration 4: the veil outside the spots while no region is drawn (alpha)
constexpr double kMinPanW = 0.08;          // the region is at least one map row high
constexpr int kGuideCrossPx = 24;          // round 12 iteration 2: a drag from box 1's edge across it this far draws a new box (DIP)
constexpr int kBorderSidePx = 12;          // round 11: a drag from the map's border edge draws a new box past this sideways (DIP)
constexpr double kBorderMinKeepDb = -6.0;  // round 11: ... and, moving the stereo edge in the stem state, keeps this much of the
                                           // separated guitar through the box's mask (SoloMap.h StemBoxKeptDb)
constexpr double kSpotSt = 1.0;        // listening spot: +-1 semitone ...
constexpr double kSpotPan = 0.12;      // ... and +-0.12 in stereo position around the pointer
wxColour A(ui::Rgb c, int alpha) { return ui::C(c, alpha); }
// Iteration 5: the live readout's verdict on a box from its estimated gain and the guitar it keeps (dB). A box that
// keeps less than kThinDb of the loop's guitar sounds thin (the guitar's tone is mostly outside it); one that isolates
// less than kWideDb keeps most of the band with the guitar.
// Round 9 iteration 3: the guitar kept is judged by the guidance card's own words (SoloMap.h ToneOf): "good" only where
// the card says "keeps its tone", and a box between that and thin keeps the guitar's notes, a little thinner, with no
// advice to widen it (iteration 2's "a little thin: widen it" on box 1 contradicted the card's "use it as it is").
// Round 10 ("iso-stem"): the verdict judges the isolation only. The mix-only estimate cannot tell how much of the guitar's
// tone a box keeps (the round 9 verifier: box 1 kept -8.2 dB of the guitar on the 13 eval excerpts where the readout said
// better), so nothing here says a box keeps the tone or shows the guitar kept from that estimate; a clean guitar needs the
// stems (the panel says so and offers the separation). With the stems the readout says how much of the separated guitar a
// box keeps, measured on the stem.
// Round 11 ("iso-trim"): no verdict from the mix-only estimate at all (JudgeBox is gone): on the 13 eval excerpts and the
// 29 dev windows it was off by more than the error it stated, so the readout gives the box's range, a fact, and nothing
// it cannot back.
struct Verdict { const char* text; ui::Rgb color; };
int KeepPct(double keepDb) { return int(std::lround(100.0 * std::pow(10.0, std::min(0.0, keepDb) / 10.0))); }
} // namespace

MapView::MapView(IsolatePanel* owner, wxWindow* parent) : wxWindow(parent, wxID_ANY), m_owner(owner)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(FromDIP(420), FromDIP(170)));
    Bind(wxEVT_PAINT, &MapView::onPaint, this);
    Bind(wxEVT_LEFT_DOWN, &MapView::onDown, this);
    Bind(wxEVT_RIGHT_DOWN, &MapView::onRightDown, this);
    Bind(wxEVT_MOTION, &MapView::onMotion, this);
    Bind(wxEVT_LEFT_UP, &MapView::onUp, this);
    Bind(wxEVT_RIGHT_UP, &MapView::onUp, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { endDrag(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { m_hoverX = m_hoverY = -1; Refresh(false); });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (!m_owner->sendMapKey(e.GetKeyCode(), e.ShiftDown(), e.ControlDown())) e.Skip();
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    // round 11 ("iso-trim"): one tip for every state, no part names and no numbers from the mix-only estimate
    SetToolTip("Where the loop's sound sits: frequency across, stereo position down (left at the top). Bright = loud. "
               "With the song's stems the map is the separated guitar itself and Isolate plays the whole guitar; a box you draw "
               "narrows it, and the readout says how much of the separated guitar the box keeps (measured on the stem). "
               "Without the stems amber is the built-in analysis's guess of the guitar from the mix and the numbered boxes are "
               "places to try first (click a number, or press 1, 2, 3); a box then keeps everything in its range, the band too: "
               "Separate stems splits the song. Drag your own box; drag its edges or drag inside it to move it (Ctrl+drag: a new "
               "box; on a box as wide as the map a drag from its top or bottom row moves only that stereo edge with the stems, "
               "and draws a new box when it goes sideways too without them) (Snap puts the frequency "
               "edges on notes, Shift drags freely). Click an edge, then Left/Right move a frequency edge a semitone (Shift 5 "
               "cents, Ctrl+Shift 1 cent), Up/Down a stereo edge (Shift: finer), Tab the next edge. Hold the right mouse button "
               "(or Alt + click) to hear just that spot. When a box is made much wider than the one before, the map says so and "
               "offers Step back (Backspace) to the box before. Bigger map gives the map the waveform's room.");
}

wxRect MapView::plot() const
{
    const wxSize s = size();
    const int l = FromDIP(30), r = FromDIP(44), t = FromDIP(42), b = FromDIP(34);
    return wxRect(l, t, std::max(10, s.x - l - r), std::max(10, s.y - t - b));
}
double MapView::xOf(double hz) const
{
    const wxRect p = plot();
    return p.x + std::log(std::clamp(hz, kMapLoHz * 0.5, kMapHiHz * 2) / kMapLoHz) / std::log(kMapHiHz / kMapLoHz) * p.width;
}
double MapView::hzOf(double x) const
{
    const wxRect p = plot();
    return std::clamp(kMapLoHz * std::exp((x - p.x) / p.width * std::log(kMapHiHz / kMapLoHz)), kMinHz, kMaxHz);
}
double MapView::yOf(double pan) const
{
    const wxRect p = plot();
    return p.y + (std::clamp(pan, -1.0, 1.0) + 1.0) / 2.0 * p.height;
}
double MapView::panOf(double y) const
{
    const wxRect p = plot();
    return std::clamp((y - p.y) / p.height * 2.0 - 1.0, -1.0, 1.0);
}

void MapView::region(double& lo, double& hi, double& pl, double& ph) const
{
    const Params& p = m_owner->params();
    lo = p.lowHz;
    hi = p.highHz;
    pl = p.panOn ? p.panLo : -1.0;
    ph = p.panOn ? p.panHi : 1.0;
}

MapView::Drag MapView::hit(int x, int y) const
{
    // no box yet: a drag draws one. Round 12 iteration 3: while the map still guides (box 1 put on by the guidance, not yet
    // touched) every drag draws the player's own box, from its edges too: iteration 2 let a drag along one of box 1's edges
    // resize it (a 238 Hz - 1.25 kHz drag that started on its edge left a one-semitone box). Box 1's edges move once it is
    // the player's (picked by its number, or Use box 1), and with the edge keys.
    if (m_owner->guiding()) return Drag::None;
    double lo, hi, pl, ph;
    region(lo, hi, pl, ph);
    const wxRect pr = plot();
    const double xl = std::clamp(xOf(lo), double(pr.x), double(pr.GetRight())), xh = std::clamp(xOf(hi), double(pr.x), double(pr.GetRight()));
    const double yt = yOf(pl), yb = yOf(ph), tol = FromDIP(7);
    const bool inX = x >= xl - tol && x <= xh + tol, inY = y >= yt - tol && y <= yb + tol;
    if (!inX || !inY) return Drag::None;
    const bool nl = std::abs(x - xl) <= tol, nh = std::abs(x - xh) <= tol, nt = std::abs(y - yt) <= tol, nb = std::abs(y - yb) <= tol;
    const bool low = nl && (!nh || std::abs(x - xl) <= std::abs(x - xh));
    const bool high = nh && !low;
    const bool top = nt && (!nb || std::abs(y - yt) <= std::abs(y - yb));
    const bool bot = nb && !top;
    if (low && top) return Drag::LowPanLo;
    if (low && bot) return Drag::LowPanHi;
    if (high && top) return Drag::HighPanLo;
    if (high && bot) return Drag::HighPanHi;
    if (low) return Drag::Low;
    if (high) return Drag::High;
    if (top) return Drag::PanLo;
    if (bot) return Drag::PanHi;
    return Drag::Move;
}

MapView::Drag MapView::stemBorderAt(int x, int y) const
{
    if (!m_owner->stemState()) return Drag::None;
    const Params& p = m_owner->params();
    if (p.panOn && (p.panLo > -1.0 || p.panHi < 1.0)) return Drag::None;   // not as wide as the map
    const wxRect pr = plot();
    const double tol = FromDIP(7), row = std::max(tol, pr.height / double(kMapRows));
    const double xl = std::max(double(pr.x), xOf(p.lowHz)), xh = std::min(double(pr.GetRight()), xOf(p.highHz));
    if (x < xl - tol || x > xh + tol) return Drag::None;
    // the box's own frequency edges (a band narrower than the map) keep their meaning
    if ((xOf(p.lowHz) > pr.x + 1 && std::abs(x - xOf(p.lowHz)) <= tol) || (xOf(p.highHz) < pr.GetRight() - 1 && std::abs(x - xOf(p.highHz)) <= tol))
        return Drag::None;
    if (y <= pr.y + row) return Drag::PanLo;
    if (y >= pr.GetBottom() - row) return Drag::PanHi;
    return Drag::None;
}

int MapView::spotAt(int x, int y) const
{
    for (size_t i = 0; i < m_badges.size(); ++i)
        if (m_badges[i].Contains(x, y)) return int(i);
    return -1;
}

bool MapView::simulateSpotClick(int i)
{
    if (m_badges.empty()) {   // not painted yet (a hidden window): lay the spots out once
        wxBitmap bmp(std::max(1, size().x), std::max(1, size().y), 24);
        wxMemoryDC dc(bmp);
        paint(dc);
    }
    if (i < 0 || i >= int(m_badges.size())) return false;
    if (m_badges[size_t(i)].IsEmpty()) { m_owner->applySpot(i); return true; }   // its number is not drawn (the box drawn is that spot)
    const wxPoint c = m_badges[size_t(i)].GetPosition() + wxSize(m_badges[size_t(i)].width / 2, m_badges[size_t(i)].height / 2);
    wxMouseEvent d(wxEVT_LEFT_DOWN);
    d.SetPosition(c);
    d.m_leftDown = true;
    onDown(d);
    endDrag();
    return true;
}

bool MapView::simulateWarnClick(bool stepBack)
{
    {   // the buttons where the window has them now
        wxBitmap bmp(std::max(1, size().x), std::max(1, size().y), 24);
        wxMemoryDC dc(bmp);
        paint(dc);
    }
    const wxRect r = stepBack ? m_stepBtn : m_keepBtn;
    if (r.IsEmpty()) return false;
    wxMouseEvent d(wxEVT_LEFT_DOWN);
    d.SetPosition(wxPoint(r.x + r.width / 2, r.y + r.height / 2));
    d.m_leftDown = true;
    onDown(d);
    endDrag();
    return true;
}

bool MapView::simulateSpotDrag(int i, int dx, int dy)
{
    if (m_badges.empty()) {
        wxBitmap bmp(std::max(1, size().x), std::max(1, size().y), 24);
        wxMemoryDC dc(bmp);
        paint(dc);
    }
    if (i < 0 || i >= int(m_badges.size())) return false;
    if (m_badges[size_t(i)].IsEmpty()) return false;
    const wxPoint c = m_badges[size_t(i)].GetPosition() + wxSize(m_badges[size_t(i)].width / 2, m_badges[size_t(i)].height / 2);
    wxMouseEvent d(wxEVT_LEFT_DOWN);
    d.SetPosition(c);
    d.m_leftDown = true;
    onDown(d);
    for (int k = 1; k <= 8; ++k) {
        wxMouseEvent m(wxEVT_MOTION);
        m.SetPosition(wxPoint(c.x + dx * k / 8, c.y + dy * k / 8));
        m.m_leftDown = true;
        onMotion(m);
    }
    endDrag();
    return true;
}

void MapView::onDown(wxMouseEvent& e)
{
    if (!HasFocus()) SetFocus();
    if (e.AltDown()) { onRightDown(e); return; }
    const int x = e.GetX(), y = e.GetY();
    // Round 9: the widening warning's buttons
    if (!m_stepBtn.IsEmpty() && m_stepBtn.Contains(x, y)) { m_owner->stepBack(); Refresh(false); return; }
    if (!m_keepBtn.IsEmpty() && m_keepBtn.Contains(x, y)) { m_owner->keepWider(); Refresh(false); return; }
    // A spot's number: a click there makes that spot the region (on release); a drag that starts on it draws a
    // new region like anywhere else on the map (the number must not swallow the start of a rectangle).
    m_pendingSpot = spotAt(x, y);
    m_drag = m_pendingSpot >= 0 ? Drag::New : hit(x, y);
    // Inside a region that spans the whole stereo width (a plain band, e.g. a preset or a fit), or with
    // Ctrl held, a drag draws a new region; inside a narrower one it moves it. Round 12 iteration 2: inside box 1 while the
    // map still guides (box 1 put on by the guidance, not yet touched) a drag draws the player's own box too: box 1 without
    // the stems is now the box the range vouches for most, often wide over the guitar's region, and a drag there meant to
    // draw a box moved it instead (its edges still resize it).
    m_newFromBorder = false;
    m_borderEdge = Drag::None;
    {
        const Params& p = m_owner->params();
        const bool fullWidth = !p.panOn || (p.panLo <= -1.0 && p.panHi >= 1.0);
        if (m_drag == Drag::None || (m_drag == Drag::Move && (fullWidth || e.ControlDown() || m_owner->guiding()))) m_drag = Drag::New;
        // Round 11 ("iso-trim"): on a box as wide as the map its top and bottom edges ARE the map's border (the L and R rows).
        // A drag that started there took the stereo edge along and, dragged down (or up) past most of the map, left a sliver
        // of the stereo field: the round 10 verifier drew boxes from the L row and silenced the guitar. Now that drag moves
        // the stereo edge only while it goes up or down (in the stem state the edge stops before the box would hold less
        // than kBorderMinKeepDb of the separated guitar through its mask), and draws a new box from the press point as soon
        // as it moves sideways off the border's row, as a press anywhere else inside that box does. A frequency edge that is not at the map's border keeps
        // its corner (Low / High).
        if (fullWidth) {
            const wxRect pr = plot();
            const bool lowAtBorder = xOf(p.lowHz) <= pr.x + 1, highAtBorder = xOf(p.highHz) >= pr.GetRight() - 1;
            switch (m_drag) {
            case Drag::PanLo: case Drag::PanHi: m_borderEdge = m_drag; break;
            case Drag::LowPanLo: case Drag::HighPanLo:
                if ((m_drag == Drag::LowPanLo && lowAtBorder) || (m_drag == Drag::HighPanLo && highAtBorder)) m_borderEdge = m_drag = Drag::PanLo;
                else m_drag = m_drag == Drag::LowPanLo ? Drag::Low : Drag::High;
                break;
            case Drag::LowPanHi: case Drag::HighPanHi:
                if ((m_drag == Drag::LowPanHi && lowAtBorder) || (m_drag == Drag::HighPanHi && highAtBorder)) m_borderEdge = m_drag = Drag::PanHi;
                else m_drag = m_drag == Drag::LowPanHi ? Drag::Low : Drag::High;
                break;
            default: break;
            }
        }
    }
    // Round 11 iteration 2: in the stem state a press in the L or R row (or on that edge) of a box as wide as the map moves
    // that stereo edge and nothing else, even when the drag goes sideways: the round 11 verifier's diagonal drags from the
    // border drew new boxes over one side of the field that held none of a centered guitar (34 of 179 real-mouse drags below
    // -12 dB). The edge stops before the box would keep less than kBorderMinKeepDb of the separated guitar (onMotion). A box
    // that starts at the border is drawn from its other corner (towards the border) instead.
    m_stemBorder = false;
    if (m_pendingSpot < 0 && !e.ControlDown())
        if (const Drag b = stemBorderAt(x, y); b != Drag::None) {
            m_borderEdge = m_drag = b;
            m_stemBorder = true;
        }
    m_guideEdge = !m_stemBorder && m_owner->guiding() && m_borderEdge == Drag::None &&
                  (m_drag == Drag::Low || m_drag == Drag::High || m_drag == Drag::PanLo || m_drag == Drag::PanHi);
    m_lastDrag = m_drag;
    region(m_downLo, m_downHi, m_downPl, m_downPh);
    m_downX = x;
    m_downY = y;
    switch (m_drag) {
    case Drag::Low: case Drag::LowPanLo: case Drag::LowPanHi: m_owner->selectEdge(0); break;
    case Drag::High: case Drag::HighPanLo: case Drag::HighPanHi: m_owner->selectEdge(1); break;
    case Drag::PanLo: m_owner->selectEdge(2); break;
    case Drag::PanHi: m_owner->selectEdge(3); break;
    default: break;
    }
    m_owner->setLiveDrag(true);
    if (!HasCapture()) CaptureMouse();
    Refresh(false);
}

void MapView::onRightDown(wxMouseEvent& e)
{
    if (!HasFocus()) SetFocus();
    m_drag = m_lastDrag = Drag::SpotListen;
    m_owner->startSpotListen(hzOf(e.GetX()), panOf(e.GetY()));
    if (!HasCapture()) CaptureMouse();
    Refresh(false);
}

void MapView::onMotion(wxMouseEvent& e)
{
    m_hoverX = e.GetX();
    m_hoverY = e.GetY();
    if (m_drag == Drag::None || !(e.LeftIsDown() || e.RightIsDown())) {
        const Drag sb = stemBorderAt(e.GetX(), e.GetY());   // round 11 iteration 2: the stem state's border rows move that edge
        const Drag h = sb != Drag::None ? sb : hit(e.GetX(), e.GetY());
        wxStockCursor c = wxCURSOR_CROSS;
        if (spotAt(e.GetX(), e.GetY()) >= 0 || m_stepBtn.Contains(e.GetPosition()) || m_keepBtn.Contains(e.GetPosition())) {
            SetCursor(wxCursor(wxCURSOR_HAND));
            Refresh(false);
            return;
        }
        if (h == Drag::Low || h == Drag::High) c = wxCURSOR_SIZEWE;
        else if (h == Drag::PanLo || h == Drag::PanHi) c = wxCURSOR_SIZENS;
        else if (h == Drag::LowPanLo || h == Drag::HighPanHi) c = wxCURSOR_SIZENWSE;
        else if (h == Drag::LowPanHi || h == Drag::HighPanLo) c = wxCURSOR_SIZENESW;
        else if (h == Drag::Move) c = wxCURSOR_HAND;
        SetCursor(wxCursor(c));
        Refresh(false);
        return;
    }
    if (m_drag == Drag::SpotListen) {
        m_owner->moveSpotListen(hzOf(e.GetX()), panOf(e.GetY()));
        Refresh(false);
        return;
    }
    if (m_pendingSpot >= 0) {   // pressed on a spot's number: still a click until the pointer really moves
        const int tol = FromDIP(4);
        if (std::abs(e.GetX() - m_downX) <= tol && std::abs(e.GetY() - m_downY) <= tol) return;
        m_pendingSpot = -1;
    }
    // round 11: a drag from the map's border edge turns into a new box once it moves sideways and off the border's row (a drag
    // along the border row keeps moving that edge, i.e. leaves the stereo width as it is)
    if (!m_stemBorder && m_borderEdge != Drag::None && m_drag == m_borderEdge && std::abs(e.GetX() - m_downX) > FromDIP(kBorderSidePx) &&
        std::abs(e.GetY() - m_downY) >= std::max(double(FromDIP(6)), plot().height / double(kMapRows))) {   // sideways AND off the border row
        m_drag = m_lastDrag = Drag::New;
        m_newFromBorder = true;
    }
    // round 12 iteration 2: a drag from one edge of box 1 (still the guidance's) that goes across the edge's direction is the
    // player drawing their own box from there (box 1 without the stems is often wide over the guitar's region); along it,
    // it resizes box 1 as before
    if (m_guideEdge && m_drag == m_lastDrag) {
        const int dx = std::abs(e.GetX() - m_downX), dy = std::abs(e.GetY() - m_downY), cross = FromDIP(kGuideCrossPx);
        const bool freqEdge = m_drag == Drag::Low || m_drag == Drag::High;
        if ((freqEdge && dy > cross) || (!freqEdge && dx > cross)) {
            m_drag = m_lastDrag = Drag::New;
            m_guideEdge = false;
        }
    }
    const bool snap = m_owner->snap() && !e.ShiftDown();
    auto at = [&](double hz) { return snap ? SnapToNote(hz) : hz; };
    const double minRatio = std::exp2(1.0 / 12.0) / (snap ? 1.0001 : 1.0);
    double lo = m_downLo, hi = m_downHi, pl = m_downPl, ph = m_downPh;
    const double hz = hzOf(e.GetX()), pan = panOf(e.GetY());
    switch (m_drag) {
    case Drag::New: {
        const double h0 = hzOf(m_downX), p0 = panOf(m_downY);
        lo = at(std::min(h0, hz));
        hi = at(std::max(h0, hz));
        if (hi / lo < minRatio) hi = lo * std::exp2(1.0 / 12.0);
        pl = std::min(p0, pan);
        ph = std::max(p0, pan);
        if (ph - pl < kMinPanW) { const double c = 0.5 * (pl + ph); pl = std::max(-1.0, c - kMinPanW / 2); ph = std::min(1.0, pl + kMinPanW); }
        // round 11: a new box started on the map's border (a full-width box's edge) that has not left that row is a band
        // over the whole stereo width, not a sliver along the border
        if (m_newFromBorder && std::abs(e.GetY() - m_downY) < std::max(double(FromDIP(6)), plot().height / double(kMapRows))) { pl = -1.0; ph = 1.0; }
        break;
    }
    case Drag::Move: {
        double ratio = hz / hzOf(m_downX);
        if (snap) ratio = std::exp2(std::round(12.0 * std::log2(ratio)) / 12.0);
        lo = m_downLo * ratio;
        hi = m_downHi * ratio;
        if (lo < kMinHz) { hi *= kMinHz / lo; lo = kMinHz; }
        if (hi > kMaxHz) { lo *= kMaxHz / hi; hi = kMaxHz; }
        const double d = std::clamp(pan - panOf(m_downY), -1.0 - m_downPl, 1.0 - m_downPh);
        pl = m_downPl + d;
        ph = m_downPh + d;
        break;
    }
    default: break;
    }
    if (m_drag == Drag::Low || m_drag == Drag::LowPanLo || m_drag == Drag::LowPanHi) lo = std::min(at(hz), hi / minRatio);
    if (m_drag == Drag::High || m_drag == Drag::HighPanLo || m_drag == Drag::HighPanHi) hi = std::max(at(hz), lo * minRatio);
    if (m_drag == Drag::PanLo || m_drag == Drag::LowPanLo || m_drag == Drag::HighPanLo) pl = std::min(pan, ph - kMinPanW);
    if (m_drag == Drag::PanHi || m_drag == Drag::LowPanHi || m_drag == Drag::HighPanHi) ph = std::max(pan, pl + kMinPanW);
    // An edge dragged to the map's border goes all the way (the whole stereo field / no limit there).
    const wxRect pr = plot();
    if (e.GetY() <= pr.y + 1) pl = -1.0;
    if (e.GetY() >= pr.GetBottom() - 1) ph = 1.0;
    // round 11: the border's stereo edge in the stem state stops before the box keeps less than kBorderMinKeepDb of the
    // separated guitar (measured on the stem view, as the readout's share): moving the L or R edge never silences the guitar
    if (m_borderEdge != Drag::None && m_drag == m_borderEdge && m_owner->stemState()) {
        const auto map = m_owner->soloMap();
        if (map && map->stemView && map->done) {
            const bool top = m_drag == Drag::PanLo;
            // measured on a window that much narrower on the moving side: the filter's soft edge (kPanEdge) reaches half
            // its width inside the window and the map's stereo steps are 2 / kSpotQ wide (a guitar in the middle sits on a
            // step's edge: without the margin the edge stopped at 0.04 and the filter still took a centered guitar out)
            const double margin = 0.5 * kPanEdge + 2.0 / kSpotQ;
            auto keeps = [&](double v) {
                double k = -200.0;
                const double w = top ? std::min(v + margin, ph - 0.01) : std::max(v - margin, pl + 0.01);
                if (!StemBoxKeptDb(*map, lo, hi, top ? w : pl, top ? ph : w, k)) return 0.0;
                return k;
            };
            const double from = top ? m_downPl : m_downPh, to = top ? pl : ph;
            const double floorDb = std::min(kBorderMinKeepDb, keeps(from + 1e-3 * (to - from)));   // never above where it starts
            if (keeps(to) < floorDb) {
                double a = 0.0, b = 1.0;   // a keeps enough, b does not
                for (int i = 0; i < 24; ++i) {
                    const double m = 0.5 * (a + b);
                    if (keeps(from + m * (to - from)) >= floorDb) a = m;
                    else b = m;
                }
                (top ? pl : ph) = from + a * (to - from);
            }
        }
    }
    m_owner->setRegion(lo, hi, pl, ph, false);
}

void MapView::onUp(wxMouseEvent&) { endDrag(); }

void MapView::endDrag()
{
    if (HasCapture()) ReleaseMouse();
    if (const int sp = m_pendingSpot; sp >= 0 && m_drag != Drag::None) {   // a click on a spot's number
        m_pendingSpot = -1;
        m_owner->setLiveDrag(false);
        m_drag = m_lastDrag = Drag::None;
        m_owner->applySpot(sp);
        Refresh(false);
        return;
    }
    m_pendingSpot = -1;
    if (m_drag == Drag::SpotListen) m_owner->stopSpotListen();
    else if (m_drag != Drag::None) {
        m_owner->setLiveDrag(false);
        m_owner->setParams(m_owner->params(), true);   // remember the result
    }
    m_drag = Drag::None;
    Refresh(false);
}

void MapView::simulatePress(double hz, double pan, bool shift, bool right)
{
    wxMouseEvent d(right ? wxEVT_RIGHT_DOWN : wxEVT_LEFT_DOWN);
    d.SetPosition(wxPoint(int(std::lround(xOf(hz))), int(std::lround(yOf(pan)))));
    d.m_leftDown = !right;
    d.m_rightDown = right;
    d.m_shiftDown = shift;
    if (right) onRightDown(d);
    else onDown(d);
}

void MapView::simulateMove(double hz, double pan, bool shift)
{
    wxMouseEvent m(wxEVT_MOTION);
    m.SetPosition(wxPoint(int(std::lround(xOf(hz))), int(std::lround(yOf(pan)))));
    m.m_leftDown = m_drag != Drag::SpotListen;
    m.m_rightDown = m_drag == Drag::SpotListen;
    m.m_shiftDown = shift;
    onMotion(m);
}

void MapView::simulateRelease()
{
    endDrag();
    m_hoverX = m_hoverY = -1;   // a synthetic gesture leaves no pointer behind
}

// The picture: per pixel, bilinear in the map's cells (frequency columns without an STFT bin, at the low
// end, take their neighbors' values), brightness from the cell's level (kMapVisibleDb range) and color
// from gray to amber by the guitar highlight.
// Iteration 5: between two cells the picture blends only near their border (the middle 40 % of each cell is the
// cell's own value): with a plain bilinear blend a cell one semitone wide on a 700 px map took most of its color from
// its neighbors, and the amber measured on screenshots ranked the guitar cells worse than the cells themselves.
static float Crisp(float t)
{
    const float x = std::clamp((t - 0.3f) / 0.4f, 0.f, 1.f);
    return x * x * (3.f - 2.f * x);
}

void MapView::buildImage(const SoloMap& m, const wxRect& pr)
{
    const int W = std::max(1, pr.width), H = std::max(1, pr.height);
    const int C = m.cols, R = m.rows;
    std::vector<float> lev(size_t(R) * C, 0.f), hl(size_t(R) * C, 0.f);
    // columns that hold an STFT bin
    std::vector<char> has(size_t(C), 0);
    for (int k = 1; k < 600; ++k) {
        const int c = int(std::floor(m.colOf(k * double(kEngineSampleRate) / m.window)));
        if (c >= 0 && c < C) has[size_t(c)] = 1;
    }
    const bool withH = m.highlight.size() == size_t(R) * C;
    const bool louder = m_owner->louder() && m.contrast.size() == size_t(R) * C;
    std::vector<float> con(size_t(R) * C, 0.f);
    if (louder) con = m.contrast;
    for (int r = 0; r < R; ++r)
        for (int c = 0; c < C; ++c) {
            const size_t i = size_t(r) * C + c;
            const double db = 10.0 * std::log10(std::max(1e-30, double(m.energy[i])));
            lev[i] = float(std::clamp((db - (m.maxDb - kMapVisibleDb)) / kMapVisibleDb, 0.0, 1.0));
            hl[i] = withH ? m.highlight[i] : 0.f;
        }
    // fill bin-less columns by interpolating between the nearest columns that have bins
    for (int c = 0; c < C; ++c) {
        if (has[size_t(c)]) continue;
        int l = c - 1, h = c + 1;
        while (l >= 0 && !has[size_t(l)]) --l;
        while (h < C && !has[size_t(h)]) ++h;
        for (int r = 0; r < R; ++r) {
            const size_t i = size_t(r) * C + c;
            if (l >= 0 && h < C) {
                const float u = float(c - l) / float(h - l);
                lev[i] = lev[size_t(r) * C + l] * (1 - u) + lev[size_t(r) * C + h] * u;
                hl[i] = hl[size_t(r) * C + l] * (1 - u) + hl[size_t(r) * C + h] * u;
                con[i] = con[size_t(r) * C + l] * (1 - u) + con[size_t(r) * C + h] * u;
            } else if (h < C) { lev[i] = lev[size_t(r) * C + h]; hl[i] = hl[size_t(r) * C + h]; con[i] = con[size_t(r) * C + h]; }
            else if (l >= 0) { lev[i] = lev[size_t(r) * C + l]; hl[i] = hl[size_t(r) * C + l]; con[i] = con[size_t(r) * C + l]; }
        }
    }
    // iteration 4: the numbered spots are lit from inside (1 the most), in pixels of this picture
    std::vector<uint8_t> lit(size_t(W) * H, 0);
    for (size_t i = m.stemView ? 0 : m.spots.size(); i-- > 0;) {   // round 10: not in the stem view (the whole guitar plays)
        const MapSpot& sp = m.spots[i];
        const int x0 = std::clamp(int(std::lround(m.colOf(sp.lowHz) / C * W)), 0, W), x1 = std::clamp(int(std::lround(m.colOf(sp.highHz) / C * W)), 0, W);
        const int y0 = std::clamp(int(std::lround((sp.panLo + 1.0) / 2.0 * H)), 0, H), y1 = std::clamp(int(std::lround((sp.panHi + 1.0) / 2.0 * H)), 0, H);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) lit[size_t(y) * W + x] = uint8_t(i + 1);
    }
    wxImage img(W, H);
    unsigned char* px = img.GetData();
    const ui::Rgb g0{150, 160, 178};
    for (int y = 0; y < H; ++y) {
        const double fr = std::clamp((y + 0.5) / H * R - 0.5, 0.0, R - 1.0);
        const int r0 = int(std::floor(fr)), r1 = std::min(R - 1, r0 + 1);
        const float v = Crisp(float(fr - r0));
        for (int x = 0; x < W; ++x) {
            const double fc = std::clamp((x + 0.5) / W * C - 0.5, 0.0, C - 1.0);
            const int c0 = int(std::floor(fc)), c1 = std::min(C - 1, c0 + 1);
            const float u = Crisp(float(fc - c0));
            auto bl = [&](const std::vector<float>& a) {
                return (a[size_t(r0) * C + c0] * (1 - u) + a[size_t(r0) * C + c1] * u) * (1 - v) +
                       (a[size_t(r1) * C + c0] * (1 - u) + a[size_t(r1) * C + c1] * u) * v;
            };
            const float L = std::pow(std::clamp(bl(lev), 0.f, 1.f), 1.3f);
            const float h = std::clamp((bl(hl) - 0.15f) / 0.45f, 0.f, 1.f);
            const float hh = h * h * (3 - 2 * h);
            // gray for the rest, amber for likely guitar; likely guitar also a little brighter
            const float bright = std::min(1.f, L * (0.62f + 0.62f * hh));
            float cr = (g0.r + (kLikely.r - g0.r) * hh) * bright, cg = (g0.g + (kLikely.g - g0.g) * hh) * bright,
                  cb = (g0.b + (kLikely.b - g0.b) * hh) * bright;
            if (louder && ((x + y) % 7) < 2) {   // "Louder here": a teal hatch over cells louder than in the rest of the song
                const float w = 0.8f * std::clamp((bl(con) - float(kLouderDb) + 2.f) / 4.f, 0.f, 1.f) * std::max(0.35f, L);
                cr += (80.f - cr) * w;
                cg += (215.f - cg) * w;
                cb += (230.f - cb) * w;
            }
            if (const uint8_t li = lit[size_t(y) * W + x]) {
                // lit: brighter, the color kept (iteration 5: the spots now keep the guitar's tone and cover a third of
                // the visible map; tinting them toward white made the guitar inside them look less amber than outside)
                const float k = li == 1 ? kSpotLit1 : kSpotLit, lift = (li == 1 ? 34.f : 18.f) * (0.4f + L);
                const float mx = std::max({cr, cg, cb, 1.f});
                const float g = std::min(k + lift / mx, 240.f / mx);
                cr *= g;
                cg *= g;
                cb *= g;
            }
            unsigned char* o = px + 3 * (size_t(y) * W + x);
            o[0] = (unsigned char)std::clamp(10.f + cr, 0.f, 255.f);
            o[1] = (unsigned char)std::clamp(12.f + cg, 0.f, 255.f);
            o[2] = (unsigned char)std::clamp(16.f + cb, 0.f, 255.f);
        }
    }
    m_img = wxBitmap(img);
    m_imgSize = wxSize(W, H);
}

wxSize MapView::size() const { return m_forced.x > 0 ? m_forced : GetClientSize(); }

bool MapView::saveImage(const wxString& path, wxSize sz)
{
    wxBitmap bmp(sz.x, sz.y, 24);
    {
        wxMemoryDC dc(bmp);
        m_forced = sz;
        m_imgSerial = ~0ull;
        paint(dc);
        m_forced = wxSize();
        m_imgSerial = ~0ull;
    }
    return bmp.ConvertToImage().SaveFile(path, wxBITMAP_TYPE_PNG);
}

void MapView::paintAt(wxSize sz)
{
    wxBitmap bmp(sz.x, sz.y, 24);
    m_forced = sz;
    {
        wxMemoryDC dc(bmp);
        m_imgSerial = ~0ull;
        paint(dc);
    }
    m_forced = wxSize();
    m_imgSerial = ~0ull;
}

bool MapView::measureSpotLight(wxSize sz, double& inside, double& outside)
{
    const auto map = m_owner->soloMap();
    if (!map || map->spots.empty()) return false;
    wxBitmap bmp(sz.x, sz.y, 24);
    m_forced = sz;
    {
        wxMemoryDC dc(bmp);
        m_imgSerial = ~0ull;
        paint(dc);
    }
    const wxImage img = bmp.ConvertToImage();
    const wxRect pr = plot();
    auto inSpot = [&](const MapSpot& s, int x, int y) { return x >= xOf(s.lowHz) + 3 && x <= xOf(s.highHz) - 3 && y >= yOf(s.panLo) + 3 && y <= yOf(s.panHi) - 3; };
    double si = 0, so = 0;
    size_t ni = 0, no = 0;
    for (int y = pr.y + 2; y < pr.GetBottom() - 2; ++y)
        for (int x = pr.x + 2; x < pr.GetRight() - 2; ++x) {
            const double v = (img.GetRed(x, y) + img.GetGreen(x, y) + img.GetBlue(x, y)) / 3.0;
            if (inSpot(map->spots[0], x, y)) { si += v; ++ni; continue; }
            bool any = false;
            for (const MapSpot& s : map->spots) any = any || (x >= xOf(s.lowHz) - 14 && x <= xOf(s.highHz) + 14 && y >= yOf(s.panLo) - 14 && y <= yOf(s.panHi) + 14);
            if (!any) { so += v; ++no; }
        }
    m_forced = wxSize();
    m_imgSerial = ~0ull;
    inside = ni ? si / ni : 0;
    outside = no ? so / no : 0;
    return ni > 0 && no > 0;
}

void MapView::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    paint(dc);
}

void MapView::paint(wxDC& dc)
{
    m_clipped.clear();
    m_texts.clear();   // round 10: every text this paint draws (the report audits them)
    dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
    dc.Clear();
    const wxRect pr = plot();
    m_lastPlot = pr;
    const auto map = m_owner->soloMap();
    m_stage = !map ? 0 : map->highlight.empty() ? 1 : 2;
    if (map) {
        const uint64_t serial = m_owner->mapSerial();
        if (serial != m_imgSerial || m_imgSize != pr.GetSize()) {
            buildImage(*map, pr);
            m_imgSerial = serial;
        }
        dc.DrawBitmap(m_img, pr.x, pr.y, false);
    }
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
    const Params& p = m_owner->params();
    const bool on = p.on;
    if (!map) {
        ui::FillRoundRect(gc.get(), wxRect(pr.x - 1, pr.y - 1, pr.width + 2, pr.height + 2), FromDIP(4), wxColour(10, 12, 16), ui::C(ui::pal::line));
        gc->SetFont(ui::Font(ui::Type::Body), ui::C(ui::pal::text3));
        ui::DrawTextCentered(gc.get(), AppContext::Get().track() ? "Reading the loop..." : "Load a song to see where its sound sits", pr);
    }
    // grid: octaves (C notes) and the center line
    const wxFont small = ui::Font(ui::Type::Small);
    gc->SetFont(small, ui::C(ui::pal::text3));
    static const double hzGrid[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
    static const char* hzLabel[] = {"50", "100", "200", "500", "1k", "2k", "5k", "10k"};
    for (int i = 0; i < 8; ++i) {
        const double x = xOf(hzGrid[i]);
        double w, h;
        gc->GetTextExtent(hzLabel[i], &w, &h);
        drawText(gc.get(), hzLabel[i], x - w / 2, pr.GetBottom() + FromDIP(17));
        gc->SetPen(wxPen(wxColour(120, 200, 255, 26), 1, wxPENSTYLE_DOT));   // Hz grid: faint, dotted
        gc->StrokeLine(x, pr.y, x, pr.GetBottom());
        gc->SetPen(wxPen(A(ui::pal::text3, 160), 1));
        gc->StrokeLine(x, pr.GetBottom() + FromDIP(14), x, pr.GetBottom() + FromDIP(17));
    }
    // a tick per semitone along the bottom (when there is room), E and A named too
    const double pxPerSemi = double(pr.width) / kMapCols;
    if (pxPerSemi >= FromDIP(5)) {
        gc->SetPen(wxPen(wxColour(255, 255, 255, 60), 1));
        for (int midi = 28; midi <= 127; ++midi) {
            const double hz = NoteHz(midi);
            if (hz < kMapLoHz || hz > kMapHiHz) continue;
            const double x = xOf(hz);
            const int len = midi % 12 == 0 ? 0 : (midi % 12 == 4 || midi % 12 == 9) ? FromDIP(5) : FromDIP(3);
            if (len) gc->StrokeLine(x, pr.GetBottom(), x, pr.GetBottom() + len);
        }
    }
    if (pxPerSemi >= FromDIP(9)) {
        gc->SetFont(small, ui::C(ui::pal::text3));
        for (int midi = 28; midi <= 127; ++midi) {
            if (midi % 12 != 4 && midi % 12 != 9) continue;
            const double hz = NoteHz(midi);
            if (hz < kMapLoHz || hz > kMapHiHz) continue;
            const wxString t = wxString::FromUTF8(NoteName(hz));
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            drawText(gc.get(), t, xOf(hz) - w / 2, pr.GetBottom() + FromDIP(3));
        }
    }
    {
        double w, h;
        gc->GetTextExtent("Hz", &w, &h);
        drawText(gc.get(), "Hz", pr.GetRight() + FromDIP(6), pr.GetBottom() + FromDIP(17));
    }
    gc->SetFont(small, ui::C(ui::pal::text2));
    for (int oct = 1; oct <= 9; ++oct) {
        const double hz = NoteHz(12.0 * (oct + 1));   // C1 = MIDI 24
        if (hz < kMapLoHz || hz > kMapHiHz) continue;
        const double x = xOf(hz);
        gc->SetPen(wxPen(wxColour(255, 255, 255, 34), 1));
        gc->StrokeLine(x, pr.y, x, pr.GetBottom());
        const wxString t = wxString::Format("C%d", oct);
        double w, h;
        gc->GetTextExtent(t, &w, &h);
        drawText(gc.get(), t, x - w / 2, pr.GetBottom() + FromDIP(3));
    }
    // guitar's note range under the axis (low E 82 Hz .. 24th fret high E 1319 Hz)
    {
        const double ga = xOf(82.41), gb = xOf(1318.5);
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(A(ui::Rgb{64, 200, 255}, 120)));
        gc->DrawRoundedRectangle(ga, pr.GetBottom() + FromDIP(1), gb - ga, FromDIP(2), FromDIP(1));
    }
    gc->SetPen(wxPen(wxColour(255, 255, 255, 40), 1, wxPENSTYLE_DOT));
    gc->StrokeLine(pr.x, yOf(0), pr.GetRight(), yOf(0));
    gc->SetFont(small, ui::C(ui::pal::text3));
    const bool roomy = pr.height >= FromDIP(240);
    for (int i = -10; i <= 10; ++i) {   // a tick every 0.1, a faint line every 0.5
        const double v = i / 10.0, y = yOf(v);
        gc->SetPen(wxPen(A(ui::pal::text3, i % 5 == 0 ? 160 : 90), 1));
        gc->StrokeLine(pr.x - FromDIP(i % 5 == 0 ? 4 : 2), y, pr.x, y);
        if (i % 5 == 0 && i != 0 && std::abs(i) != 10) {
            gc->SetPen(wxPen(wxColour(255, 255, 255, 22), 1, wxPENSTYLE_DOT));
            gc->StrokeLine(pr.x, y, pr.GetRight(), y);
        }
    }
    for (auto [v, s] : {std::pair{-1.0, "L"}, {-0.5, "-.5"}, {0.0, "C"}, {0.5, "+.5"}, {1.0, "R"}}) {
        const double y = yOf(v);
        if (!roomy && std::abs(v) == 0.5) continue;
        double w, h;
        gc->GetTextExtent(s, &w, &h);
        drawText(gc.get(), s, pr.x - w - FromDIP(7), std::clamp(y - h / 2, double(pr.y) - h / 2, double(pr.GetBottom()) - h / 2));
    }
    // Iteration 8: the fine-adjust hint while the map has the focus and an edge is selected sits in the title row,
    // right-aligned, above the plot: it never shares space with the readout callout, the spots, their numbers, spot 1's
    // caption or the box (all inside the plot; the box's edge tags are on the line between). It was painted in the plot's
    // bottom-right corner, over the readout's last line on one song (iteration 7's verifier). The title, the legends and
    // the box's estimate give way to it while it shows (the readout callout says the estimate during a drag).
    const bool focus = HasFocus() || m_showFocus;
    const int sel = focus ? m_owner->selectedEdge() : -1;
    m_hint = wxRect();
    // Round 12 iteration 3: the box's readout (the range without the stems, the measured share with them) comes first in the
    // title row: the title, the legends and the fine-adjust key hint give way to it (iteration 2 dropped the readout for the
    // hint after Step back, keyboard nudges, picking box 1 and on a narrow map). Its forms, longest first.
    std::vector<wxString> readForms;
    wxColour readColor = ui::C(ui::pal::text);
    {
        double rlo, rhi, rpl, rph, gdb = 0, kdb = 0;
        region(rlo, rhi, rpl, rph);
        const bool whole = xOf(rlo) <= pr.x && xOf(rhi) >= pr.GetRight() && rpl <= -1.0 && rph >= 1.0;
        if (!whole && !m_owner->guiding() && map && EstimateRegionGain(*map, rlo, rhi, rpl, rph, gdb, &kdb)) {
            // round 9: red while it lets the band back in
            readColor = ui::C(m_owner->widenWarning() ? ui::pal::danger : map->stemView ? ui::pal::accentHi : ui::pal::text);
            // round 11 iteration 2: what the box's own mask keeps of the stem, MEASURED (IsolatePanel::stemBoxKept).
            // Round 12 ("iso-refine"): without the stems the calibrated RANGE of the guitar's gain over the rest (SoloMap.h
            // GainGuess; no number where it would be wider than 14 dB)
            const bool measured = map->stemView && m_owner->stemBoxKept(kdb);
            if (map->stemView) {
                if (measured)
                    readForms = {wxString::Format("This box keeps %d%% of the separated guitar (measured on the stem)", KeepPct(kdb)),
                                 wxString::Format("Box keeps %d%% of the separated guitar", KeepPct(kdb)),
                                 wxString::Format("Box: %d%% of the separated guitar", KeepPct(kdb)), wxString::Format("Box: %d%% of the guitar", KeepPct(kdb))};
                else
                    readForms = {"Measuring what this box keeps of the separated guitar...", "Measuring what the box keeps...", "Measuring..."};
            } else {
                const GainGuess gg = m_owner->noStemGuessFor(rlo, rhi, rpl, rph);
                readForms = {"This box: " + m_owner->guessText(gg, 0), m_owner->guessText(gg, 1), m_owner->guessText(gg, 2), m_owner->guessText(gg, 3)};
            }
        }
    }
    gc->SetFont(small, ui::C(ui::pal::text3));
    const wxString title = "FREQUENCY  x  STEREO POSITION";
    double titleW, titleH;
    gc->GetTextExtent(title, &titleW, &titleH);
    const double rowLeft = pr.x - FromDIP(20), rowRight = pr.GetRight();
    wxString readT;
    double readW = 0;
    bool titleFits = true;
    if (!readForms.empty()) {
        for (int pass = 0; pass < 2 && readT.empty(); ++pass) {   // beside the title first, else over it
            const double left = pass == 0 ? pr.x + titleW + FromDIP(18) : rowLeft;
            for (const wxString& t : readForms) {
                double rw, rh;
                gc->GetTextExtent(t, &rw, &rh);
                if (rowRight - rw >= left) { readT = t; readW = rw; break; }
            }
            if (!readT.empty() && pass == 1) titleFits = false;
        }
        if (readT.empty()) {   // the shortest form, whatever the room
            readT = readForms.back();
            double rh;
            gc->GetTextExtent(readT, &readW, &rh);
            titleFits = false;
        }
    }
    const double readLeft = readT.empty() ? rowRight + FromDIP(4) : rowRight - readW;
    double hintLeft = readLeft;   // the title row ends here (left of the readout or the hint)
    if (sel >= 0 && sel < 4 && !m_owner->guiding()) {
        static const char* names[] = {"Low edge", "High edge", "L-side edge", "R-side edge"};
        const char* sn = m_owner->snap() ? " (snapped)" : "";
        const wxString variants[3] = {
            sel < 2 ? wxString::Format("%s:  Left/Right a semitone%s,  Shift 5 cents,  Ctrl+Shift 1 cent,  Tab next edge", names[sel], sn)
                    : wxString::Format("%s:  Up/Down 4%%,  Shift 1%%,  Tab next edge", names[sel]),
            sel < 2 ? wxString::Format("%s: Left/Right semitone%s, Shift 5 c, Ctrl+Shift 1 c, Tab next", names[sel], sn)
                    : wxString::Format("%s: Up/Down 4%%, Shift 1%%, Tab next", names[sel]),
            sel < 2 ? wxString::Format("%s: Left/Right, Shift finer, Tab next", names[sel]) : wxString::Format("%s: Up/Down, Tab next", names[sel])};
        gc->SetFont(small, ui::C(ui::pal::text2));
        const double padX = FromDIP(6);
        // right-aligned at the map's right edge, or just left of the readout
        const double right = readT.empty() ? pr.GetRight() + FromDIP(40) - FromDIP(2) : readLeft - FromDIP(14);
        const double avail = right - (pr.x - FromDIP(26));
        for (const wxString& t : variants) {
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            if (w + 2 * padX > avail) continue;   // round 12: no hint where its shortest form has no room (the readout keeps its place)
            const double hx = std::max(pr.x - FromDIP(26) + padX, right - padX - w);
            const double hy = FromDIP(4);
            m_hint = wxRect(int(hx - padX), int(hy) - FromDIP(3), int(w + 2 * padX), int(h) + FromDIP(6));
            // the row above the edge tags (pr.y - 19): never down into them
            m_hint.height = std::min(m_hint.height, int(pr.y) - FromDIP(20) - m_hint.y);
            ui::FillRoundRect(gc.get(), m_hint, FromDIP(4), wxColour(6, 7, 10, 220), ui::C(ui::pal::line));
            drawText(gc.get(), t, hx, hy);
            hintLeft = m_hint.x - FromDIP(18);
            break;
        }
    }
    // title row: title, legend, the spots' legend; while a region is drawn its readout at the right
    {
        const double ty = FromDIP(4);
        gc->SetFont(small, ui::C(ui::pal::text3));
        double w = titleW;
        const bool hinting = !m_hint.IsEmpty();
        if (titleFits && pr.x + w <= hintLeft) drawText(gc.get(), title, pr.x, ty);
        else w = -FromDIP(18);
        double x = pr.x + w + FromDIP(18), limit = std::min(double(pr.GetRight() - FromDIP(4)), hintLeft);
        if (hinting || !titleFits) x = std::max(x, double(pr.x));
        if (!readT.empty()) {
            gc->SetFont(small, readColor);
            drawText(gc.get(), readT, readLeft, ty);
            limit = std::min(limit, readLeft - FromDIP(18));
        }
        wxString leg;
        // round 12: the status (from the stem / a guess from the mix) is said once, on the status card; the legend names the color
        if (map && map->stemView) leg = "the guitar";   // round 10
        else if (map && !map->highlight.empty()) leg = map->source == "guitar stem" ? "the guitar" : "guitar by the built-in analysis";   // round 11: no "likely"
        else if (map) leg = "finding the guitar...";
        if (!leg.empty()) {
            double lw, lh;
            gc->GetTextExtent(leg, &lw, &lh);
            if (x + FromDIP(12) + lw <= limit) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(ui::C(kLikely)));
                gc->DrawRoundedRectangle(x, ty + lh / 2 - FromDIP(4), FromDIP(8), FromDIP(8), FromDIP(2));
                gc->SetFont(small, ui::C(ui::pal::text2));
                drawText(gc.get(), leg, x + FromDIP(12), ty);
                x += FromDIP(12) + lw + FromDIP(18);
            }
            if (map && !map->spots.empty()) {
                gc->SetFont(small, ui::C(ui::pal::text2));
                // iteration 6: as many numbers as there are spots (1 to 3)
                const bool sv = map->stemView;
                const wxString nums = map->spots.size() == 1 ? (sv ? "box 1" : "lit box 1") : map->spots.size() == 2 ? (sv ? "boxes 1 2" : "lit boxes 1 2")
                                                                                                                        : (sv ? "boxes 1 2 3" : "lit boxes 1 2 3");
                // round 10: no "use it as it is, narrow on purpose" (it promised a full sound the mix-only estimate cannot back).
                // Round 11: the stem view has no spots; without the stems the spots are places to try, a guess from the mix
                wxString sl = nums + " = places to try first";
                double sw, sh;
                gc->GetTextExtent(sl, &sw, &sh);
                if (x + FromDIP(14) + sw > limit) {
                    sl = nums + " = places to try";
                    gc->GetTextExtent(sl, &sw, &sh);
                }
                if (x + FromDIP(14) + sw > limit) {
                    sl = nums + " = suggested: click one";
                    gc->GetTextExtent(sl, &sw, &sh);
                }
                if (x + FromDIP(14) + sw <= limit) {
                    gc->SetPen(wxPen(ui::C(kSpotC), FromDIP(1.5)));
                    gc->SetBrush(*wxTRANSPARENT_BRUSH);
                    gc->DrawRectangle(x, ty + sh / 2 - FromDIP(4), FromDIP(9), FromDIP(8));
                    drawText(gc.get(), sl, x + FromDIP(14), ty);
                    x += FromDIP(14) + sw + FromDIP(18);
                }
            }
            if (map && m_owner->louder()) {   // iteration 3: the "Louder here" hatch
                const wxString ll = map->contrast.empty() ? "louder here: nothing outside the loop to compare" : "hatched = louder here than in the rest of the song";
                double lw2, lh2;
                gc->GetTextExtent(ll, &lw2, &lh2);
                if (x + FromDIP(14) + lw2 <= limit) {
                    gc->SetPen(wxPen(wxColour(80, 215, 230), FromDIP(1.5)));
                    for (int k = 0; k < 3; ++k)
                        gc->StrokeLine(x + k * FromDIP(3.5), ty + lh2 / 2 + FromDIP(4), x + k * FromDIP(3.5) + FromDIP(4), ty + lh2 / 2 - FromDIP(4));
                    gc->SetFont(small, ui::C(ui::pal::text2));
                    drawText(gc.get(), ll, x + FromDIP(14), ty);
                }
            }
        }
    }
    // time slice: the cells sounding at the playhead, outlined
    if (map && m_slice && map->done && AppContext::Get().engine().isPlaying()) {
        const int64_t pos = AppContext::Get().engine().position();
        const std::vector<float> e = map->sliceAt(pos);
        if (!e.empty()) {
            float mx = 0;
            for (float v : e) mx = std::max(mx, v);
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->SetPen(wxPen(wxColour(255, 255, 255, 150), 1));
            const double cw = double(pr.width) / map->cols, ch = double(pr.height) / map->rows;
            for (int r = 0; r < map->rows; ++r)
                for (int c = 0; c < map->cols; ++c) {
                    const float v = e[size_t(map->cell(r, c))];
                    if (mx <= 0 || v < mx * 0.05f) continue;   // within 13 dB of the loudest cell right now
                    const double x0 = pr.x + c * cw, y0 = pr.y + r * ch;
                    gc->DrawRectangle(x0 + 0.5, y0 + 0.5, std::max(1.0, cw - 1), std::max(1.0, ch - 1));
                }
        }
    }
    // region: darken outside, outline, edges
    double lo, hi, pl, ph;
    region(lo, hi, pl, ph);
    const double xl = std::clamp(xOf(lo), double(pr.x), double(pr.GetRight())), xh = std::clamp(xOf(hi), double(pr.x), double(pr.GetRight()));
    const double yt = yOf(pl), yb = yOf(ph);
    // Iteration 5: on a fresh load (no box chosen for this song yet) the map shows its guidance, not a box for the
    // band the handles hold: that band is only outlined, faintly.
    const bool guide = m_owner->guiding();
    const bool wholeRegion = xl <= pr.x && xh >= pr.GetRight() && pl <= -1.0 && ph >= 1.0;
    const bool full = guide || wholeRegion;
    const bool dragging = m_drag != Drag::None && m_drag != Drag::SpotListen && m_pendingSpot < 0;
    if (guide && !wholeRegion && !m_owner->guideBoxOn()) {   // iteration 4: box 1 on: spot 1's own outline is the box
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->SetPen(wxPen(A(ui::pal::text3, 150), 1, wxPENSTYLE_DOT));
        gc->DrawRectangle(xl, yt, xh - xl, yb - yt);
    }
    m_box = full ? wxRect() : wxRect(int(xl), int(yt), std::max(1, int(xh - xl)), std::max(1, int(yb - yt)));
    if (!full) {
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(wxColour(4, 5, 8, on ? 150 : 100)));
        if (xl > pr.x) gc->DrawRectangle(pr.x, pr.y, xl - pr.x, pr.height);
        if (xh < pr.GetRight()) gc->DrawRectangle(xh, pr.y, pr.GetRight() - xh, pr.height);
        if (yt > pr.y) gc->DrawRectangle(xl, pr.y, xh - xl, yt - pr.y);
        if (yb < pr.GetBottom()) gc->DrawRectangle(xl, yb, xh - xl, pr.GetBottom() - yb);
    }
    // the numbered spots: outline + number (the click target)
    m_badges.clear();
    m_spotRects.clear();
    m_caption = wxRect();
    m_captionClear = true;
    if (map && !map->spots.empty()) {
        // Iteration 6: where each spot sits, and which are drawn. Once a box is drawn, a spot that box was picked from (or
        // one it nearly covers) is not drawn over its edges and handles; while a box is being drawn the spots are only
        // outlined faintly, without numbers (the readout next to the box is the guide then).
        struct SpotPx { double x0, x1, y0, y1; bool shown; };
        std::vector<SpotPx> sp;
        const double rx0 = std::min(xl, xh), rx1 = std::max(xl, xh), ry0 = yt, ry1 = yb;
        for (const MapSpot& s : map->spots) {
            SpotPx r{std::clamp(xOf(s.lowHz), double(pr.x), double(pr.GetRight())), std::clamp(xOf(s.highHz), double(pr.x), double(pr.GetRight())),
                     yOf(s.panLo), yOf(s.panHi), true};
            if (!full) {
                const double ix = std::max(0.0, std::min(r.x1, rx1) - std::max(r.x0, rx0)), iy = std::max(0.0, std::min(r.y1, ry1) - std::max(r.y0, ry0));
                const double a = (r.x1 - r.x0) * (r.y1 - r.y0), b = (rx1 - rx0) * (ry1 - ry0);
                if (ix * iy >= 0.6 * std::min(a, b)) r.shown = false;
            }
            sp.push_back(r);
            m_spotRects.push_back(r.shown ? wxRect(int(r.x0), int(r.y0), std::max(1, int(r.x1 - r.x0)), std::max(1, int(r.y1 - r.y0))) : wxRect());
        }
        // Iteration 4: the spots glow. Two blind user tests drew a big box around all of the amber (the guitar is
        // there, but so is most of the band) and lost to the app's own spot 1 by 11 dB. So while no region is drawn
        // the map outside the spots is veiled a little and each spot is lit from inside (1 the most): the cleanest
        // guitar is the brightest thing on the map, and its box is the shape to keep.
        if (full && !map->stemView) {   // round 10: not in the stem view (the whole guitar plays; the numbers are its parts)
            wxGraphicsPath veil = gc->CreatePath();
            veil.AddRectangle(pr.x, pr.y, pr.width, pr.height);
            for (const SpotPx& r : sp) veil.AddRectangle(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(wxColour(4, 5, 8, kSpotVeil)));
            gc->FillPath(veil, wxODDEVEN_RULE);
            for (size_t i = 0; i < sp.size(); ++i) {
                const SpotPx& r = sp[i];
                gc->SetBrush(*wxTRANSPARENT_BRUSH);
                for (int k = 3; k >= 1; --k) {   // a soft halo around the box
                    gc->SetPen(wxPen(A(kSpotGlow, (i == 0 ? 34 : 18) * (4 - k) / 3), FromDIP(4.0 * k)));
                    gc->DrawRectangle(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
                }
            }
        }
        // Iteration 7: also in the readout screenshots (the drag's state without the pointer), where a lit spot 1 read
        // stronger than the player's own box.
        const bool faint = (dragging || m_forceReadout) && !full;
        for (size_t i = 0; i < sp.size(); ++i) {
            const SpotPx& r = sp[i];
            if (!r.shown) continue;
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            if (!faint) {
                gc->SetPen(wxPen(wxColour(0, 0, 0, 150), FromDIP(i == 0 ? 4 : 3)));   // a dark halo so the outline reads on amber
                gc->DrawRectangle(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
            }
            gc->SetPen(wxPen(A(kSpotC, faint ? 90 : i == 0 ? 255 : 200), FromDIP(i == 0 && !faint ? 2 : 1.5), i == 0 ? wxPENSTYLE_SOLID : wxPENSTYLE_SHORT_DASH));
            gc->DrawRectangle(r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0);
        }
        // Overlap of a rectangle with what a number or a caption must not cover: the other spots, the numbers placed so far
        // (weighted most), the drawn box's edges and handles (a number there would take the handle's clicks), the plot's
        // border.
        const double tolE = FromDIP(9);
        auto cover = [&](const wxRect2DDouble& b, int self, double selfW, int ownBadge = -1) {
            auto inter = [&](double x0, double y0, double x1, double y1) {
                return std::max(0.0, std::min(b.m_x + b.m_width, x1) - std::max(b.m_x, x0)) * std::max(0.0, std::min(b.m_y + b.m_height, y1) - std::max(b.m_y, y0));
            };
            double c = 0;
            for (size_t j = 0; j < sp.size(); ++j) {
                if (!sp[j].shown) continue;
                c += (int(j) == self ? selfW : 1.0) * inter(sp[j].x0 - 2, sp[j].y0 - 2, sp[j].x1 + 2, sp[j].y1 + 2);
            }
            for (size_t j = 0; j < m_badges.size(); ++j) {
                const wxRect& pb = m_badges[j];
                if (pb.IsEmpty()) continue;
                if (int(j) == ownBadge) c += 20.0 * inter(pb.x + 1, pb.y + 1, pb.GetRight(), pb.GetBottom());   // may touch its own number
                else c += 20.0 * inter(pb.x - 2, pb.y - 2, pb.GetRight() + 3, pb.GetBottom() + 3);
            }
            if (!full) {
                c += 20.0 * inter(rx0 - tolE, ry0 - tolE, rx0 + tolE, ry1 + tolE) + 20.0 * inter(rx1 - tolE, ry0 - tolE, rx1 + tolE, ry1 + tolE);
                c += 20.0 * inter(rx0 - tolE, ry0 - tolE, rx1 + tolE, ry0 + tolE) + 20.0 * inter(rx0 - tolE, ry1 - tolE, rx1 + tolE, ry1 + tolE);
            }
            if (b.m_x < pr.x - FromDIP(26) || b.m_x + b.m_width > pr.GetRight() + FromDIP(40) || b.m_y < pr.y || b.m_y + b.m_height > pr.GetBottom()) c += 1e7;
            return c;
        };
        const double rad = FromDIP(9);
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::bg0));
        for (size_t i = 0; i < sp.size(); ++i) {
            const SpotPx& r = sp[i];
            if (!r.shown || faint) { m_badges.emplace_back(); continue; }
            // the number at a corner, just outside (inside when there is no room), where it covers nothing else
            const double o = rad + FromDIP(2), mx = 0.5 * (r.x0 + r.x1);
            const std::pair<double, double> at[] = {{r.x0 - o, r.y0 - o}, {r.x0 - o, r.y1 + o}, {r.x1 + o, r.y0 - o}, {r.x1 + o, r.y1 + o},
                                                    {mx, r.y0 - o}, {mx, r.y1 + o}, {r.x0 - o, 0.5 * (r.y0 + r.y1)}, {r.x1 + o, 0.5 * (r.y0 + r.y1)},
                                                    {r.x0 + o, r.y0 + o}, {r.x0 + o, r.y1 - o}, {r.x1 - o, r.y0 + o}};
            // Iteration 7: a number reads as its own box's: a place where another box is about as near costs too (two boxes
            // one above the other had numbers 1 and 2 on the corners between them, each as near the other box).
            auto boxGap = [](const wxRect2DDouble& q, const SpotPx& o) {
                const double dx = std::max({0.0, o.x0 - (q.m_x + q.m_width), q.m_x - o.x1});
                const double dy = std::max({0.0, o.y0 - (q.m_y + q.m_height), q.m_y - o.y1});
                return std::hypot(dx, dy);
            };
            auto nearOther = [&](const wxRect2DDouble& q) {
                const double own = boxGap(q, r), margin = FromDIP(10);
                double c = 0;
                for (size_t j = 0; j < sp.size(); ++j) {
                    if (j == i || !sp[j].shown) continue;
                    const double d = boxGap(q, sp[j]);
                    if (d < own + margin) c += 60.0 * (own + margin - d);
                }
                return c;
            };
            double cx = at[8].first, cy = at[8].second, best = 1e30;
            for (const auto& [ax, ay] : at) {
                const wxRect2DDouble q(ax - rad, ay - rad, 2 * rad, 2 * rad);
                const double c = cover(q, int(i), 0.0) + nearOther(q);
                if (c < best - 1e-9) { best = c; cx = ax; cy = ay; }
                if (c <= 0) break;
            }
            gc->SetPen(wxPen(wxColour(0, 0, 0, 160), FromDIP(1)));
            gc->SetBrush(wxBrush(A(kSpotC, i == 0 ? 255 : 215)));
            gc->DrawEllipse(cx - rad, cy - rad, 2 * rad, 2 * rad);
            const wxString t = wxString::Format("%d", int(i) + 1);
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            drawText(gc.get(), t, cx - w / 2, cy - h / 2);
            m_badges.emplace_back(int(cx - rad), int(cy - rad), int(2 * rad) + 1, int(2 * rad) + 1);
        }
        if (full && !m_badges.empty() && !m_badges[0].IsEmpty()) {   // iteration 4: spot 1 says "start here"
            const MapSpot& s1 = map->spots[0];
            // Iteration 6: the caption on the map is short ("start here") and never covers another spot or number (it
            // covered spot 3's number on one song); the box's notes, Hz, stereo range and estimate are on the guidance line
            // above the plot.
            // Round 9 iteration 3: "start here" again (iterations 1-2 said "use as is"; its other glyphs changed the map's
            // pixels under the caption and so its measured pixel AUC). The guidance card beside the map says to use box 1
            // as it is, with its edges and a button.
            // round 11: only without the stems (the stem view has no spots): "a guess", not "start here" (the card's first
            // line, a clean guitar needs the stems, with the separation control, is where to start)
            const wxString cap = "try this";   // round 12: the status ("a guess from the mix") is said once, on the status card
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(kSpotC));
            double cw, chh;
            gc->GetTextExtent(cap, &cw, &chh);
            {   // iteration 2: the caption's box keeps round 7's width (it covers the same cells of the map as before)
                double w0, h0;
                gc->GetTextExtent("start here", &w0, &h0);
                cw = std::max(cw, w0);
            }
            const wxRect b1 = m_badges[0];
            const double bx = b1.x + b1.width / 2.0, by = b1.y + b1.height / 2.0;
            const double gap = FromDIP(4), pad = FromDIP(4);
            std::vector<std::pair<double, double>> at = {{bx + rad + gap, by - chh / 2}, {bx - rad - gap - cw, by - chh / 2},
                                                         {bx - cw / 2, by + rad + gap}, {bx - cw / 2, by - rad - gap - chh}};
            for (int k = 1; k <= 6; ++k)   // then further out: right, left, down, up
                for (const auto& [dx, dy] : {std::pair{1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0}})
                    at.emplace_back(bx - cw / 2 + dx * (cw / 2 + rad + gap + k * FromDIP(14)), by - chh / 2 + dy * (chh / 2 + rad + gap + k * FromDIP(8)));
            auto rectAt = [&](double tx, double ty) { return wxRect2DDouble(tx - pad, ty - FromDIP(2), cw + 2 * pad, chh + FromDIP(4)); };
            auto inPlot = [&](const wxRect2DDouble& q) {
                return q.m_x >= pr.x && q.m_x + q.m_width <= pr.GetRight() && q.m_y >= pr.y && q.m_y + q.m_height <= pr.GetBottom();
            };
            // Iteration 7: the caption must read as number 1's. Clear of the others was not enough: placed further out it
            // sat 6 px from number 2 and 57 px from number 1 ("start here 2"), or just beside box 3. So a place costs its
            // distance from number 1, and much more when another number or box is not clearly further from it than 1 is.
            auto gapOf = [](const wxRect2DDouble& q, double x0, double y0, double x1, double y1) {
                const double dx = std::max({0.0, x0 - (q.m_x + q.m_width), q.m_x - x1});
                const double dy = std::max({0.0, y0 - (q.m_y + q.m_height), q.m_y - y1});
                return std::hypot(dx, dy);
            };
            const double margin = FromDIP(14);
            auto ambiguity = [&](const wxRect2DDouble& q) {
                const double own = gapOf(q, b1.x, b1.y, b1.GetRight() + 1, b1.GetBottom() + 1);
                double c = 2.0 * own;
                for (size_t j = 1; j < sp.size(); ++j) {
                    if (j < m_badges.size() && !m_badges[j].IsEmpty()) {
                        const wxRect& o = m_badges[j];
                        const double d = gapOf(q, o.x, o.y, o.GetRight() + 1, o.GetBottom() + 1);
                        if (d < own + margin) c += 60.0 * (own + margin - d);
                    }
                    if (sp[j].shown) {
                        const double d = gapOf(q, sp[j].x0, sp[j].y0, sp[j].x1, sp[j].y1);
                        if (d < own + margin) c += 60.0 * (own + margin - d);
                    }
                }
                return c;
            };
            double tx = at[0].first, ty = at[0].second, best = 1e30;
            for (const auto& [ax, ay] : at) {
                const wxRect2DDouble q = rectAt(ax, ay);
                // over its own box only when nothing else is free
                const double c = cover(q, 0, 0.02, 0) + ambiguity(q) + (inPlot(q) ? 0.0 : 1e7);
                if (c < best - 1e-9) { best = c; tx = ax; ty = ay; }
            }
            tx = std::clamp(tx, double(pr.x) + pad, pr.GetRight() - cw - pad);
            ty = std::clamp(ty, double(pr.y) + FromDIP(2), pr.GetBottom() - chh - FromDIP(2));
            m_caption = wxRect(int(tx - pad), int(ty) - FromDIP(2), int(cw + 2 * pad), int(chh) + FromDIP(4));
            // covers no other spot, no number, no handle, and (iteration 7) no other number or box is about as near as number 1
            const wxRect2DDouble cq = rectAt(tx, ty);
            const double own = gapOf(cq, b1.x, b1.y, b1.GetRight() + 1, b1.GetBottom() + 1);
            m_captionClear = cover(cq, 0, 0.0, 0) <= 0 && ambiguity(cq) <= 2.0 * own + 1e-9;
            if (own > FromDIP(3)) {   // not touching its number: a short leader to it
                gc->SetPen(wxPen(A(kSpotC, 200), FromDIP(1)));
                const double ex = std::clamp(bx, cq.m_x, cq.m_x + cq.m_width), ey = std::clamp(by, cq.m_y, cq.m_y + cq.m_height);
                const double d = std::hypot(bx - ex, by - ey);
                if (d > rad) gc->StrokeLine(ex, ey, bx + (ex - bx) * rad / d, by + (ey - by) * rad / d);
            }
            ui::FillRoundRect(gc.get(), m_caption, FromDIP(3), wxColour(6, 7, 10, 210));
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(kSpotC));
            drawText(gc.get(), cap, tx, ty);
            // Iteration 5: the readout for box 1 on the line above the plot (where a drawn box's edge tags go), so a fresh
            // load says what box 1 does before anything is drawn. Iteration 6: with the box's edges (notes and Hz, stereo).
            if (guide && !map->stemView) {
                const std::string panTxt = s1.panLo <= -1.0 && s1.panHi >= 1.0 ? std::string("full width") : FormatPan(s1.panLo) + " to " + FormatPan(s1.panHi);
                const std::string edges = NoteName(s1.lowHz) + " - " + NoteName(s1.highHz) + " (" + FormatHz(s1.lowHz) + " - " + FormatHz(s1.highHz) + "), " + panTxt;
                // Round 9: it says to use box 1 as it is (narrow on purpose) and, when it is so, what an octave wider costs.
                // Iteration 4: "Box 1 is on" once the guidance put it on (ready to hear); no tone words (iteration 3's "keeps
                // its notes, a little thinner" on 11 of 13 excerpts invited the player to widen it): narrow on purpose, a
                // narrow box can sound full, and what an octave wider costs.
                const bool boxOn = m_owner->guideBoxOn() && on;
                const wxString head = boxOn ? "Box 1 is on: " : "Box 1: ";
                const wxString t1 = head + wxString::FromUTF8(edges);
                const wxString t1s = head + wxString::FromUTF8(NoteName(s1.lowHz) + " - " + NoteName(s1.highHz) + ", " + panTxt);
                // round 10: no "narrow on purpose, it can sound full" (a promise of tone the mix-only estimate cannot back).
                // Round 11: no isolation number (the single estimate was off by more than the error it stated). Round 12: the
                // calibrated RANGE of its gain over the rest (SoloMap.h GainGuess), or that the mix allows no useful guess
                const GainGuess gg = m_owner->noStemGuessFor(s1.lowHz, s1.highHz, s1.panLo, s1.panHi);
                const wxString forms[5] = {t1 + ". " + m_owner->guessText(gg, 0), t1 + ". " + m_owner->guessText(gg, 2),
                                           t1s + ". " + m_owner->guessText(gg, 2), head + m_owner->guessText(gg, 2), m_owner->guessText(gg, 2)};
                gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
                for (int k = 0; k < 5; ++k) {
                    double rw, rh;
                    gc->GetTextExtent(forms[k], &rw, &rh);
                    if (rw <= pr.width + FromDIP(24) || k == 4) {
                        drawText(gc.get(), forms[k], pr.x - FromDIP(20), pr.y - FromDIP(19));
                        break;
                    }
                }
            }
        }
    }
    // Iteration 6: until the spots are found (they come with the finished map, about a second) the guidance line says so;
    // when no box keeps the tone and isolates, it says what to do instead.
    // Round 12: not in the stem view: what plays there is said once, on the status card
    if (guide && map && !map->highlight.empty() && map->spots.empty() && !map->stemView) {
        // round 11: the stem view never has spots: say plainly what plays
        const bool onNow = m_owner->stemState() && on;
        // round 11 iteration 2: shorter forms for a narrow map (1280x720 cut the long one off), and Hear removed said as such
        const bool rem = onNow && m_owner->params().removed;
        std::vector<wxString> forms;
        if (!map->done) forms = {"Finding boxes to try..."};
        else if (!map->stemView) forms = {"No box to suggest here: drag your own box around the brightest amber", "No box to suggest: drag your own box",
                                          "Drag your own box"};
        else if (rem) forms = {"Hear removed is on: you hear what Isolate takes out, the band without the separated guitar",
                               "Hear removed: the band without the separated guitar", "Hear removed is on"};
        else if (onNow) forms = {"You hear the whole guitar, from its separated stem: drag a box to narrow it",
                                 "The whole guitar, from its separated stem: drag a box to narrow it", "The whole guitar, from its stem",
                                 "The whole guitar"};
        else forms = {"The guitar from its separated stem: switch On to hear it, drag a box to narrow it", "The guitar from its stem: switch On to hear it",
                      "Switch On to hear it"};
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text2));
        const double avail = pr.GetRight() - (pr.x - FromDIP(20));   // within the plot's right edge
        wxString t = forms.back();
        for (const wxString& f : forms) {
            double fw, fh;
            gc->GetTextExtent(f, &fw, &fh);
            if (fw <= avail) { t = f; break; }
        }
        drawText(gc.get(), t, pr.x - FromDIP(20), pr.y - FromDIP(19));
    }
    // Fit to the solo's band (a starting point): dashed, full stereo width
    const FitResult& fit = m_owner->lastFit();
    if (fit.ok && !fit.interim) {
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->SetPen(wxPen(A(ui::pal::text2, 170), 1, wxPENSTYLE_SHORT_DASH));
        const double a = xOf(fit.lowHz), b = xOf(fit.highHz);
        gc->DrawRectangle(a, pr.y, b - a, pr.height);
    }
    const wxColour edgeC = on ? ui::C(ui::pal::accentHi) : ui::C(ui::pal::text2);
    auto edgePen = [&](int edge, bool hot) { return wxPen(sel == edge || hot ? ui::C(ui::pal::text) : edgeC, FromDIP(sel == edge || hot ? 3 : 2)); };
    const Drag hov = m_drag == Drag::None && m_hoverX >= 0 ? hit(m_hoverX, m_hoverY) : m_drag;
    auto hot = [&](std::initializer_list<Drag> ds) { return std::find(ds.begin(), ds.end(), hov) != ds.end(); };
    gc->SetBrush(*wxTRANSPARENT_BRUSH);
    if (!guide) {
        gc->SetPen(edgePen(0, hot({Drag::Low, Drag::LowPanLo, Drag::LowPanHi})));
        gc->StrokeLine(xl, yt, xl, yb);
        gc->SetPen(edgePen(1, hot({Drag::High, Drag::HighPanLo, Drag::HighPanHi})));
        gc->StrokeLine(xh, yt, xh, yb);
        gc->SetPen(edgePen(2, hot({Drag::PanLo, Drag::LowPanLo, Drag::HighPanLo})));
        gc->StrokeLine(xl, yt, xh, yt);
        gc->SetPen(edgePen(3, hot({Drag::PanHi, Drag::LowPanHi, Drag::HighPanHi})));
        gc->StrokeLine(xl, yb, xh, yb);
    }
    if (!full) {
        // knobs in the middle of each edge
        gc->SetPen(wxPen(ui::C(ui::pal::bg0), FromDIP(1)));
        gc->SetBrush(wxBrush(edgeC));
        const double my = 0.5 * (yt + yb), mx = 0.5 * (xl + xh);
        gc->DrawRoundedRectangle(xl - FromDIP(3.5), my - FromDIP(10), FromDIP(7), FromDIP(20), FromDIP(3));
        gc->DrawRoundedRectangle(xh - FromDIP(3.5), my - FromDIP(10), FromDIP(7), FromDIP(20), FromDIP(3));
        gc->DrawRoundedRectangle(mx - FromDIP(10), yt - FromDIP(3.5), FromDIP(20), FromDIP(7), FromDIP(3));
        gc->DrawRoundedRectangle(mx - FromDIP(10), yb - FromDIP(3.5), FromDIP(20), FromDIP(7), FromDIP(3));
    }
    // tags: the frequency edges (Hz + note) above, the stereo edges at the right
    if (!full) {
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(on ? ui::pal::onAccent : ui::pal::text));
        auto tag = [&](const wxString& t, double x, double y, bool right) {
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            const double padX = FromDIP(5);
            double tx = right ? x : x - w - 2 * padX;
            tx = std::clamp(tx, 0.0, size().x - w - 2 * padX);
            const wxRect r(int(tx), int(y), int(w + 2 * padX), int(h + FromDIP(4)));
            ui::FillRoundRect(gc.get(), r, FromDIP(3), on ? edgeC : ui::C(ui::pal::bg3));
            drawText(gc.get(), t, r.x + padX, r.y + FromDIP(2));
        };
        const double ty = pr.y - FromDIP(19);
        tag(wxString::FromUTF8(FormatHz(lo) + " " + NoteName(lo)), xl + FromDIP(1), ty, false);
        tag(wxString::FromUTF8(FormatHz(hi) + " " + NoteName(hi)), xh - FromDIP(1), ty, true);
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
        auto ptag = [&](double v, double y) {
            const wxString t = wxString::FromUTF8(FormatPan(v));
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            drawText(gc.get(), t, pr.GetRight() + FromDIP(5), std::clamp(y - h / 2, 0.0, size().y - h));
        };
        if (pl > -1.0 || ph < 1.0) {
            ptag(pl, yt);
            if (yb - yt > FromDIP(12)) ptag(ph, yb);
        }
    }
    // Iteration 5: the live readout while a box is drawn, resized or moved: how much it isolates and how much of the
    // guitar it keeps (the map's estimate: the learned guitar share, or the guitar stem when the song is split), with a
    // warning before the box gets thin or too wide. Painted here (no re-layout of the panel during the drag).
    // Round 9: when the box is wider than the box before it (a spot picked, a box drawn or nudged without a warning) and
    // isolates clearly less, the readout says so at once ("wider lets the band back in", the box before's numbers), and
    // once the gesture is over a callout stays with Step back (Backspace) and Keep wider.
    m_readout = m_warn = m_stepBtn = m_keepBtn = wxRect();
    double wgNow = 0, wkNow = 0;
    const bool warn = map && !full && m_owner->widenWarning(&wgNow, &wkNow);
    const IsolatePanel::StepRef& ref = m_owner->stepRef();
    const wxString refName = ref.spot >= 0 ? wxString::Format("box %d", ref.spot + 1) : wxString("box before");
    const double m2 = FromDIP(2), gapC = FromDIP(12), rxa = std::min(xl, xh), rxb = std::max(xl, xh);
    auto ov = [](double x0, double y0, double x1, double y1, double a0, double b0, double a1, double b1) {
        return std::max(0.0, std::min(x1, a1) - std::max(x0, a0)) * std::max(0.0, std::min(y1, b1) - std::max(y0, b0));
    };
    struct Place { double x = 0, y = 0, w = 0, h = 0, cost = 1e300; };
    // beside the box (right, else left), at its top, inside the plot; under or over it when neither side has room
    // Iteration 7: of the places beside, under and over the box, the one that covers least of the box itself and
    // of the spots (a callout over spot 1 hid it on one song), the plot's edges kept. Round 9: and of the numbers and
    // spot 1's caption (shown when the box is not being drawn).
    auto placeWH = [&](double w, double h) {
        Place pl;
        pl.w = w;
        pl.h = h;
        auto clampX = [&](double x) { return std::clamp(x, double(pr.x) + m2, std::max(double(pr.x) + m2, pr.GetRight() - w - m2)); };
        auto clampY = [&](double y) { return std::clamp(y, double(pr.y) + m2, std::max(double(pr.y) + m2, pr.GetBottom() - h - m2)); };
        const std::pair<double, double> cand[] = {
            {rxb + gapC, yt}, {rxa - gapC - w, yt}, {rxb + gapC, yb - h}, {rxa - gapC - w, yb - h}, {rxb + gapC, 0.5 * (yt + yb - h)},
            {rxa - gapC - w, 0.5 * (yt + yb - h)}, {rxa, yb + FromDIP(10)}, {rxa, yt - h - FromDIP(10)}, {rxb - w, yb + FromDIP(10)},
            {rxb - w, yt - h - FromDIP(10)}};
        auto costAt = [&](double cx, double cy) {
            // the box itself (any overlap at all counts, its 6 px margin less) and the spots
            double c = 4.0 * ov(cx, cy, cx + w, cy + h, rxa - FromDIP(6), yt - FromDIP(6), rxb + FromDIP(6), yb + FromDIP(6)) +
                       40.0 * ov(cx, cy, cx + w, cy + h, rxa - 1, yt - 1, rxb + 1, yb + 1);
            for (const wxRect& sr : m_spotRects)
                if (!sr.IsEmpty()) c += ov(cx, cy, cx + w, cy + h, sr.x - 3, sr.y - 3, sr.GetRight() + 4, sr.GetBottom() + 4);
            for (const wxRect& br : m_badges)
                if (!br.IsEmpty()) c += 20.0 * ov(cx, cy, cx + w, cy + h, br.x - 2, br.y - 2, br.GetRight() + 3, br.GetBottom() + 3);
            if (!m_caption.IsEmpty()) c += 20.0 * ov(cx, cy, cx + w, cy + h, m_caption.x - 2, m_caption.y - 2, m_caption.GetRight() + 3, m_caption.GetBottom() + 3);
            return c;
        };
        for (size_t k = 0; k < std::size(cand); ++k) {
            const double cx = clampX(cand[k].first), cy = clampY(cand[k].second);
            const double c = costAt(cx, cy) + 1e-3 * double(k);   // the earlier places when equal
            if (c < pl.cost) { pl.cost = c; pl.x = cx; pl.y = cy; }
        }
        if (pl.cost >= 1.0) {   // nothing beside the box is free: the free place in the plot nearest the box
            const double step = FromDIP(6), mx = 0.5 * (rxa + rxb), my = 0.5 * (yt + yb);
            double bestG = 1e300;
            for (double cy = pr.y + m2; cy + h <= pr.GetBottom() - m2; cy += step)
                for (double cx = pr.x + m2; cx + w <= pr.GetRight() - m2; cx += step) {
                    const double c0 = costAt(cx, cy), gc2 = c0 + 0.05 * std::hypot(cx + 0.5 * w - mx, cy + 0.5 * h - my);
                    if (gc2 < bestG) { bestG = gc2; pl.x = cx; pl.y = cy; pl.cost = c0; }
                }
        }
        return pl;
    };
    const wxFont big = ui::Font(ui::Type::BodyStrong), sm = ui::Font(ui::Type::Small);
    struct Form { wxString l[5]; int n; };
    auto measure = [&](const Form& fm, double pad, double* lh) {
        double wmax = 0, hsum = 0;
        for (int k = 0; k < fm.n; ++k) {
            double lw, lhk;
            gc->SetFont(k == 0 ? big : sm, ui::C(ui::pal::text));
            gc->GetTextExtent(fm.l[k], &lw, &lhk);
            wmax = std::max(wmax, lw);
            hsum += lhk;
            lh[k] = lhk;
        }
        return wxSize(int(std::ceil(wmax + 2 * pad)), int(std::ceil(hsum + 2 * pad + FromDIP(2) * (fm.n - 1))));
    };
    if ((dragging || m_forceReadout) && !full && map) {
        double gdb = 0, kdb = 0;
        if (EstimateRegionGain(*map, lo, hi, pl, ph, gdb, &kdb)) {
            // round 11: no verdict from the mix-only estimate (it was off by more than the error it stated)
            Verdict v = map->stemView ? Verdict{"", ui::pal::accentHi} : Verdict{"all of the mix in this range plays", ui::pal::text};
            const bool measured = map->stemView && m_owner->stemBoxKept(kdb);   // round 11 iteration 2: measured, not estimated
            if (warn) v = {"wider than the box before: Backspace steps back", ui::pal::danger};
            // Iteration 8: the full callout (four lines) where it has a free place; when it has none (a small map, a
            // box over most of the plot) the compact one (two lines), so it shares space with neither the box nor a spot.
            const wxString verdict = wxString::FromUTF8(v.text);
            const std::string vs = v.text;
            const wxString shortV = wxString::FromUTF8(vs.substr(0, vs.find(':')));
            // round 10: the stem view gives the share of the separated guitar the box holds (measured on the stem). Round 11:
            // the mix-only readout gives the box's range and no number (the estimate was off by more than the error it stated)
            const std::string panTxt = pl <= -1.0 && ph >= 1.0 ? std::string("full stereo width") : "stereo " + FormatPan(pl) + " to " + FormatPan(ph);
            const wxString range = wxString::FromUTF8(FormatHz(lo) + " - " + FormatHz(hi)), rangeP = wxString::FromUTF8(panTxt);
            // round 12: the calibrated range of the box's gain over the rest (SoloMap.h GainGuess) as the verdict line
            const GainGuess gg = map->stemView ? GainGuess{} : m_owner->noStemGuessFor(lo, hi, pl, ph);
            const wxString source = m_owner->guessText(gg, 1);
            Form forms[2] = {
                {{range, rangeP, warn ? verdict : m_owner->guessText(gg, 1)}, 3},
                {{range, warn ? shortV : m_owner->guessText(gg, 2)}, 2}};
            if (map->stemView) {
                forms[0] = measured ? Form{{wxString::Format("keeps %d%% of the separated guitar", KeepPct(kdb)), "measured on the stem, through this box", "the band stays down"}, 3}
                                    : Form{{wxString("measuring..."), "what this box keeps of the separated guitar", "the band stays down"}, 3};
                forms[1] = measured ? Form{{wxString::Format("keeps %d%% of the separated guitar", KeepPct(kdb))}, 1} : Form{{wxString("measuring...")}, 1};
            }
            if (warn) {   // round 9: the box before, to compare (round 11: by name, no estimate)
                forms[0].l[3] = "more of the mix comes in than with " + refName;
                forms[0].l[4] = source;
                forms[0].n = 5;
                forms[1].l[1] = "wider than " + refName + ": more of the mix";
            }
            int fi = 0;
            double lh[2][5] = {};
            const double pads[2] = {double(FromDIP(8)), double(FromDIP(6))};
            const wxSize s0 = measure(forms[0], pads[0], lh[0]);
            Place at = placeWH(s0.x, s0.y);
            if (at.cost >= 1.0) {
                const wxSize s1 = measure(forms[1], pads[1], lh[1]);
                const Place a2 = placeWH(s1.x, s1.y);
                if (a2.cost < at.cost) { at = a2; fi = 1; }
            }
            if (at.cost >= 1.0) {
                // Iteration 2: no free place in the plot for either form (a small map at 1280x720 with spots around the box,
                // the warning's longer lines): one line in the map's title row instead, as the warning's callout does, so
                // the readout never covers a spot, a number or the box.
                const double bx = pr.x - FromDIP(26), by = FromDIP(1), bh = std::max(double(FromDIP(14)), double(pr.y - FromDIP(21)) - by);
                const double bw = pr.GetRight() + FromDIP(40) - FromDIP(2) - bx, pad = FromDIP(6);
                const bool sv = map->stemView;
                const wxString texts[4] = {
                    warn ? "Wider than " + refName + ": more of the mix comes in. Backspace steps back"
                    : sv ? (measured ? wxString::Format("This box keeps %d%% of the separated guitar (measured on the stem)", KeepPct(kdb))
                                     : wxString("Measuring what this box keeps of the separated guitar..."))
                         : "This box: " + range + ", " + rangeP + ". " + m_owner->guessText(gg, 1),
                    warn ? "Wider than " + refName + ": Backspace steps back"
                    : sv ? (measured ? wxString::Format("This box keeps %d%% of the separated guitar", KeepPct(kdb)) : wxString("Measuring what the box keeps..."))
                         : "This box: " + m_owner->guessText(gg, 1),
                    warn ? "Wider than " + refName
                    : sv ? (measured ? wxString::Format("Keeps %d%% of the separated guitar", KeepPct(kdb)) : wxString("Measuring..."))
                         : m_owner->guessText(gg, 2),
                    warn ? wxString("Wider than before") : sv ? (measured ? wxString::Format("%d%% of the separated guitar", KeepPct(kdb)) : wxString("Measuring...")) : m_owner->guessText(gg, 3)};
                wxString t = texts[3];
                gc->SetFont(sm, ui::C(v.color));
                for (const wxString& tv : texts) {
                    double tw, th;
                    gc->GetTextExtent(tv, &tw, &th);
                    if (2 * pad + tw <= bw) { t = tv; break; }
                }
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(ui::C(ui::pal::bg1)));
                gc->DrawRectangle(0, 0, size().x, pr.y - FromDIP(20));
                m_hint = wxRect();
                m_readout = wxRect(int(bx), int(by), int(bw), int(bh));
                ui::FillRoundRect(gc.get(), m_readout, FromDIP(4), wxColour(6, 7, 10, 235), ui::C(v.color, 200), warn ? FromDIP(1.5) : 1.0);
                double tw, th;
                gc->SetFont(sm, ui::C(v.color));
                gc->GetTextExtent(t, &tw, &th);
                drawText(gc.get(), t, bx + pad, by + (bh - th) / 2);
                fi = -1;
            }
            if (fi >= 0) {   // in the plot (fi < 0: drawn in the title row above)
                const Form& fm = forms[fi];
                const double pad = pads[fi];
                m_readout = wxRect(int(at.x), int(at.y), int(at.w), int(at.h));
                ui::FillRoundRect(gc.get(), m_readout, FromDIP(5), wxColour(6, 7, 10, 228), ui::C(v.color, 200), warn ? FromDIP(2) : 1.0);
                double ty = at.y + pad;
                for (int k = 0; k < fm.n; ++k) {
                    const bool isVerdict = (fi == 0 && k == 2) || (fi == 1 && k == 1);
                    const bool faintLine = fi == 0 && k == fm.n - 1;
                    gc->SetFont(k == 0 ? big : sm, ui::C(isVerdict ? v.color : faintLine ? ui::pal::text3 : ui::pal::text));
                    drawText(gc.get(), fm.l[k], at.x + pad, ty);
                    ty += lh[fi][k] + FromDIP(2);
                }
            }
        }
    } else if (warn && !m_owner->spotListening()) {
        // Round 9: after the gesture the warning stays (until the box is stepped back, kept, or no longer lets the band
        // back in), with its two buttons. Full form, else a compact one where the full one has no free place.
        const wxString b1 = "Step back", b2 = "Keep wider";
        double bw1, bh1, bw2, bh2;
        gc->SetFont(sm, ui::C(ui::pal::text));
        gc->GetTextExtent(b1, &bw1, &bh1);
        gc->GetTextExtent(b2, &bw2, &bh2);
        const double bpx = FromDIP(9), bpy = FromDIP(3), bgap = FromDIP(6);
        const double btnW1 = bw1 + 2 * bpx, btnW2 = bw2 + 2 * bpx, btnH = std::max(bh1, bh2) + 2 * bpy;
        Form forms[2] = {
            // round 11: by name, no estimate (the mix-only numbers were off by more than the error they stated)
            {{"Wider than " + refName, "more of the mix comes in", "Step back returns to " + refName}, 3},
            {{"Wider than " + refName + ": more of the mix"}, 1}};
        int fi = 0;
        double lh[2][5] = {};
        const double pads[2] = {double(FromDIP(8)), double(FromDIP(6))};
        wxSize sz[2];
        for (int k = 0; k < 2; ++k) {
            sz[k] = measure(forms[k], pads[k], lh[k]);
            sz[k].x = std::max(sz[k].x, int(std::ceil(btnW1 + bgap + btnW2 + 2 * pads[k])));
            sz[k].y += int(std::ceil(FromDIP(6) + btnH));
        }
        Place at = placeWH(sz[0].x, sz[0].y);
        if (at.cost >= 1.0) {
            const Place a2 = placeWH(sz[1].x, sz[1].y);
            if (a2.cost < at.cost) { at = a2; fi = 1; }
        }
        if (at.cost >= 1.0) {
            // No free place in the plot (boxes across it, a small map): one line in the map's title row instead, over the
            // title, the legends and the key hint (the warning matters more), above the edge tags.
            const double bx = pr.x - FromDIP(26), by = FromDIP(1), bh = std::max(double(FromDIP(14)), double(pr.y - FromDIP(21)) - by);
            const double bbh = bh - FromDIP(4);   // the buttons fit the row (above the edge tags)
            const double bw = pr.GetRight() + FromDIP(40) - FromDIP(2) - bx, pad = FromDIP(6);
            const wxString texts[4] = {
                "Wider than " + refName + ": more of the mix comes in (Step back returns to it)",
                "Wider than " + refName + ": more of the mix comes in",
                "Wider than " + refName, wxString("Wider than before")};
            wxString t = texts[3];
            for (const wxString& v : texts) {
                double tw, th;
                gc->SetFont(sm, ui::C(ui::pal::danger));
                gc->GetTextExtent(v, &tw, &th);
                if (pad + tw + FromDIP(10) + btnW1 + bgap + btnW2 + pad <= bw) { t = v; break; }
            }
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(ui::C(ui::pal::bg1)));
            gc->DrawRectangle(0, 0, size().x, pr.y - FromDIP(20));
            m_hint = wxRect();
            m_warn = wxRect(int(bx), int(by), int(bw), int(bh));
            ui::FillRoundRect(gc.get(), m_warn, FromDIP(4), wxColour(6, 7, 10, 235), ui::C(ui::pal::danger, 220), FromDIP(1.5));
            double tw, th;
            gc->SetFont(sm, ui::C(ui::pal::danger));
            gc->GetTextExtent(t, &tw, &th);
            drawText(gc.get(), t, bx + pad, by + (bh - th) / 2);
            const double yb2 = by + (bh - bbh) / 2;
            m_keepBtn = wxRect(int(bx + bw - pad - btnW2), int(yb2), int(std::ceil(btnW2)), int(std::ceil(bbh)));
            m_stepBtn = wxRect(m_keepBtn.x - int(bgap) - int(std::ceil(btnW1)), int(yb2), int(std::ceil(btnW1)), int(std::ceil(bbh)));
        } else {
            const Form& fm = forms[fi];
            const double pad = pads[fi];
            m_warn = wxRect(int(at.x), int(at.y), int(at.w), int(at.h));
            ui::FillRoundRect(gc.get(), m_warn, FromDIP(5), wxColour(6, 7, 10, 235), ui::C(ui::pal::danger, 220), FromDIP(2));
            double ty = at.y + pad;
            for (int k = 0; k < fm.n; ++k) {
                gc->SetFont(k == 0 ? big : sm, ui::C(k == 0 ? ui::pal::danger : k == 1 ? ui::pal::text : ui::pal::text2));
                drawText(gc.get(), fm.l[k], at.x + pad, ty);
                ty += lh[fi][k] + FromDIP(2);
            }
            ty += FromDIP(4);
            m_stepBtn = wxRect(int(at.x + pad), int(ty), int(std::ceil(btnW1)), int(std::ceil(btnH)));
            m_keepBtn = wxRect(m_stepBtn.GetRight() + 1 + int(bgap), int(ty), int(std::ceil(btnW2)), int(std::ceil(btnH)));
        }
        ui::FillRoundRect(gc.get(), m_stepBtn, FromDIP(4), ui::C(ui::pal::accent));
        ui::FillRoundRect(gc.get(), m_keepBtn, FromDIP(4), ui::C(ui::pal::bg3), ui::C(ui::pal::lineStrong));
        gc->SetFont(sm, ui::C(ui::pal::onAccent));
        drawText(gc.get(), b1, m_stepBtn.x + bpx, m_stepBtn.y + (m_stepBtn.height - bh1) / 2);
        gc->SetFont(sm, ui::C(ui::pal::text));
        drawText(gc.get(), b2, m_keepBtn.x + bpx, m_keepBtn.y + (m_keepBtn.height - bh2) / 2);
    }
    // listening spot
    if (m_owner->spotListening()) {
        const double hz = m_owner->spotHz(), pan = m_owner->spotPan();
        const double a = xOf(hz * std::exp2(-kSpotSt / 12)), b = xOf(hz * std::exp2(kSpotSt / 12));
        const double t = yOf(pan - kSpotPan), u = yOf(pan + kSpotPan);
        gc->SetBrush(wxBrush(wxColour(255, 255, 255, 40)));
        gc->SetPen(wxPen(ui::C(ui::pal::text), FromDIP(1.5)));
        gc->DrawEllipse(a - FromDIP(3), t - FromDIP(3), b - a + FromDIP(6), u - t + FromDIP(6));
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
        const wxString s = wxString::FromUTF8("Hearing " + NoteName(hz) + "  " + FormatPan(pan));
        double w, h;
        gc->GetTextExtent(s, &w, &h);
        drawText(gc.get(), s, std::clamp(b + FromDIP(6), double(pr.x), pr.GetRight() - w), std::clamp(0.5 * (t + u) - h / 2, double(pr.y), pr.GetBottom() - h));
    }
    // pointer readout
    if (m_hoverX >= pr.x && m_hoverX <= pr.GetRight() && m_hoverY >= pr.y && m_hoverY <= pr.GetBottom() && m_drag == Drag::None) {
        const double hz = hzOf(m_hoverX), pan = panOf(m_hoverY);
        wxString t = wxString::FromUTF8(FormatHz(hz) + "  " + NoteName(hz) + "  " + FormatPan(pan));
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
        double w, h;
        gc->GetTextExtent(t, &w, &h);
        double tx = m_hoverX + FromDIP(10);
        if (tx + w > pr.GetRight()) tx = m_hoverX - w - FromDIP(10);
        ui::FillRoundRect(gc.get(), wxRect(int(tx) - FromDIP(4), m_hoverY - int(h) - FromDIP(10), int(w) + FromDIP(8), int(h) + FromDIP(4)), FromDIP(3),
                          wxColour(6, 7, 10, 200));
        drawText(gc.get(), t, tx, m_hoverY - h - FromDIP(8));
    }
}

} // namespace rm::isolate
