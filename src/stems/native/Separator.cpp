#include "stems/native/Separator.h"
#include "app/Log.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Stft.h"

#include <wx/string.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

#if RM_HAVE_ONNXRUNTIME
#include <onnxruntime_cxx_api.h>
#ifdef _WIN32
#include <dml_provider_factory.h>
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#endif
#ifdef __APPLE__
#include <pthread.h>
#endif
#endif

namespace rm::sep {

#if RM_HAVE_ONNXRUNTIME

namespace {

Ort::Env& Env()
{
    static Ort::Env env(ORT_LOGGING_LEVEL_WARNING, "riffrider");
    return env;
}

// ORT worker threads run below normal priority so playback, the audio thread and the UI stay
// smooth while a song is being separated in the background.
struct LowPrioThread {
    OrtThreadWorkerFn fn;
    void* param;
    std::thread t;
};

OrtCustomThreadHandle CreateLowPrioThread(void*, OrtThreadWorkerFn fn, void* param)
{
    auto* h = new LowPrioThread{fn, param, {}};
    h->t = std::thread([h] {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
        pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
        h->fn(h->param);
    });
    return reinterpret_cast<OrtCustomThreadHandle>(h);
}

void JoinLowPrioThread(OrtCustomThreadHandle handle)
{
    auto* h = reinterpret_cast<LowPrioThread*>(const_cast<OrtCustomHandleType*>(handle));
    if (h->t.joinable()) h->t.join();
    delete h;
}

void LowerCurrentThreadPriority()
{
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#elif defined(__APPLE__)
    pthread_set_qos_class_self_np(QOS_CLASS_UTILITY, 0);
#endif
}

#ifdef _WIN32
std::wstring OrtPath(const std::string& utf8) { return wxString::FromUTF8(utf8).ToStdWstring(); }
#else
std::string OrtPath(const std::string& utf8) { return utf8; }
#endif

int DefaultCpuThreads()
{
    // All logical cores: measured ~8% faster than physical cores only, and the threads run below
    // normal priority, so the UI and the (higher-priority) audio thread are not starved.
    return int(std::max(1u, std::thread::hardware_concurrency()));
}

// True if the default GPU shares system memory (integrated / UMA). On such GPUs DirectML is slower than
// the CPU for this model and competes with it for the same memory bandwidth and power budget
// (measured on a Ryzen 7 6800U / Radeon 680M), so Auto runs on the CPU only there.
bool DefaultGpuIsIntegrated(std::string& name)
{
#ifdef _WIN32
    bool uma = true;   // unknown -> treat as integrated (CPU only)
    HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);     // system folder only
    HMODULE d3d12 = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    using CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    auto createDevice = d3d12 ? reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d12, "D3D12CreateDevice")) : nullptr;
    IDXGIFactory1* f = nullptr;
    if (createFactory && createDevice && SUCCEEDED(createFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f))) && f) {
        IDXGIAdapter1* a = nullptr;
        if (SUCCEEDED(f->EnumAdapters1(0, &a)) && a) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(a->GetDesc1(&d))) name = wxString(d.Description).utf8_string();
            ID3D12Device* dev = nullptr;
            if (SUCCEEDED(createDevice(a, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))) && dev) {
                D3D12_FEATURE_DATA_ARCHITECTURE arch{};
                if (SUCCEEDED(dev->CheckFeatureSupport(D3D12_FEATURE_ARCHITECTURE, &arch, sizeof arch))) uma = arch.UMA != FALSE;
                dev->Release();
            }
            a->Release();
        }
        f->Release();
    }
    if (d3d12) FreeLibrary(d3d12);
    if (dxgi) FreeLibrary(dxgi);
    return uma;
#else
    (void)name;
    return true;
#endif
}

} // namespace

struct Separator::Impl {
    struct Worker {
        std::unique_ptr<Ort::Session> session;
        std::string name;
        bool gpu = false;
        std::unique_ptr<Ort::RunOptions> run;
        int chunks = 0;
        std::shared_ptr<std::atomic<double>> avgSeconds = std::make_shared<std::atomic<double>>(0.0);   // mean s per chunk (0 = none yet)
    };
    std::vector<Worker> workers;
    const ModelSpec* model = nullptr;
    SeparatorOptions opt;
    int frames = 0, features = 0, stems = 0, chunk = 0;
    std::string inName, outName;
};

Separator::Separator() : m(std::make_unique<Impl>()) {}
Separator::~Separator() = default;

bool Separator::Available() { return true; }

std::string Separator::RuntimeInfo()
{
    std::string s = "ONNX Runtime " + std::string(Ort::GetVersionString());
    try {
        auto eps = Ort::GetAvailableProviders();
        s += " (";
        for (size_t i = 0; i < eps.size(); ++i) s += (i ? ", " : "") + eps[i];
        s += ")";
    } catch (...) {
    }
    return s;
}

std::string Separator::devices() const
{
    std::string s;
    for (const auto& w : m->workers) s += (s.empty() ? "" : " + ") + w.name;
    return s;
}

bool Separator::load(const ModelSpec& spec, const SeparatorOptions& opt, std::string& error)
{
    m->workers.clear();
    m->model = &spec;
    m->opt = opt;
    m->chunk = opt.chunk > 0 && !opt.cpuGraphPath.empty() ? opt.chunk : spec.chunk;
    m->frames = m->chunk / spec.hop + 1;
    m->features = (spec.nfft / 2 + 1) * 2 * 2;
    m->stems = int(spec.stems.size());
    const auto path = OrtPath(ModelStore::ModelPath(spec));

    auto check = [&](Ort::Session& s) {
        if (s.GetInputCount() != 1 || s.GetOutputCount() != 1) throw std::runtime_error("unexpected model I/O");
        auto in = s.GetInputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        auto out = s.GetOutputTypeInfo(0).GetTensorTypeAndShapeInfo().GetShape();
        if (in.size() != 3 || in[1] != m->frames || in[2] != m->features || out.size() != 4 || out[1] != m->stems)
            throw std::runtime_error("model graph does not match its spec (frames/features/stems)");
        Ort::AllocatorWithDefaultOptions alloc;
        m->inName = s.GetInputNameAllocated(0, alloc).get();
        m->outName = s.GetOutputNameAllocated(0, alloc).get();
    };

    bool wantGpu = opt.device != Device::Cpu && opt.cpuGraphPath.empty();
    const bool wantCpu = opt.device != Device::Gpu || !opt.cpuGraphPath.empty();
    if (opt.device == Device::Auto && opt.cpuGraphPath.empty()) {
#ifdef _WIN32
        std::string gpu;
        wantGpu = !DefaultGpuIsIntegrated(gpu);   // discrete GPU: worth running chunks on it as well
        Log("stems: default GPU \"%s\" is %s -> %s", gpu.c_str(), wantGpu ? "discrete" : "integrated (shared memory)",
            wantGpu ? "DirectML + CPU" : "CPU only (an integrated GPU is slower than the CPU for this model)");
#elif defined(__APPLE__)
        wantGpu = true;           // Apple silicon: CoreML (GPU + Neural Engine) alongside the CPU
#else
        wantGpu = false;
#endif
    }
    std::string gpuError;
    if (wantGpu) {
        try {
            Ort::SessionOptions so;
            so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            so.SetIntraOpNumThreads(1);
            so.SetCustomCreateThreadFn(CreateLowPrioThread);
            so.SetCustomJoinThreadFn(JoinLowPrioThread);
            std::string name;
#ifdef _WIN32
            so.DisableMemPattern();
            so.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
            Ort::ThrowOnError(OrtSessionOptionsAppendExecutionProvider_DML(so, 0));
            name = "DirectML GPU";
#elif defined(__APPLE__)
            so.AppendExecutionProvider("CoreML", {{"ModelFormat", "MLProgram"}, {"MLComputeUnits", "ALL"}});
            name = "CoreML";
#else
            throw std::runtime_error("no GPU execution provider in this build");
#endif
            const auto t0 = std::chrono::steady_clock::now();
            auto s = std::make_unique<Ort::Session>(Env(), path.c_str(), so);
            check(*s);
            Log("stems: %s session ready in %.1f s", name.c_str(),
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            Impl::Worker w;
            w.session = std::move(s);
            w.name = name;
            w.gpu = true;
            m->workers.push_back(std::move(w));
        } catch (const std::exception& e) {
            gpuError = e.what();
            Log("stems: GPU session unavailable (%s)", gpuError.c_str());
        }
    }
    if (wantCpu || m->workers.empty()) {
        try {
            const int threads = opt.cpuThreads > 0 ? opt.cpuThreads : DefaultCpuThreads();
            Ort::SessionOptions so;
            so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
            so.SetIntraOpNumThreads(threads);
            so.SetInterOpNumThreads(1);
            so.DisableMemPattern();   // measured: same speed, lower peak memory (~3.5 GB for SW)
            so.SetCustomCreateThreadFn(CreateLowPrioThread);
            so.SetCustomJoinThreadFn(JoinLowPrioThread);
            const auto t0 = std::chrono::steady_clock::now();
            const auto cpuPath = OrtPath(opt.cpuGraphPath.empty() ? ModelStore::CpuModelPath(spec) : opt.cpuGraphPath);
            auto s = std::make_unique<Ort::Session>(Env(), cpuPath.c_str(), so);
            check(*s);
            Log("stems: CPU session (%d threads) ready in %.1f s", threads,
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
            Impl::Worker w;
            w.session = std::move(s);
            w.name = "CPU (" + std::to_string(threads) + " threads)";
            m->workers.push_back(std::move(w));
        } catch (const std::exception& e) {
            error = std::string("cannot load the separation model: ") + e.what();
            if (!gpuError.empty()) error += " (GPU: " + gpuError + ")";
            return m->workers.size() > 0 ? true : false;
        }
    }
    if (m->workers.empty()) { error = "no execution device available: " + gpuError; return false; }
    return true;
}

bool Separator::separate(const float* interleaved, int64_t frames64, SeparationResult& out, const Progress& progress,
                         const std::atomic<bool>& cancel, std::string& error)
{
    if (m->workers.empty() || !m->model) { error = "model not loaded"; return false; }
    const ModelSpec& spec = *m->model;
    const auto t0 = std::chrono::steady_clock::now();
    const int chunk = m->chunk;
    const int overlap = std::max(1, m->opt.overlap);
    const int step = chunk / overlap;
    const int fade = chunk / 10;
    const int border = chunk - step;
    const int64_t L0 = frames64;
    if (L0 <= 0) { error = "empty audio"; return false; }
    const bool padBorders = L0 > 2 * int64_t(border) && border > 0;
    const int64_t L = padBorders ? L0 + 2 * int64_t(border) : L0;

    // Planar, border-reflected mix.
    std::vector<float> mix[2];
    for (int c = 0; c < 2; ++c) {
        mix[c].resize(size_t(L));
        for (int64_t i = 0; i < L; ++i) {
            int64_t j = padBorders ? i - border : i;
            if (j < 0) j = -j;
            if (j >= L0) j = 2 * (L0 - 1) - j;
            j = std::clamp<int64_t>(j, 0, L0 - 1);
            mix[c][size_t(i)] = interleaved[size_t(j) * 2 + size_t(c)];
        }
    }

    std::vector<int64_t> starts;
    for (int64_t i = 0; i < L; i += step) starts.push_back(i);
    const int nChunks = int(starts.size());
    const std::vector<int>& passes = m->opt.passes.empty() ? std::vector<int>{0} : m->opt.passes;
    const int nPass = int(passes.size());
    const int total = nChunks * nPass;

    std::vector<float> window(size_t(chunk), 1.f);
    for (int k = 0; k < fade; ++k) {
        window[size_t(k)] = fade > 1 ? float(k) / float(fade - 1) : 1.f;
        window[size_t(chunk - fade + k)] = fade > 1 ? 1.f - float(k) / float(fade - 1) : 1.f;
    }
    auto windowFor = [&](int ci, int k) {
        if (ci == 0 && k < fade) return 1.f;
        if (ci == nChunks - 1 && k >= chunk - fade) return 1.f;
        return window[size_t(k)];
    };
    std::vector<float> counter(size_t(L), 0.f);
    for (int ci = 0; ci < nChunks; ++ci) {
        const int n = int(std::min<int64_t>(chunk, L - starts[size_t(ci)]));
        for (int k = 0; k < n; ++k) counter[size_t(starts[size_t(ci)] + k)] += windowFor(ci, k);
    }

    const int S = m->stems;
    std::vector<std::vector<float>> acc(size_t(S) * 2, std::vector<float>(size_t(L), 0.f));
    std::mutex accMutex;
    std::atomic<int> next{0}, done{0};
    std::atomic<bool> failed{false};
    std::string workerError;
    const Stft stft(spec.nfft, spec.hop);
    const int T = m->frames, F = m->features;

    auto work = [&](Impl::Worker& w) {
        LowerCurrentThreadPriority();
        std::vector<float> inL(static_cast<size_t>(chunk)), inR(static_cast<size_t>(chunk)), spec_(size_t(T) * F), mask(size_t(S) * T * F),
            y(size_t(T) * F), outL(static_cast<size_t>(chunk)), outR(static_cast<size_t>(chunk)), scratch;
        Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
        const int64_t inShape[3] = {1, T, F};
        const int64_t outShape[4] = {1, S, T, F};
        const char* inNames[] = {m->inName.c_str()};
        const char* outNames[] = {m->outName.c_str()};
        for (;;) {
            if (cancel || failed) return;
            // Tail rule with two devices: do not start one of the last items if a faster device would
            // finish all of them before this one finished a single item.
            if (m->workers.size() > 1 && w.avgSeconds->load() > 0) {
                const int remaining = total - next.load();
                bool leave = false;
                for (const auto& o : m->workers)
                    leave |= &o != &w && o.avgSeconds->load() > 0 && o.avgSeconds->load() < w.avgSeconds->load() &&
                             remaining * o.avgSeconds->load() <= w.avgSeconds->load();
                if (leave) return;
            }
            const auto tItem = std::chrono::steady_clock::now();
            const int item = next.fetch_add(1);
            if (item >= total) return;
            const int pass = passes[size_t(item / nChunks)];
            const int ci = item % nChunks;
            const int64_t s0 = starts[size_t(ci)];
            const int n = int(std::min<int64_t>(chunk, L - s0));
            const bool neg = pass & 1, swap = (pass & 2) != 0;
            // chunk with MSST padding: reflect if more than half a chunk is real audio, else zeros
            for (int k = 0; k < chunk; ++k) {
                float l = 0.f, r = 0.f;
                int j = k;
                if (j >= n) j = (n > chunk / 2) ? 2 * (n - 1) - j : -1;
                if (j >= 0 && j < n) { l = mix[0][size_t(s0 + j)]; r = mix[1][size_t(s0 + j)]; }
                if (swap) std::swap(l, r);
                if (neg) { l = -l; r = -r; }
                inL[size_t(k)] = l;
                inR[size_t(k)] = r;
            }
            stft.forward(inL.data(), inR.data(), chunk, spec_.data());
            try {
                Ort::Value in = Ort::Value::CreateTensor<float>(mem, spec_.data(), spec_.size(), inShape, 3);
                Ort::Value outV = Ort::Value::CreateTensor<float>(mem, mask.data(), mask.size(), outShape, 4);
                w.session->Run(*w.run, inNames, &in, 1, outNames, &outV, 1);
            } catch (const std::exception& e) {
                if (cancel) return;
                std::lock_guard<std::mutex> lk(accMutex);
                if (!failed) { workerError = std::string(w.name) + ": " + e.what(); failed = true; }
                return;
            }
            std::lock_guard<std::mutex> lk(accMutex);   // iSTFT inside the lock keeps memory small; it is ~2% of the time
            for (int s = 0; s < S; ++s) {
                const float* mk = mask.data() + size_t(s) * T * F;
                for (int t = 0; t < T; ++t) {
                    const size_t base = size_t(t) * F;
                    for (int q = 0; q < F; q += 2) {
                        const float a = spec_[base + q], b = spec_[base + q + 1];
                        const float c = mk[base + q], d = mk[base + q + 1];
                        y[base + q] = a * c - b * d;
                        y[base + q + 1] = a * d + b * c;
                    }
                    y[base + 0] = y[base + 1] = y[base + 2] = y[base + 3] = 0.f;   // zero_dc
                }
                stft.inverse(y.data(), chunk, outL.data(), outR.data(), scratch);
                float* dl = acc[size_t(s) * 2].data() + s0;
                float* dr = acc[size_t(s) * 2 + 1].data() + s0;
                const float sign = neg ? -1.f : 1.f;
                const float* srcL = swap ? outR.data() : outL.data();
                const float* srcR = swap ? outL.data() : outR.data();
                for (int k = 0; k < n; ++k) {
                    const float wv = windowFor(ci, k) * sign;
                    dl[k] += srcL[k] * wv;
                    dr[k] += srcR[k] * wv;
                }
            }
            ++w.chunks;
            const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - tItem).count();
            *w.avgSeconds = (w.avgSeconds->load() * (w.chunks - 1) + dt) / w.chunks;
            ++done;
        }
    };

    for (auto& w : m->workers) {
        w.run = std::make_unique<Ort::RunOptions>();
        w.chunks = 0;
        *w.avgSeconds = 0;
    }
    std::atomic<int> running{int(m->workers.size())};
    std::vector<std::thread> threads;
    for (auto& w : m->workers)
        threads.emplace_back([&work, &running, &w] { work(w); --running; });
    int reported = -1;
    bool terminated = false;
    while (running.load() > 0) {
        const int d = done.load();
        if (progress && d != reported) { reported = d; progress(double(d) / double(total)); }
        if ((cancel || failed) && !terminated) {
            for (auto& w : m->workers) w.run->SetTerminate();   // aborts a Run() in flight
            terminated = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    for (auto& t : threads) if (t.joinable()) t.join();
    if (cancel) { error = "canceled"; return false; }
    if (failed) { error = workerError; return false; }
    if (done.load() != total) { error = "separation incomplete"; return false; }

    out.stems = spec.stems;
    out.audio.assign(size_t(S), std::vector<float>(size_t(L0) * 2));
    const int64_t off = padBorders ? border : 0;
    for (int s = 0; s < S; ++s) {
        const float* l = acc[size_t(s) * 2].data();
        const float* r = acc[size_t(s) * 2 + 1].data();
        float* o = out.audio[size_t(s)].data();
        for (int64_t i = 0; i < L0; ++i) {
            const float c = counter[size_t(i + off)] * float(nPass);
            const float g = c > 0.f ? 1.f / c : 0.f;
            float a = l[size_t(i + off)] * g, b = r[size_t(i + off)] * g;
            if (!std::isfinite(a)) a = 0.f;
            if (!std::isfinite(b)) b = 0.f;
            o[size_t(i) * 2] = a;
            o[size_t(i) * 2 + 1] = b;
        }
        acc[size_t(s) * 2].clear(); acc[size_t(s) * 2].shrink_to_fit();
        acc[size_t(s) * 2 + 1].clear(); acc[size_t(s) * 2 + 1].shrink_to_fit();
    }
    out.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    out.devices = devices();
    out.chunksGpu = out.chunksCpu = 0;
    for (auto& w : m->workers) (w.gpu ? out.chunksGpu : out.chunksCpu) += w.chunks;
    return true;
}

#else  // !RM_HAVE_ONNXRUNTIME

struct Separator::Impl {};
Separator::Separator() : m(std::make_unique<Impl>()) {}
Separator::~Separator() = default;
bool Separator::Available() { return false; }
std::string Separator::RuntimeInfo() { return "built without ONNX Runtime"; }
std::string Separator::devices() const { return {}; }
bool Separator::load(const ModelSpec&, const SeparatorOptions&, std::string& error)
{
    error = "this build has no ONNX Runtime (stem separation unavailable)";
    return false;
}
bool Separator::separate(const float*, int64_t, SeparationResult&, const Progress&, const std::atomic<bool>&, std::string& error)
{
    error = "this build has no ONNX Runtime";
    return false;
}

#endif

} // namespace rm::sep
