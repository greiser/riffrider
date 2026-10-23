#include "isolate/GuitarShare.h"

#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <thread>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;

struct ShareNode {
    int feature;        // -1: leaf
    float value;        // threshold (x <= value goes left) or the leaf value
    int left, right;    // node indices (global)
};
#include "isolate/GuitarShareTrees.inc"   // kShareBaseline, kShareTreeCount, kShareRoots[], kShareNodes[]

// out[i] = mean of x[clamp(i + k)] for k = -h..h (scipy.ndimage uniform_filter, mode "nearest").
void BoxClamp(const double* x, int n, int stride, int h, double* out, std::vector<double>& tmp)
{
    tmp.assign(size_t(n + 2 * h + 1), 0.0);
    // prefix sums of the edge-padded sequence
    double acc = 0.0;
    tmp[0] = 0.0;
    for (int i = 0; i < n + 2 * h; ++i) {
        const int j = std::clamp(i - h, 0, n - 1);
        acc += x[size_t(j) * size_t(stride)];
        tmp[size_t(i + 1)] = acc;
    }
    const double inv = 1.0 / double(2 * h + 1);
    for (int i = 0; i < n; ++i) out[size_t(i) * size_t(stride)] = (tmp[size_t(i + 2 * h + 1)] - tmp[size_t(i)]) * inv;
}

// Box mean over (bins b-1..b+1) x (frames t-h..t+h), both clamped. x and out: F x B (row = frame).
void Box2(const std::vector<double>& x, int F, int B, int h, std::vector<double>& out, std::vector<double>& tmp)
{
    std::vector<double> mid(x.size());
    for (int t = 0; t < F; ++t) BoxClamp(x.data() + size_t(t) * B, B, 1, 1, mid.data() + size_t(t) * B, tmp);
    out.resize(x.size());
    for (int b = 0; b < B; ++b) BoxClamp(mid.data() + b, F, B, h, out.data() + b, tmp);
}

std::vector<float> Hann(int n)
{
    std::vector<float> w(static_cast<size_t>(n));
    for (int j = 0; j < n; ++j) w[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / n));
    return w;
}
} // namespace

float PredictShare(const float* x) noexcept
{
    double s = kShareBaseline;
    for (int t = 0; t < kShareTreeCount; ++t) {
        int i = kShareRoots[t];
        while (kShareNodes[i].feature >= 0) i = x[kShareNodes[i].feature] <= kShareNodes[i].value ? kShareNodes[i].left : kShareNodes[i].right;
        s += kShareNodes[i].value;
    }
    return float(std::clamp(s, 0.0, 1.0));
}

bool EstimateGuitarShare(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const std::atomic<bool>* cancel, bool keepFeatures)
{
    constexpr int N = kShareN, H = kShareHop, B = kShareBins, NB = N / 2 + 1, NF = kShareFeatures;
    out = {};
    const int64_t len = mix.frames();
    a = std::clamp<int64_t>(a, 0, len);
    b = std::clamp<int64_t>(b, a, len);
    if (b - a < N) return false;
    const int F = int((b - a - N) / H + 1);
    out.start = a;
    out.frames = F;
    out.power.assign(size_t(F) * NB, 0.f);
    const size_t cells = size_t(F) * B;
    // STFT (both channels in one complex FFT: L real, R imaginary)
    std::vector<std::complex<double>> L(cells), R(cells);
    {
        const Fft fft(N);
        const std::vector<float> win = Hann(N);
        std::vector<std::complex<float>> z(N);
        for (int f = 0; f < F; ++f) {
            const int64_t st = a + int64_t(f) * H;
            for (int j = 0; j < N; ++j)
                z[size_t(j)] = {win[size_t(j)] * mix.samples[size_t(2 * (st + j))], win[size_t(j)] * mix.samples[size_t(2 * (st + j) + 1)]};
            fft.forward(z.data());
            for (int k = 0; k < NB; ++k) {
                const std::complex<float> zb = z[size_t(k)], zm = std::conj(z[size_t((N - k) % N)]);
                const std::complex<float> l = 0.5f * (zb + zm), r = std::complex<float>(0.f, -0.5f) * (zb - zm);
                out.power[size_t(f) * NB + k] = std::norm(l) + std::norm(r);
                if (k < B) {
                    L[size_t(f) * B + k] = std::complex<double>(l);
                    R[size_t(f) * B + k] = std::complex<double>(r);
                }
            }
        }
    }
    if (cancel && *cancel) return false;
    // per-cell measurements (row = frame, column = bin)
    std::vector<double> pm(cells), mag(cells), ld(cells), xr(cells), xi(cells), l2(cells), r2(cells), apan(cells), side(cells);
    for (size_t i = 0; i < cells; ++i) {
        const std::complex<double> l = L[i], r = R[i];
        const double al = std::abs(l), ar = std::abs(r);
        l2[i] = al * al;
        r2[i] = ar * ar;
        pm[i] = l2[i] + r2[i] + 1e-14;
        mag[i] = std::sqrt(pm[i]);
        ld[i] = 10.0 * std::log10(pm[i]);
        const std::complex<double> x = l * std::conj(r);
        xr[i] = x.real();
        xi[i] = x.imag();
        apan[i] = std::abs(ar - al) / (ar + al + 1e-20);
        const double d = std::norm(l - r), s = std::norm(l + r);
        side[i] = d / (d + s + 1e-14);
    }
    L.clear();
    L.shrink_to_fit();
    R.clear();
    R.shrink_to_fit();
    std::vector<double> tmp;
    auto coherence = [&](int kf, std::vector<double>& c) {
        std::vector<double> cr, ci, el, er;
        Box2(xr, F, B, kf / 2, cr, tmp);
        Box2(xi, F, B, kf / 2, ci, tmp);
        Box2(l2, F, B, kf / 2, el, tmp);
        Box2(r2, F, B, kf / 2, er, tmp);
        c.resize(cells);
        for (size_t i = 0; i < cells; ++i)
            c[i] = std::min(1.0, std::sqrt(cr[i] * cr[i] + ci[i] * ci[i]) / std::sqrt(std::max(el[i], 0.0) * std::max(er[i], 0.0) + 1e-30));
    };
    std::vector<double> c3, c9, c41;
    coherence(3, c3);
    coherence(9, c9);
    coherence(41, c41);
    if (cancel && *cancel) return false;
    // harmonic share: median over 9 frames (Hm) vs over 17 bins (Pm) of the magnitude
    std::vector<double> harm(cells);
    {
        double v[17];
        for (int t = 0; t < F; ++t)
            for (int k = 0; k < B; ++k) {
                for (int d = -4; d <= 4; ++d) v[d + 4] = mag[size_t(std::clamp(t + d, 0, F - 1)) * B + k];
                std::nth_element(v, v + 4, v + 9);
                const double hm = v[4];
                for (int d = -8; d <= 8; ++d) v[d + 8] = mag[size_t(t) * B + std::clamp(k + d, 0, B - 1)];
                std::nth_element(v, v + 8, v + 17);
                const double pp = v[8];
                harm[size_t(t) * B + k] = hm * hm / (hm * hm + pp * pp + 1e-20);
            }
    }
    // level relative to its frame (max over bins 1..), its own bin over 129 frames, 9 neighbor bins, the loop
    std::vector<double> relTime(cells), peak(cells);
    for (int k = 0; k < B; ++k) BoxClamp(ld.data() + k, F, B, 64, relTime.data() + k, tmp);
    for (int t = 0; t < F; ++t) BoxClamp(ld.data() + size_t(t) * B, B, 1, 4, peak.data() + size_t(t) * B, tmp);
    std::vector<double> longDb(B, 0.0), frameMax(F, -1e300);
    for (int k = 0; k < B; ++k) {
        double s = 0;
        for (int t = 0; t < F; ++t) s += pm[size_t(t) * B + k];
        longDb[size_t(k)] = 10.0 * std::log10(s / F);
    }
    for (int t = 0; t < F; ++t)
        for (int k = 1; k < B; ++k) frameMax[size_t(t)] = std::max(frameMax[size_t(t)], ld[size_t(t) * B + k]);
    // features -> trees, spread over worker threads (rows of frames)
    out.share.assign(cells, 0.f);
    if (keepFeatures) out.features.assign(cells * NF, 0.f);
    auto feat = [&](int t, int k, float* x) {
        const size_t i = size_t(t) * B + k;
        x[0] = float(std::log2(double(std::max(k, 1)) * kEngineSampleRate / N));
        x[1] = float(c9[i]);
        x[2] = float(c41[i]);
        x[3] = float(apan[i]);
        x[4] = float(harm[i]);
        x[5] = float(ld[i] - frameMax[size_t(t)]);
        x[6] = float(ld[i] - relTime[i]);
        x[7] = float(ld[i] - peak[i]);
        x[8] = float(t > 0 ? ld[i] - ld[i - B] : 0.0);
        x[9] = float(side[i]);
        x[10] = float(ld[i] - longDb[size_t(k)]);
        x[11] = float(c3[i]);
    };
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) - 1, 1, 8);
    std::vector<std::thread> pool;
    for (int w = 0; w < threads; ++w)
        pool.emplace_back([&, w] {
            float x[NF];
            for (int t = w; t < F; t += threads) {
                if (cancel && *cancel) return;
                for (int k = 1; k < B; ++k) {
                    feat(t, k, x);
                    out.share[size_t(t) * B + k] = PredictShare(x);
                    if (keepFeatures) std::copy(x, x + NF, out.features.begin() + std::ptrdiff_t((size_t(t) * B + k) * NF));
                }
            }
        });
    for (auto& th : pool) th.join();
    return !(cancel && *cancel);
}

std::vector<float> MaskedGuitar(const AudioData& mix, const ShareMap& m, int64_t a, int64_t b)
{
    constexpr int N = kShareN, H = kShareHop, B = kShareBins;
    const int64_t n = std::max<int64_t>(0, b - a);
    std::vector<float> y(size_t(n) * 2, 0.f);
    std::vector<double> wsum(size_t(n), 0.0);
    const Fft fft(N);
    const std::vector<float> win = Hann(N);
    std::vector<std::complex<float>> z(N);
    const int64_t len = mix.frames();
    for (int f = 0; f < m.frames; ++f) {
        const int64_t st = m.start + int64_t(f) * H;
        for (int j = 0; j < N; ++j) {
            const int64_t p = st + j;
            const float l = p >= 0 && p < len ? mix.samples[size_t(2 * p)] : 0.f, r = p >= 0 && p < len ? mix.samples[size_t(2 * p + 1)] : 0.f;
            z[size_t(j)] = {win[size_t(j)] * l, win[size_t(j)] * r};
        }
        fft.forward(z.data());
        for (int j = 0; j < N; ++j) {
            const int k = j <= N / 2 ? j : N - j;
            z[size_t(j)] *= k < B ? std::sqrt(m.share[size_t(f) * B + k]) : 0.f;
        }
        fft.inverse(z.data());
        for (int j = 0; j < N; ++j) {
            const int64_t p = st + j - a;
            if (p < 0 || p >= n) continue;
            const float w = win[size_t(j)] / float(N);
            y[size_t(2 * p)] += w * z[size_t(j)].real();
            y[size_t(2 * p + 1)] += w * z[size_t(j)].imag();
            wsum[size_t(p)] += double(win[size_t(j)]) * win[size_t(j)];
        }
    }
    for (int64_t p = 0; p < n; ++p)
        if (wsum[size_t(p)] > 1e-3) { y[size_t(2 * p)] = float(y[size_t(2 * p)] / wsum[size_t(p)]); y[size_t(2 * p + 1)] = float(y[size_t(2 * p + 1)] / wsum[size_t(p)]); }
        else { y[size_t(2 * p)] = 0.f; y[size_t(2 * p + 1)] = 0.f; }
    return y;
}

} // namespace rm::isolate
