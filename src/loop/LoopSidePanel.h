#pragma once
// Right-hand panel of the Practice tab: the song's Sections list, the practice
// trainer (count-in, auto speed-up) and the detected tempo / bar grid.
// Owned by: loop/region piece.
#include <wx/panel.h>

class wxChoice;
class wxSpinCtrl;
class wxStaticText;
class wxButton;

namespace rm {

namespace ui { class Switch; }

class LoopControls;
class SectionList;

class LoopSidePanel : public wxPanel {
public:
    LoopSidePanel(wxWindow* parent, LoopControls* loop);
    void tick();          // UI timer

private:
    void refresh();
    void pushTrainer();

    LoopControls* m_loop;
    SectionList* m_list = nullptr;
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
};

} // namespace rm
