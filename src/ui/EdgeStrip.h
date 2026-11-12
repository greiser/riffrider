#pragma once
// Round 8 focus mode: the slim strip at the window's left edge that stands in for everything focus
// mode hides. One button per hidden piece (icon + short label, lit while that piece is shown), each
// bringing back that one piece without leaving focus mode, and the way out of focus mode at the top.
// Presentation only: MainFrame decides what a click means. Owned by: polish piece.
#include <wx/window.h>

#include <functional>
#include <vector>

#include "ui/Icons.h"

namespace rm::ui {

class EdgeStrip : public wxWindow {
public:
    struct Item {
        int id = 0;
        Icon icon = Icon::None;
        wxString label;     // under the icon, a word that fits the strip
        wxString tip;       // tooltip (with the shortcut)
        bool exit = false;  // the "leave focus mode" button: accent colored, a gap below it
    };
    explicit EdgeStrip(wxWindow* parent);

    void setItems(std::vector<Item> items);
    void setChecked(int id, bool on);
    bool checked(int id) const;
    // A short second line under an item's label (the song list item: "2 / 6").
    void setNote(int id, const wxString& note);
    wxString note(int id) const;
    wxRect itemRect(int id) const;   // client rect of an item (CLI clicks)
    void click(int id);              // as a mouse click on that item

    std::function<void(int id)> onClick;
    static int WidthDip() { return 44; }

protected:
    wxSize DoGetBestClientSize() const override;
    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }

private:
    void onPaint(wxPaintEvent&);
    void onMouse(wxMouseEvent& e);
    int itemAt(const wxPoint& p) const;
    void layoutItems() const;

    struct Slot { Item item; bool checked = false; wxString note; mutable wxRect rect; };
    std::vector<Slot> m_slots;
    int m_hover = -1, m_pressed = -1;
};

} // namespace rm::ui
