#pragma once
// TransientRestorer: real-time attack restoration for a phase-vocoder stretch.
// Owned by: time-stretch/speed piece.
//
// Rubber Band R3 (like every phase vocoder) keeps pitch and tone well but
// softens attacks when slowing down: at 50 % a hi-hat/snare/pick attack that
// rises in ~3 ms comes out rising over ~9 ms with a little pre-echo, and many
// of them stop registering as distinct onsets at all. This stage puts the
// ORIGINAL attack back:
//
//   input (source) --HF split--> history ring --> onset detector (>4 kHz flux)
//   RB output --LF/HF split--> FIFO (delayed D ms) --> LF + HF --> out
//                                   ^ at each detected onset p (source time) the
//                                     output frame q with srcPos(q) = p is found,
//                                     refined by HF cross-correlation (+-5 ms),
//                                     and the output's HF band over
//                                     [q-15 ms, q+12 ms] is crossfaded (3 ms
//                                     raised-cosine) to the source's HF band
//                                     over [p-15 ms, p+12 ms]. From 65 % speed
//                                     up, only attacks the stretcher actually
//                                     smeared (HF pre/post energy ratio worse
//                                     than the source's) are replaced.
//
// Adaptive mode (default): the band is chosen per onset -- above 1.2, 2.5 or
// 5 kHz, the lowest in which the source attack is at least 3 dB above the
// sustained background just before it; with none, the onset is left alone
// (dense strummed chords + strings: swapping re-phased sustained partials for
// the unstretched source only adds flutter and doubled strokes). Windows are
// 10 + 10 ms with 4 ms crossfades whose gain is compensated for the measured
// correlation of the two signals (no level dip or bump at the seams).
// Legacy mode (transients=legacy): always the band above 1.2 kHz, 15 + 12 ms.
//
// Only the band above ~1.2 kHz is replaced, so sustained bass/low-mid notes
// (whose phase the stretcher has legitimately rotated) are never crossfaded
// against themselves; the split is complementary (LF = LP(x), HF = x - LF),
// so with no onset the output is bit-for-bit the stretcher's. Active only
// when slowing down (< 97 %) with no pitch shift. RT-safe: fixed buffers,
// no allocation after init(), no locks.
//
// The same FIFO also implements the UNITY BYPASS: while the speed has been
// exactly 1.0 with no pitch shift since the last reset (seek), the dry source
// is output instead of the stretcher's (bit-exact 100 % playback). The
// stretcher keeps running underneath, sample-aligned (its start delay is
// compensated), so when the speed changes the last kUnityXfade frames still in
// the FIFO are crossfaded dry -> stretched: no click, no jump.
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace rm {

class TransientRestorer {
public:
    static constexpr int kUnityXfade = 256;             // dry -> stretched crossfade (5.8 ms)
    // adaptive (default): per onset, splice only the band in which the attack
    // clearly dominates the sustained background (split 1.2 / 2.5 / 5 kHz,
    // the lowest that qualifies; none = leave the onset alone), with shorter
    // windows and correlation-compensated crossfades. adaptive=false: the
    // round-1 behaviour (always the band above 1.2 kHz, 15 + 12 ms windows).
    void init(int sampleRate, bool enabled, bool unityBypass, bool adaptive = true, float dominanceDb = -3.0f);
    int skippedCount() const noexcept { return m_skipped; }
    void reset() noexcept;
    bool enabled() const noexcept { return m_enabled; }
    // Extra output delay this stage adds (frames).
    size_t delayFrames() const noexcept { return m_delayActive; }

    // Source frames as fed to the stretcher (interleaved stereo), in order.
    void pushInput(const float* lr, size_t frames) noexcept;
    // Stretcher output (deinterleaved L/R), with the source position of the
    // first frame and the source frames advanced per output frame (= speed).
    // `active`: restoration allowed for these frames (speed < 0.97, no pitch).
    // `unity`: speed exactly 1.0 and no pitch shift (bypass allowed).
    void pushOutput(const float* l, const float* r, size_t frames, double srcPos, double speed, bool active,
                    bool unity) noexcept;
    bool bypassing() const noexcept { return m_bypass; }
    // After a reset the FIFO starts empty and its delay grows by at most `n`
    // frames per call (the stretcher produces a little more than it emits
    // for a few callbacks) so a seek never costs one huge callback.
    void growDelay(size_t n) noexcept { m_curDelay = std::min(m_delayActive, m_curDelay + n); }
    // Frames ready to emit (FIFO beyond the delay; everything when flushing).
    size_t ready(bool flush) const noexcept;
    // Emit n <= ready() frames interleaved into dst; returns the source
    // position just after the last emitted frame.
    double pop(float* dst, size_t n) noexcept;
    size_t queued() const noexcept { return size_t(m_w - m_r); }
    size_t capacity() const noexcept { return kOutRing; }
    int restoredCount() const noexcept { return m_restored; }

private:
    struct Biquad {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void setLowpass(double fc, double sr);
        void setHighpass(double fc, double sr);
        float operator()(float x) noexcept {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
        void clear() noexcept { z1 = z2 = 0; }
    };
    void detectBlock() noexcept;
    void trySplices() noexcept;

    static constexpr size_t kInRing = size_t(1) << 17;   // source HF history (~3 s)
    static constexpr size_t kOutRing = size_t(1) << 15;  // output FIFO (~0.74 s)
    static constexpr size_t kOnsetCap = 256;
    static constexpr int kBlock = 64;                    // detector block (1.45 ms)
    static constexpr int kHist = 16;                     // detector reference (23 ms)

    bool m_enabled = true;
    bool m_unityBypass = true;
    bool m_bypass = false;                               // still in the unity bypass since reset
    size_t m_delayActive = 0;
    size_t m_curDelay = 0;                               // grows to m_delayActive after reset
    int m_sr = 44100;
    int m_pre = 0, m_post = 0, m_xf = 0, m_search = 0, m_minGap = 0, m_gateWin = 0;
    static constexpr double kGateFromSpeed = 0.65;      // at/above: splice only smeared attacks
    size_t m_delay = 0;
    std::vector<float> m_crossfade;                      // raised-cosine ramp, m_xf long

    // input side
    Biquad m_inLpL, m_inLpR, m_detHp;
    static constexpr int kBands = 3;                     // splice bands: above 1.2 / 2.5 / 5 kHz
    bool m_adaptive = true;
    float m_dominanceDb = -3.0f;                         // attack must beat the background by this
    std::array<Biquad, kBands * 2> m_inLpK, m_outLpK;    // per-band splits (L/R), band 0 = 1.2 kHz
    std::array<std::vector<float>, kBands> m_inHfK;      // interleaved stereo source HF per band (b >= 1)
    std::array<std::vector<float>, kBands> m_outHfK;     // stretcher HF per band, unmodified by splices
    std::vector<float> m_inHf;                           // interleaved stereo HF of the source
    std::vector<float> m_inDry;                          // interleaved stereo source (unity bypass)
    int64_t m_fed = 0;
    float m_blkAcc = 0.0f;
    int m_blkN = 0;
    std::array<float, kHist> m_blkHist{};
    int m_blkHistN = 0, m_blkHistPos = 0;
    int64_t m_lastOnset = INT64_MIN / 2;
    std::array<int64_t, kOnsetCap> m_onsets{};
    size_t m_onHead = 0, m_onTail = 0;

    // output side
    Biquad m_outLpL, m_outLpR;
    std::vector<float> m_lo, m_hi;                       // interleaved stereo LF / HF
    std::vector<double> m_src;                           // source position per output frame
    std::vector<uint8_t> m_active;
    std::vector<float> m_speedAt;                        // speed each output frame was produced at
    std::vector<float> m_dryMix;                         // 1 = dry source, 0 = stretcher
    int64_t m_w = 0, m_r = 0, m_scan = 0;
    int m_restored = 0;
    int m_skipped = 0;                                   // onsets left alone (no dominant band)
};

} // namespace rm
