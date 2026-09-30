#pragma once
// Loop UI in the Practice tab transport row + glue to the waveform overlay.
// Owned by: loop/region piece.
#include "loop/LoopController.h"

#include <wx/panel.h>

#include <memory>

class wxCheckBox;
class wxStaticText;

namespace rm {

class WaveformPanel;

class LoopControls : public wxPanel {
public:
    LoopControls(wxWindow* parent, WaveformPanel* waveform);
    void setRegion(int64_t a, int64_t b, bool enable);   // frames
    void clear();
    std::shared_ptr<ABLoopController> controller() const { return m_ctrl; }
private:
    void sync();
    std::shared_ptr<ABLoopController> m_ctrl;
    WaveformPanel* m_wave;
    wxCheckBox* m_check = nullptr;
    wxStaticText* m_label = nullptr;
};

} // namespace rm
