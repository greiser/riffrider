#pragma once
// FocusStage (round 13 iteration 2, "focus-any"): the box, applied to the audio the device is about to play. Owned by:
// isolate piece.
//
// Why: the source-domain filter sits in front of the render-ahead FIFO (60 ms) and the time-stretcher (93 ms, also at
// 100 % speed), so a tuning step was heard about 190 ms after it reached the filter (about 285 ms from a real wheel notch
// to the sound card). This stage runs in the device callback (IOutputStage) on the played stream, after both: the next
// callback plays the new box.
//
// How: a second IsolateFilter (FilterRole::Output) runs on the stream of played frames (the stream's frame counter is
// its timeline). Its 2048-point windows need the frames around each hop: the past from a ring of what was played, the
// future from the FIFO (IAheadReader; the engine queues lookaheadFrames() more while the box is on). When the player
// changes the box, every frame that still reaches unplayed output is recomputed with the new box and the callback
// crossfades from the old output to the new over kXfade frames (5.8 ms, raised cosine): no click, no zipper, no glide
// to wait for. A part chosen under Listen through is still played by the source-domain filter (it needs the song's
// timeline): it hands the stage the part with the rest at the Rest level, and the stage's box narrows that.
//
// Real-time safety: buffers allocated in the constructor; process() allocates nothing, takes no locks, logs nothing.
// Off: process() leaves the samples untouched (bit for bit) once the box has faded out.
#include "audio/Processors.h"
#include "isolate/IsolateFilter.h"

#include <atomic>
#include <memory>
#include <vector>

namespace rm::isolate {

class FocusStage final : public IOutputStage {
public:
    static constexpr int kXfade = 256;                  // frames (5.8 ms)
    static constexpr int kStartFade = 128;              // frames (2.9 ms): the box after silence fades in
    static constexpr int kHistory = 8192;               // frames of played audio kept (> one window + two hops)
    static constexpr int64_t kLookahead = IsolateFilter::kN + IsolateFilter::kHop + 64;

    FocusStage();
    IsolateFilter& filter() { return *m_f; }

    int64_t lookaheadFrames() const noexcept override;
    void process(float* io, size_t frames, const IAheadReader& ahead) noexcept override;
    void reset() noexcept override;

    // Measurement (--isolate-drag-test, live report): the newest setParams() a callback started playing, and when
    // (steady_clock ns, at the start of that callback; the device's own buffer comes after it).
    uint64_t heardSeq() const noexcept { return m_heardSeq.load(std::memory_order_acquire); }
    int64_t heardNs() const noexcept { return m_heardNs.load(std::memory_order_relaxed); }
    // Callbacks that found less queued than the look-ahead wanted (frames recomputed when it arrived).
    uint64_t shortReads() const noexcept { return m_short.load(std::memory_order_relaxed); }

private:
    // The played stream as a source: frames before the block's end from the history ring, after it from the FIFO.
    struct View final : IAudioSource {
        FocusStage* st = nullptr;
        const IAheadReader* ahead = nullptr;
        int64_t end = 0;                  // stream frame after the block being processed
        int64_t availEnd = INT64_MAX;     // first frame the FIFO could not provide (this callback)
        int sampleRate() const noexcept override { return kEngineSampleRate; }
        int64_t length() const noexcept override { return INT64_MAX / 4; }
        size_t read(int64_t pos, float* dst, size_t frames) noexcept override;
    };

    std::unique_ptr<IsolateFilter> m_f;
    std::vector<float> m_hist;            // kHistory stereo frames, indexed by stream frame mod kHistory
    std::vector<float> m_old;             // kXfade stereo frames: the old box's output while crossfading
    std::vector<float> m_ramp;            // kXfade weights
    View m_view;
    int64_t m_pos = 0;                    // stream frame of the next block
    uint64_t m_seen = 0;
    bool m_fresh = true;                  // the stream (re)started: the first block plays the box without a crossfade
    std::atomic<uint64_t> m_heardSeq{0};
    std::atomic<int64_t> m_heardNs{0};
    std::atomic<uint64_t> m_short{0};
};

} // namespace rm::isolate
