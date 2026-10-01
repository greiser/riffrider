#pragma once
// SeparationJob: runs src/stems/python/separate.py (Demucs, CPU) in a child
// process, parses its progress protocol and reports on the UI thread.
// Owned by: stems piece. UI thread only.
#include <wx/event.h>
#include <wx/timer.h>

#include <chrono>
#include <functional>
#include <string>
#include <vector>

class wxProcess;

namespace rm {

struct SeparationRequest {
    std::string input;          // UTF-8 path of the song
    std::string hash;           // content hash (cache key)
    std::string model = "htdemucs_ft";
    int shifts = 1;             // demucs CLI default
    int jobs = 0;               // torch threads, 0 = default
    std::string outDir;         // final variant directory
};

class SeparationJob : public wxEvtHandler {
public:
    enum class State { Idle, Running, Done, Failed, Cancelled };

    SeparationJob();
    ~SeparationJob() override;        // kills a running child

    // Returns false (and sets error()) if the helper could not be started.
    bool start(const SeparationRequest& req);
    void cancel();                    // kill the child (and its children), clean temp files

    State state() const { return m_state; }
    bool running() const { return m_state == State::Running; }
    double progress() const { return m_progress; }
    const std::string& stage() const { return m_stage; }
    const std::string& error() const { return m_error; }
    const SeparationRequest& request() const { return m_req; }
    double elapsedSeconds() const;
    double etaSeconds() const;        // < 0 when unknown
    std::vector<std::string> sources() const { return m_sources; }

    // Fired on the UI thread.
    std::function<void()> onProgress;               // progress/stage changed
    std::function<void(State)> onFinished;          // Done / Failed / Cancelled

    static std::string PythonExe();
    static std::string ScriptPath();

private:
    void poll();
    void handleLine(const std::string& line);
    void drain();
    void finish(State s);
    bool launch();

    wxProcess* m_proc = nullptr;
    long m_pid = 0;
    wxTimer m_timer;
    SeparationRequest m_req;
    State m_state = State::Idle;
    double m_progress = 0;
    std::string m_stage, m_error, m_outBuf, m_errBuf, m_errTail;
    std::vector<std::string> m_sources;
    bool m_sawDone = false;
    std::chrono::steady_clock::time_point m_t0, m_tSepStart;
    double m_pSepStart = -1;
    double m_elapsedFinal = 0;
    int m_retries = 0;                // automatic relaunches after a helper crash
};

} // namespace rm
