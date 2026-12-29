#include "stems/SeparationJob.h"
#include "app/FileOps.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "audio/AudioDecoder.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Recipe.h"
#include "stems/StemCache.h"

#include <wx/datetime.h>
#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>

namespace rm {
namespace {
wxString W(const std::string& s) { return wxString::FromUTF8(s); }

std::string JsonEscape(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (c == '\n') o += "\\n";
        else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

int StemRank(const std::string& n)
{
    static const char* order[] = {"guitar", "vocals", "drums", "bass", "piano", "other"};
    for (int i = 0; i < 6; ++i) if (n == order[i]) return i;
    return 6;
}
} // namespace

struct SeparationJob::Shared {
    std::atomic<bool> cancel{false};
    std::atomic<bool> finished{false};
    std::atomic<double> progress{0};
    std::atomic<int> phase{0};        // 0 preparing, 1 loading, 2 separating, 3 writing
    std::mutex mutex;
    std::string stage, error;
    bool ok = false;
    std::vector<std::string> sources;

    void setStage(const std::string& s)
    {
        std::lock_guard<std::mutex> lk(mutex);
        stage = s;
    }
};

std::vector<int> SeparationJob::PassesFor(int shifts)
{
    switch (std::clamp(shifts, 1, 4)) {
    case 1: return {0};
    case 2: return {0, 3};            // + polarity-inverted, channel-swapped pass
    case 3: return {0, 1, 2};
    default: return {0, 1, 2, 3};
    }
}

SeparationJob::SeparationJob() : m_timer(this)
{
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { poll(); });
    Bind(wxEVT_WEBREQUEST_STATE, &SeparationJob::onDownloadState, this);
    Bind(wxEVT_WEBREQUEST_DATA, &SeparationJob::onDownloadData, this);
}

SeparationJob::~SeparationJob()
{
    m_timer.Stop();
    if (m_request.IsOk() && m_downloading) m_request.Cancel();
    if (m_shared) m_shared->cancel = true;
    if (m_worker.joinable()) {
        Log("stems: stopping the separation (app closing)");
        m_worker.join();
        Log("stems: separation stopped");
    }
}

double SeparationJob::progress() const
{
    if (m_downloading && m_dlSpec) return double(m_dlBytes) / double(std::max<uint64_t>(1, m_dlSpec->bytes));
    return m_shared ? m_shared->progress.load() : 0.0;
}

std::string SeparationJob::stage() const
{
    if (m_downloading && m_dlSpec) {
        return wxString::Format("Downloading %s, first use only (%.0f of %.0f MB)", wxString::FromUTF8(m_dlSpec->title),
                                double(m_dlBytes) / 1e6, double(m_dlSpec->bytes) / 1e6).utf8_string();
    }
    if (!m_shared) return {};
    std::lock_guard<std::mutex> lk(m_shared->mutex);
    return m_shared->stage;
}

bool SeparationJob::start(const SeparationRequest& req)
{
    if (running()) { m_error = "a separation is already running"; return false; }
    if (m_worker.joinable()) m_worker.join();
    m_req = req;
    m_error.clear();
    m_pSepStart = -1;
    const sep::ModelSpec* spec = sep::FindModel(req.model);
    if (!spec) { m_error = "unknown separation model '" + req.model + "'"; m_state = State::Failed; return false; }
    if (!req.audio || req.audio->frames() <= 0) { m_error = "no audio to separate"; m_state = State::Failed; return false; }
    if (!sep::Separator::Available()) {
        m_error = sep::Separator::RuntimeInfo();
        m_state = State::Failed;
        return false;
    }
    m_sources = spec->stems;
    m_shared = std::make_shared<Shared>();
    m_state = State::Running;
    m_t0 = std::chrono::steady_clock::now();
    m_timer.Start(100);
    Log("stems: separation requested: model %s quality %d for %s -> %s", req.model.c_str(), req.shifts, req.input.c_str(),
        req.outDir.c_str());
    m_toDownload.clear();
    m_checkpoints.clear();
    for (const sep::ModelSpec* m : sep::RecipeModels(req.model, req.shifts)) {
        if (sep::ModelStore::Ready(*m)) continue;
        if (auto local = sep::ModelStore::FindLocalCheckpoint(*m); !local.empty()) {
            Log("stems: using local model checkpoint %s", local.c_str());
            m_checkpoints[m->id] = local;
        } else {
            m_toDownload.push_back(m);
        }
    }
    nextDownloadOrLaunch();
    if (onProgress) onProgress();
    return m_state == State::Running;
}

void SeparationJob::nextDownloadOrLaunch()
{
    if (m_state != State::Running) return;
    if (m_toDownload.empty()) { launchWorker(); return; }
    const sep::ModelSpec* next = m_toDownload.front();
    m_toDownload.erase(m_toDownload.begin());
    startDownload(*next);
}

void SeparationJob::startDownload(const sep::ModelSpec& spec)
{
    m_dlSpec = &spec;
    const wxString dir = W(sep::ModelStore::Dir(spec));
    if (!wxDirExists(dir)) wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    m_dlPath = sep::ModelStore::DownloadPath(spec);
    m_dlFile = std::make_unique<wxFFile>(W(m_dlPath + ".part"), "wb");
    if (!m_dlFile->IsOpened()) { finish(State::Failed, "cannot write " + m_dlPath + ".part"); return; }
    m_dlBytes = 0;
    m_dlOversize = false;
    m_request = wxWebSession::GetDefault().CreateRequest(this, W(spec.url));
    if (!m_request.IsOk()) { finish(State::Failed, "cannot create a download request (no network backend)"); return; }
    m_request.SetStorage(wxWebRequest::Storage_None);
    m_downloading = true;
    Log("stems: downloading %s (%.0f MB) from %s", spec.fileName.c_str(), double(spec.bytes) / 1e6, spec.url.c_str());
    m_request.Start();
}

void SeparationJob::onDownloadData(wxWebRequestEvent& e)
{
    if (!m_dlFile || !m_dlFile->IsOpened()) return;
    m_dlFile->Write(e.GetDataBuffer(), e.GetDataSize());
    m_dlBytes += e.GetDataSize();
    // The model's size is known: a server that sends more is not sending the model (and must not fill the disk
    // before the checksum is looked at).
    if (m_dlSpec && m_dlBytes > m_dlSpec->bytes && !m_dlOversize) {
        m_dlOversize = true;
        Log("stems: the download is larger than the model (%.0f MB): stopped", double(m_dlSpec->bytes) / 1e6);
        if (m_request.IsOk()) m_request.Cancel();   // the State_Cancelled event reports the failure
    }
}

void SeparationJob::onDownloadState(wxWebRequestEvent& e)
{
    switch (e.GetState()) {
    case wxWebRequest::State_Completed: {
        m_downloading = false;
        const int status = e.GetResponse().IsOk() ? e.GetResponse().GetStatus() : 0;
        const bool ok = m_dlFile && m_dlFile->Close() && status >= 200 && status < 300 && !m_dlOversize;
        m_dlFile.reset();
        if (m_state != State::Running) { RemoveFileIfExists(W(m_dlPath + ".part")); return; }
        if (!ok) {
            RemoveFileIfExists(W(m_dlPath + ".part"));
            finish(State::Failed, wxString::Format("model download failed (HTTP %d)", status).utf8_string());
            return;
        }
        if (!MoveFileOver(W(m_dlPath + ".part"), W(m_dlPath))) { finish(State::Failed, "cannot store the downloaded model"); return; }
        Log("stems: model downloaded (%.0f MB in %.0f s)", double(m_dlBytes) / 1e6, elapsedSeconds());
        m_checkpoints[m_dlSpec->id] = m_dlPath;
        nextDownloadOrLaunch();
        break;
    }
    case wxWebRequest::State_Failed:
    case wxWebRequest::State_Cancelled:
    case wxWebRequest::State_Unauthorized: {
        const bool canceled = (e.GetState() == wxWebRequest::State_Cancelled && !m_dlOversize) || m_state == State::Canceled;
        m_downloading = false;
        if (m_dlFile) m_dlFile->Close();
        m_dlFile.reset();
        RemoveFileIfExists(W(m_dlPath + ".part"));
        if (canceled) finish(State::Canceled);
        else if (m_dlOversize) finish(State::Failed, "model download failed: the server sent more data than the model has");
        else finish(State::Failed, "model download failed: " + e.GetErrorDescription().utf8_string() +
                                   " - check the internet connection and try again");
        break;
    }
    default: break;
    }
}

void SeparationJob::launchWorker()
{
    auto shared = m_shared;
    const SeparationRequest req = m_req;
    const auto checkpoints = m_checkpoints;
    m_worker = std::thread([shared, req, checkpoints] {
        auto fail = [&](const std::string& msg) {
            std::lock_guard<std::mutex> lk(shared->mutex);
            shared->error = msg;
        };
        const sep::ModelSpec& spec = *sep::FindModel(req.model);
        const auto t0 = std::chrono::steady_clock::now();
        do {
            bool prepared = true;
            for (const sep::ModelSpec* m : sep::RecipeModels(req.model, req.shifts)) {
                if (sep::ModelStore::Ready(*m)) continue;
                shared->setStage("Preparing " + m->title + " (first use only)");
                std::string err;
                auto it = checkpoints.find(m->id);
                const bool ok = it != checkpoints.end() &&
                                sep::ModelStore::Prepare(*m, it->second, [&](double f, const std::string& st) {
                                    shared->progress = f;
                                    shared->setStage(st + ": " + m->title + " (first use only)");
                                }, shared->cancel, err);
                if (!ok) { fail(err.empty() ? "model " + m->id + " is not available" : err); prepared = false; break; }
            }
            if (!prepared || shared->cancel) break;
            shared->phase = 1;
            shared->progress = 0;
            shared->setStage("Loading the model");
            sep::SeparatorOptions opt;
            opt.device = req.device;
            opt.cpuThreads = req.jobs;
            sep::RecipeRunner separator;
            std::string err;
            if (!separator.load(req.model, req.shifts, opt, err)) { fail(err); break; }
            if (shared->cancel) break;
            shared->phase = 2;
            shared->setStage("Separating on " + separator.devices());
            sep::SeparationResult res;
            const AudioData& a = *req.audio;
            if (!separator.run(a.samples.data(), a.frames(), res, [&](double f) { shared->progress = f; },
                               shared->cancel, err)) {
                if (!shared->cancel) fail(err);
                break;
            }
            const double sepSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            Log("stems: separated %.1f s of audio in %.1f s (%.2f x real time) on %s, chunks GPU %d / CPU %d", a.durationSeconds(),
                res.seconds, res.seconds / std::max(1e-9, a.durationSeconds()), res.devices.c_str(), res.chunksGpu, res.chunksCpu);
            {   // calibrate the time estimate shown before the next separation on this computer
                const double units = sep::WorkUnits(req.model, req.shifts, a.durationSeconds());
                if (units > 0 && a.durationSeconds() > 30) StemCache::RecordSpeed(req.shifts, res.seconds / units);
            }

            // ---- write the cache variant (temp dir, then rename) ----
            shared->phase = 3;
            shared->setStage("Writing stems");
            wxFileName out(W(req.outDir));
            const wxString parent = out.GetPath();
            wxFileName::Mkdir(parent, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
            const wxString tmp = parent + wxFILE_SEP_PATH + ".tmp-" + out.GetFullName() +
                                 wxString::Format("-%lu", (unsigned long)wxGetProcessId());
            if (wxDirExists(tmp)) wxFileName::Rmdir(tmp, wxPATH_RMDIR_RECURSIVE);
            if (!wxFileName::Mkdir(tmp, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) { fail("cannot create " + tmp.utf8_string()); break; }
            std::vector<size_t> order(res.stems.size());
            for (size_t i = 0; i < order.size(); ++i) order[i] = i;
            std::stable_sort(order.begin(), order.end(), [&](size_t x, size_t y) { return StemRank(res.stems[x]) < StemRank(res.stems[y]); });
            bool okWrite = true;
            std::vector<double> sum(size_t(a.frames()) * 2, 0.0);
            for (size_t i : order) {
                const auto& st = res.audio[i];
                for (size_t k = 0; k < st.size(); ++k) sum[k] += st[k];
                okWrite &= WriteWavFile((tmp + wxFILE_SEP_PATH + W(res.stems[i]) + ".wav").utf8_string(), st.data(), a.frames(),
                                        a.sampleRate, 2, true);
            }
            okWrite &= WriteWavFile((tmp + wxFILE_SEP_PATH + "mix.wav").utf8_string(), a.samples.data(), a.frames(), a.sampleRate, 2, true);
            double e = 0, d = 0;
            for (size_t k = 0; k < sum.size(); ++k) { e += double(a.samples[k]) * a.samples[k]; d += (sum[k] - a.samples[k]) * (sum[k] - a.samples[k]); }
            const double recon = d > 0 ? 10.0 * std::log10(std::max(e, 1e-20) / d) : 200.0;
            if (!okWrite) { wxFileName::Rmdir(tmp, wxPATH_RMDIR_RECURSIVE); fail("cannot write the stems (disk full?)"); break; }
            std::string srcs;
            for (size_t i : order) srcs += (srcs.empty() ? "\"" : ", \"") + res.stems[i] + "\"";
            const double total = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const std::string json = wxString::Format(
                "{\n  \"model\": \"%s\",\n  \"model_title\": \"%s\",\n  \"engine\": \"riffrider-native (%s)\",\n"
                "  \"devices\": \"%s\",\n  \"chunks_gpu\": %d,\n  \"chunks_cpu\": %d,\n  \"overlap\": 2,\n"
                "  \"shifts\": %d,\n  \"sources\": [%s],\n  \"frames\": %lld,\n  \"sample_rate\": %d,\n"
                "  \"seconds\": %.2f,\n  \"separation_seconds\": %.2f,\n  \"audio_seconds\": %.3f,\n"
                "  \"reconstruction_db\": %.3f,\n  \"input\": \"%s\",\n  \"hash\": \"%s\",\n  \"created\": \"%s\"\n}\n",
                JsonEscape(spec.id), JsonEscape(spec.title), JsonEscape(sep::Separator::RuntimeInfo()), JsonEscape(res.devices),
                res.chunksGpu, res.chunksCpu, req.shifts, srcs, static_cast<long long>(a.frames()), a.sampleRate, total,
                res.seconds, a.durationSeconds(), recon, JsonEscape(req.input), JsonEscape(req.hash),
                wxDateTime::Now().FormatISOCombined(' ')).utf8_string();
            {
                wxFFile jf(tmp + wxFILE_SEP_PATH + "stems.json", "wb");
                if (!jf.IsOpened() || !jf.Write(json.data(), json.size())) { okWrite = false; }
            }
            if (!okWrite) { wxFileName::Rmdir(tmp, wxPATH_RMDIR_RECURSIVE); fail("cannot write stems.json"); break; }
            if (wxDirExists(W(req.outDir))) wxFileName::Rmdir(W(req.outDir), wxPATH_RMDIR_RECURSIVE);
            if (!wxRenameFile(tmp, W(req.outDir))) { wxFileName::Rmdir(tmp, wxPATH_RMDIR_RECURSIVE); fail("cannot move the stems into the cache"); break; }
            (void)sepSeconds;
            std::lock_guard<std::mutex> lk(shared->mutex);
            shared->ok = true;
        } while (false);
        shared->finished = true;
    });
}

void SeparationJob::cancel()
{
    if (!running()) return;
    Log("stems: canceling separation");
    m_state = State::Canceled;
    if (m_downloading && m_request.IsOk()) { m_request.Cancel(); return; }   // State_Cancelled event finishes
    if (m_shared) {
        m_shared->cancel = true;
        m_shared->setStage("Canceling");
    }
    if (onProgress) onProgress();
}

double SeparationJob::elapsedSeconds() const
{
    if (m_state == State::Idle) return 0;
    if (m_state != State::Running && m_state != State::Canceled) return m_elapsedFinal;
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - m_t0).count();
}

double SeparationJob::etaSeconds() const
{
    if (!running() || m_downloading || !m_shared || m_shared->phase.load() != 2 || m_pSepStart < 0) return -1;
    const double p = m_shared->progress.load();
    if (p - m_pSepStart < 0.02) return -1;
    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_tSepStart).count();
    const double rate = (p - m_pSepStart) / std::max(1e-3, dt);
    return (1.0 - p) / std::max(1e-6, rate);
}

void SeparationJob::poll()
{
    if (m_shared && m_shared->phase.load() == 2 && m_pSepStart < 0) {
        m_pSepStart = m_shared->progress.load();
        m_tSepStart = std::chrono::steady_clock::now();
    }
    if (m_shared && m_shared->finished.load()) {
        if (m_worker.joinable()) m_worker.join();
        std::string err;
        bool ok;
        {
            std::lock_guard<std::mutex> lk(m_shared->mutex);
            err = m_shared->error;
            ok = m_shared->ok;
        }
        if (m_state == State::Canceled || (m_shared->cancel && !ok)) finish(State::Canceled);
        else finish(ok ? State::Done : State::Failed, ok ? std::string() : (err.empty() ? std::string("separation failed") : err));
        return;
    }
    if (m_state == State::Running && onProgress) onProgress();
}

void SeparationJob::finish(State s, const std::string& error)
{
    m_timer.Stop();
    m_downloading = false;
    m_elapsedFinal = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_t0).count();
    m_state = s;
    if (!error.empty()) m_error = error;
    Log("stems: separation %s after %.1f s%s%s", s == State::Done ? "done" : s == State::Canceled ? "canceled" : "FAILED",
        m_elapsedFinal, m_error.empty() ? "" : ": ", m_error.c_str());
    if (onFinished) onFinished(s);
}

} // namespace rm
