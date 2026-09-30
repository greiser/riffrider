#pragma once
// Min/max peak summary of an AudioData for fast drawing at any zoom.
// Owned by: waveform piece.
#include "audio/AudioTypes.h"

#include <vector>

namespace rm {

class WaveformPeaks {
public:
    static constexpr int kBucket = 256;   // frames per summary bucket

    void build(const AudioDataPtr& audio);   // UI thread, ~tens of ms for a song
    void clear() { m_audio.reset(); m_min.clear(); m_max.clear(); }
    bool empty() const { return !m_audio; }

    // Min/max over frames [begin, end) of the mono-folded signal (per-frame the
    // channel with the larger magnitude). Uses buckets when the span is large,
    // raw samples otherwise.
    void range(int64_t begin, int64_t end, float& mn, float& mx) const;

private:
    AudioDataPtr m_audio;
    std::vector<float> m_min, m_max;
};

} // namespace rm
