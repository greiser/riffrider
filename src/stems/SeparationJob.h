#pragma once
// SeparationJob: native stem separation for one song (no Python, no child process).
// Owned by: stems piece. Public methods: UI thread only.
//
//   start() -> [download the model's original checkpoint on first use (wxWebRequest, async,
//               UI thread)] -> worker thread: verify + rebuild the weights (first use only),
//               create ONNX Runtime sessions (DirectML GPU + CPU together on Windows),
//               separate (Separator), write <stem>.wav (float32) + mix.wav + stems.json into a
//               temp dir and rename it to the cache variant dir -> onFinished on the UI thread.
// Progress, stage text and ETA are polled by the UI; cancel() stops the download or aborts the
// running inference within a fraction of a second.
#include "audio/AudioTypes.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Separator.h"

#include <wx/event.h>
#include <wx/timer.h>
#include <wx/webrequest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class wxFFile;

namespace rm {

struct SeparationRequest {
    std::string input;          // UTF-8 path of the song (for the log / manifest)
    AudioDataPtr audio;         // the app's decode of the song (44.1 kHz stereo float): what gets separated
    std::string hash;           // content hash (cache key)
    std::string model = "bs_roformer_sw";
    int shifts = 1;             // quality: 1 = standard, 2 = max (TTA pass + vocal model blend), see Recipe.h
    int jobs = 0;               // CPU threads (0 = auto)
    sep::Device device = sep::Device::Auto;
    std::string outDir;         // final variant directory
};

class SeparationJob : public wxEvtHandler {
public:
    enum class State { Idle, Running, Done, Failed, Canceled };

    SeparationJob();
    ~SeparationJob() override;        // cancels and joins a running separation

    bool start(const SeparationRequest& req);   // false (and error()) if it could not start
    void cancel();

    State state() const { return m_state; }
    bool running() const { return m_state == State::Running; }
    double progress() const;
    std::string stage() const;
    const std::string& error() const { return m_error; }
    const SeparationRequest& request() const { return m_req; }
    double elapsedSeconds() const;
    double etaSeconds() const;        // < 0 when unknown
    std::vector<std::string> sources() const { return m_sources; }
    bool downloading() const { return m_downloading; }

    // Fired on the UI thread.
    std::function<void()> onProgress;               // progress/stage changed
    std::function<void(State)> onFinished;          // Done / Failed / Canceled

    // Test-time-augmentation passes for a pass count (1 = none).
    static std::vector<int> PassesFor(int shifts);

private:
    struct Shared;                    // state shared with the worker thread
    void poll();
    void nextDownloadOrLaunch();
    void startDownload(const sep::ModelSpec& spec);
    void onDownloadState(wxWebRequestEvent& e);
    void onDownloadData(wxWebRequestEvent& e);
    void launchWorker();
    void finish(State s, const std::string& error = {});

    SeparationRequest m_req;
    State m_state = State::Idle;
    std::shared_ptr<Shared> m_shared;
    std::thread m_worker;
    wxTimer m_timer;
    std::string m_error;
    std::vector<std::string> m_sources;
    std::chrono::steady_clock::time_point m_t0, m_tSepStart;
    double m_elapsedFinal = 0;
    double m_pSepStart = -1;

    // download (UI thread): models of the recipe that are neither prepared nor available locally
    std::vector<const sep::ModelSpec*> m_toDownload;
    const sep::ModelSpec* m_dlSpec = nullptr;
    std::map<std::string, std::string> m_checkpoints;   // model id -> checkpoint to prepare from
    bool m_downloading = false;
    wxWebRequest m_request;
    std::unique_ptr<wxFFile> m_dlFile;
    std::string m_dlPath;
    uint64_t m_dlBytes = 0;
    bool m_dlOversize = false;        // more bytes arrived than the model has: the download was stopped
};

} // namespace rm
