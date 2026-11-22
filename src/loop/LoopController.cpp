#include "loop/LoopController.h"
#include "audio/AudioSource.h"
#include "audio/PlaybackEngine.h"

#include <algorithm>
#include <cmath>

namespace rm {
namespace {
constexpr double kPi = 3.14159265358979323846;

// Equal-power gains for step k of a fade of length n: in^2 + out^2 == 1.
inline float FadeIn(int k, int n) { return float(std::sin(0.5 * kPi * (k + 0.5) / n)); }
inline float FadeOut(int k, int n) { return float(std::cos(0.5 * kPi * (k + 0.5) / n)); }
} // namespace

ABLoopController::ABLoopController(PlaybackEngine* engine)
    : m_engine(engine), m_scratch(size_t(kMaxCrossfade) * kChannels)
{
    setCrossfadeFrames(int(std::lround(kDefaultCrossfadeMs * kEngineSampleRate / 1000.0)));
}

// ---------------------------------------------------------------------------
// UI thread
// ---------------------------------------------------------------------------
void ABLoopController::setRegion(int64_t a, int64_t b)
{
    // Seqlock: odd while writing. Single writer (UI thread).
    const uint32_t s = m_seq.load(std::memory_order_relaxed);
    m_seq.store(s + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    m_a.store(a, std::memory_order_relaxed);
    m_b.store(b, std::memory_order_relaxed);
    m_seq.store(s + 2, std::memory_order_release);
}

std::vector<ABLoopController::Wrap> ABLoopController::wraps() const
{
    const uint32_t n = m_wrapCount.load(std::memory_order_acquire);
    std::vector<Wrap> out;
    const uint32_t first = n > uint32_t(kJumpLog) ? n - kJumpLog : 0;
    for (uint32_t i = first; i < n; ++i) out.push_back({m_wrapFrom[i % kJumpLog].load(), m_wrapTo[i % kJumpLog].load()});
    return out;
}

int64_t ABLoopController::start() const { return m_a.load(); }
int64_t ABLoopController::end() const { return m_b.load(); }

void ABLoopController::setCrossfadeFrames(int frames) { m_xfade = std::clamp(frames, 0, kMaxCrossfade); }

void ABLoopController::setCountIn(int beats, bool everyPass)
{
    m_ciEveryPass = everyPass;
    m_ciBeats = std::max(0, beats);
}

void ABLoopController::setSpeedTrainer(bool on, double startSpeed, double step, int everyPasses, double target)
{
    m_trStart = startSpeed;
    m_trStep = step;
    m_trEvery = std::max(1, everyPasses);
    m_trTarget = target;
    m_trainerPasses = 0;
    m_trSpeed = startSpeed;
    m_trOn = on;
}

// ---------------------------------------------------------------------------
// Audio thread
// ---------------------------------------------------------------------------
void ABLoopController::readRegion(int64_t& a, int64_t& b) const noexcept
{
    for (;;) {
        const uint32_t s1 = m_seq.load(std::memory_order_acquire);
        a = m_a.load(std::memory_order_relaxed);
        b = m_b.load(std::memory_order_relaxed);
        std::atomic_thread_fence(std::memory_order_acquire);
        const uint32_t s2 = m_seq.load(std::memory_order_relaxed);
        if (s1 == s2 && !(s1 & 1)) return;
    }
}

int ABLoopController::effectiveFade(int64_t a, int64_t b) const noexcept
{
    return int(std::min<int64_t>(m_xfade.load(), (b - a) / 2));
}

bool ABLoopController::countInBeforeJump(int64_t from, int64_t to) noexcept
{
    // Only a regular pass end at B (not a forced wrap of a moved loop).
    if (!(m_ciEveryPass.load() && m_ciBeats.load() > 0) || !m_enabled.load()) return false;
    int64_t a, b;
    readRegion(a, b);
    return from == b && to == a;
}

int64_t ABLoopController::countInStopAt() const noexcept
{
    if (!(m_ciEveryPass.load() && m_ciBeats.load() > 0) || !m_enabled.load()) return -1;
    int64_t a, b;
    readRegion(a, b);
    return b > a ? b : -1;
}

LoopDecision ABLoopController::decide(int64_t pos, int64_t maxFrames) noexcept
{
    int64_t a, b;
    readRegion(a, b);
    const bool on = m_enabled.load() && b > a;
    const bool seeked = pos != m_expected;
    m_expected = pos;
    if (!on) return {maxFrames, -1};
    if (seeked) {
        // Playback (re)started or the user seeked: fade in to avoid a start click.
        m_headLen = kStartFade;
        m_headDone = 0;
    }
    if (pos > b) return {0, a};                 // loop moved behind the head: wrap now
    const int64_t untilEnd = b - pos;           // pos < A plays into the loop
    if (untilEnd > maxFrames) return {maxFrames, -1};
    return {untilEnd, a};
}

void ABLoopController::onJump(int64_t from, int64_t to) noexcept
{
    m_expected = to;
    int64_t a, b;
    readRegion(a, b);
    ++m_passes;
    {
        const uint32_t w = m_wrapCount.load(std::memory_order_relaxed);
        m_wrapFrom[w % kJumpLog].store(from, std::memory_order_relaxed);
        m_wrapTo[w % kJumpLog].store(to, std::memory_order_relaxed);
        m_wrapCount.store(w + 1, std::memory_order_release);
    }
    // A regular wrap at B needs nothing: the pre-B crossfade already made the
    // waveform continuous into A. A forced wrap (loop moved behind the head)
    // gets a short fade-in instead.
    if (from != b) { m_headLen = kStartFade; m_headDone = 0; }

    if (m_trOn.load()) {
        const int n = ++m_trainerPasses;
        if (n % m_trEvery.load() == 0) {
            const double target = m_trTarget.load();
            double sp = m_trSpeed.load() + m_trStep.load();
            sp = m_trStep.load() >= 0 ? std::min(sp, target) : std::max(sp, target);
            sp = std::round(sp * 1e4) / 1e4;   // 0.7 + 0.1 is 0.79999..., not the 80 % the trainer shows
                                               // (and a plain 80 % start would use)
            m_trSpeed = sp;
            // We run inside renderBlock, which holds the engine's graph mutex,
            // so the stretcher cannot be swapped under us.
            if (m_engine) m_engine->timeStretch().setSpeed(sp);
        }
    }
}

void ABLoopController::processRead(IAudioSource& src, int64_t pos, float* dst, size_t frames) noexcept
{
    m_expected = pos + int64_t(frames);
    if (!m_enabled.load()) return;
    int64_t a, b;
    readRegion(a, b);
    if (b <= a) return;
    const size_t i = 0;

    // Short fade-in after a seek / count-in / forced wrap.
    for (size_t j = i; j < frames && m_headDone < m_headLen; ++j, ++m_headDone) {
        const float g = float(m_headDone + 1) / float(m_headLen + 1);
        dst[j * kChannels] *= g;
        dst[j * kChannels + 1] *= g;
    }

    // Pre-seam crossfade over [B-X, B): our tail fades out while the audio
    // leading into A, [A-X, A), fades in (silence before the song start; no
    // fade-in material when a count-in follows the pass).
    const int X = effectiveFade(a, b);
    if (X <= 0) return;
    const int64_t x0 = b - X;
    const int64_t p0 = std::max<int64_t>(pos + int64_t(i), x0), p1 = std::min<int64_t>(pos + int64_t(frames), b);
    if (p0 >= p1) return;
    const bool fadeToA = !(m_ciEveryPass.load() && m_ciBeats.load() > 0);
    const int n = int(p1 - p0);
    const int64_t srcStart = a - X + (p0 - x0);     // may be negative near the song start
    std::fill(m_scratch.begin(), m_scratch.begin() + size_t(n) * kChannels, 0.0f);
    if (fadeToA) {
        const int64_t rs = std::max<int64_t>(srcStart, 0);
        const int skip = int(rs - srcStart);
        if (skip < n) src.read(rs, m_scratch.data() + size_t(skip) * kChannels, size_t(n - skip));
    }
    for (int j = 0; j < n; ++j) {
        const int k = int(p0 - x0) + j;                 // 0..X-1 across the fade
        const float gi = FadeIn(k, X), go = FadeOut(k, X);
        float* d = dst + size_t(p0 - pos + j) * kChannels;
        d[0] = d[0] * go + m_scratch[size_t(j) * kChannels] * gi;
        d[1] = d[1] * go + m_scratch[size_t(j) * kChannels + 1] * gi;
    }
}

} // namespace rm
