#include "ui/EdgeStrip.h"
#include "ui/Theme.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>

#include <memory>

namespace rm::ui {

EdgeStrip::EdgeStrip(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(C(pal::bg1));
    SetName("focusEdgeStrip");
    Bind(wxEVT_PAINT, &EdgeStrip::onPaint, this);
    for (auto ev : {wxEVT_LEFT_DOWN, wxEVT_LEFT_UP, wxEVT_MOTION, wxEVT_LEAVE_WINDOW, wxEVT_LEFT_DCLICK})
        Bind(ev, &EdgeStrip::onMouse, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_pressed = -1; Refresh(); });
}

wxSize EdgeStrip::DoGetBestClientSize() const { return wxSize(FromDIP(WidthDip()), FromDIP(200)); }

void EdgeStrip::setItems(std::vector<Item> items)
{
    m_slots.clear();
    for (auto& it : items) m_slots.push_back(Slot{std::move(it)});
    Refresh();
}

void EdgeStrip::setChecked(int id, bool on)
{
    for (auto& s : m_slots)
        if (s.item.id == id && s.checked != on) { s.checked = on; Refresh(); }
}

bool EdgeStrip::checked(int id) const
{
    for (const auto& s : m_slots) if (s.item.id == id) return s.checked;
    return false;
}

void EdgeStrip::setNote(int id, const wxString& note)
{
    for (auto& s : m_slots)
        if (s.item.id == id && s.note != note) { s.note = note; Refresh(); }
}

wxString EdgeStrip::note(int id) const
{
    for (const auto& s : m_slots) if (s.item.id == id) return s.note;
    return {};
}

// Items stack from the top: the exit button, a gap, then one tile per piece. Each tile holds the icon,
// the label and (song list) a note line.
void EdgeStrip::layoutItems() const
{
    const int w = GetClientSize().x;
    const int m = FromDIP(4);
    int y = FromDIP(8);
    for (const auto& s : m_slots) {
        const int h = FromDIP(s.item.exit ? 50 : 54);
        s.rect = wxRect(m, y, w - 2 * m, h);
        y += h + FromDIP(s.item.exit ? 14 : 6);
    }
}

wxRect EdgeStrip::itemRect(int id) const
{
    layoutItems();
    for (const auto& s : m_slots) if (s.item.id == id) return s.rect;
    return {};
}

int EdgeStrip::itemAt(const wxPoint& p) const
{
    layoutItems();
    for (size_t i = 0; i < m_slots.size(); ++i) if (m_slots[i].rect.Contains(p)) return int(i);
    return -1;
}

void EdgeStrip::click(int id)
{
    if (onClick) onClick(id);
}

void EdgeStrip::onMouse(wxMouseEvent& e)
{
    const int at = itemAt(e.GetPosition());
    if (e.GetEventType() == wxEVT_LEAVE_WINDOW) {
        if (m_hover != -1) { m_hover = -1; Refresh(); }
        return;
    }
    if (at != m_hover) {
        m_hover = at;
        SetToolTip(at >= 0 ? m_slots[size_t(at)].item.tip : wxString());
        Refresh();
    }
    if (e.LeftDown() || e.LeftDClick()) {
        m_pressed = at;
        if (at >= 0 && !HasCapture()) CaptureMouse();
        Refresh();
    } else if (e.LeftUp()) {
        if (HasCapture()) ReleaseMouse();
        const int was = m_pressed;
        m_pressed = -1;
        Refresh();
        if (was >= 0 && was == at) click(m_slots[size_t(was)].item.id);
    }
}

void EdgeStrip::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(C(pal::bg1)));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(CreateGc(dc));
    if (!gc) return;
    const wxSize sz = GetClientSize();
    gc->SetPen(wxPen(C(pal::line)));
    gc->StrokeLine(sz.x - 0.5, 0, sz.x - 0.5, sz.y);
    layoutItems();
    const wxFont labelFont = FontPt(8, wxFONTWEIGHT_SEMIBOLD);
    const wxFont noteFont = FontPt(7.5, wxFONTWEIGHT_NORMAL);
    for (size_t i = 0; i < m_slots.size(); ++i) {
        const Slot& s = m_slots[i];
        const wxRect r = s.rect;
        if (r.GetBottom() > sz.y) break;   // a very short window: the lower items are left out, never cut
        const bool hot = int(i) == m_hover, down = int(i) == m_pressed;
        wxColour fill, fg;
        if (s.item.exit) {
            fill = down ? C(pal::accentHi) : hot ? C(pal::accentHi) : C(pal::accent);
            fg = C(pal::onAccent);
        } else if (s.checked) {
            fill = Mix(C(pal::bg3), C(pal::accent), hot ? 0.34 : 0.24);
            fg = C(pal::accentHi);
        } else {
            fill = down ? C(pal::bg4) : hot ? C(pal::bg3) : wxColour();
            fg = hot ? C(pal::text) : C(pal::text2);
        }
        if (fill.IsOk()) FillRoundRect(gc.get(), r, FromDIP(7), fill);
        if (s.checked && !s.item.exit) {   // a lit bar at the window edge: this piece is shown
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(C(pal::accent)));
            gc->DrawRoundedRectangle(0, r.y + FromDIP(10), FromDIP(3), r.height - FromDIP(20), 1.5);
        }
        const int is = FromDIP(18);
        const int iconY = r.y + FromDIP(s.note.empty() ? 9 : 6);
        DrawIcon(gc.get(), s.item.icon, r.x + (r.width - is) / 2.0, iconY, is, fg);
        gc->SetFont(labelFont, fg);
        double tw = 0, th = 0;
        gc->GetTextExtent(s.item.label, &tw, &th);
        const double ly = iconY + is + FromDIP(3);
        gc->DrawText(s.item.label, r.x + (r.width - tw) / 2.0, ly);
        if (!s.note.empty()) {
            double nw = 0, nh = 0;
            gc->SetFont(noteFont, s.checked ? C(pal::accentHi) : C(pal::text3));
            gc->GetTextExtent(s.note, &nw, &nh);
            gc->DrawText(s.note, r.x + (r.width - nw) / 2.0, ly + th);
        }
    }
}

} // namespace rm::ui
