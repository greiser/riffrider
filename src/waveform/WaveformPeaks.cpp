#include "waveform/WaveformPeaks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

namespace rm {

struct WaveformPeaks::Acc {
    float mn[kMaxChannels] = {1e9f, 1e9f};
    float mx[kMaxChannels] = {-1e9f, -1e9f};
    double sq[kMaxChannels] = {0, 0};
    double band[3] = {0, 0, 0};
    int64_t n = 0;          // frames accumulated
    int64_t bandN = 0;      // frames that carried band info
};

void WaveformPeaks::clear()
{
    m_audio.reset();
    m_levels.clear();
    m_channels = 0;
    m_frames = 0;
}

namespace {

// One-pole low-pass coefficient for cutoff fc at sample rate sr.
float OnePole(double fc, double sr) { return float(1.0 - std::exp(-2.0 * 3.14159265358979 * fc / sr)); }

} // namespace

void WaveformPeaks::build(const AudioDataPtr& audio)
{
    const auto t0 = std::chrono::steady_clock::now();
    clear();
    if (!audio || audio->frames() <= 0) return;
    m_audio = audio;
    m_channels = std::clamp(audio->channels, 1, kMaxChannels);
    m_frames = audio->frames();
    const int srcCh = audio->channels;
    const float* s = audio->samples.data();
    const int64_t frames = m_frames;
    const int nch = m_channels;

    // ---- level 0, built in parallel chunks (each chunk warms its filters up
    // on the preceding audio so band energies are continuous across chunks).
    Level l0;
    l0.bucket = kBaseBucket;
    const int64_t nCells = (frames + kBaseBucket - 1) / kBaseBucket;
    l0.cells.resize(size_t(nCells));
    const double sr = audio->sampleRate > 0 ? audio->sampleRate : kEngineSampleRate;
    const float aLow = OnePole(250.0, sr), aHigh = OnePole(3000.0, sr);

    auto work = [&](int64_t c0, int64_t c1) {
        float lp1 = 0, lp2 = 0, hpLp = 0;
        const int64_t start = c0 * kBaseBucket;
        const int64_t warm = std::max<int64_t>(0, start - 4096);
        for (int64_t f = warm; f < start; ++f) {
            float m = 0;
            for (int c = 0; c < srcCh; ++c) m += s[f * srcCh + c];
            m /= float(srcCh);
            lp1 += aLow * (m - lp1);
            lp2 += aLow * (lp1 - lp2);
            hpLp += aHigh * (m - hpLp);
        }
        for (int64_t cell = c0; cell < c1; ++cell) {
            Cell& out = l0.cells[size_t(cell)];
            const int64_t f0 = cell * kBaseBucket, f1 = std::min(frames, f0 + kBaseBucket);
            float mn[kMaxChannels] = {1e9f, 1e9f}, mx[kMaxChannels] = {-1e9f, -1e9f}, sq[kMaxChannels] = {0, 0};
            float bl = 0, bm = 0, bh = 0;
            for (int64_t f = f0; f < f1; ++f) {
                const float* p = s + f * srcCh;
                float m = 0;
                for (int c = 0; c < srcCh; ++c) m += p[c];
                m /= float(srcCh);
                for (int c = 0; c < nch; ++c) {
                    const float v = p[c];
                    mn[c] = std::min(mn[c], v);
                    mx[c] = std::max(mx[c], v);
                    sq[c] += v * v;
                }
                lp1 += aLow * (m - lp1);
                lp2 += aLow * (lp1 - lp2);
                hpLp += aHigh * (m - hpLp);
                const float lo = lp2, hi = m - hpLp, mid = hpLp - lp2;
                bl += lo * lo; bm += mid * mid; bh += hi * hi;
            }
            for (int c = 0; c < kMaxChannels; ++c) {
                const int sc = std::min(c, nch - 1);
                out.mn[c] = mn[sc]; out.mx[c] = mx[sc]; out.sq[c] = sq[sc];
            }
            out.band[0] = bl; out.band[1] = bm; out.band[2] = bh;
        }
    };
    const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    const int64_t per = (nCells + hw - 1) / hw;
    if (nCells < 4096 || hw == 1) {
        work(0, nCells);
    } else {
        std::vector<std::thread> threads;
        for (unsigned t = 0; t < hw; ++t) {
            const int64_t a = int64_t(t) * per, b = std::min(nCells, a + per);
            if (a < b) threads.emplace_back(work, a, b);
        }
        for (auto& th : threads) th.join();
    }
    m_levels.push_back(std::move(l0));

    // ---- coarser levels
    while (m_levels.back().cells.size() > 64) {
        const Level& prev = m_levels.back();
        Level next;
        next.bucket = prev.bucket * kLevelFactor;
        const size_t n = (prev.cells.size() + kLevelFactor - 1) / kLevelFactor;
        next.cells.resize(n);
        for (size_t i = 0; i < n; ++i) {
            Cell c = prev.cells[i * kLevelFactor];
            const size_t end = std::min(prev.cells.size(), (i + 1) * kLevelFactor);
            for (size_t j = i * kLevelFactor + 1; j < end; ++j) {
                const Cell& d = prev.cells[j];
                for (int k = 0; k < kMaxChannels; ++k) {
                    c.mn[k] = std::min(c.mn[k], d.mn[k]);
                    c.mx[k] = std::max(c.mx[k], d.mx[k]);
                    c.sq[k] += d.sq[k];
                }
                for (int k = 0; k < 3; ++k) c.band[k] += d.band[k];
            }
            next.cells[i] = c;
        }
        m_levels.push_back(std::move(next));
    }

    // ---- per-song spectral range (robust percentiles over ~0.1 s cells that
    // carry signal), used to normalise the colouring.
    {
        const Level* L = &m_levels[0];
        for (const Level& lv : m_levels) if (lv.bucket <= 4096) L = &lv;
        std::vector<float> v;
        v.reserve(L->cells.size());
        for (const Cell& c : L->cells) {
            const double ms = (c.sq[0] + c.sq[1]) / (2.0 * double(L->bucket));
            if (ms < 1e-5) continue;   // below ~-50 dBFS: ignore silence
            float b[3];
            for (int k = 0; k < 3; ++k) b[k] = c.band[k] / float(L->bucket);
            v.push_back(RawSpectral(b));
        }
        if (v.size() >= 16) {
            std::sort(v.begin(), v.end());
            m_specLo = v[size_t(0.03 * double(v.size() - 1))];
            m_specHi = v[size_t(0.97 * double(v.size() - 1))];
            if (m_specHi - m_specLo < 0.05f) { const float m = 0.5f * (m_specLo + m_specHi); m_specLo = m - 0.025f; m_specHi = m + 0.025f; }
        } else {
            m_specLo = 0.f; m_specHi = 1.f;
        }
    }
    m_buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void WaveformPeaks::accumulateRaw(int64_t begin, int64_t end, Acc& acc) const
{
    const int srcCh = m_audio->channels;
    const float* s = m_audio->samples.data();
    for (int64_t f = begin; f < end; ++f) {
        const float* p = s + f * srcCh;
        for (int c = 0; c < kMaxChannels; ++c) {
            const float v = p[std::min(c, m_channels - 1)];
            acc.mn[c] = std::min(acc.mn[c], v);
            acc.mx[c] = std::max(acc.mx[c], v);
            acc.sq[c] += double(v) * v;
        }
    }
    acc.n += end - begin;
}

void WaveformPeaks::accumulate(int level, int64_t begin, int64_t end, Acc& acc) const
{
    if (begin >= end) return;
    if (level < 0) { accumulateRaw(begin, end, acc); return; }
    const Level& L = m_levels[size_t(level)];
    const int64_t b = L.bucket;
    const int64_t c0 = (begin + b - 1) / b;      // first whole cell
    const int64_t c1 = end / b;                  // one past last whole cell
    if (c1 <= c0) { accumulate(level - 1, begin, end, acc); return; }
    accumulate(level - 1, begin, c0 * b, acc);
    for (int64_t i = c0; i < c1; ++i) {
        const Cell& c = L.cells[size_t(i)];
        for (int k = 0; k < kMaxChannels; ++k) {
            acc.mn[k] = std::min(acc.mn[k], c.mn[k]);
            acc.mx[k] = std::max(acc.mx[k], c.mx[k]);
            acc.sq[k] += c.sq[k];
        }
        for (int k = 0; k < 3; ++k) acc.band[k] += c.band[k];
    }
    const int64_t whole = (c1 - c0) * b;
    acc.n += whole;
    acc.bandN += whole;
    accumulate(level - 1, c1 * b, end, acc);
}

void WaveformPeaks::summarize(int64_t begin, int64_t end, Summary& out) const
{
    out = Summary{};
    if (!m_audio) return;
    begin = std::clamp<int64_t>(begin, 0, m_frames);
    end = std::clamp<int64_t>(end, 0, m_frames);
    if (end <= begin) return;
    // Coarsest level whose cells are at most a quarter of the range: at most
    // ~8 cells per level are touched.
    int level = -1;
    for (int i = int(m_levels.size()) - 1; i >= 0; --i)
        if (m_levels[size_t(i)].bucket * 4 <= end - begin) { level = i; break; }
    Acc acc;
    accumulate(level, begin, end, acc);
    if (acc.bandN == 0) {
        // Tiny range: take the colour of the enclosing level-0 cell(s).
        const Level& L = m_levels[0];
        const int64_t c0 = begin / L.bucket, c1 = std::min<int64_t>(int64_t(L.cells.size()), (end - 1) / L.bucket + 1);
        for (int64_t i = c0; i < c1; ++i) for (int k = 0; k < 3; ++k) acc.band[k] += L.cells[size_t(i)].band[k];
        acc.bandN = (c1 - c0) * L.bucket;
    }
    for (int k = 0; k < kMaxChannels; ++k) {
        out.mn[k] = acc.mn[k];
        out.mx[k] = acc.mx[k];
        out.rms[k] = acc.n ? float(std::sqrt(acc.sq[k] / double(acc.n))) : 0.f;
    }
    for (int k = 0; k < 3; ++k) out.band[k] = acc.bandN ? float(acc.band[k] / double(acc.bandN)) : 0.f;
    out.valid = true;
}

float WaveformPeaks::RawSpectral(const float band[3])
{
    // amplitude-weighted "centroid" over the three bands: 0 = all low, 1 = all high
    const float l = std::sqrt(std::max(0.f, band[0]));
    const float m = std::sqrt(std::max(0.f, band[1]));
    const float h = std::sqrt(std::max(0.f, band[2])) * 1.5f;
    const float s = l + m + h;
    if (s < 1e-9f) return 0.5f;
    return (0.5f * m + h) / s;
}

float WaveformPeaks::spectralPosition(const float band[3]) const
{
    const float r = RawSpectral(band);
    return std::clamp((r - m_specLo) / std::max(1e-6f, m_specHi - m_specLo), 0.f, 1.f);
}

void WaveformPeaks::range(int64_t begin, int64_t end, float& mn, float& mx) const
{
    Summary s;
    summarize(begin, end, s);
    mn = std::min(s.mn[0], s.mn[1]);
    mx = std::max(s.mx[0], s.mx[1]);
    if (!s.valid) mn = mx = 0.f;
}

} // namespace rm
