#pragma once
// Main window: top bar (brand, Practice/Stems switcher, song, open), the two
// views in a wxSimplebook, and the shared bottom transport bar (clock,
// transport, scrubber, speed/pitch). Also the menu, drag & drop, global
// keyboard shortcuts and the UI refresh timer. Owned by: app shell (layout and
// chrome restyled by the polish piece).
#include <wx/frame.h>
#include <wx/timer.h>

#include <memory>

class wxSimplebook;
class wxBookCtrlBase;
class wxKeyEvent;
class wxMenu;

namespace rm {

class PracticePanel;
class StemsPanel;
class Editor;
class EditController;
class SpeedControl;
class CountInControls;
class SongLibrary;
class LibraryPanel;
namespace ui { class TopBar; class TransportBar; }

class MainFrame : public wxFrame {
public:
    MainFrame();
    ~MainFrame() override;

    // Open a song (through the song list: a song already in it is switched to, in memory when it
    // was shown this session; a new one is decoded synchronously and added). On failure shows a
    // message box (unless quiet) and returns false.
    bool loadFile(const wxString& path);
    void showLoading(const wxString& title);   // top bar "Loading..." while a song decodes
    SongLibrary* library() const { return m_library.get(); }
    LibraryPanel* songList() const { return m_songList; }
    void showSongList(bool show);              // expanded / collapsed rail
    bool songListShown() const;
    wxMenu* recentMenu() const { return m_recentMenu; }
    void rebuildRecentMenu();
    void setQuiet(bool quiet);

    PracticePanel* practice() const { return m_practice; }
    StemsPanel* stems() const { return m_stems; }
    CountInControls* countIn() const { return m_countIn.get(); }
    Editor* editor() const { return m_editor; }            // waveform editing (edit piece)
    EditController* editUi() const { return m_editUi; }
    void refreshSongInfo() { updateSongInfo(); }
    wxBookCtrlBase* notebook() const;
    bool selectTab(const wxString& name);   // "practice" | "stems"
    void selectTab(int index);

    void togglePlay();
    void stop();
    void showShortcuts();

private:
    void buildMenu();
    void onOpen(wxCommandEvent&);
    void onTimer(wxTimerEvent&);
    void onCharHook(wxKeyEvent& e);
    void updateSongInfo();

    ui::TopBar* m_top = nullptr;
    ui::TransportBar* m_transport = nullptr;
    wxSimplebook* m_book = nullptr;
    PracticePanel* m_practice = nullptr;
    StemsPanel* m_stems = nullptr;
    SpeedControl* m_speed = nullptr;
    std::unique_ptr<CountInControls> m_countIn;
    Editor* m_editor = nullptr;
    EditController* m_editUi = nullptr;
    std::unique_ptr<SongLibrary> m_library;
    LibraryPanel* m_songList = nullptr;
    wxMenu* m_recentMenu = nullptr;
    wxMenu* m_viewMenu = nullptr;
    void syncViewMenu();
    void updateAutoRail();
    bool m_autoRailSuppressed = false;
    unsigned m_ticks = 0;
    wxTimer m_timer;
    bool m_quiet = false;
    bool m_metaHasTempo = false;
};

} // namespace rm
