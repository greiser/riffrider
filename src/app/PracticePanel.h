#pragma once
// "Practice" view: one tool row (edit toolbar + the guitar focus strip), then the
// bar/section lane + waveform with the loop side panel at the right (LOOP RANGE
// card = the one place the loop range is shown and edited, Sections, trainer,
// tempo); an empty state ("drop a
// song") until a song is loaded. Transport, clock and speed/pitch live in the
// frame's shared transport bar. Owned by: app shell (layout restyled by the
// polish piece). Hosts widgets owned by the waveform, stretch and loop pieces;
// exposes them for CLI hooks.
//
// Guitar focus strip (polish): once the song's stems exist, the Practice tab
// gets the same Full mix / Guitar only / Play along toggle as the Stems tab
// (G on either tab), and with Guitar only the waveform shows the guitar stem
// itself, so the picking you hear is the picking you see. Before that it is a
// one-click way to the Stems tab ("Split into stems", or the live separation
// progress).
#include "audio/AudioTypes.h"

#include <wx/panel.h>
#include <wx/sizer.h>

#include <functional>
#include <string>

namespace rm {

class WaveformPanel;
class SpeedControl;
class LoopControls;
class StemsPanel;
namespace ui { class EmptyState; class Segmented; class Button; class Caption; }
namespace isolate { class IsolatePanel; }

class PracticePanel : public wxPanel {
public:
    explicit PracticePanel(wxWindow* parent);

    WaveformPanel* waveform() const { return m_wave; }
    SpeedControl* speedControl() const { return m_speed; }
    LoopControls* loopControls() const { return m_loop; }
    void setSpeedControl(SpeedControl* s) { m_speed = s; }   // lives in the frame's transport bar
    void setStems(StemsPanel* s);                             // the Stems tab (guitar focus strip, Isolate's guitar stem)
    // Edit piece: its toolbar is the left part of the top tool row, above the lane + waveform.
    void setEditBar(wxWindow* bar);
    wxWindow* editBar() const { return m_editBar; }

    // Isolate piece: the "Isolate solo" panel under the waveform (frequency handles over a live spectrum).
    isolate::IsolatePanel* isolate() const { return m_isoPanel; }
    void showIsolate(bool show);                             // opening switches it on, closing switches it off
    bool isolateShown() const;
    void toggleIsolate() { showIsolate(!isolateShown()); }

    // Round 8: the right column (LOOP RANGE card, Sections, trainer, tempo) is hidden on a fresh
    // install and opens on request (its toggle in the tool row, View menu, Ctrl+R); the choice is
    // kept in the settings store. Hidden, the waveform takes the width; the loop lane above the
    // waveform, the transport's loop button and every loop key keep working.
    bool sideColumnShown() const { return m_sideShown; }   // the normal layout's choice (kept through focus mode)
    void showSideColumn(bool show, bool persist = true);   // in focus mode: shown for now, the normal choice untouched
    bool sideColumnVisible() const { return m_focusMode ? m_peekSide : m_sideShown; }

    // Round 8 focus mode: the tool row (edit toolbar, Isolate solo, guitar focus strip / Split into stems), the
    // right column and the waveform's status strip (Selection/View table, Level, readouts, view and zoom buttons)
    // are hidden and the margins shrink, so the lane + waveform take the tab. Each piece can be brought back on
    // its own while in focus mode; leaving it shows exactly the normal layout again (nothing here is persisted).
    void setFocusMode(bool on);
    bool focusMode() const { return m_focusMode; }
    void showTools(bool show);              // focus mode only
    void showViewControls(bool show);       // focus mode only
    bool toolsVisible() const { return !m_focusMode || m_peekTools; }
    bool viewControlsVisible() const { return !m_focusMode || m_peekView; }
    std::function<void()> onFocusPiecesChanged;   // a piece was brought back / hidden in focus mode
    std::function<void(bool)> onSideColumnChanged;
    std::function<void()> onIsolateShown;  // the Isolate panel opened or closed (the frame may change the song list)
    // round 10 iteration 2: the guitar focus strip changed what it shows (the stems arrived or went): the tool row needs
    // another width, so the frame weighs the song list's rail again (the i1 verifier: with the stems loading after the
    // Isolate panel opened at 1280x720 the strip took a row of its own and the waveform got 53 px high)
    std::function<void()> onToolRowChanged;
    wxWindow* sideToggle() const;          // its toggle in the top bar (CLI clicks it)
    void setSideToggle(ui::Button* b);
    int toolRowNeed() const;               // width the tool row needs to keep the guitar focus strip in it

    void togglePlay();
    void stop();
    void tick();     // ~30 Hz UI refresh (playhead, guitar focus strip)
    bool waveShowsGuitar() const { return m_waveGuitar; }

    // Round 13 (startup): the "no song" view (its notice says why a song could not be reopened) and the guitar focus
    // strip (an in-place area of the startup report).
    ui::EmptyState* emptyState() const { return m_empty; }
    wxWindow* focusStrip() const { return m_focusStrip; }
    // Round 13: the song list's "stems" marker for path (the song about to open): while its stems are looked up the
    // tool row already gives the guitar focus toggle its place when it says so (no layout change when they are found).
    void setStemsHint(const std::string& path, bool has) { m_stemsHintPath = path; m_stemsHint = has; }

    std::function<void()> onOpenRequest;   // empty state's "Open audio file"
    std::function<void()> onShowStems;     // "Split into stems": go to the Stems tab

private:
    void showEmpty(bool empty);
    void fitIsolate();                                       // Isolate panel height / compact layout for this size
    void updateFocusStrip();
    void placeFocusStrip();
    void showWaveOf(const AudioDataPtr& audio, bool guitar);
    void applySideVisible();
    void applyFocusLayout();
    void syncStripShown();

    WaveformPanel* m_wave = nullptr;
    SpeedControl* m_speed = nullptr;
    LoopControls* m_loop = nullptr;
    StemsPanel* m_stems = nullptr;
    ui::EmptyState* m_empty = nullptr;
    wxSizer* m_content = nullptr;
    wxBoxSizer* m_waveCol = nullptr;
    wxWindow* m_editBar = nullptr;

    wxPanel* m_focusStrip = nullptr;
    wxBoxSizer* m_topRow = nullptr;
    wxBoxSizer* m_sideCol = nullptr;
    wxBoxSizer* m_body = nullptr;
    wxBoxSizer* m_stripRow = nullptr;       // the focus strip's own row when it fits neither place
    int m_stripWhere = 0;                   // 0 = tool row, 1 = top of the side column, 2 = own row
    bool m_sideShown = false;
    bool m_focusMode = false, m_peekSide = false, m_peekTools = false, m_peekView = false;
    wxSizerItem* m_topItem = nullptr;       // the tool row in m_content
    wxSizerItem* m_topGap = nullptr;        // the gap under it
    wxSizerItem* m_bodyItem = nullptr;      // lane + waveform + right column
    ui::Button* m_sideBtn = nullptr;
    ui::Caption* m_focusCaption = nullptr;
    ui::Segmented* m_focus = nullptr;
    ui::Button* m_isolate = nullptr;
    isolate::IsolatePanel* m_isoPanel = nullptr;
    ui::Button* m_isoBtn = nullptr;
    bool m_isoWanted = false;
    AudioDataPtr m_track;
    std::string m_stemsHintPath;
    bool m_stemsHint = false;
    bool m_waveGuitar = false;
    std::string m_shownFocus = "?";
    int m_shownState = -1;
    wxString m_shownIsolate;
    bool m_shownIsoOwns = false;   // round 10: the Isolate panel's separation control stands in for the tool row's
};

} // namespace rm
