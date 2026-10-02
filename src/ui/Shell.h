#pragma once
// App chrome in the RiffMaster style: top bar (brand, tab switcher, song
// badge, actions), bottom transport bar (clock, transport buttons, scrubber,
// speed/pitch slot), the "no song yet" empty state and the keyboard
// shortcuts sheet. Presentation only: everything talks to the app through
// callbacks set by MainFrame. Owned by: polish piece.
#include "ui/Widgets.h"

#include <wx/dialog.h>
#include <wx/panel.h>

#include <functional>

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
    void setTabBadge(int index, const wxString& badge, Rgb colour = pal::accent);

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

    std::function<void()> onPlayPause;
    std::function<void()> onStop;
    std::function<void(double)> onSkip;          // relative seconds
    std::function<void(double)> onSeekFraction;  // 0..1
    std::function<void()> onLoop;

private:
    void onPaint(wxPaintEvent&);
    void fitColumns();
    wxBoxSizer* m_rightSlot;
    wxWindow* m_right = nullptr;
    Clock* m_clock;
    Button *m_stop, *m_back, *m_play, *m_fwd, *m_loop;
    Scrubber* m_scrub;
    bool m_playing = false;
};

// Full-area "start here" view for the Practice tab when no song is loaded.
class EmptyState : public wxWindow {
public:
    explicit EmptyState(wxWindow* parent);
    std::function<void()> onOpen;

private:
    void onPaint(wxPaintEvent&);
    void layoutChildren();
    wxRect m_zone;
    Button* m_open;
};

// Modal sheet listing every keyboard shortcut (F1 / ?).
void ShowShortcuts(wxWindow* parent);

} // namespace rm::ui
