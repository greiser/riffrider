#include "app/FileOps.h"
#include "library/LibraryPanel.h"
#include "library/SongLibrary.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <wx/config.h>
#include <wx/dcbuffer.h>
#include <wx/filename.h>
#include <wx/graphics.h>
#include <wx/menu.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace rm {
namespace {

constexpr int kMinWidthDip = 190, kMaxWidthDip = 440, kRailDip = 48, kGripDip = 5;

wxString Duration(double s)
{
    if (s < 0) return "--:--";
    const int t = int(s + 0.5);
    return wxString::Format("%d:%02d", t / 60, t % 60);
}

// `s` shortened with an ellipsis to fit `maxW` pixels in `font`; counts shortenings in `n`.
wxString FitText(const wxFont& font, const wxString& s, int maxW, int* n)
{
    if (maxW <= 0) return wxString();
    if (ui::TextExtent(font, s).x <= maxW) return s;
    const wxString ell = wxString::FromUTF8("\xE2\x80\xA6");
    size_t lo = 0, hi = s.length();
    while (lo < hi) {
        const size_t mid = (lo + hi + 1) / 2;
        if (ui::TextExtent(font, s.Left(mid) + ell).x <= maxW) lo = mid; else hi = mid - 1;
    }
    if (n) ++*n;
    return s.Left(lo).Trim() + ell;
}

} // namespace

LibraryPanel::LibraryPanel(wxWindow* parent, SongLibrary* lib)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS, "songlist"), m_lib(lib)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(ui::C(ui::pal::bg1));
    if (auto* c = wxConfigBase::Get()) {
        bool open = true;
        c->Read("/layout/songList", &open, true);
        m_collapsed = !open;
        m_widthDip = std::clamp(int(c->ReadLong("/layout/songListWidth", 260)), kMinWidthDip, kMaxWidthDip);
    } else {
        m_widthDip = 260;
    }
    Bind(wxEVT_PAINT, &LibraryPanel::onPaint, this);
    Bind(wxEVT_LEFT_DOWN, &LibraryPanel::onMouse, this);
    Bind(wxEVT_LEFT_UP, &LibraryPanel::onMouse, this);
    Bind(wxEVT_LEFT_DCLICK, &LibraryPanel::onMouse, this);
    Bind(wxEVT_RIGHT_DOWN, &LibraryPanel::onMouse, this);
    Bind(wxEVT_MOTION, &LibraryPanel::onMouse, this);
    Bind(wxEVT_LEAVE_WINDOW, &LibraryPanel::onMouse, this);
    Bind(wxEVT_MOUSEWHEEL, &LibraryPanel::onMouse, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_resizing = false; });
    Bind(wxEVT_KEY_DOWN, &LibraryPanel::onKey, this);
    Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
        if (m_cursor < 0) m_cursor = std::max(0, m_lib->current());
        Refresh(false);
        e.Skip();
    });
    Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
    // Round 13: the current song stays in view when the list's size changes (the window being laid out at startup: the
    // scroll for the current row was computed for the list's size before; a later notice used to jump it into view).
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        clampScroll();
        if (m_followCurrent && m_lib->current() >= 0) ensureVisible(m_lib->current());
        Refresh(false);
        e.Skip();
    });
    m_lib->addListener([this] {
        const int n = int(m_lib->songs().size());
        if (m_cursor >= n) m_cursor = n - 1;
        // A different song became the current one (opened, switched to, added and opened): the
        // keyboard cursor goes with it, also while the list has the focus (after a click on + or
        // a row), so the outline never stays on the song you left.
        const int cur = m_lib->current();
        if (cur >= 0 && (cur != m_lastCurrent || !HasFocus())) m_cursor = cur;
        m_lastCurrent = cur;
        if (m_lib->current() >= 0) { ensureVisible(m_lib->current()); m_followCurrent = true; }
        Refresh(false);
    });
}

wxSize LibraryPanel::DoGetBestSize() const
{
    return wxSize(FromDIP(collapsed() ? kRailDip : m_widthDip), FromDIP(200));
}

void LibraryPanel::setAutoRail(bool on)
{
    if (on == m_autoRail) return;
    m_autoRail = on;
    m_scroll = 0;
    if (m_followCurrent) ensureVisible(m_lib->current());
    InvalidateBestSize();
    SetMinSize(wxSize(FromDIP(collapsed() ? kRailDip : m_widthDip), FromDIP(200)));
    if (onLayoutWanted) onLayoutWanted();
    Refresh(false);
}

void LibraryPanel::setCollapsed(bool c, bool persist)
{
    if (c == m_collapsed && !(m_autoRail && !c)) return;
    m_collapsed = c;
    if (!c) m_autoRail = false;
    m_scroll = 0;
    if (m_followCurrent) ensureVisible(m_lib->current());
    if (persist && !m_holdLayout) if (auto* cfg = wxConfigBase::Get()) { cfg->Write("/layout/songList", !c); cfg->Flush(); }
    InvalidateBestSize();
    SetMinSize(wxSize(FromDIP(collapsed() ? kRailDip : m_widthDip), FromDIP(200)));
    if (onLayoutWanted) onLayoutWanted();
    if (onCollapsedChanged) onCollapsedChanged(c);
    Refresh(false);
}

void LibraryPanel::setExpandedWidthDip(int w, bool persist)
{
    w = std::clamp(w, kMinWidthDip, kMaxWidthDip);
    if (w == m_widthDip) return;
    m_widthDip = w;
    if (persist && !m_holdLayout) if (auto* cfg = wxConfigBase::Get()) { cfg->Write("/layout/songListWidth", long(w)); cfg->Flush(); }
    InvalidateBestSize();
    SetMinSize(wxSize(FromDIP(collapsed() ? kRailDip : m_widthDip), FromDIP(200)));
    if (onLayoutWanted) onLayoutWanted();
    Refresh(false);
}

int LibraryPanel::headerHeight() const { return FromDIP(48); }
int LibraryPanel::rowHeight() const { return FromDIP(collapsed() ? 42 : 54); }
int LibraryPanel::footerHeight() const { return collapsed() ? 0 : FromDIP(30); }

wxRect LibraryPanel::rowRect(int i) const
{
    const int y = headerHeight() + i * rowHeight() - m_scroll;
    if (collapsed()) return wxRect(FromDIP(6), y, FromDIP(kRailDip - 12), rowHeight() - FromDIP(6));
    return wxRect(0, y, GetClientSize().x - FromDIP(1), rowHeight());
}

wxRect LibraryPanel::markerRectOf(int i) const
{
    const wxRect r = rowRect(i);
    if (collapsed()) return r;
    const int textX = FromDIP(36), right = r.GetRight() - FromDIP(12);
    return wxRect(textX, r.y + FromDIP(27), std::max(0, right - textX), FromDIP(22));
}

int LibraryPanel::rowAt(const wxPoint& p) const
{
    if (p.y < headerHeight() || p.y >= GetClientSize().y - footerHeight()) return -1;
    const int i = (p.y - headerHeight() + m_scroll) / rowHeight();
    if (i < 0 || i >= int(m_lib->songs().size())) return -1;
    return rowRect(i).Contains(p) ? i : -1;
}

void LibraryPanel::clampScroll()
{
    const int avail = GetClientSize().y - headerHeight() - footerHeight();
    const int total = int(m_lib->songs().size()) * rowHeight();
    m_scroll = std::clamp(m_scroll, 0, std::max(0, total - avail));
}

void LibraryPanel::ensureVisible(int i)
{
    if (i < 0) return;
    const int avail = GetClientSize().y - headerHeight() - footerHeight();
    if (avail <= 0) return;   // not laid out yet (the size event places it)
    const int top = i * rowHeight(), bottom = top + rowHeight();
    if (top < m_scroll) m_scroll = top;
    else if (bottom > m_scroll + avail) m_scroll = bottom - avail;
    clampScroll();
}

void LibraryPanel::setCursor(int i)
{
    const int n = int(m_lib->songs().size());
    if (n == 0) { m_cursor = -1; return; }
    m_cursor = std::clamp(i, 0, n - 1);
    ensureVisible(m_cursor);
    m_followCurrent = m_cursor == m_lib->current();
    Refresh(false);
}

void LibraryPanel::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const wxSize sz = GetClientSize();
    dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
    dc.Clear();
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
    m_ellipsized = 0;
    m_rowsDrawn = 0;
    const auto& songs = m_lib->songs();
    const int cur = m_lib->current();
    const bool focused = HasFocus();
    // right edge hairline (the resize grip)
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(ui::C(ui::pal::line)));
    gc->DrawRectangle(sz.x - FromDIP(1), 0, FromDIP(1), sz.y);

    // ---- header
    const int hh = headerHeight();
    const int btn = FromDIP(28);
    if (collapsed()) {
        m_openBtn = wxRect();
        m_collapseBtn = wxRect((sz.x - btn) / 2, (hh - btn) / 2, btn, btn);
    } else {
        m_collapseBtn = wxRect(sz.x - FromDIP(10) - btn, (hh - btn) / 2, btn, btn);
        m_openBtn = wxRect(m_collapseBtn.x - FromDIP(4) - btn, m_collapseBtn.y, btn, btn);
    }
    auto drawBtn = [&](const wxRect& r, bool hot) {
        if (r.IsEmpty()) return;
        if (hot) ui::FillRoundRect(gc.get(), r, FromDIP(6), ui::C(ui::pal::bg3));
    };
    drawBtn(m_openBtn, m_hot == Hot::Open);
    drawBtn(m_collapseBtn, m_hot == Hot::Collapse);
    const wxColour iconCol = ui::C(ui::pal::text2);
    if (!m_openBtn.IsEmpty()) {
        const double s = FromDIP(16);
        ui::DrawIcon(gc.get(), ui::Icon::Plus, m_openBtn.x + (m_openBtn.width - s) / 2, m_openBtn.y + (m_openBtn.height - s) / 2, s, iconCol);
    }
    {   // chevrons: << collapse, >> expand
        const double cx = m_collapseBtn.x + m_collapseBtn.width / 2.0, cy = m_collapseBtn.y + m_collapseBtn.height / 2.0;
        const double d = FromDIP(4), dir = collapsed() ? 1.0 : -1.0;
        gc->SetPen(wxPen(iconCol, std::max(1, FromDIP(2) * 3 / 4)));
        for (double off : {-FromDIP(3) * 1.0, FromDIP(3) * 1.0}) {
            wxGraphicsPath p = gc->CreatePath();
            p.MoveToPoint(cx + off - dir * d / 2, cy - d);
            p.AddLineToPoint(cx + off + dir * d / 2, cy);
            p.AddLineToPoint(cx + off - dir * d / 2, cy + d);
            gc->StrokePath(p);
        }
    }
    if (!collapsed()) {
        const wxFont cap = ui::Font(ui::Type::Caption);
        gc->SetFont(cap, ui::C(ui::pal::text3));
        wxString head = "SONGS";
        if (!songs.empty()) head += wxString::Format("  %zu", songs.size());
        const wxSize te = ui::TextExtent(cap, head);
        gc->DrawText(head, FromDIP(16), (hh - te.y) / 2.0);
    }

    // ---- rows (clipped between header and footer)
    const int listBottom = sz.y - footerHeight();
    gc->Clip(0, hh, sz.x - FromDIP(1), listBottom - hh);
    const wxFont fTitle = ui::Font(ui::Type::Body), fTitleCur = ui::Font(ui::Type::BodyStrong), fMeta = ui::Font(ui::Type::Small);
    for (int i = 0; i < int(songs.size()); ++i) {
        const wxRect r = rowRect(i);
        if (r.GetBottom() < hh || r.y > listBottom) continue;
        ++m_rowsDrawn;
        const SongEntry& e = songs[size_t(i)];
        const bool isCur = i == cur, hov = i == m_hover, cursor = focused && i == m_cursor;
        const bool edited = m_lib->edited(i);
        if (collapsed()) {
            const wxColour fill = isCur ? ui::C(ui::pal::accent) : hov ? ui::C(ui::pal::bg4) : ui::C(ui::pal::bg3);
            ui::FillRoundRect(gc.get(), r, FromDIP(7), fill, cursor ? ui::C(ui::pal::accentHi) : wxNullColour, cursor ? 1.5 : 1.0);
            const wxFont f = ui::Font(ui::Type::BodyStrong);
            gc->SetFont(f, isCur ? ui::C(ui::pal::onAccent) : e.missing ? ui::C(ui::pal::text3) : ui::C(ui::pal::text));
            ui::DrawTextCentered(gc.get(), wxString::Format("%d", i + 1), r);
            if (edited) {
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(ui::C(ui::pal::solo)));
                gc->DrawEllipse(r.GetRight() - FromDIP(9), r.y + FromDIP(3), FromDIP(6), FromDIP(6));
            }
            continue;
        }
        // background
        if (isCur) {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(ui::Mix(ui::C(ui::pal::bg1), ui::C(ui::pal::accent), 0.16)));
            gc->DrawRectangle(r.x, r.y, r.width, r.height);
            gc->SetBrush(wxBrush(ui::C(ui::pal::accent)));
            gc->DrawRectangle(r.x, r.y, FromDIP(3), r.height);
        } else if (hov) {
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(ui::C(ui::pal::bg2)));
            gc->DrawRectangle(r.x, r.y, r.width, r.height);
        }
        if (cursor) {
            gc->SetBrush(*wxTRANSPARENT_BRUSH);
            gc->SetPen(wxPen(ui::C(ui::pal::accentHi, 200), 1));
            gc->DrawRectangle(r.x + FromDIP(4), r.y + 1, r.width - FromDIP(6), r.height - 3);
        }
        // separator
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(ui::C(ui::pal::line)));
        gc->DrawRectangle(FromDIP(14), r.GetBottom(), r.width - FromDIP(14), 1);
        // number
        const int numX = FromDIP(12), textX = FromDIP(36), right = r.GetRight() - FromDIP(12);
        gc->SetFont(fMeta, isCur ? ui::C(ui::pal::accent) : ui::C(ui::pal::text3));
        gc->DrawText(wxString::Format("%d", i + 1), numX, r.y + FromDIP(10));
        // title
        const wxFont& ft = isCur ? fTitleCur : fTitle;
        const wxColour tc = e.missing ? ui::C(ui::pal::text3) : isCur ? ui::C(ui::pal::text) : ui::C(ui::pal::text);
        gc->SetFont(ft, tc);
        gc->DrawText(FitText(ft, e.title, right - textX, &m_ellipsized), textX, r.y + FromDIP(8));
        // meta line: length, sections, loop, stems, edited (or File missing)
        int x = textX;
        const int my = r.y + FromDIP(29);
        auto item = [&](const wxString& s, const wxColour& c) {
            if (s.empty() || x >= right) return;
            if (x > textX) {
                gc->SetFont(fMeta, ui::C(ui::pal::text3));
                const wxString dot = wxString::FromUTF8("  \xC2\xB7  ");
                gc->DrawText(dot, x, my);
                x += ui::TextExtent(fMeta, dot).x;
            }
            gc->SetFont(fMeta, c);
            const wxString t = FitText(fMeta, s, right - x, &m_ellipsized);
            gc->DrawText(t, x, my);
            x += ui::TextExtent(fMeta, t).x;
        };
        item(e.missing && i != cur ? wxString("File missing") : Duration(e.seconds), e.missing && i != cur ? ui::C(ui::pal::danger) : ui::C(ui::pal::text2));
        if (e.sections > 0) item(wxString::Format(e.sections == 1 ? "%d section" : "%d sections", e.sections), ui::C(ui::pal::text2));
        if (e.savedLoop) item("loop", ui::C(ui::pal::loop));
        if (e.stems) item("stems", ui::C(ui::pal::accent));
        if (edited) item("edited", ui::C(ui::pal::solo));
        // round 13: markers still being read (a start with rows whose files changed): a faint ellipsis in their place
        if (!e.scanned && !e.missing && i != cur && !e.path.empty()) item(wxString::FromUTF8("\xE2\x80\xA6"), ui::C(ui::pal::text3));
    }
    gc->ResetClip();
    // scroll hint
    const int total = int(songs.size()) * rowHeight(), avail = listBottom - hh;
    if (total > avail && avail > 0) {
        const int barH = std::max(FromDIP(24), avail * avail / total);
        const int barY = hh + (avail - barH) * m_scroll / std::max(1, total - avail);
        ui::FillRoundRect(gc.get(), wxRect(sz.x - FromDIP(6), barY, FromDIP(3), barH), 1.5, ui::C(ui::pal::lineStrong));
    }

    // ---- empty list / footer
    if (songs.empty() && !collapsed()) {
        const wxFont f = ui::Font(ui::Type::Small);
        gc->SetFont(f, ui::C(ui::pal::text3));
        const wxString lines[] = {"Songs you open stay here,", "so you can jump between them.", "", "Open (Ctrl+O) or drop", "audio files on the window."};
        int y = hh + FromDIP(16);
        for (const wxString& l : lines) {
            gc->DrawText(FitText(f, l, sz.x - FromDIP(32), &m_ellipsized), FromDIP(16), y);
            y += ui::TextExtent(f, "Ag").y + FromDIP(3);
        }
    }
    if (!collapsed()) {
        const wxFont f = ui::Font(ui::Type::Caption);
        gc->SetFont(f, ui::C(ui::pal::text3));
        const wxString hint = wxString::FromUTF8("Alt+\xE2\x86\x91 / Alt+\xE2\x86\x93  previous / next song");
        const wxSize te = ui::TextExtent(f, hint);
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(ui::C(ui::pal::line)));
        gc->DrawRectangle(0, listBottom, sz.x - FromDIP(1), 1);
        gc->DrawText(FitText(f, hint, sz.x - FromDIP(28), &m_ellipsized), FromDIP(16), listBottom + (footerHeight() - te.y) / 2.0);
    }
}

void LibraryPanel::onMouse(wxMouseEvent& e)
{
    const wxPoint p = e.GetPosition();
    const wxSize sz = GetClientSize();
    const bool onGrip = !collapsed() && p.x >= sz.x - FromDIP(kGripDip);
    if (e.GetEventType() == wxEVT_MOUSEWHEEL) {
        m_scroll -= e.GetWheelRotation() * rowHeight() / std::max(1, e.GetWheelDelta()) ;
        clampScroll();
        m_followCurrent = false;
        Refresh(false);
        return;
    }
    if (e.GetEventType() == wxEVT_LEAVE_WINDOW) {
        if (!m_resizing) { m_hover = -1; m_hot = Hot::None; SetCursor(wxNullCursor); Refresh(false); }
        return;
    }
    if (m_resizing) {
        if (e.Dragging()) {
            const int w = m_resizeW0 + (p.x - m_resizeX0);
            setExpandedWidthDip(int(std::lround(w / GetDPIScaleFactor())), false);
        } else if (e.LeftUp()) {
            m_resizing = false;
            if (HasCapture()) ReleaseMouse();
            setExpandedWidthDip(m_widthDip + 1, true);   // persist (the +1 / -1 forces the write)
            setExpandedWidthDip(m_widthDip - 1, true);
        }
        return;
    }
    if (e.Moving() || e.Dragging()) {
        SetCursor(onGrip ? wxCursor(wxCURSOR_SIZEWE) : wxNullCursor);
        const Hot hot = m_openBtn.Contains(p) ? Hot::Open : m_collapseBtn.Contains(p) ? Hot::Collapse : Hot::None;
        const int hov = onGrip ? -1 : rowAt(p);
        if (hov != m_hover || hot != m_hot) {
            m_hover = hov;
            m_hot = hot;
            if (hov >= 0) {
                const SongEntry& s = m_lib->songs()[size_t(hov)];
                ui::SetTip(this, s.path.empty() ? s.title + " (not saved yet)" : s.title + "\n" + wxString::FromUTF8(s.path) +
                                                                            (s.missing ? "\nFile missing" : ""));
            } else if (hot == Hot::Open) {
                ui::SetTip(this, "Open a song (Ctrl+O)");
            } else if (hot == Hot::Collapse) {
                ui::SetTip(this, collapsed() ? "Show the song list (Ctrl+B)" : "Collapse the song list (Ctrl+B)");
            } else {
                ui::SetTip(this, wxString());
            }
            Refresh(false);
        }
        return;
    }
    if (e.LeftDown()) {
        SetFocus();
        if (onGrip) {
            m_resizing = true;
            m_resizeX0 = p.x;
            m_resizeW0 = sz.x;
            CaptureMouse();
            return;
        }
        if (m_collapseBtn.Contains(p)) { if (onToggleRequested) onToggleRequested(); else setCollapsed(!collapsed()); return; }
        if (m_openBtn.Contains(p)) { if (onOpen) onOpen(); return; }
        const int r = rowAt(p);
        if (r >= 0) {
            m_cursor = r;
            Refresh(false);
            const int idx = r;
            CallAfter([this, idx] { m_lib->switchTo(idx); });
        }
        return;
    }
    if (e.RightDown()) {
        const int r = rowAt(p);
        if (r >= 0) { m_cursor = r; Refresh(false); showMenu(r, p); }
        return;
    }
    e.Skip();
}

void LibraryPanel::showMenu(int row, const wxPoint& at)
{
    if (row < 0 || row >= int(m_lib->songs().size())) return;
    const SongEntry e = m_lib->songs()[size_t(row)];
    wxMenu m;
    enum { M_Open = wxID_HIGHEST + 700, M_Remove, M_Folder, M_Locate };
    m.Append(M_Open, row == m_lib->current() ? "Showing this song" : "Switch to this song\tEnter")->Enable(row != m_lib->current());
    if (!e.path.empty()) m.Append(M_Folder, "Show in folder")->Enable(!e.missing);
    if (e.missing) m.Append(M_Locate, "Locate the file...");
    m.AppendSeparator();
    m.Append(M_Remove, "Remove from the list\tDel");
    const std::string key = e.key;
    auto idxOf = [this, key] {
        for (size_t i = 0; i < m_lib->songs().size(); ++i) if (m_lib->songs()[i].key == key) return int(i);
        return -1;
    };
    m.Bind(wxEVT_MENU, [this, idxOf](wxCommandEvent&) { m_lib->switchTo(idxOf()); }, M_Open);
    m.Bind(wxEVT_MENU, [this, idxOf](wxCommandEvent&) { m_lib->remove(idxOf()); }, M_Remove);
    m.Bind(wxEVT_MENU, [e](wxCommandEvent&) { OpenFolder(wxFileName(wxString::FromUTF8(e.path)).GetPath()); }, M_Folder);
    m.Bind(wxEVT_MENU, [this, e](wxCommandEvent&) { m_lib->setMissingAnswer("locate"); m_lib->onMissing(e.path, false); }, M_Locate);
    PopupMenu(&m, at);
}

bool LibraryPanel::sendKey(int k)
{
    const int n = int(m_lib->songs().size());
    if (n == 0) return false;
    if (m_cursor < 0) m_cursor = std::max(0, m_lib->current());
    switch (k) {
    case WXK_UP: case WXK_NUMPAD_UP: setCursor(m_cursor - 1); return true;
    case WXK_DOWN: case WXK_NUMPAD_DOWN: setCursor(m_cursor + 1); return true;
    case WXK_HOME: case WXK_NUMPAD_HOME: setCursor(0); return true;
    case WXK_END: case WXK_NUMPAD_END: setCursor(n - 1); return true;
    case WXK_PAGEUP: setCursor(m_cursor - 5); return true;
    case WXK_PAGEDOWN: setCursor(m_cursor + 5); return true;
    case WXK_RETURN: case WXK_NUMPAD_ENTER: m_lib->switchTo(m_cursor); return true;
    case WXK_DELETE: case WXK_BACK: m_lib->remove(m_cursor); return true;
    default: return false;
    }
}

void LibraryPanel::onKey(wxKeyEvent& e)
{
    if (e.ControlDown() || e.AltDown() || e.ShiftDown()) { e.Skip(); return; }
    if (!sendKey(e.GetKeyCode())) e.Skip();
}

} // namespace rm
