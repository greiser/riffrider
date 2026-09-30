#include "waveform/WaveformPeaks.h"

#include <algorithm>

namespace rm {

void WaveformPeaks::build(const AudioDataPtr& audio)
{
    clear();
    if (!audio) return;
    m_audio = audio;
    const int64_t frames = audio->frames();
    const int ch = audio->channels;
    const size_t buckets = size_t((frames + kBucket - 1) / kBucket);
    m_min.assign(buckets, 0.f);
    m_max.assign(buckets, 0.f);
    const float* s = audio->samples.data();
    for (size_t b = 0; b < buckets; ++b) {
        const int64_t f0 = int64_t(b) * kBucket, f1 = std::min<int64_t>(frames, f0 + kBucket);
        float mn = 1e9f, mx = -1e9f;
        for (int64_t i = f0 * ch; i < f1 * ch; ++i) { mn = std::min(mn, s[i]); mx = std::max(mx, s[i]); }
        m_min[b] = mn;
        m_max[b] = mx;
    }
}

void WaveformPeaks::range(int64_t begin, int64_t end, float& mn, float& mx) const
{
    mn = 0.f; mx = 0.f;
    if (!m_audio) return;
    const int64_t frames = m_audio->frames();
    begin = std::clamp<int64_t>(begin, 0, frames);
    end = std::clamp<int64_t>(end, 0, frames);
    if (end <= begin) return;
    float lo = 1e9f, hi = -1e9f;
    const int ch = m_audio->channels;
    const float* s = m_audio->samples.data();
    auto raw = [&](int64_t a, int64_t b) {
        for (int64_t i = a * ch; i < b * ch; ++i) { lo = std::min(lo, s[i]); hi = std::max(hi, s[i]); }
    };
    if (end - begin < 4 * kBucket) {
        raw(begin, end);
    } else {
        const int64_t b0 = (begin + kBucket - 1) / kBucket, b1 = end / kBucket;
        raw(begin, b0 * kBucket);
        for (int64_t b = b0; b < b1; ++b) { lo = std::min(lo, m_min[size_t(b)]); hi = std::max(hi, m_max[size_t(b)]); }
        raw(b1 * kBucket, end);
    }
    mn = lo; mx = hi;
}

} // namespace rm
