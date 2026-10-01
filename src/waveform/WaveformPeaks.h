#pragma once
// Multi-resolution peak pyramid of an AudioData for fast drawing at any zoom.
// Owned by: waveform piece.
//
// Level 0 summarises kBaseBucket frames per cell; every further level merges
// kLevelFactor cells. Each cell keeps, per channel, min / max / sum of squares
// (for RMS) and, for the mono fold, the energy in three frequency bands (low /
// mid / high) that drives the spectral colouring. summarize() answers "what is
// in frames [a, b)" exactly, combining the coarsest fitting level with finer
// levels / raw samples at the edges, so a column costs O(levels) cells no
// matter how zoomed out the view is.
#include "audio/AudioTypes.h"

#include <cstdint>
#include <vector>

namespace rm {

class WaveformPeaks {
public:
    static constexpr int kBaseBucket = 32;    // frames per level-0 cell
    static constexpr int kLevelFactor = 4;    // cells merged per level step
    static constexpr int kMaxChannels = 2;

    // Summary of a frame range. rms[] is sqrt(mean square). band[] holds the
    // mean-square energy of the mono fold in low (<~250 Hz), mid, high (>~3 kHz).
    struct Summary {
        float mn[kMaxChannels] = {0, 0};
        float mx[kMaxChannels] = {0, 0};
        float rms[kMaxChannels] = {0, 0};
        float band[3] = {0, 0, 0};
        bool valid = false;
    };

    void build(const AudioDataPtr& audio);    // UI thread; multithreaded
    void clear();
    bool empty() const { return !m_audio; }
    int channels() const { return m_channels; }
    int64_t frames() const { return m_frames; }
    double buildMs() const { return m_buildMs; }
    const AudioData* audio() const { return m_audio.get(); }

    void summarize(int64_t begin, int64_t end, Summary& out) const;

    // Spectral "brightness" of a Summary's band energies, normalised to this
    // song's own range (0 = its darkest/bassiest passages, 1 = its brightest),
    // so the colouring shows contrast on any mix.
    float spectralPosition(const float band[3]) const;
    static float RawSpectral(const float band[3]);

    // Min/max over frames [begin, end) of all channels (kept for callers of
    // the original API).
    void range(int64_t begin, int64_t end, float& mn, float& mx) const;

    struct Acc;

private:
    struct Cell {
        float mn[kMaxChannels], mx[kMaxChannels], sq[kMaxChannels];
        float band[3];
    };
    struct Level {
        int64_t bucket = 0;           // frames per cell
        std::vector<Cell> cells;
    };
    void accumulate(int level, int64_t begin, int64_t end, Acc& acc) const;
    void accumulateRaw(int64_t begin, int64_t end, Acc& acc) const;

    AudioDataPtr m_audio;
    int m_channels = 0;
    int64_t m_frames = 0;
    std::vector<Level> m_levels;
    double m_buildMs = 0;
    float m_specLo = 0.f, m_specHi = 1.f;
};

} // namespace rm
