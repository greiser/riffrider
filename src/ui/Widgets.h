#pragma once
// Custom-drawn controls in the RiffRider style. They look identical on every
// OS (the dark practice surface is the product), emit the standard wx events,
// and never take keyboard focus, so Space and the app's single-key shortcuts
// keep working wherever the user clicked. Owned by: polish piece.
//
//   Button     wxEVT_BUTTON      kinds: Primary, Secondary, Ghost, Toggle, Round, Chip
//   Switch     wxEVT_CHECKBOX    pill switch + label
//   Slider     wxEVT_SLIDER      int range, accent fill, optional detent mark, dbl-click resets
//   Segmented  wxEVT_RADIOBUTTON segmented tab switcher (GetInt() = index)
//   Popover    transient dark popup panel (wxPopupTransientWindow)
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <wx/control.h>
#include <wx/popupwin.h>

#include <vector>

namespace rm::ui {

// Base: hover / press tracking, parent-colored background, no focus.
class Control : public wxControl {
public:
    Control(wxWindow* parent, wxWindowID id, const wxSize& size = wxDefaultSize);
    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }
    bool Enable(bool enable = true) override;

protected:
    virtual void paint(wxGraphicsContext* gc, const wxRect& r) = 0;
    wxColour groundColor() const;
    bool hover() const { return m_hover; }
    bool pressed() const { return m_pressed; }

    bool m_hover = false, m_pressed = false;

private:
    void onPaint(wxPaintEvent&);
};

class Button : public Control {
public:
    enum class Kind { Primary, Secondary, Ghost, Toggle, Round, Chip };

    Button(wxWindow* parent, wxWindowID id, const wxString& label, Icon icon = Icon::None, Kind kind = Kind::Secondary);

    void SetLabel(const wxString& label) override;
    wxString GetLabel() const override { return m_label; }
    void setIcon(Icon icon);
    void setChecked(bool on);
    bool checked() const { return m_checked; }
    Icon icon() const { return m_icon; }
    void setDropdown(bool on) { m_dropdown = on; InvalidateBestSize(); Refresh(); }
    void setAccent(const wxColour& c) { m_accent = c; Refresh(); }   // Toggle/Chip "on" color
    void setMinWidth(int w) { m_minWidth = w; InvalidateBestSize(); }
    void setPadX(int px) { m_padX = px; InvalidateBestSize(); }   // the text's horizontal padding in all (0 = the kind's default)
    void setHeight(int h) { m_height = h; InvalidateBestSize(); }
    void setIconSize(int px) { m_iconPx = px; InvalidateBestSize(); }
    void setFont(const wxFont& f) { SetFont(f); InvalidateBestSize(); Refresh(); }

protected:
    wxSize DoGetBestClientSize() const override;
    void paint(wxGraphicsContext* gc, const wxRect& r) override;

private:
    wxString m_label;
    Icon m_icon;
    Kind m_kind;
    bool m_checked = false, m_dropdown = false;
    wxColour m_accent;
    int m_minWidth = 0, m_height = 0, m_iconPx = 0, m_padX = 0;
};

class Switch : public Control {
public:
    Switch(wxWindow* parent, wxWindowID id, const wxString& label);
    bool GetValue() const { return m_on; }
    void SetValue(bool on);
    void SetLabel(const wxString& label) override;

protected:
    wxSize DoGetBestClientSize() const override;
    void paint(wxGraphicsContext* gc, const wxRect& r) override;

private:
    wxString m_label;
    bool m_on = false;
};

class Slider : public Control {
public:
    Slider(wxWindow* parent, wxWindowID id, int value, int minValue, int maxValue, int width);
    int GetValue() const { return m_value; }
    void SetValue(int v);
    void setDefault(int v) { m_default = v; Refresh(); }   // detent mark + double-click target
    void setBipolar(bool on) { m_bipolar = on; Refresh(); } // fill from the default instead of the minimum
    void setAccent(const wxColour& c) { m_accent = c; Refresh(); }

protected:
    wxSize DoGetBestClientSize() const override;
    void paint(wxGraphicsContext* gc, const wxRect& r) override;

private:
    int valueAt(int x) const;
    void setFromUser(int v);
    wxRect track() const;

    int m_value, m_min, m_max, m_width;
    int m_default;
    bool m_bipolar = false;
    wxColour m_accent;
};

class Segmented : public Control {
public:
    struct Item { wxString label; Icon icon; wxString badge = {}; Rgb badgeColor = pal::accent; wxString reserve = {}; };
    Segmented(wxWindow* parent, wxWindowID id, std::vector<Item> items);
    int GetSelection() const { return m_sel; }
    void SetSelection(int i);
    // Small status pill after an item's label ("34%", "6"), empty = none. Re-lays out the parent.
    void setBadge(int i, const wxString& badge, Rgb color = pal::accent);
    // Round 13: item i always keeps room for a badge as wide as `widest` ("8"), so a badge that comes and goes (the stem
    // count after a song switch or a start) changes nothing else's place; a wider one still re-lays out.
    void reserveBadge(int i, const wxString& widest);

protected:
    wxSize DoGetBestClientSize() const override;
    void paint(wxGraphicsContext* gc, const wxRect& r) override;

private:
    int hit(int x) const;
    std::vector<Item> m_items;
    std::vector<int> m_widths;
    int m_sel = 0, m_hoverItem = -1;
};

// Dark rounded popup. Add children to panel(), then popupBelow(anchor).
class Popover : public wxPopupTransientWindow {
public:
    explicit Popover(wxWindow* parent);
    wxWindow* panel() const { return m_panel; }
    void popupBelow(wxWindow* anchor);   // destroys itself when dismissed

protected:
    void OnDismiss() override;

private:
    wxWindow* m_panel;
};

// Small uppercase caption ("SPEED", "SECTIONS") as a lightweight static label.
class Caption : public Control {
public:
    Caption(wxWindow* parent, const wxString& text, Rgb color = pal::text3, Type type = Type::Caption);
    void SetLabel(const wxString& label) override;
    wxString GetLabel() const override { return m_text; }
    void setColor(Rgb c) { m_color = c; Refresh(); }

protected:
    wxSize DoGetBestClientSize() const override;
    void paint(wxGraphicsContext* gc, const wxRect& r) override;

private:
    wxString m_text;
    Rgb m_color;
};

} // namespace rm::ui
