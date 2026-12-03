#pragma once
// Focus (round 13, "focus-any"; called Isolate before): keep a box of the sound, a frequency band optionally narrowed by
// stereo position, as a source-domain STFT mask. Owned by: isolate piece.
//
// What it does: every time-frequency bin of the playing audio gets a real gain
//   g + (1 - g) * band(f) * pan(p)
// where band(f) is 1 between the Low and High edges (raised-cosine edges,
// 1/6 octave by default; outside the band when the box has a stereo range, round 14), pan(p) is 1 inside the optional stereo window (p = the
// bin's stereo position, -1 = left .. +1 = right; off = 1 everywhere) and g is the
// "rest" level (0 to -60 dB, or mute). Both channels get the same gain, so the
// stereo image inside the box is untouched. Nothing inside the box is ever
// removed: there is no inverse / karaoke mode (Hear removed is a listening check).
//
// Listening through a separated part (round 13: any of the song's stems, the player's choice; round 15: or the sum of
// several, summed here as they are read (iteration 2; the panel gives every part once, setPartStems, and Params::parts
// chooses); Params::useStem): inside the box that part plays instead of the mix, so the rest of the mix inside the
// box is turned down too: out = g' * mix + (1 - g') * box * part, where part = the stem, never more than 1.5 x the mix in a
// bin (per channel: x min(1, 1.5 / a), a = |stem| / |mix|; round 13 iteration 2: it plays the app's own stem, correlation
// > 0.99, instead of a stem "cleaned" by its share of the mix) and g' = the Rest level under the PART's own loudness
// (g x the part's RMS / the mix's RMS, at most g): the rest stays under what the player listens to, also for a quiet part.
// The box's stereo window then weighs each bin by the PART's own stereo position. The player chooses the part; nothing
// here picks one.
//
// Where it sits (round 13 iteration 2): while the song plays on a device, the box is applied AFTER the render-ahead FIFO
// and the time-stretcher, in the device callback (FocusStage, an IOutputStage holding a second IsolateFilter in the
// Output role): a tuning step is heard in the next callback instead of behind the FIFO (60 ms) and the stretcher
// (93 ms). The source-domain filter then only does what needs the song's own timeline: a chosen part (the part plus the
// rest at the Rest level, out = part + g x (mix - part)), which the output stage's box then narrows. Renders
// (renderOffline) and the direct path have no output stage: there this filter does everything, exactly as before.
//
// The source-domain filter sits between the source and the reader (ISourceFilter), i.e. before
// the loop wrap and the time-stretcher, so loops, any speed, count-in, stems and
// edited audio all work unchanged. It is random access on the source timeline:
// the output at frame p is a function of the source around p (a 2048-frame
// window centered on each 512-frame hop, read ahead from the source), so it adds
// NO latency and no state that a seek or loop jump could break. Parameter changes
// glide per hop (about 17 ms), on/off cross-fades the same way: no clicks or zipper
// noise when the box moves during playback.
//
// Real-time safety: all buffers are allocated in the constructor; read() does no
// allocation, takes no locks and logs nothing. Cost: one 2048-point complex FFT
// + inverse per 512 source frames (two more with the pan window, for its 3-frame
// stereo estimate; one more with a part, three with a part and the pan window).
//
// Off = bit-identical: while switched off (and after the fade-out has fully
// played), read() is exactly src.read().
#include "audio/AudioSource.h"
#include "audio/AudioTypes.h"
#include "audio/Processors.h"

#include <array>
#include <atomic>
#include <complex>
#include <memory>
#include <string>
#include <vector>

namespace rm::isolate {

inline constexpr double kMinHz = 20.0, kMaxHz = 20000.0;
inline constexpr double kMinAmountDb = -60.0;   // below this the slider reads "Mute"

struct Params {
    bool on = false;
    // Round 13: the box starts as the whole range (20 Hz - 20 kHz, the whole stereo width): Focus passes everything until
    // the player draws or types a box. No range is ever chosen for the player.
    double lowHz = kMinHz, highHz = kMaxHz;
    double amountDb = -40.0;      // level of everything outside the box (kMinAmountDb..0): "Rest"
    bool mute = false;            // outside the box fully silent
    bool panOn = false;           // narrow by stereo position
    double panLo = -1.0, panHi = 1.0;
    bool useStem = false;         // inside the box: the chosen parts' stems instead of the mix (set by the panel from `parts`)
    // Round 15: what the box listens through, the player's choice: 0 = the mix, else a set of separated parts, bit
    // PartBit(n) for kParts[n - 1] (round 13 had one part; several ticked together play their sum, e.g. piano + other
    // for keys the split put in both).
    int parts = 0;
    double edgeOct = 1.0 / 6.0;   // width of each band edge (octaves)
    bool fuller = false;          // "Fuller tone": an octave either side of the band kept at kFullerDb
    // "Keep octaves" (round 13, replaces round 6's Keep harmonics that followed a guessed guitar): the player's own band
    // one, two and three octaves up (where its notes' octave overtones are) also plays, at harmDb. No notes are guessed.
    bool harmonics = false;
    double harmDb = -12.0;
    // "Hear what's removed" (round 7, a listening check while choosing the box, never saved): the
    // complement for a moment, i.e. everything outside the box at full level and the box itself
    // turned down by the rest level, so the player hears whether any of the sound is still outside it.
    bool removed = false;
};

// Round 13: the separated parts a box can listen through (the stem names the separation writes), in the order the choice
// shows them. Which exist depends on the song's stems.
inline constexpr std::array<const char*, 6> kParts{"guitar", "bass", "drums", "vocals", "piano", "other"};
const char* PartLabel(int part);   // "Mix", "Guitar", "Bass", ... (0 = Mix)
int PartIndex(const std::string& name);   // "mix" / "" -> 0, "guitar" -> 1, ...; -1 = unknown
// Round 15: a set of parts (Params::parts).
inline constexpr int PartBit(int part) { return part > 0 && part <= int(kParts.size()) ? 1 << (part - 1) : 0; }
inline constexpr int kAllParts = (1 << int(kParts.size())) - 1;
int PartCount(int parts);
int SinglePart(int parts);                 // the part number when exactly one is in the set, else 0
std::string PartsLabel(int parts);         // "Mix", "Bass", "Piano + Other"
std::string PartsName(int parts);          // "mix", "bass", "piano+other" (what ParseParts reads)
int ParseParts(const std::string& names);  // "mix" -> 0, "bass", "piano+other" (also ' / & or space between); -1 = unknown

// "Fuller tone": a narrow band sounds thin because the notes' body and overtones outside it are
// turned down with the rest. This keeps a soft skirt of one octave either side of the band at
// kFullerDb (never above the band itself).
inline constexpr double kFullerDb = -24.0;
inline constexpr double kFullerOct = 1.0;           // skirt reach either side of the band
inline constexpr double kFullerEdgeOct = 1.0 / 3.0;
inline constexpr int kOctavesUp = 3;                // "Keep octaves": the band 1, 2 and 3 octaves up

// Mask pieces, shared by the filter and the panel's display.
// outside: 0 = each soft edge centered on the band's edge, 1 = wholly outside the band (round 14: a box with a stereo range)
double BandWeight(double hz, double lowHz, double highHz, double edgeOct, double outside = 0.0) noexcept;   // 0..1
// Band weight including the optional "Fuller tone" skirt (fuller = 0..1 blend; the filter glides it).
double KeepWeight(double hz, double lowHz, double highHz, double edgeOct, double fuller, double outside = 0.0) noexcept;
// "Keep octaves": the band's copies 1..kOctavesUp octaves up (0..1, the max of them).
double OctaveWeight(double hz, double lowHz, double highHz, double edgeOct, double outside = 0.0) noexcept;
double PanWeight(double pan, double lo, double hi) noexcept;                          // 0..1
// Round 13 iteration 3: the stereo range the player sets passes in full; the soft edge (0.08) lies outside it (it was 0.12
// centered on each edge, which took up to 0.12 of a narrow range: a 0.15-wide range kept little of a centered bass).
inline constexpr double kPanEdge = 0.08;   // soft edge of the stereo window (pan units), outside the range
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

// One automation point for scripted tests (--isolate-sweep): the box at source frame `at`.
struct SweepPoint {
    int64_t at = 0;
    double lowHz = 250, highHz = 3150, panLo = -1, panHi = 1;
};

class FocusStage;

// Source: the filter the engine runs before the stretcher (it owns the output stage, liveStage()). Output: the copy inside
// FocusStage, run on the played stream: no glide (a change is crossfaded by the stage in the callback that hears it) and
// no switch-on hold.
enum class FilterRole { Source, Output };

class IsolateFilter final : public ISourceFilter {
public:
    static constexpr int kN = 2048;          // window (46 ms)
    static constexpr int kHop = 512;         // 11.6 ms
    static constexpr int kBins = kN / 2 + 1;

    explicit IsolateFilter(FilterRole role = FilterRole::Source);
    ~IsolateFilter() override;

    // The output stage (Source role; null in the Output role). setParams() / snap() reach it too.
    std::shared_ptr<FocusStage> liveStage() const { return m_stage; }

    // ---- UI thread (lock-free; the audio thread picks the values up per hop) ----
    void setParams(const Params& p);
    Params params() const;
    // The parts a box listens through (Params::useStem). Round 15 iteration 2: the filter holds every separated part of
    // the song (slot n - 1 for kParts[n - 1], null = not there) and plays the sum of the ones in Params::parts, summed as
    // it reads them (a few additions per frame), so ticking a part is a parameter change like any other: picked up at
    // the next hop, nothing built on the UI thread (iteration 1 summed the stems there: 78-109 ms per switch). stemFrame =
    // pos - offset. level: the chosen set's PartLevel (the panel's PartsLevel).
    using PartStems = std::array<AudioDataPtr, kParts.size()>;
    void setPartStems(const PartStems& stems, int64_t offset, double level);
    // One given stem plays inside the box whatever Params::parts says (measurements, renders of a ready-made sum).
    void setPartStem(AudioDataPtr stem, int64_t offset, double level = 1.0);   // level: PartLevel() of the stem
    void setPartLevel(double level);
    bool hasPartStem() const;                 // a part (of the chosen set) is there to play
    AudioDataPtr partStem() const { return m_stemHold[0][kParts.size()]; }   // the one given stem (setPartStem), else null
    const AudioData* partSlot(int part) const { return part > 0 && part <= int(kParts.size()) ? m_stem[size_t(part - 1)].load() : nullptr; }
    int64_t partStemOffset() const { return m_stemOffset.load(); }
    // Non-RT, nothing playing: jump the glides to the targets (a render starts fully engaged).
    void snap();
    // Testing aid: box automation on the source timeline (empty = off). Not while playing.
    void setSweep(std::vector<SweepPoint> pts);
    // Measurement: apply the mask computed from the playing audio to THIS source's audio
    // instead (same STFT, same gains): "pushing a stem through the same processing". With a part (useStem) the part's
    // share of each bin is the complex ratio part / mix, so the outputs for sources that sum to the mix sum to the output.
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
    // Rendered ahead for the output stage: only a chosen part is applied here (the box is the stage's).
    void setOutputStageActive(bool on) noexcept override;

    // ---- Output role (FocusStage, audio thread) ----
    bool idle() const noexcept { return !m_active && !m_on.load(std::memory_order_relaxed); }   // passing the stream through
    bool onTarget() const noexcept { return m_on.load(std::memory_order_relaxed); }
    void forgetFrom(int64_t frame) noexcept;     // drop computed frames that reach `frame` or later (recomputed on demand)
    void forgetBeyond(int64_t frame) noexcept;   // drop spectra / frames that read audio at `frame` or later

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
        double lo2 = 0, hi2 = 0, gain = 0, panLo = -1, panHi = 1, pan = 0, stem = 0, mix = 0, fuller = 0, inv = 0, harm = 0;
    };
    static constexpr int kSpecRing = 8, kOutRing = 16;

    const OutFrame& outFrame(IAudioSource& src, int64_t k) noexcept;
    const Spec& spectrum(IAudioSource& src, Spec* ring, int64_t k) noexcept;
    void stemSpectrum(int64_t k, int mask, std::complex<float>* z) noexcept;
    const Spec& stemSpec(int64_t k) noexcept;    // the part's spectra, cached like the mix's
    static void PanOf3(const Spec* fr[3], float* pl, float* pr, float* pan) noexcept;   // per bin, 3 frames x 3 bins
    void advanceGlide(int64_t k) noexcept;
    void readWindow(IAudioSource& src, int64_t start, float* buf) noexcept;
    void invalidate() noexcept;
    bool effectiveOn() const noexcept;           // m_on, reduced to "a part is chosen" while the output stage has the box

    const FilterRole m_role;
    std::shared_ptr<FocusStage> m_stage;          // Source role: the output stage
    bool m_stageMode = false;                     // graph thread: this chunk goes through the output stage
    Fft m_fft;
    std::vector<float> m_win;                 // sqrt periodic Hann
    std::unique_ptr<Spec[]> m_spec;           // spectra of the playing audio
    std::unique_ptr<Spec[]> m_applySpec;      // spectra of setApplyTo()'s source
    std::unique_ptr<Spec[]> m_stemSpec;       // spectra of the part's stem
    std::unique_ptr<OutFrame[]> m_out;
    std::vector<float> m_buf;                 // kN stereo frames
    std::vector<std::complex<float>> m_work;
    std::vector<float> m_gain, m_keep;        // per bin
    uint32_t m_stemRingGen = 0;               // audio thread: the stems, set and offset m_stemSpec holds
    int m_stemRingMask = -1;
    int64_t m_stemRingOff = 0;
    bool partReady(int mask) const noexcept;  // the given stem, or a stem of the set, is there
    std::vector<float> m_panPart, m_tmpL, m_tmpR;   // per bin (a part's own stereo position)

    // targets (UI thread)
    std::atomic<bool> m_on{false}, m_mute{false}, m_panOn{false}, m_useStem{false}, m_fuller{false}, m_removed{false}, m_harm{false};
    std::atomic<uint64_t> m_setSeq{0}, m_pickSeq{0};
    std::atomic<int64_t> m_setNs{0}, m_pickNs{0}, m_pickFrame{0};
    uint64_t m_seenSeq = 0;                   // audio thread
    std::atomic<double> m_lowHz{kMinHz}, m_highHz{kMaxHz}, m_amountDb{-40}, m_panLo{-1}, m_panHi{1}, m_edgeOct{1.0 / 6.0}, m_harmDb{-12.0};
    std::atomic<int> m_part{0};
    // slots 0..5: the song's parts (kParts order); slot 6: one given stem (setPartStem), which wins when set
    static constexpr size_t kSlots = kParts.size() + 1;
    std::array<std::atomic<const AudioData*>, kSlots> m_stem{};
    std::atomic<uint32_t> m_stemGen{0};
    std::atomic<int64_t> m_stemOffset{0};
    std::atomic<double> m_partLevel{1.0};
    std::array<AudioDataPtr, kSlots> m_stemHold[2];   // the stems given now and the ones before (alive one change longer)
    std::atomic<bool> m_snap{false};

    // audio-thread state
    Glide m_g;
    bool m_active = false;                    // last read() went through the STFT path
    int m_zeroFrames = 0;                     // consecutive frames computed at mix 0 while off
    int64_t m_rampStartK = INT64_MIN;         // frames before this one (covering the switch-on point) stay dry
    int64_t m_lastK = INT64_MIN;
    int64_t m_maxK = INT64_MIN;               // Output role: the newest frame computed (its glides step once per new frame)
    bool m_recompute = false;                 // Output role: the frame being computed was computed before (the box changed)
    struct Saved { int64_t k = INT64_MIN; double gain = 0, stem = 0, inv = 0, mix = 0; };
    Saved m_saved[kOutRing];                  // Output role: each frame's own rest / removed / part / on glide
    std::atomic<bool> m_engagedPub{false};
    std::vector<SweepPoint> m_sweep;
    IAudioSource* m_applyTo = nullptr;
};

// A part's loudness under the mix: RMS(stem) / RMS(mix) over the frames they share (stem frame = mix frame - offset),
// clamped to [1e-6, 1]. The Rest level of a part is the Rest slider times this (UI thread; one pass over both).
double PartLevel(const AudioData& stem, int64_t offset, const AudioData& mix);
// Round 15 iteration 2: the level of any SUM of parts without building it. One pass over all of them (a worker thread)
// gives every pair's inner product; a set's level is then sqrt(sum over its pairs / mix energy), as PartLevel of the sum.
struct PartGram {
    std::array<std::array<double, kParts.size()>, kParts.size()> g{};
    double mix = 0.0;
    double level(int parts) const noexcept;   // PartLevel of the set's sum (1 when there is nothing to measure)
};
PartGram MeasurePartGram(const std::array<AudioDataPtr, kParts.size()>& stems, int64_t offset, const AudioData& mix);
// The share of the song's seconds (with sound in the mix) in which the part is no more than 60 dB under the mix: near 0 for a
// part the split found next to nothing for (a blip and digital silence around it; 0 when only one second has it). UI thread, one pass.
double PartPresence(const AudioData& stem, int64_t offset, const AudioData& mix);

// Offline measurement helper: the mask computed from `mix` applied to `other` (both on
// the same timeline), whole file, glides snapped. Returns interleaved stereo. With p.useStem the part's stem (stem frame =
// pos - stemOffset) plays inside the box, as in playback: the part's share of each bin is the complex ratio part / mix.
std::vector<float> ApplyMaskOffline(const Params& p, const AudioDataPtr& mix, const AudioDataPtr& other,
                                    AudioDataPtr stem = nullptr, int64_t stemOffset = 0);

} // namespace rm::isolate
