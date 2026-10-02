#include "waveform/WaveformSpectrum.h"
#include "waveform/WaveformRaster.h"   // ParallelFor

#include <algorithm>
#include <chrono>
#include <cmath>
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

    // Spectrum of the mono signal centred on frame `centre` -> out[bins] bytes.
    void analyze(const float* mono, int64_t total, double centre, uint8_t* out, Scratch& sc) const
    {
        for (int s = 0; s < 3; ++s) {
            const Size& z = sizes[s];
            const int M = z.n / 2;
            const int64_t start = int64_t(std::floor(centre)) - z.n / 2;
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

Spectrogram::Spectrogram()
{
    m_bins = int(std::floor(FreqBin(kFMax))) + 1;
}

Spectrogram::~Spectrogram() { clear(); }

void Spectrogram::joinWorker()
{
    if (m_cancel) m_cancel->store(true);
    if (m_worker.joinable()) m_worker.join();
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
}

void Spectrogram::start(const AudioDataPtr& audio)
{
    clear();
    if (!audio || audio->frames() <= 0) return;
    m_audio = audio;
    m_cancel = std::make_shared<std::atomic<bool>>(false);
    m_worker = std::thread([this, audio, c = m_cancel] { run(audio, c); });
}

bool Spectrogram::wait(double timeoutSec)
{
    const auto until = std::chrono::steady_clock::now() + std::chrono::duration<double>(timeoutSec);
    while (!m_ready.load()) {
        if (!m_worker.joinable() || std::chrono::steady_clock::now() > until) return m_ready.load();
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return true;
}

void Spectrogram::run(AudioDataPtr audio, std::shared_ptr<std::atomic<bool>> cancel)
{
    const auto t0 = std::chrono::steady_clock::now();
    const int64_t total = audio->frames();
    const int ch = audio->channels;
    std::vector<float> mono(static_cast<size_t>(total));
    const float* smp = audio->samples.data();
    for (int64_t i = 0; i < total; ++i) {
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
    const int nt = int(std::clamp(hw - 1, 1u, 15u));
    auto work = [&] {
        Analyzer::Scratch sc;
        an->prepare(sc);
        for (;;) {
            if (cancel->load()) return;
            const int64_t c0 = next.fetch_add(kChunk);
            if (c0 >= cells) return;
            const int64_t c1 = std::min(cells, c0 + kChunk);
            for (int64_t c = c0; c < c1; ++c)
                an->analyze(mono.data(), total, double(c * kHop + kHop / 2), &lv0[size_t(c) * nb], sc);
            const int64_t d = done.fetch_add(c1 - c0) + (c1 - c0);
            m_progress.store(float(double(d) / double(cells)));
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
    // Per-frequency level normalisation (partial whitening): a mix's bass and
    // low-mid sit 20-30 dB above its treble, which with one colour range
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
    // display range from the song's own (normalised) level distribution (60 Hz..8 kHz)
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
        m_hiDb = std::clamp(ByteToDb(p999 - 128) + 2.0, -60.0, 0.0);
        m_loDb = m_hiDb - 56.0;
    }
    m_offset = std::move(offset);
    m_mono = std::move(mono);
    m_levels = std::move(levels);
    m_levelCells = std::move(counts);
    m_an = std::move(an);
    m_buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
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
                    // ~1 cell per column: interpolate at the column centre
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
