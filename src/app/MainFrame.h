#pragma once
// Main window: menu, notebook with "Practice" and "Stems" tabs, status bar,
// drag & drop, UI refresh timer. Owned by: app shell.
#include <wx/frame.h>
#include <wx/timer.h>

class wxNotebook;

namespace rm {

class PracticePanel;
class StemsPanel;

class MainFrame : public wxFrame {
public:
    MainFrame();
    ~MainFrame() override;

    // Decode and load synchronously. On failure shows a message box (unless
    // quiet) and returns false.
    bool loadFile(const wxString& path);
    void setQuiet(bool quiet) { m_quiet = quiet; }

    PracticePanel* practice() const { return m_practice; }
    StemsPanel* stems() const { return m_stems; }
    wxNotebook* notebook() const { return m_book; }
    bool selectTab(const wxString& name);   // "practice" | "stems"

private:
    void buildMenu();
    void onOpen(wxCommandEvent&);
    void onTimer(wxTimerEvent&);

    wxNotebook* m_book = nullptr;
    PracticePanel* m_practice = nullptr;
    StemsPanel* m_stems = nullptr;
    wxTimer m_timer;
    bool m_quiet = false;
};

} // namespace rm
