// Edit piece widgets: toolbar, History panel, Level control (status strip), icon glyphs.
#include "app/AppContext.h"
#include "edit/EditController.h"
#include "edit/Editor.h"
#include "loop/LoopControls.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "waveform/WaveformPanel.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>

namespace rm {

namespace pal = ui::pal;
using ui::C;

// ---------------------------------------------------------------- icons

void DrawEditIcon(wxGraphicsContext* gc, const wxString& name, double x, double y, double size, const wxColour& c)
{
    const double s = size / 24.0;
    auto P = [&](double px, double py) { return wxPoint2DDouble(x + px * s, y + py * s); };
    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(c, std::max(1.0, 1.8 * s)).Cap(wxCAP_ROUND).Join(wxJOIN_ROUND)));
    gc->SetBrush(*wxTRANSPARENT_BRUSH);
    auto line = [&](double x0, double y0, double x1, double y1) { gc->StrokeLine(P(x0, y0).m_x, P(x0, y0).m_y, P(x1, y1).m_x, P(x1, y1).m_y); };
    auto circle = [&](double cx, double cy, double r) { gc->DrawEllipse(P(cx - r, cy - r).m_x, P(cx - r, cy - r).m_y, 2 * r * s, 2 * r * s); };
    auto rrect = [&](double x0, double y0, double w, double h, double r) { gc->DrawRoundedRectangle(P(x0, y0).m_x, P(x0, y0).m_y, w * s, h * s, r * s); };
    auto poly = [&](std::initializer_list<std::pair<double, double>> pts, bool fill, bool close) {
        wxGraphicsPath path = gc->CreatePath();
        bool first = true;
        for (auto& p : pts) {
            if (first) path.MoveToPoint(P(p.first, p.second));
            else path.AddLineToPoint(P(p.first, p.second));
            first = false;
        }
        if (close) path.CloseSubpath();
        if (fill) { gc->SetBrush(wxBrush(wxColour(c.Red(), c.Green(), c.Blue(), 70))); gc->FillPath(path); gc->SetBrush(*wxTRANSPARENT_BRUSH); }
        gc->StrokePath(path);
    };
    if (name == "cut") {
        circle(6.5, 17.5, 3); circle(17.5, 17.5, 3);
        line(8.6, 15.3, 18, 3.5); line(15.4, 15.3, 6, 3.5);
    } else if (name == "copy") {
        rrect(8, 8, 12, 12, 2); poly({{16, 8}, {16, 5.5}, {14, 4}, {6, 4}, {4, 6}, {4, 14}, {5.5, 16}, {8, 16}}, false, false);
    } else if (name == "paste") {
        rrect(5, 5, 14, 16, 2); rrect(8.5, 3, 7, 4, 1.2); line(8.5, 12, 15.5, 12); line(8.5, 16, 13.5, 16);
    } else if (name == "delete") {
        line(4, 6.5, 20, 6.5); poly({{9, 6.5}, {9.5, 4}, {14.5, 4}, {15, 6.5}}, false, false);
        poly({{6, 6.5}, {7, 20}, {17, 20}, {18, 6.5}}, false, false); line(10, 10, 10, 16.5); line(14, 10, 14, 16.5);
    } else if (name == "crop") {
        poly({{6, 2.5}, {6, 18}, {21.5, 18}}, false, false); poly({{2.5, 6}, {18, 6}, {18, 21.5}}, false, false);
    } else if (name == "undo" || name == "redo") {
        const bool r = name == "redo";
        auto X = [&](double v) { return r ? 24 - v : v; };
        wxGraphicsPath path = gc->CreatePath();
        path.MoveToPoint(P(X(5), 10));
        path.AddCurveToPoint(P(X(9), 6), P(X(18), 5.5), P(X(19.5), 12));
        path.AddCurveToPoint(P(X(20.5), 17), P(X(16), 20), P(X(11), 19.5));
        gc->StrokePath(path);
        poly({{X(4.5), 4.5}, {X(4.5), 10.5}, {X(10.5), 10.5}}, false, false);
    } else if (name == "history") {
        circle(12.5, 12.5, 8); poly({{12.5, 8}, {12.5, 12.5}, {15.5, 14.5}}, false, false);
        poly({{2.5, 9}, {4.5, 12.5}, {7.5, 10}}, false, false);
    } else if (name == "amplify") {
        poly({{3, 12}, {5, 12}, {6.5, 7}, {8.5, 17}, {10.5, 9}, {12, 14}, {13, 12}}, false, false);
        line(18, 19, 18, 5); poly({{14.5, 8.5}, {18, 5}, {21.5, 8.5}}, false, false);
    } else if (name == "normalize") {
        line(3, 4, 21, 4);
        for (int i = 0; i < 5; ++i) { const double xx = 5 + i * 3.5, h = i == 2 ? 14 : 6 + i * 2 % 7; line(xx, 20, xx, 20 - h); }
    } else if (name == "fade-in") {
        poly({{3, 20}, {21, 4}, {21, 20}}, true, true);
    } else if (name == "fade-out") {
        poly({{3, 4}, {21, 20}, {3, 20}}, true, true);
    } else if (name == "silence") {
        line(3, 12, 21, 12); line(6, 8, 6, 16); line(18, 8, 18, 16);
    } else if (name == "save") {
        poly({{4, 4}, {16.5, 4}, {20, 7.5}, {20, 20}, {4, 20}}, false, true); rrect(8, 4, 7, 5, 0.5); rrect(7, 13, 10, 7, 0.5);
    } else if (name == "open") {
        poly({{3, 6}, {9, 6}, {11, 8}, {21, 8}, {21, 19}, {3, 19}}, false, true);
    } else if (name == "new") {
        poly({{6, 3}, {14, 3}, {19, 8}, {19, 21}, {6, 21}}, false, true); poly({{14, 3}, {14, 8}, {19, 8}}, false, false);
    } else if (name == "select-loop") {
        poly({{7, 4}, {4, 4}, {4, 20}, {7, 20}}, false, false); poly({{17, 4}, {20, 4}, {20, 20}, {17, 20}}, false, false);
        line(8, 12, 16, 12);
    } else if (name == "link") {
        rrect(2.5, 8.5, 10, 7, 3.5); rrect(11.5, 8.5, 10, 7, 3.5);
    } else if (name == "loop") {
        ui::DrawIcon(gc, ui::Icon::Loop, x, y, size, c);
    } else if (name == "paste-new") {
        rrect(5, 5, 14, 16, 2); rrect(8.5, 3, 7, 4, 1.2); line(12, 10, 12, 18); line(8, 14, 16, 14);
    } else if (name == "meter") {
        for (int i = 0; i < 4; ++i) line(6 + i * 4, 20, 6 + i * 4, 16 - i * 3);
    }
}

// ---------------------------------------------------------------- EditBar

EditBar::EditBar(wxWindow* parent, EditController* ctl, Editor* ed)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxFULL_REPAINT_ON_RESIZE), m_ctl(ctl), m_ed(ed)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(FromDIP(300), FromDIP(36)));
    auto add = [this](int id, const char* icon, const char* label, const char* tip, int group) {
        Item it;
        it.id = id; it.icon = icon; it.label = label; it.tip = tip; it.group = group;
        m_items.push_back(it);
    };
    add(Cut, "cut", "", "Cut (Ctrl+X): remove the selection to the clipboard", 0);
    add(Copy, "copy", "", "Copy (Ctrl+C)", 0);
    add(Paste, "paste", "", "Paste (Ctrl+V): at the playhead, replacing the selection if there is one", 0);
    add(Delete, "delete", "", "Delete (Del): remove the selection", 0);
    add(Crop, "crop", "", "Crop (Ctrl+T): keep only the selection", 0);
    add(Undo, "undo", "", "Undo (Ctrl+Z)", 1);
    add(Redo, "redo", "", "Redo (Ctrl+Y or Ctrl+Shift+Z)", 1);
    add(History, "history", "History", "History: every edit, click one to go back to it", 1);
    add(Amplify, "amplify", "Amplify", "Amplify: change the level in dB, with live preview", 2);
    add(Normalize, "normalize", "Normalize", "Normalize: bring the peak to a level (all channels or each channel)", 2);
    add(FadeIn, "fade-in", "", "Fade In over the selection (Edit menu: curve shapes)", 2);
    add(FadeOut, "fade-out", "", "Fade Out over the selection (Edit menu: curve shapes)", 2);
    add(LoopSel, "loop", "Loop it", "Loop the selection (Ctrl+L)", 3);
    add(SelLoop, "select-loop", "", "Select the loop (Ctrl+Shift+L)", 3);
    add(Link, "link", "Link", "Link: dragging on the waveform also sets the loop (the classic RiffRider behavior)", 3);
    add(Status, "", "", "", 4);
    add(Save, "save", "Save audio", "Save the edited audio file (Ctrl+S). File menu: Save As / Export for other formats", 4);
    m_toastTimer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { m_toast.clear(); Refresh(false); });
    Bind(wxEVT_PAINT, &EditBar::onPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { layoutItems(); Refresh(false); e.Skip(); });
    Bind(wxEVT_MOTION, &EditBar::onMouse, this);
    Bind(wxEVT_LEFT_DOWN, &EditBar::onMouse, this);
    Bind(wxEVT_LEFT_DCLICK, &EditBar::onMouse, this);
    Bind(wxEVT_LEFT_UP, &EditBar::onMouse, this);
    Bind(wxEVT_LEAVE_WINDOW, &EditBar::onMouse, this);
}

void EditBar::refresh()
{
    const bool has = m_ed->hasAudio(), sel = has && m_ed->hasSelection();
    for (Item& it : m_items) {
        switch (it.id) {
        case Cut: case Copy: case Delete: case Crop: case LoopSel: it.enabled = sel; break;
        case Paste: it.enabled = has && m_ed->hasClipboard(); break;
        case Undo: it.enabled = m_ed->canUndo(); it.tip = wxString::FromUTF8(m_ed->undoLabel()) + " (Ctrl+Z)"; break;
        case Redo: it.enabled = m_ed->canRedo(); it.tip = wxString::FromUTF8(m_ed->redoLabel()) + " (Ctrl+Y or Ctrl+Shift+Z)"; break;
        case History: it.enabled = has; it.checked = m_ctl->historyShown(); break;
        case SelLoop: it.enabled = has && m_ed->loops()->hasRegion(); break;
        case Link: it.enabled = has; it.checked = m_ed->linkedToLoop(); break;
        case Save: it.enabled = has && (m_ed->modified() || m_ed->path().empty()); break;
        default: it.enabled = has; break;
        }
    }
    layoutItems();
    Refresh(false);
}

void EditBar::toast(const wxString& msg, bool error)
{
    m_toast = msg;
    m_toastError = error;
    m_toastTimer.StartOnce(error ? 4500 : 2500);
    Refresh(false);
}

wxRect EditBar::itemRect(int id) const
{
    for (const Item& it : m_items) if (it.id == id) return it.r;
    return {};
}

void EditBar::layoutItems()
{
    const wxSize sz = GetClientSize();
    const int h = FromDIP(28), y = (sz.y - h) / 2, gap = FromDIP(2), sepW = FromDIP(13);
    const wxFont f = ui::Font(ui::Type::Small);
    // Labels (Amplify, Normalize, Loop it) whenever they fit with room left for the selection readout,
    // not at a fixed width: with stems loaded the tool row is shared with the wider guitar focus strip.
    for (const bool roomy : {true, false}) {
        auto width = [&](const Item& it) {
            if (it.id == Status) {
                if (!m_ed->modified()) return 0;
                return textW(f, wxString::FromUTF8("Edited \xC2\xB7 99 changes")) + FromDIP(24);
            }
            const bool label = !it.label.empty() && (roomy || it.id == Save || it.id == History || it.id == Link);
            return FromDIP(30) + (label ? textW(f, it.label) + FromDIP(4) : 0);
        };
        int x = FromDIP(6);
        int prevGroup = 0;
        size_t i = 0;
        for (; i < m_items.size() && m_items[i].group <= 2; ++i) {
            Item& it = m_items[i];
            if (it.group != prevGroup) { x += sepW; prevGroup = it.group; }
            it.r = wxRect(x, y, width(it), h);
            x += it.r.width + gap;
        }
        x += sepW;
        // right block (from the right edge): Save, Status
        int rx = sz.x - FromDIP(6);
        for (size_t k = m_items.size(); k-- > i;) {
            Item& it = m_items[k];
            if (it.group != 4) break;
            const int w = width(it);
            rx -= w;
            it.r = wxRect(rx, y, w, h);
            rx -= w ? gap + FromDIP(4) : 0;
        }
        // group 3 just left of the right block
        int gx = rx - FromDIP(8);
        for (size_t k = m_items.size(); k-- > i;) {
            Item& it = m_items[k];
            if (it.group != 3) continue;
            const int w = width(it) + (it.id == Link ? FromDIP(22) : 0);
            gx -= w;
            it.r = wxRect(gx, y, w, h);
            gx -= gap;
        }
        m_selRect = wxRect(x, y, std::max(0, gx - x - FromDIP(10)), h);
        if (m_selRect.width >= FromDIP(150)) break;
    }
}

int EditBar::textW(const wxFont& f, const wxString& s) const
{
    // Measuring text creates a graphics context: the bar re-lays out on every edit, so cache.
    const wxString key = s + wxString::Format("|%d", f.GetPixelSize().y);
    auto it = m_textW.find(key);
    if (it != m_textW.end()) return it->second;
    const int w = ui::TextExtent(f, s).x;
    m_textW[key] = w;
    return w;
}

int EditBar::hit(const wxPoint& p) const
{
    for (size_t i = 0; i < m_items.size(); ++i)
        if (m_items[i].r.width > 0 && m_items[i].r.Contains(p) && m_items[i].id != Status) return int(i);
    return -1;
}

void EditBar::onMouse(wxMouseEvent& e)
{
    const int h = hit(e.GetPosition());
    if (e.Leaving()) { m_hover = -1; m_press = -1; Refresh(false); return; }
    if (e.Moving() || e.Dragging()) {
        if (h != m_hover) {
            m_hover = h;
            SetToolTip(h >= 0 ? m_items[size_t(h)].tip : wxString());
            Refresh(false);
        }
        return;
    }
    if (e.LeftDown() || e.LeftDClick()) { m_press = h; Refresh(false); return; }
    if (e.LeftUp()) {
        const int p = m_press;
        m_press = -1;
        Refresh(false);
        if (p >= 0 && p == h && m_items[size_t(p)].enabled) m_ctl->run(m_items[size_t(p)].id);
    }
}

void EditBar::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(C(pal::bg0)));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    const wxSize sz = GetClientSize();
    ui::FillRoundRect(gc.get(), wxRect(0, 0, sz.x, sz.y), FromDIP(8), C(pal::bg1), C(pal::line));
    const wxFont small = ui::Font(ui::Type::Small);
    int lastGroup = 0;
    for (size_t i = 0; i < m_items.size(); ++i) {
        const Item& it = m_items[i];
        if (it.r.width <= 0) continue;
        if (it.group != lastGroup && it.group <= 3) {
            const int sx = it.r.x - FromDIP(8);
            gc->SetPen(wxPen(C(pal::line), 1));
            if (it.group <= 2) gc->StrokeLine(sx, it.r.y + FromDIP(5), sx, it.r.GetBottom() - FromDIP(5));
        }
        lastGroup = it.group;
        if (it.id == Status) {
            ui::FillRoundRect(gc.get(), it.r, it.r.height / 2.0, C(pal::loop, 34), C(pal::loop, 120));
            gc->SetBrush(wxBrush(C(pal::loop)));
            gc->SetPen(*wxTRANSPARENT_PEN);
            const double d = FromDIP(7);
            gc->DrawEllipse(it.r.x + FromDIP(10), it.r.y + (it.r.height - d) / 2, d, d);
            const int n = m_ed->historyIndex();
            gc->SetFont(small, C(pal::loop));
            const wxString t = n > 0 ? wxString::Format(wxString::FromUTF8("Edited \xC2\xB7 %d change%s"), n, n == 1 ? "" : "s")
                                     : wxString("Not saved");
            double tw, th;
            gc->GetTextExtent(t, &tw, &th);
            gc->DrawText(t, it.r.x + FromDIP(22), it.r.y + (it.r.height - th) / 2);
            continue;
        }
        const bool hov = int(i) == m_hover && it.enabled, prs = int(i) == m_press && it.enabled;
        const bool primary = it.id == Save && it.enabled;
        if (primary) ui::FillRoundRect(gc.get(), it.r, FromDIP(6), prs ? C(pal::accentHi) : hov ? C(pal::accentHi) : C(pal::accent));
        else if (it.checked) ui::FillRoundRect(gc.get(), it.r, FromDIP(6), C(pal::accent, 40), C(pal::accent, 140));
        else if (prs) ui::FillRoundRect(gc.get(), it.r, FromDIP(6), C(pal::bg4));
        else if (hov) ui::FillRoundRect(gc.get(), it.r, FromDIP(6), C(pal::bg3));
        const wxColour fg = primary ? C(pal::onAccent) : !it.enabled ? C(pal::text3, 150) : it.checked ? C(pal::accentHi)
                                                                     : hov ? C(pal::text) : C(pal::text2);
        int ix = it.r.x + FromDIP(6);
        if (it.id == Link) {
            // pill switch + label
            const wxRect sw(it.r.x + FromDIP(6), it.r.y + (it.r.height - FromDIP(14)) / 2, FromDIP(24), FromDIP(14));
            ui::FillRoundRect(gc.get(), sw, sw.height / 2.0, it.checked ? C(pal::accent) : C(pal::bg4));
            gc->SetBrush(wxBrush(it.checked ? C(pal::onAccent) : C(pal::text2)));
            gc->SetPen(*wxTRANSPARENT_PEN);
            const double kd = sw.height - FromDIP(4);
            gc->DrawEllipse(it.checked ? sw.GetRight() - kd - FromDIP(1) : sw.x + FromDIP(2), sw.y + FromDIP(2), kd, kd);
            ix = sw.GetRight() + FromDIP(6);
        } else {
            DrawEditIcon(gc.get(), it.icon, ix, it.r.y + (it.r.height - FromDIP(18)) / 2, FromDIP(18), fg);
            ix += FromDIP(22);
        }
        const bool showLabel = !it.label.empty() && it.r.width > FromDIP(34);
        if (showLabel) {
            gc->SetFont(small, fg);
            double tw, th;
            gc->GetTextExtent(it.label, &tw, &th);
            gc->DrawText(it.label, ix, it.r.y + (it.r.height - th) / 2);
        }
    }
    // selection readout / toast: the longest wording that fits whole (never cut mid-word)
    if (m_selRect.width > FromDIP(40)) {
        const double room = m_selRect.width;
        const double cy = m_selRect.y + m_selRect.height / 2.0;
        auto extent = [&](const wxFont& f, const wxString& s) {
            double w = 0, h = 0;
            gc->SetFont(f, *wxBLACK);
            if (!s.empty()) gc->GetTextExtent(s, &w, &h);
            return w;
        };
        if (!m_toast.empty()) {
            // Too long: trimmed at a word with an ellipsis (the full text is in the log).
            wxString t = m_toast;
            while (t.length() > 4 && extent(small, t) > room) {
                const int sp = t.Left(t.length() - 2).Find(' ', true);
                t = (sp > 0 ? t.Left(size_t(sp)) : t.Left(t.length() - 2)) + wxString::FromUTF8("\xE2\x80\xA6");
            }
            gc->SetFont(small, m_toastError ? C(pal::danger) : C(pal::accentHi));
            double tw, th;
            gc->GetTextExtent(t, &tw, &th);
            gc->DrawText(t, m_selRect.x, cy - th / 2);
        } else if (m_ed->hasAudio()) {
            const wxFont cap = ui::Font(ui::Type::Caption);
            struct Wording { wxString head, body; };
            std::vector<Wording> options;
            const bool sel = m_ed->hasSelection();
            if (sel) {
                // The exact range is in the waveform's Selection fields (one readout per range on screen);
                // here only what the tools act on.
                options = {{"SELECTION", "edits and effects apply to it"}, {"SELECTION", "effects apply to it"},
                           {"", "Effects apply to the selection"}, {"", "Selection"}};
            } else {
                options = {{"NO SELECTION", "effects apply to the whole song"}, {"NO SELECTION", "whole song"},
                           {"", "Effects apply to the whole song"}, {"", "Whole song"}};
            }
            const double gap = FromDIP(8);
            for (const Wording& o : options) {
                const double hw = extent(cap, o.head), bw = extent(small, o.body);
                if (hw + (o.head.empty() ? 0 : gap) + bw > room) continue;
                double x = m_selRect.x, tw, th;
                if (!o.head.empty()) {
                    gc->SetFont(cap, C(pal::text3));
                    gc->GetTextExtent(o.head, &tw, &th);
                    gc->DrawText(o.head, x, cy - th / 2);
                    x += tw + gap;
                }
                gc->SetFont(small, sel ? C(pal::text) : C(pal::text3));
                gc->GetTextExtent(o.body, &tw, &th);
                gc->DrawText(o.body, x, cy - th / 2);
                break;
            }
        }
    }
}
// ---------------------------------------------------------------- HistoryPanel

HistoryPanel::HistoryPanel(wxWindow* parent, Editor* ed)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), m_ed(ed)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &HistoryPanel::onPaint, this);
    Bind(wxEVT_MOTION, &HistoryPanel::onMouse, this);
    Bind(wxEVT_LEFT_DOWN, &HistoryPanel::onMouse, this);
    Bind(wxEVT_LEAVE_WINDOW, &HistoryPanel::onMouse, this);
    Bind(wxEVT_MOUSEWHEEL, &HistoryPanel::onMouse, this);
}

void HistoryPanel::refresh()
{
    // keep the current row visible
    const int rowH = FromDIP(28), top = FromDIP(40), bottom = GetClientSize().y - FromDIP(40);
    const int visible = std::max(1, (bottom - top) / rowH);
    const int cur = m_ed->historyIndex();
    if (cur < m_scroll) m_scroll = cur;
    if (cur >= m_scroll + visible) m_scroll = cur - visible + 1;
    m_scroll = std::clamp(m_scroll, 0, std::max(0, m_ed->historyCount() - visible));
    Refresh(false);
}

wxRect HistoryPanel::rowRect(int i) const
{
    const int rowH = FromDIP(28);
    return wxRect(FromDIP(8), FromDIP(40) + (i - m_scroll) * rowH, GetClientSize().x - FromDIP(16), rowH - FromDIP(2));
}

wxRect HistoryPanel::clearRect() const
{
    const wxSize sz = GetClientSize();
    return wxRect(sz.x - FromDIP(118), sz.y - FromDIP(34), FromDIP(108), FromDIP(26));
}

wxRect HistoryPanel::closeRect() const { return wxRect(GetClientSize().x - FromDIP(32), FromDIP(8), FromDIP(24), FromDIP(24)); }

void HistoryPanel::onMouse(wxMouseEvent& e)
{
    const wxPoint p = e.GetPosition();
    if (e.GetEventType() == wxEVT_MOUSEWHEEL) {
        m_scroll = std::clamp(m_scroll - (e.GetWheelRotation() > 0 ? 1 : -1) * 2, 0, std::max(0, m_ed->historyCount() - 3));
        Refresh(false);
        return;
    }
    if (e.Leaving()) { m_hover = -1; Refresh(false); return; }
    int h = -1;
    for (int i = m_scroll; i < m_ed->historyCount(); ++i) {
        const wxRect r = rowRect(i);
        if (r.y > GetClientSize().y - FromDIP(44)) break;
        if (r.Contains(p)) h = i;
    }
    if (clearRect().Contains(p)) h = -2;
    if (closeRect().Contains(p)) h = -3;
    if (e.LeftDown()) {
        if (h >= 0) m_ed->goTo(h);
        else if (h == -2) m_ed->clearHistory();
        else if (h == -3 && onClose) onClose();
        return;
    }
    if (h != m_hover) { m_hover = h; Refresh(false); }
}

void HistoryPanel::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const wxSize sz = GetClientSize();
    dc.SetBackground(wxBrush(C(pal::bg0)));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    ui::FillRoundRect(gc.get(), wxRect(0, 0, sz.x, sz.y), FromDIP(10), C(pal::bg2), C(pal::lineStrong));
    double tw, th;
    gc->SetFont(ui::Font(ui::Type::Caption), C(pal::text3));
    gc->GetTextExtent("HISTORY", &tw, &th);
    gc->DrawText("HISTORY", FromDIP(14), FromDIP(20) - th / 2);
    const wxRect cr = closeRect();
    if (m_hover == -3) ui::FillRoundRect(gc.get(), cr, FromDIP(5), C(pal::bg4));
    ui::DrawIcon(gc.get(), ui::Icon::Close, cr.x + FromDIP(5), cr.y + FromDIP(5), FromDIP(14), C(pal::text2));
    gc->SetPen(wxPen(C(pal::line), 1));
    gc->StrokeLine(FromDIP(8), FromDIP(36), sz.x - FromDIP(8), FromDIP(36));

    const int cur = m_ed->historyIndex();
    const wxFont body = ui::Font(ui::Type::Small);
    gc->Clip(0, FromDIP(37), sz.x, sz.y - FromDIP(37 + 42));
    for (int i = m_scroll; i < m_ed->historyCount(); ++i) {
        const wxRect r = rowRect(i);
        if (r.y > sz.y) break;
        const bool current = i == cur, undone = i > cur;
        if (current) ui::FillRoundRect(gc.get(), r, FromDIP(5), C(pal::accent, 46), C(pal::accent, 120));
        else if (i == m_hover) ui::FillRoundRect(gc.get(), r, FromDIP(5), C(pal::bg3));
        const wxColour fg = current ? C(pal::text) : undone ? C(pal::text3) : C(pal::text2);
        DrawEditIcon(gc.get(), EditKindIconName(m_ed->state(i).kind), r.x + FromDIP(8), r.y + (r.height - FromDIP(16)) / 2,
                     FromDIP(16), current ? C(pal::accentHi) : fg);
        gc->SetFont(body, fg);
        const wxString name = wxString::FromUTF8(m_ed->state(i).name);
        gc->GetTextExtent(name, &tw, &th);
        gc->DrawText(name, r.x + FromDIP(32), r.y + (r.height - th) / 2);
        // length after the step
        const wxString len = WaveformPanel::FormatClock(FramesToSeconds(m_ed->state(i).timeline.length()), 1);
        gc->SetFont(ui::Font(ui::Type::Caption), C(pal::text3));
        double lw, lh;
        gc->GetTextExtent(len, &lw, &lh);
        gc->DrawText(len, r.GetRight() - lw - FromDIP(8), r.y + (r.height - lh) / 2);
    }
    gc->ResetClip();
    gc->SetPen(wxPen(C(pal::line), 1));
    gc->StrokeLine(FromDIP(8), sz.y - FromDIP(42), sz.x - FromDIP(8), sz.y - FromDIP(42));
    const int undos = cur;
    gc->SetFont(body, C(pal::text2));
    const wxString n = wxString::Format("%d Undo%s", undos, undos == 1 ? "" : "s");
    gc->GetTextExtent(n, &tw, &th);
    gc->DrawText(n, FromDIP(14), sz.y - FromDIP(21) - th / 2);
    const wxRect cl = clearRect();
    const bool canClear = m_ed->historyCount() > 1;
    if (m_hover == -2 && canClear) ui::FillRoundRect(gc.get(), cl, FromDIP(5), C(pal::bg4));
    const wxColour cc = canClear ? C(pal::text2) : C(pal::text3, 140);
    DrawEditIcon(gc.get(), "delete", cl.x + FromDIP(6), cl.y + (cl.height - FromDIP(15)) / 2, FromDIP(15), cc);
    gc->SetFont(body, cc);
    gc->GetTextExtent("Clear history", &tw, &th);
    gc->DrawText("Clear history", cl.x + FromDIP(26), cl.y + (cl.height - th) / 2);
}

// ---------------------------------------------------------------- LevelControl

namespace {
constexpr double kLevelMin = -48.0, kLevelMax = 24.0;   // knob / display range (typed: +-40 dB as Amplify)
const wxColour kLvText(214, 220, 232), kLvDim(128, 136, 152), kLvField(86, 176, 255), kLvWarn(240, 176, 64);

bool ParseDb(wxString t, double& v)
{
    t.Replace("dB", "");
    t.Replace("db", "");
    t.Replace(wxString::FromUTF8("\xE2\x88\x92"), "-");   // typographic minus
    t.Trim().Trim(false);
    return !t.empty() && t.ToCDouble(&v) && std::isfinite(v);
}
} // namespace

LevelControl::LevelControl(wxWindow* waveform, Editor* ed)
    : wxWindow(waveform, wxID_ANY, wxDefaultPosition, wxSize(waveform->FromDIP(118), waveform->FromDIP(57)), wxBORDER_NONE), m_ed(ed)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    Bind(wxEVT_PAINT, &LevelControl::onPaint, this);
    Bind(wxEVT_LEFT_DOWN, &LevelControl::onMouse, this);
    Bind(wxEVT_LEFT_UP, &LevelControl::onMouse, this);
    Bind(wxEVT_LEFT_DCLICK, &LevelControl::onMouse, this);
    Bind(wxEVT_MOTION, &LevelControl::onMouse, this);
    Bind(wxEVT_ENTER_WINDOW, &LevelControl::onMouse, this);
    Bind(wxEVT_LEAVE_WINDOW, &LevelControl::onMouse, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) {
        if (m_drag) { m_drag = false; m_ed->endPreview(false); }
    });
    ed->addPreviewListener([this] { onPreview(); });
    updateTip();
}

void LevelControl::place()
{
    auto* wave = static_cast<WaveformPanel*>(GetParent());
    const wxRect r = wave->statusSlotRect();
    if (r.IsEmpty() || !m_ed->hasAudio()) { Hide(); return; }
    if (GetRect() != r) SetSize(r);
    if (!IsShown()) Show();
    updateTip();
    Refresh(false);
}

wxRect LevelControl::knobRect() const { return wxRect(FromDIP(2), FromDIP(21), FromDIP(28), FromDIP(28)); }
wxRect LevelControl::valueRect() const { return wxRect(FromDIP(36), FromDIP(22), GetClientSize().x - FromDIP(38), FromDIP(18)); }

LevelControl::ValueFit LevelControl::fitValue(wxDC& dc) const
{
    const wxRect vr = valueRect();
    const int room = vr.width - FromDIP(12);   // 6 DIP padding left and right inside the border
    const wxString full = valueText();
    wxString bare = full;
    bare.Replace(" dB", "");
    struct Cand {
        const wxString* t;
        double pt;
        bool bold;
    };
    const Cand cands[] = {{&full, 8, true}, {&full, 7.5, true}, {&full, 7, true}, {&full, 6.5, true}, {&full, 6.5, false}, {&bare, 7, true}, {&bare, 6, false}};
    ValueFit fit;
    for (const Cand& c : cands) {
        wxFont f = GetFont();
        f.SetFractionalPointSize(c.pt);
        f.SetWeight(c.bold ? wxFONTWEIGHT_BOLD : wxFONTWEIGHT_NORMAL);
        dc.SetFont(f);
        const wxSize e = dc.GetTextExtent(*c.t);
        fit = {*c.t, f, e.x, e.y};
        if (e.x <= room && e.y <= vr.height) break;
    }
    return fit;
}

void LevelControl::setValue(double db, bool preview)
{
    db = std::clamp(db, kLevelMin, kLevelMax);
    if (preview) {
        m_ed->setPreviewGain(db, db);   // onPreview() picks the value up from the editor
    } else {
        m_db = m_dbR = db;
        Refresh(false);
    }
    Update();
}

// Mirrors whatever is previewed: this control's drag or typing, or the Amplify dialog.
void LevelControl::onPreview()
{
    double l = 0, r = 0;
    m_ed->previewDb(l, r);
    m_db = l;
    m_dbR = r;
    if (m_ed->previewing() && m_ed->hasAudio()) {
        int64_t a = 0, b = 0;
        m_ed->previewRange(a, b);
        const AudioDataPtr au = m_ed->audio();
        if (au.get() != m_peakAudio || a != m_peakA || b != m_peakB) {
            m_peakL = m_peakR = 0;
            if (b > a) edit::MeasurePeak(au->samples.data() + a * kChannels, b - a, m_peakL, m_peakR);
            m_peakAudio = au.get();
            m_peakA = a;
            m_peakB = b;
        }
    }
    updateTip();
    Refresh(false);
}

bool LevelControl::clipping() const
{
    if (!m_ed->previewing()) return false;
    return m_peakL * edit::DbToGain(m_db) > 1.0 || m_peakR * edit::DbToGain(m_dbR) > 1.0;
}

wxString LevelControl::valueText() const
{
    auto one = [](double v) { return std::fabs(v) < 0.05 ? wxString("+0.0") : wxString::Format("%+.1f", v); };
    if (std::fabs(m_db - m_dbR) >= 0.05) return one(m_db) + "/" + one(m_dbR) + " dB";
    return one(m_db) + " dB";
}

wxString LevelControl::scopeText() const
{
    bool sel = m_ed->hasSelection();
    if (m_ed->previewing()) {
        int64_t a = 0, b = 0;
        m_ed->previewRange(a, b);
        sel = !(a == 0 && b == m_ed->length());
    }
    return sel ? "selection" : "whole song";
}

void LevelControl::updateTip()
{
    const wxString what = m_ed->hasSelection() ? "the selection" : "the whole song";
    wxString tip = "Level of " + what + ". Drag the knob up or right to make it louder (Shift = fine): you hear and see it live, "
                   "release to apply (Ctrl+Z undoes it). Click the value to type dB, Enter applies.";
    if (std::fabs(m_db - m_dbR) >= 0.05)
        tip = "Left and right differ (Amplify dialog, Link off): left / right dB; on the knob the outer arc and long needle are "
              "left, the inner arc and short needle right.\n" + tip;
    if (clipping()) tip = "Peaks go over 0 dBFS: kept in memory and in 32-bit float WAV; 16/24-bit WAV, FLAC and MP3 clip them.\n" + tip;
    if (GetToolTipText() != tip) SetToolTip(tip);
}

void LevelControl::onMouse(wxMouseEvent& e)
{
    if (e.Entering()) { m_hover = true; Refresh(false); return; }
    if (e.Leaving()) { m_hover = false; Refresh(false); return; }
    const wxPoint p = e.GetPosition();
    if ((e.LeftDown() || e.LeftDClick()) && valueRect().Contains(p) && !m_drag) { beginType(); return; }
    if (e.LeftDown()) {
        if (!m_ed->hasAudio() || m_ed->previewing()) return;   // the Amplify dialog owns a preview in progress
        m_drag = true;
        m_x0 = e.GetX();
        m_y0 = e.GetY();
        m_ed->beginPreview();
        CaptureMouse();
        return;
    }
    if (e.Dragging() && m_drag) {
        const double step = e.ShiftDown() ? 0.02 : 0.1;
        double db = ((e.GetX() - m_x0) - (e.GetY() - m_y0)) * step / GetContentScaleFactor();
        db = std::round(db * 10) / 10;
        setValue(db, true);
        return;
    }
    if (e.LeftUp() && m_drag) {
        m_drag = false;
        if (HasCapture()) ReleaseMouse();
        const double db = m_db;
        const int before = m_ed->historyIndex();
        m_ed->endPreview(true);   // applies Amplify (no-op at 0 dB)
        if (m_ed->historyIndex() != before && onApplied) onApplied(wxString::Format("Level %+.1f dB applied (Ctrl+Z undoes it)", db));
    }
    if (e.Moving()) {
        SetCursor(valueRect().Contains(p) ? wxCursor(wxCURSOR_IBEAM) : wxCursor(wxCURSOR_SIZENS));
    }
}

void LevelControl::beginType()
{
    if (!m_ed->hasAudio() || (m_ed->previewing() && !m_typing)) return;
    if (!m_edit) {
        m_edit = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER | wxBORDER_SIMPLE);
        m_edit->SetBackgroundColour(wxColour(10, 12, 16));
        m_edit->SetForegroundColour(wxColour(230, 240, 255));
        wxFont fnt = GetFont();
        fnt.SetPointSize(8);
        m_edit->SetFont(fnt);
        m_edit->SetToolTip("Level change in dB (for example -6 or +3.5). Enter applies, Esc cancels");
        m_edit->Bind(wxEVT_TEXT, [this](wxCommandEvent&) {
            double v = 0;
            if (m_typing && ParseDb(m_edit->GetValue(), v)) m_ed->setPreviewGain(std::clamp(v, -40.0, 40.0), std::clamp(v, -40.0, 40.0));
        });
        m_edit->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { commitTyped(); });
        m_edit->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE) { cancelTyped(); return; }
            e.Skip();
        });
        m_edit->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { e.Skip(); CallAfter([this] { if (m_typing) cancelTyped(); }); });
    }
    m_typing = true;
    m_ed->beginPreview();
    const wxRect r = valueRect();
    m_edit->SetSize(r.x, r.y - FromDIP(1), r.width, r.height + FromDIP(2));
    m_edit->ChangeValue(wxString::Format("%+.1f", m_db));
    m_edit->Show();
    m_edit->SetFocus();
    m_edit->SelectAll();
}

void LevelControl::commitTyped()
{
    if (!m_typing) return;
    double v = 0;
    const bool ok = ParseDb(m_edit->GetValue(), v);
    m_typing = false;
    m_edit->Hide();
    if (!ok) { m_ed->endPreview(false); wxBell(); return; }
    v = std::clamp(v, -40.0, 40.0);
    m_ed->setPreviewGain(v, v);
    const int before = m_ed->historyIndex();
    m_ed->endPreview(true);
    if (m_ed->historyIndex() != before && onApplied) onApplied(wxString::Format("Level %+.1f dB applied (Ctrl+Z undoes it)", v));
}

void LevelControl::cancelTyped()
{
    if (!m_typing) return;
    m_typing = false;
    if (m_edit) m_edit->Hide();
    m_ed->endPreview(false);
}

namespace {
const char* const kClipText = "over 0 dBFS";
}

bool LevelControl::labelsFit(wxString* why) const
{
    wxClientDC dc(const_cast<LevelControl*>(this));
    wxFont f = GetFont();
    f.SetPointSize(8);
    wxFont fh = f;
    fh.SetPointSize(7);
    const wxSize sz = GetClientSize();
    dc.SetFont(f);
    const wxSize label = dc.GetTextExtent("Level");
    dc.SetFont(fh);
    const wxString scope = scopeText();
    const int scopeW = dc.GetTextExtent(scope).x;
    const wxSize warn = dc.GetTextExtent(kClipText);
    const ValueFit v = fitValue(dc);
    const wxRect vr = valueRect();
    const int room = vr.width - FromDIP(12);
    const bool topOk = FromDIP(2) + label.x + FromDIP(8) + scopeW <= sz.x - FromDIP(2) && FromDIP(3) + label.y <= vr.y;
    const bool valOk = v.width <= room && v.height <= vr.height && vr.GetRight() < sz.x && vr.GetBottom() < sz.y;
    const bool knobOk = knobRect().GetBottom() < sz.y && knobRect().GetRight() < vr.x;
    const bool clip = clipping();
    const int warnBottom = vr.GetBottom() + FromDIP(1) + warn.y;
    const bool warnOk = !clip || (vr.x + warn.x <= sz.x - FromDIP(2) && warnBottom <= sz.y);
    if (why)
        *why = wxString::Format("control %dx%d: \"Level\" %d + \"%s\" %d px in %d; value \"%s\" (%.1f pt%s) %d px in %d; knob bottom %d; "
                                "clip warning %s",
                                sz.x, sz.y, label.x, scope, scopeW, sz.x - FromDIP(4), v.text, v.font.GetFractionalPointSize(),
                                v.font.GetWeight() == wxFONTWEIGHT_BOLD ? " bold" : "", v.width, room, knobRect().GetBottom(),
                                clip ? wxString::Format("\"%s\" %d px in %d, bottom %d of %d", kClipText, warn.x, sz.x - FromDIP(2) - vr.x,
                                                        warnBottom, sz.y)
                                     : wxString("off"));
    return topOk && valOk && knobOk && warnOk;
}

void LevelControl::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const wxSize sz = GetClientSize();
    dc.SetBackground(wxBrush(WaveformPanel::StatusBackground()));
    dc.Clear();
    wxFont f = GetFont();
    f.SetPointSize(8);
    wxFont fh = f;
    fh.SetPointSize(7);
    const bool clip = clipping();
    const bool active = std::fabs(m_db) >= 0.05 || std::fabs(m_dbR) >= 0.05;
    const bool unlinked = std::fabs(m_db - m_dbR) >= 0.05;
    // top row (the strip's header row): "Level" and what it acts on (kept while the clip warning shows)
    dc.SetFont(f);
    dc.SetTextForeground(kLvText);
    dc.DrawText("Level", FromDIP(2), FromDIP(3));
    dc.SetFont(fh);
    const wxString scope = scopeText();
    const wxSize ss = dc.GetTextExtent(scope);
    dc.SetTextForeground(kLvDim);
    dc.DrawText(scope, sz.x - FromDIP(2) - ss.x, FromDIP(4));

    const wxRect vr = valueRect();
    const bool typing = m_edit && m_edit->IsShown();
    {
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        // knob: left gain = outer arc + long needle; when the dialog previews a different right gain,
        // the right gain gets the inner arc + short needle
        const wxRect k = knobRect();
        const double cx = k.x + k.width / 2.0, cy = k.y + k.height / 2.0, rad = k.width / 2.0 - 0.5;
        gc->SetPen(wxPen(m_drag || m_hover ? wxColour(64, 170, 220) : wxColour(66, 74, 90), FromDIP(1)));
        gc->SetBrush(wxBrush(m_drag ? wxColour(26, 70, 96) : wxColour(36, 40, 50)));
        gc->DrawEllipse(cx - rad, cy - rad, 2 * rad, 2 * rad);
        const double a0 = -3.14159265358979323846 / 2;   // up = 0 dB
        auto angOf = [&](double db) { return a0 + std::clamp(db / 24.0, -1.0, 1.0) * 2.4; };
        auto arc = [&](double db, double r, double w) {
            if (std::fabs(db) < 0.05) return;
            const double ang = angOf(db);
            wxGraphicsPath p = gc->CreatePath();
            p.AddArc(cx, cy, r, std::min(a0, ang), std::max(a0, ang), true);
            gc->SetPen(wxPen(clip ? kLvWarn : db > 0 ? wxColour(64, 200, 255) : wxColour(150, 160, 180), FromDIP(w)));
            gc->StrokePath(p);
        };
        arc(m_db, rad - FromDIP(2.5), unlinked ? 2.5 : 3);
        if (unlinked) arc(m_dbR, rad - FromDIP(6), 2);
        if (unlinked) {
            const double ar = angOf(m_dbR);
            gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(wxColour(150, 205, 255), FromDIP(1.5)).Cap(wxCAP_ROUND)));
            gc->StrokeLine(cx, cy, cx + std::cos(ar) * (rad - FromDIP(8.5)), cy + std::sin(ar) * (rad - FromDIP(8.5)));
        }
        const double al = angOf(m_db);
        gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(kLvText, FromDIP(2)).Cap(wxCAP_ROUND)));
        gc->StrokeLine(cx, cy, cx + std::cos(al) * (rad - FromDIP(5)), cy + std::sin(al) * (rad - FromDIP(5)));
        // value field (click to type)
        if (!typing) {
            const wxColour border = clip ? kLvWarn : m_hover ? wxColour(70, 110, 150) : wxColour(50, 58, 72);
            gc->SetPen(wxPen(border));
            gc->SetBrush(wxBrush(m_hover ? wxColour(20, 30, 42) : wxColour(16, 19, 25)));
            gc->DrawRoundedRectangle(vr.x + 0.5, vr.y + 0.5, vr.width - 1, vr.height - 1, FromDIP(3));
        }
    }   // the graphics context flushes here; the texts below go straight onto the DC
    if (!typing) {
        // drawn with the same DC measurements labelsFit() checks, clipped to the field's inside
        const ValueFit v = fitValue(dc);
        dc.SetFont(v.font);
        dc.SetTextForeground(clip ? kLvWarn : active ? kLvText : kLvField);
        const int pad = (vr.width - v.width) / 2 >= FromDIP(6) ? FromDIP(6) : std::max(0, (vr.width - v.width) / 2);
        wxDCClipper clipper(dc, wxRect(vr.x + 1, vr.y + 1, vr.width - 2, vr.height - 2));
        dc.DrawText(v.text, vr.x + pad, vr.y + (vr.height - v.height) / 2);
    }
    if (clip) {
        // the warning has its own line under the value field, so the scope above never goes away
        dc.SetFont(fh);
        dc.SetTextForeground(kLvWarn);
        dc.DrawText(kClipText, vr.x, vr.GetBottom() + FromDIP(1));
    }
}

} // namespace rm
