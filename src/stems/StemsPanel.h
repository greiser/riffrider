#pragma once
// "Stems" tab. Owned by: stems piece.
//
// Flow per song: hash the file bytes (SHA-256, worker thread) -> look up the
// per-song cache -> if cached, load the stems (worker thread) and install a
// StemMixer as the engine source; otherwise offer "Separate stems", which runs
// the native separator (SeparationJob: ONNX Runtime on GPU + CPU, no Python)
// with progress + cancel, caches the result and then loads it. Guitar is the
// first, most prominent stem, with a Full mix / Guitar only / Play along toggle. The mixer feeds the shared PlaybackEngine, so the
// Practice tab's speed and A/B loop apply to the stem mix unchanged.
#include "audio/AudioTypes.h"
#include "stems/SeparationJob.h"
#include "stems/StemCache.h"
#include "stems/StemMixer.h"
#include "stems/StemMixerView.h"

#include <wx/panel.h>
#include <wx/timer.h>

#include <chrono>
#include <functional>
#include <atomic>
#include <memory>
#include <optional>
#include <string>

class wxStaticText;
class wxTextCtrl;

namespace rm {

class LoopControls;
namespace ui { class Button; class Caption; class Segmented; }

class StemsPanel : public wxPanel {
public:
    enum class Phase { NoTrack, Hashing, NotSeparated, Separating, Loading, Ready, Failed };

    explicit StemsPanel(wxWindow* parent);
    ~StemsPanel() override;

    Phase phase() const { return m_phase; }
    bool busy() const;                               // hashing / separating / loading
    const std::string& lastError() const { return m_error; }
    const std::string& songHash() const { return m_hash; }

    // Separation options (also settable from the CLI).
    void setModel(const std::string& model);         // a sep::Models() id ("bs_roformer_sw")
    void setShifts(int shifts);                      // passes: 1 = standard, 2 = max quality (TTA)
    void setDevice(sep::Device d) { m_device = d; }
    // Quick guitar focus: "full" | "guitar-only" | "no-guitar" (play along) or any StemMixerView preset.
    void setFocus(const std::string& preset);
    void cycleFocus();                               // guitar only -> play along -> full mix
    void setJobs(int jobs) { m_jobs = jobs; }
    std::string model() const { return m_model; }
    int shifts() const { return m_shifts; }

    // Uses the cache when possible (unless force). If the hash is still being
    // computed the request is queued. Returns false with lastError() on failure.
    bool startSeparation(bool force = false);
    void cancelSeparation();
    // Round 13: a separation asked for while the song was still being identified (it starts when the hash is done).
    bool separationPending() const { return m_pendingSeparate; }
    bool deleteCachedStems();

    double separationProgress() const { return m_job.running() ? m_job.progress() : 0.0; }   // 0..1
    std::string separationStage() const { return m_job.running() ? m_job.stage() : std::string(); }   // round 12 (Isolate's progress)
    bool guitarReady() const;                        // stems loaded and one of them is the guitar
    std::string focus() const;                       // "full" | "guitar-only" | "no-guitar" | "" (custom mix)
    std::function<void()> onOpenRequest;             // empty state's "Open audio file"

    std::shared_ptr<StemMixer> mixer() const { return m_mixer; }
    StemMixerView* view() const { return m_view; }
    LoopControls* loops() const { return loopControls(); }
    const std::optional<StemSet>& stemSet() const { return m_set; }
    void mixChangedExternally();                     // redraw after CLI changes to the mixer
    // Waveform edits (edit piece): stems made from the audio before the edit no longer line up
    // with the edited song. They are dropped from playback and flagged stale; the edited audio is
    // identified by its samples, so "Re-split" separates (and caches) the edited version. Undoing
    // back to the file's own audio finds the original stems again.
    bool stemsStale() const { return m_stale; }

    // Expected separation wall time on this computer: [lo, hi] seconds. Measured speed from earlier
    // separations when there is one (calibrated = true), else the reference laptop's spread.
    static void EstimateRange(const std::string& model, int shifts, double songSeconds, double& lo, double& hi,
                              bool& calibrated);
    static wxString EstimateText(const std::string& model, int shifts, double songSeconds);   // "about 13-20 minutes"

    // Loop row (exact A/B times; also shown as a band on every stem lane). Parses "1:02.35", "62.35", "1:02".
    static bool ParseTime(const wxString& text, double& seconds);
    bool setLoopFromText(const wxString& start, const wxString& end);   // false = invalid
    void setZoomToLoop(bool on);                     // stem lanes show the loop (+ context) instead of the song
    void showExportDialog();                         // "Export" button: StemExportDialog (modal)

private:
    void onTrack(const AudioDataPtr& audio, const std::string& path);
    void onAudioEdited(const AudioDataPtr& audio, bool matchesFile);
    bool m_stale = false;
    std::string m_fileHash;   // content hash of the file on disk (edits: were there stems for it?)
    std::shared_ptr<std::atomic<bool>> m_editHashCancel;   // the running hash of an edited version
    void onHashed(unsigned gen, const std::string& hash);
    void lookupCache();
    void loadStemSet(const StemSet& set);
    void installMixer(std::shared_ptr<StemMixer> mixer);
    void restoreOriginalSource();
    void onJobFinished(SeparationJob::State s);
    void updateUi();
    void tick();
    std::vector<std::string> expectedStems() const;

    std::shared_ptr<int> m_alive = std::make_shared<int>(0);
    unsigned m_gen = 0;
    Phase m_phase = Phase::NoTrack;
    AudioDataPtr m_track;
    std::string m_path, m_hash, m_error;
    std::string m_model = "bs_roformer_sw";
    sep::Device m_device = sep::Device::Auto;
    int m_shifts = 1;
    int m_jobs = 0;
    bool m_pendingSeparate = false, m_pendingForce = false;

    SeparationJob m_job;
    std::optional<StemSet> m_set;                    // loaded (or loading) stem set
    std::shared_ptr<StemMixer> m_mixer;
    std::vector<LanePeaks> m_peaks;                  // lane overviews for m_mixer
    std::vector<std::string> m_hiddenStems;          // stems of m_set left out of m_mixer: no output (silent)

    void showQualityMenu();
    void updateOptionLabels();
    LoopControls* loopControls() const;
    void syncLoopRow(bool force = false);
    void applyLoopFields();
    void setLoopEdgeAtPlayhead(bool end);
    int64_t snapToBeat(int64_t frame, int64_t tolerance) const;

    ui::Caption* m_title = nullptr;
    ui::Caption* m_subtitle = nullptr;
    ui::Segmented* m_focus = nullptr;
    ui::Button* m_qualityBtn = nullptr;
    ui::Button* m_export = nullptr;
    ui::Button* m_separate = nullptr;
    ui::Button* m_cancel = nullptr;
    ui::Button* m_delete = nullptr;
    StemMixerView* m_view = nullptr;
    wxStaticText* m_info = nullptr;
    wxWindow* m_loopRow = nullptr;
    wxTextCtrl* m_loopStart = nullptr;
    wxTextCtrl* m_loopEnd = nullptr;
    ui::Caption* m_loopInfo = nullptr;
    ui::Button* m_loopToggle = nullptr;
    ui::Button* m_loopSetA = nullptr;
    ui::Button* m_loopSetB = nullptr;
    ui::Button* m_loopClear = nullptr;
    ui::Button* m_loopZoom = nullptr;
    int64_t m_shownA = -1, m_shownB = -1;
    int m_shownOn = -1;
    bool m_fieldClicked = false;
    wxTimer m_timer;
    std::chrono::steady_clock::time_point m_lastProgressPaint{};
};

} // namespace rm
