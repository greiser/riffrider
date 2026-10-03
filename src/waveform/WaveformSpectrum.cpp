#include "waveform/WaveformSpectrum.h"
#include "waveform/WaveformRaster.h"   // ParallelFor

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <numbers>

namespace rm {

namespace {

// Iterative radix-2 complex FFT (forward), split re/im arrays.
struct Fft {
    int m = 0;
    std::vector<int> rev;
    std::vector<float> cs, sn;   // cos/sin(2 pi k / m), k < m/2
    explicit Fft(int size = 0) : m(size)
    {
        if (m <= 0) return;
        rev.resize(size_t(m));
        int bits = 0;
        while ((1 << bits) < m) ++bits;
        for (int i = 0; i < m; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            rev[size_t(i)] = r;
        }
        cs.resize(size_t(m / 2));
        sn.resize(size_t(m / 2));
        for (int k = 0; k < m / 2; ++k) {
            const double a = 2.0 * std::numbers::pi * k / m;
            cs[size_t(k)] = float(std::cos(a));
            sn[size_t(k)] = float(std::sin(a));
        }
    }
    void run(float* re, float* im) const
    {
        for (int i = 0; i < m; ++i) {
            const int j = rev[size_t(i)];
            if (i < j) { std::swap(re[i], re[j]); std::swap(im[i], im[j]); }
        }
        for (int len = 2; len <= m; len <<= 1) {
            const int half = len >> 1, step = m / len;
            for (int i = 0; i < m; i += len) {
                for (int k = 0; k < half; ++k) {
                    const float wr = cs[size_t(k * step)], wi = -sn[size_t(k * step)];
                    const int a = i + k, b = a + half;
                    const float tr = re[b] * wr - im[b] * wi;
                    const float ti = re[b] * wi + im[b] * wr;
                    re[b] = re[a] - tr; im[b] = im[a] - ti;
                    re[a] += tr; im[a] += ti;
                }
            }
        }
    }
};

constexpr int kSizes[3] = {4096, 2048, 1024};

} // namespace

// One analysis "plan": FFTs, windows and the linear -> log bin maps.
struct Spectrogram::Analyzer {
    struct Size {
        int n = 0;
        Fft fft;
        std::vector<float> win;
        std::vector<float> twr, twi;   // e^{-2 pi i k / n}, k <= n/2
        float dbOffset = 0;            // 20 log10(2 / sum(win))
    };
    struct BinMap { int lo, hi; float frac; };   // lo<=hi: max over [lo,hi]; else interp at lo+frac
    Size sizes[3];
    std::vector<BinMap> maps[3];
    std::vector<float> weight[3];
    int bins = 0;
    double sr = 44100;

    struct Scratch {
        std::vector<float> re, im, pw;
        std::vector<float> db[3];
    };

    Analyzer(double sampleRate, int nbins) : bins(nbins), sr(sampleRate)
    {
        for (int s = 0; s < 3; ++s) {
            Size& z = sizes[s];
            z.n = kSizes[s];
            z.fft = Fft(z.n / 2);
            z.win.resize(size_t(z.n));
            double sum = 0;
            for (int i = 0; i < z.n; ++i) {
                z.win[size_t(i)] = float(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * (i + 0.5) / z.n));
                sum += z.win[size_t(i)];
            }
            z.dbOffset = float(20.0 * std::log10(2.0 / sum));
            z.twr.resize(size_t(z.n / 2 + 1));
            z.twi.resize(size_t(z.n / 2 + 1));
            for (int k = 0; k <= z.n / 2; ++k) {
                const double a = -2.0 * std::numbers::pi * k / z.n;
                z.twr[size_t(k)] = float(std::cos(a));
                z.twi[size_t(k)] = float(std::sin(a));
            }
            const double df = sr / z.n;
            maps[s].resize(size_t(bins));
            weight[s].resize(size_t(bins));
            for (int j = 0; j < bins; ++j) {
                const double fc = BinFreq(j);
                const double kl = fc * std::exp2(-0.5 / kBinsPerOctave) / df, kh = fc * std::exp2(0.5 / kBinsPerOctave) / df;
                BinMap m{};
                const int a = int(std::ceil(kl)), b = int(std::floor(kh));
                if (b >= a) { m.lo = std::min(a, z.n / 2); m.hi = std::min(b, z.n / 2); m.frac = 0; }
                else {
                    const double kc = std::min(fc / df, z.n / 2 - 1.001);
                    m.lo = int(kc); m.hi = -1; m.frac = float(kc - m.lo);
                }
                maps[s][size_t(j)] = m;
            }
        }
        // resolution cross-fades (in octaves): 4096 below 220 Hz, 2048 from
        // 440 Hz to 1 kHz, 1024 above 2 kHz
        for (int j = 0; j < bins; ++j) {
            const double f = BinFreq(j);
            double w0 = 0, w1 = 0, w2 = 0;
            if (f <= 220) w0 = 1;
            else if (f < 440) { const double t = std::log2(f / 220); w0 = 1 - t; w1 = t; }
            else if (f <= 1000) w1 = 1;
            else if (f < 2000) { const double t = std::log2(f / 1000); w1 = 1 - t; w2 = t; }
            else w2 = 1;
            weight[0][size_t(j)] = float(w0);
            weight[1][size_t(j)] = float(w1);
            weight[2][size_t(j)] = float(w2);
        }
    }

    void prepare(Scratch& sc) const
    {
        sc.re.resize(2048); sc.im.resize(2048); sc.pw.resize(2049);
        for (auto& d : sc.db) d.resize(size_t(bins));
    }

    // Spectrum of the mono signal centered on frame `center` -> out[bins] bytes.
    void analyze(const float* mono, int64_t total, double center, uint8_t* out, Scratch& sc) const
    {
        for (int s = 0; s < 3; ++s) {
            const Size& z = sizes[s];
            const int M = z.n / 2;
            const int64_t start = int64_t(std::floor(center)) - z.n / 2;
            float* re = sc.re.data();
            float* im = sc.im.data();
            auto at = [&](int64_t i) -> float { return (i >= 0 && i < total) ? mono[i] : 0.f; };
            if (start >= 0 && start + z.n <= total) {
                const float* x = mono + start;
                for (int n = 0; n < M; ++n) { re[n] = x[2 * n] * z.win[size_t(2 * n)]; im[n] = x[2 * n + 1] * z.win[size_t(2 * n + 1)]; }
            } else {
                for (int n = 0; n < M; ++n) { re[n] = at(start + 2 * n) * z.win[size_t(2 * n)]; im[n] = at(start + 2 * n + 1) * z.win[size_t(2 * n + 1)]; }
            }
            z.fft.run(re, im);
            float* pw = sc.pw.data();
            for (int k = 0; k <= M; ++k) {
                const int k1 = k % M, k2 = (M - k) % M;
                const float zr = re[k1], zi = im[k1], cr = re[k2], ci = -im[k2];
                const float er = 0.5f * (zr + cr), ei = 0.5f * (zi + ci);
                const float dr = zr - cr, di = zi - ci;
                const float orr = 0.5f * di, oi = -0.5f * dr;
                const float tr = z.twr[size_t(k)], ti = z.twi[size_t(k)];
                const float xr = er + tr * orr - ti * oi;
                const float xi = ei + tr * oi + ti * orr;
                pw[k] = xr * xr + xi * xi;
            }
            float* db = sc.db[s].data();
            const auto& mp = maps[s];
            const auto& wt = weight[s];
            for (int j = 0; j < bins; ++j) {
                if (wt[size_t(j)] <= 0.f) continue;
                const BinMap& m = mp[size_t(j)];
                float p;
                if (m.hi >= m.lo) { p = pw[m.lo]; for (int k = m.lo + 1; k <= m.hi; ++k) p = std::max(p, pw[k]); }
                else p = pw[m.lo] + (pw[m.lo + 1] - pw[m.lo]) * m.frac;
                db[j] = 10.f * std::log10(p + 1e-14f) + z.dbOffset;
            }
        }
        for (int j = 0; j < bins; ++j) {
            float d = 0;
            for (int s = 0; s < 3; ++s) if (weight[s][size_t(j)] > 0.f) d += weight[s][size_t(j)] * sc.db[s][size_t(j)];
            const float v = (d + 120.f) * 2.f;
            out[j] = uint8_t(std::clamp(v + 0.5f, 0.f, 255.f));
        }
    }
};

struct Spectrogram::Result {
    std::vector<float> mono;
    std::vector<std::vector<uint8_t>> levels;
    std::vector<int64_t> counts;
    std::unique_ptr<Analyzer> an;        // null: keep the current one
    std::vector<float> offset;
    double loDb = -96, hiDb = -12;
    double ms = 0;
    AudioDataPtr audio;
};

namespace {

// Runs fn(0..n-1) on a few threads of its own (the shared ParallelFor pool is for the UI thread).
void WorkerParallel(int n, unsigned threads, const std::function<void(int)>& fn)
{
    if (n <= 0) return;
    const unsigned nt = std::max(1u, std::min<unsigned>(threads, unsigned(n)));
    std::atomic<int> next{0};
    auto run = [&] { for (int i; (i = next.fetch_add(1)) < n;) fn(i); };
    std::vector<std::thread> th;
    for (unsigned t = 1; t < nt; ++t) th.emplace_back(run);
    run();
    for (auto& t : th) t.join();
}

// a: x -> y, b: y -> z  =>  x -> z
std::vector<AudioKeep> ComposeKeeps(const std::vector<AudioKeep>& a, const std::vector<AudioKeep>& b)
{
    std::vector<AudioKeep> out;
    for (const AudioKeep& p : a)
        for (const AudioKeep& q : b) {
            const int64_t s = std::max(p.oldStart, q.newStart), e = std::min(p.oldStart + p.len, q.newStart + q.len);
            if (e <= s) continue;
            out.push_back({p.newStart + (s - p.oldStart), q.oldStart + (s - q.newStart), e - s});
        }
    std::sort(out.begin(), out.end(), [](const AudioKeep& x, const AudioKeep& y) { return x.newStart < y.newStart; });
    return out;
}

struct BusyGuard {
    std::atomic<bool>& b;
    ~BusyGuard() { b.store(false); }
};

} // namespace

Spectrogram::Spectrogram()
{
    m_bins = int(std::floor(FreqBin(kFMax))) + 1;
}

Spectrogram::~Spectrogram() { clear(); }

void Spectrogram::joinWorker()
{
    if (m_cancel) m_cancel->store(true);
    if (m_worker.joinable()) m_worker.join();
    m_busy = false;
}

void Spectrogram::clear()
{
    joinWorker();
    m_ready = false;
    m_progress = 0.f;
    m_audio.reset();
    m_mono.clear();
    m_mono.shrink_to_fit();
    m_levels.clear();
    m_levelCells.clear();
    m_an.reset();
    m_detail = {};
    m_offset.clear();
    {
        std::lock_guard lock(m_pendMutex);
        m_pending.reset();
    }
    m_trackAudio.reset();
    m_trackKeep.clear();
}

void Spectrogram::start(const AudioDataPtr& audio)
{
    clear();
    if (!audio || audio->frames() <= 0) return;
    m_audio = audio;
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    m_busy = true;
    m_worker = std::thread([this, audio, c = m_cancel] {
        BusyGuard g{m_busy};
        run(audio, c, false);
    });
}

bool Spectrogram::wait(double timeoutSec)
{
    // UI thread: also lands an edit's update, so a screenshot shows the edited song's spectrum.
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSec);
    for (;;) {
        adoptPending();
        if (settled()) return true;
        if (std::chrono::steady_clock::now() > until) return m_ready.load();
        if (!m_ready.load() && !m_worker.joinable()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

bool Spectrogram::settled() const
{
    if (!m_ready.load() || m_busy.load()) return false;
    if (m_trackAudio && m_trackAudio != m_audio) return false;
    std::lock_guard lock(m_pendMutex);
    return !m_pending;
}

void Spectrogram::applyEdit(const AudioDataPtr& audio, const std::vector<AudioKeep>& keep)
{
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
    if (!audio || audio->frames() <= 0) { clear(); return; }
    const AudioDataPtr prev = m_trackAudio ? m_trackAudio : m_audio;
    if (!prev) { start(audio); return; }
    // Unchanged runs relative to the audio the shown (or running) analysis belongs to.
    std::vector<AudioKeep> base = prev == m_audio ? keep : ComposeKeeps(keep, m_trackKeep);
    m_trackAudio = audio;
    m_trackKeep = std::move(base);
    if (m_ready.load()) {
        // A patch / exact pass for an older version is stopped; whatever it posted is dropped
        // (the runs above are relative to what is shown, not to that result).
        joinWorker();
        {
            std::lock_guard lock(m_pendMutex);
            m_pending.reset();
        }
        launchPatch();
    }
    // else: the first analysis is still running; adoptPending() patches its result when it lands.
    m_editMs = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
}

void Spectrogram::launchPatch()
{
    if (m_worker.joinable()) m_worker.join();
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    m_busy = true;
    m_worker = std::thread([this, audio = m_trackAudio, keep = m_trackKeep, c = m_cancel] {
        BusyGuard g{m_busy};
        patch(audio, keep, c);
    });
}

// Worker: the analysis of the edited audio from the shown one. Reads the shown data (the UI thread
// only reads it too while a worker runs) and posts a Result; an exact pass follows when needed.
void Spectrogram::patch(AudioDataPtr audio, std::vector<AudioKeep> keepIn, std::shared_ptr<std::atomic<bool>> cancel)
{
    const auto t0 = std::chrono::steady_clock::now();
    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    const unsigned nt = std::clamp(hw / 2, 1u, 8u);
    const int nb = m_bins;
    const int64_t total = audio->frames();
    const int64_t oldTotal = int64_t(m_mono.size());
    const int64_t oldCells = m_levelCells[0];
    const std::vector<uint8_t>& old0 = m_levels[0];
    std::vector<AudioKeep> keep;
    for (const AudioKeep& k : keepIn) {
        AudioKeep c = k;
        if (c.newStart < 0 || c.oldStart < 0) continue;
        c.len = std::min({c.len, total - c.newStart, oldTotal - c.oldStart});
        if (c.len > 0) keep.push_back(c);
    }
    std::sort(keep.begin(), keep.end(), [](const AudioKeep& a, const AudioKeep& b) { return a.newStart < b.newStart; });

    // ---- mono fold: unchanged runs are copied, the rest folded from the new audio
    std::vector<float> mono(static_cast<size_t>(total));
    {
        std::vector<std::pair<int64_t, int64_t>> gaps;   // [a, b) to fold
        int64_t pos = 0;
        for (const AudioKeep& k : keep) {
            if (k.newStart > pos) gaps.push_back({pos, k.newStart});
            pos = std::max(pos, k.newStart + k.len);
        }
        if (pos < total) gaps.push_back({pos, total});
        const int ch = audio->channels;
        const float* smp = audio->samples.data();
        constexpr int64_t kBlock = 1 << 18;
        struct Job { int64_t a, b; const AudioKeep* k; };
        std::vector<Job> jobs;
        for (const AudioKeep& k : keep)
            for (int64_t s = 0; s < k.len; s += kBlock) jobs.push_back({k.newStart + s, k.newStart + std::min(k.len, s + kBlock), &k});
        for (auto& g : gaps)
            for (int64_t s = g.first; s < g.second; s += kBlock) jobs.push_back({s, std::min(g.second, s + kBlock), nullptr});
        WorkerParallel(int(jobs.size()), nt, [&](int i) {
            if (cancel->load()) return;
            const Job& j = jobs[size_t(i)];
            if (j.k) {
                std::copy_n(m_mono.data() + (j.k->oldStart + (j.a - j.k->newStart)), j.b - j.a, mono.data() + j.a);
            } else {
                for (int64_t f = j.a; f < j.b; ++f) {
                    float v = 0;
                    for (int c = 0; c < ch; ++c) v += smp[f * ch + c];
                    mono[size_t(f)] = v / float(std::max(1, ch));
                }
            }
        });
    }
    if (cancel->load()) return;

    // ---- level 0: a cell whose whole STFT window lies in an unchanged run is moved from the old
    // analysis (exact when the run moved by a multiple of the hop, else the nearest old cell, at
    // most half a hop = 2.9 ms away); the others are analyzed.
    const int64_t cells = (total + kHop - 1) / kHop;
    std::vector<uint8_t> lv0(size_t(cells) * size_t(nb));
    std::vector<int64_t> todo;
    bool approx = false;
    {
        constexpr int64_t kHalfWin = 2048;   // the largest FFT (4096) around the cell center
        size_t r = 0;
        for (int64_t c = 0; c < cells; ++c) {
            if ((c & 4095) == 0 && cancel->load()) return;
            const int64_t center = c * kHop + kHop / 2;
            const int64_t w0 = std::max<int64_t>(0, center - kHalfWin), w1 = std::min(total, center + kHalfWin);
            while (r < keep.size() && keep[r].newStart + keep[r].len <= w0) ++r;
            bool moved = false;
            for (size_t q = r; q < keep.size() && keep[q].newStart <= w0; ++q) {
                const AudioKeep& k = keep[q];
                if (k.newStart + k.len < w1) continue;
                const int64_t delta = k.oldStart - k.newStart;
                const int64_t oc = (center + delta) / kHop;   // nearest old cell (centers at k * hop + hop / 2)
                if (oc < 0 || oc >= oldCells) break;
                std::copy_n(&old0[size_t(oc) * nb], nb, &lv0[size_t(c) * nb]);
                if (delta % kHop != 0) approx = true;
                moved = true;
                break;
            }
            if (!moved) todo.push_back(c);
        }
    }
    constexpr size_t kNowCells = 6000;   // ~35 s of audio: analyzed in this pass
    if (todo.size() <= kNowCells) {
        const int64_t n = int64_t(todo.size());
        WorkerParallel(int((n + 15) / 16), nt, [&](int chunk) {
            if (cancel->load()) return;
            Analyzer::Scratch sc;
            m_an->prepare(sc);
            for (int64_t k = int64_t(chunk) * 16; k < std::min(n, int64_t(chunk + 1) * 16); ++k) {
                const int64_t c = todo[size_t(k)];
                m_an->analyze(mono.data(), total, double(c * kHop + kHop / 2), &lv0[size_t(c) * nb], sc);
            }
        });
    } else {
        // A long changed range (a whole-song effect): it keeps the look of the cells at the same
        // place until the exact pass below lands (~1 s).
        for (int64_t c : todo) {
            const int64_t oc = std::min(oldCells - 1, c);
            std::copy_n(&old0[size_t(oc) * nb], nb, &lv0[size_t(c) * nb]);
        }
        approx = true;
    }
    if (cancel->load()) return;

    auto r = std::make_unique<Result>();
    r->levels.push_back(std::move(lv0));
    r->counts.push_back(cells);
    while (r->counts.back() > 1) {
        const auto& p = r->levels.back();
        const int64_t pc = r->counts.back(), nc = (pc + 1) / 2;
        std::vector<uint8_t> l(size_t(nc) * nb);
        constexpr int64_t kChunk = 1024;
        if (cancel->load()) return;
        WorkerParallel(int((nc + kChunk - 1) / kChunk), nt, [&](int chunk) {
            if (cancel->load()) return;
            for (int64_t c = int64_t(chunk) * kChunk; c < std::min(nc, int64_t(chunk + 1) * kChunk); ++c) {
                const uint8_t* a = &p[size_t(2 * c) * nb];
                const uint8_t* b = 2 * c + 1 < pc ? &p[size_t(2 * c + 1) * nb] : a;
                uint8_t* o = &l[size_t(c) * nb];
                for (int j = 0; j < nb; ++j) o[j] = uint8_t((unsigned(a[j]) + unsigned(b[j]) + 1) >> 1);
            }
        });
        r->levels.push_back(std::move(l));
        r->counts.push_back(nc);
    }
    r->mono = std::move(mono);
    r->offset = m_offset;
    r->loDb = m_loDb;
    r->hiDb = m_hiDb;
    r->audio = audio;
    r->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_patchMs = r->ms;
    if (cancel->load()) return;
    {
        std::lock_guard lock(m_pendMutex);
        m_pending = std::move(r);
    }
    // From here on nothing of the shown data is read (the UI thread may adopt the patch now).
    // An exact pass (grid, whitening and display range of the edited song) when anything above was
    // approximate; it uses half the cores so playback, drawing and further edits stay smooth.
    if (approx && !cancel->load()) run(audio, cancel, true);
}

bool Spectrogram::adoptPending()
{
    std::unique_ptr<Result> r;
    {
        std::lock_guard lock(m_pendMutex);
        r = std::move(m_pending);
    }
    bool changed = false;
    if (r && r->audio == m_trackAudio) {
        m_mono = std::move(r->mono);
        m_levels = std::move(r->levels);
        m_levelCells = std::move(r->counts);
        if (r->an) m_an = std::move(r->an);
        m_offset = std::move(r->offset);
        m_loDb = r->loDb;
        m_hiDb = r->hiDb;
        m_buildMs = r->ms;
        m_audio = r->audio;
        m_trackKeep.clear();
        m_detail = {};
        ++m_gen;
        changed = true;
    }
    // The first analysis landed while the song was being edited: patch it to the current version.
    if (m_ready.load() && !m_busy.load() && m_trackAudio && m_trackAudio != m_audio) launchPatch();
    return changed;
}

void Spectrogram::run(AudioDataPtr audio, std::shared_ptr<std::atomic<bool>> cancel, bool refine)
{
    const auto t0 = std::chrono::steady_clock::now();
    const int64_t total = audio->frames();
    const int ch = audio->channels;
    std::vector<float> mono(static_cast<size_t>(total));
    const float* smp = audio->samples.data();
    for (int64_t i = 0; i < total; ++i) {
        if ((i & 0xFFFFF) == 0 && cancel->load()) return;
        float v = 0;
        for (int c = 0; c < ch; ++c) v += smp[i * ch + c];
        mono[size_t(i)] = v / float(std::max(1, ch));
    }
    auto an = std::make_unique<Analyzer>(double(audio->sampleRate), m_bins);
    const int nb = m_bins;
    const int64_t cells = (total + kHop - 1) / kHop;
    std::vector<uint8_t> lv0(size_t(cells) * size_t(nb));
    std::atomic<int64_t> next{0}, done{0};
    constexpr int64_t kChunk = 64;
    const unsigned hw = std::max(2u, std::thread::hardware_concurrency());
    // A refine after an edit leaves half the machine to the app (playback, drawing, more edits).
    const int nt = refine ? int(std::clamp(hw / 2, 1u, 8u)) : int(std::clamp(hw - 1, 1u, 15u));
    auto work = [&] {
        Analyzer::Scratch sc;
        an->prepare(sc);
        for (;;) {
            if (cancel->load()) return;
            const int64_t c0 = next.fetch_add(kChunk);
            if (c0 >= cells) return;
            const int64_t c1 = std::min(cells, c0 + kChunk);
            for (int64_t c = c0; c < c1; ++c) {
                if ((c & 7) == 0 && cancel->load()) return;
                an->analyze(mono.data(), total, double(c * kHop + kHop / 2), &lv0[size_t(c) * nb], sc);
            }
            const int64_t d = done.fetch_add(c1 - c0) + (c1 - c0);
            if (!refine) m_progress.store(float(double(d) / double(cells)));
        }
    };
    {
        std::vector<std::thread> th;
        for (int i = 1; i < nt; ++i) th.emplace_back(work);
        work();
        for (auto& t : th) t.join();
    }
    if (cancel->load()) return;
    // mean pyramid (dB mean: a max pyramid saturates zoomed-out views)
    std::vector<std::vector<uint8_t>> levels;
    std::vector<int64_t> counts;
    levels.push_back(std::move(lv0));
    counts.push_back(cells);
    while (counts.back() > 1) {
        if (cancel->load()) return;
        const auto& p = levels.back();
        const int64_t pc = counts.back(), nc = (pc + 1) / 2;
        std::vector<uint8_t> l(size_t(nc) * nb);
        for (int64_t c = 0; c < nc; ++c) {
            const uint8_t* a = &p[size_t(2 * c) * nb];
            const uint8_t* b = 2 * c + 1 < pc ? &p[size_t(2 * c + 1) * nb] : a;
            uint8_t* o = &l[size_t(c) * nb];
            for (int j = 0; j < nb; ++j) o[j] = uint8_t((unsigned(a[j]) + unsigned(b[j]) + 1) >> 1);
        }
        levels.push_back(std::move(l));
        counts.push_back(nc);
    }
    // Per-frequency level normalization (partial whitening): a mix's bass and
    // low-mid sit 20-30 dB above its treble, which with one color range
    // saturates the guitar's register and hides the upper partials. Each bin
    // gets an offset of -kWhiten x (its 95th-percentile level - the median of
    // those levels), smoothed over half an octave, so notes have contrast in
    // every register while louder bands still read louder.
    std::vector<float> offset(size_t(nb), 0.f);
    {
        constexpr double kWhiten = 0.8;
        const auto& l0 = levels[0];
        std::vector<float> p95(size_t(nb), 0.f);
        std::vector<int> hist(256);
        for (int j = 0; j < nb; ++j) {
            if ((j & 31) == 0 && cancel->load()) return;
            std::fill(hist.begin(), hist.end(), 0);
            int n = 0;
            for (int64_t c = 0; c < cells; c += 2) { ++hist[l0[size_t(c) * nb + j]]; ++n; }
            int acc = 0, v = 255;
            for (; v > 0; --v) { acc += hist[size_t(v)]; if (acc >= n / 20) break; }
            p95[size_t(j)] = float(v);
        }
        std::vector<float> sm(size_t(nb), 0.f);
        const int r = kBinsPerOctave / 4;
        for (int j = 0; j < nb; ++j) {
            double s = 0; int k = 0;
            for (int i = std::max(0, j - r); i <= std::min(nb - 1, j + r); ++i) { s += p95[size_t(i)]; ++k; }
            sm[size_t(j)] = float(s / std::max(1, k));
        }
        const int j0 = int(FreqBin(60)), j1 = std::min(nb - 1, int(FreqBin(8000)));
        std::vector<float> mid(sm.begin() + j0, sm.begin() + j1 + 1);
        std::nth_element(mid.begin(), mid.begin() + mid.size() / 2, mid.end());
        const float ref = mid[mid.size() / 2];
        for (int j = 0; j < nb; ++j) offset[size_t(j)] = float(-kWhiten * (sm[size_t(j)] - ref));   // bytes (0.5 dB)
    }
    // display range from the song's own (normalized) level distribution (60 Hz..8 kHz)
    double loDb, hiDb;
    {
        std::vector<int64_t> hist(512, 0);
        const int j0 = int(FreqBin(60)), j1 = std::min(nb - 1, int(FreqBin(8000)));
        const auto& l0 = levels[0];
        for (int64_t c = 0; c < cells; c += 2)
            for (int j = j0; j <= j1; ++j) ++hist[size_t(std::clamp(int(l0[size_t(c) * nb + j] + offset[size_t(j)] + 128.5f), 0, 511))];
        int64_t n = 0;
        for (auto h : hist) n += h;
        int64_t acc = 0;
        int p999 = 511;
        for (int v = 511; v >= 0; --v) { acc += hist[size_t(v)]; if (acc >= n / 1000) { p999 = v; break; } }
        hiDb = std::clamp(ByteToDb(p999 - 128) + 2.0, -60.0, 0.0);
        loDb = hiDb - 56.0;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (refine) {
        // The UI thread is drawing the patched analysis: hand this over (adoptPending()).
        auto r = std::make_unique<Result>();
        r->mono = std::move(mono);
        r->levels = std::move(levels);
        r->counts = std::move(counts);
        r->an = std::move(an);
        r->offset = std::move(offset);
        r->loDb = loDb;
        r->hiDb = hiDb;
        r->ms = ms;
        r->audio = audio;
        std::lock_guard lock(m_pendMutex);
        m_pending = std::move(r);
        return;
    }
    m_loDb = loDb;
    m_hiDb = hiDb;
    m_offset = std::move(offset);
    m_mono = std::move(mono);
    m_levels = std::move(levels);
    m_levelCells = std::move(counts);
    m_an = std::move(an);
    m_buildMs = ms;
    m_progress = 1.f;
    m_ready = true;
    ++m_gen;
}

Spectrogram::ColumnStats Spectrogram::columns(double viewStart, double fpp, int width, std::vector<uint8_t>& out) const
{
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
    ColumnStats st;
    const int nb = m_bins;
    if (!m_ready.load() || width <= 0 || fpp <= 0) { out.clear(); return st; }
    out.assign(size_t(width) * nb, 0);
    const int64_t total = int64_t(m_mono.size());
    const double span = fpp * width;
    const double hopRaw = std::max(32.0, span / 400.0);
    // detail hop: a power of two on an absolute frame grid, so pans and
    // zooms within one band reuse the already computed STFT frames
    double hopD = 32.0;
    while (hopD < hopRaw - 1e-9) hopD *= 2;
    constexpr int kChunk = 32;
    if (hopD < kHop) {
        // ---- detail: run the STFT at the view's own resolution
        st.detail = true;
        const int64_t i0 = int64_t(std::floor(viewStart / hopD)) - 1;
        const int n = int(std::ceil(span / hopD)) + 4;
        std::vector<uint8_t> frames(size_t(n) * nb);
        std::vector<int> todo;
        const bool reuse = m_detail.gen == m_gen.load() && m_detail.hop == hopD;
        for (int i = 0; i < n; ++i) {
            const int64_t gi = i0 + i;
            if (reuse && gi >= m_detail.i0 && gi < m_detail.i0 + m_detail.n)
                std::copy_n(&m_detail.data[size_t(gi - m_detail.i0) * nb], nb, &frames[size_t(i) * nb]);
            else todo.push_back(i);
        }
        const int nt = int(todo.size());
        ParallelFor((nt + 3) / 4, [&](int chunk) {
            Analyzer::Scratch sc;
            m_an->prepare(sc);
            for (int k = chunk * 4; k < std::min(nt, chunk * 4 + 4); ++k) {
                const int i = todo[size_t(k)];
                m_an->analyze(m_mono.data(), total, double(i0 + i) * hopD, &frames[size_t(i) * nb], sc);
            }
        });
        st.ffts = nt * 3;
        ParallelFor((width + kChunk - 1) / kChunk, [&](int chunk) {
            for (int x = chunk * kChunk; x < std::min(width, (chunk + 1) * kChunk); ++x) {
                const double p = viewStart + (x + 0.5) * fpp;
                const double t = p / hopD - double(i0);
                const int i = std::clamp(int(std::floor(t)), 0, n - 2);
                const float fr = float(std::clamp(t - i, 0.0, 1.0));
                const uint8_t* a = &frames[size_t(i) * nb];
                const uint8_t* b = &frames[size_t(i + 1) * nb];
                uint8_t* o = &out[size_t(x) * nb];
                if (p < 0 || p >= double(total)) continue;
                for (int j = 0; j < nb; ++j) o[j] = uint8_t(a[j] + (float(b[j]) - float(a[j])) * fr + 0.5f);
            }
        });
        m_detail.hop = hopD; m_detail.i0 = i0; m_detail.n = n; m_detail.gen = m_gen.load();
        m_detail.data = std::move(frames);
    } else {
        // ---- pyramid: coarsest level with at least ~1 cell per column
        int L = 0;
        while (L + 1 < int(m_levels.size()) && double(int64_t(kHop) << (L + 1)) <= fpp) ++L;
        const double cell = double(int64_t(kHop) << L);
        const auto& lv = m_levels[size_t(L)];
        const int64_t cells = m_levelCells[size_t(L)];
        const double k0 = std::floor(viewStart / fpp);   // absolute pixel grid: no shimmer when panning
        ParallelFor((width + kChunk - 1) / kChunk, [&](int chunk) {
            for (int x = chunk * kChunk; x < std::min(width, (chunk + 1) * kChunk); ++x) {
                const double a = (k0 + x) * fpp, b = a + fpp;
                if (b <= 0 || a >= double(total)) continue;
                uint8_t* o = &out[size_t(x) * nb];
                if (fpp < cell * 1.5) {
                    // ~1 cell per column: interpolate at the column center
                    const double t = (0.5 * (a + b)) / cell - 0.5;
                    const int64_t i = std::clamp<int64_t>(int64_t(std::floor(t)), 0, std::max<int64_t>(0, cells - 2));
                    const float fr = float(std::clamp(t - double(i), 0.0, 1.0));
                    const uint8_t* p = &lv[size_t(i) * nb];
                    const uint8_t* q = &lv[size_t(std::min(cells - 1, i + 1)) * nb];
                    for (int j = 0; j < nb; ++j) o[j] = uint8_t(p[j] + (float(q[j]) - float(p[j])) * fr + 0.5f);
                } else {
                    const int64_t c0 = std::clamp<int64_t>(int64_t(std::floor(a / cell)), 0, cells - 1);
                    const int64_t c1 = std::clamp<int64_t>(int64_t(std::ceil(b / cell)), c0 + 1, cells);
                    unsigned acc[1024] = {};
                    for (int64_t c = c0; c < c1; ++c) {
                        const uint8_t* p = &lv[size_t(c) * nb];
                        for (int j = 0; j < nb; ++j) acc[j] += p[j];
                    }
                    const unsigned n = unsigned(c1 - c0);
                    for (int j = 0; j < nb; ++j) o[j] = uint8_t((acc[j] + n / 2) / n);
                }
            }
        });
    }
    st.ms = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
    return st;
}

} // namespace rm
