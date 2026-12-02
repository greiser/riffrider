#pragma once
// The song sidebar at the left of the window. Owned by: library piece (round 8).
//
// Draws SongLibrary: one row per song (title, length, sections / saved loop / stems / unsaved
// edits markers, "File missing"), the current song highlighted with an accent bar. Click a row
// to switch to that song; right-click for Remove from list / Show in folder / Locate. Keyboard
// (when the list has the focus): Up / Down / Home / End move, Enter switches, Delete removes from
// the list. Drag the right edge to resize; the chevron collapses it to a narrow rail of numbered
// song buttons (the waveform gets the width back). Width and open / collapsed state are kept in
// the settings store.
#include <wx/window.h>

#include <functional>

namespace rm {

class SongLibrary;

class LibraryPanel : public wxWindow {
public:
    LibraryPanel(wxWindow* parent, SongLibrary* lib);

    // Shown as the rail: collapsed by the user, or for now because the window is narrow (auto rail).
    bool collapsed() const { return m_collapsed || m_autoRail; }
    bool userCollapsed() const { return m_collapsed; }
    void setCollapsed(bool c, bool persist = true);
    bool autoRail() const { return m_autoRail; }
    void setAutoRail(bool on);
    int expandedWidthDip() const { return m_widthDip; }
    void setExpandedWidthDip(int w, bool persist = true);
    // Round 8 focus mode: while held, a width or open / collapsed change (a drag of the edge, the chevron) applies
    // for now and is never written to the settings store; the frame puts the normal layout's choices back on leaving.
    void holdLayout(bool on) { m_holdLayout = on; }
    bool layoutHeld() const { return m_holdLayout; }
    bool AcceptsFocus() const override { return true; }

    std::function<void()> onOpen;          // header "+": the Open dialog
    std::function<void()> onLayoutWanted;  // width / collapsed changed: the frame re-lays out
    std::function<void(bool)> onCollapsedChanged;
    std::function<void()> onToggleRequested;   // the chevron (the frame decides: it may be the auto rail)

    // Layout check (CLI): text that did not fit and was shortened ("..."), and rows drawn.
    int lastEllipsized() const { return m_ellipsized; }
    int rowsDrawn() const { return m_rowsDrawn; }
    int cursor() const { return m_cursor; }
    void setCursor(int i);
    bool sendKey(int key);                 // the list's key handler (CLI / self-test)
    wxRect collapseButtonRect() const { return m_collapseBtn; }
    wxRect rowRectOf(int i) const { return rowRect(i); }
    int listTop() const { return headerHeight(); }   // round 13: rows above this are under the header (scrolled)
    int listBottom() const { return GetClientSize().y - footerHeight(); }   // round 13: rows below this are under the footer
    int scrollPos() const { return m_scroll; }        // round 13: the startup layout check (a scroll is a layout change)
    // Round 13: where row i's meta line (length and markers) is drawn, client coordinates (the in-place area of its markers).
    wxRect markerRectOf(int i) const;

protected:
    wxSize DoGetBestSize() const override;

private:
    void onPaint(wxPaintEvent&);
    void onMouse(wxMouseEvent& e);
    void onKey(wxKeyEvent& e);
    void showMenu(int row, const wxPoint& at);
    int rowAt(const wxPoint& p) const;
    int rowHeight() const;
    int headerHeight() const;
    int footerHeight() const;
    wxRect rowRect(int i) const;
    void ensureVisible(int i);
    void clampScroll();

    SongLibrary* m_lib;
    bool m_collapsed = false;
    bool m_autoRail = false;
    bool m_holdLayout = false;
    int m_widthDip = 248;
    int m_hover = -1;
    int m_lastCurrent = -1;   // the library's current song at the last change notice
    int m_cursor = -1;
    int m_scroll = 0;
    bool m_followCurrent = true;   // round 13: keep the current song in view (until the wheel or the keyboard moves away)
    bool m_resizing = false;
    int m_resizeX0 = 0, m_resizeW0 = 0;
    enum class Hot { None, Open, Collapse };
    Hot m_hot = Hot::None;
    wxRect m_openBtn, m_collapseBtn;
    int m_ellipsized = 0, m_rowsDrawn = 0;
};

} // namespace rm
