#include "ui/Widgets.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/panel.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace rm::ui {

// ---------------------------------------------------------------------------
// Control

Control::Control(wxWindow* parent, wxWindowID id, const wxSize& size)
    : wxControl(parent, id, wxDefaultPosition, size, wxBORDER_NONE)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetFont(Font(Type::Body));
    SetForegroundColour(C(pal::text));
    Bind(wxEVT_PAINT, &Control::onPaint, this);
    Bind(wxEVT_ENTER_WINDOW, [this](wxMouseEvent& e) { m_hover = true; Refresh(); e.Skip(); });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent& e) { m_hover = false; m_pressed = false; Refresh(); e.Skip(); });
}

bool Control::Enable(bool enable)
{
    const bool changed = wxControl::Enable(enable);
    if (changed) Refresh();
    return changed;
}

wxColour Control::groundColor() const
{
    return GetParent() ? GetParent()->GetBackgroundColour() : C(pal::bg1);
}

void Control::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(groundColor()));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(CreateGc(dc));
    if (!gc) return;
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
    paint(gc.get(), wxRect(GetClientSize()));
}

namespace {
wxColour Dim(const wxColour& c, const wxColour& ground, bool enabled) { return enabled ? c : Mix(c, ground, 0.6); }
} // namespace

// ---------------------------------------------------------------------------
// Button

Button::Button(wxWindow* parent, wxWindowID id, const wxString& label, Icon icon, Kind kind)
    : Control(parent, id), m_label(label), m_icon(icon), m_kind(kind), m_accent(C(pal::accent))
{
    if (kind == Kind::Primary || kind == Kind::Chip) SetFont(Font(Type::BodyStrong));
    SetCursor(wxCursor(wxCURSOR_HAND));
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) {
        if (!IsEnabled()) return;
        m_pressed = true;
        if (!HasCapture()) CaptureMouse();
        Refresh();
    });
    Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) {
        if (!IsEnabled()) return;
        m_pressed = true;
        if (!HasCapture()) CaptureMouse();
        Refresh();
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent& e) {
        const bool was = m_pressed;
        m_pressed = false;
        if (HasCapture()) ReleaseMouse();
        Refresh();
        if (was && IsEnabled() && wxRect(GetClientSize()).Contains(e.GetPosition())) {
            wxCommandEvent ev(wxEVT_BUTTON, GetId());
            ev.SetEventObject(this);
            ev.SetInt(m_checked ? 1 : 0);
            ProcessWindowEvent(ev);
        }
    });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_pressed = false; Refresh(); });
    InvalidateBestSize();
}

void Button::SetLabel(const wxString& label)
{
    if (label == m_label) return;
    m_label = label;
    InvalidateBestSize();
    if (GetContainingSizer()) GetParent()->Layout();
    Refresh();
}

void Button::setIcon(Icon icon)
{
    if (icon == m_icon) return;
    m_icon = icon;
    Refresh();
}

void Button::setChecked(bool on)
{
    if (on == m_checked) return;
    m_checked = on;
    Refresh();
}

wxSize Button::DoGetBestClientSize() const
{
    const int h = m_height ? m_height : FromDIP(m_kind == Kind::Round ? 46 : m_kind == Kind::Chip ? 28 : 32);
    if (m_kind == Kind::Round) return wxSize(h, h);
    const int icon = m_icon == Icon::None ? 0 : (m_iconPx ? m_iconPx : FromDIP(16));
    if (m_label.empty()) return wxSize(std::max(h, m_minWidth), h);
    int w = TextExtent(GetFont(), m_label).x + (m_padX ? m_padX : FromDIP(m_kind == Kind::Chip ? 24 : 26));
    if (icon) w += icon + (icon <= FromDIP(10) ? FromDIP(4) : FromDIP(7) - FromDIP(3));   // a small icon (a chip's tick) sits closer
    if (m_dropdown) w += FromDIP(14);
    return wxSize(std::max(w, m_minWidth), h);
}

void Button::paint(wxGraphicsContext* gc, const wxRect& r)
{
    const wxColour ground = groundColor();
    const bool en = IsEnabled();
    wxColour fill, fg, border;
    const double radius = m_kind == Kind::Chip ? r.height / 2.0 : FromDIP(8);
    switch (m_kind) {
    case Kind::Primary:
        fill = m_hover ? C(pal::accentHi) : C(pal::accent);
        fg = C(pal::onAccent);
        break;
    case Kind::Secondary:
        fill = m_hover ? C(pal::bg4) : C(pal::bg3);
        fg = C(pal::text);
        break;
    case Kind::Ghost:
        fill = m_hover ? C(pal::bg3) : wxNullColour;
        fg = m_hover ? C(pal::text) : C(pal::text2);
        break;
    case Kind::Toggle:
        if (m_checked) {
            fill = Mix(ground, m_accent, m_hover ? 0.3 : 0.2);
            border = Mix(ground, m_accent, 0.75);
            fg = Mix(m_accent, *wxWHITE, 0.15);
        } else {
            fill = m_hover ? C(pal::bg4) : C(pal::bg3);
            fg = C(pal::text);
        }
        break;
    case Kind::Chip:
        if (m_checked) { fill = m_accent; fg = C(pal::onAccent); }
        else { fill = m_hover ? C(pal::bg4) : C(pal::bg3); fg = C(pal::text); }
        break;
    case Kind::Round:
        fill = m_hover ? *wxWHITE : C(pal::text);
        fg = C(pal::bg0);
        break;
    }
    if (m_pressed && fill.IsOk()) fill = Mix(fill, ground, 0.18);
    if (fill.IsOk()) fill = Dim(fill, ground, en);
    if (border.IsOk()) border = Dim(border, ground, en);
    fg = Dim(fg, fill.IsOk() ? fill : ground, en);

    if (m_kind == Kind::Round) {
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(fill));
        const double d = std::min(r.width, r.height);
        gc->DrawEllipse(r.x + (r.width - d) / 2, r.y + (r.height - d) / 2, d, d);
        const double is = m_iconPx ? m_iconPx : d * 0.44;
        // optical centering: play triangles sit slightly right
        const double dx = m_icon == Icon::Play ? d * 0.03 : 0;
        DrawIcon(gc, m_icon, r.x + (r.width - is) / 2 + dx, r.y + (r.height - is) / 2, is, fg);
        return;
    }
    if (fill.IsOk() || border.IsOk()) FillRoundRect(gc, r, radius, fill.IsOk() ? fill : ground, border);

    const int icon = m_icon == Icon::None ? 0 : (m_iconPx ? m_iconPx : FromDIP(16));
    gc->SetFont(GetFont(), fg);
    double tw = 0, th = 0;
    if (!m_label.empty()) gc->GetTextExtent(m_label, &tw, &th);
    const double chevron = m_dropdown ? FromDIP(14) : 0;
    const double gap = (icon && !m_label.empty()) ? (icon <= FromDIP(10) ? FromDIP(4) : FromDIP(7)) : 0;
    const double content = icon + gap + tw + chevron;
    double x = r.x + (r.width - content) / 2;
    if (icon) {
        DrawIcon(gc, m_icon, x, r.y + (r.height - icon) / 2.0, icon, fg);
        x += icon + gap;
    }
    if (!m_label.empty()) {
        gc->DrawText(m_label, x, r.y + (r.height - th) / 2);
        x += tw;
    }
    if (m_dropdown) {
        const double cs = FromDIP(12);
        DrawIcon(gc, Icon::ChevronDown, x + FromDIP(3), r.y + (r.height - cs) / 2.0, cs, Mix(fg, fill.IsOk() ? fill : ground, 0.3));
    }
}

// ---------------------------------------------------------------------------
// Switch

Switch::Switch(wxWindow* parent, wxWindowID id, const wxString& label) : Control(parent, id), m_label(label)
{
    SetCursor(wxCursor(wxCURSOR_HAND));
    auto click = [this](wxMouseEvent&) {
        if (!IsEnabled()) return;
        SetValue(!m_on);
        wxCommandEvent ev(wxEVT_CHECKBOX, GetId());
        ev.SetEventObject(this);
        ev.SetInt(m_on ? 1 : 0);
        ProcessWindowEvent(ev);
    };
    Bind(wxEVT_LEFT_DOWN, click);
    Bind(wxEVT_LEFT_DCLICK, click);
}

void Switch::SetValue(bool on)
{
    if (on == m_on) return;
    m_on = on;
    Refresh();
}

void Switch::SetLabel(const wxString& label)
{
    m_label = label;
    InvalidateBestSize();
    Refresh();
}

wxSize Switch::DoGetBestClientSize() const
{
    const int tw = m_label.empty() ? 0 : TextExtent(GetFont(), m_label).x + FromDIP(8);
    return wxSize(FromDIP(30) + tw + FromDIP(2), FromDIP(24));
}

void Switch::paint(wxGraphicsContext* gc, const wxRect& r)
{
    const wxColour ground = groundColor();
    const bool en = IsEnabled();
    const int tw = FromDIP(30), th = FromDIP(17);
    const wxRect track(r.x + 1, r.y + (r.height - th) / 2, tw, th);
    wxColour fill = m_on ? C(pal::accent) : (m_hover ? C(pal::bg4) : C(pal::bg3));
    fill = Dim(fill, ground, en);
    FillRoundRect(gc, track, th / 2.0, fill, m_on ? wxNullColour : C(pal::lineStrong));
    const double kd = th - FromDIP(6);
    const double kx = m_on ? track.GetRight() - FromDIP(3) - kd + 1 : track.x + FromDIP(3);
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(Dim(m_on ? C(pal::onAccent) : C(pal::text2), fill, en)));
    gc->DrawEllipse(kx, track.y + FromDIP(3), kd, kd);
    if (!m_label.empty()) {
        gc->SetFont(GetFont(), Dim(m_hover ? C(pal::text) : C(pal::text2), ground, en));
        double w = 0, h = 0;
        gc->GetTextExtent(m_label, &w, &h);
        gc->DrawText(m_label, track.GetRight() + FromDIP(8), r.y + (r.height - h) / 2);
    }
}

// ---------------------------------------------------------------------------
// Slider

Slider::Slider(wxWindow* parent, wxWindowID id, int value, int minValue, int maxValue, int width)
    : Control(parent, id), m_value(value), m_min(minValue), m_max(std::max(minValue + 1, maxValue)), m_width(width),
      m_default(value), m_accent(C(pal::accent))
{
    SetCursor(wxCursor(wxCURSOR_HAND));
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        if (!IsEnabled()) return;
        m_pressed = true;
        if (!HasCapture()) CaptureMouse();
        setFromUser(valueAt(e.GetX()));
    });
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        if (m_pressed && e.LeftIsDown()) setFromUser(valueAt(e.GetX()));
    });
    Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) {
        m_pressed = false;
        if (HasCapture()) ReleaseMouse();
        Refresh();
    });
    Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent&) { if (IsEnabled()) setFromUser(m_default); });
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_pressed = false; Refresh(); });
    Bind(wxEVT_MOUSEWHEEL, [this](wxMouseEvent& e) {
        if (!IsEnabled()) return;
        const int step = e.ShiftDown() ? 5 : 1;
        setFromUser(m_value + (e.GetWheelRotation() > 0 ? step : -step));
    });
}

wxSize Slider::DoGetBestClientSize() const { return wxSize(m_width, FromDIP(22)); }

wxRect Slider::track() const
{
    const wxSize sz = GetClientSize();
    const int pad = FromDIP(8);
    return wxRect(pad, sz.y / 2 - FromDIP(2), std::max(1, sz.x - 2 * pad), FromDIP(4));
}

int Slider::valueAt(int x) const
{
    const wxRect t = track();
    const double f = std::clamp(double(x - t.x) / t.width, 0.0, 1.0);
    return m_min + int(std::lround(f * (m_max - m_min)));
}

void Slider::SetValue(int v)
{
    v = std::clamp(v, m_min, m_max);
    if (v == m_value) return;
    m_value = v;
    Refresh();
}

void Slider::setFromUser(int v)
{
    v = std::clamp(v, m_min, m_max);
    if (v == m_value) return;
    m_value = v;
    Refresh();
    Update();
    wxCommandEvent ev(wxEVT_SLIDER, GetId());
    ev.SetEventObject(this);
    ev.SetInt(m_value);
    ProcessWindowEvent(ev);
}

void Slider::paint(wxGraphicsContext* gc, const wxRect&)
{
    const wxColour ground = groundColor();
    const bool en = IsEnabled();
    const wxRect t = track();
    auto xOf = [&](int v) { return t.x + double(v - m_min) / (m_max - m_min) * t.width; };
    FillRoundRect(gc, t, t.height / 2.0, Dim(C(pal::bg4), ground, en));
    const double x0 = m_bipolar ? xOf(m_default) : t.x;
    const double x1 = xOf(m_value);
    const wxColour acc = Dim(m_accent, ground, en);
    if (std::fabs(x1 - x0) >= 1) {
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(acc));
        gc->DrawRoundedRectangle(std::min(x0, x1), t.y, std::fabs(x1 - x0), t.height, t.height / 2.0);
    }
    if (m_default != m_min && m_default != m_max) {
        const double dx = xOf(m_default);
        gc->SetPen(wxPen(Dim(C(pal::text3), ground, en), FromDIP(1)));
        gc->StrokeLine(dx, t.y - FromDIP(5), dx, t.y - FromDIP(2));
        gc->StrokeLine(dx, t.GetBottom() + FromDIP(3), dx, t.GetBottom() + FromDIP(6));
    }
    const double kr = FromDIP(m_hover || m_pressed ? 7 : 6);
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(Dim(C(pal::text), ground, en)));
    gc->DrawEllipse(x1 - kr, t.y + t.height / 2.0 - kr, 2 * kr, 2 * kr);
}

// ---------------------------------------------------------------------------
// Segmented

Segmented::Segmented(wxWindow* parent, wxWindowID id, std::vector<Item> items)
    : Control(parent, id), m_items(std::move(items))
{
    SetFont(Font(Type::BodyStrong));
    SetCursor(wxCursor(wxCURSOR_HAND));
    Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
        const int h = hit(e.GetX());
        if (h != m_hoverItem) { m_hoverItem = h; Refresh(); }
    });
    Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent& e) { m_hoverItem = -1; Refresh(); e.Skip(); });
    Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
        const int h = hit(e.GetX());
        if (h < 0 || h == m_sel) return;
        SetSelection(h);
        wxCommandEvent ev(wxEVT_RADIOBUTTON, GetId());
        ev.SetEventObject(this);
        ev.SetInt(h);
        ProcessWindowEvent(ev);
    });
}

void Segmented::SetSelection(int i)
{
    if (i < -1 || i >= int(m_items.size()) || i == m_sel) return;   // -1: no segment selected
    m_sel = i;
    Refresh();
}

void Segmented::setBadge(int i, const wxString& badge, Rgb color)
{
    if (i < 0 || i >= int(m_items.size())) return;
    Item& it = m_items[size_t(i)];
    if (it.badge == badge && it.badgeColor.r == color.r && it.badgeColor.g == color.g && it.badgeColor.b == color.b)
        return;
    auto width = [&](const wxString& b) { return b.empty() ? 0 : TextExtent(Font(Type::Caption), b).x + FromDIP(18); };
    const int reserved = width(it.reserve);
    const bool resize = std::max(width(it.badge), reserved) != std::max(width(badge), reserved);
    it.badge = badge;
    it.badgeColor = color;
    if (resize) {
        m_widths.clear();
        InvalidateBestSize();
        SetMinSize(GetBestSize());
        if (GetParent()) GetParent()->Layout();
    }
    Refresh();
}

void Segmented::reserveBadge(int i, const wxString& widest)
{
    if (i < 0 || i >= int(m_items.size()) || m_items[size_t(i)].reserve == widest) return;
    m_items[size_t(i)].reserve = widest;
    m_widths.clear();
    InvalidateBestSize();
    SetMinSize(GetBestSize());
    if (GetParent()) GetParent()->Layout();
    Refresh();
}

wxSize Segmented::DoGetBestClientSize() const
{
    auto& widths = const_cast<std::vector<int>&>(m_widths);
    widths.clear();
    int w = FromDIP(4);
    for (const auto& it : m_items) {
        int iw = TextExtent(GetFont(), it.label).x + FromDIP(28) + (it.icon != Icon::None ? FromDIP(22) : 0);
        const int bw = it.badge.empty() ? 0 : TextExtent(Font(Type::Caption), it.badge).x + FromDIP(18);
        const int rw = it.reserve.empty() ? 0 : TextExtent(Font(Type::Caption), it.reserve).x + FromDIP(18);
        iw += std::max(bw, rw);
        widths.push_back(iw);
        w += iw;
    }
    return wxSize(w + FromDIP(4), FromDIP(36));
}

int Segmented::hit(int x) const
{
    int cx = FromDIP(4);
    for (size_t i = 0; i < m_widths.size(); ++i) {
        if (x >= cx && x < cx + m_widths[i]) return int(i);
        cx += m_widths[i];
    }
    return -1;
}

void Segmented::paint(wxGraphicsContext* gc, const wxRect& r)
{
    if (m_widths.size() != m_items.size()) DoGetBestClientSize();
    FillRoundRect(gc, r, FromDIP(10), C(pal::bg2), C(pal::line));
    int x = r.x + FromDIP(4);
    for (size_t i = 0; i < m_items.size(); ++i) {
        const wxRect seg(x, r.y + FromDIP(4), m_widths[i], r.height - FromDIP(8));
        const bool sel = int(i) == m_sel, hov = int(i) == m_hoverItem;
        if (sel) FillRoundRect(gc, seg, FromDIP(7), C(pal::bg4));
        else if (hov) FillRoundRect(gc, seg, FromDIP(7), C(pal::bg3));
        const wxColour fg = sel ? C(pal::text) : hov ? C(pal::text) : C(pal::text2);
        gc->SetFont(GetFont(), fg);
        double tw = 0, th = 0;
        gc->GetTextExtent(m_items[i].label, &tw, &th);
        const int is = FromDIP(16);
        const bool hasIcon = m_items[i].icon != Icon::None;
        double bw = 0, bh = 0;
        const wxString& badge = m_items[i].badge;
        if (!badge.empty()) {
            gc->SetFont(Font(Type::Caption), C(pal::onAccent));
            gc->GetTextExtent(badge, &bw, &bh);
            bw += FromDIP(12);
            gc->SetFont(GetFont(), fg);
        }
        const double content = tw + (hasIcon ? is + FromDIP(6) : 0) + (bw > 0 ? bw + FromDIP(6) : 0);
        double cx = seg.x + (seg.width - content) / 2;
        if (hasIcon) {
            DrawIcon(gc, m_items[i].icon, cx, seg.y + (seg.height - is) / 2.0, is, sel ? C(pal::accent) : fg);
            cx += is + FromDIP(6);
        }
        gc->DrawText(m_items[i].label, cx, seg.y + (seg.height - th) / 2);
        if (bw > 0) {
            const double ph = bh + FromDIP(4);
            const wxRect pill(int(cx + tw + FromDIP(6)), int(seg.y + (seg.height - ph) / 2), int(bw), int(ph));
            FillRoundRect(gc, pill, ph / 2, C(m_items[i].badgeColor));
            gc->SetFont(Font(Type::Caption), C(pal::onAccent));
            DrawTextCentered(gc, badge, pill);
            gc->SetFont(GetFont(), fg);
        }
        x += m_widths[i];
    }
}

// ---------------------------------------------------------------------------
// Popover

Popover::Popover(wxWindow* parent) : wxPopupTransientWindow(parent, wxBORDER_NONE)
{
    SetBackgroundColour(C(pal::lineStrong));
    m_panel = new wxPanel(this);
    m_panel->SetBackgroundColour(C(pal::bg2));
    m_panel->SetForegroundColour(C(pal::text));
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(m_panel, 1, wxEXPAND | wxALL, 1);
    SetSizer(s);
}

void Popover::popupBelow(wxWindow* anchor)
{
    m_panel->Layout();
    m_panel->Fit();
    GetSizer()->Fit(this);
    const wxPoint origin = anchor->ClientToScreen(wxPoint(0, 0));
    Position(origin - wxPoint(0, FromDIP(6)), anchor->GetSize() + wxSize(0, FromDIP(12)));
    Popup();
}

void Popover::OnDismiss()
{
    CallAfter([this] { Destroy(); });
}

// ---------------------------------------------------------------------------
// Caption

Caption::Caption(wxWindow* parent, const wxString& text, Rgb color, Type type)
    : Control(parent, wxID_ANY), m_text(text), m_color(color)
{
    SetFont(Font(type));
}

void Caption::SetLabel(const wxString& label)
{
    if (label == m_text) return;
    m_text = label;
    InvalidateBestSize();
    if (GetContainingSizer()) GetParent()->Layout();
    Refresh();
}

wxSize Caption::DoGetBestClientSize() const
{
    const wxSize e = TextExtent(GetFont(), m_text.empty() ? wxString("Ag") : m_text);
    return wxSize(m_text.empty() ? 0 : e.x + FromDIP(3), e.y + FromDIP(2));
}

void Caption::paint(wxGraphicsContext* gc, const wxRect& r)
{
    gc->SetFont(GetFont(), C(m_color));
    double w = 0, h = 0;
    gc->GetTextExtent(m_text, &w, &h);
    gc->DrawText(m_text, r.x, r.y + (r.height - h) / 2);
}

} // namespace rm::ui
