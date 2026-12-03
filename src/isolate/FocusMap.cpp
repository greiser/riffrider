#include "isolate/FocusMap.h"

#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>

namespace rm::isolate {

namespace {
constexpr int kN = 4096;
constexpr int kMaxFrames = 1600;
constexpr double kPi = 3.14159265358979323846;
} // namespace

double EnergyMap::ColHz(double col) { return kMapLoHz * std::pow(kMapHiHz / kMapLoHz, col / kMapCols); }
double EnergyMap::ColOf(double hz) { return std::log(std::max(hz, 1e-3) / kMapLoHz) / std::log(kMapHiHz / kMapLoHz) * kMapCols; }
double EnergyMap::RowPan(double row) { return row / kMapRows * 2.0 - 1.0; }
double EnergyMap::RowOf(double pan) { return (pan + 1.0) / 2.0 * kMapRows; }

float EnergyMap::atHzPan(double hz, double pan) const
{
    if (db.empty()) return -120.f;
    const int c = std::clamp(int(ColOf(hz)), 0, cols - 1), r = std::clamp(int(RowOf(pan)), 0, rows - 1);
    return at(r, c);
}

bool BuildEnergyMap(const EnergyRequest& r, EnergyMap& m, const std::atomic<bool>* cancel)
{
    const auto t0 = std::chrono::steady_clock::now();
    m = EnergyMap{};
    m.a = r.a;
    m.b = r.b;
    m.source = r.source;
    m.range = r.range;
    m.audio = r.audio.get();
    if (!r.audio || r.b - r.a < 1024) return false;
    const AudioData& au = *r.audio;
    const int64_t len = au.frames();
    const double sr = au.sampleRate > 0 ? au.sampleRate : kEngineSampleRate;
    // the frames: evenly spread over [a, b), at most kMaxFrames, at most 50 % overlap
    const int64_t span = r.b - r.a;
    const int64_t hop = std::max<int64_t>(kN / 2, (span + kMaxFrames - 1) / kMaxFrames);
    const int frames = int(std::max<int64_t>(1, (span - kN) / hop + 1));
    // each FFT bin's power spread over the columns its band covers (log columns: the low bins span several)
    struct Share { int col; float w; };
    std::vector<std::vector<Share>> binCols(size_t(kN / 2 + 1));
    for (int b = 1; b <= kN / 2; ++b) {
        const double f0 = (b - 0.5) * sr / kN, f1 = (b + 0.5) * sr / kN;
        if (f1 < kMapLoHz || f0 > kMapHiHz) continue;
        const double c0 = std::max(0.0, EnergyMap::ColOf(std::max(f0, 1e-3))), c1 = std::min(double(kMapCols), EnergyMap::ColOf(f1));
        if (c1 <= c0) continue;
        for (int c = int(std::floor(c0)); c < int(std::ceil(c1)) && c < kMapCols; ++c) {
            const double ov = std::min(c1, double(c + 1)) - std::max(c0, double(c));
            if (ov > 0) binCols[size_t(b)].push_back({c, float(ov / (c1 - c0))});
        }
    }
    Fft fft(kN);
    std::vector<float> win(static_cast<size_t>(kN));
    for (int j = 0; j < kN; ++j) win[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / kN));
    std::vector<std::complex<float>> z(static_cast<size_t>(kN));
    std::vector<double> cell(size_t(kMapRows) * kMapCols, 0.0);
    for (int f = 0; f < frames; ++f) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return false;
        const int64_t start = r.a + int64_t(f) * hop - r.offset;
        for (int j = 0; j < kN; ++j) {
            const int64_t p = start + j;
            float l = 0.f, rr = 0.f;
            if (p >= 0 && p < len) {
                l = au.samples[size_t(p) * size_t(au.channels)];
                rr = au.samples[size_t(p) * size_t(au.channels) + size_t(std::min(1, au.channels - 1))];
            }
            for (const AudioDataPtr& x : r.more) {   // several parts: their sum
                if (!x || p < 0 || p >= x->frames()) continue;
                l += x->samples[size_t(p) * size_t(x->channels)];
                rr += x->samples[size_t(p) * size_t(x->channels) + size_t(std::min(1, x->channels - 1))];
            }
            z[size_t(j)] = {win[size_t(j)] * l, win[size_t(j)] * rr};
        }
        fft.forward(z.data());
        for (int b = 1; b <= kN / 2; ++b) {
            const auto& sh = binCols[size_t(b)];
            if (sh.empty()) continue;
            const std::complex<float> zb = z[size_t(b)], zm = std::conj(z[size_t((kN - b) % kN)]);
            const double l2 = std::norm(0.5f * (zb + zm)), r2 = std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm));
            const double p = l2 + r2;
            if (p <= 0) continue;
            const double al = std::sqrt(l2), ar = std::sqrt(r2);
            const double pan = (ar - al) / (ar + al);
            const int row = std::clamp(int(EnergyMap::RowOf(pan)), 0, kMapRows - 1);
            for (const Share& s : sh) cell[size_t(row) * kMapCols + size_t(s.col)] += p * s.w;
        }
    }
    // a light smoothing over neighboring stereo rows (one bin's position wanders a little from frame to frame)
    std::vector<double> sm(cell.size(), 0.0);
    for (int rr = 0; rr < kMapRows; ++rr)
        for (int c = 0; c < kMapCols; ++c) {
            double s = 0, w = 0;
            for (int d = -1; d <= 1; ++d) {
                const int q = rr + d;
                if (q < 0 || q >= kMapRows) continue;
                const double wt = d == 0 ? 1.0 : 0.35;
                s += wt * cell[size_t(q) * kMapCols + size_t(c)];
                w += wt;
            }
            sm[size_t(rr) * kMapCols + size_t(c)] = s / w;
        }
    double mx = 0;
    for (double v : sm) mx = std::max(mx, v);
    m.db.assign(sm.size(), -120.f);
    if (mx > 0)
        for (size_t i = 0; i < sm.size(); ++i) m.db[i] = float(10.0 * std::log10(std::max(sm[i] / mx, 1e-12)));
    std::vector<double> col(size_t(kMapCols), 0.0);
    for (int rr = 0; rr < kMapRows; ++rr)
        for (int c = 0; c < kMapCols; ++c) col[size_t(c)] += cell[size_t(rr) * kMapCols + size_t(c)];
    double cmx = 0;
    for (double v : col) cmx = std::max(cmx, v);
    m.colDb.assign(size_t(kMapCols), -120.f);
    if (cmx > 0)
        for (int c = 0; c < kMapCols; ++c) m.colDb[size_t(c)] = float(10.0 * std::log10(std::max(col[size_t(c)] / cmx, 1e-12)));
    m.done = true;
    m.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return true;
}

EnergyMapBuilder::~EnergyMapBuilder()
{
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_quit = true;
        m_cancel = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

void EnergyMapBuilder::request(const EnergyRequest& r)
{
    std::lock_guard<std::mutex> l(m_mutex);
    if (m_haveLast && m_last.same(r)) return;          // built
    if (m_running && m_run.same(r)) return;           // being built
    if (m_have && m_want.same(r)) return;             // queued
    m_want = r;
    m_have = true;
    m_cancel = true;
    if (!m_thread.joinable()) m_thread = std::thread([this] { run(); });
    m_cv.notify_all();
}

std::shared_ptr<const EnergyMap> EnergyMapBuilder::latest() const
{
    std::lock_guard<std::mutex> l(m_mutex);
    return m_latest;
}

bool EnergyMapBuilder::busy() const
{
    std::lock_guard<std::mutex> l(m_mutex);
    return m_running || m_have;
}

std::shared_ptr<const EnergyMap> EnergyMapBuilder::buildNow(const EnergyRequest& r)
{
    {
        std::lock_guard<std::mutex> l(m_mutex);
        if (m_haveLast && m_last.same(r) && m_latest) return m_latest;
        m_have = false;
        m_cancel = true;
    }
    auto m = std::make_shared<EnergyMap>();
    BuildEnergyMap(r, *m);
    std::lock_guard<std::mutex> l(m_mutex);
    m_latest = m;
    m_last = r;
    m_haveLast = true;
    ++m_serial;
    return m;
}

void EnergyMapBuilder::run()
{
    std::unique_lock<std::mutex> l(m_mutex);
    for (;;) {
        m_cv.wait(l, [this] { return m_quit || m_have; });
        if (m_quit) return;
        const EnergyRequest r = m_want;
        m_have = false;
        m_cancel = false;
        m_run = r;
        m_running = true;
        l.unlock();
        auto m = std::make_shared<EnergyMap>();
        const bool ok = BuildEnergyMap(r, *m, &m_cancel);
        l.lock();
        m_running = false;
        if (ok && !m_cancel.load()) {
            m_latest = m;
            m_last = r;
            m_haveLast = true;
            ++m_serial;
        }
    }
}

} // namespace rm::isolate
