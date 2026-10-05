#include "loop/SongAnalysis.h"
#include "app/Env.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <array>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <numeric>

namespace rm {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kN = 1024;          // FFT size at the 2x-decimated rate
constexpr int kHop = 256;         // analysis hop (decimated samples)
constexpr int kDecim = 2;         // 44.1k -> 22.05k
constexpr int kBands = 16;

// In-place iterative radix-2 FFT.
class Fft {
public:
    explicit Fft(int n) : m_n(n), m_tw(n / 2), m_rev(n)
    {
        for (int i = 0; i < n / 2; ++i) m_tw[i] = std::polar(1.0f, float(-2 * kPi * i / n));
        int bits = 0;
        while ((1 << bits) < n) ++bits;
        for (int i = 0; i < n; ++i) {
            int r = 0;
            for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
            m_rev[i] = r;
        }
    }
    void run(std::vector<std::complex<float>>& x) const
    {
        for (int i = 0; i < m_n; ++i) if (i < m_rev[i]) std::swap(x[i], x[m_rev[i]]);
        for (int len = 2; len <= m_n; len <<= 1) {
            const int step = m_n / len;
            for (int i = 0; i < m_n; i += len)
                for (int j = 0; j < len / 2; ++j) {
                    const auto u = x[i + j];
                    const auto v = x[i + j + len / 2] * m_tw[j * step];
                    x[i + j] = u + v;
                    x[i + j + len / 2] = u - v;
                }
        }
    }
private:
    int m_n;
    std::vector<std::complex<float>> m_tw;
    std::vector<int> m_rev;
};

double Mean(const std::vector<double>& v) { return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / v.size(); }
double Stdev(const std::vector<double>& v)
{
    if (v.size() < 2) return 0.0;
    const double m = Mean(v);
    double s = 0;
    for (double x : v) s += (x - m) * (x - m);
    return std::sqrt(s / (v.size() - 1));
}

struct Frames {
    double fps = 0;
    std::vector<double> flux, lowFlux;               // onset envelopes
    std::vector<std::array<float, 12>> chroma;
    std::vector<std::array<float, kBands>> bands;     // band power
    std::vector<float> env1ms;                        // time-domain HF envelope, 1 ms blocks
};

Frames ComputeFrames(const AudioData& audio)
{
    Frames F;
    const int sr2 = audio.sampleRate / kDecim;
    const int64_t n2 = audio.frames() / kDecim;
    std::vector<float> x(size_t(std::max<int64_t>(n2, 0)));
    const float* s = audio.samples.data();
    for (int64_t i = 0; i < n2; ++i) {
        const float* p = s + i * kDecim * kChannels;
        x[size_t(i)] = 0.25f * (p[0] + p[1] + p[2] + p[3]);
    }
    F.fps = double(sr2) / kHop;

    // 1 ms envelope of the first difference (transient detector).
    const int blk = std::max(1, sr2 / 1000);
    F.env1ms.resize(size_t(n2 / blk));
    for (size_t m = 0; m < F.env1ms.size(); ++m) {
        float acc = 0;
        for (int j = 0; j < blk; ++j) {
            const size_t k = m * blk + j;
            if (k > 0) acc += std::abs(x[k] - x[k - 1]);
        }
        F.env1ms[m] = acc;
    }

    std::vector<float> win(kN);
    for (int i = 0; i < kN; ++i) win[i] = float(0.5 - 0.5 * std::cos(2 * kPi * i / kN));
    const int bins = kN / 2 + 1;
    const double binHz = double(sr2) / kN;
    std::vector<int> pc(bins, -1), band(bins, -1);
    for (int k = 1; k < bins; ++k) {
        const double f = k * binHz;
        if (f >= 55 && f <= 2100) pc[k] = ((int(std::lround(12 * std::log2(f / 440.0))) + 69) % 12 + 12) % 12;
        if (f >= 40) band[k] = std::clamp(int(std::floor(kBands * std::log(f / 40.0) / std::log(10500.0 / 40.0))), 0, kBands - 1);
    }
    const int fluxTop = std::min(bins - 1, int(9000 / binHz));
    const int lowTop = std::max(2, int(180 / binHz));

    Fft fft(kN);
    const int64_t nFrames = n2 / kHop + 1;
    std::vector<std::complex<float>> buf(kN);
    std::vector<float> prev(bins, 0.0f), cur(bins);
    F.flux.resize(size_t(nFrames));
    F.lowFlux.resize(size_t(nFrames));
    F.chroma.resize(size_t(nFrames));
    F.bands.resize(size_t(nFrames));
    for (int64_t t = 0; t < nFrames; ++t) {
        const int64_t c = t * kHop - kN / 2;       // window centered on t*hop
        for (int i = 0; i < kN; ++i) {
            const int64_t k = c + i;
            buf[i] = {(k >= 0 && k < n2) ? x[size_t(k)] * win[i] : 0.0f, 0.0f};
        }
        fft.run(buf);
        auto& ch = F.chroma[size_t(t)];
        auto& bd = F.bands[size_t(t)];
        ch.fill(0);
        bd.fill(0);
        double fl = 0, lf = 0;
        for (int k = 0; k < bins; ++k) {
            const float mag = std::abs(buf[k]);
            cur[k] = std::log1p(mag * 2.0f);
            if (k >= 1 && k <= fluxTop) {
                const float d = cur[k] - prev[k];
                if (d > 0) { fl += d; if (k <= lowTop) lf += d; }
            }
            if (pc[k] >= 0) ch[pc[k]] += mag;
            if (band[k] >= 0) bd[band[k]] += mag * mag;
        }
        F.flux[size_t(t)] = fl;
        F.lowFlux[size_t(t)] = lf;
        std::swap(prev, cur);
    }
    return F;
}

// Subtract a moving average, half-wave rectify, normalize to unit std.
std::vector<double> Normalize(const std::vector<double>& v, int halfWin)
{
    const size_t n = v.size();
    std::vector<double> pre(n + 1, 0.0), out(n);
    for (size_t i = 0; i < n; ++i) pre[i + 1] = pre[i] + v[i];
    for (size_t i = 0; i < n; ++i) {
        const size_t lo = i > size_t(halfWin) ? i - halfWin : 0, hi = std::min(n, i + halfWin + 1);
        out[i] = std::max(0.0, v[i] - (pre[hi] - pre[lo]) / double(hi - lo));
    }
    const double sd = Stdev(out);
    if (sd > 0) for (double& x : out) x /= sd;
    return out;
}

double EstimatePeriod(const std::vector<double>& o, double fps)
{
    const int lagMin = int(fps * 60 / 210), lagMax = int(fps * 60 / 55);
    const int T = int(o.size());
    if (T < lagMax * 4) return fps * 60 / 120;
    std::vector<double> ac(size_t(2 * lagMax + 2), 0.0);
    for (int l = lagMin / 2; l <= 2 * lagMax + 1; ++l) {
        double s = 0;
        for (int t = 0; t + l < T; ++t) s += o[t] * o[t + l];
        ac[size_t(l)] = s / (T - l);
    }
    int best = lagMin;
    double bestScore = -1e300;
    std::vector<double> score(size_t(lagMax + 2), 0.0);
    for (int l = lagMin; l <= lagMax; ++l) {
        const double bpm = 60 * fps / l;
        const double w = std::exp(-0.5 * std::pow(std::log2(bpm / 115.0) / 0.9, 2));
        const double sc = w * (ac[size_t(l)] + 0.5 * ac[size_t(2 * l)] + 0.25 * ac[size_t(l / 2)]);
        score[size_t(l)] = sc;
        if (sc > bestScore) { bestScore = sc; best = l; }
    }
    // Parabolic refinement.
    double p = best;
    if (best > lagMin && best < lagMax) {
        const double y0 = score[size_t(best - 1)], y1 = score[size_t(best)], y2 = score[size_t(best + 1)];
        const double den = y0 - 2 * y1 + y2;
        if (den < 0) p += 0.5 * (y0 - y2) / den;
    }
    return p;
}

std::vector<double> TrackBeats(const std::vector<double>& o, double period)
{
    const int T = int(o.size());
    std::vector<double> C(size_t(T), 0.0);
    std::vector<int> back(size_t(T), -1);
    const double tightness = 100.0;
    const int lo = int(std::round(period / 2)), hi = int(std::round(period * 2));
    for (int t = 0; t < T; ++t) {
        double best = 0;
        int arg = -1;
        for (int tau = t - hi; tau <= t - lo; ++tau) {
            if (tau < 0) continue;
            const double d = std::log(double(t - tau) / period);
            const double s = C[size_t(tau)] - tightness * d * d;
            if (arg < 0 || s > best) { best = s; arg = tau; }
        }
        C[size_t(t)] = o[size_t(t)] + (arg >= 0 ? std::max(0.0, best) : 0.0);
        back[size_t(t)] = (arg >= 0 && best > 0) ? arg : -1;
    }
    int t = T - 1;
    double bestC = -1;
    for (int i = std::max(0, T - int(period)); i < T; ++i) if (C[size_t(i)] > bestC) { bestC = C[size_t(i)]; t = i; }
    std::vector<double> beats;
    while (t >= 0) { beats.push_back(t); t = back[size_t(t)]; }
    std::reverse(beats.begin(), beats.end());
    return beats;
}

// Local linear fit (index -> time) over +-8 beats: removes frame-quantization jitter.
void SmoothBeats(std::vector<double>& b)
{
    const int n = int(b.size()), W = 8;
    std::vector<double> out(b.size());
    for (int i = 0; i < n; ++i) {
        const int lo = std::max(0, i - W), hi = std::min(n - 1, i + W);
        double sx = 0, sy = 0, sxx = 0, sxy = 0;
        const int m = hi - lo + 1;
        for (int j = lo; j <= hi; ++j) { sx += j; sy += b[j]; sxx += double(j) * j; sxy += j * b[j]; }
        const double den = m * sxx - sx * sx;
        if (m < 3 || den == 0) { out[i] = b[i]; continue; }
        const double k = (m * sxy - sx * sy) / den, c = (sy - k * sx) / m;
        const double fit = c + k * i;
        // Keep genuine tempo changes: only snap when the beat is close to the fit.
        out[i] = std::abs(fit - b[i]) < 2.5 ? fit : b[i];
    }
    b.swap(out);
}

template <size_t D>
void AddScaled(std::vector<double>& dst, const std::array<float, D>& src)
{
    for (size_t i = 0; i < D; ++i) dst[i] += src[i];
}

// Meter from beat-synchronous accent features. For a candidate bar length M the
// beats are grouped by phase (i mod M) inside windows of 24 beats (6 bars of 4,
// 8 bars of 3: robust to the odd skipped beat); the score is the share of each
// feature's variance explained by the phase (between-phase / total variance),
// summed over features. A waltz accents every 3rd beat, which no 4-phase grouping
// can explain (and vice versa: 4/4's period-2 and period-4 patterns are invisible
// to 3 phases). 3/4 needs a clearly better score, so songs stay 4/4 when in doubt.
struct MeterScores { double s3 = 0, s4 = 0; int beatsPerBar = 4; };

MeterScores DetectMeter(const std::vector<const std::vector<double>*>& feats)
{
    MeterScores r;
    constexpr size_t kWin = 24;
    auto phaseShare = [&](const std::vector<double>& v, int M) {
        double num = 0, den = 0;
        for (size_t w0 = 1; w0 + kWin <= v.size(); w0 += kWin / 2) {      // skip beat 0 (often a partial onset)
            const std::vector<double> seg(v.begin() + std::ptrdiff_t(w0), v.begin() + std::ptrdiff_t(w0 + kWin));
            const double mu = Mean(seg);
            double tot = 0;
            for (double x : seg) tot += (x - mu) * (x - mu);
            if (tot <= 1e-12) continue;
            double between = 0;
            for (int ph = 0; ph < M; ++ph) {
                double s = 0;
                int n = 0;
                for (size_t i = size_t(ph); i < kWin; i += size_t(M)) { s += seg[i]; ++n; }
                const double pm = s / std::max(1, n);
                between += n * (pm - mu) * (pm - mu);
            }
            num += between;
            den += tot;
        }
        return den > 0 ? num / den : 0.0;
    };
    size_t n = 0;
    for (const auto* f : feats) n = std::max(n, f->size());
    if (n < kWin + kWin / 2 + 1) return r;        // too short to tell (< 2 windows): 4/4
    for (const auto* f : feats) {
        // Chance level of the share is (M-1)/(kWin-1); subtract it so 3 and 4 compare fairly.
        r.s3 += std::max(0.0, phaseShare(*f, 3) - 2.0 / (kWin - 1));
        r.s4 += std::max(0.0, phaseShare(*f, 4) - 3.0 / (kWin - 1));
    }
    if (r.s3 > 0.25 && r.s3 > 2.0 * r.s4) r.beatsPerBar = 3;
    return r;
}

} // namespace

// ---------------------------------------------------------------------------

double SongAnalysis::beatFrames() const
{
    if (beats.size() < 2) return bpm > 0 ? 60.0 * kEngineSampleRate / bpm : kEngineSampleRate / 2.0;
    std::vector<double> d;
    for (size_t i = 1; i < beats.size(); ++i) d.push_back(double(beats[i] - beats[i - 1]));
    std::nth_element(d.begin(), d.begin() + d.size() / 2, d.end());
    return d[d.size() / 2];
}

std::vector<int64_t> SongAnalysis::gridBeats(int64_t length) const
{
    std::vector<int64_t> g;
    if (beats.empty()) return g;
    const double bf = beatFrames();
    // extrapolate backwards
    std::vector<int64_t> pre;
    for (double t = double(beats.front()) - bf; t >= 0; t -= bf) pre.push_back(int64_t(std::llround(t)));
    g.assign(pre.rbegin(), pre.rend());
    g.insert(g.end(), beats.begin(), beats.end());
    for (double t = double(beats.back()) + bf; t <= double(length); t += bf) g.push_back(int64_t(std::llround(t)));
    return g;
}

std::vector<int64_t> SongAnalysis::bars(int64_t length) const
{
    std::vector<int64_t> out;
    if (beats.empty()) return out;
    const double bf = beatFrames();
    const int bpb = std::max(1, beatsPerBar);
    // First downbeat inside the tracked beats, then extend both ways.
    int first = ((downbeat % bpb) + bpb) % bpb;
    for (double t = double(beats[size_t(first)]) - bf * bpb; t >= -bf * 0.5; t -= bf * bpb)
        out.push_back(std::max<int64_t>(0, int64_t(std::llround(t))));
    std::reverse(out.begin(), out.end());
    size_t i = size_t(first);
    for (; i < beats.size(); i += size_t(bpb)) out.push_back(beats[i]);
    const int64_t last = out.empty() ? 0 : out.back();
    for (double t = double(last) + bf * bpb; t <= double(length); t += bf * bpb) out.push_back(int64_t(std::llround(t)));
    return out;
}

SongAnalysis AnalyzeSong(const AudioData& audio)
{
    const auto t0 = std::chrono::steady_clock::now();
    SongAnalysis R;
    if (audio.frames() < audio.sampleRate * 4) return R;
    Frames F = ComputeFrames(audio);
    const double fps = F.fps;
    const double framesPerHop = double(kHop) * kDecim;   // source frames per analysis frame

    std::vector<double> o = Normalize(F.flux, int(fps * 0.25));
    const double period = EstimatePeriod(o, fps);
    std::vector<double> bt = TrackBeats(o, period);
    if (bt.size() < 8) return R;
    SmoothBeats(bt);

    // Global onset-latency calibration against the 1 ms transient envelope.
    std::vector<double> offs;
    const auto& E = F.env1ms;
    const double msPerFrame = 1000.0 * framesPerHop / audio.sampleRate;
    for (double b : bt) {
        const int q = int(b * msPerFrame);
        int best = 0;
        double bestRise = 0;
        for (int d = -45; d <= 45; ++d) {
            const int m = q + d;
            if (m < 3 || m >= int(E.size())) continue;
            const double rise = E[size_t(m)] - E[size_t(m - 3)];
            if (rise > bestRise) { bestRise = rise; best = d; }
        }
        if (bestRise > 0) offs.push_back(best);
    }
    double offMs = 0;
    if (!offs.empty()) {
        std::nth_element(offs.begin(), offs.begin() + offs.size() / 2, offs.end());
        offMs = offs[offs.size() / 2] - 1.5;    // rise is measured over 3 ms: back off to its start
    }
    const double offFrames = offMs * audio.sampleRate / 1000.0;
    R.onsetOffsetMs = offMs;
    for (double b : bt) {
        const int64_t f = int64_t(std::llround(b * framesPerHop + offFrames));
        if (f >= 0 && f < audio.frames() && (R.beats.empty() || f > R.beats.back())) R.beats.push_back(f);
    }
    R.bpm = 60.0 * audio.sampleRate / R.beatFrames();

    // --- beat-synchronous features ----------------------------------------
    const size_t nb = R.beats.size();
    auto frameOf = [&](int64_t f) { return std::clamp<int64_t>(int64_t(double(f) / framesPerHop), 0, int64_t(F.flux.size()) - 1); };
    std::vector<std::vector<double>> bchroma(nb, std::vector<double>(12, 0.0)), bband(nb, std::vector<double>(kBands, 0.0));
    std::vector<double> blow(nb, 0.0);
    for (size_t i = 0; i < nb; ++i) {
        const int64_t f0 = frameOf(R.beats[i]);
        const int64_t f1 = std::max(f0 + 1, i + 1 < nb ? frameOf(R.beats[i + 1]) : f0 + int64_t(period));
        for (int64_t t = f0; t < f1 && t < int64_t(F.flux.size()); ++t) {
            AddScaled(bchroma[i], F.chroma[size_t(t)]);
            AddScaled(bband[i], F.bands[size_t(t)]);
        }
        for (int64_t t = std::max<int64_t>(0, f0 - 2); t <= f0 + 2 && t < int64_t(F.flux.size()); ++t)
            blow[i] = std::max(blow[i], F.lowFlux[size_t(t)]);
        const double cn = std::sqrt(std::inner_product(bchroma[i].begin(), bchroma[i].end(), bchroma[i].begin(), 0.0)) + 1e-9;
        for (double& c : bchroma[i]) c /= cn;
        for (double& v : bband[i]) v = std::log10(v / double(f1 - f0) + 1e-9);
    }

    std::vector<double> change(nb, 0.0);
    for (size_t i = 1; i < nb; ++i)
        change[i] = 1.0 - std::inner_product(bchroma[i].begin(), bchroma[i].end(), bchroma[i - 1].begin(), 0.0);

    // --- meter (beats per bar: 3 or 4) ---------------------------------------
    {
        std::vector<double> bloud(nb, 0.0), bonset(nb, 0.0);
        for (size_t i = 0; i < nb; ++i) {
            double e = 0;
            for (double v : bband[i]) e += std::pow(10.0, v);
            bloud[i] = std::log10(e + 1e-9);
            const int64_t f0 = frameOf(R.beats[i]);
            for (int64_t t = std::max<int64_t>(0, f0 - 2); t <= f0 + 2 && t < int64_t(o.size()); ++t)
                bonset[i] = std::max(bonset[i], o[size_t(t)]);
        }
        const MeterScores m = DetectMeter({&blow, &change, &bloud, &bonset});
        R.meterScore3 = m.s3;
        R.meterScore4 = m.s4;
        R.beatsPerBar = R.detectedBeatsPerBar = m.beatsPerBar;
    }

    // --- downbeat phase ----------------------------------------------------
    const int bpb = R.beatsPerBar;
    const double mLow = Mean(blow) + 1e-9, mCh = Mean(change) + 1e-9;
    double bestPh = -1;
    for (int j = 0; j < bpb; ++j) {
        double s = 0;
        int n = 0;
        for (size_t i = size_t(j); i < nb; i += size_t(bpb)) { s += blow[i] / mLow + change[i] / mCh; ++n; }
        s /= std::max(1, n);
        if (s > bestPh) { bestPh = s; R.downbeat = j; }
    }

    // --- sections: bar-synchronous self-similarity ----------------------------
    std::vector<size_t> barIdx;       // beat index of each bar start
    for (size_t i = size_t(R.downbeat); i < nb; i += size_t(bpb)) barIdx.push_back(i);
    const int NB = int(barIdx.size()) - 1;   // complete bars
    R.valid = true;
    if (NB >= 12) {
        const int D = 12 + kBands + 1;
        std::vector<std::vector<double>> feat(size_t(NB), std::vector<double>(size_t(D), 0.0));
        for (int b = 0; b < NB; ++b) {
            auto& v = feat[size_t(b)];
            for (size_t i = barIdx[size_t(b)]; i < barIdx[size_t(b) + 1]; ++i) {
                for (int k = 0; k < 12; ++k) v[size_t(k)] += bchroma[i][size_t(k)];
                for (int k = 0; k < kBands; ++k) v[size_t(12 + k)] += bband[i][size_t(k)];
            }
            double loud = 0;
            for (int k = 0; k < kBands; ++k) loud = std::max(loud, v[size_t(12 + k)]);
            v[size_t(D - 1)] = loud;
        }
        // z-score each dimension, weight chroma vs timbre, unit-normalize.
        for (int d = 0; d < D; ++d) {
            std::vector<double> col(static_cast<size_t>(NB));
            for (int b = 0; b < NB; ++b) col[size_t(b)] = feat[size_t(b)][size_t(d)];
            const double m = Mean(col), sd = Stdev(col) + 1e-9;
            const double w = d < 12 ? 1.0 : 0.8;
            for (int b = 0; b < NB; ++b) feat[size_t(b)][size_t(d)] = w * (feat[size_t(b)][size_t(d)] - m) / sd;
        }
        auto unit = [](std::vector<double> v) {
            const double n = std::sqrt(std::inner_product(v.begin(), v.end(), v.begin(), 0.0)) + 1e-9;
            for (double& x : v) x /= n;
            return v;
        };
        // Two views of the bars:
        //  * avg:  mean of bars b..b+3. Chord cycles (1-4 bars) average out, so
        //          the SSM shows section-level harmony/timbre -> novelty/boundaries.
        //  * emb:  bars b..b+3 concatenated. Exact phrase repetition shows up
        //          on the diagonals -> labeling repeated sections (A B A B).
        std::vector<std::vector<double>> avg(static_cast<size_t>(NB)), emb(static_cast<size_t>(NB));
        for (int b = 0; b < NB; ++b) {
            std::vector<double> m(feat[0].size(), 0.0), e;
            for (int k = 0; k < 4; ++k) {
                const auto& x = feat[size_t(std::min(NB - 1, b + k))];
                for (size_t d = 0; d < m.size(); ++d) m[d] += 0.25 * x[d];
                e.insert(e.end(), x.begin(), x.end());
            }
            avg[size_t(b)] = unit(m);
            emb[size_t(b)] = unit(e);
        }
        std::vector<std::vector<double>> S(static_cast<size_t>(NB), std::vector<double>(static_cast<size_t>(NB)));
        std::vector<std::vector<double>> A(static_cast<size_t>(NB), std::vector<double>(static_cast<size_t>(NB)));
        for (int i = 0; i < NB; ++i)
            for (int j = 0; j < NB; ++j) {
                S[size_t(i)][size_t(j)] = std::inner_product(emb[size_t(i)].begin(), emb[size_t(i)].end(), emb[size_t(j)].begin(), 0.0);
                A[size_t(i)][size_t(j)] = std::inner_product(avg[size_t(i)].begin(), avg[size_t(i)].end(), avg[size_t(j)].begin(), 0.0);
            }

        const int K = 4;
        std::vector<double> nov(size_t(NB + 1), 0.0);
        for (int i = 1; i < NB; ++i) {
            double s = 0, wsum = 0;
            for (int u = -K; u < K; ++u)
                for (int v = -K; v < K; ++v) {
                    const int x = i + u, y = i + v;
                    if (x < 0 || y < 0 || x >= NB || y >= NB) continue;
                    const double g = std::exp(-0.5 * ((u + 0.5) * (u + 0.5) + (v + 0.5) * (v + 0.5)) / (K * K / 2.0));
                    const double sign = ((u < 0) == (v < 0)) ? 1.0 : -1.0;
                    s += sign * g * A[size_t(x)][size_t(y)];
                    wsum += g;
                }
            nov[size_t(i)] = s / wsum;
        }
        {
            // Row b of the SSM describes bars b..b+3, so a change at bar T
            // peaks around index T-1.5: re-center the curve on the bar lines.
            constexpr int kShift = 2;
            std::vector<double> c(nov.size(), 0.0);
            for (int i = kShift; i < NB; ++i) c[size_t(i)] = nov[size_t(i - kShift)];
            nov.swap(c);
        }
        // Phrase prior: boundaries mostly fall every 4 bars.
        double bestQ = -1e300;
        int q = 0;
        for (int p = 0; p < 4; ++p) {
            double s = 0;
            for (int i = p; i < NB; i += 4) s += nov[size_t(i)];
            if (s > bestQ) { bestQ = s; q = p; }
        }
        std::vector<double> nv(nov);
        for (int i = 0; i < NB; ++i) if ((i - q) % 4 == 0) nv[size_t(i)] *= 1.3;
        std::vector<double> inner(nv.begin() + 1, nv.begin() + NB);
        const double thr = Mean(inner) + 0.25 * Stdev(inner);
        std::vector<int> cand;
        for (int i = 2; i < NB - 1; ++i)
            if (nv[size_t(i)] > thr && nv[size_t(i)] >= nv[size_t(i - 1)] && nv[size_t(i)] >= nv[size_t(i + 1)]) cand.push_back(i);
        std::sort(cand.begin(), cand.end(), [&](int x, int y) { return nv[size_t(x)] > nv[size_t(y)]; });
        std::vector<int> cuts;
        const int maxSections = std::clamp(int(audio.durationSeconds() / 12.0), 3, 16);
        for (int c : cand) {
            bool ok = true;
            for (int k : cuts) if (std::abs(k - c) < 4) ok = false;
            if (ok) cuts.push_back(c);
            if (int(cuts.size()) >= maxSections - 1) break;
        }
        std::sort(cuts.begin(), cuts.end());
        if (const std::string dbgDir = AppEnvUtf8("LOOP_DEBUG"); !dbgDir.empty()) {
            const char* dbg = dbgDir.c_str();
            // Debug dump for tuning: novelty per bar and the bar SSM (CSV).
            if (FILE* f = std::fopen((std::string(dbg) + "/novelty.csv").c_str(), "wb")) {
                for (int i = 0; i < NB; ++i) std::fprintf(f, "%d,%lld,%.5f,%.5f\n", i, static_cast<long long>(R.beats[barIdx[size_t(i)]]), nov[size_t(i)], nv[size_t(i)]);
                std::fclose(f);
            }
            for (int m = 0; m < 2; ++m) {
                const auto& M = m ? A : S;
                if (FILE* f = std::fopen((std::string(dbg) + (m ? "/ssm_avg.csv" : "/ssm.csv")).c_str(), "wb")) {
                    for (int i = 0; i < NB; ++i) {
                        for (int j = 0; j < NB; ++j) std::fprintf(f, j ? ",%.4f" : "%.4f", M[size_t(i)][size_t(j)]);
                        std::fprintf(f, "\n");
                    }
                    std::fclose(f);
                }
            }
        }
        std::vector<std::pair<int, int>> segs;     // bar ranges
        int prev = 0;
        for (int c : cuts) { segs.push_back({prev, c}); prev = c; }
        segs.push_back({prev, NB});

        // Label: aligned diagonal similarity between segments.
        auto segSim = [&](const std::pair<int, int>& x, const std::pair<int, int>& y) {
            const int len = std::min(x.second - x.first, y.second - y.first);
            double best = -1;
            for (int sh = -1; sh <= 1; ++sh) {
                double s = 0;
                int n = 0;
                for (int k = 0; k < len; ++k) {
                    const int i = x.first + k, j = y.first + k + sh;
                    if (j < y.first || j >= y.second) continue;
                    s += S[size_t(i)][size_t(j)];
                    ++n;
                }
                if (n) best = std::max(best, s / n);
            }
            return best;
        };
        std::vector<int> label(segs.size(), -1);
        std::vector<std::vector<int>> members;
        for (size_t i = 0; i < segs.size(); ++i) {
            int bestL = -1;
            double bestS = 0.55;
            for (size_t L = 0; L < members.size(); ++L) {
                double s = 0;
                for (int m : members[L]) s += segSim(segs[i], segs[size_t(m)]);
                s /= double(members[L].size());
                if (s > bestS) { bestS = s; bestL = int(L); }
            }
            if (bestL < 0) { bestL = int(members.size()); members.push_back({}); }
            members[size_t(bestL)].push_back(int(i));
            label[i] = bestL;
        }
        const int64_t barStart0 = R.beats[barIdx[0]];
        for (size_t i = 0; i < segs.size(); ++i) {
            AutoSection s;
            s.a = i == 0 ? (double(barStart0) < R.beatFrames() * R.beatsPerBar * 1.25 ? 0 : barStart0) : R.beats[barIdx[size_t(segs[i].first)]];
            s.b = i + 1 == segs.size() ? audio.frames() : R.beats[barIdx[size_t(segs[i].second)]];
            s.label = std::string(1, char('A' + std::min(label[i], 25)));
            R.sections.push_back(s);
        }
        // Material before the first detected bar becomes an intro section.
        if (!R.sections.empty() && R.sections.front().a > 0) {
            AutoSection intro{0, R.sections.front().a, "Intro"};
            R.sections.insert(R.sections.begin(), intro);
        }
    }
    R.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return R;
}

} // namespace rm
