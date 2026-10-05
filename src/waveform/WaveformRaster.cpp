#include "waveform/WaveformRaster.h"
#include "waveform/WaveformSpectrum.h"

#include <wx/rawbmp.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <memory>
#include <functional>
#include <mutex>
#include <thread>

namespace rm {

namespace wavecolors {
const wxColour kBg(15, 17, 22);
const wxColour kLaneBg(10, 12, 16);
const wxColour kPanel(26, 29, 36);
const wxColour kRulerBg(24, 27, 34);
const wxColour kText(214, 220, 232);
const wxColour kTextDim(128, 136, 152);
const wxColour kGridMajor(40, 45, 56);
const wxColour kCenter(58, 65, 80);
const wxColour kPlayhead(255, 92, 88);
const wxColour kLoop(255, 184, 64);
const wxColour kAccent(64, 196, 255);
} // namespace wavecolors

namespace {

// Tiny persistent worker pool for the per-frame raster (columns, then rows).
// run(n, fn) calls fn(i) for i in [0, n) on the workers + the caller, blocks.
class Pool {
public:
    static Pool& Get() { static Pool p; return p; }
    void run(int n, const std::function<void(int)>& fn)
    {
        if (m_threads.empty() || n <= 1) { for (int i = 0; i < n; ++i) fn(i); return; }
        {
            std::lock_guard<std::mutex> l(m_mutex);
            m_job = &fn; m_n = n; m_next.store(0); ++m_gen;
        }
        m_cv.notify_all();
        work(&fn, n);
        std::unique_lock<std::mutex> l(m_mutex);
        m_done.wait(l, [&] { return m_active == 0; });
        m_job = nullptr;
    }
    ~Pool()
    {
        { std::lock_guard<std::mutex> l(m_mutex); m_quit = true; }
        m_cv.notify_all();
        for (auto& t : m_threads) t.join();
    }
private:
    Pool()
    {
        const unsigned hw = std::thread::hardware_concurrency();
        const int k = std::clamp(int(hw) - 1, 0, 7);
        for (int i = 0; i < k; ++i) m_threads.emplace_back([this] { loop(); });
    }
    void work(const std::function<void(int)>* j, int n)
    {
        for (int i; (i = m_next.fetch_add(1)) < n;) (*j)(i);
    }
    void loop()
    {
        uint64_t seen = 0;
        std::unique_lock<std::mutex> l(m_mutex);
        for (;;) {
            m_cv.wait(l, [&] { return m_quit || m_gen != seen; });
            if (m_quit) return;
            seen = m_gen;
            const auto* j = m_job;
            const int n = m_n;
            if (!j) continue;
            ++m_active;
            l.unlock();
            work(j, n);
            l.lock();
            if (--m_active == 0) m_done.notify_all();
        }
    }
    std::vector<std::thread> m_threads;
    std::mutex m_mutex;
    std::condition_variable m_cv, m_done;
    const std::function<void(int)>* m_job = nullptr;
    int m_n = 0;
    std::atomic<int> m_next{0};
    int m_active = 0;
    uint64_t m_gen = 0;
    bool m_quit = false;
};

struct RGBf { float r, g, b; };

inline RGBf Mix(RGBf a, RGBf b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t}; }
inline RGBf Scale(RGBf a, float k) { return {a.r * k, a.g * k, a.b * k}; }
inline RGBf FromWx(const wxColour& c) { return {float(c.Red()), float(c.Green()), float(c.Blue())}; }

// Waveform palette: one saturated, high-contrast color for the peak (min/max)
// fill on a near-black lane, a flat lighter core for RMS. Like a desktop audio editor's
// solid single-color fill, pick attacks read as hard vertical edges.
const RGBf kPeak{38, 200, 236};
const RGBf kWhite{255, 255, 255};
// Optional "band tint": the band gradient below is only blended in lightly
// (kBandTint) so the outline never loses its contrast.
constexpr float kBandTint = 0.30f;
// Spectral gradient keyed to the song-normalized brightness: bass-heavy
// passages -> deep indigo, balanced -> azure/cyan, bright (cymbals, distorted
// guitars, sibilance) -> mint / pale gold.
struct Stop { float t; RGBf c; };
const Stop kGrad[] = {
    {0.00f, {92, 84, 238}},
    {0.30f, {54, 138, 255}},
    {0.55f, {22, 200, 238}},
    {0.78f, {70, 232, 190}},
    {1.00f, {206, 250, 212}},
};

RGBf SpectralColor(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    for (size_t i = 1; i < std::size(kGrad); ++i)
        if (t <= kGrad[i].t) {
            const float u = (t - kGrad[i - 1].t) / (kGrad[i].t - kGrad[i - 1].t);
            return Mix(kGrad[i - 1].c, kGrad[i].c, u);
        }
    return kGrad[std::size(kGrad) - 1].c;
}

inline float Cov(float y, float t, float b)
{
    const float v = std::min(y + 1.f, b) - std::max(y, t);
    return v <= 0.f ? 0.f : (v >= 1.f ? 1.f : v);
}

struct Column {
    float oT, oB, iT, iB;    // outer / inner span (pixel y, float)
    RGBf oc, ic;             // colors
    bool on;
};

} // namespace

WaveRasterStats RasterizeWave(const WaveRasterParams& p, wxBitmap& out)
{
    using clk = std::chrono::steady_clock;
    WaveRasterStats st;
    const int W = std::max(1, p.width), H = std::max(1, p.height);
    if (!out.IsOk() || out.GetWidth() != W || out.GetHeight() != H) out.Create(W, H, 24);

    const auto t0 = clk::now();
    const WaveformPeaks* pk = p.peaks;
    const bool have = pk && !pk->empty();
    const double fpp = std::max(1e-6, p.framesPerPixel);
    const bool lineMode = have && fpp < 1.5;
    st.lineMode = lineMode;
    const int nl = int(p.lanes.size());
    std::vector<Column> cols(size_t(W) * size_t(std::max(1, nl)));

    if (have) {
        const AudioData* ad = pk->audio();
        const int64_t total = pk->frames();
        const int srcCh = ad->channels;
        const float* smp = ad->samples.data();
        // Absolute pixel grid: column boundaries fall on multiples of fpp so a
        // pan by whole pixels reproduces identical columns (no shimmer).
        const double k0 = std::floor(p.viewStart / fpp);
        const bool gained = pk->hasDisplayGain();   // live level preview (edit piece)
        auto raw = [&](int64_t i, int c) -> float {
            const float v = smp[i * srcCh + c];
            return gained ? v * pk->displayGain(c, i) : v;
        };
        auto sampleAt = [&](int ch, double u) -> float {
            // linear interpolation between frames, clamped to the track
            const int c = std::min(ch, srcCh - 1);
            if (u <= 0) return raw(0, c);
            const int64_t i = int64_t(u);
            if (i >= total - 1) return raw(total - 1, c);
            const float fr = float(u - double(i));
            return raw(i, c) * (1.f - fr) + raw(i + 1, c) * fr;
        };
        // Color is taken from a window wider than one column (>= 4 px and
        // >= 150 ms) so it describes the passage rather than flickering per
        // beat/column; centered on the column, so it is stable while panning.
        const double sr = ad->sampleRate > 0 ? ad->sampleRate : 44100.0;
        const double colorWin = std::max(4.0 * fpp, (p.overview ? 0.6 : 0.15) * sr);
        // RMS core: full from kCoreFull samples/px up (so at ~1 s on screen,
        // ~35-40 spp, where loop edges are placed on pick attacks, the band is
        // the same solid min/max fill + RMS core as at song zooms), fading out
        // only below that, where a column holds a fraction of one cycle.
        constexpr double kCoreFade = 3.0, kCoreFull = 8.0;
        const float rmsW = lineMode ? 0.f : std::clamp(float((fpp - kCoreFade) / (kCoreFull - kCoreFade)), 0.f, 1.f);
        // At deep zooms one column's RMS is too noisy to read as a core: measure
        // it over at least kRmsWin frames centered on the column (min/max stay per pixel).
        constexpr double kRmsWin = 96.0;
        constexpr int kColChunk = 48;
        const std::function<void(int)> colJob = [&](int chunk) {
        WaveformPeaks::Summary s, sc, sr2;
        for (int x = chunk * kColChunk; x < std::min(W, (chunk + 1) * kColChunk); ++x) {
            double a, b;
            if (lineMode) { a = p.viewStart + x * fpp; b = a + fpp; }
            else { a = (k0 + x) * fpp; b = (k0 + x + 1) * fpp; }
            const int64_t fa = int64_t(std::floor(a)), fb = std::max<int64_t>(fa + 1, int64_t(std::floor(b)));
            const bool inside = b > 0 && a < double(total);
            if (!inside) { for (int l = 0; l < nl; ++l) cols[size_t(l) * W + x].on = false; continue; }
            // +1: include the next column's first sample so adjacent columns
            // always connect (a continuous trace instead of dashes when zoomed in).
            pk->summarize(std::max<int64_t>(0, fa), std::min(total, fb + 1), s);
            const WaveformPeaks::Summary* rs = &s;
            if (!lineMode && rmsW > 0.f && fpp < kRmsWin) {
                const double c = 0.5 * (a + b);
                pk->summarize(std::max<int64_t>(0, int64_t(c - kRmsWin / 2)), std::min(total, int64_t(c + kRmsWin / 2) + 1), sr2);
                rs = &sr2;
            }
            const RGBf peak0 = p.peak.IsOk() ? FromWx(p.peak) : kPeak;
            RGBf base = peak0;
            if (p.style == WaveStyle::Spectral) {
                const double c = 0.5 * (a + b);
                pk->summarize(std::max<int64_t>(0, int64_t(c - colorWin / 2)), std::min(total, int64_t(c + colorWin / 2) + 1), sc);
                base = Mix(peak0, SpectralColor(pk->spectralPosition(sc.band)), kBandTint);
            }
            for (int l = 0; l < nl; ++l) {
                const WaveLane& L = p.lanes[size_t(l)];
                Column& c = cols[size_t(l) * W + x];
                c.on = true;
                const float mid = L.top + L.height * 0.5f;
                const float half = L.height * 0.46f;
                const float vz = float(p.vzoom);
                auto Y = [&](float v) { return mid - std::clamp(v * vz, -1.06f, 1.06f) * half; };
                if (lineMode) {
                    auto val = [&](double u) {
                        if (L.channel >= 0) return sampleAt(L.channel, u);
                        return 0.5f * (sampleAt(0, u) + sampleAt(1, u));
                    };
                    float lo = std::min(val(a), val(b)), hi = std::max(val(a), val(b));
                    for (int64_t i = int64_t(std::ceil(a)); double(i) < b; ++i) {
                        const float v = val(double(i));
                        lo = std::min(lo, v); hi = std::max(hi, v);
                    }
                    const float vc = val(0.5 * (a + b));
                    const float thick = p.overview ? 0.5f : 0.85f;
                    c.iT = Y(hi) - thick; c.iB = Y(lo) + thick;
                    c.oT = std::min(mid, Y(vc)); c.oB = std::max(mid, Y(vc));
                    c.oc = Scale(base, 0.34f);
                    c.ic = Mix(base, kWhite, 0.22f);
                } else {
                    float mn, mx, r;
                    if (L.channel >= 0) { mn = s.mn[L.channel]; mx = s.mx[L.channel]; r = rs->rms[L.channel]; }
                    else { mn = std::min(s.mn[0], s.mn[1]); mx = std::max(s.mx[0], s.mx[1]);
                           r = std::sqrt(0.5f * (rs->rms[0] * rs->rms[0] + rs->rms[1] * rs->rms[1])); }
                    c.oT = Y(mx); c.oB = Y(mn);
                    if (c.oB - c.oT < 1.f) { const float m = 0.5f * (c.oT + c.oB); c.oT = m - 0.5f; c.oB = m + 0.5f; }
                    c.iT = std::max(c.oT, Y(std::min(r, mx)));
                    c.iB = std::min(c.oB, Y(std::max(-r, mn)));
                    // Flat colors: solid saturated peak fill, flat light RMS core.
                    c.oc = base;
                    c.ic = Mix(base, kWhite, p.overview ? 0.30f : 0.36f);
                    if (rmsW <= 0.f) {
                        // cycle-level zoom: a slightly thicker, brighter trace (no RMS core)
                        c.iT = c.iB = mid;
                        const float grow = p.overview ? 0.f : 0.45f;
                        c.oT -= grow; c.oB += grow;
                        c.oc = Mix(base, kWhite, 0.30f);
                    }
                    else if (rmsW < 1.f) {   // shrink the core toward the center as it fades
                        c.iT = mid + (c.iT - mid) * rmsW; c.iB = mid + (c.iB - mid) * rmsW;
                    }
                }
            }
        }
        };
        Pool::Get().run((W + kColChunk - 1) / kColChunk, colJob);

    }
    const auto t1 = clk::now();

    // ---- per-row background (lanes, center line, -6 dB guides)
    const RGBf bg = FromWx(wavecolors::kBg), laneBg = FromWx(p.overview ? wavecolors::kBg : wavecolors::kLaneBg);
    std::vector<RGBf> rowBg(size_t(H), bg);
    std::vector<int> rowLane(size_t(H), -1);
    for (int l = 0; l < nl; ++l) {
        const WaveLane& L = p.lanes[size_t(l)];
        const float mid = L.top + L.height * 0.5f, half = L.height * 0.46f;
        for (int y = std::max(0, L.top); y < std::min(H, L.top + L.height); ++y) {
            rowLane[size_t(y)] = l;
            RGBf c = laneBg;
            if (!p.overview) {
                // flat near-black lane (no vignette): maximum contrast for the peak outline
                const float g6 = 0.5f * float(p.vzoom);
                for (float gv : {g6, -g6}) {
                    if (g6 >= 1.0f) continue;
                    const float gy = mid - gv * half;
                    const float cv = Cov(float(y), gy - 0.5f, gy + 0.5f);
                    c = Mix(c, RGBf{36, 41, 52}, cv);
                }
            }
            const float cc = Cov(float(y), mid - 0.5f, mid + 0.5f);
            c = Mix(c, FromWx(wavecolors::kCenter), cc * (p.overview ? 0.6f : 1.f));
            rowBg[size_t(y)] = c;
        }
    }

    // ---- fill (row bands in parallel; each band owns its rows)
    {
        wxNativePixelData data(out);
        if (!data) return st;
        const bool hasGrid = int(p.gridColumns.size()) == W;
        const bool hasTint = int(p.tint.size()) == W;
        const RGBf selC{190, 215, 255};
        constexpr int kRowChunk = 24;
        const std::function<void(int)> rowJob = [&](int chunk) {
            const int y0 = chunk * kRowChunk, y1 = std::min(H, y0 + kRowChunk);
            wxNativePixelData::Iterator rowIt(data);
            rowIt.OffsetY(data, y0);
            for (int y = y0; y < y1; ++y) {
                wxNativePixelData::Iterator px = rowIt;
                const RGBf b0 = rowBg[size_t(y)];
                const int l = rowLane[size_t(y)];
                const float fy = float(y);
                const Column* cl = l >= 0 ? &cols[size_t(l) * W] : nullptr;
                for (int x = 0; x < W; ++x, ++px) {
                    RGBf c = b0;
                    if (hasGrid && p.gridColumns[size_t(x)]) c = Mix(c, RGBf{64, 72, 90}, p.gridColumns[size_t(x)] == 1 ? 0.55f : 0.22f);
                    if (cl && cl[x].on) {
                        const Column& k = cl[x];
                        const float co = Cov(fy, k.oT, k.oB);
                        if (co > 0.f) c = Mix(c, k.oc, co);
                        const float ci = Cov(fy, k.iT, k.iB);
                        if (ci > 0.f) c = Mix(c, k.ic, ci);
                    }
                    if (hasTint && p.tint[size_t(x)] && l >= 0) {
                        const uint8_t t = p.tint[size_t(x)];
                        if (t & 1) c = Mix(c, RGBf{12, 13, 17}, 0.52f);
                        if (t & 2) c = Mix(c, RGBf{12, 13, 17}, 0.22f);
                        if (t & 4) c = Mix(c, selC, 0.16f);
                    }
                    px.Red() = (unsigned char)(c.r + 0.5f);
                    px.Green() = (unsigned char)(c.g + 0.5f);
                    px.Blue() = (unsigned char)(c.b + 0.5f);
                }
                rowIt.OffsetY(data, 1);
            }
        };
        Pool::Get().run((H + kRowChunk - 1) / kRowChunk, rowJob);
    }
    const auto t2 = clk::now();
    st.summarizeMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    st.fillMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
    return st;
}

} // namespace rm

// ---------------------------------------------------------------- shared pool / spectrum


namespace rm {

void ParallelFor(int n, const std::function<void(int)>& fn) { Pool::Get().run(n, fn); }

namespace {

// Heat map close to an audio editor's spectral display / matplotlib "inferno":
// black -> indigo -> purple -> red -> orange -> yellow -> pale yellow.
const Stop kHeat[] = {
    {0.00f, {6, 6, 12}},
    {0.14f, {30, 12, 70}},
    {0.30f, {88, 20, 110}},
    {0.46f, {150, 38, 100}},
    {0.62f, {210, 70, 62}},
    {0.77f, {244, 128, 30}},
    {0.90f, {250, 196, 50}},
    {1.00f, {252, 252, 180}},
};

RGBf HeatColor(float t)
{
    t = std::clamp(t, 0.f, 1.f);
    for (size_t i = 1; i < std::size(kHeat); ++i)
        if (t <= kHeat[i].t) {
            const float u = (t - kHeat[i - 1].t) / (kHeat[i].t - kHeat[i - 1].t);
            return Mix(kHeat[i - 1].c, kHeat[i].c, u);
        }
    return kHeat[std::size(kHeat) - 1].c;
}

} // namespace

WaveRasterStats RasterizeSpectrum(const SpecRasterParams& p, wxBitmap& out)
{
    using clk = std::chrono::steady_clock;
    WaveRasterStats st;
    const int W = std::max(1, p.width), H = std::max(1, p.height);
    if (!out.IsOk() || out.GetWidth() != W || out.GetHeight() != H) out.Create(W, H, 24);
    const auto t0 = clk::now();
    const int nb = p.spec ? p.spec->bins() : 0;
    const bool have = p.columns && nb > 0 && p.columns->size() == size_t(W) * size_t(nb);

    // byte -> color
    RGBf lut[256];
    for (int v = 0; v < 256; ++v) {
        const double db = Spectrogram::ByteToDb(v);
        const float t = float((db - p.loDb) / std::max(1.0, p.hiDb - p.loDb));
        lut[v] = HeatColor(std::pow(std::clamp(t, 0.f, 1.f), 1.35f));   // gamma: darker bed, partials pop
    }
    // row -> bin range
    struct Row { float a, b; float guide; float off; };
    static const std::vector<float> kNoOffsets;
    const std::vector<float>& offs = p.spec ? p.spec->binOffsets() : kNoOffsets;
    std::vector<Row> rows(static_cast<size_t>(H));
    const double lf = std::log(p.fLo), hf = std::log(p.fHi);
    auto rowFreq = [&](double y) { return std::exp(hf + (lf - hf) * (y / H)); };
    for (int y = 0; y < H; ++y) {
        Row& r = rows[size_t(y)];
        const double fTop = rowFreq(y), fBot = rowFreq(y + 1.0);
        r.a = float(std::clamp(Spectrogram::FreqBin(fBot), 0.0, double(nb - 1)));
        r.b = float(std::clamp(Spectrogram::FreqBin(fTop), 0.0, double(nb - 1)));
        {
            const float c = 0.5f * (r.a + r.b);
            const int j = std::clamp(int(c), 0, std::max(0, nb - 2));
            r.off = int(offs.size()) == nb && nb > 1 ? offs[size_t(j)] + (offs[size_t(j + 1)] - offs[size_t(j)]) * (c - j) : 0.f;
        }
        r.guide = 0;
        for (double g : p.guideFreqs) {
            if (g <= p.fLo || g >= p.fHi) continue;
            const double gy = (hf - std::log(g)) / (hf - lf) * H;
            r.guide = std::max(r.guide, Cov(float(y), float(gy - 0.5), float(gy + 0.5)));
        }
    }
    const auto t1 = clk::now();
    wxNativePixelData data(out);
    if (!data) return st;
    const bool hasGrid = int(p.gridColumns.size()) == W;
    const bool hasTint = int(p.tint.size()) == W;
    const RGBf selC{190, 215, 255}, guideC{200, 210, 235}, gridC{150, 160, 190};
    const RGBf empty{10, 10, 16};
    constexpr int kRowChunk = 16;
    const uint8_t* cols = have ? p.columns->data() : nullptr;
    const std::function<void(int)> rowJob = [&](int chunk) {
        const int y0 = chunk * kRowChunk, y1 = std::min(H, y0 + kRowChunk);
        wxNativePixelData::Iterator rowIt(data);
        rowIt.OffsetY(data, y0);
        for (int y = y0; y < y1; ++y) {
            wxNativePixelData::Iterator px = rowIt;
            const Row& r = rows[size_t(y)];
            const float center = 0.5f * (r.a + r.b);
            const bool span = r.b - r.a >= 1.f;
            const int ja = int(std::lround(r.a)), jb = std::max(ja, int(std::lround(r.b)) - 1);
            const int j0 = std::min(nb - 2, int(center));
            const float fr = center - float(j0);
            for (int x = 0; x < W; ++x, ++px) {
                RGBf c = empty;
                if (cols) {
                    const uint8_t* cp = cols + size_t(x) * nb;
                    float v;
                    if (span) { uint8_t m = cp[ja]; for (int j = ja + 1; j <= jb; ++j) m = std::max(m, cp[j]); v = m; }
                    else v = cp[j0] + (float(cp[j0 + 1]) - float(cp[j0])) * fr;
                    v = std::clamp(v + r.off, 0.f, 255.f);
                    const int vi = int(v);
                    const float vf = v - float(vi);
                    c = vi >= 255 ? lut[255] : Mix(lut[vi], lut[vi + 1], vf);
                }
                if (r.guide > 0.f) c = Mix(c, guideC, 0.16f * r.guide);
                if (hasGrid && p.gridColumns[size_t(x)]) c = Mix(c, gridC, p.gridColumns[size_t(x)] == 1 ? 0.16f : 0.06f);
                if (hasTint && p.tint[size_t(x)]) {
                    const uint8_t t = p.tint[size_t(x)];
                    if (t & 1) c = Mix(c, RGBf{8, 8, 12}, 0.55f);
                    if (t & 2) c = Mix(c, RGBf{8, 8, 12}, 0.22f);
                    if (t & 4) c = Mix(c, selC, 0.14f);
                }
                px.Red() = (unsigned char)(c.r + 0.5f);
                px.Green() = (unsigned char)(c.g + 0.5f);
                px.Blue() = (unsigned char)(c.b + 0.5f);
            }
            rowIt.OffsetY(data, 1);
        }
    };
    Pool::Get().run((H + kRowChunk - 1) / kRowChunk, rowJob);
    st.summarizeMs = std::chrono::duration<double, std::milli>(t1 - t0).count();
    st.fillMs = std::chrono::duration<double, std::milli>(clk::now() - t1).count();
    return st;
}

} // namespace rm

// ---------------------------------------------------------------- raster self-test

namespace rm {

std::vector<std::string> RunWaveRasterSelfTest(bool& allPassed)
{
    std::vector<std::string> out;
    auto check = [&](bool ok, const char* name, const std::string& detail) {
        char b[512];
        std::snprintf(b, sizeof b, "wave-selftest: %s %-30s %s", ok ? "PASS" : "FAIL", name, detail.c_str());
        out.emplace_back(b);
        if (!ok) allPassed = false;
    };
    // Synthetic guitar line: a re-picked G3 (196 Hz + octave), each pick a hard
    // attack decaying until the next one, so every column has signal.
    constexpr int sr = 44100;
    constexpr int64_t N = 2 * sr;
    constexpr double kPi = 3.14159265358979323846;
    auto ad = std::make_shared<AudioData>();
    ad->sampleRate = sr;
    ad->channels = 2;
    ad->samples.assign(size_t(N) * 2, 0.f);
    const double attacks[] = {0.05, 0.31, 0.55, 0.78, 1.02, 1.30};
    for (int64_t i = 0; i < N; ++i) {
        const double t = double(i) / sr;
        double a0 = -1;
        for (double a : attacks) if (t >= a) a0 = a;
        if (a0 < 0) continue;
        const double u = t - a0;
        const double v = 0.62 * std::exp(-u * 6.0) * (std::sin(2 * kPi * 196.0 * u) + 0.35 * std::sin(2 * kPi * 392.0 * u + 0.4));
        ad->samples[size_t(i) * 2] = ad->samples[size_t(i) * 2 + 1] = float(v);
    }
    WaveformPeaks peaks;
    peaks.build(ad);

    WaveRasterParams p;
    p.peaks = &peaks;
    p.width = 1200;
    p.height = 240;
    p.framesPerPixel = 37.0;            // ~1.0 s visible: where loop edges go on pick attacks
    p.viewStart = 0.2 * sr;
    p.style = WaveStyle::Classic;
    p.lanes.push_back(WaveLane{0, p.height, 0});
    wxBitmap bmp, ref;
    RasterizeWave(p, bmp);
    WaveRasterParams pr = p;
    pr.peaks = nullptr;                 // background only (lane, center line, dB guides)
    RasterizeWave(pr, ref);

    const int W = p.width, H = p.height;
    std::vector<RGBf> px(size_t(W) * H), rf(size_t(W) * H);
    auto grab = [&](wxBitmap& b, std::vector<RGBf>& dst) {
        wxNativePixelData data(b);
        if (!data) return false;
        wxNativePixelData::Iterator row(data);
        for (int y = 0; y < H; ++y) {
            wxNativePixelData::Iterator it = row;
            for (int x = 0; x < W; ++x, ++it) dst[size_t(y) * W + x] = {float(it.Red()), float(it.Green()), float(it.Blue())};
            row.OffsetY(data, 1);
        }
        return true;
    };
    if (!grab(bmp, px) || !grab(ref, rf)) { check(false, "raster readback", "no pixel data"); return out; }
    auto same = [](RGBf a, RGBf b, float tol) { return std::abs(a.r - b.r) <= tol && std::abs(a.g - b.g) <= tol && std::abs(a.b - b.b) <= tol; };
    const RGBf peakC = kPeak, coreC = Mix(kPeak, kWhite, 0.36f);

    const float mid = H * 0.5f, half = H * 0.46f;
    auto Y = [&](float v) { return mid - std::clamp(v, -1.06f, 1.06f) * half; };
    const double fpp = p.framesPerPixel, k0 = std::floor(p.viewStart / fpp);
    long solidBad = 0, solidRows = 0, outsideBad = 0, edgeBad = 0, gaps = 0, joins = 0, coreCols = 0, loudCols = 0;
    std::vector<int> top(size_t(W), -1), bot(size_t(W), -1);
    for (int x = 0; x < W; ++x) {
        const double a = (k0 + x) * fpp, b = a + fpp;
        const int64_t fa = int64_t(std::floor(a)), fb = std::max<int64_t>(fa + 1, int64_t(std::floor(b)));
        float mn = 1e9f, mx = -1e9f;
        for (int64_t i = std::max<int64_t>(0, fa); i < std::min(N, fb + 1); ++i) { mn = std::min(mn, ad->samples[size_t(i) * 2]); mx = std::max(mx, ad->samples[size_t(i) * 2]); }
        float yT = Y(mx), yB = Y(mn);
        if (yB - yT < 1.f) { const float m = 0.5f * (yT + yB); yT = m - 0.5f; yB = m + 0.5f; }
        int nCore = 0;
        for (int y = 0; y < H; ++y) {
            const RGBf c = px[size_t(y) * W + x];
            const bool painted = !same(c, rf[size_t(y) * W + x], 6.f);
            if (painted) { if (top[size_t(x)] < 0) top[size_t(x)] = y; bot[size_t(x)] = y; }
            if (float(y) >= std::ceil(yT) && float(y + 1) <= std::floor(yB)) {   // fully inside the min/max band
                ++solidRows;
                // opaque: peak color, core color or the anti-aliased core edge between them, never the lane
                const float tc = std::clamp((c.r - peakC.r) / (coreC.r - peakC.r), 0.f, 1.f);
                if (!same(c, Mix(peakC, coreC, tc), 1.5f)) ++solidBad;
                if (same(c, coreC, 1.5f)) ++nCore;
            } else if ((float(y) < std::floor(yT) - 1.f || float(y) > std::ceil(yB) + 1.f) && painted) {
                ++outsideBad;   // nothing (no envelope, no halo) outside the per-pixel band
            }
        }
        if (top[size_t(x)] < 0 || std::abs(top[size_t(x)] - yT) > 1.5f || std::abs(bot[size_t(x)] + 1 - yB) > 1.5f) ++edgeBad;
        for (int y = std::max(0, top[size_t(x)]); top[size_t(x)] >= 0 && y <= bot[size_t(x)]; ++y)
            if (same(px[size_t(y) * W + x], rf[size_t(y) * W + x], 6.f)) { ++gaps; break; }
        if (mx - mn > 0.3f) { ++loudCols; if (nCore >= 3) ++coreCols; }
        if (x > 0 && top[size_t(x)] >= 0 && top[size_t(x - 1)] >= 0 &&
            (top[size_t(x)] > bot[size_t(x - 1)] + 1 || top[size_t(x - 1)] > bot[size_t(x)] + 1)) ++joins;
    }
    char d[200];
    std::snprintf(d, sizeof d, "%ld of %ld in-band pixels not opaque peak/core color", solidBad, solidRows);
    check(solidRows > 0 && solidBad == 0, "37 spp: solid min/max band", d);
    std::snprintf(d, sizeof d, "%ld of %ld loud columns have an opaque RMS core", coreCols, loudCols);
    check(loudCols > 0 && coreCols * 100 >= loudCols * 95, "37 spp: RMS core", d);
    std::snprintf(d, sizeof d, "%ld pixels painted outside the per-pixel band (envelope/halo)", outsideBad);
    check(outsideBad == 0, "37 spp: nothing outside band", d);
    std::snprintf(d, sizeof d, "%ld of %d columns whose band misses the true min/max by > 1.5 px", edgeBad, W);
    check(edgeBad == 0, "37 spp: band reaches the peaks", d);
    std::snprintf(d, sizeof d, "%ld columns with holes, %ld breaks between neighbors", gaps, joins);
    check(gaps == 0 && joins == 0, "37 spp: continuous band", d);
    std::snprintf(d, sizeof d, "first col rows %d..%d, last col rows %d..%d", top[0], bot[0], top[size_t(W - 1)], bot[size_t(W - 1)]);
    check(top[0] >= 0 && top[size_t(W - 1)] >= 0, "37 spp: drawn edge to edge", d);
    return out;
}

} // namespace rm
