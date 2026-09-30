#include "stems/SeparationJob.h"
#include "app/AppContext.h"
#include "app/Log.h"

#include <wx/filename.h>
#include <wx/process.h>
#include <wx/stdpaths.h>
#include <wx/stream.h>
#include <wx/utils.h>

#include <cstdlib>

namespace rm {
namespace {
wxString W(const std::string& s) { return wxString::FromUTF8(s); }
}

SeparationJob::SeparationJob() : m_timer(this)
{
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { poll(); });
    Bind(wxEVT_END_PROCESS, [this](wxProcessEvent& e) {
        drain();
        wxProcess* p = m_proc;
        m_proc = nullptr;
        m_timer.Stop();
        if (p) CallAfter([p] { delete p; });
        const int code = e.GetExitCode();
        // Remove a temp dir left by a killed run (the helper renames it away on success).
        if (!m_req.outDir.empty() && m_pid) {
            wxFileName out(W(m_req.outDir));
            const wxString tmp = out.GetPath() + wxFILE_SEP_PATH + ".tmp-" + out.GetFullName() +
                                 wxString::Format("-%ld", m_pid);
            if (wxDirExists(tmp)) wxFileName::Rmdir(tmp, wxPATH_RMDIR_RECURSIVE);
        }
        if (m_state == State::Cancelled) { finish(State::Cancelled); return; }
        if (m_sawDone && code == 0 && wxDirExists(W(m_req.outDir))) { finish(State::Done); return; }
        if (m_error.empty() && !m_sawDone && m_retries < 1) {
            // A native crash (no ERROR line) is usually transient (e.g. memory pressure): retry once.
            ++m_retries;
            Log("stems: helper crashed (exit 0x%08X), retrying once", unsigned(code));
            m_state = State::Idle;
            if (launch()) return;
        }
        if (m_error.empty())
            m_error = wxString::Format("separation helper exited with code 0x%08X%s%s", unsigned(code),
                                       m_errTail.empty() ? "" : ": ", W(m_errTail)).utf8_string();
        finish(State::Failed);
    });
}

SeparationJob::~SeparationJob()
{
    m_timer.Stop();
    if (m_proc) {
        m_proc->Detach();                   // deletes itself when the child exits
        wxProcess::Kill(m_pid, wxSIGKILL, wxKILL_CHILDREN);
        m_proc = nullptr;
    }
}

std::string SeparationJob::PythonExe()
{
    wxString env;
    if (wxGetEnv("RIFFMASTER_PYTHON", &env) && !env.empty()) return env.utf8_string();
    const wxString deps = W(AppContext::Get().depsDir());
#ifdef _WIN32
    return (deps + "\\venv\\Scripts\\python.exe").utf8_string();
#else
    return (deps + "/venv/bin/python").utf8_string();
#endif
}

std::string SeparationJob::ScriptPath()
{
    const wxFileName exe(wxStandardPaths::Get().GetExecutablePath());
    const wxString nextToExe = exe.GetPath() + wxFILE_SEP_PATH + "python" + wxFILE_SEP_PATH + "separate.py";
    if (wxFileExists(nextToExe)) return nextToExe.utf8_string();
    wxFileName src(W(RIFFMASTER_SOURCE_DIR "/src/stems/python/separate.py"));
    src.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
    return src.GetFullPath().utf8_string();
}

bool SeparationJob::start(const SeparationRequest& req)
{
    if (running()) { m_error = "a separation is already running"; return false; }
    m_req = req;
    m_retries = 0;
    return launch();
}

bool SeparationJob::launch()
{
    const SeparationRequest& req = m_req;
    m_state = State::Idle;
    m_progress = 0;
    m_stage = "Starting";
    m_error.clear();
    m_outBuf.clear(); m_errBuf.clear(); m_errTail.clear();
    m_sources.clear();
    m_sawDone = false;
    m_pSepStart = -1;

    const wxString py = W(PythonExe()), script = W(ScriptPath());
    if (!wxFileExists(py)) { m_error = "Python not found: " + py.utf8_string(); m_state = State::Failed; return false; }
    if (!wxFileExists(script)) { m_error = "separate.py not found: " + script.utf8_string(); m_state = State::Failed; return false; }

    std::vector<wxString> args = {py, "-u", script, "--input", W(req.input), "--out", W(req.outDir),
                                  "--model", W(req.model), "--shifts", wxString::Format("%d", req.shifts),
                                  "--hash", W(req.hash)};
    if (req.jobs > 0) { args.push_back("--jobs"); args.push_back(wxString::Format("%d", req.jobs)); }
    std::vector<const wchar_t*> argv;
    for (const auto& a : args) argv.push_back(a.wc_str());
    argv.push_back(nullptr);

    wxExecuteEnv env;
    wxGetEnvMap(&env.env);
    env.env["RIFFMASTER_DEPS"] = W(AppContext::Get().depsDir());
    env.env["PYTHONUNBUFFERED"] = "1";
    env.env["PYTHONIOENCODING"] = "utf-8";

    m_proc = new wxProcess(this);
    m_proc->Redirect();
    m_pid = wxExecute(argv.data(), wxEXEC_ASYNC | wxEXEC_HIDE_CONSOLE | wxEXEC_MAKE_GROUP_LEADER, m_proc, &env);
    if (m_pid <= 0) {
        delete m_proc;
        m_proc = nullptr;
        m_error = "could not start " + py.utf8_string();
        m_state = State::Failed;
        return false;
    }
    Log("stems: started separation pid %ld model %s shifts %d -> %s", m_pid, req.model.c_str(), req.shifts,
        req.outDir.c_str());
    m_state = State::Running;
    m_t0 = std::chrono::steady_clock::now();
    m_timer.Start(100);
    if (onProgress) onProgress();
    return true;
}

void SeparationJob::cancel()
{
    if (!running() || !m_proc) return;
    Log("stems: cancelling separation pid %ld", m_pid);
    m_state = State::Cancelled;
    m_stage = "Cancelling";
    wxProcess::Kill(m_pid, wxSIGKILL, wxKILL_CHILDREN);
    if (onProgress) onProgress();
}

double SeparationJob::elapsedSeconds() const
{
    if (m_state == State::Idle) return 0;
    if (m_state != State::Running && m_state != State::Cancelled) return m_elapsedFinal;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_t0).count();
}

double SeparationJob::etaSeconds() const
{
    if (!running() || m_pSepStart < 0 || m_progress - m_pSepStart < 0.02) return -1;
    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_tSepStart).count();
    const double rate = (m_progress - m_pSepStart) / std::max(1e-3, dt);
    return (1.0 - m_progress) / std::max(1e-6, rate);
}

void SeparationJob::poll()
{
    drain();
}

void SeparationJob::drain()
{
    if (!m_proc) return;
    auto pump = [](wxInputStream* is, bool avail, std::string& buf, auto&& onLine) {
        if (!is) return;
        // CanRead() guarantees at least one byte, so single-byte reads never block the UI.
        for (int guard = 0; avail && guard < (1 << 16) && is->CanRead(); ++guard) {
            const int c = is->GetC();
            if (c == wxEOF) break;
            buf.push_back(char(c));
        }
        size_t nl;
        while ((nl = buf.find('\n')) != std::string::npos) {
            std::string line = buf.substr(0, nl);
            buf.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            onLine(line);
        }
    };
    pump(m_proc->GetInputStream(), m_proc->IsInputAvailable(), m_outBuf,
         [this](const std::string& l) { handleLine(l); });
    pump(m_proc->GetErrorStream(), m_proc->IsErrorAvailable(), m_errBuf, [this](const std::string& l) {
        if (l.empty()) return;
        Log("stems[py] %s", l.c_str());
        m_errTail = l;
    });
}

void SeparationJob::handleLine(const std::string& line)
{
    if (line.rfind("PROGRESS ", 0) == 0) {
        m_progress = std::clamp(std::atof(line.c_str() + 9), 0.0, 1.0);
        if (m_pSepStart < 0 && m_progress >= 0.05) {
            m_pSepStart = m_progress;
            m_tSepStart = std::chrono::steady_clock::now();
        }
    } else if (line.rfind("STAGE ", 0) == 0) {
        m_stage = line.substr(6);
        Log("stems: %s", m_stage.c_str());
    } else if (line.rfind("INFO sources ", 0) == 0) {
        m_sources.clear();
        std::string s = line.substr(13);
        size_t p = 0;
        while (p <= s.size()) {
            const size_t c = s.find(',', p);
            m_sources.push_back(s.substr(p, c == std::string::npos ? std::string::npos : c - p));
            if (c == std::string::npos) break;
            p = c + 1;
        }
    } else if (line == "DONE") {
        m_sawDone = true;
    } else if (line.rfind("ERROR ", 0) == 0) {
        m_error = line.substr(6);
        Log("stems: helper error: %s", m_error.c_str());
    } else if (!line.empty()) {
        Log("stems[py] %s", line.c_str());
    }
    if (m_state == State::Running && onProgress) onProgress();
}

void SeparationJob::finish(State s)
{
    m_elapsedFinal = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_t0).count();
    m_state = s;
    if (s == State::Done) m_progress = 1.0;
    Log("stems: separation %s after %.1f s%s%s",
        s == State::Done ? "done" : s == State::Cancelled ? "cancelled" : "FAILED", m_elapsedFinal,
        m_error.empty() ? "" : ": ", m_error.c_str());
    if (onFinished) onFinished(s);
}

} // namespace rm
