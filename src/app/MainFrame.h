#pragma once
// Main window: top bar (brand, Practice/Stems switcher, song, open), the two
// views in a wxSimplebook, and the shared bottom transport bar (clock,
// transport, scrubber, speed/pitch). Also the menu, drag & drop, global
// keyboard shortcuts and the UI refresh timer. Owned by: app shell (layout and
// chrome restyled by the polish piece).
#include <wx/frame.h>
#include <wx/timer.h>

#include <memory>
#include <string>
#include <vector>

class wxSimplebook;
class wxBookCtrlBase;
class wxKeyEvent;
class wxMenu;
class wxPanel;
class wxBoxSizer;

namespace rm {

class PracticePanel;
class StemsPanel;
class Editor;
class EditController;
class SpeedControl;
class CountInControls;
class SongLibrary;
class LibraryPanel;
namespace ui { class TopBar; class TransportBar; class EdgeStrip; class Button; }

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
    void showSongList(bool show);              // expanded / collapsed rail (focus mode: brought back / put away)
    bool songListShown() const;

    // Round 8 focus mode (F11, View > Focus Mode, the top bar's Focus button): the song list, the right column,
    // the tool row and the waveform's status strip are put away, a slim edge strip at the left stands in for
    // them (each piece can be brought back alone), the top bar (the song) and the transport stay. The same toggle
    // brings back exactly the layout from before; the choice itself is kept in the settings store (/layout/focus).
    enum EdgeItem { Edge_Exit = 1, Edge_Songs, Edge_Loop, Edge_Tools, Edge_View };
    void setFocusMode(bool on, bool persist = true);
    bool focusMode() const { return m_focus; }
    ui::EdgeStrip* edgeStrip() const { return m_edge; }
    ui::TopBar* topBar() const { return m_top; }
    ui::TransportBar* transport() const { return m_transport; }
    wxWindow* focusToggle() const;             // the top bar's Focus button (CLI clicks it)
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

    // Round 13: takes the song-switch curtain (app/Overlay.h) down once every event queued by the switch has run and
    // the window has painted all of it.
    void liftCurtainWhenIdle();
    // Round 13: what the 30 Hz refresh timer does (transport, top bar badges, song info, guitar focus strip), now.
    void refreshNow();

private:
    bool m_liftPending = false;
    int m_liftIdles = 0;
    wxString m_heldTitle;
    std::vector<std::string> m_recentBuilt{"?"};   // the recent list the Open Recent menu shows
    bool m_recentDirty = false, m_menuOpen = false;
    long long m_liftDeadlineMs = 0;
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
    void syncFocusUi();
    void onEdgeClick(int id);
    void keepKeyboardFocus();   // the keyboard focus never stays on a control that was put away
    void updateAutoRail();
    bool m_autoRailSuppressed = false;
    wxPanel* m_root = nullptr;
    wxBoxSizer* m_mid = nullptr;
    ui::EdgeStrip* m_edge = nullptr;
    ui::Button* m_focusBtn = nullptr;
    bool m_focus = false;
    bool m_peekList = false;        // focus mode: the song list brought back
    bool m_peekExpanded = false;    // ... and expanded from the rail for that (put back on the way out)
    int m_preFocusListWidthDip = 0; // the song list's width in the normal layout (put back on the way out)
    unsigned m_ticks = 0;
    wxTimer m_timer;
    bool m_quiet = false;
    bool m_metaHasTempo = false;
};

} // namespace rm
