#pragma once
// Speed control widget placed in the Practice tab's transport row.
// Owned by: time-stretch/speed piece. Talks to PlaybackEngine::setSpeed().
#include <wx/panel.h>

class wxSlider;
class wxStaticText;

namespace rm {

class SpeedControl : public wxPanel {
public:
    explicit SpeedControl(wxWindow* parent);
    void setSpeed(double speed);     // updates UI + engine
    double speed() const;
private:
    void onSlider(wxCommandEvent&);
    void updateLabel();
    wxSlider* m_slider = nullptr;
    wxStaticText* m_label = nullptr;
};

} // namespace rm
