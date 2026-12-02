#include "isolate/FocusStage.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace rm::isolate {

FocusStage::FocusStage()
    : m_f(std::make_unique<IsolateFilter>(FilterRole::Output)), m_hist(size_t(kHistory) * kChannels, 0.f),
      m_old(size_t(kXfade) * kChannels, 0.f), m_ramp(size_t(kXfade), 0.f)
{
    for (int i = 0; i < kXfade; ++i) m_ramp[size_t(i)] = float(0.5 - 0.5 * std::cos(3.14159265358979323846 * (i + 0.5) / kXfade));
    m_view.st = this;
}

int64_t FocusStage::lookaheadFrames() const noexcept
{
    return (m_f->onTarget() || m_f->engaged()) ? kLookahead : 0;
}

size_t FocusStage::View::read(int64_t pos, float* dst, size_t frames) noexcept
{
    size_t i = 0;
    while (i < frames) {
        const int64_t p = pos + int64_t(i);
        if (p < end) {
            const int64_t lo = std::max<int64_t>(0, end - kHistory);
            size_t n = size_t(std::min<int64_t>(int64_t(frames - i), end - p));
            if (p < lo) {                                        // before what is kept: silence
                n = size_t(std::min<int64_t>(int64_t(n), lo - p));
                std::memset(dst + i * kChannels, 0, n * kChannels * sizeof(float));
            } else {
                const int64_t at = p % kHistory;
                n = size_t(std::min<int64_t>(int64_t(n), kHistory - at));
                std::memcpy(dst + i * kChannels, st->m_hist.data() + at * kChannels, n * kChannels * sizeof(float));
            }
            i += n;
        } else {
            const size_t want = frames - i;
            const size_t got = ahead ? ahead->peek(p - end, dst + i * kChannels, want) : 0;
            if (got < want) {
                std::memset(dst + (i + got) * kChannels, 0, (want - got) * kChannels * sizeof(float));
                availEnd = std::min(availEnd, p + int64_t(got));
            }
            i = frames;
        }
    }
    return frames;
}

void FocusStage::process(float* io, size_t frames, const IAheadReader& ahead) noexcept
{
    const int64_t end = m_pos + int64_t(frames);
    // the dry block into the history ring
    for (size_t i = 0; i < frames;) {
        const int64_t at = (m_pos + int64_t(i)) % kHistory;
        const size_t n = size_t(std::min<int64_t>(int64_t(frames - i), kHistory - at));
        std::memcpy(m_hist.data() + at * kChannels, io + i * kChannels, n * kChannels * sizeof(float));
        i += n;
    }
    const uint64_t seq = m_f->paramSeq();
    const bool change = seq != m_seen;
    if (m_f->idle()) {
        if (!m_f->onTarget()) {   // off: the stream plays untouched
            m_seen = seq;
            m_fresh = false;
            m_pos = end;
            return;
        }
    }
    m_view.ahead = &ahead;
    m_view.end = end;
    m_view.availEnd = INT64_MAX;
    const size_t xf = std::min<size_t>(frames, size_t(kXfade));
    // (a stream that starts after silence, a seek or a flush starts with the box as it is: nothing to fade from)
    if (m_fresh) m_f->snap();   // ... and without gliding in
    const bool fade = !m_fresh && (change || m_f->idle());
    const bool start = m_fresh;
    m_fresh = false;
    if (fade) {
        // What the last box would have played here (its frames are computed already; dry when it was off) ...
        if (m_f->idle()) std::memcpy(m_old.data(), io, xf * kChannels * sizeof(float));
        else m_f->read(m_view, m_pos, m_old.data(), xf);
        // ... then every frame that still reaches unplayed output again, with the new box.
        m_f->forgetFrom(m_pos);
    }
    m_f->read(m_view, m_pos, io, frames);
    if (fade) {
        for (size_t i = 0; i < xf; ++i) {
            const float w = m_ramp[i];
            for (int c = 0; c < kChannels; ++c) {
                const size_t k = i * kChannels + size_t(c);
                io[k] = m_old[k] + w * (io[k] - m_old[k]);
            }
        }
    }
    if (start) {
        // The music starts after silence (play, a seek): the box's output starts with a short fade-in instead of a step
        // (the step's broadband edge would stand out against a narrow box).
        const size_t n = std::min<size_t>(frames, size_t(kStartFade));
        for (size_t i = 0; i < n; ++i) {
            const float w = float(0.5 - 0.5 * std::cos(3.14159265358979323846 * (double(i) + 0.5) / kStartFade));
            io[i * kChannels] *= w;
            io[i * kChannels + 1] *= w;
        }
    }
    if (m_view.availEnd != INT64_MAX) {   // the FIFO was short: recompute what read past it once it is there
        m_f->forgetBeyond(m_view.availEnd);
        m_short.fetch_add(1, std::memory_order_relaxed);
    }
    if (change) {
        m_heardNs.store(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                        std::memory_order_relaxed);
        m_heardSeq.store(seq, std::memory_order_release);
    }
    m_seen = seq;
    m_pos = end;
}

void FocusStage::reset() noexcept
{
    std::memset(m_hist.data(), 0, m_hist.size() * sizeof(float));
    m_f->sourceChanged();
    m_fresh = true;
}

} // namespace rm::isolate
