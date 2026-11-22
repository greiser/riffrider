#include "loop/LoopLane.h"
#include "app/AppContext.h"
#include "loop/LoopControls.h"
#include "waveform/WaveformPanel.h"

#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/graphics.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace rm {
namespace {
const wxColour kBg(15, 17, 22);       // = waveform ground, so lane + waveform read as one surface
const wxColour kRuler(24, 27, 34);
const wxColour kTick(92, 99, 114);
const wxColour kText(170, 176, 190);
const wxColour kLoop(255, 184, 48);
const wxColour kLoopOff(150, 150, 150);
const wxColour kPlayhead(255, 82, 82);
constexpr int64_t kMinLoop = kEngineSampleRate / 20;
const char* const kDetectLabel = "Detect sections";
const char* const kEmptyHint = "or loop a part and press M to save it as a section";
} // namespace

wxString FormatClock(int64_t frames, bool fine)
{
    double s = std::max(0.0, FramesToSeconds(frames));
    const int m = int(s / 60);
    s -= m * 60;
    return fine ? wxString::Format("%d:%05.2f", m, s) : wxString::Format("%d:%02d", m, int(s));
}

wxColour SectionColor(const std::string& name)
{
    static const wxColour pal[] = {
        {66, 133, 244}, {0, 172, 193}, {156, 102, 230}, {245, 124, 0}, {67, 160, 71},
        {236, 64, 122}, {124, 179, 66}, {255, 179, 0}, {92, 107, 192}, {141, 110, 99},
    };
    size_t idx;
    if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') idx = size_t(name[0] - 'A');
    else {
        std::string base = name;
        while (!base.empty() && (base.back() == '\'' || base.back() == ' ' || std::isdigit(static_cast<unsigned char>(base.back()))))
            base.pop_back();
        uint32_t h = 2166136261u;
        for (unsigned char c : base) { h ^= uint32_t(std::tolower(c)); h *= 16777619u; }
        idx = h;
    }
    return pal[idx % std::size(pal)];
}

LoopLane::LoopLane(wxWindow* parent, LoopControls* loop)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE), m_loop(loop)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(-1, FromDIP(42)));
    SetToolTip("Drag: select a loop. Drag the orange handles to resize it, its grip (the middle) to move it (snaps to bars/beats; hold Alt for free). "
               "Click a section to loop it, double-click to rename, right-click for more.");
    Bind(wxEVT_PAINT, &LoopLane::onPaint, this);
    Bind(wxEVT_LEFT_DOWN, &LoopLane::onDown, this);
    Bind(wxEVT_MOTION, &LoopLane::onMove, this);
    Bind(wxEVT_LEFT_UP, &LoopLane::onUp, this);
    Bind(wxEVT_LEFT_DCLICK, &LoopLane::onDClick, this);
    Bind(wxEVT_RIGHT_DOWN, &LoopLane::onRight, this);
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { if (m_hoverSection != -1) { m_hoverSection = -1; Refresh(false); } });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_drag = Drag::None; m_guide = -1; Refresh(false); });
    loop->addListener([this] { Refresh(false); });
}

void LoopLane::tick()
{
    const auto* w = m_loop->waveform();
    const int64_t vs = w->viewStart(), ve = w->viewEnd(), ph = m_loop->playhead();
    int64_t pa = -1, pb = -1;
    if (!w->loopPreview(pa, pb)) pa = pb = -1;
    if (pa != m_lastPreviewA || pb != m_lastPreviewB) { m_lastPreviewA = pa; m_lastPreviewB = pb; Refresh(false); }
    if (vs != m_lastVs || ve != m_lastVe || std::abs(frameToX(ph) - frameToX(m_lastPh)) >= 1) {
        m_lastVs = vs; m_lastVe = ve; m_lastPh = ph;
        Refresh(false);
    }
}

int64_t LoopLane::xToFrame(int x) const { return m_loop->waveform()->xToFrame(x); }
int LoopLane::frameToX(int64_t f) const { return m_loop->waveform()->frameToX(f); }
int LoopLane::chipHeight() const { return FromDIP(18); }

wxRect LoopLane::detectRect() const
{
    if (!m_loop->sections().empty() || !m_loop->analysisReady() || m_loop->length() <= 0) return {};
    int tw = 0, th = 0;
    const wxFont f = GetFont().Scaled(0.85f).Bold();
    GetTextExtent(kDetectLabel, &tw, &th, nullptr, nullptr, &f);
    return wxRect(FromDIP(4), FromDIP(1), tw + FromDIP(16), chipHeight() - FromDIP(1));
}

int LoopLane::sectionAtX(int x, int y) const
{
    if (y > chipHeight()) return -1;
    return chipAtX(x);
}

namespace {
// Paint order of the section chips: longest first, so nested sections are drawn on top.
std::vector<size_t> ChipOrder(const std::vector<Section>& secs)
{
    std::vector<size_t> order(secs.size());
    for (size_t k = 0; k < order.size(); ++k) order[k] = k;
    std::stable_sort(order.begin(), order.end(), [&](size_t p, size_t q) { return secs[p].b - secs[p].a > secs[q].b - secs[q].a; });
    return order;
}
} // namespace

int LoopLane::chipAtX(int x) const
{
    const auto& secs = m_loop->sections();
    int top = -1;   // the last chip painted over x
    for (size_t i : ChipOrder(secs))
        if (x >= frameToX(secs[i].a) && x < frameToX(secs[i].b)) top = int(i);
    return top;
}

LoopLane::Drag LoopLane::hitTest(int x, int y) const
{
    if (!m_loop->hasRegion() || !m_loop->enabled()) return Drag::NewLoop;   // a loop that is off is not drawn
    const int xa = frameToX(m_loop->loopA()), xb = frameToX(m_loop->loopB());
    // The same tolerances as on the waveform (LoopControls::loopHitX): edges from 8 px outside, the middle
    // of the bracket on the bar ruler moves the whole loop.
    switch (m_loop->loopHitX(x, xa, xb, y > chipHeight())) {
    case WaveformPanel::LoopHitEnd: return Drag::EdgeB;
    case WaveformPanel::LoopHitStart: return Drag::EdgeA;
    case WaveformPanel::LoopHitMove: return Drag::Move;
    default: return Drag::NewLoop;
    }
}

void LoopLane::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC pdc(this);
    const wxSize sz = GetClientSize();
    pdc.SetBackground(wxBrush(kBg));
    pdc.Clear();
    if (m_loop->length() <= 0) return;
    wxGCDC dc(pdc);
    const int chipH = chipHeight();
    const int rulerY = chipH + FromDIP(2);
    const int rulerH = sz.y - rulerY;
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(kRuler));
    dc.DrawRectangle(0, rulerY, sz.x, rulerH);

    // --- section chips ---
    const auto& secs = m_loop->sections();
    const int active = m_loop->activeSection();
    wxFont small = GetFont().Scaled(0.85f);
    wxFont smallBold = small.Bold();
    // Longest first, so sections nested inside others are drawn on top.
    for (size_t i : ChipOrder(secs)) {
        int x0 = frameToX(secs[i].a), x1 = frameToX(secs[i].b);
        if (x1 < 0 || x0 > sz.x) continue;
        x0 = std::max(x0, -4);
        x1 = std::min(x1, sz.x + 4);
        wxColour c = SectionColor(secs[i].name);
        const bool hi = int(i) == active || int(i) == m_hoverSection;
        if (!hi) c = wxColour(c.Red() * 6 / 10 + 12, c.Green() * 6 / 10 + 12, c.Blue() * 6 / 10 + 14);
        dc.SetBrush(wxBrush(c));
        dc.SetPen(int(i) == active ? wxPen(wxColour(255, 255, 255), FromDIP(1)) : *wxTRANSPARENT_PEN);
        dc.DrawRoundedRectangle(x0 + 1, FromDIP(1), std::max(2, x1 - x0 - 2), chipH - FromDIP(1), FromDIP(4));
        dc.SetFont(int(i) == active ? smallBold : small);
        dc.SetTextForeground(wxColour(255, 255, 255));
        // Unique label + bar count, always both: "B2 · 8 bars", "B2 · 8", "B2·8", the same in a
        // smaller font, then a shortened label that still keeps the count ("Ver…·8"), then "8".
        const wxString name = wxString::FromUTF8(m_loop->sectionLabel(int(i)));
        const wxString nbars = wxString::FromUTF8(m_loop->barsText(secs[i].a, secs[i].b));
        const int left = std::max(x0, 0);
        const int avail = std::min(x1, sz.x) - left - FromDIP(8);
        if (avail > FromDIP(6)) {
            const wxString dot = wxString::FromUTF8(" \xC2\xB7 "), tight = wxString::FromUTF8("\xC2\xB7");
            const wxString num = nbars.BeforeFirst(' ');
            wxString shown;
            std::vector<wxString> forms;
            if (nbars.empty()) forms = {name};
            else forms = {name + dot + nbars, name + dot + num, name + tight + num};
            wxFont tiny = (int(i) == active ? smallBold : small).Scaled(0.85f);
            for (int pass = 0; pass < 2 && shown.empty(); ++pass) {
                if (pass == 1) dc.SetFont(tiny);
                for (const wxString& o : forms)
                    if (dc.GetTextExtent(o).x <= avail) { shown = o; break; }
            }
            if (shown.empty()) {
                // still too narrow: shorten the label, never the count
                const wxString tail = nbars.empty() ? wxString() : tight + num;
                const wxString ell = wxString::FromUTF8("\xE2\x80\xA6");
                wxString head = name;
                while (!head.empty() && dc.GetTextExtent(head + ell + tail).x > avail) head.RemoveLast();
                shown = head.empty() ? (nbars.empty() ? name.Left(1) : num) : head + ell + tail;
            }
            const int ty = (chipH - dc.GetTextExtent("Ag").y) / 2 + FromDIP(1);
            dc.SetClippingRegion(wxRect(left, 0, std::max(1, std::min(x1, sz.x) - left - FromDIP(2)), chipH));
            dc.DrawText(shown, left + FromDIP(4), ty);
            dc.DestroyClippingRegion();
        }
    }

    // --- bar ruler ---
    const auto& bars = m_loop->bars();
    const auto& beats = m_loop->beats();
    const double fpp = m_loop->framesPerPixel();
    const double beatPx = m_loop->beatFrames() / fpp;
    dc.SetFont(small);
    dc.SetTextForeground(kText);
    if (beatPx >= FromDIP(6)) {
        dc.SetPen(wxPen(wxColour(125, 132, 148)));
        for (int64_t b : beats) {
            const int x = frameToX(b);
            if (x < 0 || x > sz.x) continue;
            dc.DrawLine(x, sz.y - FromDIP(7), x, sz.y - FromDIP(3));
        }
    }
    if (!bars.empty()) {
        const double barPx = beatPx * 4;
        int every = 1;
        while (barPx * every < FromDIP(30)) every *= 2;
        dc.SetPen(wxPen(kTick));
        for (size_t i = 0; i < bars.size(); ++i) {
            const int x = frameToX(bars[i]);
            if (x < -40 || x > sz.x) continue;
            if (i % size_t(every) != 0) {
                if (barPx >= FromDIP(3)) dc.DrawLine(x, sz.y - FromDIP(7), x, sz.y);
                continue;
            }
            dc.DrawLine(x, rulerY, x, sz.y);
            const wxString num = wxString::Format("%zu", i + 1);
            // Never put a bar number under a loop handle (the flag at A or B would cut it off).
            if (m_loop->hasRegion() && m_loop->enabled()) {
                const int lx0 = x + FromDIP(2), lx1 = x + FromDIP(4) + dc.GetTextExtent(num).x;
                const int xa = frameToX(m_loop->loopA()), xb = frameToX(m_loop->loopB()), hw = FromDIP(9);
                if ((lx1 > xa - FromDIP(2) && lx0 < xa + hw) || (lx1 > xb - hw && lx0 < xb + FromDIP(2))) continue;
            }
            dc.DrawText(num, x + FromDIP(3), rulerY + FromDIP(2));
        }
    } else {
        dc.DrawText(m_loop->analysisReady() ? "no beat grid" : "detecting tempo...", FromDIP(6), rulerY + FromDIP(3));
    }

    // --- loop bracket + handles (only while the loop is on: a loop that is off is not drawn; a waveform drag
    // that will become the loop is drawn here as the loop already, like on the waveform) ---
    int64_t pa = 0, pb = 0;
    const bool preview = m_loop->waveform()->loopPreview(pa, pb);
    if (preview || (m_loop->hasRegion() && m_loop->enabled())) {
        const bool on = true;
        const wxColour lc = on ? kLoop : kLoopOff;
        const int xa = frameToX(preview ? pa : m_loop->loopA()), xb = frameToX(preview ? pb : m_loop->loopB());
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(wxColour(lc.Red(), lc.Green(), lc.Blue(), on ? 70 : 45)));
        dc.DrawRectangle(xa, rulerY, std::max(1, xb - xa), rulerH);
        dc.SetBrush(wxBrush(lc));
        dc.DrawRectangle(xa, sz.y - FromDIP(4), std::max(1, xb - xa), FromDIP(4));
        const int hw = FromDIP(7);
        auto handle = [&](int x, bool left) {
            wxPoint tri[3];
            if (left) { tri[0] = {x, rulerY}; tri[1] = {x + hw, rulerY}; tri[2] = {x, rulerY + hw + FromDIP(3)}; }
            else { tri[0] = {x, rulerY}; tri[1] = {x - hw, rulerY}; tri[2] = {x, rulerY + hw + FromDIP(3)}; }
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(lc));
            dc.DrawPolygon(3, tri);
            dc.SetPen(wxPen(lc, FromDIP(2)));
            dc.DrawLine(x, rulerY, x, sz.y);
        };
        handle(xa, true);
        handle(xb, false);
        // Round 9 loop-feel i2: the move grip, as on the time ruler (a pill at least kLoopMoveMinDip wide for a
        // narrow loop; grip lines in the middle of every loop).
        if (!preview) {
            int g0 = xa, g1 = xb;
            m_loop->waveform()->loopMoveGripX(xa, xb, g0, g1);
            const int gh = std::max(FromDIP(6), rulerH - FromDIP(6)), gy = rulerY + (rulerH - gh) / 2;
            if (g1 - g0 > xb - xa) {
                dc.SetPen(wxPen(lc, 1));
                dc.SetBrush(wxBrush(wxColour(70, 52, 20, 200)));
                dc.DrawRoundedRectangle(g0, gy, g1 - g0, gh, FromDIP(4));
            }
            if (g1 - g0 >= FromDIP(14)) {
                dc.SetPen(wxPen(g1 - g0 > xb - xa ? wxColour(255, 214, 140) : lc, 1));
                const int cx = (g0 + g1) / 2;
                for (int i = -1; i <= 1; ++i) dc.DrawLine(cx + i * FromDIP(3), gy + FromDIP(3), cx + i * FromDIP(3), gy + gh - FromDIP(3));
            }
        }
        // A / B letters
        dc.SetFont(smallBold);
        dc.SetTextForeground(wxColour(20, 20, 20));
    }

    // No sections yet: a "Detect sections" chip and how to make your own (nothing is detected unasked).
    if (const wxRect dr = detectRect(); !dr.IsEmpty()) {
        const wxColour acc(0, 172, 193);
        dc.SetBrush(wxBrush(m_hoverDetect ? acc : wxColour(acc.Red() * 4 / 10 + 14, acc.Green() * 4 / 10 + 16, acc.Blue() * 4 / 10 + 20)));
        dc.SetPen(m_hoverDetect ? wxPen(wxColour(255, 255, 255), FromDIP(1)) : *wxTRANSPARENT_PEN);
        dc.DrawRoundedRectangle(dr, FromDIP(4));
        dc.SetFont(smallBold);
        dc.SetTextForeground(wxColour(255, 255, 255));
        const wxSize ts = dc.GetTextExtent(kDetectLabel);
        dc.DrawText(kDetectLabel, dr.x + (dr.width - ts.x) / 2, dr.y + (dr.height - ts.y) / 2);
        dc.SetFont(small);
        dc.SetTextForeground(kText);
        const wxSize hs = dc.GetTextExtent(kEmptyHint);
        if (dr.GetRight() + FromDIP(10) + hs.x < sz.x) dc.DrawText(kEmptyHint, dr.GetRight() + FromDIP(10), dr.y + (dr.height - hs.y) / 2);
    }

    if (m_guide >= 0) {
        const int gx = frameToX(m_guide);
        dc.SetPen(wxPen(wxColour(255, 255, 255, 200), 1, wxPENSTYLE_SHORT_DASH));
        dc.DrawLine(gx, 0, gx, sz.y);
    }
    const int px = frameToX(m_loop->playhead());
    if (px >= 0 && px <= sz.x) {
        dc.SetPen(wxPen(kPlayhead, FromDIP(2)));
        dc.DrawLine(px, rulerY, px, sz.y);
    }
}

void LoopLane::onDown(wxMouseEvent& e)
{
    if (m_loop->length() <= 0) return;
    m_downX = e.GetX();
    m_downY = e.GetY();
    m_downFrame = xToFrame(e.GetX());
    m_origA = m_loop->loopA();
    m_origB = m_loop->loopB();
    m_armedA = m_armedB = false;
    // The Detect chip acts on release (over the chip), like a button.
    m_downOnDetect = detectRect().Contains(e.GetPosition());
    if (m_downOnDetect) {
        m_drag = Drag::None;
        if (!HasCapture()) CaptureMouse();
        return;
    }
    m_pendingKind = hitTest(e.GetX(), e.GetY());
    m_drag = Drag::Pending;
    if (!HasCapture()) CaptureMouse();
}

void LoopLane::onMove(wxMouseEvent& e)
{
    if (m_drag == Drag::None) {
        const bool onDetect = detectRect().Contains(e.GetPosition());
        if (onDetect != m_hoverDetect) {
            m_hoverDetect = onDetect;
            SetToolTip(onDetect ? wxString("Find the song's sections automatically (intro, verse, chorus, solo...). "
                                           "Sections you make yourself always stay.")
                                : wxString("Drag: select a loop. Drag the orange handles to resize it, its grip (the middle) to move it (snaps to bars/beats; hold Alt for free). "
                                           "Click a section to loop it, double-click to rename, right-click for more."));
            Refresh(false);
        }
        if (HasCapture()) return;   // pressed on the chip: wait for the release
        const Drag h = hitTest(e.GetX(), e.GetY());
        SetCursor(onDetect ? wxCursor(wxCURSOR_HAND)
                  : h == Drag::EdgeA || h == Drag::EdgeB ? wxCursor(wxCURSOR_SIZEWE)
                  : h == Drag::Move ? wxCursor(wxCURSOR_SIZING) : wxNullCursor);
        const int s = sectionAtX(e.GetX(), e.GetY());
        if (s != m_hoverSection) { m_hoverSection = s; Refresh(false); }
        return;
    }
    if (m_drag == Drag::Pending) {
        if (std::abs(e.GetX() - m_downX) < FromDIP(3)) return;
        m_drag = m_pendingKind;
    }
    const int64_t len = m_loop->length();
    const int64_t f = std::clamp<int64_t>(xToFrame(e.GetX()), 0, len);
    const bool on = m_loop->enabled() || m_drag == Drag::NewLoop;
    switch (m_drag) {
    case Drag::EdgeA: {
        const int64_t a = std::min(m_loop->snapDrag(std::clamp<int64_t>(f + (m_origA - m_downFrame), 0, len), m_origA, m_armedA, m_origB), m_origB - kMinLoop);
        m_guide = a;
        m_loop->setRegion(a, m_origB, on);
        break;
    }
    case Drag::EdgeB: {
        const int64_t b = std::max(m_loop->snapDrag(std::clamp<int64_t>(f + (m_origB - m_downFrame), 0, len), m_origB, m_armedB, m_origA), m_origA + kMinLoop);
        m_guide = b;
        m_loop->setRegion(m_origA, b, on);
        break;
    }
    case Drag::Move: {
        const int64_t w = m_origB - m_origA;
        int64_t a = std::clamp<int64_t>(m_origA + (f - m_downFrame), 0, len - w);
        // snap whichever edge lands nearer a snap target (as on the waveform's ruler)
        const int64_t sa = m_loop->snapDrag(a, m_origA, m_armedA), sb = m_loop->snapDrag(a + w, m_origB, m_armedB);
        const int64_t da = sa - a, db = sb - (a + w);
        if (da != 0 && (db == 0 || std::llabs(da) <= std::llabs(db))) a = sa;
        else if (db != 0) a = sb - w;
        a = std::clamp<int64_t>(a, 0, len - w);
        m_guide = a;
        m_loop->setRegion(a, a + w, on);
        break;
    }
    case Drag::NewLoop: {
        const int64_t a0 = m_loop->snap(std::clamp<int64_t>(m_downFrame, 0, len)), b0 = m_loop->snap(f);
        m_guide = b0;
        if (std::abs(b0 - a0) >= kMinLoop) m_loop->setRegion(std::min(a0, b0), std::max(a0, b0), true);
        break;
    }
    default: break;
    }
}

void LoopLane::onUp(wxMouseEvent& e)
{
    if (HasCapture()) ReleaseMouse();
    if (m_downOnDetect) {
        const bool detect = detectRect().Contains(e.GetPosition());
        m_downOnDetect = m_hoverDetect = false;
        if (detect) m_loop->detectSections();
        Refresh(false);
        return;
    }
    const Drag d = m_drag;
    m_drag = Drag::None;
    m_guide = -1;
    if (d == Drag::Pending) {
        // A click: loop the section chip, or seek on the ruler.
        const int s = sectionAtX(e.GetX(), e.GetY());
        if (s >= 0) m_loop->loopSection(s);
        else AppContext::Get().engine().seek(std::clamp<int64_t>(xToFrame(e.GetX()), 0, m_loop->length()));
    } else if (d == Drag::NewLoop && m_loop->hasRegion()) {
        const int64_t ph = m_loop->playhead();
        if (ph < m_loop->loopA() || ph > m_loop->loopB()) AppContext::Get().engine().seek(m_loop->loopA());
        m_loop->controller()->resetPasses();
    }
    m_loop->commit();
    Refresh(false);
}

void LoopLane::onDClick(wxMouseEvent& e)
{
    const int s = sectionAtX(e.GetX(), e.GetY());
    if (s >= 0 && m_loop->onRenameRequest) { m_loop->onRenameRequest(s); return; }
    // a quick second press on the loop's edges or grip grabs them (as a first press does)
    if (s < 0 && e.GetY() > chipHeight()) {
        const Drag h = hitTest(e.GetX(), e.GetY());
        if (h == Drag::EdgeA || h == Drag::EdgeB || h == Drag::Move) onDown(e);
    }
}

void LoopLane::onRight(wxMouseEvent& e)
{
    const int s = sectionAtX(e.GetX(), e.GetY());
    if (s >= 0) m_loop->showSectionMenu(this, s);
    else m_loop->showMenu(this, e.GetPosition());   // the ruler / loop: every loop action, Clear loop and the sections ones
}

} // namespace rm
