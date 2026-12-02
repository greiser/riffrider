#pragma once
// Multi-resolution peak pyramid of an AudioData for fast drawing at any zoom.
// Owned by: waveform piece.
//
// Level 0 summarizes kBaseBucket frames per cell; every further level merges
// kLevelFactor cells. Each cell keeps, per channel, min / max / sum of squares
// (for RMS) and, for the mono fold, the energy in three frequency bands (low /
// mid / high) that drives the spectral coloring. summarize() answers "what is
// in frames [a, b)" exactly, combining the coarsest fitting level with finer
// levels / raw samples at the edges, so a column costs O(levels) cells no
// matter how zoomed out the view is.
//
// Edited audio (edit piece): buildPieces() describes the document as frame
// ranges of buffers (AudioPiece). Each buffer's pyramid is built once and
// cached, so an edit only costs the pyramids of NEW buffers (the output of a
// level effect: just the changed range); cut / copy / paste / undo cost nothing.
// summarize() then combines the pieces' pyramids, still exact (min / max / sum
// of squares are taken over exactly the same samples).
//
// Live level preview: setDisplayGain() scales [a, b) for drawing (min / max by
// the gain, energies by its square) without copying any audio.
#include "audio/AudioTypes.h"

#include <cstdint>
#include <memory>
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
    // Round 13 (startup): builds the pyramid of `audio` now on any thread and keeps it in the cache that build() looks
    // in (the song the app reopens, right after its decode, while the window is being built).
    static void Prepare(const AudioDataPtr& audio);
    // `audio` is the contiguous document (raw sample access), `pieces` how it is made
    // of buffers (lengths must add up to audio->frames()). UI thread.
    void buildPieces(const AudioDataPtr& audio, const std::vector<AudioPiece>& pieces);
    void clear();
    bool empty() const { return !m_audio; }
    int channels() const { return m_channels; }
    int64_t frames() const { return m_frames; }
    double buildMs() const { return m_buildMs; }
    size_t pieceCount() const { return m_parts.size(); }
    const AudioData* audio() const { return m_audio.get(); }

    // Display gain on frames [a, b) (live preview); b <= a clears it.
    void setDisplayGain(int64_t a, int64_t b, float gainL, float gainR);
    bool hasDisplayGain() const { return m_gainB > m_gainA; }
    float displayGain(int ch, int64_t frame) const
    {
        return (frame >= m_gainA && frame < m_gainB) ? m_gain[ch > 0 ? 1 : 0] : 1.f;
    }

    void summarize(int64_t begin, int64_t end, Summary& out) const;

    // Spectral "brightness" of a Summary's band energies, normalized to this
    // song's own range (0 = its darkest/bassiest passages, 1 = its brightest),
    // so the coloring shows contrast on any mix.
    float spectralPosition(const float band[3]) const;
    static float RawSpectral(const float band[3]);

    // Min/max over frames [begin, end) of all channels (kept for callers of
    // the original API).
    void range(int64_t begin, int64_t end, float& mn, float& mx) const;

    struct Acc;
    struct Pyramid;

private:
    struct Part {
        std::shared_ptr<const Pyramid> pyr;
        AudioDataPtr buf;          // keeps the pyramid's buffer alive
        int64_t start = 0;         // first document frame
        int64_t off = 0;           // first frame in buf
        int64_t len = 0;
    };
    // Exact accumulation of document frames [begin, end) (no display gain).
    void accumulateDoc(int64_t begin, int64_t end, Acc& acc) const;

    AudioDataPtr m_audio;
    int m_channels = 0;
    int64_t m_frames = 0;
    std::vector<Part> m_parts;
    double m_buildMs = 0;
    float m_specLo = 0.f, m_specHi = 1.f;
    int64_t m_gainA = 0, m_gainB = 0;
    float m_gain[2] = {1.f, 1.f};
};

} // namespace rm
