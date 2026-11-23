#pragma once
// "LOOP RANGE" card at the top of the loop side panel: the exact loop range
// as editable fields, like an audio editor's Selection/View panel but with every unit
// at once. Owned by: loop/region piece. This card is the ONE place on the
// Practice screen that shows and edits the loop range (polish, round 4): the
// loop on/off button, Snap, the Loop tools menu and the one "Save as section"
// action live here too.
//
//   LOOP RANGE  on · pass 2                 [Loop]  [Loop tools v]
//              Start        End          Length
//   Time       1:04.700     1:15.200     0:10.500
//   Bars       33.2.480     38.2.103     4.3.583
//   Samples    2853270      3316320      463050
//   Nudge [1 smp|1 ms|10 ms|Beat|Bar]
//   (o) Snap  (o) Zero-cross                    [ Save as section ]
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

namespace ui { class Segmented; class Switch; class Button; class Caption; }
class LoopControls;

class LoopRangePanel : public wxPanel {
public:
    LoopRangePanel(wxWindow* parent, LoopControls* loop);

    void refresh();
    void setLoopTip(const wxString& tip);   // the Loop button's tip (LoopControls::loopButtonTip, kept current)
    wxWindow* loopButton() const;           // that button (live report)

    // Automation (CLI / self-test): exactly what a user does in the UI.
    // typeInto: focus the field, replace its text, press Enter.
    bool typeInto(RangeEdge e, RangeUnit u, const wxString& text, std::string* error = nullptr);
    // keyInto: a key press inside a field (WXK_UP, WXK_PAGEDOWN, ...).
    void keyInto(RangeEdge e, RangeUnit u, int keyCode, bool shift = false, bool alt = false);
    wxString fieldText(RangeEdge e, RangeUnit u) const;
    // Leave a typed-but-uncommitted value in a field with the caret in it (screenshots).
    void showTyping(RangeEdge e, RangeUnit u, const wxString& text);
    wxWindow* clearButton() const;   // "Clear loop" (CLI clicks it)

    class Field;
    void showStatus(const wxString& msg, bool error);   // hint line / error line
    // Short windows: 0 = full card, 1 = without the Samples row, 2 = also without the Nudge row,
    // 3 = also without the key hint under the buttons (messages still show)
    // (Up/Down still nudge by the last step). Keeps the Sections list readable at 1280x720.
    void setCompact(int level);
    int compact() const { return m_compact; }

private:
    friend class Field;
    Field* field(RangeEdge e, RangeUnit u) const { return m_fields[int(u)][int(e)]; }

    LoopControls* m_loop;
    Field* m_fields[3][3] = {};
    ui::Segmented* m_step = nullptr;
    ui::Switch* m_zero = nullptr;
    ui::Switch* m_snap = nullptr;
    ui::Button* m_loopBtn = nullptr;     // loop on/off (L)
    ui::Button* m_toolsBtn = nullptr;    // "Loop tools" menu
    ui::Button* m_saveBtn = nullptr;     // the one "Save as section" action
    ui::Button* m_clearBtn = nullptr;    // "Clear loop" (beside Save as section)
    ui::Caption* m_state = nullptr; // "on · pass 3" next to the title
    wxStaticText* m_msg = nullptr;
    bool m_error = false;
    bool m_hintHasLoop = false;          // the hint line currently describes a loop (else: how to make one)
    wxWindow* m_unitLbl[3] = {};
    wxSizer* m_nudgeRow = nullptr;
    wxSizer* m_sizer = nullptr;
    int m_compact = 0;
};

} // namespace rm
