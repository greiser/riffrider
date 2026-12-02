#include "isolate/FocusMapView.h"

#include "app/AppContext.h"
#include "isolate/FocusMap.h"
#include "isolate/IsolatePanel.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/image.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace rm::isolate {

namespace {
constexpr double kFloorDb = -60.0;      // the darkest the map shows (below the loudest cell)
constexpr double kTiltDbPerOct = 3.0;   // display only: +3 dB per octave around 1 kHz, so a sound's brightness does not
                                        // depend on its register (music falls about that much per octave)
constexpr int kDragPx = 4;              // a press that moves less than this is a click
constexpr int kFlatPx = 4;              // a new box drawn flatter than this (DIP) takes the whole stereo width (a band),
                                        // narrower than this the whole frequency range; anything taller is the stereo
                                        // range it covers (round 14: was 8, so a narrow centered range could only be typed)
constexpr double kSpotSt = 1.0, kSpotPan = 0.12;   // the spot heard with the right button: +-1 semitone x +-0.12

wxColour Ramp(double t)
{
    // one neutral ramp, dark to light (blue-gray to teal to near white)
    static const double st[][4] = {{0.00, 22, 24, 30}, {0.30, 24, 52, 70}, {0.55, 30, 110, 128}, {0.78, 70, 185, 190}, {1.00, 236, 250, 250}};
    t = std::clamp(t, 0.0, 1.0);
    for (int i = 1; i < 5; ++i)
        if (t <= st[i][0]) {
            const double u = (t - st[i - 1][0]) / (st[i][0] - st[i - 1][0]);
            return wxColour((unsigned char)std::lround(st[i - 1][1] + u * (st[i][1] - st[i - 1][1])),
                            (unsigned char)std::lround(st[i - 1][2] + u * (st[i][2] - st[i - 1][2])),
                            (unsigned char)std::lround(st[i - 1][3] + u * (st[i][3] - st[i - 1][3])));
        }
    return wxColour(236, 250, 250);
}

wxString Dot() { return wxString::FromUTF8(" \xC2\xB7 "); }

wxString StText(double st)
{
    if (st >= 9.95 || std::abs(st - std::round(st)) < 0.05) return wxString::Format("%.0f st", st);
    return wxString::Format("%.1f st", st);
}

wxString PanWidthText(double w) { return wxString::Format("%d%%", int(std::lround(w / 2.0 * 100.0))); }
} // namespace

FocusMapView::FocusMapView(IsolatePanel* owner, wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS), m_owner(owner)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(FromDIP(420), FromDIP(160)));
    Bind(wxEVT_PAINT, &FocusMapView::onPaint, this);
    Bind(wxEVT_LEFT_DOWN, &FocusMapView::onDown, this);
    Bind(wxEVT_LEFT_DCLICK, &FocusMapView::onDouble, this);
    Bind(wxEVT_RIGHT_DOWN, &FocusMapView::onRightDown, this);
    Bind(wxEVT_MOTION, &FocusMapView::onMotion, this);
    Bind(wxEVT_LEFT_UP, &FocusMapView::onUp, this);
    Bind(wxEVT_RIGHT_UP, &FocusMapView::onUp, this);
    Bind(wxEVT_MOUSEWHEEL, &FocusMapView::onWheel, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { release(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { if (m_drag == None && !m_listening) { m_hoverX = m_hoverY = -1; Refresh(false); } });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (!m_owner->sendMapKey(e.GetKeyCode(), e.ShiftDown(), e.ControlDown(), e.AltDown())) e.Skip();
    });
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    SetToolTip("The loop's sound: frequency across (low to high), stereo position down (left at the top); brighter = louder.\n"
               "Drag a box around what you want to hear; drag inside it to move it, drag its edges to resize; double-click: "
               "the whole sound again.\n"
               "Wheel: move the box a semitone (Shift: 5 cents, Ctrl: an octave); Alt+wheel: wider / narrower. Over the L / R "
               "labels: the stereo position (Alt: its width).\n"
               "Keys: Left / Right move, Alt+Left / Alt+Right (or - / +) narrower / wider, Up / Down the stereo position, "
               "PageUp / PageDown its width, Backspace Step back, Home the whole sound.\n"
               "Hold the right button to hear only the spot under the pointer.");
}

wxRect FocusMapView::plot() const
{
    const wxSize s = GetClientSize();
    const int l = FromDIP(34), r = FromDIP(10), t = FromDIP(42), b = FromDIP(32);
    return wxRect(l, t, std::max(10, s.x - l - r), std::max(10, s.y - t - b));
}

double FocusMapView::xOf(double hz) const
{
    const wxRect p = plot();
    return p.x + std::log(std::clamp(hz, kMapLoHz, kMapHiHz) / kMapLoHz) / std::log(kMapHiHz / kMapLoHz) * p.width;
}
double FocusMapView::hzOf(double x) const
{
    const wxRect p = plot();
    return std::clamp(kMapLoHz * std::exp((x - p.x) / p.width * std::log(kMapHiHz / kMapLoHz)), kMinHz, kMaxHz);
}
// A pointer on the plot's last column / row or past the border is the map's edge itself: exactly 20 Hz / 20 kHz, L100 /
// R100 (round 14: the last pixel column was 19.83 kHz and the last row R98.7, so the edges could not be drawn to).
int FocusMapView::edgeX(int x) const
{
    const wxRect p = plot();
    if (x <= p.x) return p.x;
    if (x >= p.GetRight()) return p.x + p.width;
    return x;
}
int FocusMapView::edgeY(int y) const
{
    const wxRect p = plot();
    if (y <= p.y) return p.y;
    if (y >= p.GetBottom()) return p.y + p.height;
    return y;
}
double FocusMapView::yOf(double pan) const
{
    const wxRect p = plot();
    return p.y + (std::clamp(pan, -1.0, 1.0) + 1.0) / 2.0 * p.height;
}
double FocusMapView::panOf(double y) const
{
    const wxRect p = plot();
    return std::clamp((y - p.y) / p.height * 2.0 - 1.0, -1.0, 1.0);
}

wxRect FocusMapView::boxRect() const
{
    const Box b = m_owner->box();
    if (b.whole()) return wxRect();
    const int x0 = int(std::lround(xOf(b.lowHz))), x1 = int(std::lround(xOf(b.highHz)));
    const int y0 = int(std::lround(yOf(b.panLo))), y1 = int(std::lround(yOf(b.panHi)));
    return wxRect(x0, y0, std::max(1, x1 - x0), std::max(1, y1 - y0));
}

void FocusMapView::mapChanged()
{
    if (auto m = m_owner->energyMap(); m && m->done) renderPicture(*m);
    Refresh(false);
}

void FocusMapView::renderPicture(const EnergyMap& m)
{
    wxImage img(m.cols, m.rows);
    for (int r = 0; r < m.rows; ++r)
        for (int c = 0; c < m.cols; ++c) {
            const double hz = EnergyMap::ColHz(c + 0.5);
            const double db = m.at(r, c) + kTiltDbPerOct * std::log2(hz / 1000.0);
            const wxColour col = Ramp((db - kFloorDb) / -kFloorDb);
            img.SetRGB(c, r, col.Red(), col.Green(), col.Blue());
        }
    m_picImg = img;
    m_pic = wxBitmap();
}

int FocusMapView::hitAt(int x, int y) const
{
    const Box b = m_owner->box();
    if (b.whole()) return New;
    const wxRect pr = plot();
    const double xl = xOf(b.lowHz), xh = xOf(b.highHz), yt = yOf(b.panLo), yb = yOf(b.panHi), tol = FromDIP(6);
    const bool inX = x >= xl - tol && x <= xh + tol, inY = y >= yt - tol && y <= yb + tol;
    if (!inX || !inY) return New;
    int h = None;
    // an edge at the plot's border is grabbed too (a band over the whole stereo width narrows from its top or bottom row)
    (void)pr;
    if (std::abs(x - xl) <= tol) h |= Low;
    else if (std::abs(x - xh) <= tol) h |= High;
    if (std::abs(y - yt) <= tol) h |= Top;
    else if (std::abs(y - yb) <= tol) h |= Bottom;
    if (h) return h;
    if (x >= xl && x <= xh && y >= yt && y <= yb) return Move;
    return New;
}

void FocusMapView::onDown(wxMouseEvent& e) { press(e.GetX(), e.GetY(), e.ShiftDown(), e.ControlDown(), false, e.AltDown()); }
void FocusMapView::onRightDown(wxMouseEvent& e) { press(e.GetX(), e.GetY(), e.ShiftDown(), e.ControlDown(), true, false); }
void FocusMapView::onMotion(wxMouseEvent& e)
{
    if (m_drag != None || m_listening) move(e.GetX(), e.GetY(), e.ShiftDown(), e.ControlDown());
    updateHover(e.GetX(), e.GetY());
}
void FocusMapView::onUp(wxMouseEvent&) { release(); }
void FocusMapView::onWheel(wxMouseEvent& e)
{
    const int rot = e.GetWheelRotation(), delta = std::max(1, e.GetWheelDelta());
    const int steps = rot / delta != 0 ? rot / delta : (rot > 0 ? 1 : rot < 0 ? -1 : 0);
    if (steps) wheel(e.GetX(), e.GetY(), steps, e.ShiftDown(), e.ControlDown(), e.AltDown());
}
void FocusMapView::onDouble(wxMouseEvent& e)
{
    const wxRect p = plot();
    if (p.Contains(e.GetPosition())) m_owner->wholeRange();
}

void FocusMapView::press(int x, int y, bool shift, bool ctrl, bool right, bool alt)
{
    SetFocus();
    const wxRect p = plot();
    m_hoverX = x;
    m_hoverY = y;
    if (right || alt) {
        if (!p.Contains(x, y)) return;
        m_listening = true;
        if (!HasCapture()) CaptureMouse();
        m_owner->startSpotListen(hzOf(x), panOf(y));
        Refresh(false);
        return;
    }
    if (!p.Contains(x, y) && hitAt(x, y) == New) return;
    m_drag = ctrl ? int(New) : hitAt(x, y);
    m_downX = x;
    m_downY = y;
    m_moved = false;
    const Box b = m_owner->box();
    m_lo0 = b.lowHz;
    m_hi0 = b.highHz;
    m_pl0 = b.panLo;
    m_ph0 = b.panHi;
    m_hz0 = hzOf(edgeX(x));
    m_pan0 = panOf(edgeY(y));
    if (!HasCapture()) CaptureMouse();
    m_owner->beginGesture();
    m_owner->setLiveDrag(true);
    (void)shift;
}

void FocusMapView::move(int x, int y, bool shift, bool ctrl)
{
    (void)ctrl;
    const wxRect p = plot();
    const int cx = edgeX(x), cy = edgeY(y);
    (void)p;
    if (m_listening) {
        m_owner->moveSpotListen(hzOf(cx), panOf(cy));
        Refresh(false);
        return;
    }
    if (m_drag == None) return;
    if (!m_moved && std::abs(x - m_downX) < kDragPx && std::abs(y - m_downY) < kDragPx) return;
    m_moved = true;
    const bool snap = m_owner->snap() && !shift;
    auto sn = [&](double hz) { return snap ? m_owner->snapHz(hz) : hz; };
    const double minR = std::exp2(kMinWidthSt / 12.0);
    const double hz = hzOf(cx), pan = panOf(cy);
    Box b{m_lo0, m_hi0, m_pl0, m_ph0};
    if (m_drag == New) {
        double lo = std::min(m_hz0, hz), hi = std::max(m_hz0, hz);
        lo = sn(lo);
        hi = sn(hi);
        if (hi < lo * minR) {   // at least a semitone, around the drag's middle
            const double c = std::sqrt(lo * hi);
            lo = c / std::sqrt(minR);
            hi = c * std::sqrt(minR);
        }
        const bool flat = std::abs(cy - m_downY) < FromDIP(kFlatPx), thin = std::abs(cx - m_downX) < FromDIP(kFlatPx);
        b.lowHz = thin && !flat ? kMinHz : lo;
        b.highHz = thin && !flat ? kMaxHz : hi;
        if (flat) { b.panLo = -1.0; b.panHi = 1.0; }
        else {
            b.panLo = std::min(m_pan0, pan);
            b.panHi = std::max(m_pan0, pan);
            if (b.panHi - b.panLo < kMinPanWidth) {
                const double c = 0.5 * (b.panLo + b.panHi);
                b.panLo = std::max(-1.0, c - kMinPanWidth / 2);
                b.panHi = std::min(1.0, b.panLo + kMinPanWidth);
            }
        }
    } else if (m_drag == Move) {
        // the box keeps its size; its center follows the pointer (frequency in octaves, stereo in position)
        double r = hz / m_hz0;
        r = std::clamp(r, kMinHz / m_lo0, kMaxHz / m_hi0);
        double lo = m_lo0 * r;
        if (snap) { const double s = sn(lo); r = std::clamp(s / m_lo0, kMinHz / m_lo0, kMaxHz / m_hi0); lo = m_lo0 * r; }
        b.lowHz = lo;
        b.highHz = m_hi0 * r;
        const double d = std::clamp(pan - m_pan0, -1.0 - m_pl0, 1.0 - m_ph0);
        b.panLo = m_pl0 + d;
        b.panHi = m_ph0 + d;
    } else {
        if (m_drag & Low) b.lowHz = std::min(sn(hz), m_hi0 / minR);
        if (m_drag & High) b.highHz = std::max(sn(hz), m_lo0 * minR);
        if (m_drag & Top) b.panLo = std::min(pan, m_ph0 - kMinPanWidth);
        if (m_drag & Bottom) b.panHi = std::max(pan, m_pl0 + kMinPanWidth);
    }
    m_owner->setBox(b, false);
    Refresh(false);
}

void FocusMapView::release()
{
    if (HasCapture()) ReleaseMouse();
    if (m_listening) {
        m_listening = false;
        m_owner->stopSpotListen();
        Refresh(false);
        return;
    }
    if (m_drag == None) return;
    const int d = m_drag;
    m_drag = None;
    if (!m_moved && d == New) {
        // a click outside the box: the box's center jumps there (its size kept); nothing while it is the whole sound
        const Box b = m_owner->box();
        if (!b.whole()) {
            const double r = std::clamp(m_hz0 / b.centerHz(), kMinHz / b.lowHz, kMaxHz / b.highHz);
            Box n = b;
            n.lowHz = b.lowHz * r;
            n.highHz = b.highHz * r;
            if (!(b.panLo <= -1.0 && b.panHi >= 1.0)) {
                const double dp = std::clamp(m_pan0 - b.panCenter(), -1.0 - b.panLo, 1.0 - b.panHi);
                n.panLo += dp;
                n.panHi += dp;
            }
            m_owner->setBox(n, false);
        }
    }
    m_lastDrag = m_moved ? d : None;
    m_owner->setLiveDrag(false);
    m_owner->endGesture();
    Refresh(false);
}

void FocusMapView::wheel(int x, int y, int steps, bool shift, bool ctrl, bool alt)
{
    const wxRect p = plot();
    const bool overPan = x < p.x && y >= p.y - FromDIP(4) && y <= p.GetBottom() + FromDIP(4);
    m_owner->mapWheel(steps, shift, ctrl, alt, overPan);
    updateHover(x, y);
}

void FocusMapView::updateHover(int x, int y)
{
    const wxRect p = plot();
    if (p.Contains(x, y)) {
        m_hoverX = x;
        m_hoverY = y;
        m_hoverHz = hzOf(edgeX(x));
        m_hoverPan = panOf(edgeY(y));
    } else {
        m_hoverX = m_hoverY = -1;
    }
    // the pointer's shape says what a press does
    const int h = p.Contains(x, y) || hitAt(x, y) != New ? hitAt(x, y) : -1;
    wxStockCursor c = wxCURSOR_ARROW;
    if (h == Move) c = wxCURSOR_SIZING;
    else if (h == (Low) || h == (High)) c = wxCURSOR_SIZEWE;
    else if (h == Top || h == Bottom) c = wxCURSOR_SIZENS;
    else if (h == (Low | Top) || h == (High | Bottom)) c = wxCURSOR_SIZENWSE;
    else if (h == (Low | Bottom) || h == (High | Top)) c = wxCURSOR_SIZENESW;
    else if (h == New) c = wxCURSOR_CROSS;
    SetCursor(wxCursor(c));
    Refresh(false);
}

void FocusMapView::setHover(double hz, double pan)
{
    updateHover(int(std::lround(xOf(hz))), int(std::lround(yOf(pan))));
    m_hoverHz = hz;
    m_hoverPan = pan;
}

// ---- synthetic input
void FocusMapView::simulatePress(double hz, double pan, bool shift, bool right, bool ctrl)
{
    press(int(std::lround(xOf(hz))), int(std::lround(yOf(pan))), shift, ctrl, right, false);
}
void FocusMapView::simulateMove(double hz, double pan, bool shift, bool ctrl)
{
    const int x = int(std::lround(xOf(hz))), y = int(std::lround(yOf(pan)));
    move(x, y, shift, ctrl);
    updateHover(x, y);
}
void FocusMapView::simulateRelease() { release(); }
void FocusMapView::simulateClick(double hz, double pan) { simulatePress(hz, pan); simulateRelease(); }
void FocusMapView::simulateDoubleClick(double hz, double pan)
{
    simulateClick(hz, pan);
    if (plot().Contains(int(std::lround(xOf(hz))), int(std::lround(yOf(pan))))) m_owner->wholeRange();
}
void FocusMapView::simulateWheel(double hz, double pan, int steps, bool shift, bool ctrl, bool alt)
{
    wheel(int(std::lround(xOf(hz))), int(std::lround(yOf(pan))), steps, shift, ctrl, alt);
}

// ---- painting
void FocusMapView::drawStill(wxDC& dc, const wxRect& p, bool havePic)
{
    dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
    dc.Clear();
    // the plot: the energy picture (or an empty ground while it is measured). Round 13 iteration 2: blitted with the DC
    // before the graphics context exists (drawing the picture through the graphics context cost 10-15 ms per paint, and a
    // paint in progress holds up the wheel / key event that tunes the box).
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(ui::C(ui::pal::bg0)));
    dc.DrawRectangle(p);
    if (havePic) {
        // scaled once per picture and plot size (a smooth picture without scaling it on every paint)
        if (!m_pic.IsOk() || m_picSize != p.GetSize()) {
            m_pic = wxBitmap(m_picImg.Scale(p.width, p.height, wxIMAGE_QUALITY_BILINEAR));
            m_picSize = p.GetSize();
        }
        dc.DrawBitmap(m_pic, p.x, p.y);
    }
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    // frequency grid: decades and the octave C's (faint), stereo center line
    const wxFont small = ui::Font(ui::Type::Caption);
    gc->SetFont(small, ui::C(ui::pal::text2));
    static const double ticks[] = {20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000};
    static const char* tickT[] = {"20", "50", "100", "200", "500", "1k", "2k", "5k", "10k", "20k"};
    for (int i = 0; i < 10; ++i) {
        const double x = xOf(ticks[i]);
        gc->SetPen(wxPen(ui::C(ui::pal::text, 28), 1));
        gc->StrokeLine(x, p.y, x, p.GetBottom());
        const wxSize te = ui::TextExtent(small, tickT[i]);
        const double tx = std::clamp(x - te.x / 2.0, double(p.x) - te.x / 2.0, double(p.GetRight()) - te.x + 2.0);
        gc->DrawText(tickT[i], tx, p.GetBottom() + FromDIP(2));
    }
    gc->SetFont(small, ui::C(ui::pal::text3));
    double lastX = -1e9;
    for (int oct = 1; oct <= 9; ++oct) {   // C1 (32.7 Hz) .. C9 (8.37 kHz)
        const double hz = HzOfMidi(12.0 * (oct + 1));
        const double x = xOf(hz);
        const wxString t = wxString::Format("C%d", oct);
        const wxSize te = ui::TextExtent(small, t);
        if (x - te.x / 2.0 < lastX + FromDIP(4)) continue;
        gc->SetPen(wxPen(ui::C(ui::pal::text3, 120), 1));
        gc->StrokeLine(x, p.GetBottom() + 1, x, p.GetBottom() + FromDIP(4));
        gc->DrawText(t, x - te.x / 2.0, p.GetBottom() + FromDIP(2) + te.y);
        lastX = x + te.x / 2.0;
    }
    gc->SetPen(wxPen(ui::C(ui::pal::text, 24), 1));
    gc->StrokeLine(p.x, yOf(0.0), p.GetRight(), yOf(0.0));
    gc->SetFont(small, ui::C(ui::pal::text2));
    for (const auto& [pan, t] : {std::pair<double, const char*>{-0.95, "L"}, {0.0, "C"}, {0.95, "R"}}) {
        const wxSize te = ui::TextExtent(small, t);
        gc->DrawText(t, p.x - FromDIP(14) - te.x / 2.0, yOf(pan) - te.y / 2.0);
    }
}

void FocusMapView::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    if (auto m = m_owner->energyMap(); m && m->done && m_owner->mapSerial() != m_picSerial) {
        renderPicture(*m);
        m_picSerial = m_owner->mapSerial();
    }
    const wxRect p = plot();
    const wxSize cs = GetClientSize();
    const bool havePic = m_picImg.IsOk() && m_owner->energyMap();
    // Round 13 iteration 2: the still part (ground, picture, grid, labels) is drawn once per picture / size into a bitmap
    // and blitted; only what moves (the live line, the box, the pointer, the readouts) is drawn on every paint. A full
    // paint took 15-20 ms and runs ~30 times a second for the live line, holding up the wheel / key events that tune.
    if (!m_static.IsOk() || m_staticSize != cs || m_staticSerial != m_picSerial || m_staticPic != havePic) {
        m_static = wxBitmap(std::max(1, cs.x), std::max(1, cs.y));
        wxMemoryDC md(m_static);
        drawStill(md, p, havePic);
        md.SelectObject(wxNullBitmap);
        m_staticSize = cs;
        m_staticSerial = m_picSerial;
        m_staticPic = havePic;
    }
    dc.DrawBitmap(m_static, 0, 0);
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    const wxFont small = ui::Font(ui::Type::Caption);
    // the live spectrum at the playhead, a thin line in the lower part of the plot
    const LiveSpectrum& lv = m_owner->live();
    if (lv.valid && !lv.db.empty()) {
        wxGraphicsPath path = gc->CreatePath();
        bool first = true;
        const double h = p.height * 0.32;
        for (int x = p.x; x <= p.GetRight(); x += 2) {
            const double hz = hzOf(x);
            const int b = std::clamp(int(std::lround(hz * LiveSpectrum::kN / lv.sampleRate)), 1, LiveSpectrum::kBins - 1);
            const double db = lv.db[size_t(b)] + kTiltDbPerOct * std::log2(hz / 1000.0);
            const double y = p.GetBottom() - std::clamp((db + 90.0) / 80.0, 0.0, 1.0) * h;
            if (first) { path.MoveToPoint(x, y); first = false; } else path.AddLineToPoint(x, y);
        }
        gc->SetPen(wxPen(ui::C(ui::pal::text, 110), FromDIP(1)));
        gc->StrokePath(path);
    }
    // the box: the rest veiled, the box outlined with its handles
    const Box b = m_owner->box();
    if (!b.whole()) {
        const double x0 = xOf(b.lowHz), x1 = xOf(b.highHz), y0 = yOf(b.panLo), y1 = yOf(b.panHi);
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(wxColour(0, 0, 0, 150)));
        gc->DrawRectangle(p.x, p.y, x0 - p.x, p.height);
        gc->DrawRectangle(x1, p.y, p.GetRight() + 1 - x1, p.height);
        gc->DrawRectangle(x0, p.y, x1 - x0, y0 - p.y);
        gc->DrawRectangle(x0, y1, x1 - x0, p.GetBottom() + 1 - y1);
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->SetPen(wxPen(ui::C(ui::pal::accentHi), FromDIP(2)));
        gc->DrawRectangle(x0, y0, std::max(1.0, x1 - x0), std::max(1.0, y1 - y0));
        // the center grip
        const double cx = xOf(b.centerHz()), cy = yOf(b.panCenter());
        gc->SetPen(wxPen(ui::C(ui::pal::accentHi, 200), FromDIP(1)));
        gc->StrokeLine(cx, std::max(y0, cy - FromDIP(6)), cx, std::min(y1, cy + FromDIP(6)));
        gc->StrokeLine(std::max(x0, cx - FromDIP(6)), cy, std::min(x1, cx + FromDIP(6)), cy);
    }
    if (m_owner->spotListening()) {
        const double hz = m_owner->spotHz(), pan = m_owner->spotPan();
        const double x0 = xOf(hz * std::exp2(-kSpotSt / 12)), x1 = xOf(hz * std::exp2(kSpotSt / 12));
        const double y0 = yOf(pan - kSpotPan), y1 = yOf(pan + kSpotPan);
        gc->SetBrush(*wxTRANSPARENT_BRUSH);
        gc->SetPen(wxPen(ui::C(ui::pal::loop), FromDIP(2)));
        gc->DrawRectangle(x0, y0, std::max(2.0, x1 - x0), std::max(2.0, y1 - y0));
    }
    // the pointer's crosshair
    if (m_hoverX >= 0 && p.Contains(m_hoverX, m_hoverY)) {
        gc->SetPen(wxPen(ui::C(ui::pal::text, 90), 1, wxPENSTYLE_SHORT_DASH));
        gc->StrokeLine(m_hoverX, p.y, m_hoverX, p.GetBottom());
        gc->StrokeLine(p.x, m_hoverY, p.GetRight(), m_hoverY);
    }
    // the focus ring (keys go to the map)
    gc->SetBrush(*wxTRANSPARENT_BRUSH);
    gc->SetPen(wxPen(HasFocus() ? ui::C(ui::pal::accent, 160) : ui::C(ui::pal::lineStrong), 1));
    gc->DrawRectangle(p.x - 0.5, p.y - 0.5, p.width + 1, p.height + 1);

    // the readouts above the plot: the box, then the pointer (each in the longest form that fits)
    const wxFont f1 = ui::Font(ui::Type::BodyStrong), f2 = ui::Font(ui::Type::Small);
    const double avail = cs.x - p.x - FromDIP(10);
    auto fit = [&](const wxFont& f, const std::vector<wxString>& forms) {
        for (const wxString& t : forms)
            if (ui::TextExtent(f, t).x <= avail) return t;
        return forms.back();
    };
    std::vector<wxString> boxForms;
    const wxString stereo = (b.panLo <= -1.0 && b.panHi >= 1.0) ? wxString("the whole stereo width")
                                                                   : wxString::FromUTF8("stereo " + FormatPan(b.panCenter())) + ", " + PanWidthText(b.panWidth()) + " of the field";
    const wxString stereoS = (b.panLo <= -1.0 && b.panHi >= 1.0) ? wxString("full width")
                                                                    : wxString::FromUTF8(FormatPan(b.panCenter())) + " " + PanWidthText(b.panWidth());
    if (b.whole()) {
        boxForms = {"Whole sound: 20 Hz - 20 kHz, the whole stereo width", "Whole sound: 20 Hz - 20 kHz", "Whole sound"};
    } else {
        const double c = b.centerHz(), w = b.widthSt();
        const wxString cT = wxString::FromUTF8(FormatHz(c) + " (" + NoteWithCents(c) + ")");
        const wxString wT = StText(w) + " (" + wxString::FromUTF8(FormatHz(b.highHz - b.lowHz)) + ")";
        boxForms = {"Box center " + cT + Dot() + "width " + wT + Dot() + stereo,
                    "Center " + cT + Dot() + wT + Dot() + stereoS,
                    "Center " + wxString::FromUTF8(FormatHz(c)) + Dot() + StText(w) + Dot() + stereoS,
                    wxString::FromUTF8(FormatHz(c)) + Dot() + StText(w)};
    }
    m_boxText = fit(f1, boxForms);
    gc->SetFont(f1, ui::C(b.whole() ? ui::pal::text : ui::pal::accentHi));
    gc->DrawText(m_boxText, p.x, FromDIP(4));
    if (m_hoverX >= 0 && p.Contains(m_hoverX, m_hoverY)) {
        const wxString hz = wxString::FromUTF8(FormatHz(m_hoverHz)), note = wxString::FromUTF8(NoteWithCents(m_hoverHz)),
                       pan = wxString::FromUTF8(FormatPan(m_hoverPan));
        m_hoverText = fit(f2, {"Pointer " + hz + Dot() + note + Dot() + pan, hz + Dot() + note + Dot() + pan});
    } else if (m_owner->spotListening()) {
        m_hoverText = fit(f2, {"Hearing only the spot under the pointer (release the button to stop)", "Hearing the spot"});
    } else {
        m_hoverText = fit(f2, {"Point at the map for its frequency, note and stereo position", "Point for Hz, note, position"});
    }
    gc->SetFont(f2, ui::C(ui::pal::text2));
    gc->DrawText(m_hoverText, p.x, FromDIP(4) + ui::TextExtent(f1, "Ag").y + FromDIP(1));
    if (!havePic) {
        gc->SetFont(f2, ui::C(ui::pal::text2));
        const wxString t = "Measuring the sound...";
        const wxSize te = ui::TextExtent(f2, t);
        gc->DrawText(t, p.x + (p.width - te.x) / 2.0, p.y + (p.height - te.y) / 2.0);
    }
}

} // namespace rm::isolate
