#include "isolate/GuitarShare.h"

#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <functional>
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
static_assert(kShareTreeFeatures == kShareFeatures, "GuitarShareTrees.inc was trained on another feature set");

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

// Runs fn(begin, end) over [0, n) in contiguous pieces on up to 15 threads (the results do not depend on
// the split: every element is computed exactly as on one thread).
void ParallelRanges(int n, const std::function<void(int, int)>& fn)
{
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) - 1, 1, 15);
    const int pieces = std::clamp(n / 16, 1, threads);
    if (pieces <= 1) { fn(0, n); return; }
    std::vector<std::thread> pool;
    for (int w = 0; w < pieces; ++w) pool.emplace_back([&, w] { fn(int(int64_t(n) * w / pieces), int(int64_t(n) * (w + 1) / pieces)); });
    for (auto& t : pool) t.join();
}

std::vector<float> Hann(int n)
{
    std::vector<float> w(static_cast<size_t>(n));
    for (int j = 0; j < n; ++j) w[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / n));
    return w;
}
} // namespace

bool EstimateShareImpl(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const std::atomic<bool>* cancel, bool keepFeatures,
                       const ShareOptions& opt);

float PredictShare(const float* x) noexcept
{
    float out = 0.f;
    PredictShares(x, 1, &out);
    return out;
}

void PredictShares(const float* x, int n, float* out) noexcept
{
    // Tree-major over the block (each tree's nodes stay in cache for all n cells); per model the same
    // summation order as one cell at a time, so the result does not depend on the block size.
    constexpr int kBlock = 256;
    double s[kBlock], acc[kBlock];
    for (int b0 = 0; b0 < n; b0 += kBlock) {
        const int nb = std::min(kBlock, n - b0);
        const float* xb = x + size_t(b0) * kShareFeatures;
        std::fill(acc, acc + nb, 0.0);
        for (int m = 0; m < kShareModelCount; ++m) {
            std::fill(s, s + nb, kShareBaselines[m]);
            for (int t = kShareModelFirstTree[m]; t < kShareModelFirstTree[m + 1]; ++t) {
                const int root = kShareRoots[t];
                for (int c = 0; c < nb; ++c) {
                    const float* xc = xb + size_t(c) * kShareFeatures;
                    int i = root;
                    while (kShareNodes[i].feature >= 0) i = xc[kShareNodes[i].feature] <= kShareNodes[i].value ? kShareNodes[i].left : kShareNodes[i].right;
                    s[c] += kShareNodes[i].value;
                }
            }
            for (int c = 0; c < nb; ++c) acc[c] += std::clamp(s[c], 0.0, 1.0);
        }
        for (int c = 0; c < nb; ++c) out[b0 + c] = float(acc[c] / kShareModelCount);
    }
}

double ShareTreesSelfCheck() noexcept
{
    double worst = 0.0;
    for (int r = 0; r < kShareRefCount; ++r) worst = std::max(worst, std::abs(double(PredictShare(kShareRefX[r])) - kShareRefP[r]));
    return worst;
}

bool EstimateGuitarShare(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const std::atomic<bool>* cancel, bool keepFeatures)
{
    return EstimateShareImpl(mix, a, b, out, cancel, keepFeatures, ShareOptions{});
}

bool EstimateGuitarShare(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const ShareOptions& opt, const std::atomic<bool>* cancel)
{
    return EstimateShareImpl(mix, a, b, out, cancel, false, opt);
}

bool EstimateShareImpl(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const std::atomic<bool>* cancel, bool keepFeatures,
                       const ShareOptions& opt)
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
        ParallelRanges(F, [&](int f0, int f1) {
        std::vector<std::complex<float>> z(N);
        for (int f = f0; f < f1; ++f) {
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
        });
    }
    if (cancel && *cancel) return false;
    // per-cell measurements (row = frame, column = bin)
    std::vector<double> pm(cells), mag(cells), ld(cells), xr(cells), xi(cells), l2(cells), r2(cells), apan(cells), side(cells);
    ParallelRanges(F, [&](int f0, int f1) {
    for (size_t i = size_t(f0) * B; i < size_t(f1) * B; ++i) {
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
    });
    L.clear();
    L.shrink_to_fit();
    R.clear();
    R.shrink_to_fit();
    std::vector<double> tmp;
    auto coherence = [&](int kf, std::vector<double>& c) {
        std::vector<double> cr, ci, el, er, tc;
        Box2(xr, F, B, kf / 2, cr, tc);
        Box2(xi, F, B, kf / 2, ci, tc);
        Box2(l2, F, B, kf / 2, el, tc);
        Box2(r2, F, B, kf / 2, er, tc);
        c.resize(cells);
        for (size_t i = 0; i < cells; ++i)
            c[i] = std::min(1.0, std::sqrt(cr[i] * cr[i] + ci[i] * ci[i]) / std::sqrt(std::max(el[i], 0.0) * std::max(er[i], 0.0) + 1e-30));
    };
    std::vector<double> c3, c9, c41;
    {
        std::thread t3([&] { coherence(3, c3); }), t9([&] { coherence(9, c9); });
        coherence(41, c41);
        t3.join();
        t9.join();
    }
    if (cancel && *cancel) return false;
    // harmonic share: median over 9 frames (Hm) vs over 17 bins (Pm) of the magnitude
    std::vector<double> harm(cells);
    ParallelRanges(F, [&](int f0, int f1) {
        double v[17];
        for (int t = f0; t < f1; ++t)
            for (int k = 0; k < B; ++k) {
                for (int d = -4; d <= 4; ++d) v[d + 4] = mag[size_t(std::clamp(t + d, 0, F - 1)) * B + k];
                std::nth_element(v, v + 4, v + 9);
                const double hm = v[4];
                for (int d = -8; d <= 8; ++d) v[d + 8] = mag[size_t(t) * B + std::clamp(k + d, 0, B - 1)];
                std::nth_element(v, v + 8, v + 17);
                const double pp = v[8];
                harm[size_t(t) * B + k] = hm * hm / (hm * hm + pp * pp + 1e-20);
            }
    });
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
    // ---- loop context (round 6, iteration 6): what usually lives in this bin over the loop, how the cell
    // stands against the bins an octave / a twelfth below and an octave above (is it a partial of a lower
    // note?), how long it lasts, how much bass the loop has, how wide the whole mix is, the frame's level
    // and timbre. Bins 1..B-1 only (bin 0 is never guitar), as in share_features / s8 in the eval.
    std::vector<double> binCoh(B, 0.0), binHarm(B, 0.0), binPan(B, 0.0), binSide(B, 0.0), binStd(B, 0.0), binFlux(B, 0.0);
    double lowDb = 0.0, wideAll = 0.0;
    std::vector<double> frameRel(F, 0.0), frameCen(F, 0.0);
    std::vector<std::array<double, 6>> timbre(static_cast<size_t>(F));
    std::vector<double> sustain(cells, 0.0), rel3(cells, 0.0), rel33(cells, 0.0), env(cells, 0.0), lmax(cells, 0.0);
    if (NF > 12) {
        double tot = 0.0, low = 0.0, cohw = 0.0;
        for (int k = 1; k < B; ++k) {
            double sw = 0, c = 0, h = 0, pa = 0, si = 0, m1 = 0, m2 = 0, fl = 0;
            for (int t = 0; t < F; ++t) {
                const size_t i = size_t(t) * B + k;
                sw += pm[i];
                c += c9[i] * pm[i];
                h += harm[i] * pm[i];
                pa += apan[i] * pm[i];
                si += side[i] * pm[i];
                m1 += ld[i];
                m2 += ld[i] * ld[i];
                fl += t > 0 ? std::abs(ld[i] - ld[i - B]) : 0.0;
            }
            binCoh[size_t(k)] = c / sw;
            binHarm[size_t(k)] = h / sw;
            binPan[size_t(k)] = pa / sw;
            binSide[size_t(k)] = si / sw;
            const double mean = m1 / F;
            binStd[size_t(k)] = std::sqrt(std::max(0.0, m2 / F - mean * mean));
            binFlux[size_t(k)] = fl / F;
            tot += sw;
            cohw += c;
            if (k * double(kEngineSampleRate) / N < 80.0) low += sw;
        }
        lowDb = 10.0 * std::log10(low / tot + 1e-9);
        wideAll = cohw / tot;
        // per frame: level against the loop's mean frame level, spectral centroid (log2 Hz), timbre
        static const double kPiD = 3.14159265358979323846;
        std::vector<int> band(size_t(B), 0);
        {
            double edges[25];
            for (int j = 0; j < 25; ++j) edges[j] = 40.0 * std::pow(12000.0 / 40.0, j / 24.0);
            for (int k = 1; k < B; ++k) {
                const double f = k * double(kEngineSampleRate) / N;
                int j = int(std::lower_bound(edges, edges + 25, f) - edges) - 1;   // numpy searchsorted (left) - 1
                band[size_t(k)] = std::clamp(j, 0, 23);
            }
        }
        double meanLev = 0.0;
        for (int t = 0; t < F; ++t) {
            double s = 0, cw = 0, bp[24] = {};
            for (int k = 1; k < B; ++k) {
                const double e = pm[size_t(t) * B + k];
                s += e;
                cw += e * std::log2(k * double(kEngineSampleRate) / N);
                bp[band[size_t(k)]] += e;
            }
            frameRel[size_t(t)] = 10.0 * std::log10(s);
            meanLev += frameRel[size_t(t)];
            frameCen[size_t(t)] = cw / s;
            double lb[24];
            for (int j = 0; j < 24; ++j) lb[j] = 10.0 * std::log10(bp[j] + 1e-12);
            for (int c = 1; c <= 6; ++c) {   // DCT-II, orthonormal (scipy norm="ortho"), coefficients 1..6
                double v = 0;
                for (int j = 0; j < 24; ++j) v += lb[j] * std::cos(kPiD * c * (2 * j + 1) / 48.0);
                timbre[size_t(t)][size_t(c - 1)] = v * std::sqrt(2.0 / 24.0);
            }
        }
        meanLev /= F;
        for (int t = 0; t < F; ++t) frameRel[size_t(t)] -= meanLev;
        // time context of the level: min over +-3 frames (how long it lasts), means over 3 and 33 frames
        std::vector<double> m3(cells), m33(cells), e33(cells);
        for (int k = 0; k < B; ++k) {
            BoxClamp(ld.data() + k, F, B, 1, m3.data() + k, tmp);
            BoxClamp(ld.data() + k, F, B, 16, m33.data() + k, tmp);
        }
        for (int t = 0; t < F; ++t) BoxClamp(ld.data() + size_t(t) * B, B, 1, 16, e33.data() + size_t(t) * B, tmp);
        for (int t = 0; t < F; ++t)
            for (int k = 1; k < B; ++k) {
                const size_t i = size_t(t) * B + k;
                double mn = ld[i];
                for (int d = -3; d <= 3; ++d) mn = std::min(mn, ld[size_t(std::clamp(t + d, 0, F - 1)) * B + k]);
                sustain[i] = mn - ld[i];
                rel3[i] = ld[i] - m3[i];
                rel33[i] = ld[i] - m33[i];
                lmax[i] = std::max({ld[i], ld[size_t(t) * B + std::max(k - 1, 1)], ld[size_t(t) * B + std::min(k + 1, B - 1)]});
            }
        // the envelope (mean over 33 neighboring bins) uses bins 1..B-1 only, clamped at both ends
        for (int t = 0; t < F; ++t) {
            std::vector<double> row(ld.begin() + std::ptrdiff_t(size_t(t) * B + 1), ld.begin() + std::ptrdiff_t(size_t(t) * B + B));
            std::vector<double> sm(row.size());
            BoxClamp(row.data(), int(row.size()), 1, 16, sm.data(), tmp);
            for (int k = 1; k < B; ++k) env[size_t(t) * B + k] = ld[size_t(t) * B + k] - sm[size_t(k - 1)];
        }
    }
    // level of the bin nearest ratio x k (max over its neighbors), bins 1..B-1
    auto relAt = [&](int t, int k, double ratio) {
        const int j = std::clamp(int(std::nearbyint(k * ratio)), 1, B - 1);   // half to even, like numpy's round
        return ld[size_t(t) * B + k] - lmax[size_t(t) * B + j];
    };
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
        if (NF <= 12) return;
        x[12] = float(binCoh[size_t(k)]);
        x[13] = float(binHarm[size_t(k)]);
        x[14] = float(binPan[size_t(k)]);
        x[15] = float(binSide[size_t(k)]);
        x[16] = float(relAt(t, k, 0.5));
        x[17] = float(relAt(t, k, 1.0 / 3.0));
        x[18] = float(relAt(t, k, 2.0));
        x[19] = float(sustain[i]);
        x[20] = float(lowDb);
        x[21] = float(wideAll);
        x[22] = float(frameRel[size_t(t)]);
        if (NF <= 23) return;
        x[23] = float(binStd[size_t(k)]);
        x[24] = float(binFlux[size_t(k)]);
        x[25] = float(rel3[i]);
        x[26] = float(rel33[i]);
        x[27] = float(env[i]);
        x[28] = float(std::log2(double(k) * kEngineSampleRate / N) - frameCen[size_t(t)]);
        for (int c = 0; c < 6; ++c) x[29 + c] = float(timbre[size_t(t)][size_t(c)]);
    };
    const int threads = std::clamp(int(std::thread::hardware_concurrency()) - 1, 1, 15);
    // Loops longer than kShareFullFrames frames (~15 s): the trees run on every stride-th frame and the
    // frames between take their left neighbor's shares (the dev-set fit time stays under 3 s for 25 s;
    // shorter loops are analyzed frame by frame). Features with a time context still see every frame.
    // Two passes when asked (the solo map): a first one on every (3 x stride)-th frame for a quick
    // picture (opt.onFirst), then the frames in between down to the stride.
    const int maxTree = std::max(1, opt.maxTreeFrames);
    const int stride = keepFeatures ? 1 : (F + maxTree - 1) / maxTree;
    // minLd > -inf (iteration 6, the map's last pass): only the bins at least that loud (dB) get the trees; the quieter
    // ones keep the shares interpolated from the earlier pass.
    auto pass = [&](int step, int skip, double minLd = -1e300) {
        std::vector<std::thread> pool;
        for (int w = 0; w < threads; ++w)
            pool.emplace_back([&, w] {
                std::vector<float> xs(size_t(B - 1) * NF), ys(size_t(B - 1));   // one frame of cells (bins 1..B-1)
                std::vector<int> ks;
                ks.reserve(size_t(B));
                for (int t = w * step; t < F; t += threads * step) {
                    if (cancel && *cancel) return;
                    if (skip > 0 && t % skip == 0) continue;
                    if (minLd > -1e299) {
                        ks.clear();
                        for (int k = 1; k < B; ++k)
                            if (ld[size_t(t) * B + k] >= minLd) ks.push_back(k);
                        for (size_t n = 0; n < ks.size(); ++n) feat(t, ks[n], xs.data() + n * NF);
                        if (!ks.empty()) PredictShares(xs.data(), int(ks.size()), ys.data());
                        for (size_t n = 0; n < ks.size(); ++n) out.share[size_t(t) * B + size_t(ks[n])] = ys[n];
                        continue;
                    }
                    for (int k = 1; k < B; ++k) feat(t, k, xs.data() + size_t(k - 1) * NF);
                    PredictShares(xs.data(), B - 1, out.share.data() + size_t(t) * B + 1);
                    if (keepFeatures) std::copy(xs.begin(), xs.end(), out.features.begin() + std::ptrdiff_t((size_t(t) * B + 1) * NF));
                }
            });
        for (auto& th : pool) th.join();
    };
    auto fill = [&](int step) {
        for (int t = 0; t < F; ++t) {
            if (!(t % step)) continue;
            const int t0 = t - t % step, t1 = t0 + step;
            if (opt.interpolate && t1 < F) {
                const float u = float(t - t0) / float(step);
                const float* s0 = out.share.data() + size_t(t0) * B;
                const float* s1 = out.share.data() + size_t(t1) * B;
                float* d = out.share.data() + size_t(t) * B;
                for (int k = 0; k < B; ++k) d[k] = s0[k] + u * (s1[k] - s0[k]);
            } else {
                std::copy_n(out.share.begin() + std::ptrdiff_t(size_t(t0) * B), B, out.share.begin() + std::ptrdiff_t(size_t(t) * B));
            }
        }
    };
    if (opt.onFirst && !keepFeatures) {
        const int coarse = 3 * stride;
        pass(coarse, 0);
        if (cancel && *cancel) return false;
        fill(coarse);
        opt.onFirst(out);
        // Iteration 6: with finalMinDb the stride pass is skipped: the last pass runs the trees on every remaining frame
        // but only on its loud bin-frames, the quiet ones keep the first pass's interpolated shares (the map finished in
        // about 1 s instead of 2 for a 25 s loop; the spots came out the same on the eval excerpts and dev windows).
        const bool loudOnly = opt.finalMinDb > 0 && opt.finalStride > 0 && opt.finalStride < stride;
        if (stride < coarse && !loudOnly) {
            pass(stride, coarse);
            fill(stride);
        }
        if (opt.finalStride > 0 && opt.finalStride < stride) {
            if (cancel && *cancel) return false;
            if (opt.onSecond && !loudOnly) opt.onSecond(out);
            double minLd = -1e300;
            if (loudOnly) {
                double mx = -1e300;
                for (int t = 0; t < F; ++t)
                    for (int k = 1; k < B; ++k) mx = std::max(mx, ld[size_t(t) * B + k]);
                minLd = mx - opt.finalMinDb;
            }
            pass(opt.finalStride, loudOnly ? coarse : stride, minLd);
            fill(opt.finalStride);
        }
    } else {
        pass(stride, 0);
        fill(stride);
    }
    return !(cancel && *cancel);
}

std::shared_ptr<const HarmShareGrid> MakeHarmShareGrid(const ShareMap& m)
{
    constexpr int B = kShareBins, NB = kShareN / 2 + 1;
    if (m.frames <= 0 || m.share.size() < size_t(m.frames) * B || m.power.size() < size_t(m.frames) * NB) return nullptr;
    auto g = std::make_shared<HarmShareGrid>();
    g->start = m.start;
    g->hop = kShareHop;
    g->window = kShareN;
    g->frames = m.frames;
    g->bins = B;
    g->share = m.share;
    g->mean.assign(size_t(B), 0.f);
    for (int k = 1; k < B; ++k) {
        double sw = 0, ss = 0;
        for (int f = 0; f < m.frames; ++f) {
            const double e = m.power[size_t(f) * NB + k];
            sw += e;
            ss += e * m.share[size_t(f) * B + k];
        }
        g->mean[size_t(k)] = sw > 0 ? float(ss / sw) : 0.f;
    }
    return g;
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
