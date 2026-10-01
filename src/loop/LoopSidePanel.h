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

private:
    void refresh();
    void pushTrainer();

    LoopControls* m_loop;
    SectionList* m_list = nullptr;
    LoopRangePanel* m_range = nullptr;
    wxStaticText* m_count = nullptr;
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
    bool m_updating = false;
    void applyTrainerOpen();
    ui::Caption* m_trainerSummary = nullptr;
    ui::Button* m_trainerToggle = nullptr;
    wxBoxSizer* m_trainerBody = nullptr;
    wxBoxSizer* m_trainerStatusRow = nullptr;
    wxSizer* m_sizer = nullptr;
    bool m_trainerOpen = true, m_trainerUserSet = false;
};

} // namespace rm
