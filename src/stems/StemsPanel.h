#pragma once
// "Stems" tab. Owned by: stems piece (separation, per-song cache, stem mixer).
// Placeholder UI for now. The stem mixer should be an IAudioSource handed to
// AppContext::Get().engine().setSource(...) so speed/loop apply to stems too.
#include "audio/AudioTypes.h"

#include <wx/panel.h>

class wxStaticText;
class wxButton;

namespace rm {

class StemsPanel : public wxPanel {
public:
    explicit StemsPanel(wxWindow* parent);
private:
    void onTrack(const AudioDataPtr& audio, const std::string& path);
    wxStaticText* m_track = nullptr;
    wxButton* m_separate = nullptr;
};

} // namespace rm
