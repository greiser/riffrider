#include "stems/StemsPanel.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "audio/AudioDecoder.h"
#include "stems/StemMixerView.h"

#include <wx/app.h>
#include <wx/button.h>
#include <wx/choice.h>
#include <wx/filename.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

#include <algorithm>
#include <cmath>
#include <thread>

namespace rm {
namespace {

const wxColour kPanelBg(30, 33, 40);
const wxColour kText(226, 230, 238);
const wxColour kDim(140, 146, 160);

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
    static const char* order[] = {"vocals", "drums", "bass", "guitar", "piano", "other"};
    for (int i = 0; i < 6; ++i) if (n == order[i]) return i;
    return 6;
}

std::vector<std::string> DisplayOrder(std::vector<std::string> v)
{
    std::stable_sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return DisplayRank(a) < DisplayRank(b); });
    return v;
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

double StemsPanel::EstimateSeconds(const std::string& model, int shifts, double songSeconds)
{
    // Measured on the reference machine (16 logical CPUs, torch default 8 threads).
    // htdemucs_ft: 3:52 song separated in 6:50 (1.77x real time) through the app.
    const double rtf = model == "htdemucs_ft" ? 1.8 : model == "htdemucs_6s" ? 0.5 : 0.6;
    return 7.0 + songSeconds * rtf * std::max(1, shifts);
}

StemsPanel::StemsPanel(wxWindow* parent) : wxPanel(parent), m_timer(this)
{
    SetBackgroundColour(kPanelBg);
    auto* root = new wxBoxSizer(wxVERTICAL);
    const int pad = FromDIP(10);

    // --- toolbar: transport | title | options | actions -----------------------
    auto* bar = new wxBoxSizer(wxHORIZONTAL);
    m_play = new wxButton(this, wxID_ANY, "Play", wxDefaultPosition, FromDIP(wxSize(72, -1)));
    m_time = new wxStaticText(this, wxID_ANY, "0:00 / 0:00", wxDefaultPosition, FromDIP(wxSize(96, -1)));
    m_time->SetForegroundColour(kText);
    m_time->SetFont(m_time->GetFont().Scaled(1.05f));
    bar->Add(m_play, 0, wxALIGN_CENTER_VERTICAL);
    bar->Add(m_time, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);

    auto* titles = new wxBoxSizer(wxVERTICAL);
    m_title = new wxStaticText(this, wxID_ANY, "Stems", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    m_title->SetFont(m_title->GetFont().Scaled(1.2f).Bold());
    m_title->SetForegroundColour(kText);
    m_subtitle = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    m_subtitle->SetForegroundColour(kDim);
    titles->Add(m_title, 0, wxEXPAND);
    titles->Add(m_subtitle, 0, wxEXPAND | wxTOP, FromDIP(2));
    bar->Add(titles, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, pad * 2);

    m_modelChoice = new wxChoice(this, wxID_ANY);
    m_modelChoice->Append("4 stems - best quality (htdemucs_ft)");
    m_modelChoice->Append("6 stems - adds guitar + piano (htdemucs_6s)");
    m_modelChoice->SetSelection(0);
    m_qualityChoice = new wxChoice(this, wxID_ANY);
    m_qualityChoice->Append("Standard (1 pass, = Demucs default)");
    m_qualityChoice->Append("High (2 passes, 2x time)");
    m_qualityChoice->SetSelection(0);
    m_separate = new wxButton(this, wxID_ANY, "Separate stems");
    m_cancel = new wxButton(this, wxID_ANY, "Cancel");
    m_delete = new wxButton(this, wxID_ANY, "Delete stems");
    bar->Add(m_modelChoice, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
    bar->Add(m_qualityChoice, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    bar->Add(m_separate, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, pad);
    bar->Add(m_cancel, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    bar->Add(m_delete, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    root->Add(bar, 0, wxEXPAND | wxALL, pad);

    m_view = new StemMixerView(this);
    root->Add(m_view, 1, wxEXPAND);

    m_info = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_ELLIPSIZE_END);
    m_info->SetForegroundColour(kDim);
    root->Add(m_info, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM, FromDIP(6));
    SetSizer(root);

    // --- behaviour --------------------------------------------------------------
    m_play->Bind(wxEVT_BUTTON, [](wxCommandEvent&) {
        auto& e = AppContext::Get().engine();
        if (e.isPlaying()) e.pause();
        else {
            if (e.position() >= e.length()) e.seek(0);
            e.play();
        }
    });
    m_separate->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { startSeparation(m_phase == Phase::Failed); });
    m_cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { cancelSeparation(); });
    m_delete->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { deleteCachedStems(); });
    m_modelChoice->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        const int s = m_modelChoice->GetSelection();
        m_model = s == 1 ? "htdemucs_6s" : s == 0 ? "htdemucs_ft" : m_modelChoice->GetStringSelection().utf8_string();
        updateUi();
    });
    m_qualityChoice->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        m_shifts = m_qualityChoice->GetSelection() == 1 ? 2 : 1;
        updateUi();
    });
    m_view->onAction = [this] { startSeparation(m_phase == Phase::Failed); };
    m_view->onSeek = [](int64_t f) { AppContext::Get().engine().seek(f); };
    m_view->onMixChanged = [this] { updateUi(); };
    m_job.onProgress = [this] { if (m_phase == Phase::Separating) tick(); };
    m_job.onFinished = [this](SeparationJob::State s) { onJobFinished(s); };

    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { tick(); });
    m_timer.Start(33);
    AppContext::Get().addTrackListener([this](const AudioDataPtr& a, const std::string& p) { onTrack(a, p); });
    updateUi();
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
    if (model == "htdemucs_ft") m_modelChoice->SetSelection(0);
    else if (model == "htdemucs_6s") m_modelChoice->SetSelection(1);
    else {
        int i = m_modelChoice->FindString(W(model));
        if (i == wxNOT_FOUND) i = m_modelChoice->Append(W(model));
        m_modelChoice->SetSelection(i);
    }
    updateUi();
}

void StemsPanel::setShifts(int shifts)
{
    m_shifts = std::max(0, shifts);
    if (m_shifts <= 1) m_qualityChoice->SetSelection(0);
    else if (m_shifts == 2) m_qualityChoice->SetSelection(1);
    else {
        const wxString label = wxString::Format("%d passes (%dx time)", m_shifts, m_shifts);
        int i = m_qualityChoice->FindString(label);
        if (i == wxNOT_FOUND) i = m_qualityChoice->Append(label);
        m_qualityChoice->SetSelection(i);
    }
    updateUi();
}

std::vector<std::string> StemsPanel::expectedStems() const
{
    if (m_phase == Phase::Separating && !m_job.sources().empty()) return DisplayOrder(m_job.sources());
    const std::string model = m_phase == Phase::Separating ? m_job.request().model : m_model;
    if (model == "htdemucs_6s") return DisplayOrder({"drums", "bass", "other", "vocals", "guitar", "piano"});
    return DisplayOrder({"drums", "bass", "other", "vocals"});
}

// ---------------------------------------------------------------------------
// Track -> hash -> cache

void StemsPanel::onTrack(const AudioDataPtr& audio, const std::string& path)
{
    ++m_gen;
    m_pendingSeparate = false;
    m_mixer.reset();          // AppContext already pointed the engine at the new track
    m_peaks.clear();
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
        wxTheApp->CallAfter([this, alive, gen, hash, ms] {
            if (alive.expired()) return;
            Log("stems: sha256 %s (%.0f ms)", hash.c_str(), ms);
            onHashed(gen, hash);
        });
    }).detach();
}

void StemsPanel::onHashed(unsigned gen, const std::string& hash)
{
    if (gen != m_gen) return;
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
        for (const auto& n : names) {
            if (!err.empty()) break;
            AudioDataPtr a = load(set.stemPath(n));
            if (a) { peaks.push_back(LanePeaks::Build(*a)); stems.push_back(std::move(a)); }
        }
        int64_t offset = 0;
        if (err.empty() && track) offset = FindOffset(*track, *mix);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        wxTheApp->CallAfter([=, this, stems = std::move(stems), peaks = std::move(peaks)]() mutable {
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
            const int64_t timeline = m_track ? m_track->frames() : mix->frames();
            auto mixer = std::make_shared<StemMixer>(mix, std::move(stems), names, timeline, offset, m_track);
            if (m_phase != Phase::Separating) m_phase = Phase::Ready;   // a forced re-split keeps going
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
    } else if (s == SeparationJob::State::Cancelled) {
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
    if (IsShownOnScreen()) {
        m_time->SetLabel(Duration(FramesToSeconds(e.position(), sr)) + " / " + Duration(FramesToSeconds(e.length(), sr)));
        const wxString pl = e.isPlaying() ? "Pause" : "Play";
        if (m_play->GetLabel() != pl) m_play->SetLabel(pl);
        m_play->Enable(bool(m_track));
        if (m_phase == Phase::Ready) m_view->setPlayhead(e.position());
    }
    if (m_phase == Phase::Separating && m_job.running()) {
        const double eta = m_job.etaSeconds();
        wxString detail = Duration(m_job.elapsedSeconds()) + " elapsed";
        if (eta >= 0) detail += " - about " + Duration(eta) + " left";
        else if (m_track) {
            const double est = EstimateSeconds(m_job.request().model, m_job.request().shifts, m_track->durationSeconds());
            detail += " - usually about " + Friendly(est) + " for this song";
        }
        detail += "   (keep practising meanwhile)";
        m_view->showProgress(expectedStems(), m_job.progress(), W(m_job.stage()) + "...", detail);
    }
}

void StemsPanel::updateUi()
{
    const bool hasTrack = bool(m_track);
    const wxString name = hasTrack ? wxFileName(W(m_path)).GetFullName() : wxString("No song loaded");
    m_title->SetLabel(name);
    const auto names = expectedStems();
    wxString stemsList;
    for (size_t i = 0; i < names.size(); ++i)
        stemsList += (i ? (i + 1 == names.size() ? " and " : ", ") : "") + StemMixerView::DisplayName(names[i], names.size()).Lower();

    const std::string chosenDir = m_hash.empty() ? std::string() : StemCache::VariantDir(m_hash, m_model, m_shifts);
    const bool chosenLoaded = m_set && m_mixer && m_set->dir == chosenDir;
    const bool chosenCached = !chosenDir.empty() && !chosenLoaded && StemCache::Read(chosenDir).has_value();
    const bool otherJob = m_job.running() && m_job.request().hash != m_hash;

    switch (m_phase) {
    case Phase::NoTrack:
        m_subtitle->SetLabel("Open a song on the Practice tab (or drop a file on the window).");
        m_view->showMessage("No song loaded", "Open a song (File > Open, or drag a file onto the window). "
                            "Then split it into stems here once; the stems are cached for next time.");
        break;
    case Phase::Hashing:
        m_subtitle->SetLabel(wxString::Format("%s - checking the stem cache...", Duration(m_track->durationSeconds())));
        m_view->showMessage("Checking the stem cache", "Identifying this song by its content...", names);
        break;
    case Phase::NotSeparated: {
        const double est = EstimateSeconds(m_model, m_shifts, m_track->durationSeconds());
        m_subtitle->SetLabel(wxString::Format("%s - not separated yet", Duration(m_track->durationSeconds())));
        wxString body = wxString::Format(
            "Demucs (%s) splits this song into %s. It runs once, on this computer's CPU - about %s for this %s song - "
            "and the stems are cached by the file's content, so reopening the song (even renamed or moved) never "
            "re-splits.\nYou can keep practising on the Practice tab while it runs. Then mute, solo and rebalance "
            "each stem here; speed and loops apply to your mix.",
            W(m_model), stemsList, Friendly(est), Duration(m_track->durationSeconds()));
        if (otherJob) body += "\n\nBusy: another song is being separated. Cancel it to start this one.";
        m_view->showMessage("Split this song into stems", body, names, false,
                            otherJob ? wxString() : wxString("Separate stems"));
        break;
    }
    case Phase::Separating:
        m_subtitle->SetLabel(wxString::Format("%s - separating with %s", Duration(m_track->durationSeconds()),
                                              W(m_job.request().model)));
        tick();
        break;
    case Phase::Loading:
        m_subtitle->SetLabel(wxString::Format("%s - loading stems...", Duration(m_track->durationSeconds())));
        m_view->showMessage("Loading stems", "Reading the cached stems from disk...", names);
        break;
    case Phase::Ready:
        if (m_mixer && m_view->shownMixer() != m_mixer.get()) m_view->showMixer(m_mixer, m_peaks);
        if (m_set)
            m_subtitle->SetLabel(wxString::Format("%s - %zu stems (%s)%s", Duration(m_track->durationSeconds()),
                                                  m_set->sources.size(), W(m_set->model),
                                                  m_mixer && !m_mixer->playingOriginal() ? " - playing your stem mix"
                                                                                         : " - playing the original"));
        break;
    case Phase::Failed:
        m_subtitle->SetLabel(hasTrack ? wxString::Format("%s - separation failed", Duration(m_track->durationSeconds()))
                                      : wxString());
        m_view->showMessage("Stem separation failed", W(m_error.empty() ? "Unknown error." : m_error) +
                            "\n\nCheck that the Python environment exists (" + W(SeparationJob::PythonExe()) +
                            ") and try again.", {}, true,
                            hasTrack && !m_hash.empty() ? wxString("Try again") : wxString());
        break;
    }

    // buttons
    const bool separating = m_phase == Phase::Separating;
    m_cancel->Show(separating);
    m_separate->Show(!separating);
    m_modelChoice->Enable(!separating);
    m_qualityChoice->Enable(!separating);
    wxString sepLabel = "Separate stems";
    bool sepEnabled = false;
    switch (m_phase) {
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
    m_separate->Enable(sepEnabled);
    m_delete->Enable(!m_hash.empty() && !separating && (m_phase == Phase::Ready || chosenCached));

    // info line
    wxString info;
    if (m_phase == Phase::Ready && m_set) {
        info = wxString::Format("%s, %s - separated in %s - cached %.0f MB (float32 WAV, full length, no resampling) - "
                                "stems re-add to the mix at %.1f dB; a flat mix plays the exact original",
                                W(m_set->model), m_set->shifts <= 1 ? wxString("standard quality") : wxString::Format("%d passes", m_set->shifts),
                                Duration(m_set->seconds), double(m_set->bytes) / 1e6, m_set->reconstructionDb);
    } else if (!m_hash.empty()) {
        info = "Stem cache: " + W(StemCache::SongDir(m_hash));
    } else {
        info = "Stem cache: " + W(StemCache::Root());
    }
    if (otherJob) info = wxString::Format("Separating another song in the background (%d%%). ", int(m_job.progress() * 100)) + info;
    m_info->SetLabel(info);
    m_info->SetToolTip(m_hash.empty() ? W(StemCache::Root()) : W(StemCache::SongDir(m_hash)));
    Layout();
}

} // namespace rm
