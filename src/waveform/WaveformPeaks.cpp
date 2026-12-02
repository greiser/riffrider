#include "waveform/WaveformPeaks.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

namespace rm {

struct WaveformPeaks::Acc {
    float mn[kMaxChannels] = {1e9f, 1e9f};
    float mx[kMaxChannels] = {-1e9f, -1e9f};
    double sq[kMaxChannels] = {0, 0};
    double band[3] = {0, 0, 0};
    int64_t n = 0;          // frames accumulated
    int64_t bandN = 0;      // frames that carried band info

    void merge(const Acc& o)
    {
        for (int k = 0; k < kMaxChannels; ++k) {
            mn[k] = std::min(mn[k], o.mn[k]);
            mx[k] = std::max(mx[k], o.mx[k]);
            sq[k] += o.sq[k];
        }
        for (int k = 0; k < 3; ++k) band[k] += o.band[k];
        n += o.n;
        bandN += o.bandN;
    }
    void scale(const float g[2])
    {
        for (int k = 0; k < kMaxChannels; ++k) {
            mn[k] *= g[k];
            mx[k] *= g[k];
            sq[k] *= double(g[k]) * g[k];
        }
        const double gm = 0.5 * (double(g[0]) + g[1]);
        for (int k = 0; k < 3; ++k) band[k] *= gm * gm;
    }
};

// The pyramid of ONE buffer (frame coordinates of that buffer).
struct WaveformPeaks::Pyramid {
    struct Cell {
        float mn[kMaxChannels], mx[kMaxChannels], sq[kMaxChannels];
        float band[3];
    };
    struct Level {
        int64_t bucket = 0;           // frames per cell
        std::vector<Cell> cells;
    };
    const AudioData* audio = nullptr;
    int channels = 0;
    int64_t frames = 0;
    std::vector<Level> levels;
    float specLo = 0.f, specHi = 1.f;
    double buildMs = 0;

    void build(const AudioData& a);
    int levelFor(int64_t span) const
    {
        // Coarsest level whose cells are at most a quarter of the range: at most
        // ~8 cells per level are touched.
        for (int i = int(levels.size()) - 1; i >= 0; --i)
            if (levels[size_t(i)].bucket * 4 <= span) return i;
        return -1;
    }
    void accumulate(int level, int64_t begin, int64_t end, Acc& acc) const;
    void accumulateRaw(int64_t begin, int64_t end, Acc& acc) const;
    void cellBands(int64_t begin, int64_t end, Acc& acc) const;
};

namespace {

// One-pole low-pass coefficient for cutoff fc at sample rate sr.
float OnePole(double fc, double sr) { return float(1.0 - std::exp(-2.0 * 3.14159265358979 * fc / sr)); }

// Pyramids of the buffers alive anywhere (the loaded song, edit history buffers). Keyed by
// buffer identity; an entry dies with its buffer.
struct CacheEntry {
    std::weak_ptr<const AudioData> buf;
    std::shared_ptr<const WaveformPeaks::Pyramid> pyr;
};
std::mutex g_cacheMutex;
std::vector<CacheEntry> g_cache;

} // namespace

void WaveformPeaks::Pyramid::build(const AudioData& a)
{
    const auto t0 = std::chrono::steady_clock::now();
    audio = &a;
    levels.clear();
    channels = std::clamp(a.channels, 1, kMaxChannels);
    frames = a.frames();
    if (frames <= 0) return;
    const int srcCh = a.channels;
    const float* s = a.samples.data();
    const int nch = channels;
    const int64_t nFrames = frames;

    // ---- level 0, built in parallel chunks (each chunk warms its filters up
    // on the preceding audio so band energies are continuous across chunks).
    Level l0;
    l0.bucket = kBaseBucket;
    const int64_t nCells = (nFrames + kBaseBucket - 1) / kBaseBucket;
    l0.cells.resize(size_t(nCells));
    const double sr = a.sampleRate > 0 ? a.sampleRate : kEngineSampleRate;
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
            const int64_t f0 = cell * kBaseBucket, f1 = std::min(nFrames, f0 + kBaseBucket);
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
            const int64_t c0 = int64_t(t) * per, c1 = std::min(nCells, c0 + per);
            if (c0 < c1) threads.emplace_back(work, c0, c1);
        }
        for (auto& th : threads) th.join();
    }
    levels.push_back(std::move(l0));

    // ---- coarser levels
    while (levels.back().cells.size() > 64) {
        const Level& prev = levels.back();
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
        levels.push_back(std::move(next));
    }

    // ---- per-song spectral range (robust percentiles over ~0.1 s cells that
    // carry signal), used to normalize the coloring.
    {
        const Level* L = &levels[0];
        for (const Level& lv : levels) if (lv.bucket <= 4096) L = &lv;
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
            specLo = v[size_t(0.03 * double(v.size() - 1))];
            specHi = v[size_t(0.97 * double(v.size() - 1))];
            if (specHi - specLo < 0.05f) { const float m = 0.5f * (specLo + specHi); specLo = m - 0.025f; specHi = m + 0.025f; }
        } else {
            specLo = 0.f; specHi = 1.f;
        }
    }
    buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void WaveformPeaks::Pyramid::accumulateRaw(int64_t begin, int64_t end, Acc& acc) const
{
    const int srcCh = audio->channels;
    const float* s = audio->samples.data();
    for (int64_t f = begin; f < end; ++f) {
        const float* p = s + f * srcCh;
        for (int c = 0; c < kMaxChannels; ++c) {
            const float v = p[std::min(c, channels - 1)];
            acc.mn[c] = std::min(acc.mn[c], v);
            acc.mx[c] = std::max(acc.mx[c], v);
            acc.sq[c] += double(v) * v;
        }
    }
    acc.n += end - begin;
}

void WaveformPeaks::Pyramid::accumulate(int level, int64_t begin, int64_t end, Acc& acc) const
{
    if (begin >= end) return;
    if (level < 0) { accumulateRaw(begin, end, acc); return; }
    const Level& L = levels[size_t(level)];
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

void WaveformPeaks::Pyramid::cellBands(int64_t begin, int64_t end, Acc& acc) const
{
    // Tiny range: the color of the enclosing level-0 cell(s).
    if (levels.empty()) return;
    const Level& L = levels[0];
    const int64_t c0 = begin / L.bucket, c1 = std::min<int64_t>(int64_t(L.cells.size()), (end - 1) / L.bucket + 1);
    for (int64_t i = c0; i < c1; ++i) for (int k = 0; k < 3; ++k) acc.band[k] += L.cells[size_t(i)].band[k];
    acc.bandN += std::max<int64_t>(0, c1 - c0) * L.bucket;
}

// ---------------------------------------------------------------- document

void WaveformPeaks::clear()
{
    m_audio.reset();
    m_parts.clear();
    m_channels = 0;
    m_frames = 0;
    m_gainA = m_gainB = 0;
}

static std::shared_ptr<const WaveformPeaks::Pyramid> PyramidFor(const AudioDataPtr& buf, bool* built)
{
    {
        std::lock_guard lock(g_cacheMutex);
        g_cache.erase(std::remove_if(g_cache.begin(), g_cache.end(), [](const CacheEntry& e) { return e.buf.expired(); }),
                      g_cache.end());
        for (const CacheEntry& e : g_cache)
            if (e.buf.lock() == buf) { if (built) *built = false; return e.pyr; }
    }
    auto p = std::make_shared<WaveformPeaks::Pyramid>();
    p->build(*buf);
    if (built) *built = true;
    std::lock_guard lock(g_cacheMutex);
    g_cache.push_back({buf, p});
    return p;
}

void WaveformPeaks::Prepare(const AudioDataPtr& audio)
{
    if (audio && audio->frames() > 0) PyramidFor(audio, nullptr);
}

void WaveformPeaks::build(const AudioDataPtr& audio)
{
    if (!audio || audio->frames() <= 0) { clear(); return; }
    buildPieces(audio, {AudioPiece{audio, 0, audio->frames()}});
}

void WaveformPeaks::buildPieces(const AudioDataPtr& audio, const std::vector<AudioPiece>& pieces)
{
    const auto t0 = std::chrono::steady_clock::now();
    clear();
    if (!audio || audio->frames() <= 0) return;
    int64_t total = 0;
    for (const AudioPiece& p : pieces) total += p.len;
    std::vector<AudioPiece> use = pieces;
    if (total != audio->frames() || use.empty()) use = {AudioPiece{audio, 0, audio->frames()}};   // inconsistent: the whole buffer
    m_audio = audio;
    m_channels = std::clamp(audio->channels, 1, kMaxChannels);
    m_frames = audio->frames();
    int64_t start = 0, biggest = -1;
    for (const AudioPiece& p : use) {
        if (p.len <= 0 || !p.buf) continue;
        Part part;
        part.pyr = PyramidFor(p.buf, nullptr);
        part.buf = p.buf;
        part.start = start;
        part.off = p.off;
        part.len = p.len;
        if (p.len > biggest) { biggest = p.len; m_specLo = part.pyr->specLo; m_specHi = part.pyr->specHi; }
        m_parts.push_back(std::move(part));
        start += p.len;
    }
    m_buildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void WaveformPeaks::setDisplayGain(int64_t a, int64_t b, float gainL, float gainR)
{
    if (b <= a || (gainL == 1.f && gainR == 1.f)) { m_gainA = m_gainB = 0; m_gain[0] = m_gain[1] = 1.f; return; }
    m_gainA = std::max<int64_t>(0, a);
    m_gainB = std::min(m_frames, b);
    m_gain[0] = std::max(0.f, gainL);
    m_gain[1] = std::max(0.f, gainR);
}

void WaveformPeaks::accumulateDoc(int64_t begin, int64_t end, Acc& acc) const
{
    if (begin >= end || m_parts.empty()) return;
    // first part that ends after `begin`
    auto it = std::upper_bound(m_parts.begin(), m_parts.end(), begin,
                               [](int64_t f, const Part& p) { return f < p.start + p.len; });
    for (; it != m_parts.end() && it->start < end; ++it) {
        const int64_t lb = std::max(begin, it->start), le = std::min(end, it->start + it->len);
        if (le <= lb) continue;
        const int64_t b = it->off + (lb - it->start);
        it->pyr->accumulate(it->pyr->levelFor(le - lb), b, b + (le - lb), acc);
    }
}

void WaveformPeaks::summarize(int64_t begin, int64_t end, Summary& out) const
{
    out = Summary{};
    if (!m_audio || m_parts.empty()) return;
    begin = std::clamp<int64_t>(begin, 0, m_frames);
    end = std::clamp<int64_t>(end, 0, m_frames);
    if (end <= begin) return;
    Acc acc;
    if (m_gainB > m_gainA && begin < m_gainB && end > m_gainA) {
        accumulateDoc(begin, std::min(end, m_gainA), acc);
        Acc mid;
        accumulateDoc(std::max(begin, m_gainA), std::min(end, m_gainB), mid);
        if (mid.n > 0) { mid.scale(m_gain); acc.merge(mid); }
        accumulateDoc(std::max(begin, m_gainB), end, acc);
    } else {
        accumulateDoc(begin, end, acc);
    }
    if (acc.bandN == 0) {
        auto it = std::upper_bound(m_parts.begin(), m_parts.end(), begin,
                                   [](int64_t f, const Part& p) { return f < p.start + p.len; });
        if (it != m_parts.end()) {
            const int64_t lb = begin - it->start + it->off;
            const int64_t le = std::min(end, it->start + it->len) - it->start + it->off;
            it->pyr->cellBands(lb, std::max(lb + 1, le), acc);
        }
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
