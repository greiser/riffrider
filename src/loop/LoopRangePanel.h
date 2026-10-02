#pragma once
// "LOOP RANGE" card at the top of the loop side panel: the exact loop range
// as editable fields, like Audition's Selection/View panel but with every unit
// at once. Owned by: loop/region piece.
//
//              Start        End          Length
//   Time       1:04.700     1:15.200     0:10.500
//   Bars       33.2.480     38.2.103     4.3.583
//   Samples    2853270      3316320      463050
//   Nudge [1 smp|1 ms|10 ms|Beat|Bar]          Zero-cross ( )
//   [ Set start  [ ]   [ Set end  ] ]   [ Save as section ]
//
// Every field takes any unit (see LoopRange.h); Enter (or leaving the field)
// applies it through LoopControls::typeRange. The values follow the loop live
// (drags, nudges, sections) except in the field you are typing in.
// Keys in a field: Up/Down nudge by the selected step, Shift+Up/Down by a bar,
// Alt+Up/Down by one sample, PgUp/PgDn by a bar, Esc reverts. The little
// spinner arrows and the mouse wheel nudge too.
#include "loop/LoopRange.h"

#include <wx/panel.h>

#include <string>

class wxStaticText;

namespace rm {

namespace ui { class Segmented; class Switch; class Button; }
class LoopControls;

class LoopRangePanel : public wxPanel {
public:
    LoopRangePanel(wxWindow* parent, LoopControls* loop);

    void refresh();

    // Automation (CLI / self-test): exactly what a user does in the UI.
    // typeInto: focus the field, replace its text, press Enter.
    bool typeInto(RangeEdge e, RangeUnit u, const wxString& text, std::string* error = nullptr);
    // keyInto: a key press inside a field (WXK_UP, WXK_PAGEDOWN, ...).
    void keyInto(RangeEdge e, RangeUnit u, int keyCode, bool shift = false, bool alt = false);
    wxString fieldText(RangeEdge e, RangeUnit u) const;
    // Leave a typed-but-uncommitted value in a field with the caret in it (screenshots).
    void showTyping(RangeEdge e, RangeUnit u, const wxString& text);

    class Field;
    void showStatus(const wxString& msg, bool error);   // hint line / error line

private:
    friend class Field;
    Field* field(RangeEdge e, RangeUnit u) const { return m_fields[int(u)][int(e)]; }

    LoopControls* m_loop;
    Field* m_fields[3][3] = {};
    ui::Segmented* m_step = nullptr;
    ui::Switch* m_zero = nullptr;
    wxStaticText* m_msg = nullptr;
    bool m_error = false;
};

} // namespace rm
