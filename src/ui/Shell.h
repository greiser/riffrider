#pragma once
// App chrome in the RiffRider style: top bar (brand, tab switcher, song
// badge, actions), bottom transport bar (clock, transport buttons, scrubber,
// speed/pitch slot), the "no song yet" empty state and the keyboard
// shortcuts sheet. Presentation only: everything talks to the app through
// callbacks set by MainFrame. Owned by: polish piece.
#include "ui/Widgets.h"

#include <wx/dialog.h>
#include <wx/panel.h>
#include <wx/sizer.h>

#include <functional>
#include <utility>
#include <vector>

namespace rm::ui {

class SongBadge;
class Clock;
class Scrubber;

class TopBar : public wxPanel {
public:
    explicit TopBar(wxWindow* parent);

    void setSong(const wxString& title, const wxString& meta);   // empty title = no song
    void setTab(int index);
    int tab() const;
    // Status pill on a tab ("34%" while separating, "6" stems ready); empty = none.
    void setTabBadge(int index, const wxString& badge, Rgb color = pal::accent);
    // Round 8: an extra control (a child of this bar) left of the shortcuts button (the right column's toggle).
    void insertAction(wxWindow* w);
    // Round 8 focus mode: the song shown (CLI / report) and a short highlight of the badge after a switch
    // (with the song list hidden, the badge is where the player sees which song is now loaded).
    wxString songTitle() const;
    wxWindow* songBadge() const;
    wxWindow* tabSwitcher() const;   // round 13 (startup report): the Practice / Stems switcher
    void flashSong();

    std::function<void(int)> onTab;
    std::function<void()> onOpen;
    std::function<void()> onShortcuts;

private:
    void onPaint(wxPaintEvent&);
    Segmented* m_tabs;
    SongBadge* m_song;
    Button* m_open;
    Button* m_keys;
};

class TransportBar : public wxPanel {
public:
    explicit TransportBar(wxWindow* parent);

    // The right-hand slot (speed / pitch controls are hosted here).
    void setRightControl(wxWindow* w);
    // ~30 Hz refresh.
    void update(bool hasTrack, bool playing, double posSec, double lenSec, bool loopOn, bool loopAvailable);
    // Round 9 loop-feel i4: the Loop button's tip says what a click does now (set on every refresh; changed in place).
    void setLoopTip(const wxString& tip);

    std::function<void()> onPlayPause;
    std::function<void()> onStop;
    std::function<void(double)> onSkip;          // relative seconds
    std::function<void(double)> onSeekFraction;  // 0..1
    std::function<void()> onLoop;

    // Count-in toggle (metronome) + its settings chevron (count-in piece).
    // `label` is the length ("1 bar") or, while counting, the countdown ("2 / 4").
    void setCountIn(bool on, bool counting, const wxString& label, const wxString& tip);
    wxWindow* countInButton() const;
    // Round 8 focus mode (CLI / report): "play", "stop", "loop", "back", "forward", "clock", "scrubber",
    // "count-in", "speed" (the right slot); null for an unknown name.
    wxWindow* control(const wxString& name) const;
    // Round 8 focus i2 (report): the width the bar's contents need now (<= the bar's width when everything fits),
    // the count-in button's label as shown and whether its settings arrow is shown.
    int contentMinWidth() const;
    wxString countInLabelShown() const { return ciShown(); }
    bool countInArrowShown() const;
    std::function<void()> onCountIn;
    std::function<void(wxWindow* anchor)> onCountInMenu;

private:
    void onPaint(wxPaintEvent&);
    void fitColumns();
    wxBoxSizer* m_rightSlot;
    wxWindow* m_right = nullptr;
    Clock* m_clock;
    Button *m_stop, *m_back, *m_play, *m_fwd, *m_loop;
    Button *m_countIn = nullptr, *m_countInMenu = nullptr;
    wxBoxSizer* m_buttons = nullptr;
    std::vector<std::pair<wxSizerItem*, bool>> m_gaps;   // spacers between the transport buttons (large?)
    bool m_ciCompact = false;
    bool m_ciCounting = false;
    wxString m_ciLabel = "1 bar";
    wxString ciShown() const;
    Scrubber* m_scrub;
    bool m_playing = false;
};

// Full-area "start here" view for the Practice tab when no song is loaded.
class EmptyState : public wxWindow {
public:
    explicit EmptyState(wxWindow* parent);
    std::function<void()> onOpen;
    // Round 13 (startup): a message above the drop zone, e.g. the song open last time could not be found; empty = none.
    void setNotice(const wxString& title, const wxString& detail = {});
    wxString notice() const { return m_noticeTitle; }

private:
    void onPaint(wxPaintEvent&);
    void layoutChildren();
    wxRect m_zone;
    wxString m_noticeTitle, m_noticeDetail;
    Button* m_open;
};

// Modal sheet listing every keyboard shortcut (F1 / ?).
void ShowShortcuts(wxWindow* parent);

} // namespace rm::ui
