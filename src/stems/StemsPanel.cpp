#include "stems/StemsPanel.h"
#include "app/AppContext.h"

#include <wx/button.h>
#include <wx/filename.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace rm {

StemsPanel::StemsPanel(wxWindow* parent) : wxPanel(parent)
{
    auto* s = new wxBoxSizer(wxVERTICAL);
    auto* title = new wxStaticText(this, wxID_ANY, "Stem separation");
    title->SetFont(title->GetFont().Scaled(1.4f).Bold());
    s->Add(title, 0, wxALL, FromDIP(12));
    m_track = new wxStaticText(this, wxID_ANY, "No track loaded.");
    s->Add(m_track, 0, wxLEFT | wxRIGHT, FromDIP(12));
    s->Add(new wxStaticText(this, wxID_ANY,
               "Splits the song into drums / bass / vocals / other with Demucs (htdemucs_ft, CPU), once per song,\n"
               "then lets you mute, solo and rebalance each stem while practising. (Not implemented yet.)"),
           0, wxALL, FromDIP(12));
    m_separate = new wxButton(this, wxID_ANY, "Separate stems");
    m_separate->Disable();
    s->Add(m_separate, 0, wxLEFT, FromDIP(12));
    SetSizer(s);
    AppContext::Get().addTrackListener([this](const AudioDataPtr& a, const std::string& p) { onTrack(a, p); });
}

void StemsPanel::onTrack(const AudioDataPtr& audio, const std::string& path)
{
    if (!audio) { m_track->SetLabel("No track loaded."); return; }
    m_track->SetLabel(wxString::Format("Track: %s  (%.1f s)", wxFileName(wxString::FromUTF8(path)).GetFullName(),
                                       audio->durationSeconds()));
    Layout();
}

} // namespace rm
