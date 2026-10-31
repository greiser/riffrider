#include "isolate/SoloMap.h"

#include "isolate/GuitarShare.h"
#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kN = kShareN, kH = kShareHop, kB = kShareBins;
constexpr uint16_t kNone = 0xFFFF;
// Contrast against the rest of the song: a cell louder in the loop than elsewhere is raised by
// 10^(contrast / kContrastDiv), the contrast clipped to 0..kContrastMaxDb (at most x1.26); cells as loud or
// louder elsewhere are left as they are. Mild on purpose: on 39 13 s loops of the guitar eval excerpts
// (src/isolate/eval/results/fit_eval.md) a stronger weight (x0.5 .. x2 at -9 .. +9 dB) cost 0.055 of mean
// AUC, because the guitar parts there play all through the excerpt; this one costs 0.001.
constexpr double kContrastMaxDb = 6.0, kContrastDiv = 60.0;
constexpr int kOutsideFrames = 600;   // analysis frames sampled from the rest of the song (at most)

std::vector<float> HannWin()
{
    std::vector<float> w(static_cast<size_t>(kN));
    for (int j = 0; j < kN; ++j) w[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / kN));
    return w;
}

// Channel powers of one window starting at `st` (bins 0..kB-1). `frames` = the audio's length.
void FramePowers(const AudioData& x, int64_t st, int64_t offset, const Fft& fft, const std::vector<float>& win,
                 std::vector<std::complex<float>>& z, float* l2, float* r2)
{
    const int64_t len = x.frames();
    for (int j = 0; j < kN; ++j) {
        const int64_t p = st + j - offset;
        float l = 0.f, r = 0.f;
        if (p >= 0 && p < len) { l = x.samples[size_t(2 * p)]; r = x.samples[size_t(2 * p + 1)]; }
        z[size_t(j)] = {win[size_t(j)] * l, win[size_t(j)] * r};
    }
    fft.forward(z.data());
    for (int k = 0; k < kB; ++k) {
        const std::complex<float> zb = z[size_t(k)], zm = std::conj(z[size_t((kN - k) % kN)]);
        l2[k] = std::norm(0.5f * (zb + zm));
        r2[k] = std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm));
    }
}

std::vector<int> ColumnOfBin(const SoloMap& m)
{
    std::vector<int> col(size_t(kB), -1);
    for (int k = 1; k < kB; ++k) {
        const double hz = k * double(kEngineSampleRate) / kN;
        const int c = int(std::floor(m.colOf(hz)));
        if (c >= 0 && c < m.cols) col[size_t(k)] = c;
    }
    return col;
}

int RowOfPan(double pan, int rows) { return std::clamp(int(std::floor((pan + 1.0) / 2.0 * rows)), 0, rows - 1); }
} // namespace

double SoloMap::colHz(double c) const { return loHz * std::pow(hiHz / loHz, c / cols); }
double SoloMap::colOf(double hz) const { return std::log(std::max(hz, 1e-9) / loHz) / std::log(hiHz / loHz) * cols; }
double SoloMap::rowPan(double r, int rows) { return r / rows * 2.0 - 1.0; }
double SoloMap::rowOf(double pan, int rows) { return (pan + 1.0) / 2.0 * rows; }

std::vector<float> SoloMap::sliceAt(int64_t pos) const
{
    std::vector<float> e;
    if (frames <= 0 || cellOf.size() < size_t(frames) * kB) return e;
    const int64_t f = int64_t(std::floor(double(pos - start - window / 2) / hop + 0.5));
    if (f < -1 || f > frames) return e;
    e.assign(size_t(rows) * cols, 0.f);
    for (int64_t t = std::max<int64_t>(0, f - 1); t <= std::min<int64_t>(frames - 1, f + 1); ++t)
        for (int k = 1; k < kB; ++k) {
            const uint16_t c = cellOf[size_t(t) * kB + k];
            if (c != kNone) e[c] += power[size_t(t) * kB + k];
        }
    return e;
}

bool BuildSoloMap(const MapRequest& r, SoloMap& m, const std::atomic<bool>* cancel, const std::function<void(const SoloMap&)>* stage)
{
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    m = {};
    if (!r.mix) return false;
    const AudioData& mix = *r.mix;
    const int64_t len = mix.frames();
    const int64_t a = std::clamp<int64_t>(r.a, 0, len), b = std::clamp<int64_t>(r.b, a, len);
    if (b - a < kN) return false;
    const int F = int((b - a - kN) / kH + 1);
    m.a = a;
    m.b = b;
    m.start = a;
    m.frames = F;
    m.hop = kH;
    m.window = kN;
    const int cells = m.rows * m.cols;
    const std::vector<int> col = ColumnOfBin(m);

    // ---- stage 1: the mix's power per cell (frequency column x stereo position row)
    const Fft fft(kN);
    const std::vector<float> win = HannWin();
    std::vector<std::complex<float>> z(static_cast<size_t>(kN));
    std::vector<float> l2(size_t(F) * kB), r2(size_t(F) * kB);
    for (int f = 0; f < F; ++f) {
        if (cancel && *cancel) return false;
        FramePowers(mix, a + int64_t(f) * kH, 0, fft, win, z, l2.data() + size_t(f) * kB, r2.data() + size_t(f) * kB);
    }
    m.cellOf.assign(size_t(F) * kB, kNone);
    m.power.assign(size_t(F) * kB, 0.f);
    m.energy.assign(size_t(cells), 0.f);
    for (int f = 0; f < F; ++f)
        for (int k = 1; k < kB; ++k) {
            const size_t i = size_t(f) * kB + k;
            m.power[i] = l2[i] + r2[i];
            if (col[size_t(k)] < 0) continue;
            // stereo position from 3 frames x 3 bins of channel power (as the filter's stereo window)
            double sl = 0, sr = 0;
            for (int df = -1; df <= 1; ++df) {
                const int ff = std::clamp(f + df, 0, F - 1);
                for (int dk = -1; dk <= 1; ++dk) {
                    const int kk = std::clamp(k + dk, 1, kB - 1);
                    sl += l2[size_t(ff) * kB + kk];
                    sr += r2[size_t(ff) * kB + kk];
                }
            }
            const double al = std::sqrt(sl), ar = std::sqrt(sr);
            const double pan = al + ar > 1e-20 ? (ar - al) / (ar + al) : 0.0;
            const int c = m.cell(RowOfPan(pan, m.rows), col[size_t(k)]);
            m.cellOf[i] = uint16_t(c);
            m.energy[size_t(c)] += m.power[i];
        }
    for (float e : m.energy) m.maxDb = std::max(m.maxDb, 10.0 * std::log10(std::max(1e-30, double(e))));
    m.source = "energy";
    m.firstSeconds = std::chrono::duration<double>(Clock::now() - t0).count();
    if (stage && *stage) (*stage)(m);

    // ---- contrast against the rest of the song outside the loop (sampled frames, 1 frame x 3 bins pan)
    std::vector<double> weight(size_t(cells), 1.0);
    const int64_t outside = a + (len - b);
    if (r.contrast && outside >= 4 * kN) {
        const int64_t step = std::max<int64_t>(kH, outside / kOutsideFrames);
        std::vector<double> eo(size_t(cells), 0.0);
        int nOut = 0;
        std::vector<float> ol(static_cast<size_t>(kB)), orr(static_cast<size_t>(kB));
        auto take = [&](int64_t st) {
            FramePowers(mix, st, 0, fft, win, z, ol.data(), orr.data());
            for (int k = 1; k < kB; ++k) {
                if (col[size_t(k)] < 0) continue;
                double sl = 0, sr = 0;
                for (int dk = -1; dk <= 1; ++dk) {
                    const int kk = std::clamp(k + dk, 1, kB - 1);
                    sl += ol[size_t(kk)];
                    sr += orr[size_t(kk)];
                }
                const double al = std::sqrt(sl), ar = std::sqrt(sr);
                const double pan = al + ar > 1e-20 ? (ar - al) / (ar + al) : 0.0;
                eo[size_t(m.cell(RowOfPan(pan, m.rows), col[size_t(k)]))] += ol[size_t(k)] + orr[size_t(k)];
            }
            ++nOut;
        };
        for (int64_t st = 0; st + kN <= a; st += step) { if (cancel && *cancel) return false; take(st); }
        for (int64_t st = b; st + kN <= len; st += step) { if (cancel && *cancel) return false; take(st); }
        if (nOut > 0) {
            double mx = 0;
            for (int c = 0; c < cells; ++c) mx = std::max(mx, double(m.energy[size_t(c)]) / F);
            const double eps = std::max(1e-30, mx * 1e-6);
            m.contrast.assign(size_t(cells), 0.f);
            for (int c = 0; c < cells; ++c) {
                const double inD = double(m.energy[size_t(c)]) / F, outD = eo[size_t(c)] / nOut;
                const double cdb = 10.0 * std::log10((inD + eps) / (outD + eps));
                m.contrast[size_t(c)] = float(cdb);
                weight[size_t(c)] = std::pow(10.0, std::clamp(cdb, 0.0, kContrastMaxDb) / kContrastDiv);
            }
        }
    }
    // ---- stage 2: the guitar's share of each cell
    auto finish = [&](const std::vector<double>& gsum) {
        m.guitarFrac.assign(size_t(cells), 0.f);
        m.highlight.assign(size_t(cells), 0.f);
        for (int c = 0; c < cells; ++c) {
            const double e = m.energy[size_t(c)];
            m.guitarFrac[size_t(c)] = e > 0 ? float(std::clamp(gsum[size_t(c)] / e, 0.0, 1.0)) : 0.f;
            m.highlight[size_t(c)] = float(std::clamp(double(m.guitarFrac[size_t(c)]) * weight[size_t(c)], 0.0, 1.0));
        }
    };
    std::vector<double> gsum(size_t(cells), 0.0);
    if (r.guitar && r.guitar->frames() > 0) {
        std::vector<float> gl(static_cast<size_t>(kB)), gr(static_cast<size_t>(kB));
        for (int f = 0; f < F; ++f) {
            if (cancel && *cancel) return false;
            FramePowers(*r.guitar, a + int64_t(f) * kH, r.guitarOffset, fft, win, z, gl.data(), gr.data());
            for (int k = 1; k < kB; ++k) {
                const size_t i = size_t(f) * kB + k;
                if (m.cellOf[i] == kNone) continue;
                gsum[m.cellOf[i]] += std::min(double(gl[size_t(k)] + gr[size_t(k)]), double(m.power[i]));
            }
        }
        m.source = "guitar stem";
    } else {
        auto accumulate = [&](const ShareMap& sm) {
            std::fill(gsum.begin(), gsum.end(), 0.0);
            for (int f = 0; f < F; ++f)
                for (int k = 1; k < kB; ++k) {
                    const size_t i = size_t(f) * kB + k;
                    if (m.cellOf[i] == kNone) continue;
                    gsum[m.cellOf[i]] += double(sm.share[i]) * m.power[i];
                }
        };
        ShareMap sm;
        ShareOptions opt;
        opt.maxTreeFrames = kMapTreeFrames;
        opt.interpolate = true;
        // progressive: the quick pass (every 3rd analyzed frame) is the map's first highlight
        opt.onFirst = [&](const ShareMap& first) {
            if (first.frames != F) return;
            accumulate(first);
            m.source = "learned share";
            finish(gsum);
            m.readySeconds = std::chrono::duration<double>(Clock::now() - t0).count();
            m.readyHighlight = m.highlight;
            if (stage && *stage) (*stage)(m);
        };
        if (!EstimateGuitarShare(mix, a, b, sm, opt, cancel)) return false;
        if (sm.frames != F) return false;
        accumulate(sm);
        m.source = "learned share";
    }
    finish(gsum);
    if (m.readySeconds <= 0) { m.readySeconds = std::chrono::duration<double>(Clock::now() - t0).count(); m.readyHighlight = m.highlight; }
    m.done = true;
    m.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    return !(cancel && *cancel);
}

// ---------------------------------------------------------------------------
MapBuilder::~MapBuilder()
{
    cancel();
    reap(true);
}

void MapBuilder::reap(bool all)
{
    for (auto it = m_threads.begin(); it != m_threads.end();) {
        if (all || it->second->done) {
            if (it->first.joinable()) it->first.join();
            it = m_threads.erase(it);
        } else {
            ++it;
        }
    }
}

void MapBuilder::cancel()
{
    if (m_run) m_run->cancel = true;
    m_run = nullptr;
}

bool MapBuilder::running() const { return m_run && !m_run->done; }

bool MapBuilder::sameRequest(const MapRequest& r) const
{
    return r.mix.get() == m_mix && r.guitar.get() == m_stem && r.a == m_a && r.b == m_b;
}

std::shared_ptr<const SoloMap> MapBuilder::latest() const
{
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_latest;
}

void MapBuilder::publish(std::shared_ptr<const SoloMap> m)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_latest = std::move(m);
    }
    ++m_serial;
}

void MapBuilder::start(const MapRequest& r)
{
    cancel();
    reap(false);
    m_mix = r.mix.get();
    m_stem = r.guitar.get();
    m_a = r.a;
    m_b = r.b;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_latest = nullptr;
    }
    ++m_serial;
    auto run = std::make_shared<Run>();
    m_run = run;
    const MapRequest req = r;
    std::thread t([this, run, req] {
        SoloMap m;
        const std::function<void(const SoloMap&)> stage = [&](const SoloMap& s) {
            if (!run->cancel) publish(std::make_shared<SoloMap>(s));
        };
        const bool ok = BuildSoloMap(req, m, &run->cancel, &stage);
        if (ok && !run->cancel) publish(std::make_shared<SoloMap>(std::move(m)));
        run->done = true;
    });
    m_threads.emplace_back(std::move(t), run);
}

SoloMap MapBuilder::waitBlocking(const MapRequest& r)
{
    // the same range already finished or under way: wait for that one instead of starting over
    const auto have = latest();
    const bool same = sameRequest(r) && m_run;
    if (!(same && (running() || (have && have->done)))) start(r);
    for (;;) {
        if (m_run && m_run->done) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    reap(false);
    auto m = latest();
    return m ? *m : SoloMap{};
}

} // namespace rm::isolate
