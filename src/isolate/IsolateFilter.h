#pragma once
// Isolate (keep a frequency band, optionally narrowed by stereo position) as a
// source-domain STFT mask. Owned by: isolate piece.
//
// What it does: every time-frequency bin of the playing audio gets a real gain
//   g + (1 - g) * band(f) * pan(p)
// where band(f) is 1 between the Low and High handles (raised-cosine edges,
// 1/6 octave by default), pan(p) is 1 inside the optional stereo window (p = the
// bin's stereo position, -1 = left .. +1 = right; off = 1 everywhere) and g is the
// "outside" level (0 to -60 dB, or mute). Both channels get the same gain, so the
// stereo image inside the band is untouched. Nothing inside the kept box is ever
// removed: there is no inverse / karaoke mode.
//
// Optional "Use the guitar stem" (when the song's stems exist): inside the box the
// guitar stem plays instead of the full mix, so the rest of the band inside the
// box is turned down too: out = g * mix + (1 - g) * box * guitarStem.
//
// Where it sits: between the source and the reader (ISourceFilter), i.e. before
// the loop wrap and the time-stretcher, so loops, any speed, count-in, stems and
// edited audio all work unchanged. It is random access on the source timeline:
// the output at frame p is a function of the source around p (a 2048-frame
// window centered on each 512-frame hop, read ahead from the source), so it adds
// NO latency and no state that a seek or loop jump could break. Parameter changes
// glide per hop (~40 ms), on/off cross-fades the same way: no clicks or zipper
// noise when the handles move during playback.
//
// Real-time safety: all buffers are allocated in the constructor; read() does no
// allocation, takes no locks and logs nothing. Cost: one 2048-point complex FFT
// + inverse per 512 source frames (two more with the pan window, for its 3-frame
// stereo estimate; one more with the guitar stem, three with the stem and the pan window).
//
// Off = bit-identical: while switched off (and after the fade-out has fully
// played), read() is exactly src.read().
#include "audio/AudioSource.h"
#include "audio/AudioTypes.h"
#include "audio/Processors.h"

#include <array>
#include <atomic>
#include <complex>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rm::isolate {

inline constexpr double kMinHz = 20.0, kMaxHz = 20000.0;
inline constexpr double kMinAmountDb = -60.0;   // below this the slider reads "Mute"

struct Params {
    bool on = false;
    double lowHz = 250.0, highHz = 3150.0;   // = the "Lead guitar solo" preset
    double amountDb = -40.0;      // level of everything outside the box (kMinAmountDb..0)
    bool mute = false;            // outside the box fully silent
    bool panOn = false;           // narrow by stereo position
    double panLo = -1.0, panHi = 1.0;
    bool useStem = false;         // inside the box: the guitar stem instead of the mix
    bool stemMask = false;        // round 10: inside the box each bin keeps the guitar stem's share of it (needs the stem)
                                  // (iteration 2: a narrowed box applies it more strictly; see below)
    double edgeOct = 1.0 / 6.0;   // width of each band edge (octaves)
    bool fuller = false;          // "Fuller tone": an octave either side of the band kept at kFullerDb
    // "Keep harmonics": the notes kept by the band (their fundamental or an overtone is inside it)
    // also keep their other partials (fundamental .. 10th harmonic), outside the band too, at harmDb
    // (-18 dB: measured on the eval set, +2.7 dB SI-SDR and +0.6 dB guitar kept for -3.3 dB isolation).
    bool harmonics = false;
    std::vector<int> harmNotes;   // MIDI notes (set by the panel from the fit's loop notes)
    double harmDb = -18.0;
    // "Hear what's removed" (round 7, a listening check while choosing the region, never saved): the
    // complement for a moment, i.e. everything outside the region at full level and the region itself
    // turned down by the rest level, so the player hears whether any of the solo is still outside it.
    bool removed = false;
};

// "Fuller tone": a narrow band sounds thin because the notes' body and overtones outside it are
// turned down with the rest. This keeps a soft skirt of one octave either side of the band at
// kFullerDb (never above the band itself). Measured on the guitar eval set in
// src/isolate/eval/results/ (more SI-SDR of the guitar for a little guitar-to-rest).
inline constexpr double kFullerDb = -24.0;
// Round 10 iteration 2 ("iso-stem"), the guitar from its stem (Params::stemMask) when a box NARROWS it (a band narrower
// than 30 Hz - 15 kHz, or a stereo window narrower than the full width):
//  - inside the box each bin keeps the stem's share raised to kStemNarrowPow (glided in from 1 for the whole guitar), so a
//    box that asks for one part lets less of what the stem only half claims through (src/isolate/eval/stem_narrow_study.py:
//    the (p6) boxes on the 13 eval excerpts never lose isolation against the whole guitar, where the plain share lost up
//    to 1.7 dB);
//  - (round 11 iteration 2) inside a box that narrows it, a bin's stereo weight is the smaller of its weight by the stem's
//    position and by the mix's (both must sit inside the window): kept the (p6) box of Diva from losing isolation once the
//    side rule below was removed.
// Round 11 ("iso-trim"): round 10's two ways of canceling a stereo direction are removed: the null at a NAMED stereo position
// (Params::nullPan, --isolate-null, set by the map's two-guitar guess) and, in iteration 2, the side rule (a window that left
// out one hard side took the box's sound from the other channel only). A box weights bins; it never cancels a direction.
inline constexpr double kStemNarrowPow = 2.0;
inline constexpr double kFullerOct = 1.0;           // skirt reach either side of the band
inline constexpr double kFullerEdgeOct = 1.0 / 3.0;
// "Keep harmonics": each partial is kept within +-kHarmCents (at least kHarmMinHz) around its frequency.
inline constexpr double kHarmCents = 40.0, kHarmMinHz = 32.0;   // ~1.5 bins of the 2048-point STFT
inline constexpr int kHarmPartials = 10;
// Weight 0..1 of the harmonic comb of `notes` at `hz` (max over the notes' partials up to 10 kHz).
double HarmonicWeight(double hz, const std::vector<int>& notes) noexcept;

// "Keep harmonics" that follows the guitar (round 6, iteration 6): the guitar share per cell of the range
// Fit to the solo analyzed without a model (the learned share, GuitarShare.h), on the source timeline. A kept
// partial then sounds at harmDb x the share of its bin at that moment, so whatever else plays at the
// guitar's partials (voices, keys, cymbals) stays turned down with the rest, and the comb opens only while
// the guitar plays there. Outside the analyzed range each bin uses the range's share. Built off the audio
// thread; the filter only reads it.
struct HarmShareGrid {
    int64_t start = 0;            // source frame where the first analysis window starts
    int hop = 1024, window = 2048;
    int frames = 0, bins = 0;     // bin b = b x sample rate / window (the filter's own bins)
    std::vector<float> share;     // frames x bins, 0..1
    std::vector<float> mean;      // bins: the range's guitar share (power weighted)
};

struct Preset {
    const char* id;
    const char* label;
    double lowHz, highHz;
    const char* hint;
};
// Starting points only: they set the handles, the user tunes them by ear.
const std::array<Preset, 4>& Presets();
const Preset* FindPreset(const std::string& idOrLabel);

// Mask pieces, shared by the filter and the panel's display.
double BandWeight(double hz, double lowHz, double highHz, double edgeOct) noexcept;   // 0..1
// Band weight including the optional "Fuller tone" skirt (fuller = 0..1 blend; the filter glides it).
double KeepWeight(double hz, double lowHz, double highHz, double edgeOct, double fuller) noexcept;
double PanWeight(double pan, double lo, double hi) noexcept;                          // 0..1
inline constexpr double kPanEdge = 0.12;   // soft edge of the stereo window (pan units)
double OutsideGain(double amountDb, bool mute) noexcept;                              // linear

// Radix-2 complex FFT of a fixed size (tables built in the constructor).
class Fft {
public:
    explicit Fft(int n);
    int size() const { return m_n; }
    void forward(std::complex<float>* a) const noexcept { run(a, false); }
    void inverse(std::complex<float>* a) const noexcept { run(a, true); }   // unnormalized
private:
    void run(std::complex<float>* a, bool inv) const noexcept;
    int m_n;
    std::vector<int> m_rev;
    std::vector<std::complex<float>> m_tw;
};

// One automation point for scripted tests (--isolate-sweep): handles at source frame `at`.
struct SweepPoint {
    int64_t at = 0;
    double lowHz = 250, highHz = 3150, panLo = -1, panHi = 1;
};

class IsolateFilter final : public ISourceFilter {
public:
    static constexpr int kN = 2048;          // window (46 ms)
    static constexpr int kHop = 512;         // 11.6 ms
    static constexpr int kBins = kN / 2 + 1;

    IsolateFilter();

    // ---- UI thread (lock-free; the audio thread picks the values up per hop) ----
    void setParams(const Params& p);
    Params params() const;
    // Guitar stem for "Use the guitar stem" (null = none). stemFrame = pos - offset.
    void setGuitarStem(AudioDataPtr stem, int64_t offset);
    bool hasGuitarStem() const { return m_stem.load() != nullptr; }
    AudioDataPtr guitarStem() const { return m_stemHold[0]; }   // UI thread (measurements: --isolate-apply)
    int64_t guitarStemOffset() const { return m_stemOffset.load(); }
    // Keep harmonics weighted by the guitar share over time (null = the plain comb at harmDb).
    void setHarmShare(std::shared_ptr<const HarmShareGrid> grid);
    bool hasHarmShare() const { return m_harmGrid.load() != nullptr; }
    // Non-RT, nothing playing: jump the glides to the targets (a render starts fully engaged).
    void snap();
    // Testing aid: handle automation on the source timeline (empty = off). Not while playing.
    void setSweep(std::vector<SweepPoint> pts);
    // Measurement: apply the mask computed from the playing audio to THIS source's audio
    // instead (same STFT, same gains): "pushing a stem through the same processing".
    void setApplyTo(IAudioSource* other) { m_applyTo = other; }
    // True while the filter is processing (on, or still fading out).
    bool engaged() const noexcept { return m_engagedPub.load(std::memory_order_relaxed); }
    // Measurement (round 7): how long a setParams() took to reach the audio thread. Every setParams() gets a
    // sequence number; the audio thread notes the newest one it has picked up (at the next hop it computes)
    // and the time from that setParams() call to the pickup.
    uint64_t paramSeq() const noexcept { return m_setSeq.load(std::memory_order_relaxed); }
    uint64_t pickedSeq() const noexcept { return m_pickSeq.load(std::memory_order_acquire); }
    double pickupMs() const noexcept { return m_pickNs.load(std::memory_order_relaxed) * 1e-6; }
    int64_t pickupFrame() const noexcept { return m_pickFrame.load(std::memory_order_relaxed); }
    int64_t lastSetNs() const noexcept { return m_setNs.load(std::memory_order_relaxed); }   // steady_clock ns

    // ---- ISourceFilter (audio thread) ----
    size_t read(IAudioSource& src, int64_t pos, float* dst, size_t frames) noexcept override;
    void sourceChanged() noexcept override;

private:
    struct Spec {
        int64_t k = INT64_MIN;
        std::complex<float> z[kN];
    };
    struct OutFrame {
        int64_t k = INT64_MIN;
        float y[kN * kChannels];
    };
    struct Glide {
        double lo2 = 0, hi2 = 0, gain = 0, panLo = -1, panHi = 1, pan = 0, stem = 0, mix = 0, fuller = 0, inv = 0, smask = 0;
        double narrow = 0;   // round 10 iteration 2 (stemMask only)
        bool harm = false;   // the glided harmonic table is non-zero somewhere
    };
    static constexpr int kSpecRing = 8, kOutRing = 16;

    const OutFrame& outFrame(IAudioSource& src, int64_t k) noexcept;
    const Spec& spectrum(IAudioSource& src, Spec* ring, int64_t k) noexcept;
    void stemSpectrum(int64_t k, std::complex<float>* z) noexcept;
    const Spec& stemSpec(int64_t k) noexcept;    // round 10: the stem's spectra, cached like the mix's
    static void PanOf3(const Spec* fr[3], float* pl, float* pr, float* pan) noexcept;   // per bin, 3 frames x 3 bins
    void advanceGlide(int64_t k) noexcept;
    void readWindow(IAudioSource& src, int64_t start, float* buf) noexcept;
    void invalidate() noexcept;

    Fft m_fft;
    std::vector<float> m_win;                 // sqrt periodic Hann
    std::unique_ptr<Spec[]> m_spec;           // spectra of the playing audio
    std::unique_ptr<Spec[]> m_applySpec;      // spectra of setApplyTo()'s source
    std::unique_ptr<OutFrame[]> m_out;
    std::vector<float> m_buf;                 // kN stereo frames
    std::vector<std::complex<float>> m_work, m_stemZ;
    std::vector<float> m_gain, m_keep;        // per bin
    std::unique_ptr<Spec[]> m_stemSpec;       // round 10: spectra of the guitar stem (stemMask)
    const AudioData* m_stemRingFor = nullptr; // audio thread: the stem (and offset) m_stemSpec holds
    int64_t m_stemRingOff = 0;
    std::vector<float> m_share, m_panMix, m_panStem, m_tmpL, m_tmpR;   // per bin (stemMask)

    // targets (UI thread)
    std::atomic<bool> m_on{false}, m_mute{false}, m_panOn{false}, m_useStem{false}, m_fuller{false}, m_removed{false}, m_stemMask{false};
    std::atomic<uint64_t> m_setSeq{0}, m_pickSeq{0};
    std::atomic<int64_t> m_setNs{0}, m_pickNs{0}, m_pickFrame{0};
    uint64_t m_seenSeq = 0;                   // audio thread
    std::atomic<double> m_lowHz{250}, m_highHz{3150}, m_amountDb{-40}, m_panLo{-1}, m_panHi{1}, m_edgeOct{1.0 / 6.0};
    std::atomic<const AudioData*> m_stem{nullptr};
    std::atomic<int64_t> m_stemOffset{0};
    AudioDataPtr m_stemHold[2];
    std::atomic<bool> m_snap{false};
    // Keep harmonics: per-bin target (level x comb, 0 when off) written by the UI thread, glided per
    // bin on the audio thread (relaxed atomics: a hop that sees half an update just glides through it).
    std::unique_ptr<std::atomic<float>[]> m_harmTarget;
    std::vector<float> m_harmG;
    std::vector<int> m_harmNotes;             // UI thread (params())
    bool m_harmOn = false;
    double m_harmDb = -18.0;
    std::atomic<bool> m_harmAny{false};       // any target > 0 (else the glided table is skipped once at 0)
    std::atomic<const HarmShareGrid*> m_harmGrid{nullptr};
    std::shared_ptr<const HarmShareGrid> m_harmGridHold[2];   // the current and the previous grid stay alive

    // audio-thread state
    Glide m_g;
    bool m_active = false;                    // last read() went through the STFT path
    int m_zeroFrames = 0;                     // consecutive frames computed at mix 0 while off
    int64_t m_rampStartK = INT64_MIN;         // frames before this one (covering the switch-on point) stay dry
    int64_t m_lastK = INT64_MIN;
    std::atomic<bool> m_engagedPub{false};
    std::vector<SweepPoint> m_sweep;
    IAudioSource* m_applyTo = nullptr;
};

// Offline measurement helper: the mask computed from `mix` applied to `other` (both on
// the same timeline), whole file, glides snapped. Returns interleaved stereo. Round 10: with p.stemMask the
// guitar stem (stem frame = pos - stemOffset) gives each bin's share, as in playback.
std::vector<float> ApplyMaskOffline(const Params& p, const AudioDataPtr& mix, const AudioDataPtr& other,
                                    std::shared_ptr<const HarmShareGrid> harmShare = nullptr,
                                    AudioDataPtr stem = nullptr, int64_t stemOffset = 0);

// Round 11 iteration 2 ("iso-trim"): the share of the guitar STEM a region keeps (dB of the stem's power over source frames
// [a, b)), measured by running this filter with p's region and its stem mask over the mix and pushing the stem itself through
// that mask (setApplyTo), as playback treats the stem. What the stem state's readout says. Not real-time (a 25 s loop takes a
// fraction of a second); `cancel` stops it early (returns false).
bool MeasureStemKept(const Params& p, const AudioDataPtr& mix, const AudioDataPtr& stem, int64_t stemOffset, int64_t a, int64_t b,
                     double& keptDb, std::shared_ptr<const HarmShareGrid> harmShare = nullptr, const std::atomic<bool>* cancel = nullptr);

// The same measurement off the UI thread (one worker): get() returns the value for exactly this job once it is measured,
// else starts measuring it (a newer job cancels the one running) and returns false; serial() bumps when a value lands.
class StemKeepMeter {
public:
    struct Job {
        Params p;
        AudioDataPtr mix, stem;
        int64_t offset = 0, a = 0, b = 0;
        std::shared_ptr<const HarmShareGrid> harm;
    };
    StemKeepMeter() = default;
    ~StemKeepMeter();
    StemKeepMeter(const StemKeepMeter&) = delete;
    StemKeepMeter& operator=(const StemKeepMeter&) = delete;
    bool get(const Job& j, double& keptDb);
    bool measureNow(const Job& j, double& keptDb);   // blocking (automation, reports)
    uint64_t serial() const { return m_serial.load(); }
    static bool Same(const Job& x, const Job& y);
private:
    void run();
    std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_thread;
    bool m_quit = false, m_haveWant = false, m_haveDone = false, m_doneOk = false, m_running = false;
    Job m_want, m_done, m_run;
    double m_doneDb = 0;
    std::atomic<bool> m_cancel{false};
    std::atomic<uint64_t> m_serial{0};
};

} // namespace rm::isolate
