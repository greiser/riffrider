#include "isolate/IsolateFilter.h"
#include "isolate/FocusStage.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <string>
#include <cstring>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kGlide = 0.5;         // per hop (11.6 ms): ~17 ms time constant (round 13: was 0.25, ~40 ms; tuning answers sooner)
                                       // (the Output role does not glide: the stage crossfades each change, FocusStage)
constexpr int kZeroFramesToBypass = 6; // > frames overlapping one sample (4)
constexpr float kPartCeiling = 1.5f;   // a part plays at most this times the mix in a bin (src/isolate/eval/results/r13)

int64_t FloorDiv(int64_t a, int64_t b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
int Mod(int64_t a, int m) { const int r = int(a % m); return r < 0 ? r + m : r; }
} // namespace

const char* PartLabel(int part)
{
    static const char* labels[] = {"Mix", "Guitar", "Bass", "Drums", "Vocals", "Piano", "Other"};
    return part >= 0 && part <= int(kParts.size()) ? labels[part] : "Mix";
}

int PartIndex(const std::string& name)
{
    std::string k;
    for (char c : name) k += char(std::tolower(static_cast<unsigned char>(c)));
    if (k.empty() || k == "mix" || k == "off") return 0;
    for (size_t i = 0; i < kParts.size(); ++i)
        if (k == kParts[i]) return int(i) + 1;
    return -1;
}

int PartCount(int parts)
{
    int n = 0;
    for (size_t i = 0; i < kParts.size(); ++i) n += (parts >> i) & 1;
    return n;
}

int SinglePart(int parts)
{
    if (PartCount(parts) != 1) return 0;
    for (size_t i = 0; i < kParts.size(); ++i)
        if (parts & (1 << i)) return int(i) + 1;
    return 0;
}

std::string PartsLabel(int parts)
{
    std::string s;
    for (int i = 1; i <= int(kParts.size()); ++i)
        if (parts & PartBit(i)) s += (s.empty() ? "" : " + ") + std::string(PartLabel(i));
    return s.empty() ? "Mix" : s;
}

std::string PartsName(int parts)
{
    std::string s;
    for (int i = 1; i <= int(kParts.size()); ++i)
        if (parts & PartBit(i)) s += (s.empty() ? "" : "+") + std::string(kParts[size_t(i - 1)]);
    return s.empty() ? "mix" : s;
}

int ParseParts(const std::string& names)
{
    int mask = 0;
    bool any = false;
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) return true;
        const int i = PartIndex(cur);
        cur.clear();
        if (i < 0) return false;
        mask |= PartBit(i);
        any = true;
        return true;
    };
    for (char c : names) {
        if (c == '+' || c == '/' || c == '&' || c == ' ' || c == '|') { if (!flush()) return -1; }
        else cur += c;
    }
    if (!flush()) return -1;
    return any || names.empty() ? mask : 0;
}

double BandWeight(double hz, double lowHz, double highHz, double edgeOct, double outside) noexcept
{
    if (hz <= 0.0) return 0.0;
    const double e = std::max(1e-3, edgeOct);
    const double l = std::log2(hz);
    // Round 14 iteration 2: with outside = 1 the band the player sets passes in full and each soft edge lies outside it
    // (centered on the edge, outside = 0, it took up to half an edge from a narrow band), as the stereo window's edge
    // does since round 13. The filter uses it for a box with a stereo range; a band alone keeps its centered edges, so
    // its renders stay bit-identical to earlier rounds.
    const double o = (0.5 + 0.5 * std::clamp(outside, 0.0, 1.0)) * e;
    const double a = std::clamp((l - (std::log2(lowHz) - o)) / e, 0.0, 1.0);
    const double b = std::clamp(((std::log2(highHz) + o) - l) / e, 0.0, 1.0);
    const double w = std::min(a, b);
    return 0.5 - 0.5 * std::cos(kPi * w);
}

double KeepWeight(double hz, double lowHz, double highHz, double edgeOct, double fuller, double outside) noexcept
{
    const double b = BandWeight(hz, lowHz, highHz, edgeOct, outside);
    if (fuller <= 0.0) return b;
    const double r = std::exp2(kFullerOct);
    const double skirt = std::pow(10.0, kFullerDb / 20.0) * BandWeight(hz, lowHz / r, highHz * r, kFullerEdgeOct);
    return std::max(b, fuller * skirt);
}

double OctaveWeight(double hz, double lowHz, double highHz, double edgeOct, double outside) noexcept
{
    double w = 0.0;
    for (int k = 1; k <= kOctavesUp; ++k) {
        const double m = double(1 << k);
        w = std::max(w, BandWeight(hz, lowHz * m, highHz * m, edgeOct, outside));
    }
    return w;
}

double PanWeight(double pan, double lo, double hi) noexcept
{
    const double a = lo <= -1.0 ? 1.0 : std::clamp((pan - (lo - kPanEdge)) / kPanEdge, 0.0, 1.0);
    const double b = hi >= 1.0 ? 1.0 : std::clamp(((hi + kPanEdge) - pan) / kPanEdge, 0.0, 1.0);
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
IsolateFilter::IsolateFilter(FilterRole role)
    : m_role(role), m_fft(kN), m_win(size_t(kN)), m_spec(std::make_unique<Spec[]>(kSpecRing)),
      m_applySpec(std::make_unique<Spec[]>(kSpecRing)), m_stemSpec(std::make_unique<Spec[]>(kSpecRing)),
      m_out(std::make_unique<OutFrame[]>(kOutRing)), m_buf(size_t(kN) * kChannels), m_work(size_t(kN)), m_gain(size_t(kBins)),
      m_keep(size_t(kBins)), m_panPart(size_t(kBins), 0.f), m_tmpL(size_t(kBins), 0.f), m_tmpR(size_t(kBins), 0.f)
{
    for (int j = 0; j < kN; ++j) m_win[size_t(j)] = float(std::sqrt(0.5 - 0.5 * std::cos(2.0 * kPi * j / kN)));
    // First touch of every buffer here, not on the audio thread.
    for (int i = 0; i < kSpecRing; ++i) {
        std::fill(std::begin(m_spec[i].z), std::end(m_spec[i].z), 0.f);
        std::fill(std::begin(m_applySpec[i].z), std::end(m_applySpec[i].z), 0.f);
        std::fill(std::begin(m_stemSpec[i].z), std::end(m_stemSpec[i].z), 0.f);
    }
    for (int i = 0; i < kOutRing; ++i) std::fill(std::begin(m_out[i].y), std::end(m_out[i].y), 0.f);
    m_sweep.reserve(64);
    if (m_role == FilterRole::Source) m_stage = std::make_shared<FocusStage>();
}

IsolateFilter::~IsolateFilter() = default;

namespace {
// What the output stage applies: everything but the part (the source-domain filter plays the part).
Params StageParams(const Params& p)
{
    Params q = p;
    q.useStem = false;
    q.parts = 0;
    return q;
}
} // namespace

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
    m_part = p.parts;
    m_edgeOct = std::clamp(p.edgeOct, 0.02, 2.0);
    m_fuller = p.fuller;
    m_harm = p.harmonics;
    m_harmDb = std::clamp(p.harmDb, kMinAmountDb, 0.0);
    m_removed = p.removed;
    m_on = p.on;
    m_setNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                  std::memory_order_relaxed);
    m_setSeq.fetch_add(1, std::memory_order_release);
    if (m_stage) m_stage->filter().setParams(StageParams(p));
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
    p.parts = m_part;
    p.edgeOct = m_edgeOct;
    p.fuller = m_fuller;
    p.harmonics = m_harm;
    p.harmDb = m_harmDb;
    p.removed = m_removed;
    return p;
}

double PartLevel(const AudioData& stem, int64_t offset, const AudioData& mix)
{
    const int64_t a = std::max<int64_t>(0, offset), b = std::min<int64_t>(mix.frames(), stem.frames() + offset);
    double es = 0.0, em = 0.0;
    for (int64_t i = a; i < b; ++i) {
        const float* s = stem.samples.data() + (i - offset) * kChannels;
        const float* m = mix.samples.data() + i * kChannels;
        es += double(s[0]) * s[0] + double(s[1]) * s[1];
        em += double(m[0]) * m[0] + double(m[1]) * m[1];
    }
    if (!(em > 0.0)) return 1.0;
    return std::clamp(std::sqrt(es / em), 1e-6, 1.0);
}

double PartGram::level(int parts) const noexcept
{
    double e = 0.0;
    for (size_t i = 0; i < kParts.size(); ++i)
        for (size_t j = 0; j < kParts.size(); ++j)
            if ((parts & (1 << i)) && (parts & (1 << j))) e += g[i][j];
    if (!(mix > 0.0) || !(e > 0.0)) return !(mix > 0.0) ? 1.0 : 1e-6;
    return std::clamp(std::sqrt(e / mix), 1e-6, 1.0);
}

PartGram MeasurePartGram(const std::array<AudioDataPtr, kParts.size()>& stems, int64_t offset, const AudioData& mix)
{
    // one pass: every pair's inner product over the frames the mix has (a stem frame = mix frame - offset; a stem that
    // ends early is silence after its end), and the mix's energy over the frames any stem covers, as PartLevel counts them
    PartGram r;
    constexpr size_t n = kParts.size();
    int64_t a = INT64_MAX, b = 0;
    for (const auto& s : stems)
        if (s) { a = std::min(a, std::max<int64_t>(0, offset)); b = std::max(b, std::min<int64_t>(mix.frames(), s->frames() + offset)); }
    if (a >= b) return r;
    for (int64_t i = a; i < b; ++i) {
        float l[n], rr[n];
        for (size_t s = 0; s < n; ++s) {
            l[s] = rr[s] = 0.f;
            if (stems[s] && i - offset < stems[s]->frames()) {
                const float* x = stems[s]->samples.data() + (i - offset) * kChannels;
                l[s] = x[0];
                rr[s] = x[1];
            }
        }
        for (size_t s = 0; s < n; ++s)
            for (size_t t = s; t < n; ++t) r.g[s][t] += double(l[s]) * l[t] + double(rr[s]) * rr[t];
        const float* m = mix.samples.data() + i * kChannels;
        r.mix += double(m[0]) * m[0] + double(m[1]) * m[1];
    }
    for (size_t s = 0; s < n; ++s)
        for (size_t t = 0; t < s; ++t) r.g[s][t] = r.g[t][s];
    return r;
}

double PartPresence(const AudioData& stem, int64_t offset, const AudioData& mix)
{
    const int64_t sec = std::max(1, mix.sampleRate);
    const int64_t a = std::max<int64_t>(0, offset), b = std::min<int64_t>(mix.frames(), stem.frames() + offset);
    int counted = 0, present = 0;
    for (int64_t w = a; w + sec / 2 <= b; w += sec) {
        const int64_t e = std::min(b, w + sec);
        double es = 0.0, em = 0.0;
        for (int64_t i = w; i < e; ++i) {
            const float* s = stem.samples.data() + (i - offset) * kChannels;
            const float* m = mix.samples.data() + i * kChannels;
            es += double(s[0]) * s[0] + double(s[1]) * s[1];
            em += double(m[0]) * m[0] + double(m[1]) * m[1];
        }
        if (em < 1e-10 * double(e - w)) continue;   // a silent second of the song
        ++counted;
        if (es >= 1e-6 * em) ++present;               // within 60 dB of the mix
    }
    if (counted && present < 2) return 0.0;          // one second or less of it: nothing to listen to
    return counted ? double(present) / counted : 1.0;
}

namespace {
bool SameStems(const std::array<AudioDataPtr, kParts.size() + 1>& a, const std::array<AudioDataPtr, kParts.size() + 1>& b)
{
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) return false;
    return true;
}
} // namespace

void IsolateFilter::setPartLevel(double level) { m_partLevel = std::clamp(level, 1e-6, 1.0); }

void IsolateFilter::setPartStems(const PartStems& stems, int64_t offset, double level)
{
    setPartLevel(level);
    std::array<AudioDataPtr, kSlots> want{};
    for (size_t i = 0; i < stems.size(); ++i) want[i] = stems[i];
    if (SameStems(want, m_stemHold[0]) && offset == m_stemOffset.load()) return;
    // The stems before stay alive until the next change (seconds later), so a block the render thread is computing
    // right now never reads a freed buffer.
    m_stemHold[1] = std::move(m_stemHold[0]);
    m_stemHold[0] = std::move(want);
    m_stemOffset = offset;
    for (size_t i = 0; i < kSlots; ++i) m_stem[i].store(m_stemHold[0][i].get(), std::memory_order_release);
    m_stemGen.fetch_add(1, std::memory_order_release);
}

void IsolateFilter::setPartStem(AudioDataPtr stem, int64_t offset, double level)
{
    setPartLevel(level);
    if (stem == m_stemHold[0][kParts.size()] && offset == m_stemOffset.load()) return;
    std::array<AudioDataPtr, kSlots> want{};
    want[kParts.size()] = std::move(stem);
    m_stemHold[1] = std::move(m_stemHold[0]);
    m_stemHold[0] = std::move(want);
    m_stemOffset = offset;
    for (size_t i = 0; i < kSlots; ++i) m_stem[i].store(m_stemHold[0][i].get(), std::memory_order_release);
    m_stemGen.fetch_add(1, std::memory_order_release);
}

bool IsolateFilter::partReady(int mask) const noexcept
{
    if (m_stem[kParts.size()].load(std::memory_order_acquire)) return true;
    for (size_t i = 0; i < kParts.size(); ++i)
        if ((mask & (1 << i)) && m_stem[i].load(std::memory_order_acquire)) return true;
    return false;
}

bool IsolateFilter::hasPartStem() const { return partReady(m_part.load()); }

void IsolateFilter::snap()
{
    m_snap = true;
    if (m_stage) m_stage->filter().snap();
}

bool IsolateFilter::effectiveOn() const noexcept
{
    const bool on = m_on.load(std::memory_order_relaxed);
    if (!m_stageMode) return on;
    return on && m_useStem.load(std::memory_order_relaxed) && partReady(m_part.load(std::memory_order_relaxed)) &&
           !m_removed.load(std::memory_order_relaxed);
}

void IsolateFilter::setOutputStageActive(bool on) noexcept
{
    if (on == m_stageMode) return;
    m_stageMode = on;
    invalidate();
    m_lastK = INT64_MIN;   // the glides snap to the new mode's targets
}

void IsolateFilter::forgetFrom(int64_t frame) noexcept
{
    for (int i = 0; i < kOutRing; ++i)
        if (m_out[i].k != INT64_MIN && m_out[i].k * kHop + kN / 2 > frame) m_out[i].k = INT64_MIN;
}

void IsolateFilter::forgetBeyond(int64_t frame) noexcept
{
    for (int i = 0; i < kSpecRing; ++i) {
        if (m_spec[i].k != INT64_MIN && m_spec[i].k * kHop + kN / 2 > frame) m_spec[i].k = INT64_MIN;
        if (m_stemSpec[i].k != INT64_MIN && m_stemSpec[i].k * kHop + kN / 2 > frame) m_stemSpec[i].k = INT64_MIN;
    }
    // a frame's stereo estimate also reads the next frame's spectrum
    for (int i = 0; i < kOutRing; ++i)
        if (m_out[i].k != INT64_MIN && (m_out[i].k + 1) * kHop + kN / 2 > frame) m_out[i].k = INT64_MIN;
}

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
    const bool on = effectiveOn();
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
        m_rampStartK = (m_snap.load() || m_role == FilterRole::Output) ? INT64_MIN : FloorDiv(pos + kN / 2, kHop) + 1;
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

void IsolateFilter::stemSpectrum(int64_t k, int mask, std::complex<float>* z) noexcept
{
    // the given stem, else the sum of the chosen parts (round 15 iteration 2: summed here, as they are read)
    const int64_t start = k * kHop - kN / 2 - m_stemOffset.load(std::memory_order_relaxed);
    std::fill(z, z + kN, std::complex<float>(0.f, 0.f));
    const AudioData* one = m_stem[kParts.size()].load(std::memory_order_acquire);
    for (size_t i = 0; i < kSlots; ++i) {
        const AudioData* st = m_stem[i].load(std::memory_order_acquire);
        if (!st) continue;
        if (one ? i != kParts.size() : !(mask & (1 << i))) continue;
        const int64_t len = st->frames();
        const int64_t a = std::clamp<int64_t>(-start, 0, kN), b = std::clamp<int64_t>(len - start, 0, kN);
        const float* x = st->samples.data();
        for (int64_t j = a; j < b; ++j) {
            const size_t p = size_t(start + j);
            z[j] += std::complex<float>(x[2 * p], x[2 * p + 1]);
        }
    }
    for (int j = 0; j < kN; ++j) z[j] *= m_win[size_t(j)];
    m_fft.forward(z);
}

const IsolateFilter::Spec& IsolateFilter::stemSpec(int64_t k) noexcept
{
    // the ring holds one set of stems at one offset: other stems, another set (or offset) start it over
    const uint32_t gen = m_stemGen.load(std::memory_order_acquire);
    const int mask = m_part.load(std::memory_order_relaxed);
    const int64_t off = m_stemOffset.load(std::memory_order_relaxed);
    if (gen != m_stemRingGen || mask != m_stemRingMask || off != m_stemRingOff) {
        for (int i = 0; i < kSpecRing; ++i) m_stemSpec[i].k = INT64_MIN;
        m_stemRingGen = gen;
        m_stemRingMask = mask;
        m_stemRingOff = off;
    }
    Spec& s = m_stemSpec[Mod(k, kSpecRing)];
    if (s.k == k) return s;
    stemSpectrum(k, mask, s.z);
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
    t.stem = (m_useStem.load() && partReady(m_part.load())) ? 1.0 : 0.0;   // round 13: a part, also measured through setApplyTo
    t.mix = effectiveOn() ? 1.0 : 0.0;
    t.fuller = m_fuller.load() ? 1.0 : 0.0;
    t.harm = m_harm.load() ? 1.0 : 0.0;
    if (m_stageMode) t.pan = t.inv = t.fuller = t.harm = 0.0;   // the output stage has the box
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
        // The Output role (FocusStage) takes the box at once (the stage crossfades each change in the callback that hears
        // it); the rest level, Hear removed, a part and on / off still glide, one step per NEW frame (a recomputed frame
        // does not step), so toggling them stays as soft as before.
        const bool output = m_role == FilterRole::Output;
        const bool step = !output || k > m_maxK;
        m_recompute = output && !step;
        if (output && k > m_maxK) m_maxK = k;
        auto go = [](double& v, double target, double glide) {
            v += (target - v) * glide;
            if (std::abs(target - v) < 1e-4) v = target;
        };
        const double box = output ? 1.0 : kGlide;
        go(m_g.lo2, t.lo2, box);
        go(m_g.hi2, t.hi2, box);
        go(m_g.panLo, t.panLo, box);
        go(m_g.panHi, t.panHi, box);
        go(m_g.pan, t.pan, box);
        go(m_g.fuller, t.fuller, box);
        go(m_g.harm, t.harm, box);
        if (step) {
            go(m_g.gain, t.gain, kGlide);
            go(m_g.stem, t.stem, kGlide);
            go(m_g.inv, t.inv, kGlide);
            if (!hold) go(m_g.mix, t.mix, kGlide);
        }
    }
    if (hold) m_g.mix = 0.0;
    m_lastK = k;
    if (!effectiveOn() && m_g.mix == 0.0) ++m_zeroFrames;
    else m_zeroFrames = 0;
}

const IsolateFilter::OutFrame& IsolateFilter::outFrame(IAudioSource& src, int64_t k) noexcept
{
    OutFrame& o = m_out[Mod(k, kOutRing)];
    if (o.k == k) return o;
    m_recompute = false;
    advanceGlide(k);
    Glide g = m_g;
    if (m_role == FilterRole::Output) {
        // a recomputed frame (the box changed) keeps the rest level / Hear removed / on-off glide it had: only the box is new
        Saved& sv = m_saved[size_t(Mod(k, kOutRing))];
        if (m_recompute && sv.k == k) { g.gain = sv.gain; g.stem = sv.stem; g.inv = sv.inv; g.mix = sv.mix; }
        else sv = {k, g.gain, g.stem, g.inv, g.mix};
    }
    const double sr = double(src.sampleRate() > 0 ? src.sampleRate() : kEngineSampleRate);
    const double lowHz = std::exp2(g.lo2), highHz = std::exp2(g.hi2), edge = m_edgeOct.load();
    const double harmLvl = g.harm * std::pow(10.0, m_harmDb.load() / 20.0);
    const bool part = g.stem > 0.0 && partReady(m_part.load(std::memory_order_relaxed));

    // Per-bin keep weight: band x (optional) stereo window.
    const Spec& s = spectrum(src, m_spec.get(), k);
    if (g.pan > 0.0) {
        // Round 14: a box that narrows the stereo width puts its band edges outside the band. How far: as much as the
        // stereo range is narrowed, up to one stereo edge (continuous, so narrowing a box from the whole width glides);
        // a box of the whole stereo width stays exactly the band alone.
        const double narrowed = std::max(g.panLo + 1.0, 1.0 - g.panHi);
        const double outside = g.pan * std::clamp(narrowed / kPanEdge, 0.0, 1.0);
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
        if (part) {   // round 13: a part's box weighs each bin by the PART's own stereo position
            const Spec* fs[3] = {&stemSpec(k - 1), &stemSpec(k), &stemSpec(k + 1)};
            PanOf3(fs, m_tmpL.data(), m_tmpR.data(), m_panPart.data());
        }
        for (int b = 0; b < kBins; ++b) {
            const int b0 = std::max(0, b - 1), b1 = std::min(kBins - 1, b + 1);
            float l2 = 0.f, r2 = 0.f;
            for (int i = b0; i <= b1; ++i) { l2 += pl[i]; r2 += pr[i]; }
            const double al = std::sqrt(double(l2)), ar = std::sqrt(double(r2));
            const double pan = (al + ar) > 1e-20 ? (ar - al) / (ar + al) : 0.0;
            double pw = PanWeight(pan, g.panLo, g.panHi);
            if (part) pw += g.stem * (PanWeight(m_panPart[size_t(b)], g.panLo, g.panHi) - pw);
            double kw = KeepWeight(b * sr / kN, lowHz, highHz, edge, g.fuller, outside);   // round 14: edges outside the box
            if (harmLvl > 0.0) kw = std::max(kw, harmLvl * OctaveWeight(b * sr / kN, lowHz, highHz, edge, outside));
            m_keep[size_t(b)] = float(kw * (1.0 + g.pan * (pw - 1.0)));
        }
    } else if (m_stageMode) {
        std::fill(m_keep.begin(), m_keep.end(), 1.f);   // the box is the output stage's: here the whole sound
    } else {
        for (int b = 0; b < kBins; ++b) m_keep[size_t(b)] = float(KeepWeight(b * sr / kN, lowHz, highHz, edge, g.fuller));
        if (harmLvl > 0.0)
            for (int b = 0; b < kBins; ++b)
                m_keep[size_t(b)] = std::max(m_keep[size_t(b)], float(harmLvl * OctaveWeight(b * sr / kN, lowHz, highHz, edge)));
    }
    if (g.inv > 0.0) {
        // "Hear what's removed": blend toward the complement (the box down by the rest level, the rest at 0 dB)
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
    if (part) {
        // Round 13: the part plays inside the box. Per channel and bin, the part is its separated stem S, at most 1.5 x the
        // mix: P = S x min(1, 1.5 / a), a = |S| / |M| (round 13 iteration 2: what plays is the app's stem, correlation > 0.99
        // on every part of the eval excerpts; iteration 1's x min(a, 1 / a) "cleaning" changed it too much). Then
        // normal = g' x mix + (1 - g') x keep x P, Hear removed = mix - (1 - g') x keep x P, g' = the rest level under the
        // part's own loudness (PartLevel), blended in with the part's glide (a switch between the mix and a part glides).
        // As a ratio of the mix, P = M x (S / M) x min(a, 1 / a); the measurement (setApplyTo) applies that same ratio to the
        // other source, so the outputs of sources that sum to the mix sum to the output exactly.
        const Spec& st = stemSpec(k);
        const float stw = float(g.stem), mx = float(g.mix), gg = float(g.gain * m_partLevel.load(std::memory_order_relaxed)), inv = float(g.inv);
        auto unpack = [](const std::complex<float>* a, int b, std::complex<float>& l, std::complex<float>& r) {
            const std::complex<float> zb = a[b], zm = std::conj(a[(kN - b) % kN]);
            l = 0.5f * (zb + zm);
            r = std::complex<float>(0.f, -0.5f) * (zb - zm);
        };
        auto ratioOf = [](std::complex<float> sc, std::complex<float> mc) {
            const float m2 = std::norm(mc), s2 = std::norm(sc);
            if (!(m2 > 1e-24f) || !(s2 > 0.f)) return std::complex<float>(0.f, 0.f);
            const float a = std::sqrt(s2 / m2);
            return (sc / mc) * std::min(1.f, kPartCeiling / a);
        };
        for (int b = 0; b <= kN / 2; ++b) {
            std::complex<float> ml, mr, sl, sr2, xl, xr;
            unpack(s.z, b, ml, mr);
            unpack(st.z, b, sl, sr2);
            unpack(z, b, xl, xr);
            const std::complex<float> rl = ratioOf(sl, ml), rr = ratioOf(sr2, mr);
            const float kb = m_keep[size_t(b)];
            auto chan = [&](std::complex<float> x, std::complex<float> ratio) {
                const std::complex<float> P = kb * ratio * x;
                const std::complex<float> normal = gg * x + (1.f - gg) * P, removed = x - (1.f - gg) * P;
                const std::complex<float> target = normal + inv * (removed - normal);
                return x + mx * (target - x);
            };
            const std::complex<float> ol = chan(xl, rl), orr = chan(xr, rr);
            // the no-part output for this bin (channel-wise the same real gain), blended by the part's glide
            const float gb = m_gain[size_t(b)];
            const std::complex<float> fl = (1.f - stw) * gb * xl + stw * ol, fr = (1.f - stw) * gb * xr + stw * orr;
            // pack back: Z[b] = L + iR, Z[N-b] = conj(L) + i conj(R)
            y[b] = fl + std::complex<float>(0.f, 1.f) * fr;
            if (b != 0 && b != kN / 2) y[kN - b] = std::conj(fl) + std::complex<float>(0.f, 1.f) * std::conj(fr);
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
std::vector<float> ApplyMaskOffline(const Params& p, const AudioDataPtr& mix, const AudioDataPtr& other, AudioDataPtr stem, int64_t stemOffset)
{
    std::vector<float> out;
    if (!mix || !other) return out;
    auto f = std::make_unique<IsolateFilter>();
    Params q = p;
    q.on = true;
    q.useStem = p.useStem && stem;
    f->setParams(q);
    if (q.useStem) {
        const double level = PartLevel(*stem, stemOffset, *mix);
        f->setPartStem(std::move(stem), stemOffset, level);
    }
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

} // namespace rm::isolate
