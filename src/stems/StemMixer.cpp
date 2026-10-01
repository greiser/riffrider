#include "stems/StemMixer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rm {

StemMixer::StemMixer(AudioDataPtr mix, std::vector<AudioDataPtr> stems, std::vector<std::string> names,
                     int64_t timelineLength, int64_t stemOffset, AudioDataPtr original)
    : m_mix(std::move(mix)), m_original(std::move(original)), m_stems(std::move(stems)), m_names(std::move(names)),
      m_sampleRate(m_mix ? m_mix->sampleRate : kEngineSampleRate),
      m_length(timelineLength > 0 ? timelineLength : (m_mix ? m_mix->frames() : 0)),
      m_offset(stemOffset)
{
    if (m_stems.size() > size_t(kMaxStems)) m_stems.resize(kMaxStems);
    m_names.resize(m_stems.size());
    m_stemFrames = m_mix ? m_mix->frames() : 0;
    for (const auto& s : m_stems) m_stemFrames = std::min<int64_t>(m_stemFrames, s ? s->frames() : 0);
    m_cur = targetGains();
}

void StemMixer::resetMix()
{
    for (auto& c : m_ch) { c.volume = 1.f; c.pan = 0.f; c.mute = false; c.solo = false; }
    m_compare = false;
}

bool StemMixer::audible(int i) const
{
    bool anySolo = false;
    for (int k = 0; k < stemCount(); ++k) anySolo |= m_ch[size_t(k)].solo.load();
    const auto& c = m_ch[size_t(i)];
    return !c.mute.load() && (!anySolo || c.solo.load());
}

bool StemMixer::isFlat() const
{
    for (int i = 0; i < stemCount(); ++i) {
        const auto& c = m_ch[size_t(i)];
        if (c.mute.load() || c.solo.load() || c.volume.load() != 1.f || c.pan.load() != 0.f) return false;
    }
    return true;
}

StemMixer::Gains StemMixer::targetGains() const
{
    Gains g;
    const int n = stemCount();
    if (m_compare.load() || isFlat() || n == 0) {
        for (int i = 0; i < n; ++i) g.l[size_t(i)] = g.r[size_t(i)] = 1.f;
        g.residual = 1.f;
        g.flat = true;
        return g;
    }
    bool anySolo = false;
    for (int i = 0; i < n; ++i) anySolo |= m_ch[size_t(i)].solo.load();
    float sum = 0.f;
    for (int i = 0; i < n; ++i) {
        const auto& c = m_ch[size_t(i)];
        const bool on = !c.mute.load() && (!anySolo || c.solo.load());
        const float v = on ? std::clamp(c.volume.load(), 0.f, kMaxVolume) : 0.f;
        const float p = std::clamp(c.pan.load(), -1.f, 1.f);
        // Balance law: centre = unity on both sides (so a flat mix is the original).
        g.l[size_t(i)] = v * std::min(1.f, 1.f - p);
        g.r[size_t(i)] = v * std::min(1.f, 1.f + p);
        sum += v;
    }
    g.residual = anySolo ? 0.f : std::min(1.f, sum / float(n));
    g.flat = false;
    return g;
}

size_t StemMixer::read(int64_t pos, float* dst, size_t frames) noexcept
{
    if (pos >= m_length || frames == 0) return 0;
    const size_t n = size_t(std::min<int64_t>(int64_t(frames), m_length - pos));
    const Gains tgt = targetGains();
    const Gains cur = m_cur;
    m_cur = tgt;

    if (cur.flat && tgt.flat && m_original) {   // exactly what BufferSource would play
        const int64_t avail = std::max<int64_t>(0, std::min<int64_t>(int64_t(n), m_original->frames() - pos));
        if (avail > 0) std::memcpy(dst, m_original->samples.data() + pos * kChannels, size_t(avail) * kChannels * sizeof(float));
        if (size_t(avail) < n) std::memset(dst + avail * kChannels, 0, (n - size_t(avail)) * kChannels * sizeof(float));
        return n;
    }
    std::memset(dst, 0, n * kChannels * sizeof(float));

    // Map to the stem-file timeline and clip to the valid range.
    const int64_t s0 = pos - m_offset;
    const int64_t a = std::max<int64_t>(0, s0);
    const int64_t b = std::min<int64_t>(s0 + int64_t(n), m_stemFrames);
    if (!m_mix || b <= a) return n;
    const size_t outOff = size_t(a - s0);
    const size_t cnt = size_t(b - a);
    const float* mix = m_mix->samples.data() + a * kChannels;
    float* out = dst + outOff * kChannels;

    if (cur.flat && tgt.flat) {  // bit-exact original
        std::memcpy(out, mix, cnt * kChannels * sizeof(float));
        return n;
    }

    // Linear ramp from the previous block's gains to the new targets across the block.
    const float inv = 1.f / float(n);
    auto lerp = [&](float x0, float x1, size_t k) { return x0 + (x1 - x0) * (float(k + outOff) * inv); };
    for (size_t k = 0; k < cnt; ++k) {
        const float r = lerp(cur.residual, tgt.residual, k);
        out[2 * k] = r * mix[2 * k];
        out[2 * k + 1] = r * mix[2 * k + 1];
    }
    for (int i = 0; i < stemCount(); ++i) {
        const size_t si = size_t(i);
        const float dl0 = cur.l[si] - cur.residual, dl1 = tgt.l[si] - tgt.residual;
        const float dr0 = cur.r[si] - cur.residual, dr1 = tgt.r[si] - tgt.residual;
        if (dl0 == 0.f && dl1 == 0.f && dr0 == 0.f && dr1 == 0.f) continue;
        const float* s = m_stems[si]->samples.data() + a * kChannels;
        for (size_t k = 0; k < cnt; ++k) {
            out[2 * k] += lerp(dl0, dl1, k) * s[2 * k];
            out[2 * k + 1] += lerp(dr0, dr1, k) * s[2 * k + 1];
        }
    }
    return n;
}

} // namespace rm
