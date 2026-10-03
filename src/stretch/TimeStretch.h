#pragma once
// Time-stretch processors. Owned by: time-stretch/speed piece.
//
// CreateDefaultTimeStretch() is what the engine installs at startup. It returns
// RubberBandStretch, pulled by the audio thread through ISourceReader (see
// audio/Processors.h):
//
//   source -> Rubber Band R3 "finer", real-time mode, mid/side, formant-preserving
//          -> TransientRestorer (original attacks put back when slowing down, only
//             in the band where the attack dominates; bit-exact dry bypass at
//             exactly 100 % / 0 st)
//          -> output guard (transparent lookahead limiter, -1 dBFS ceiling, slow
//             release: headroom for phase-vocoder overshoot, no waveshaping)
//
// Real-time vs offline: measured, Rubber Band R3's real-time mode primed as
// below produces the same samples as its offline mode (76 dB SNR vs the CLI
// `rubberband -3 -F` with --ignore-clipping, 85 dB with pitchmode=quality;
// R3 uses the same readahead/guidance in both modes), so a background
// offline render would not change what is heard; only the start/end
// handling differs, and that is reproduced here.
//
// Speed changes are applied on the audio thread each block (Rubber Band ramps
// them without discontinuities); seeks are primed so output frame 0 is exactly
// the new position. Beyond ITimeStretch this adds an independent pitch shift
// (semitones, fractional part = cents) and a speed-automation test hook.
// UI/CLI code reaches it via AsRubberBand(engine.timeStretch()).
#include "audio/Processors.h"
#include "stretch/TransientRestorer.h"

#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace RubberBand { class RubberBandStretcher; }

namespace rm {

inline constexpr double kMinSpeed = 0.25;
inline constexpr double kMaxSpeed = 2.0;
inline constexpr double kMaxPitchSemitones = 12.0;   // +-12 semitones

// Plays the source unchanged and IGNORES speed. Kept for A/B tests
// (--stretch-config engine=passthrough).
class PassthroughStretch final : public ITimeStretch {
public:
    const char* name() const noexcept override { return "passthrough"; }
    void prepare(int, int, size_t) override {}
    void setSpeed(double s) noexcept override { m_speed = s; }
    double speed() const noexcept override { return m_speed; }
    void reset() noexcept override {}
    size_t process(ISourceReader& src, float* out, size_t frames) noexcept override { return src.pull(out, frames); }
private:
    std::atomic<double> m_speed{1.0};
};

// Construction-time options of the Rubber Band stretcher (R3 options that
// cannot change while running). Defaults are the tuned, shipped settings.
struct StretchConfig {
    bool passthrough = false;        // engine=passthrough: bypass (A/B testing only)
    bool channelsTogether = true;    // R3 mid/side stereo handling (channels=together|apart):
                                     // focused center, mono-compatible, no phasy widening
    bool limiter = true;             // output guard (limiter=on|clip|off). Stretched loud masters
                                     // overshoot the source peak by 1-3 dB (phase-vocoder peaks).
    bool softClip = false;           // limiter=on (default): transparent lookahead limiter, gain
                                     // only moves when a stretched peak would pass the ceiling and
                                     // then recovers slowly (no waveshaping, no pumping);
                                     // limiter=clip: old tanh knee from 0.9 FS (distorts hot masters)
    double limiterReleaseMs = 3000.0; // release of limiter=on (release=<ms>): slow, so on a loud
                                      // master it acts as a near-static headroom gain
    double limiterCeilingDb = -1.0;  // ceiling of limiter=on in dBFS (ceiling=<dB>)
    bool restoreTransients = true;   // put the original attacks back when slowing down
    bool transientsAdaptive = true;  // transients=restore: adaptive band per onset; transients=legacy: round-1 splice
    double transientDominanceDb = -3.0; // adaptive: attack vs preceding background needed to splice a band (tdom=<dB>)
                                     // (transients=restore|off, see TransientRestorer.h)
    bool unityBypass = true;         // bit-exact dry output at exactly 100 % / 0 st (bypass=on|off)
    bool formantPreserved = true;    // keep vocal/instrument timbre when pitch-shifting
    bool windowShort = false;        // R3 single-window mode: lower latency, lower quality
    int pitchMode = 2;               // 0 speed, 1 quality, 2 consistency (pitchmode=speed|quality|consistency)
    // Parses "key=value,..." (engine=rb3|passthrough, channels=together|apart,
    // formant=on|off, window=standard|short, limiter=on|clip|off, release=<ms>, ceiling=<dBFS>,
    // transients=restore|off, bypass=on|off, pitchmode=consistency|quality|speed).
    // Returns false with *err on error.
    bool parse(const std::string& s, std::string* err);
    std::string describe() const;
};

// Output guard (stereo, RT-safe, no allocation after init), delayed by a
// fixed lookahead. Default: transparent lookahead peak limiter. The gain
// request (ceiling / peak) is min-held over the lookahead and box-smoothed
// over the same length, so the gain is already down (by a smooth ramp, never
// a step) when a peak arrives, then released slowly (hundreds of ms): on a
// loud master it settles a little below unity and stays there instead of
// riding every peak, i.e. no waveshaping distortion, no pumping, crest factor
// kept. softClip (limiter=clip, the old guard): delay plus a tanh knee from
// 0.9 FS to the ceiling on every sample above 0.9 -- distorts hot masters.
class PeakLimiter {
public:
    static constexpr int kLookahead = 256;          // frames (5.8 ms @ 44.1 kHz)
    void init(int sampleRate, float ceiling = 0.8913f /* -1 dBFS */, double releaseMs = 3000.0,
              bool softClip = false);
    void reset() noexcept;
    // In place, interleaved stereo. Output is delayed by kLookahead frames.
    // active=false: pure delay (gain 1), used during the bit-exact unity bypass.
    void process(float* lr, size_t frames, bool active = true) noexcept;
    float gainReductionDb() const noexcept { return m_maxGrDb; }
    int64_t limitedFrames() const noexcept { return m_limited; }   // frames with gain < -0.01 dB
private:
    float m_ceiling = 0.8913f, m_release = 0.0f;
    bool m_softClip = false;
    std::array<float, kLookahead * 2> m_delay{};    // audio delay line (interleaved)
    std::array<float, kLookahead + 1> m_hold{};     // gain requests for the min-hold
    std::array<float, kLookahead> m_box{};          // box-filter history
    int m_pos = 0, m_holdPos = 0, m_boxPos = 0;
    double m_boxSum = kLookahead;
    float m_env = 1.0f;
    float m_maxGrDb = 0.0f;
    int64_t m_limited = 0;
};

class RubberBandStretch final : public ITimeStretch {
public:
    explicit RubberBandStretch(StretchConfig cfg = {});
    ~RubberBandStretch() override;

    const char* name() const noexcept override { return "rubberband-r3"; }
    void prepare(int sampleRate, int channels, size_t maxBlockFrames) override;
    void setSpeed(double speed) noexcept override;
    double speed() const noexcept override { return m_speed.load(); }
    void reset() noexcept override;
    void resetCold() noexcept override;
    void maintain() override;
    size_t process(ISourceReader& src, float* out, size_t frames) noexcept override;
    int64_t latencySourceFrames() const noexcept override { return m_latency.load(); }

    // Any thread. Independent pitch shift; fractional semitones = cents
    // (e.g. -1.25 = down 1 semitone 25 cents). Clamped to +-12.
    void setPitchSemitones(double semitones) noexcept;
    double pitchSemitones() const noexcept { return m_pitchSemis.load(); }

    const StretchConfig& config() const { return m_cfg; }
    // Latency in ms from the stretcher's input to the output at the current
    // settings (Rubber Band start delay + transient-restorer and limiter
    // lookahead): how long a speed change takes to be heard. Seeks are primed,
    // so they start instantly. Informational.
    double latencyMs() const noexcept;
    int restoredTransients() const noexcept { return m_restorer.restoredCount(); }
    // Rubber Band process() calls made by the last process() (read on the
    // audio thread right after it; diagnostics for --rt-bench).
    int lastProcessCalls() const noexcept { return m_rbCalls; }

    // Test hook (UI thread, before rendering): speed automation keyed on output
    // time in seconds since the last reset, e.g. {{0,1.0},{5,0.5},{10,0.75}}.
    // Lets --render-wav prove glitch-free speed changes during playback.
    void setSpeedSchedule(const std::vector<std::pair<double, double>>& points);

private:
    void applyParams() noexcept;
    void prime() noexcept;
    void feed(ISourceReader& src) noexcept;
    void padStep() noexcept;
    void produce(size_t maxFrames) noexcept;
    size_t emit(size_t n, float* out, bool fadeOut) noexcept;
    bool useLimiter() const noexcept { return m_cfg.limiter && m_channels == 2; }

    StretchConfig m_cfg;
    std::unique_ptr<RubberBand::RubberBandStretcher> m_rb;
    std::unique_ptr<RubberBand::RubberBandStretcher> makeRb(double speed, double pitchScale) const;
    void dropSpares() noexcept;
    // (countin) a new, warmed-up stretcher for resetCold() (built by maintain(), off the audio thread)
    std::atomic<RubberBand::RubberBandStretcher*> m_spare{nullptr};
    std::atomic<RubberBand::RubberBandStretcher*> m_retired{nullptr};   // swapped out, maintain() deletes it
    double m_spareSpeed = 1.0, m_sparePitch = 1.0;
    bool m_prepared = false;
    int m_sampleRate = 44100;
    int m_channels = 2;
    size_t m_inChunk = 512;

    std::atomic<double> m_speed{1.0};
    std::atomic<double> m_pitchSemis{0.0};
    std::atomic<int64_t> m_latency{0};
    std::atomic<size_t> m_startDelay{0};

    // Audio-thread state.
    double m_appliedSpeed = -1.0, m_appliedPitch = -1e9;
    bool m_needsPrime = true;
    bool m_resetPending = false;
    bool m_inputEnded = false;
    size_t m_toDrop = 0;
    size_t m_fadeIn = 0;                 // frames of fade-in remaining after a reset
    bool m_coldNoFade = false;           // (countin) next prime starts after silence: no fade-in
    int64_t m_inputFed = 0;              // real source frames fed since reset
    double m_heard = 0.0;                // source frames heard (emitted) since reset
    double m_prodSrc = 0.0;              // source position of the next stretcher output frame
    int64_t m_outCount = 0;              // output frames since reset (for the schedule)
    std::vector<float> m_inter;          // interleaved scratch (m_inChunk frames)
    std::vector<std::vector<float>> m_in, m_out;
    std::vector<float*> m_inPtr, m_outPtr;
    TransientRestorer m_restorer;
    PeakLimiter m_limiter;
    std::vector<float> m_tmp;            // interleaved output scratch (outCap frames)
    bool m_tailFlushed = false;
    size_t m_padLeft = 0;                // start pad still to feed after a reset
    bool m_warming = false;              // re-priming after a live seek (budgeted)
    int m_rbCalls = 0;                   // Rubber Band process() calls in this callback
    std::chrono::steady_clock::time_point m_lastProcess{};
    size_t m_limiterSkip = 0;            // limiter delay frames still to swallow after a reset

    static constexpr int kMaxSchedule = 64;
    std::array<std::pair<int64_t, double>, kMaxSchedule> m_sched{};
    int m_schedCount = 0, m_schedNext = 0;
};

// Returns the Rubber Band stretcher if that is what `ts` is, else nullptr.
RubberBandStretch* AsRubberBand(ITimeStretch& ts) noexcept;

// Stretcher with an explicit config (CLI --stretch-config). Default = shipped.
TimeStretchPtr CreateTimeStretch(const StretchConfig& cfg);
TimeStretchPtr CreateDefaultTimeStretch();

} // namespace rm
