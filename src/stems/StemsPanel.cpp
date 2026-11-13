#include "stems/StemsPanel.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "loop/LoopControls.h"
#include "audio/AudioDecoder.h"
#include "stems/StemExportDialog.h"
#include "stems/StemMixerView.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Recipe.h"
#include "ui/Widgets.h"

#include <wx/app.h>
#include <wx/button.h>
#include <wx/menu.h>
#include <wx/filename.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace rm {
namespace {

const wxColour kPanelBg = ui::C(ui::pal::bg0);
const wxColour kDim = ui::C(ui::pal::text3);

wxString W(const std::string& s) { return wxString::FromUTF8(s); }

wxString Duration(double s)
{
    if (s < 0) return "?";
    const int t = int(s + 0.5);
    if (t >= 3600) return wxString::Format("%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    return wxString::Format("%d:%02d", t / 60, t % 60);
}

wxString Friendly(double s)
{
    if (s < 90) return wxString::Format("%d seconds", std::max(5, int(std::round(s / 5) * 5)));
    return wxString::Format("%d minutes", int(std::round(s / 60)));
}

int DisplayRank(const std::string& n)
{
    static const char* order[] = {"guitar", "vocals", "drums", "bass", "piano", "other"};   // guitar first: our user plays guitar
    for (int i = 0; i < 6; ++i) if (n == order[i]) return i;
    return 6;
}

std::vector<std::string> DisplayOrder(std::vector<std::string> v)
{
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return DisplayRank(a) < DisplayRank(b); });
    return v;
}

// True when a stem holds nothing worth showing: its loudest second stays below -60 dBFS RMS.
// A stem the model found nothing for (no piano in a rock song) is near digital silence
// (-85 to -120 dBFS); every stem with real content in the eval corpus peaks above -56 dBFS.
// Hiding it loses nothing: the mixer plays mix - sum(stems) as the residual, so its few
// leftover samples stay in the song.
bool IsSilentStem(const AudioData& a)
{
    constexpr double kFloor = 1e-6;   // -60 dBFS, as mean square
    const size_t ch = size_t(std::max(1, a.channels));
    const size_t win = size_t(std::max(1, a.sampleRate)) * ch;
    const size_t n = a.samples.size();
    for (size_t i = 0; i < n; i += win) {
        const size_t e = std::min(n, i + win);
        double sum = 0;
        for (size_t k = i; k < e; ++k) sum += double(a.samples[k]) * a.samples[k];
        if (sum / double(e - i) >= kFloor) return false;
    }
    return true;
}

// Lag L (frames) such that track[n + L] ~= mix[n]; 0 when the decodes agree.
int64_t FindOffset(const AudioData& track, const AudioData& mix)
{
    const int64_t n = std::min(track.frames(), mix.frames());
    constexpr int kWin = 32768, kMaxLag = 4096;
    if (n < kWin + 2 * kMaxLag) return 0;
    auto mono = [](const AudioData& a, int64_t f) { return a.samples[size_t(2 * f)] + a.samples[size_t(2 * f + 1)]; };
    // loudest window in the first minute
    const int64_t limit = std::min<int64_t>(n - kWin - kMaxLag, int64_t(60) * mix.sampleRate);
    int64_t best = kMaxLag;
    double bestE = -1;
    for (int64_t s = kMaxLag; s < limit; s += kWin / 2) {
        double e = 0;
        for (int k = 0; k < kWin; k += 4) { const float v = mono(mix, s + k); e += double(v) * v; }
        if (e > bestE) { bestE = e; best = s; }
    }
    std::vector<float> m(kWin), t(kWin + 2 * kMaxLag);
    double em = 0;
    for (int k = 0; k < kWin; ++k) { m[size_t(k)] = mono(mix, best + k); em += double(m[size_t(k)]) * m[size_t(k)]; }
    for (int k = 0; k < kWin + 2 * kMaxLag; ++k) t[size_t(k)] = mono(track, best - kMaxLag + k);
    if (em <= 1e-9) return 0;
    auto corr = [&](int lag) {
        double c = 0, et = 0;
        const float* tp = t.data() + kMaxLag + lag;
        for (int k = 0; k < kWin; ++k) { c += double(m[size_t(k)]) * tp[k]; et += double(tp[k]) * tp[k]; }
        return et > 1e-9 ? c / std::sqrt(em * et) : 0.0;
    };
    const double c0 = corr(0);
    if (c0 > 0.9999) return 0;
    int bestLag = 0;
    double bestC = c0;
    for (int lag = -kMaxLag; lag <= kMaxLag; ++lag) {
        if (!lag) continue;
        const double c = corr(lag);
        if (c > bestC) { bestC = c; bestLag = lag; }
    }
    return bestC > 0.8 ? bestLag : 0;
}

} // namespace

void StemsPanel::EstimateRange(const std::string& model, int shifts, double songSeconds, double& lo, double& hi,
                               bool& calibrated)
{
    // Work units (MSST chunks x passes) times seconds per unit. Uncalibrated: the reference laptop
    // (Ryzen 7 6800U, 16 threads) measured 20 s per unit alone and 31 s with other work on the machine
    // (round-1 critic run: 19:18 for a 3:52 song), so show that spread instead of one optimistic number.
    const double units = sep::WorkUnits(model, shifts, songSeconds);
    if (auto measured = StemCache::MeasuredSpeed(shifts)) {
        calibrated = true;
        lo = 10.0 + units * *measured * 0.9;
        hi = 10.0 + units * *measured * 1.25;
    } else {
        calibrated = false;
        lo = 10.0 + units * 20.0;
        hi = 10.0 + units * 31.0;
    }
}

wxString StemsPanel::EstimateText(const std::string& model, int shifts, double songSeconds)
{
    double lo = 0, hi = 0;
    bool cal = false;
    EstimateRange(model, shifts, songSeconds, lo, hi, cal);
    wxString t;
    if (hi < 90) t = "under 2 minutes";
    else {
        const int a = std::max(1, int(std::floor(lo / 60))), b = std::max(a + 1, int(std::ceil(hi / 60)));
        t = wxString::Format(wxString::FromUTF8("about %d\xE2\x80\x93%d minutes"), a, b);
    }
    return t + (cal ? " (measured on this computer)" : " (until it has timed one run on this computer)");
}

StemsPanel::StemsPanel(wxWindow* parent) : wxPanel(parent), m_timer(this)
{
    SetBackgroundColour(kPanelBg);
    auto* root = new wxBoxSizer(wxVERTICAL);
    const int pad = FromDIP(10);

    // --- header: title + status | separation options | actions --------------------
    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    auto* titles = new wxBoxSizer(wxVERTICAL);
    m_title = new ui::Caption(this, "Stem mixer", ui::pal::text, ui::Type::Title);
    m_subtitle = new ui::Caption(this, "", ui::pal::text2, ui::Type::Small);
    titles->Add(m_title, 0);
    titles->Add(m_subtitle, 0, wxTOP, FromDIP(2));
    bar->Add(titles, 1, wxALIGN_CENTER_VERTICAL);

    m_focus = new ui::Segmented(this, wxID_ANY, {{"Full mix", ui::Icon::Sliders}, {"Guitar only", ui::Icon::Guitar},
                                                 {"Play along", ui::Icon::Guitar}});
    m_focus->SetToolTip("Guitar only: hear just the guitar part to learn it.  Play along: everything except the "
                        "guitar, so you play the part yourself.  (G cycles these on the Stems tab)");
    m_qualityBtn = new ui::Button(this, wxID_ANY, "Standard", ui::Icon::Sparkle, ui::Button::Kind::Secondary);
    m_qualityBtn->setDropdown(true);
    m_qualityBtn->SetToolTip("Separation quality and the hardware it runs on");
    m_export = new ui::Button(this, wxID_ANY, "Export", ui::Icon::Upload, ui::Button::Kind::Secondary);
    m_export->SetToolTip("Export stems: pick stems, one file each or combined into one file, whole song or loop, "
                         "at the practice speed if you like (WAV, FLAC, MP3)");
    m_separate = new ui::Button(this, wxID_ANY, "Separate stems", ui::Icon::Wand, ui::Button::Kind::Primary);
    m_cancel = new ui::Button(this, wxID_ANY, "Cancel", ui::Icon::Close, ui::Button::Kind::Secondary);
    m_delete = new ui::Button(this, wxID_ANY, "", ui::Icon::Trash, ui::Button::Kind::Ghost);
    m_delete->SetToolTip("Delete this song's cached stems");
    bar->Add(m_focus, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
    bar->Add(m_qualityBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
    bar->Add(m_export, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
    bar->Add(m_separate, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
    bar->Add(m_cancel, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    bar->Add(m_delete, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    root->Add(bar, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(16));
    root->AddSpacer(FromDIP(8));

    // --- loop row: exact A / B times for the phrase being learned ------------------
    {
        auto* row = new wxPanel(this);
        row->SetBackgroundColour(kPanelBg);
        auto* rs = new wxBoxSizer(wxHORIZONTAL);
        auto field = [&](const wxString& tip) {
            auto* t = new wxTextCtrl(row, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(84), -1),
                                     wxTE_PROCESS_ENTER | wxTE_CENTRE | wxBORDER_SIMPLE);
            t->SetBackgroundColour(ui::C(ui::pal::bg2));
            t->SetForegroundColour(ui::C(ui::pal::loop));
            t->SetFont(ui::Font(ui::Type::BodyStrong));
            t->SetToolTip(tip);
            return t;
        };
        auto* cap = new ui::Caption(row, "LOOP", ui::pal::loop);
        m_loopStart = field("Loop start (A). Type an exact time - 1:02.35, 62.35 or 1:02 - and press Enter.");
        m_loopEnd = field("Loop end (B). Type an exact time and press Enter.");
        auto* arrow = new ui::Caption(row, wxString::FromUTF8("\xE2\x86\x92"), ui::pal::text3, ui::Type::Body);
        m_loopSetA = new ui::Button(row, wxID_ANY, "A at playhead", ui::Icon::None, ui::Button::Kind::Ghost);
        m_loopSetB = new ui::Button(row, wxID_ANY, "B at playhead", ui::Icon::None, ui::Button::Kind::Ghost);
        m_loopSetA->SetToolTip("Start the loop where the playhead is");
        m_loopSetB->SetToolTip("End the loop where the playhead is");
        m_loopToggle = new ui::Button(row, wxID_ANY, "Loop", ui::Icon::Loop, ui::Button::Kind::Toggle);
        m_loopToggle->setAccent(ui::C(ui::pal::loop));
        m_loopToggle->SetToolTip("Loop on / off (also the loop button in the transport bar)");
        m_loopZoom = new ui::Button(row, wxID_ANY, "Zoom to loop", ui::Icon::Wave, ui::Button::Kind::Toggle);
        m_loopZoom->setAccent(ui::C(ui::pal::loop));
        m_loopZoom->SetToolTip("Show just the looped phrase (plus a little either side) on every stem lane, "
                               "so you can see each pick attack. Z toggles it on the Stems tab.");
        m_loopClear = new ui::Button(row, wxID_ANY, "", ui::Icon::Close, ui::Button::Kind::Ghost);
        m_loopClear->SetToolTip("Clear the loop");
        m_loopInfo = new ui::Caption(row, "", ui::pal::text3, ui::Type::Small);
        for (ui::Button* b : {m_loopSetA, m_loopSetB, m_loopToggle, m_loopZoom, m_loopClear}) b->setHeight(FromDIP(28));
        rs->Add(cap, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
        rs->Add(m_loopStart, 0, wxALIGN_CENTER_VERTICAL);
        rs->Add(arrow, 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(6));
        rs->Add(m_loopEnd, 0, wxALIGN_CENTER_VERTICAL);
        rs->Add(m_loopInfo, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
        rs->AddStretchSpacer(1);
        rs->Add(m_loopSetA, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        rs->Add(m_loopSetB, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        rs->Add(m_loopZoom, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
        rs->Add(m_loopToggle, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        rs->Add(m_loopClear, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
        row->SetSizer(rs);
        m_loopRow = row;
        root->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(16) - FromDIP(8));
        for (wxTextCtrl* t : {m_loopStart, m_loopEnd}) {
            t->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { applyLoopFields(); });
            t->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { e.Skip(); CallAfter([this] { applyLoopFields(); }); });
            // Focus only by clicking a field: the page must not open with the caret in a time field (it would
            // swallow the G / Z keys and show a selected time).
            t->Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) { m_fieldClicked = true; e.Skip(); });
            t->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
                e.Skip();
                if (!m_fieldClicked) CallAfter([this] { m_view->SetFocus(); });
                m_fieldClicked = false;
            });
            t->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
                if (e.GetKeyCode() == WXK_ESCAPE) { syncLoopRow(true); m_view->SetFocus(); } else e.Skip();
            });
        }
        m_loopSetA->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setLoopEdgeAtPlayhead(false); });
        m_loopSetB->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setLoopEdgeAtPlayhead(true); });
        m_loopToggle->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (LoopControls* lc = loopControls()) lc->setEnabled(!lc->enabled());
            syncLoopRow(true);
        });
        m_loopZoom->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setZoomToLoop(!m_view->zoomToLoop()); });
        m_loopClear->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (LoopControls* lc = loopControls()) lc->clear();
            syncLoopRow(true);
        });
    }

    m_view = new StemMixerView(this);
    root->Add(m_view, 1, wxEXPAND);

    m_info = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    m_info->SetForegroundColour(kDim);
    m_info->SetFont(ui::Font(ui::Type::Small));
    root->Add(m_info, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(16));
    SetSizer(root);

    // --- behavior --------------------------------------------------------------
    m_separate->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { startSeparation(m_phase == Phase::Failed); });
    m_cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { cancelSeparation(); });
    m_export->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showExportDialog(); });
    m_delete->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { deleteCachedStems(); });
    m_focus->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) {
        static const char* ids[] = {"full", "guitar-only", "no-guitar"};
        setFocus(ids[std::clamp(m_focus->GetSelection(), 0, 2)]);
    });
    m_qualityBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showQualityMenu(); });
    m_view->onAction = [this] {
        if (m_phase == Phase::NoTrack) { if (onOpenRequest) onOpenRequest(); return; }
        startSeparation(m_phase == Phase::Failed);
    };
    m_view->onSeek = [](int64_t f) { AppContext::Get().engine().seek(f); };
    m_view->onMixChanged = [this] { updateUi(); };
    m_view->onLoopDrag = [this](int64_t a, int64_t b, bool final) {
        LoopControls* lc = loopControls();
        if (!lc) return;
        lc->setRegion(a, b, b > a);
        if (final) {
            lc->commit();
            auto& e = AppContext::Get().engine();
            if (e.position() < a || e.position() > b) e.seek(a);
        }
        syncLoopRow(true);
    };
    m_view->snapFrame = [this](int64_t f, int64_t tol) { return snapToBeat(f, tol); };
    m_job.onProgress = [this] { if (m_phase == Phase::Separating) tick(); };
    m_job.onFinished = [this](SeparationJob::State s) { onJobFinished(s); };

    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { tick(); });
    // G on the Stems tab: guitar only -> play along (no guitar) -> full mix.
    if (wxWindow* top = wxGetTopLevelParent(parent)) {
        // Stop the 30 Hz playhead repaint as soon as the window closes: while playing, the
        // timer + full lane repaints kept the message queue from ever going idle, so the
        // frame (deleted at idle time) never went away and the process hung on exit.
        top->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) { m_timer.Stop(); e.Skip(); });
        top->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            const int k = e.GetKeyCode();
            if ((k == 'G' || k == 'g' || k == 'Z' || k == 'z') && !e.HasAnyModifiers() && IsShownOnScreen() && m_mixer &&
                m_phase == Phase::Ready) {
                wxWindow* f = wxWindow::FindFocus();
                if (!f || !(f->IsKindOf(wxCLASSINFO(wxTextCtrl)) || f->IsKindOf(wxCLASSINFO(wxSpinCtrl)))) {
                    if (k == 'Z' || k == 'z') setZoomToLoop(!m_view->zoomToLoop());
                    else cycleFocus();
                    return;
                }
            }
            e.Skip();
        });
    }
    m_timer.Start(33);
    AppContext::Get().addTrackListener([this](const AudioDataPtr& a, const std::string& p) { onTrack(a, p); });
    AppContext::Get().addEditListener([this](const AudioDataPtr& a, const AppContext::TrackEdit& e) { onAudioEdited(a, e.matchesFile); }, "stems");
    updateUi();
}

void StemsPanel::showExportDialog()
{
    if (m_phase != Phase::Ready || !m_mixer) return;
    StemExportDialog dlg(wxGetTopLevelParent(this), *this);
    dlg.ShowModal();
}

StemsPanel::~StemsPanel()
{
    m_timer.Stop();
    m_alive.reset();
}

bool StemsPanel::busy() const
{
    return m_phase == Phase::Hashing || m_phase == Phase::Separating || m_phase == Phase::Loading || m_pendingSeparate;
}

void StemsPanel::setModel(const std::string& model)
{
    m_model = model;
    updateUi();
}

void StemsPanel::setShifts(int shifts)
{
    m_shifts = std::max(0, shifts);
    updateUi();
}

void StemsPanel::updateOptionLabels()
{
    m_qualityBtn->SetLabel(m_shifts <= 1 ? wxString("Standard") : wxString("Max quality"));
    // The guitar focus toggle mirrors the mixer (which chips, keys or the CLI may also change).
    bool hasGuitar = false;
    if (m_mixer && m_phase == Phase::Ready)
        for (int i = 0; i < m_mixer->stemCount(); ++i) hasGuitar |= m_mixer->name(i) == "guitar";
    m_focus->Show(hasGuitar);
    if (hasGuitar) {
        const std::string p = StemMixerView::ActivePreset(*m_mixer);
        m_focus->SetSelection(p == "guitar-only" ? 1 : p == "no-guitar" ? 2 : p == "full" ? 0 : -1);
    }
}

void StemsPanel::setFocus(const std::string& preset)
{
    if (!m_mixer) return;
    StemMixerView::ApplyPreset(*m_mixer, preset);
    m_view->refreshMixer();
    updateUi();
}

bool StemsPanel::guitarReady() const
{
    if (!m_mixer || m_phase != Phase::Ready) return false;
    for (int i = 0; i < m_mixer->stemCount(); ++i)
        if (m_mixer->name(i) == "guitar") return true;
    return false;
}

std::string StemsPanel::focus() const
{
    if (!guitarReady()) return {};
    const std::string p = StemMixerView::ActivePreset(*m_mixer);
    return p == "full" || p == "guitar-only" || p == "no-guitar" ? p : std::string();
}

void StemsPanel::cycleFocus()
{
    if (!m_mixer) return;
    const std::string p = StemMixerView::ActivePreset(*m_mixer);
    setFocus(p == "guitar-only" ? "no-guitar" : p == "no-guitar" ? "full" : "guitar-only");
}

void StemsPanel::showQualityMenu()
{
    wxMenu m;
    auto* a = m.AppendRadioItem(wxID_ANY, "Standard - BS-RoFormer SW, 6 stems (guitar, vocals, drums, bass, keys, other)");
    auto* b = m.AppendRadioItem(wxID_ANY, "Max quality - adds a second, mirrored pass and a dedicated vocal model (about 4x the time; guitar +0.2 dB)");
    a->Check(m_shifts <= 1);
    b->Check(m_shifts >= 2);
    m.AppendSeparator();
    auto* g = m.AppendRadioItem(wxID_ANY, "Hardware: automatic (fastest for this computer)");
    auto* c = m.AppendRadioItem(wxID_ANY, "Hardware: CPU only");
    auto* q = m.AppendRadioItem(wxID_ANY, "Hardware: GPU + CPU together");
    auto* o = m.AppendRadioItem(wxID_ANY, "Hardware: GPU only (keeps the CPU free)");
    g->Check(m_device == sep::Device::Auto);
    c->Check(m_device == sep::Device::Cpu);
    q->Check(m_device == sep::Device::Both);
    o->Check(m_device == sep::Device::Gpu);
    m.Bind(wxEVT_MENU, [this](wxCommandEvent&) { setShifts(1); }, a->GetId());
    m.Bind(wxEVT_MENU, [this](wxCommandEvent&) { setShifts(2); }, b->GetId());
    m.Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_device = sep::Device::Auto; }, g->GetId());
    m.Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_device = sep::Device::Cpu; }, c->GetId());
    m.Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_device = sep::Device::Both; }, q->GetId());
    m.Bind(wxEVT_MENU, [this](wxCommandEvent&) { m_device = sep::Device::Gpu; }, o->GetId());
    PopupMenu(&m, m_qualityBtn->GetPosition() + wxPoint(0, m_qualityBtn->GetSize().y + FromDIP(4)));
}

std::vector<std::string> StemsPanel::expectedStems() const
{
    if (m_phase == Phase::Separating && !m_job.sources().empty()) return DisplayOrder(m_job.sources());
    const std::string model = m_phase == Phase::Separating ? m_job.request().model : m_model;
    if (const auto* spec = sep::FindModel(model)) return DisplayOrder(spec->stems);
    return DisplayOrder({"guitar", "vocals", "drums", "bass", "piano", "other"});
}

// ---------------------------------------------------------------------------
// Track -> hash -> cache

void StemsPanel::onAudioEdited(const AudioDataPtr& audio, bool matchesFile)
{
    if (!audio) return;
    if (matchesFile && !m_path.empty()) {
        if (m_stale) Log("stems: the audio matches the file again (edits undone); looking up its stems");
        onTrack(audio, m_path);
        return;
    }
    bool hadStems = m_stale || m_mixer || m_set || m_phase == Phase::Ready || m_phase == Phase::Loading ||
                          (m_phase == Phase::Separating && m_job.running());
    // Edited before the file was identified: whether it had stems is checked in the background below.
    const bool checkFile = !hadStems && m_phase == Phase::Hashing && !m_path.empty() && m_fileHash.empty();
    if (!hadStems && !m_fileHash.empty()) hadStems = !StemCache::Find(m_fileHash, m_model).empty();
    ++m_gen;
    m_pendingSeparate = false;
    // AppContext already pointed the engine at the edited audio. The stems (hundreds of MB) are freed
    // off the UI thread so the edit itself stays instant.
    if (m_mixer || m_set || !m_peaks.empty()) {
        std::thread([m = std::move(m_mixer), s = std::move(m_set), p = std::move(m_peaks)]() mutable {
            m.reset();
            s.reset();
            p.clear();
        }).detach();
        m_mixer.reset();
        m_set.reset();
        m_peaks.clear();
        m_hiddenStems.clear();
    }
    m_track = audio;
    m_hash.clear();
    m_error.clear();
    if (hadStems && !m_stale) Log("stems: STALE - the stems were split from the audio before the edit; offering to re-split");
    m_stale = hadStems;
    if (m_path.empty()) { m_phase = Phase::Failed; m_error = "This track has no file on disk to separate."; updateUi(); return; }
    m_phase = Phase::Hashing;
    // The (hidden) Stems tab redraws after the edit has landed, not during it.
    CallAfter([this, gen = m_gen] { if (gen == m_gen) updateUi(); });
    // The edited audio has no file of its own yet: identify it by its samples - once the edits pause
    // (a burst of edits hashes only the last version), on a thread that stops when the next edit comes.
    if (m_editHashCancel) m_editHashCancel->store(true);
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    m_editHashCancel = cancel;
    const unsigned gen = m_gen;
    const std::string path = m_path, model = m_model;
    std::weak_ptr<int> alive = m_alive;
    std::thread([this, alive, gen, audio, cancel, checkFile, path, model] {
        // First (at once): did the file on disk have stems? Then the out-of-date notice shows right away,
        // without waiting for the edited audio's own hash below.
        if (checkFile) {
            const std::string fileHash = HashFileSha256(path);
            const bool fileHadStems = !fileHash.empty() && !StemCache::Find(fileHash, model).empty();
            if (wxTheApp) wxTheApp->CallAfter([this, alive, gen, fileHash, fileHadStems] {
                if (alive.expired()) return;
                if (!fileHash.empty() && m_fileHash.empty()) m_fileHash = fileHash;
                if (gen != m_gen || !fileHadStems || m_stale) return;
                m_stale = true;
                Log("stems: STALE - the stems were split from the audio before the edit; offering to re-split");
                updateUi();
            });
        }
        for (int i = 0; i < 40 && !cancel->load(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (cancel->load()) return;
        Sha256Stream sha;
        static const char kTag[] = "riffmaster-edited-audio-v1";   // names-check: legacy (stem cache key: kept so cached splits of edited audio stay valid)
        sha.update(kTag, sizeof kTag);
        const float* p = audio->samples.data();
        const size_t n = audio->samples.size();
        constexpr size_t kChunk = size_t(1) << 20;   // floats (4 MB): stop quickly when superseded
        for (size_t at = 0; at < n; at += kChunk) {
            if (cancel->load()) return;
            sha.update(p + at, std::min(kChunk, n - at) * sizeof(float));
        }
        std::string hash = sha.hex();
        if (wxTheApp) wxTheApp->CallAfter([this, alive, gen, hash] {
            if (alive.expired() || gen != m_gen) return;
            Log("stems: edited audio sha256 %s", hash.c_str());
            onHashed(gen, hash);
        });
    }).detach();
}
void StemsPanel::onTrack(const AudioDataPtr& audio, const std::string& path)
{
    if (m_editHashCancel) m_editHashCancel->store(true);
    ++m_gen;
    m_stale = false;
    m_fileHash.clear();
    m_pendingSeparate = false;
    m_mixer.reset();          // AppContext already pointed the engine at the new track
    m_peaks.clear();
    m_hiddenStems.clear();
    m_set.reset();
    m_track = audio;
    m_path = path;
    m_hash.clear();
    m_error.clear();
    if (!audio) { m_phase = Phase::NoTrack; updateUi(); return; }
    if (path.empty() || !wxFileName::FileExists(W(path))) {
        m_phase = Phase::Failed;
        m_error = "This track has no file on disk to separate.";
        updateUi();
        return;
    }
    m_phase = Phase::Hashing;
    updateUi();
    const unsigned gen = m_gen;
    std::weak_ptr<int> alive = m_alive;
    std::thread([this, alive, gen, path] {
        const auto t0 = std::chrono::steady_clock::now();
        std::string hash = HashFileSha256(path);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (wxTheApp) wxTheApp->CallAfter([this, alive, gen, hash, ms] {
            if (alive.expired()) return;
            Log("stems: sha256 %s (%.0f ms)", hash.c_str(), ms);
            if (gen == m_gen) m_fileHash = hash;
            onHashed(gen, hash);
        });
    }).detach();
}

void StemsPanel::onHashed(unsigned gen, const std::string& hash)
{
    if (gen != m_gen) return;
    // A busy automated run delivers the hash only while the window is already closing: start no loader
    // thread then (it would post its result to an app that no longer exists: a crash at exit).
    if (wxWindow* top = wxGetTopLevelParent(this);
        IsBeingDeleted() || (top && (top->IsBeingDeleted() || (wxTheApp && wxTheApp->IsScheduledForDestruction(top)))))
        return;
    if (hash.empty()) {
        m_phase = Phase::Failed;
        m_error = "Could not read the file to identify it.";
        m_pendingSeparate = false;
        updateUi();
        return;
    }
    m_hash = hash;
    StemCache::CleanupStale(hash);
    if (m_job.running() && m_job.request().hash == hash) {   // still separating this song (reopened)
        m_phase = Phase::Separating;
        m_pendingSeparate = false;
        updateUi();
        return;
    }
    lookupCache();
    if (m_pendingSeparate) {
        m_pendingSeparate = false;
        startSeparation(m_pendingForce);
    }
}

void StemsPanel::lookupCache()
{
    auto sets = StemCache::Find(m_hash, m_model);
    // Only stems made by the native separator: round-1 Demucs stems (htdemucs_*) are not reused.
    sets.erase(std::remove_if(sets.begin(), sets.end(), [](const StemSet& s) { return !sep::FindModel(s.model); }), sets.end());
    const StemSet* pick = nullptr;
    for (const auto& s : sets) if (s.model == m_model && s.shifts == m_shifts) { pick = &s; break; }
    if (!pick && !sets.empty()) pick = &sets.front();
    if (pick) {
        Log("stems: cache hit %s (%s, %zu stems)", pick->dir.c_str(), pick->model.c_str(), pick->sources.size());
        loadStemSet(*pick);
    } else {
        Log("stems: no cached stems for %s", m_hash.c_str());
        m_phase = Phase::NotSeparated;
        updateUi();
    }
}

void StemsPanel::loadStemSet(const StemSet& set)
{
    m_phase = Phase::Loading;
    m_set = set;
    updateUi();
    const unsigned gen = m_gen;
    std::weak_ptr<int> alive = m_alive;
    AudioDataPtr track = m_track;
    std::thread([this, alive, gen, set, track] {
        const auto t0 = std::chrono::steady_clock::now();
        std::string err;
        std::vector<std::string> names = DisplayOrder(set.sources);
        std::vector<AudioDataPtr> stems;
        std::vector<LanePeaks> peaks;
        AudioDataPtr mix;
        auto load = [&](const std::string& path) -> AudioDataPtr {
            DecodeResult r = DecodeAudioFile(path);
            if (!r.audio) err = "could not read " + path + ": " + r.error;
            else if (r.audio->frames() != set.frames) err = "unexpected length in " + path;
            return r.audio;
        };
        mix = load((W(set.dir) + wxFILE_SEP_PATH + "mix.wav").utf8_string());
        std::vector<std::string> shown, silent;
        std::vector<AudioDataPtr> quiet;   // kept only for the case that every stem is silent
        for (const auto& n : names) {
            if (!err.empty()) break;
            AudioDataPtr a = load(set.stemPath(n));
            if (!a) continue;
            if (IsSilentStem(*a)) { silent.push_back(n); quiet.push_back(std::move(a)); continue; }
            peaks.push_back(LanePeaks::Build(*a));
            stems.push_back(std::move(a));
            shown.push_back(n);
        }
        if (err.empty() && stems.empty() && !quiet.empty()) {   // never an empty mixer: show them all
            for (auto& a : quiet) { peaks.push_back(LanePeaks::Build(*a)); stems.push_back(std::move(a)); }
            shown = silent;
            silent.clear();
        }
        names = std::move(shown);
        int64_t offset = 0;
        if (err.empty() && track) offset = FindOffset(*track, *mix);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (wxTheApp) wxTheApp->CallAfter([=, this, stems = std::move(stems), peaks = std::move(peaks)]() mutable {
            if (alive.expired() || gen != m_gen) return;
            if (!err.empty()) {
                Log("stems: load failed: %s", err.c_str());
                m_error = err;
                m_phase = Phase::Failed;
                m_set.reset();
                updateUi();
                return;
            }
            Log("stems: loaded %zu stems from %s in %.0f ms (timeline offset %lld frames)", stems.size(),
                set.dir.c_str(), ms, static_cast<long long>(offset));
            m_hiddenStems = silent;
            if (!silent.empty()) {
                std::string list;
                for (const auto& n : silent) list += (list.empty() ? "" : ", ") + n;
                Log("stems: hidden (no output): %s", list.c_str());
            }
            const int64_t timeline = m_track ? m_track->frames() : mix->frames();
            auto mixer = std::make_shared<StemMixer>(mix, std::move(stems), names, timeline, offset, m_track);
            if (m_phase != Phase::Separating) m_phase = Phase::Ready;   // a forced re-split keeps going
            m_stale = false;                                              // these stems match the audio
            m_peaks = std::move(peaks);
            installMixer(mixer);
            updateUi();
        });
    }).detach();
}

void StemsPanel::installMixer(std::shared_ptr<StemMixer> mixer)
{
    auto& e = AppContext::Get().engine();
    const bool playing = e.isPlaying();
    const int64_t pos = e.position();
    m_mixer = std::move(mixer);
    e.setSource(m_mixer);
    e.seek(pos);
    if (playing) e.play();
}

void StemsPanel::restoreOriginalSource()
{
    auto& e = AppContext::Get().engine();
    if (!m_mixer || e.source() != m_mixer || !m_track) return;
    const bool playing = e.isPlaying();
    const int64_t pos = e.position();
    e.setSource(std::make_shared<BufferSource>(m_track));
    e.seek(pos);
    if (playing) e.play();
}

// ---------------------------------------------------------------------------
// Separation

bool StemsPanel::startSeparation(bool force)
{
    m_error.clear();
    if (!m_track || m_path.empty()) { m_error = "no track loaded"; return false; }
    if (m_phase == Phase::Hashing) { m_pendingSeparate = true; m_pendingForce = force; return true; }
    if (m_hash.empty()) { m_error = "the track could not be identified"; return false; }
    if (m_job.running()) {
        if (m_job.request().hash == m_hash) return true;
        m_error = "already separating another song; cancel it first";
        updateUi();
        return false;
    }
    const std::string dir = StemCache::VariantDir(m_hash, m_model, m_shifts);
    if (!force) {
        if (auto s = StemCache::Read(dir)) {
            if (m_set && m_set->dir == s->dir && m_mixer) return true;   // already loaded
            Log("stems: using cached stems %s (no separation needed)", dir.c_str());
            loadStemSet(*s);
            return true;
        }
    }
    SeparationRequest req;
    req.input = m_path;
    req.audio = m_track;
    req.device = m_device;
    req.hash = m_hash;
    req.model = m_model;
    req.shifts = m_shifts;
    req.jobs = m_jobs;
    req.outDir = dir;
    if (!m_job.start(req)) {
        m_error = m_job.error();
        m_phase = Phase::Failed;
        updateUi();
        return false;
    }
    m_phase = Phase::Separating;
    updateUi();
    return true;
}

void StemsPanel::cancelSeparation()
{
    m_pendingSeparate = false;
    if (m_job.running()) m_job.cancel();
}

void StemsPanel::onJobFinished(SeparationJob::State s)
{
    const SeparationRequest req = m_job.request();
    if (req.hash != m_hash) { updateUi(); return; }   // finished for a song that is no longer loaded
    if (s == SeparationJob::State::Done) {
        if (auto set = StemCache::Read(req.outDir)) { loadStemSet(*set); return; }
        m_error = "separation finished but the stems could not be read from " + req.outDir;
        m_phase = Phase::Failed;
    } else if (s == SeparationJob::State::Canceled) {
        m_phase = m_mixer ? Phase::Ready : Phase::NotSeparated;
    } else {
        m_error = m_job.error();
        m_phase = Phase::Failed;
    }
    updateUi();
}

bool StemsPanel::deleteCachedStems()
{
    if (m_hash.empty()) return false;
    if (m_job.running() && m_job.request().hash == m_hash) m_job.cancel();
    ++m_gen;                  // drop any stem load still in flight
    restoreOriginalSource();
    m_mixer.reset();
    m_peaks.clear();
    m_hiddenStems.clear();
    m_set.reset();
    const bool ok = StemCache::DeleteSong(m_hash);
    Log("stems: deleted cached stems for %s: %s", m_hash.c_str(), ok ? "ok" : "FAILED");
    m_phase = m_track ? Phase::NotSeparated : Phase::NoTrack;
    updateUi();
    return ok;
}

void StemsPanel::mixChangedExternally()
{
    m_view->refreshMixer();
    updateUi();
}

// ---------------------------------------------------------------------------
// UI

void StemsPanel::tick()
{
    auto& e = AppContext::Get().engine();
    const int sr = e.sampleRate();
    (void)sr;
    if (IsShownOnScreen() && m_phase == Phase::Ready) {
        m_view->setPlayhead(e.position());
        syncLoopRow();
    }
    if (m_phase == Phase::Separating && m_job.running()) {
        // The progress card changes slowly (a chunk takes ~20 s): repaint it at most twice a second.
        // (Repainting at the 30 Hz tick while the CPU is saturated by the separation kept the event
        // queue from ever going idle, so the window could not even close.)
        const auto now = std::chrono::steady_clock::now();
        if (!IsShownOnScreen() || now - m_lastProgressPaint < std::chrono::milliseconds(500)) return;
        m_lastProgressPaint = now;
        const double eta = m_job.etaSeconds();
        // detail = "<elapsed>\t<remaining>\t<note>": the card lays these out as two stat columns + a footnote.
        wxString remaining;
        if (eta >= 0) remaining = "about " + Duration(eta);
        else if (m_track) {
            remaining = EstimateText(m_job.request().model, m_job.request().shifts, m_track->durationSeconds());
            remaining = remaining.BeforeFirst('(').Trim();
        }
        const wxString note = wxString::Format(
            "%s, %s quality, on this computer. Keep practicing on the Practice tab meanwhile: the guitar "
            "lane lights up here when it is done, and the stems are cached so this song never splits again.",
            W(sep::FindModel(m_job.request().model) ? sep::FindModel(m_job.request().model)->title : m_job.request().model),
            m_job.request().shifts <= 1 ? "standard" : "max");
        m_view->showProgress(expectedStems(), m_job.progress(), W(m_job.stage()),
                             Duration(m_job.elapsedSeconds()) + "\t" + remaining + "\t" + note);
    }
}

void StemsPanel::updateUi()
{
    const bool hasTrack = bool(m_track);
    const auto names = expectedStems();
    wxString stemsList;
    for (size_t i = 0; i < names.size(); ++i)
        stemsList += (i ? (i + 1 == names.size() ? " and " : ", ") : "") + StemMixerView::DisplayName(names[i], names.size()).Lower();

    const std::string chosenDir = m_hash.empty() ? std::string() : StemCache::VariantDir(m_hash, m_model, m_shifts);
    const bool chosenLoaded = m_set && m_mixer && m_set->dir == chosenDir;
    const bool chosenCached = !chosenDir.empty() && !chosenLoaded && StemCache::Read(chosenDir).has_value();
    const bool otherJob = m_job.running() && m_job.request().hash != m_hash;
    // Right after an edit the edited audio is still being identified (a cache lookup of its own):
    // the stems are already known to be out of date, so say that at once.
    const Phase shown = m_phase == Phase::Hashing && m_stale ? Phase::NotSeparated : m_phase;

    switch (shown) {
    case Phase::NoTrack:
        m_subtitle->SetLabel("No song loaded");
        m_view->showMessage("Learn the guitar part on its own",
                            "Open a song and RiffRider splits it - once, on this computer - into guitar, vocals, drums, "
                            "bass, keys and other. Then solo the guitar to hear every note, or mute it and play along "
                            "with the band. Your loop and speed carry over from the Practice tab.\nDrop a file anywhere on "
                            "the window, or open one (Ctrl+O).",
                            {"guitar", "vocals", "drums", "bass", "piano", "other"}, false, "Open audio file");
        break;
    case Phase::Hashing:
        m_subtitle->SetLabel(wxString::Format("%s - checking the stem cache...", Duration(m_track->durationSeconds())));
        m_view->showMessage("Checking the stem cache", "Identifying this song by its content...", names);
        break;
    case Phase::NotSeparated: {
        const sep::ModelSpec* spec = sep::FindModel(m_model);
        m_subtitle->SetLabel(wxString::Format("%s - not separated yet", Duration(m_track->durationSeconds())));
        // (The model check below reads files: skipped for the out-of-date text, shown right after an edit.)
        wxString body = m_stale ? wxString() : wxString::Format(
            "RiffRider splits this song into %s with %s, right here on this computer - "
            "%s for this %s song. The stems are cached by the file's content, so reopening the song (even "
            "renamed or moved) never re-splits.%s\nThen pick Guitar only to hear the part you are learning, or Play "
            "along to mute the guitar and play it yourself. Speed and loops apply to your mix.",
            stemsList, W(spec ? spec->title : m_model), EstimateText(m_model, m_shifts, m_track->durationSeconds()),
            Duration(m_track->durationSeconds()),
            [&] {
                double mb = 0;
                for (const sep::ModelSpec* m : sep::RecipeModels(m_model, m_shifts))
                    if (!sep::ModelStore::Ready(*m)) mb += double(m->bytes) / 1e6;
                return mb > 0 ? wxString::Format(" The first time, the model files (%.0f MB) are downloaded once.", mb)
                              : wxString();
            }());
        if (m_stale) {
            m_subtitle->SetLabel(wxString::Format("%s - edited: stems out of date", Duration(m_track->durationSeconds())));
            body = wxString::Format(
                "You edited this song's audio on the Practice tab, so the stems split from it before no longer line "
                "up with it. They are switched off until you re-split.\nRe-splitting the edited audio takes %s; "
                "it is cached separately, and undoing your edits brings the original stems straight back.",
                EstimateText(m_model, m_shifts, m_track->durationSeconds()));
        }
        if (otherJob) body += "\n\nBusy: another song is being separated. Cancel it to start this one.";
        m_view->showMessage(m_stale ? "Stems are out of date" : "Split this song into stems", body, names, false,
                            otherJob ? wxString() : wxString(m_stale ? "Re-split stems" : "Separate stems"));
        break;
    }
    case Phase::Separating:
        m_subtitle->SetLabel(wxString::Format("%s - separating with %s", Duration(m_track->durationSeconds()),
                                              W(sep::FindModel(m_job.request().model) ? sep::FindModel(m_job.request().model)->title
                                                                                      : m_job.request().model)));
        m_lastProgressPaint = {};
        tick();
        break;
    case Phase::Loading:
        m_subtitle->SetLabel(wxString::Format("%s - loading stems...", Duration(m_track->durationSeconds())));
        m_view->showMessage("Loading stems", "Reading the cached stems from disk...", names);
        break;
    case Phase::Ready:
        if (m_mixer && m_view->shownMixer() != m_mixer.get()) m_view->showMixer(m_mixer, m_peaks);
        if (m_set) {
            // "3:52 - 6 stems, BS-RoFormer SW - playing your stem mix" (the model title's own
            // "(6 stems)" suffix is dropped: the count is already said once)
            wxString model = W(sep::FindModel(m_set->model) ? sep::FindModel(m_set->model)->title : m_set->model);
            if (model.EndsWith(" stems)") && model.Find(" (") != wxNOT_FOUND) model = model.BeforeLast('(').Trim();
            // Stems the model found nothing for are hidden: "4 stems (piano, other empty)".
            wxString count = wxString::Format("%d stems", m_mixer ? m_mixer->stemCount() : int(m_set->sources.size()));
            if (m_mixer && !m_hiddenStems.empty()) {
                wxString none;
                for (const auto& n : m_hiddenStems) none += (none.empty() ? "" : ", ") + W(n);
                count += " (" + none + " empty)";
            }
            m_subtitle->SetLabel(wxString::Format("%s - %s, %s%s", Duration(m_track->durationSeconds()), count, model,
                                                  m_mixer && !m_mixer->playingOriginal() ? " - playing your stem mix"
                                                                                         : " - playing the original"));
        }
        break;
    case Phase::Failed:
        m_subtitle->SetLabel(hasTrack ? wxString::Format("%s - separation failed", Duration(m_track->durationSeconds()))
                                      : wxString());
        m_view->showMessage("Stem separation failed", W(m_error.empty() ? "Unknown error." : m_error) +
                            "\n\n" + W(sep::Separator::RuntimeInfo()), {}, true,
                            hasTrack && !m_hash.empty() ? wxString("Try again") : wxString());
        break;
    }

    // loop row: only with a live mixer (the band is drawn on its lanes)
    const bool showLoop = m_phase == Phase::Ready && m_mixer;
    if (m_loopRow->IsShown() != showLoop) m_loopRow->Show(showLoop);
    if (showLoop) syncLoopRow(true);

    // buttons
    const bool separating = m_phase == Phase::Separating;
    m_cancel->Show(separating);
    m_qualityBtn->Show(hasTrack);
    m_qualityBtn->Enable(!separating);
    m_delete->Show(hasTrack);
    m_export->Show(m_phase == Phase::Ready && m_mixer);
    updateOptionLabels();
    wxString sepLabel = m_stale ? "Re-split stems" : "Separate stems";
    bool sepEnabled = false;
    switch (shown) {
    case Phase::NotSeparated: sepEnabled = !otherJob; break;
    case Phase::Failed: sepLabel = "Try again"; sepEnabled = hasTrack && !m_hash.empty() && !otherJob; break;
    case Phase::Ready:
        if (chosenLoaded) sepLabel = "Stems ready";
        else if (chosenCached) { sepLabel = "Load cached stems"; sepEnabled = true; }
        else { sepLabel = "Separate with these settings"; sepEnabled = !otherJob; }
        break;
    default: break;
    }
    m_separate->SetLabel(sepLabel);
    m_separate->setIcon(ui::Icon::Wand);
    m_separate->Enable(sepEnabled);
    // A disabled primary button reads as "broken": show it only when it does something.
    m_separate->Show(!separating && sepEnabled);
    m_delete->Enable(!m_hash.empty() && !separating && (m_phase == Phase::Ready || chosenCached));

    // info line
    wxString info;
    if (m_phase == Phase::Ready && m_set) {
        const wxString dot = wxString::FromUTF8("  \xC2\xB7  ");
        info = W(sep::FindModel(m_set->model) ? sep::FindModel(m_set->model)->title : m_set->model) + dot +
               (m_set->shifts <= 1 ? wxString("Standard quality") : wxString("Max quality")) + dot +
               wxString::Format("split in %s, cached on this computer (%.0f MB)", Duration(m_set->seconds),
                                double(m_set->bytes) / 1e6) +
               dot + wxString::Format("stems add back up to the original (%.0f dB); a flat mix plays it bit-exact",
                                      m_set->reconstructionDb);
    } else if (m_phase == Phase::NoTrack) {
        info = "Stems are made on this computer and cached by the song's content: split once, reopen instantly.";
    } else {
        info = "Stems for this song will be cached on this computer (hover for the folder).";
    }
    if (otherJob) info = wxString::Format("Separating another song in the background (%d%%). ", int(m_job.progress() * 100)) + info;
    m_info->SetLabel(info);
    m_info->SetToolTip(m_hash.empty() ? W(StemCache::Root()) : W(StemCache::SongDir(m_hash)));
    Layout();
}

// ---------------------------------------------------------------------------
// Loop row

namespace {
wxString ExactTime(int64_t frames)
{
    const int64_t ms = int64_t(std::llround(FramesToSeconds(std::max<int64_t>(0, frames)) * 1000.0));
    return wxString::Format("%d:%02d.%03d", int(ms / 60000), int(ms / 1000 % 60), int(ms % 1000));
}
} // namespace

LoopControls* StemsPanel::loopControls() const
{
    auto* f = dynamic_cast<MainFrame*>(wxGetTopLevelParent(const_cast<StemsPanel*>(this)));
    return f && f->practice() ? f->practice()->loopControls() : nullptr;
}

bool StemsPanel::ParseTime(const wxString& text, double& seconds)
{
    wxString t = text;
    t.Trim(true).Trim(false);
    t.Replace(",", ".");
    if (t.empty()) return false;
    double total = 0;
    int parts = 0;
    for (const wxString& p : wxSplit(t, ':', '\0')) {
        double v = 0;
        if (p.empty() || !p.ToCDouble(&v) || v < 0) return false;
        if (parts > 0 && v >= 60) return false;
        total = total * 60 + v;
        if (++parts > 3) return false;
    }
    seconds = total;
    return true;
}

bool StemsPanel::setLoopFromText(const wxString& start, const wxString& end)
{
    LoopControls* lc = loopControls();
    double a = 0, b = 0;
    if (!lc || !m_track || !ParseTime(start, a) || !ParseTime(end, b)) return false;
    const double len = m_track->durationSeconds();
    if (b <= a || a >= len) return false;
    const int64_t fa = SecondsToFrames(a), fb = std::min(SecondsToFrames(b), m_track->frames());
    lc->setRegion(fa, fb, true);
    lc->commit();
    auto& e = AppContext::Get().engine();
    if (e.position() < fa || e.position() > fb) e.seek(fa);
    Log("stems: loop set to %s - %s", ExactTime(fa).utf8_string().c_str(), ExactTime(fb).utf8_string().c_str());
    syncLoopRow(true);
    return true;
}

void StemsPanel::applyLoopFields()
{
    if (!m_loopStart || !m_loopEnd) return;
    LoopControls* lc = loopControls();
    if (!lc) return;
    // Unchanged text (focus just left) is not an edit.
    if (m_loopStart->GetValue() == (lc->hasRegion() ? ExactTime(lc->loopA()) : wxString()) &&
        m_loopEnd->GetValue() == (lc->hasRegion() ? ExactTime(lc->loopB()) : wxString()))
        return;
    wxString a = m_loopStart->GetValue(), b = m_loopEnd->GetValue();
    // Only one field typed and no loop yet: a 4-second loop from there.
    double sa = 0, sb = 0;
    if (!lc->hasRegion() && ParseTime(a, sa) && !ParseTime(b, sb)) b = wxString::Format("%.3f", sa + 4.0);
    if (!setLoopFromText(a, b)) {
        for (wxTextCtrl* t : {m_loopStart, m_loopEnd}) t->SetForegroundColour(ui::C(ui::pal::danger));
        m_loopInfo->SetLabel("Use times like 1:02.35 or 62.35, with the end after the start");
        m_loopRow->Layout();
        m_loopStart->Refresh();
        m_loopEnd->Refresh();
    }
}

void StemsPanel::setLoopEdgeAtPlayhead(bool end)
{
    LoopControls* lc = loopControls();
    if (!lc || !m_track) return;
    const int64_t ph = std::clamp<int64_t>(AppContext::Get().engine().position(), 0, m_track->frames());
    int64_t a = lc->hasRegion() ? lc->loopA() : ph, b = lc->hasRegion() ? lc->loopB() : ph;
    if (end) b = ph; else a = ph;
    if (b <= a) {   // the other edge is on the wrong side: keep the length, or 4 s
        const int64_t len = lc->hasRegion() ? std::max<int64_t>(lc->loopB() - lc->loopA(), SecondsToFrames(0.5))
                                            : SecondsToFrames(4.0);
        if (end) a = std::max<int64_t>(0, b - len); else b = std::min(m_track->frames(), a + len);
    }
    lc->setRegion(a, b, true);
    lc->commit();
    syncLoopRow(true);
}

void StemsPanel::setZoomToLoop(bool on)
{
    m_view->setZoomToLoop(on);
    syncLoopRow(true);
}

int64_t StemsPanel::snapToBeat(int64_t frame, int64_t tolerance) const
{
    LoopControls* lc = loopControls();
    if (!lc || !lc->snapEnabled()) return frame;
    int64_t best = frame, bestD = tolerance + 1;
    for (int64_t b : lc->beats()) {
        const int64_t d = std::llabs(b - frame);
        if (d < bestD) { bestD = d; best = b; }
    }
    return bestD <= tolerance ? best : frame;
}

void StemsPanel::syncLoopRow(bool force)
{
    if (!m_loopRow) return;
    LoopControls* lc = loopControls();
    const bool has = lc && lc->hasRegion();
    const int64_t a = has ? lc->loopA() : 0, b = has ? lc->loopB() : 0;
    const int on = lc && lc->enabled() ? 1 : 0;
    m_view->setLoop(a, b, on);
    if (!force && a == m_shownA && b == m_shownB && on == m_shownOn) return;
    m_shownA = a;
    m_shownB = b;
    m_shownOn = on;
    wxWindow* focus = wxWindow::FindFocus();
    for (wxTextCtrl* t : {m_loopStart, m_loopEnd}) {
        if (t == focus && !force) continue;   // the user is typing here
        const wxString v = has ? ExactTime(t == m_loopStart ? a : b) : wxString();
        if (t->GetValue() != v) t->ChangeValue(v);
        t->SetForegroundColour(ui::C(on ? ui::pal::loop : ui::pal::text2));
        t->Refresh();
    }
    wxString info;
    if (has) {
        info = wxString::Format("%.3f s", FramesToSeconds(b - a));
        const int ia = lc->barIndexAt(a), ib = lc->barIndexAt(std::max<int64_t>(a, b - 1));
        if (ia >= 0 && ib >= ia)
            info += ia == ib ? wxString::Format(wxString::FromUTF8("  \xC2\xB7  bar %d"), ia + 1)
                             : wxString::Format(wxString::FromUTF8("  \xC2\xB7  bars %d\xE2\x80\x93%d"), ia + 1, ib + 1);
        if (!on) info += "  (off)";
    } else {
        info = "No loop - drag across the time ruler above the stems, or type a start and end";
    }
    m_loopInfo->SetLabel(info);
    m_loopToggle->setChecked(on);
    m_loopClear->Enable(has);
    m_loopZoom->Enable(has);
    m_loopZoom->setChecked(has && m_view->zoomToLoop());
    m_loopRow->Layout();
}

} // namespace rm
