#pragma once
// Right-hand panel of the Practice tab: the song's Sections list, the practice
// trainer (count-in, auto speed-up) and the detected tempo / bar grid.
// Owned by: loop/region piece.
#include "loop/LoopRange.h"

#include <wx/panel.h>

#include <string>

class wxChoice;
class wxSpinCtrl;
class wxStaticText;
class wxButton;
class wxBoxSizer;
class wxSizer;

namespace rm {

namespace ui { class Switch; class Button; class Caption; }

class LoopControls;
class SectionList;
class LoopRangePanel;

class LoopSidePanel : public wxPanel {
public:
    LoopSidePanel(wxWindow* parent, LoopControls* loop);
    void tick();          // UI timer
    LoopRangePanel* range() const { return m_range; }
    // Automation: open section i's start/end editor, type `text`, press Enter.
    bool typeSection(int i, RangeEdge e, const wxString& text, std::string* error = nullptr);
    void showSectionTyping(int i, RangeEdge e, const wxString& text);   // editor left open (screenshots)
    // Automation (self-test): what the trainer's count-in length dropdown shows, and a user
    // click on one of its switches (0 = Count-in, 1 = every pass, 2 = Speed up) or a length pick.
    wxString countInLengthShown();
    void clickTrainerSwitch(int which);
    void chooseCountInLength(int index);
    // The sections' "Remove" (the selected section) and "Clear all" buttons (CLI clicks them).
    wxWindow* removeSectionButton() const;
    wxWindow* clearSectionsButton() const;

private:
    void refresh();
    void pushTrainer();
    void pushCountIn(bool lengthChanged);   // count-in switch / length / every pass -> app-wide setting

    LoopControls* m_loop;
    SectionList* m_list = nullptr;
    LoopRangePanel* m_range = nullptr;
    wxStaticText* m_count = nullptr;
    wxStaticText* m_empty = nullptr;   // "No sections yet ..." (shown while the song has none)
    ui::Button* m_removeSec = nullptr;   // header: Remove (the selected section) / Clear all,
    ui::Button* m_clearSecs = nullptr;   // shown while the song has sections
    ui::Switch* m_countIn = nullptr;
    wxChoice* m_countLen = nullptr;
    ui::Switch* m_countEvery = nullptr;
    ui::Switch* m_speedUp = nullptr;
    wxSpinCtrl* m_from = nullptr;
    wxSpinCtrl* m_to = nullptr;
    wxSpinCtrl* m_step = nullptr;
    wxSpinCtrl* m_every = nullptr;
    wxStaticText* m_status = nullptr;
    wxStaticText* m_tempo = nullptr;
    wxChoice* m_meter = nullptr;          // time signature 2/4..7/4 (index = beats per bar - 2)
    bool m_updating = false;
    void applyTrainerOpen();
    void layoutFit();   // Layout, compacting the LOOP RANGE card so the Sections list keeps 3+ whole rows
    ui::Caption* m_trainerSummary = nullptr;
    ui::Button* m_trainerToggle = nullptr;
    wxBoxSizer* m_trainerBody = nullptr;
    wxBoxSizer* m_trainerStatusRow = nullptr;
    wxSizer* m_sizer = nullptr;
    bool m_trainerOpen = true, m_trainerUserSet = false;
};

} // namespace rm
