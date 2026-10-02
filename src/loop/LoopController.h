#pragma once
// A/B loop controller plugged into PlaybackEngine. Owned by: loop/region piece.
//
// What it does on the audio thread (inside the engine's source reader, i.e.
// BEFORE the time-stretcher, so all of it works at any practice speed):
//
//  * Sample-accurate looping: the read head plays [A, B) and wraps from B to A
//    exactly; every pass is exactly B - A source frames long.
//  * Click-free seams: the last `crossfade` frames before B are an
//    equal-power crossfade from the loop's own tail [B-X, B) into the audio
//    that leads up to A, [A-X, A). The wrap then lands on A with the waveform
//    already continuous, so the pass length is unchanged (exactly B - A), the
//    attack at A plays bit-exact and the downbeat at B never leaks in.
//    Starting/seeking playback and the end of a count-in get a 2 ms fade-in.
//  * Count-in (trainer): N metronome clicks at the song tempo before a pass
//    (first pass only, or every pass). The head is held at A meanwhile; the
//    clicks go through the stretcher so they follow the practice speed.
//  * Auto speed-up (trainer): every N passes the speed goes up by a step until
//    a target is reached (applied exactly at the loop seam).
//
// Thread safety: setters are UI-thread calls writing atomics; the region is
// published with a seqlock so the audio thread never sees a torn A/B pair.
#include "audio/Processors.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace rm {

class PlaybackEngine;

class ABLoopController final : public ILoopController {
public:
    static constexpr int kMaxCrossfade = 4096;           // frames
    static constexpr double kDefaultCrossfadeMs = 8.0;
    static constexpr int kStartFade = 88;                 // 2 ms fade-in after seeks / count-in

    explicit ABLoopController(PlaybackEngine* engine = nullptr);

    // ---- UI thread ----------------------------------------------------------
    void setRegion(int64_t a, int64_t b);
    void setEnabled(bool on) { m_enabled = on; }
    int64_t start() const;
    int64_t end() const;
    bool enabled() const { return m_enabled; }
    int passes() const { return m_passes; }              // completed loop passes
    void resetPasses() { m_passes = 0; m_trainerPasses = 0; }

    // Wrap log (audio thread writes, UI reads): the exact source frames of the
    // last kJumpLog loop wraps (from = where the pass ended, to = where the next
    // began). Proves sample-exact passes at any speed (used by --loop-range-check).
    static constexpr int kJumpLog = 64;
    struct Wrap { int64_t from, to; };
    std::vector<Wrap> wraps() const;
    void clearWraps() { m_wrapCount = 0; }

    void setCrossfadeFrames(int frames);                 // 0 = hard splice
    int crossfadeFrames() const { return m_xfade; }

    // Count-in: `beats` clicks (0 = off) of `beatFrames` source frames each;
    // the first click of each bar (every `beatsPerBar`) is accented.
    void setCountIn(int beats, int64_t beatFrames, int beatsPerBar, bool everyPass);
    int countInBeats() const { return m_ciBeats; }
    bool countInEveryPass() const { return m_ciEveryPass; }
    bool inCountIn() const { return m_ciActive; }         // approximate, for the UI

    // Auto speed-up trainer. Speeds are factors (1.0 = original tempo).
    void setSpeedTrainer(bool on, double startSpeed, double step, int everyPasses, double target);
    bool speedTrainerOn() const { return m_trOn; }
    double trainerSpeed() const { return m_trSpeed; }     // current trainer speed
    int trainerPasses() const { return m_trainerPasses; }

    // ---- audio thread (ILoopController) --------------------------------------
    LoopDecision decide(int64_t pos, int64_t maxFrames) noexcept override;
    void onJump(int64_t from, int64_t to) noexcept override;
    void processRead(IAudioSource& src, int64_t pos, float* dst, size_t frames) noexcept override;

private:
    void readRegion(int64_t& a, int64_t& b) const noexcept;
    int effectiveFade(int64_t a, int64_t b) const noexcept;
    void startCountIn() noexcept;
    float clickSample(int64_t i) const noexcept;

    PlaybackEngine* m_engine;

    // UI -> audio
    std::atomic<uint32_t> m_seq{0};
    std::atomic<int64_t> m_a{0}, m_b{0};
    std::atomic<bool> m_enabled{false};
    std::atomic<int> m_xfade{0};
    std::atomic<int> m_ciBeats{0};
    std::atomic<int64_t> m_ciBeatFrames{22050};
    std::atomic<int> m_ciBeatsPerBar{4};
    std::atomic<bool> m_ciEveryPass{false};
    std::atomic<bool> m_trOn{false};
    std::atomic<double> m_trStart{0.7}, m_trStep{0.05}, m_trTarget{1.0};
    std::atomic<int> m_trEvery{1};

    // audio -> UI
    std::atomic<int> m_passes{0};
    std::atomic<int> m_trainerPasses{0};
    std::atomic<double> m_trSpeed{1.0};
    std::atomic<bool> m_ciActive{false};

    // audio-thread state
    int64_t m_expected = -1;        // position the next read continues from
    bool m_holding = false;         // current decision is a count-in "hold at A"
    int m_headDone = 0, m_headLen = 0;   // short fade-in after a seek / count-in
    int64_t m_ciRemaining = 0, m_ciPos = 0, m_ciBeatLen = 0;
    int m_ciBpb = 4;
    std::vector<float> m_scratch;   // pre-A read buffer (sized once in the ctor)
    std::atomic<int64_t> m_wrapFrom[kJumpLog] = {}, m_wrapTo[kJumpLog] = {};
    std::atomic<uint32_t> m_wrapCount{0};
};

} // namespace rm
