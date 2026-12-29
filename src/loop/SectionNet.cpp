#include "loop/SectionNet.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>

namespace rm {

// The weights (CMake turns src/loop/sections-net.bin into SectionNetBlob.cpp).
extern const unsigned char kSectionNetBlob[];
extern const size_t kSectionNetBlobSize;

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kMelRate = 22050, kFft = 2048, kHop = 1024, kBands = kSectionNetMelBands;

// Runs fn(i) for i in [0, n) on a few threads (the analysis worker waits for them).
template <class Fn>
void ParallelFor(int n, Fn fn)
{
    const int threads = int(std::clamp(std::thread::hardware_concurrency() / 2, 1u, 6u));
    if (threads <= 1 || n < 2) {
        for (int i = 0; i < n; ++i) fn(i);
        return;
    }
    std::vector<std::thread> pool;
    for (int t = 0; t < threads; ++t)
        pool.emplace_back([&, t] { for (int i = t; i < n; i += threads) fn(i); });
    for (auto& t : pool) t.join();
}

// In-place iterative radix-2 FFT.
class Fft {
public:
    explicit Fft(int n) : m_n(n), m_tw(size_t(n / 2)), m_rev(size_t(n))
    {
        for (int i = 0; i < n / 2; ++i) m_tw[size_t(i)] = std::polar(1.0f, float(-2 * kPi * i / n));
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            m_rev[size_t(i)] = r;
        }
    }
    void run(std::vector<std::complex<float>>& x) const
    {
        for (int i = 0; i < m_n; ++i) if (i < m_rev[size_t(i)]) std::swap(x[size_t(i)], x[size_t(m_rev[size_t(i)])]);
        for (int len = 2; len <= m_n; len <<= 1) {
            const int step = m_n / len;
            for (int i = 0; i < m_n; i += len)
                for (int j = 0; j < len / 2; ++j) {
                    const auto u = x[size_t(i + j)];
                    const auto v = x[size_t(i + j + len / 2)] * m_tw[size_t(j * step)];
                    x[size_t(i + j)] = u + v;
                    x[size_t(i + j + len / 2)] = u - v;
                }
        }
    }
private:
    int m_n;
    std::vector<std::complex<float>> m_tw;
    std::vector<int> m_rev;
};

// Mono at 22.05 kHz: the mean of the two channels through a 63-tap low-pass (Blackman-windowed sinc at a
// quarter of the sample rate), every second sample. The engine format is always 44.1 kHz stereo.
std::vector<float> MonoHalfRate(const AudioData& audio)
{
    constexpr int kTaps = 63, kHalf = kTaps / 2;
    float h[kTaps];
    double sum = 0;
    for (int i = 0; i < kTaps; ++i) {
        const int k = i - kHalf;
        const double sinc = k == 0 ? 0.5 : std::sin(kPi * 0.5 * k) / (kPi * k);
        const double w = 0.42 - 0.5 * std::cos(2 * kPi * i / (kTaps - 1)) + 0.08 * std::cos(4 * kPi * i / (kTaps - 1));
        h[i] = float(sinc * w);
        sum += h[i];
    }
    for (float& v : h) v = float(v / sum);
    const int64_t n = audio.frames();
    std::vector<float> mono(size_t(n) + 2 * kHalf, 0.0f);
    const float* s = audio.samples.data();
    for (int64_t i = 0; i < n; ++i) mono[size_t(i) + kHalf] = 0.5f * (s[i * kChannels] + s[i * kChannels + 1]);
    const int64_t m = n / 2;
    std::vector<float> y(size_t(std::max<int64_t>(m, 0)));
    ParallelFor(8, [&](int part) {
        for (int64_t i = m * part / 8; i < m * (part + 1) / 8; ++i) {
            const float* p = mono.data() + 2 * i;        // taps centered on source sample 2 i
            float acc = 0;
            for (int k = 0; k < kTaps; ++k) acc += h[k] * p[k];
            y[size_t(i)] = acc;
        }
    });
    return y;
}

// Triangular mel filters as librosa's defaults (Slaney scale, area-normalized), 0 Hz .. 11025 Hz.
struct MelBank {
    std::vector<std::vector<std::pair<int, float>>> w;
    MelBank() : w(size_t(kBands))
    {
        const double fsp = 200.0 / 3.0, logStep = std::log(6.4) / 27.0;
        auto toMel = [&](double f) { return f < 1000.0 ? f / fsp : 15.0 + std::log(f / 1000.0) / logStep; };
        auto toHz = [&](double m) { return m < 15.0 ? m * fsp : 1000.0 * std::exp(logStep * (m - 15.0)); };
        const double m1 = toMel(kMelRate / 2.0);
        std::vector<double> f(size_t(kBands) + 2);
        for (int i = 0; i < kBands + 2; ++i) f[size_t(i)] = toHz(m1 * i / (kBands + 1));
        for (int b = 0; b < kBands; ++b) {
            const double lo = f[size_t(b)], mid = f[size_t(b) + 1], hi = f[size_t(b) + 2];
            for (int k = 0; k <= kFft / 2; ++k) {
                const double hz = double(k) * kMelRate / kFft;
                const double v = std::min((hz - lo) / (mid - lo), (hi - hz) / (hi - mid));
                if (v > 0) w[size_t(b)].push_back({k, float(v * 2.0 / (hi - lo))});
            }
        }
    }
};

// frames x 80, 0 .. 1: dB below the song's loudest cell, 80 dB range.
std::vector<float> MelSpectrogram(const std::vector<float>& y, int& frames)
{
    const int64_t n = int64_t(y.size());
    frames = int(n / kHop) + 1;
    std::vector<float> mel(size_t(frames) * kBands);
    if (n < kFft) { frames = 0; return {}; }
    static const MelBank bank;
    std::vector<float> win(kFft);
    for (int i = 0; i < kFft; ++i) win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * kPi * i / kFft));
    const Fft fft(kFft);
    ParallelFor(8, [&](int part) {
        std::vector<std::complex<float>> buf(kFft);
        std::vector<float> pw(kFft / 2 + 1);
        for (int t = int(int64_t(frames) * part / 8); t < int(int64_t(frames) * (part + 1) / 8); ++t) {
            const int64_t c = int64_t(t) * kHop - kFft / 2;
            for (int i = 0; i < kFft; ++i) {
                int64_t k = c + i;
                if (k < 0) k = -k;                       // reflect at the ends
                if (k >= n) k = 2 * (n - 1) - k;
                buf[size_t(i)] = {y[size_t(std::clamp<int64_t>(k, 0, n - 1))] * win[size_t(i)], 0.0f};
            }
            fft.run(buf);
            for (int k = 0; k <= kFft / 2; ++k) pw[size_t(k)] = std::norm(buf[size_t(k)]);
            float* row = mel.data() + size_t(t) * kBands;
            for (int b = 0; b < kBands; ++b) {
                float acc = 0;
                for (const auto& [k, w] : bank.w[size_t(b)]) acc += w * pw[size_t(k)];
                row[b] = acc;
            }
        }
    });
    float mx = -1e30f;
    for (float& v : mel) { v = 10.0f * std::log10(std::max(v, 1e-10f)); mx = std::max(mx, v); }
    for (float& v : mel) v = (std::max(v - mx, -80.0f) + 80.0f) / 80.0f;
    return mel;
}

// ---------------------------------------------------------------------------- the weights
struct Tensor {
    std::vector<int> dims;
    std::vector<float> v;
};

float HalfToFloat(uint16_t h)
{
    const uint32_t sign = uint32_t(h & 0x8000u) << 16;
    uint32_t exp = (h >> 10) & 0x1Fu, man = h & 0x3FFu, bits;
    if (exp == 0) {
        if (man == 0) bits = sign;
        else {
            exp = 1;
            while (!(man & 0x400u)) { man <<= 1; --exp; }
            man &= 0x3FFu;
            bits = sign | ((exp + 112u) << 23) | (man << 13);
        }
    } else if (exp == 31) bits = sign | 0x7F800000u | (man << 13);
    else bits = sign | ((exp + 112u) << 23) | (man << 13);
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}

struct Net {
    bool ok = false;
    int c = 0, k = 0;
    std::vector<int> dilations;
    Tensor f1w, f1b, f2w, f2b, f3w, f3b, pw, pb, hw, hb, refIn, refOut;
    struct BlockW { Tensor w1, b1, w2, b2; };
    std::vector<BlockW> blocks;
};

const Net& TheNet()
{
    static Net net;
    static std::once_flag once;
    std::call_once(once, [] {
        const unsigned char* p = kSectionNetBlob;
        const unsigned char* end = p + kSectionNetBlobSize;
        auto u32 = [&]() -> uint32_t {
            if (end - p < 4) { p = end; return 0; }
            uint32_t v;
            std::memcpy(&v, p, 4);
            p += 4;
            return v;
        };
        if (kSectionNetBlobSize < 16 || std::memcmp(p, "RRSECNET", 8) != 0) return;
        p += 8;
        if (u32() != 1) return;
        const uint32_t count = u32();
        std::vector<Tensor> ts;
        for (uint32_t i = 0; i < count; ++i) {
            Tensor t;
            const uint32_t nd = u32();
            if (nd > 4) return;
            size_t size = 1;
            for (uint32_t d = 0; d < nd; ++d) { t.dims.push_back(int(u32())); size *= size_t(t.dims.back()); }
            if (size_t(end - p) < size * 2) return;
            t.v.resize(size);
            for (size_t j = 0; j < size; ++j) {
                uint16_t h;
                std::memcpy(&h, p + 2 * j, 2);
                t.v[j] = HalfToFloat(h);
            }
            p += size * 2;
            ts.push_back(std::move(t));
        }
        if (ts.empty() || ts[0].v.size() < 3) return;
        const auto& meta = ts[0].v;                      // channels, kernel, blocks, dilations...
        net.c = int(meta[0]);
        net.k = int(meta[1]);
        const int nb = int(meta[2]);
        if (int(meta.size()) < 3 + nb || ts.size() != size_t(13 + 4 * nb)) return;
        for (int i = 0; i < nb; ++i) net.dilations.push_back(int(meta[size_t(3 + i)]));
        size_t at = 1;
        auto take = [&](Tensor& t) { t = std::move(ts[at++]); };
        take(net.f1w); take(net.f1b); take(net.f2w); take(net.f2b); take(net.f3w); take(net.f3b); take(net.pw); take(net.pb);
        net.blocks.resize(size_t(nb));
        for (auto& b : net.blocks) { take(b.w1); take(b.b1); take(b.w2); take(b.b2); }
        take(net.hw); take(net.hb); take(net.refIn); take(net.refOut);
        net.ok = net.f1w.v.size() == 16u * 9 && net.f2w.v.size() == 32u * 16 * 9 && net.f3w.v.size() == 48u * 32 * 9
              && net.pw.v.size() == size_t(net.c) * 480 && net.hw.v.size() == size_t(3 + kSectionNetClasses) * size_t(net.c);
        for (const auto& b : net.blocks)
            net.ok = net.ok && b.w1.v.size() == size_t(net.c) * size_t(net.c) * size_t(net.k) && b.w2.v.size() == size_t(net.c) * size_t(net.c);
    });
    return net;
}

// ---------------------------------------------------------------------------- the layers
// Planes are stored [channel][band][time]: the inner loops run along time.
inline void Axpy(float* dst, const float* src, float w, int n)
{
    for (int i = 0; i < n; ++i) dst[i] += w * src[i];
}

inline void Elu(float* x, size_t n)
{
    for (size_t i = 0; i < n; ++i) if (x[i] < 0) x[i] = std::expm1(x[i]);
}

// 3x3 convolution (zero padding), ELU, then max pooling by pf bands and pt steps.
std::vector<float> Conv2dEluPool(const std::vector<float>& in, int ci, int F, int T, const Tensor& w, const Tensor& b, int co, int pf, int pt)
{
    const int F2 = F / pf, T2 = T / pt;
    std::vector<float> out(size_t(co) * size_t(F2) * size_t(T2));
    ParallelFor(co, [&](int o) {
        std::vector<float> plane(size_t(F) * size_t(T), b.v[size_t(o)]);
        for (int i = 0; i < ci; ++i) {
            const float* wk = w.v.data() + (size_t(o) * size_t(ci) + size_t(i)) * 9;   // [time tap][band tap]
            for (int f = 0; f < F; ++f)
                for (int df = -1; df <= 1; ++df) {
                    const int ff = f + df;
                    if (ff < 0 || ff >= F) continue;
                    const float* src = in.data() + (size_t(i) * size_t(F) + size_t(ff)) * size_t(T);
                    float* dst = plane.data() + size_t(f) * size_t(T);
                    for (int dt = -1; dt <= 1; ++dt) {
                        const float wv = wk[(dt + 1) * 3 + (df + 1)];
                        if (dt == 0) Axpy(dst, src, wv, T);
                        else if (dt < 0) Axpy(dst + 1, src, wv, T - 1);
                        else Axpy(dst, src + 1, wv, T - 1);
                    }
                }
        }
        Elu(plane.data(), plane.size());
        for (int f = 0; f < F2; ++f) {
            float* dst = out.data() + (size_t(o) * size_t(F2) + size_t(f)) * size_t(T2);
            for (int t = 0; t < T2; ++t) {
                float m = -1e30f;
                for (int a = 0; a < pf; ++a)
                    for (int q = 0; q < pt; ++q) m = std::max(m, plane[size_t(f * pf + a) * size_t(T) + size_t(t * pt + q)]);
                dst[t] = m;
            }
        }
    });
    return out;
}

// Convolution over time: in [ci][T] -> out [co][T], kernel k with the given dilation (zero padding).
std::vector<float> Conv1d(const std::vector<float>& in, int ci, int T, const Tensor& w, const Tensor& b, int co, int k, int dil)
{
    std::vector<float> out(size_t(co) * size_t(T));
    ParallelFor(co, [&](int o) {
        float* dst = out.data() + size_t(o) * size_t(T);
        std::fill(dst, dst + T, b.v[size_t(o)]);
        for (int i = 0; i < ci; ++i) {
            const float* src = in.data() + size_t(i) * size_t(T);
            for (int j = 0; j < k; ++j) {
                const int off = (j - k / 2) * dil;       // out[t] += w * in[t + off]
                const float wv = w.v[(size_t(o) * size_t(ci) + size_t(i)) * size_t(k) + size_t(j)];
                const int t0 = std::max(0, -off), t1 = std::min(T, T - off);
                if (t1 > t0) Axpy(dst + t0, src + t0 + off, wv, t1 - t0);
            }
        }
    });
    return out;
}

SectionNetOutput Forward(const Net& net, const std::vector<float>& mel, int frames)
{
    SectionNetOutput R;
    if (!net.ok || frames < 16) return R;
    const int T = frames + (frames & 1);                 // an odd count gets one silent frame
    std::vector<float> x(size_t(kBands) * size_t(T), 0.0f);
    for (int t = 0; t < frames; ++t)
        for (int f = 0; f < kBands; ++f) x[size_t(f) * size_t(T) + size_t(t)] = mel[size_t(t) * kBands + size_t(f)];
    x = Conv2dEluPool(x, 1, 80, T, net.f1w, net.f1b, 16, 2, 1);
    x = Conv2dEluPool(x, 16, 40, T, net.f2w, net.f2b, 32, 2, 2);
    const int n = T / 2;
    x = Conv2dEluPool(x, 32, 20, n, net.f3w, net.f3b, 48, 2, 1);          // [48][10][n] = 480 channels
    std::vector<float> h = Conv1d(x, 480, n, net.pw, net.pb, net.c, 1, 1);
    Elu(h.data(), h.size());
    for (size_t bi = 0; bi < net.blocks.size(); ++bi) {
        const auto& b = net.blocks[bi];
        std::vector<float> y = Conv1d(h, net.c, n, b.w1, b.b1, net.c, net.k, net.dilations[bi]);
        Elu(y.data(), y.size());
        y = Conv1d(y, net.c, n, b.w2, b.b2, net.c, 1, 1);
        for (size_t i = 0; i < h.size(); ++i) h[i] += y[i];
        Elu(h.data(), h.size());
    }
    const int heads = 3 + kSectionNetClasses;
    const std::vector<float> o = Conv1d(h, net.c, n, net.hw, net.hb, heads, 1, 1);
    auto sig = [](float v) { return 1.0f / (1.0f + std::exp(-v)); };
    R.boundary.resize(size_t(n));
    R.beat.resize(size_t(n));
    R.downbeat.resize(size_t(n));
    R.classes.resize(size_t(n) * kSectionNetClasses);
    for (int t = 0; t < n; ++t) {
        R.boundary[size_t(t)] = sig(o[size_t(t)]);
        R.beat[size_t(t)] = sig(o[size_t(n) + size_t(t)]);
        R.downbeat[size_t(t)] = sig(o[2 * size_t(n) + size_t(t)]);
        float mx = -1e30f, sum = 0;
        for (int c = 0; c < kSectionNetClasses; ++c) mx = std::max(mx, o[size_t(3 + c) * size_t(n) + size_t(t)]);
        float* row = R.classes.data() + size_t(t) * kSectionNetClasses;
        for (int c = 0; c < kSectionNetClasses; ++c) { row[c] = std::exp(o[size_t(3 + c) * size_t(n) + size_t(t)] - mx); sum += row[c]; }
        for (int c = 0; c < kSectionNetClasses; ++c) row[c] /= sum;
    }
    R.stepSeconds = 2.0 * kHop / kMelRate;
    R.valid = true;
    return R;
}

} // namespace

SectionNetOutput RunSectionNetOnMel(const std::vector<float>& mel, int frames)
{
    return Forward(TheNet(), mel, frames);
}

SectionNetOutput RunSectionNet(const AudioData& audio, std::vector<float>* melOut)
{
    const auto t0 = std::chrono::steady_clock::now();
    SectionNetOutput R;
    if (!TheNet().ok || audio.sampleRate != kEngineSampleRate || audio.frames() < kEngineSampleRate * 4) return R;
    int frames = 0;
    const std::vector<float> mel = MelSpectrogram(MonoHalfRate(audio), frames);
    R = Forward(TheNet(), mel, frames);
    if (melOut) *melOut = mel;
    R.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return R;
}

double SectionNetSelfCheck()
{
    const Net& net = TheNet();
    if (!net.ok || net.refIn.dims.size() != 2 || net.refIn.dims[1] != kBands) return -1.0;
    const SectionNetOutput o = Forward(net, net.refIn.v, net.refIn.dims[0]);
    const int n = int(o.boundary.size()), heads = 3 + kSectionNetClasses;
    if (!o.valid || net.refOut.v.size() != size_t(n) * size_t(heads)) return -1.0;
    double worst = 0;
    for (int t = 0; t < n; ++t) {
        const float* r = net.refOut.v.data() + size_t(t) * size_t(heads);
        worst = std::max({worst, double(std::abs(r[0] - o.boundary[size_t(t)])), double(std::abs(r[1] - o.beat[size_t(t)])),
                          double(std::abs(r[2] - o.downbeat[size_t(t)]))});
        for (int c = 0; c < kSectionNetClasses; ++c)
            worst = std::max(worst, double(std::abs(r[3 + c] - o.classes[size_t(t) * kSectionNetClasses + size_t(c)])));
    }
    return worst;
}

} // namespace rm
