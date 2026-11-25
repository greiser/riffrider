#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <string>
#include <cstring>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kGlide = 0.25;        // per hop (11.6 ms): ~40 ms time constant
constexpr int kZeroFramesToBypass = 6; // > frames overlapping one sample (4)

int64_t FloorDiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
int Mod(int64_t a, int m) { const int r = int(a % m); return r < 0 ? r + m : r; }
} // namespace

const std::array<Preset, 4>& Presets()
{
    // Guitar: low E 82 Hz, 24th fret on the high E 1319 Hz; pick attack and amp
    // presence up to ~5 kHz. A solo sits mostly above the rhythm parts' and the
    // bass's fundamentals, below the cymbals.
    static const std::array<Preset, 4> p{{
        {"lead", "Solo range", 250.0, 3150.0, "Solo register (B3 up) and pick attack. With a loop or selection it fits the handles to the solo there (Fit to the solo)"},
        {"rhythm", "Chord range", 100.0, 2500.0, "Chord body from the low E string up; drops bass, kick and cymbals"},
        {"bass", "Bass", 40.0, 400.0, "Bass guitar fundamentals and the low end"},
        {"vocals", "Vocals", 250.0, 4000.0, "Voice range; drops bass, kick and cymbals"},
    }};
    return p;
}

const Preset* FindPreset(const std::string& s)
{
    std::string k;
    for (char c : s) k += char(std::tolower(static_cast<unsigned char>(c)));
    for (const auto& p : Presets()) {
        std::string l;
        for (const char* c = p.label; *c; ++c) l += char(std::tolower(static_cast<unsigned char>(*c)));
        if (k == p.id || k == l) return &p;
    }
    // round 11: the chips say "Solo range" / "Chord range" (no part names with the stems); the older names still work here
    if (k == "solo" || k == "lead-guitar" || k == "lead-guitar-solo" || k == "lead guitar solo") return &Presets()[0];
    if (k == "rhythm-guitar" || k == "rhythm guitar" || k == "chords") return &Presets()[1];
    if (k == "vocal" || k == "voice") return &Presets()[3];
    return nullptr;
}

double BandWeight(double hz, double lowHz, double highHz, double edgeOct) noexcept
{
    if (hz <= 0.0) return 0.0;
    const double e = std::max(1e-3, edgeOct);
    const double l = std::log2(hz);
    const double a = std::clamp((l - (std::log2(lowHz) - 0.5 * e)) / e, 0.0, 1.0);
    const double b = std::clamp(((std::log2(highHz) + 0.5 * e) - l) / e, 0.0, 1.0);
    const double w = std::min(a, b);
    return 0.5 - 0.5 * std::cos(kPi * w);
}

double KeepWeight(double hz, double lowHz, double highHz, double edgeOct, double fuller) noexcept
{
    const double b = BandWeight(hz, lowHz, highHz, edgeOct);
    if (fuller <= 0.0) return b;
    const double r = std::exp2(kFullerOct);
    const double skirt = std::pow(10.0, kFullerDb / 20.0) * BandWeight(hz, lowHz / r, highHz * r, kFullerEdgeOct);
    return std::max(b, fuller * skirt);
}

double HarmonicWeight(double hz, const std::vector<int>& notes) noexcept
{
    double w = 0.0;
    const double rel = std::exp2(kHarmCents / 1200.0) - 1.0;
    for (int m : notes) {
        const double f0 = 440.0 * std::exp2((m - 69) / 12.0);
        for (int k = 1; k <= kHarmPartials; ++k) {
            const double fk = f0 * k;
            if (fk > 10000.0) break;
            const double half = std::max(fk * rel, kHarmMinHz);
            const double d = std::abs(hz - fk) / half;   // flat top to half way, then a raised-cosine edge
            if (d < 1.0) w = std::max(w, d <= 0.5 ? 1.0 : 0.5 + 0.5 * std::cos(kPi * (d - 0.5) * 2.0));
        }
    }
    return w;
}

double PanWeight(double pan, double lo, double hi) noexcept
{
    const double a = lo <= -1.0 ? 1.0 : std::clamp((pan - (lo - 0.5 * kPanEdge)) / kPanEdge, 0.0, 1.0);
    const double b = hi >= 1.0 ? 1.0 : std::clamp(((hi + 0.5 * kPanEdge) - pan) / kPanEdge, 0.0, 1.0);
    const double w = std::min(a, b);
    return 0.5 - 0.5 * std::cos(kPi * w);
}

double OutsideGain(double amountDb, bool mute) noexcept
{
    if (mute) return 0.0;
    return std::pow(10.0, std::clamp(amountDb, kMinAmountDb, 0.0) / 20.0);
}

// ---------------------------------------------------------------------------
Fft::Fft(int n) : m_n(n), m_rev(size_t(n)), m_tw(size_t(n / 2))
{
    int bits = 0;
    while ((1 << bits) < n) ++bits;
    for (int i = 0; i < n; ++i) {
        int r = 0;
        for (int b = 0; b < bits; ++b) if (i & (1 << b)) r |= 1 << (bits - 1 - b);
        m_rev[size_t(i)] = r;
    }
    for (int i = 0; i < n / 2; ++i) {
        const double a = -2.0 * kPi * i / n;
        m_tw[size_t(i)] = {float(std::cos(a)), float(std::sin(a))};
    }
}

void Fft::run(std::complex<float>* a, bool inv) const noexcept
{
    const int n = m_n;
    for (int i = 0; i < n; ++i) {
        const int r = m_rev[size_t(i)];
        if (i < r) std::swap(a[i], a[r]);
    }
    for (int len = 2; len <= n; len <<= 1) {
        const int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len) {
            for (int j = 0; j < half; ++j) {
                std::complex<float> w = m_tw[size_t(j * step)];
                if (inv) w = std::conj(w);
                const std::complex<float> u = a[i + j];
                const std::complex<float> v = a[i + j + half] * w;
                a[i + j] = u + v;
                a[i + j + half] = u - v;
            }
        }
    }
}

// ---------------------------------------------------------------------------
IsolateFilter::IsolateFilter()
    : m_fft(kN), m_win(size_t(kN)), m_spec(std::make_unique<Spec[]>(kSpecRing)),
      m_applySpec(std::make_unique<Spec[]>(kSpecRing)), m_out(std::make_unique<OutFrame[]>(kOutRing)),
      m_buf(size_t(kN) * kChannels), m_work(size_t(kN)), m_stemZ(size_t(kN)), m_gain(size_t(kBins)), m_keep(size_t(kBins)),
      m_harmTarget(std::make_unique<std::atomic<float>[]>(kBins)), m_harmG(size_t(kBins), 0.f),
      m_stemSpec(std::make_unique<Spec[]>(kSpecRing)), m_share(size_t(kBins), 0.f), m_panMix(size_t(kBins), 0.f),
      m_panStem(size_t(kBins), 0.f), m_tmpL(size_t(kBins), 0.f), m_tmpR(size_t(kBins), 0.f)
{
    for (int b = 0; b < kBins; ++b) m_harmTarget[b].store(0.f, std::memory_order_relaxed);
    for (int j = 0; j < kN; ++j) m_win[size_t(j)] = float(std::sqrt(0.5 - 0.5 * std::cos(2.0 * kPi * j / kN)));
    // First touch of every buffer here, not on the audio thread.
    for (int i = 0; i < kSpecRing; ++i) {
        std::fill(std::begin(m_spec[i].z), std::end(m_spec[i].z), 0.f);
        std::fill(std::begin(m_applySpec[i].z), std::end(m_applySpec[i].z), 0.f);
        std::fill(std::begin(m_stemSpec[i].z), std::end(m_stemSpec[i].z), 0.f);
    }
    for (int i = 0; i < kOutRing; ++i) std::fill(std::begin(m_out[i].y), std::end(m_out[i].y), 0.f);
    m_sweep.reserve(64);
}

void IsolateFilter::setParams(const Params& p)
{
    const double lo = std::clamp(p.lowHz, kMinHz, kMaxHz);
    const double hi = std::clamp(p.highHz, kMinHz, kMaxHz);
    m_lowHz = std::min(lo, hi);
    m_highHz = std::max(lo, hi);
    m_amountDb = std::clamp(p.amountDb, kMinAmountDb, 0.0);
    m_mute = p.mute;
    m_panLo = std::clamp(std::min(p.panLo, p.panHi), -1.0, 1.0);
    m_panHi = std::clamp(std::max(p.panLo, p.panHi), -1.0, 1.0);
    m_panOn = p.panOn;
    m_useStem = p.useStem;
    m_stemMask = p.stemMask;
    m_edgeOct = std::clamp(p.edgeOct, 0.02, 2.0);
    m_fuller = p.fuller;
    // Keep harmonics: rebuild the per-bin target only when it changes.
    const double harmDb = std::clamp(p.harmDb, kMinAmountDb, 0.0);
    if (p.harmonics != m_harmOn || p.harmNotes != m_harmNotes || harmDb != m_harmDb) {
        m_harmOn = p.harmonics;
        m_harmNotes = p.harmNotes;
        m_harmDb = harmDb;
        const double lvl = std::pow(10.0, harmDb / 20.0);
        bool any = false;
        for (int b = 0; b < kBins; ++b) {
            const float v = m_harmOn ? float(lvl * HarmonicWeight(b * double(kEngineSampleRate) / kN, m_harmNotes)) : 0.f;
            any |= v > 0.f;
            m_harmTarget[b].store(v, std::memory_order_relaxed);
        }
        m_harmAny.store(any, std::memory_order_release);
    }
    m_removed = p.removed;
    m_on = p.on;
    m_setNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                  std::memory_order_relaxed);
    m_setSeq.fetch_add(1, std::memory_order_release);
}

Params IsolateFilter::params() const
{
    Params p;
    p.on = m_on;
    p.lowHz = m_lowHz;
    p.highHz = m_highHz;
    p.amountDb = m_amountDb;
    p.mute = m_mute;
    p.panOn = m_panOn;
    p.panLo = m_panLo;
    p.panHi = m_panHi;
    p.useStem = m_useStem;
    p.stemMask = m_stemMask;
    p.edgeOct = m_edgeOct;
    p.fuller = m_fuller;
    p.harmonics = m_harmOn;
    p.harmNotes = m_harmNotes;
    p.harmDb = m_harmDb;
    p.removed = m_removed;
    return p;
}

void IsolateFilter::setGuitarStem(AudioDataPtr stem, int64_t offset)
{
    if (stem.get() == m_stem.load() && offset == m_stemOffset.load()) return;
    // The previous stem stays alive until the next change (seconds later), so a block the
    // render thread is computing right now never reads a freed buffer.
    m_stemHold[1] = std::move(m_stemHold[0]);
    m_stemHold[0] = std::move(stem);
    m_stemOffset = offset;
    m_stem = m_stemHold[0].get();
}

void IsolateFilter::setHarmShare(std::shared_ptr<const HarmShareGrid> grid)
{
    if (grid.get() == m_harmGrid.load()) return;
    // Like the guitar stem: the previous grid stays alive until the next change, so a hop the audio
    // thread is computing right now never reads a freed table.
    m_harmGridHold[1] = std::move(m_harmGridHold[0]);
    m_harmGridHold[0] = std::move(grid);
    m_harmGrid = m_harmGridHold[0].get();
}

void IsolateFilter::snap() { m_snap = true; }

void IsolateFilter::setSweep(std::vector<SweepPoint> pts)
{
    std::sort(pts.begin(), pts.end(), [](const SweepPoint& a, const SweepPoint& b) { return a.at < b.at; });
    m_sweep = std::move(pts);
}

void IsolateFilter::invalidate() noexcept
{
    for (int i = 0; i < kSpecRing; ++i) { m_spec[i].k = INT64_MIN; m_applySpec[i].k = INT64_MIN; m_stemSpec[i].k = INT64_MIN; }
    for (int i = 0; i < kOutRing; ++i) m_out[i].k = INT64_MIN;
}

void IsolateFilter::sourceChanged() noexcept { invalidate(); }

// ---------------------------------------------------------------------------
size_t IsolateFilter::read(IAudioSource& src, int64_t pos, float* dst, size_t frames) noexcept
{
    const bool on = m_on.load(std::memory_order_relaxed);
    if (m_active && !on && m_zeroFrames >= kZeroFramesToBypass) m_active = false;   // faded out completely
    if (!m_active && !on) {
        m_engagedPub.store(false, std::memory_order_relaxed);
        return src.read(pos, dst, frames);
    }
    if (!m_active) {
        // Switching on: the frames covering `pos` stay dry (what was just heard), the glide starts after them.
        m_active = true;
        m_zeroFrames = 0;
        invalidate();
        m_g.mix = 0.0;
        m_rampStartK = m_snap.load() ? INT64_MIN : FloorDiv(pos + kN / 2, kHop) + 1;
        m_lastK = INT64_MIN;
    }
    m_engagedPub.store(true, std::memory_order_relaxed);

    const int64_t len = src.length();
    if (pos < 0 || pos >= len || frames == 0) return 0;
    const size_t n = size_t(std::min<int64_t>(int64_t(frames), len - pos));
    std::memset(dst, 0, n * kChannels * sizeof(float));
    const int64_t k0 = FloorDiv(pos - kN / 2, kHop) + 1;
    const int64_t k1 = FloorDiv(pos + int64_t(n) - 1 + kN / 2, kHop);
    for (int64_t k = k0; k <= k1; ++k) {
        const OutFrame& o = outFrame(src, k);
        const int64_t start = k * kHop - kN / 2;
        const int64_t a = std::max(pos, start), b = std::min(pos + int64_t(n), start + kN);
        const float* y = o.y + (a - start) * kChannels;
        float* d = dst + (a - pos) * kChannels;
        for (int64_t i = 0, m = (b - a) * kChannels; i < m; ++i) d[i] += y[i];
    }
    return n;
}

void IsolateFilter::readWindow(IAudioSource& src, int64_t start, float* buf) noexcept
{
    std::memset(buf, 0, size_t(kN) * kChannels * sizeof(float));
    const int64_t len = src.length();
    const int64_t a = std::max<int64_t>(start, 0), b = std::min<int64_t>(start + kN, len);
    if (b > a) src.read(a, buf + (a - start) * kChannels, size_t(b - a));
}

const IsolateFilter::Spec& IsolateFilter::spectrum(IAudioSource& src, Spec* ring, int64_t k) noexcept
{
    Spec& s = ring[Mod(k, kSpecRing)];
    if (s.k == k) return s;
    readWindow(src, k * kHop - kN / 2, m_buf.data());
    for (int j = 0; j < kN; ++j) s.z[j] = {m_win[size_t(j)] * m_buf[size_t(2 * j)], m_win[size_t(j)] * m_buf[size_t(2 * j + 1)]};
    m_fft.forward(s.z);
    s.k = k;
    return s;
}

void IsolateFilter::stemSpectrum(int64_t k, std::complex<float>* z) noexcept
{
    const AudioData* st = m_stem.load(std::memory_order_acquire);
    const int64_t start = k * kHop - kN / 2 - m_stemOffset.load(std::memory_order_relaxed);
    const int64_t len = st ? st->frames() : 0;
    for (int j = 0; j < kN; ++j) {
        const int64_t p = start + j;
        float l = 0.f, r = 0.f;
        if (p >= 0 && p < len) { l = st->samples[size_t(2 * p)]; r = st->samples[size_t(2 * p + 1)]; }
        z[j] = {m_win[size_t(j)] * l, m_win[size_t(j)] * r};
    }
    m_fft.forward(z);
}

const IsolateFilter::Spec& IsolateFilter::stemSpec(int64_t k) noexcept
{
    // the ring holds one stem at one offset: a new stem (or offset) starts it over
    const AudioData* st = m_stem.load(std::memory_order_acquire);
    const int64_t off = m_stemOffset.load(std::memory_order_relaxed);
    if (st != m_stemRingFor || off != m_stemRingOff) {
        for (int i = 0; i < kSpecRing; ++i) m_stemSpec[i].k = INT64_MIN;
        m_stemRingFor = st;
        m_stemRingOff = off;
    }
    Spec& s = m_stemSpec[Mod(k, kSpecRing)];
    if (s.k == k) return s;
    stemSpectrum(k, s.z);
    s.k = k;
    return s;
}

void IsolateFilter::PanOf3(const Spec* fr[3], float* pl, float* pr, float* pan) noexcept
{
    // the stereo position per bin from 3 frames x 3 bins of channel power (as the stereo window always measured it)
    for (int b = 0; b < kBins; ++b) {
        float l2 = 0.f, r2 = 0.f;
        for (int i = 0; i < 3; ++i) {
            const std::complex<float> zb = fr[i]->z[b], zm = std::conj(fr[i]->z[(kN - b) % kN]);
            l2 += std::norm(0.5f * (zb + zm));
            r2 += std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm));
        }
        pl[b] = l2;
        pr[b] = r2;
    }
    for (int b = 0; b < kBins; ++b) {
        const int b0 = std::max(0, b - 1), b1 = std::min(kBins - 1, b + 1);
        float l2 = 0.f, r2 = 0.f;
        for (int i = b0; i <= b1; ++i) { l2 += pl[i]; r2 += pr[i]; }
        const double al = std::sqrt(double(l2)), ar = std::sqrt(double(r2));
        pan[b] = float((al + ar) > 1e-20 ? (ar - al) / (ar + al) : 0.0);
    }
}

void IsolateFilter::advanceGlide(int64_t k) noexcept
{
    // Measurement: the newest setParams() this hop picks up, and how long it took to get here.
    if (const uint64_t seq = m_setSeq.load(std::memory_order_acquire); seq != m_seenSeq) {
        m_seenSeq = seq;
        const int64_t now = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        m_pickNs.store(now - m_setNs.load(std::memory_order_relaxed), std::memory_order_relaxed);
        m_pickFrame.store(k * kHop, std::memory_order_relaxed);
        m_pickSeq.store(seq, std::memory_order_release);
    }
    double lowHz = m_lowHz.load(), highHz = m_highHz.load(), panLo = m_panLo.load(), panHi = m_panHi.load();
    if (!m_sweep.empty()) {
        const int64_t t = k * kHop;
        const SweepPoint* a = &m_sweep.front();
        const SweepPoint* b = a;
        for (const auto& p : m_sweep) { if (p.at <= t) a = &p; if (p.at >= t) { b = &p; break; } b = &p; }
        double u = 0.0;
        if (b->at > a->at) u = std::clamp(double(t - a->at) / double(b->at - a->at), 0.0, 1.0);
        lowHz = std::exp2(std::lerp(std::log2(a->lowHz), std::log2(b->lowHz), u));
        highHz = std::exp2(std::lerp(std::log2(a->highHz), std::log2(b->highHz), u));
        panLo = std::lerp(a->panLo, b->panLo, u);
        panHi = std::lerp(a->panHi, b->panHi, u);
    }
    Glide t;
    t.lo2 = std::log2(std::max(kMinHz, std::min(lowHz, highHz)));
    t.hi2 = std::log2(std::max(kMinHz, std::max(lowHz, highHz)));
    t.gain = OutsideGain(m_amountDb.load(), m_mute.load());
    t.panLo = std::min(panLo, panHi);
    t.panHi = std::max(panLo, panHi);
    t.pan = m_panOn.load() ? 1.0 : 0.0;
    t.inv = m_removed.load() ? 1.0 : 0.0;
    t.stem = (m_useStem.load() && m_stem.load() && !m_applyTo && t.inv == 0.0) ? 1.0 : 0.0;
    t.smask = (m_stemMask.load() && m_stem.load()) ? 1.0 : 0.0;   // round 10 (also measured through setApplyTo)
    // round 10 iteration 2: a box that narrows the guitar from its stem (IsolateFilter.h, kStemNarrowPow)
    {
        const bool panNarrow = t.pan > 0.0 && (t.panLo > -0.999 || t.panHi < 0.999);
        t.narrow = t.smask > 0.0 && (std::min(lowHz, highHz) > 30.0 || std::max(lowHz, highHz) < 15000.0 || panNarrow) ? 1.0 : 0.0;
        // round 11 iteration 2 ("iso-trim"): no steering of any kind. Round 10's side rule (a window that leaves out one hard
        // side took the box's sound from one channel, canceling what was panned to the other side) is removed with the named
        // null: a box only weights bins (band x stereo window x the stem's share), it never cancels a direction.
    }
    t.mix = m_on.load() ? 1.0 : 0.0;
    t.fuller = m_fuller.load() ? 1.0 : 0.0;
    // The switch-on hold covers only the frames played right after switching on. A seek or loop jump
    // (a frame that does not follow the last one) or passing the switch-on point ends it; otherwise
    // going back to before that point would keep the earlier audio dry until playback got there again.
    if (m_rampStartK != INT64_MIN && (k >= m_rampStartK || (m_lastK != INT64_MIN && k != m_lastK + 1)))
        m_rampStartK = INT64_MIN;
    const bool hold = k < m_rampStartK;          // covers the switch-on point: stays dry
    if (m_snap.exchange(false) || m_lastK == INT64_MIN) {
        const double mix = m_g.mix;
        m_g = t;
        if (m_lastK == INT64_MIN && m_rampStartK != INT64_MIN) m_g.mix = mix;   // a switch-on still glides in
    } else {
        auto go = [](double& v, double target) {
            v += (target - v) * kGlide;
            if (std::abs(target - v) < 1e-4) v = target;
        };
        go(m_g.lo2, t.lo2);
        go(m_g.hi2, t.hi2);
        go(m_g.gain, t.gain);
        go(m_g.panLo, t.panLo);
        go(m_g.panHi, t.panHi);
        go(m_g.pan, t.pan);
        go(m_g.stem, t.stem);
        go(m_g.fuller, t.fuller);
        go(m_g.inv, t.inv);
        go(m_g.smask, t.smask);
        go(m_g.narrow, t.narrow);
        if (!hold) go(m_g.mix, t.mix);
    }
    // Keep harmonics: glide every bin toward its target (snap: jump). Skipped while all are 0.
    {
        const bool jump = m_g.mix == 0.0 || m_lastK == INT64_MIN;
        if (m_harmAny.load(std::memory_order_acquire) || m_g.harm) {
            // Following the guitar: the share row of the analysis frame centered nearest this hop's
            // window (centered on k x kHop), else the range's share per bin.
            const HarmShareGrid* hg = m_harmGrid.load(std::memory_order_acquire);
            const float* row = nullptr;
            int rowBins = 0;
            if (hg && hg->frames > 0 && hg->bins > 0) {
                const double fpos = double(k * kHop - hg->start - hg->window / 2) / double(hg->hop);
                const int64_t f = int64_t(std::floor(fpos + 0.5));
                row = f >= 0 && f < hg->frames ? hg->share.data() + size_t(f) * size_t(hg->bins) : hg->mean.data();
                rowBins = hg->bins;
            }
            bool any = false;
            for (int b = 0; b < kBins; ++b) {
                float tv = m_harmTarget[b].load(std::memory_order_relaxed);
                if (row) tv *= b < rowBins ? row[b] : 0.f;
                float& v = m_harmG[size_t(b)];
                v = jump ? tv : v + (tv - v) * float(kGlide);
                if (std::abs(tv - v) < 1e-5f) v = tv;
                any |= v > 0.f;
            }
            m_g.harm = any;
        }
    }
    if (hold) m_g.mix = 0.0;
    m_lastK = k;
    if (!m_on.load() && m_g.mix == 0.0) ++m_zeroFrames;
    else m_zeroFrames = 0;
}

const IsolateFilter::OutFrame& IsolateFilter::outFrame(IAudioSource& src, int64_t k) noexcept
{
    OutFrame& o = m_out[Mod(k, kOutRing)];
    if (o.k == k) return o;
    advanceGlide(k);
    const Glide& g = m_g;
    const double sr = double(src.sampleRate() > 0 ? src.sampleRate() : kEngineSampleRate);
    const double lowHz = std::exp2(g.lo2), highHz = std::exp2(g.hi2), edge = m_edgeOct.load();

    // Per-bin keep weight: band x (optional) stereo window.
    const Spec& s = spectrum(src, m_spec.get(), k);
    // Round 10: "Guitar from its stem": x the stem's share of each bin, the stereo window by the stem's own position.
    // A separate path, so everything without it computes exactly what it did before.
    const bool smask = g.smask > 0.0 && m_stem.load(std::memory_order_acquire) != nullptr;
    if (smask) {
        const Spec& st = stemSpec(k);
        for (int b = 0; b < kBins; ++b) {
            const std::complex<float> zb = s.z[b], zm = std::conj(s.z[(kN - b) % kN]);
            const std::complex<float> sb = st.z[b], sm = std::conj(st.z[(kN - b) % kN]);
            const double pm = double(std::norm(0.5f * (zb + zm))) + double(std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm)));
            const double ps = double(std::norm(0.5f * (sb + sm))) + double(std::norm(std::complex<float>(0.f, -0.5f) * (sb - sm)));
            m_share[size_t(b)] = float(pm > 1e-24 ? std::min(1.0, ps / pm) : 0.0);
        }
        if (g.pan > 0.0) {
            const Spec* fm[3] = {&spectrum(src, m_spec.get(), k - 1), &s, &spectrum(src, m_spec.get(), k + 1)};
            PanOf3(fm, m_tmpL.data(), m_tmpR.data(), m_panMix.data());
            const Spec* fs[3] = {&stemSpec(k - 1), &stemSpec(k), &stemSpec(k + 1)};
            PanOf3(fs, m_tmpL.data(), m_tmpR.data(), m_panStem.data());
        }
        for (int b = 0; b < kBins; ++b) {
            double kw = KeepWeight(b * sr / kN, lowHz, highHz, edge, g.fuller);
            if (g.harm) kw = std::max<double>(kw, m_harmG[size_t(b)]);
            if (g.pan > 0.0) {
                const double pw0 = PanWeight(m_panMix[size_t(b)], g.panLo, g.panHi), pw1 = PanWeight(m_panStem[size_t(b)], g.panLo, g.panHi);
                // round 11 iteration 2: a box that narrows the guitar keeps a bin only as far as BOTH the stem's and the mix's
                // position are inside the window (min of the two weights, glided in with `narrow`): what the side rule's
                // canceling did for a window leaving out one side (Diva's (p6) box), done by weighting bins, canceling nothing
                const double pwS = pw0 + g.smask * (pw1 - pw0), pwB = std::min(pw0, pw1);
                const double pw = pwS + g.narrow * (pwB - pwS);
                kw *= 1.0 + g.pan * (pw - 1.0);
            }
            // iteration 2: a narrowed box takes the share more strictly (share ^ kStemNarrowPow, glided)
            double sh = double(m_share[size_t(b)]);
            if (g.narrow > 0.0 && sh > 0.0) sh = std::pow(sh, 1.0 + g.narrow * (kStemNarrowPow - 1.0));
            m_keep[size_t(b)] = float(kw * (1.0 + g.smask * (sh - 1.0)));
        }
    } else if (g.pan > 0.0) {
        // Stereo position per bin from 3 frames x 3 bins of channel power (steadier than one bin).
        const Spec& sp = spectrum(src, m_spec.get(), k - 1);
        const Spec& sn = spectrum(src, m_spec.get(), k + 1);
        const Spec* fr[3] = {&sp, &s, &sn};
        float* pl = reinterpret_cast<float*>(m_work.data());          // kBins floats
        float* pr = pl + kBins;                                       // kBins floats (m_work holds kN complex = 2 kN floats)
        for (int b = 0; b < kBins; ++b) {
            float l2 = 0.f, r2 = 0.f;
            for (const Spec* f : fr) {
                const std::complex<float> zb = f->z[b], zm = std::conj(f->z[(kN - b) % kN]);
                const std::complex<float> xl = 0.5f * (zb + zm);
                const std::complex<float> xr = std::complex<float>(0.f, -0.5f) * (zb - zm);
                l2 += std::norm(xl);
                r2 += std::norm(xr);
            }
            pl[b] = l2;
            pr[b] = r2;
        }
        for (int b = 0; b < kBins; ++b) {
            const int b0 = std::max(0, b - 1), b1 = std::min(kBins - 1, b + 1);
            float l2 = 0.f, r2 = 0.f;
            for (int i = b0; i <= b1; ++i) { l2 += pl[i]; r2 += pr[i]; }
            const double al = std::sqrt(double(l2)), ar = std::sqrt(double(r2));
            const double pan = (al + ar) > 1e-20 ? (ar - al) / (ar + al) : 0.0;
            const double pw = PanWeight(pan, g.panLo, g.panHi);
            const double kw = std::max<double>(KeepWeight(b * sr / kN, lowHz, highHz, edge, g.fuller), g.harm ? m_harmG[size_t(b)] : 0.f);
            m_keep[size_t(b)] = float(kw * (1.0 + g.pan * (pw - 1.0)));
        }
    } else {
        for (int b = 0; b < kBins; ++b) m_keep[size_t(b)] = float(KeepWeight(b * sr / kN, lowHz, highHz, edge, g.fuller));
        if (g.harm)
            for (int b = 0; b < kBins; ++b) m_keep[size_t(b)] = std::max(m_keep[size_t(b)], m_harmG[size_t(b)]);
    }
    if (g.inv > 0.0) {
        // "Hear what's removed": blend toward the complement (the region down by the rest level, the rest at 0 dB)
        for (int b = 0; b < kBins; ++b) {
            const double keep = m_keep[size_t(b)];
            const double gain = g.gain + (1.0 - g.gain) * keep, removed = 1.0 - (1.0 - g.gain) * keep;
            m_gain[size_t(b)] = float(1.0 + g.mix * ((gain + g.inv * (removed - gain)) - 1.0));
        }
    } else {
        for (int b = 0; b < kBins; ++b) {
            const double gain = g.gain + (1.0 - g.gain) * m_keep[size_t(b)];
            m_gain[size_t(b)] = float(1.0 + g.mix * (gain - 1.0));
        }
    }

    // Apply. Both channels share the gain, so one complex FFT carries L (real) + R (imag).
    std::complex<float>* y = m_work.data();
    const std::complex<float>* z = s.z;
    if (m_applyTo) z = spectrum(*m_applyTo, m_applySpec.get(), k).z;
    for (int j = 0; j < kN; ++j) {
        const int b = j <= kN / 2 ? j : kN - j;
        y[j] = m_gain[size_t(b)] * z[j];
    }
    if (g.stem > 0.0 && !m_applyTo) {
        stemSpectrum(k, m_stemZ.data());
        const float st = float(g.stem), mx = float(g.mix), gg = float(g.gain);
        for (int j = 0; j < kN; ++j) {
            const int b = j <= kN / 2 ? j : kN - j;
            const std::complex<float> withStem = s.z[j] + mx * ((gg * s.z[j] + (1.f - gg) * m_keep[size_t(b)] * m_stemZ[size_t(j)]) - s.z[j]);
            y[j] = (1.f - st) * y[j] + st * withStem;
        }
    }
    m_fft.inverse(y);
    const float scale = 0.5f / float(kN);
    for (int j = 0; j < kN; ++j) {
        const float w = m_win[size_t(j)] * scale;
        o.y[2 * j] = w * y[j].real();
        o.y[2 * j + 1] = w * y[j].imag();
    }
    o.k = k;
    return o;
}

// ---------------------------------------------------------------------------
std::vector<float> ApplyMaskOffline(const Params& p, const AudioDataPtr& mix, const AudioDataPtr& other,
                                    std::shared_ptr<const HarmShareGrid> harmShare, AudioDataPtr stem, int64_t stemOffset)
{
    std::vector<float> out;
    if (!mix || !other) return out;
    auto f = std::make_unique<IsolateFilter>();
    Params q = p;
    q.on = true;
    q.useStem = false;
    f->setParams(q);
    f->setHarmShare(std::move(harmShare));
    if (q.stemMask && stem) f->setGuitarStem(std::move(stem), stemOffset);
    f->snap();
    BufferSource mixSrc(mix), otherSrc(other);
    f->setApplyTo(&otherSrc);
    const int64_t len = mix->frames();
    out.assign(size_t(len) * kChannels, 0.f);
    for (int64_t pos = 0; pos < len;) {
        const size_t n = size_t(std::min<int64_t>(4096, len - pos));
        const size_t got = f->read(mixSrc, pos, out.data() + pos * kChannels, n);
        if (!got) break;
        pos += int64_t(got);
    }
    return out;
}

// Round 11 iteration 2 ("iso-trim"): the share of the guitar stem a region keeps, measured by running this filter.
namespace {
// The stem on the mix's timeline (stem frame = pos - offset), silence outside it.
class OffsetSource final : public IAudioSource {
public:
    OffsetSource(AudioDataPtr d, int64_t off) : m_d(std::move(d)), m_off(off) {}
    int sampleRate() const noexcept override { return m_d ? m_d->sampleRate : kEngineSampleRate; }
    int64_t length() const noexcept override { return m_d ? m_d->frames() + m_off : 0; }
    size_t read(int64_t pos, float* dst, size_t frames) noexcept override
    {
        const int64_t n = m_d ? m_d->frames() : 0;
        for (size_t i = 0; i < frames; ++i) {
            const int64_t f = pos + int64_t(i) - m_off;
            const bool in = f >= 0 && f < n;
            for (int c = 0; c < kChannels; ++c)
                dst[i * kChannels + size_t(c)] = in ? m_d->samples[size_t(f) * size_t(m_d->channels) + size_t(std::min(c, m_d->channels - 1))] : 0.f;
        }
        return frames;
    }
private:
    AudioDataPtr m_d;
    int64_t m_off;
};
} // namespace

bool MeasureStemKept(const Params& p, const AudioDataPtr& mix, const AudioDataPtr& stem, int64_t stemOffset, int64_t a, int64_t b,
                     double& keptDb, std::shared_ptr<const HarmShareGrid> harmShare, const std::atomic<bool>* cancel)
{
    if (!mix || !stem) return false;
    a = std::max<int64_t>(0, a);
    b = std::min<int64_t>(mix->frames(), b);
    if (b - a < IsolateFilter::kN) return false;
    auto f = std::make_unique<IsolateFilter>();
    Params q = p;
    q.on = true;
    q.useStem = false;
    q.removed = false;
    q.stemMask = true;
    f->setParams(q);
    f->setHarmShare(std::move(harmShare));
    f->setGuitarStem(stem, stemOffset);
    f->snap();
    BufferSource mixSrc(mix);
    OffsetSource stemSrc(stem, stemOffset);
    f->setApplyTo(&stemSrc);
    std::vector<float> out(size_t(4096) * kChannels), in(out.size());
    double eo = 0, es = 0;
    for (int64_t pos = a; pos < b;) {
        if (cancel && cancel->load(std::memory_order_relaxed)) return false;
        const size_t n = size_t(std::min<int64_t>(4096, b - pos));
        const size_t got = f->read(mixSrc, pos, out.data(), n);
        if (!got) break;
        stemSrc.read(pos, in.data(), got);
        for (size_t i = 0; i < got * kChannels; ++i) {
            eo += double(out[i]) * double(out[i]);
            es += double(in[i]) * double(in[i]);
        }
        pos += int64_t(got);
    }
    if (!(es > 0)) return false;
    keptDb = 10.0 * std::log10(std::max(eo, 1e-30) / es);
    return true;
}

bool StemKeepMeter::Same(const Job& x, const Job& y)
{
    const Params &a = x.p, &b = y.p;
    const bool pa = a.panOn && (a.panLo > -1.0 || a.panHi < 1.0), pb = b.panOn && (b.panLo > -1.0 || b.panHi < 1.0);
    return x.mix == y.mix && x.stem == y.stem && x.offset == y.offset && x.a == y.a && x.b == y.b && x.harm == y.harm &&
           a.lowHz == b.lowHz && a.highHz == b.highHz && pa == pb && (!pa || (a.panLo == b.panLo && a.panHi == b.panHi)) &&
           a.amountDb == b.amountDb && a.mute == b.mute && a.edgeOct == b.edgeOct && a.fuller == b.fuller &&
           a.harmonics == b.harmonics && (!a.harmonics || (a.harmNotes == b.harmNotes && a.harmDb == b.harmDb));
}

StemKeepMeter::~StemKeepMeter()
{
    {
        std::lock_guard<std::mutex> l(m_mutex);
        m_quit = true;
        m_cancel = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

bool StemKeepMeter::get(const Job& j, double& keptDb)
{
    std::lock_guard<std::mutex> l(m_mutex);
    if (m_haveDone && Same(m_done, j)) {
        keptDb = m_doneDb;
        return m_doneOk;
    }
    if (m_running && Same(m_run, j) && !m_cancel.load()) { m_haveWant = false; return false; }   // being measured now
    if (!m_haveWant || !Same(m_want, j)) {
        m_want = j;
        m_haveWant = true;
        m_cancel = true;   // the job running (if any) is not wanted any more
        if (!m_thread.joinable()) m_thread = std::thread([this] { run(); });
        m_cv.notify_all();
    }
    return false;
}

bool StemKeepMeter::measureNow(const Job& j, double& keptDb)
{
    const bool ok = MeasureStemKept(j.p, j.mix, j.stem, j.offset, j.a, j.b, keptDb, j.harm);
    std::lock_guard<std::mutex> l(m_mutex);
    m_done = j;
    m_haveDone = true;
    m_doneOk = ok;
    m_doneDb = ok ? keptDb : 0.0;
    ++m_serial;
    return ok;
}

void StemKeepMeter::run()
{
    std::unique_lock<std::mutex> l(m_mutex);
    for (;;) {
        m_cv.wait(l, [this] { return m_quit || (m_haveWant && !(m_haveDone && Same(m_done, m_want))); });
        if (m_quit) return;
        const Job j = m_want;
        m_haveWant = false;
        m_cancel = false;
        m_run = j;
        m_running = true;
        l.unlock();
        double db = 0;
        const bool ok = MeasureStemKept(j.p, j.mix, j.stem, j.offset, j.a, j.b, db, j.harm, &m_cancel);
        const bool canceled = m_cancel.load();
        l.lock();
        m_running = false;
        if (!canceled) {
            m_done = j;
            m_haveDone = true;
            m_doneOk = ok;
            m_doneDb = db;
            ++m_serial;
        }
    }
}

} // namespace rm::isolate
