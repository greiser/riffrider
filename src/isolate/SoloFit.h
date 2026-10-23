#pragma once
// "Fit to the solo": sets the Low / High handles from the current loop or selection. Owned by: isolate piece.
//
// The kept band is still a plain frequency band of the mix (the filter does not change); this only
// decides where the handles go. Where a single band keeps the most guitar against the rest depends
// on the song (distorted leads: often a few semitones around 2-2.5 kHz, on the notes' overtones;
// acoustic parts: their low body; a riff: a note band around 900 Hz), and the mix alone cannot tell
// which instrument is which. So the fit listens for the guitar:
//
//   1. the song's guitar stem when it is already split (instant), else
//   2. the quick guitar listener: the separation network's 2 s graph (bs_roformer_sw.listen.cpu.onnx,
//      same weights as the stems split) run on up to kMaxListen 2 s pieces spread over the loop, on a
//      worker thread at below-normal priority. It is progressive: a first guess from the spectrum at
//      once (stereo spread of the loop), then the handles move after every piece (about 3 s for the
//      first, 2.5 s each after that on a laptop CPU). While the Isolate panel is open with a loop or
//      selection, the panel starts it in the background (prefetch), so the click is usually instant.
//   3. no separation model on this computer: the spectrum-only guess alone (weaker; see the eval).
//
// From the guitar estimate and the rest (mix - guitar) it takes the long-term power per STFT bin
// (the filter's own 2048-point analysis) and scores every band on the semitone grid (note to note,
// up to three octaves wide) with the panel's own mask (edges, rest level, Fuller tone): among the bands
// within kGainSlackDb of the most isolating one it takes the best mix of isolation, guitar kept and
// SI-SDR, so of two bands with nearly the same isolation it takes the one that keeps more of the
// guitar (less thin).
//
// It also lists the notes the loop plays (harmonic salience of the guitar estimate, or the mix), for
// the panel's "notes in the band" readout, "Keep harmonics" and "Lead line range".
#include "audio/AudioTypes.h"
#include "isolate/IsolateFilter.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rm::isolate {

// Band choice: among the bands within kGainSlackDb of the most isolating one, the highest
// guitar-to-rest + kKeepWeight x guitar kept + kSdrWeight x SI-SDR (all dB, estimated).
inline constexpr double kGainSlackDb = 2.0;
inline constexpr double kKeepWeight = 0.5;
inline constexpr double kSdrWeight = 0.5;
inline constexpr int kMaxListen = 6;          // 2 s pieces the quick listener analyzes per fit
// Spectrum-only fit: the band choice slack (a rougher guitar estimate than the listener's) and the
// smallest share of the loop's power that must look "wide" (two takes / a stereo spread) before the
// stereo proxy is trusted; below it (a mono mix) the steadiest note band is used.
inline constexpr int kHighMidi = 119;                  // B8 (7.9 kHz): highest handle a fit uses
inline constexpr double kMixOnlySlackDb = 0.5;
inline constexpr double kProxySlackDb = 1.0;           // the stereo-coherence proxy (FitFromStereoProxy)
// Above ~2.5 kHz the stereo proxy mostly finds cymbals and reverb tails (wide, incoherent), not the
// guitar: the spectrum-only fit keeps its high handle at or below D#7 (2489 Hz).
inline constexpr int kMixOnlyHighMidi = 99;
inline constexpr double kMinWideShare = 0.015;
// The mix-only fit's guess is the learned guitar share (GuitarShare.h); its slack (kMixOnlySlackDb) and
// the stereo proxy's weight (none) were chosen on 147 dev windows of the eval songs OUTSIDE the eval
// excerpts (src/isolate/eval/results/share_train.md), not on the eval excerpts.
// "Played notes": the band holding a loop note (share >= kPlayedMinShare) that isolates best.
inline constexpr double kPlayedMinShare = 0.10;

double NoteHz(double midi);                        // A4 = 440 Hz
double MidiOf(double hz);                          // fractional MIDI note number
double SnapToNote(double hz);                      // nearest equal-tempered note frequency

struct LoopNote {
    int midi = 0;
    double share = 0;      // fraction of the analyzed frames where it sounds (0..1)
};

// Long-term power per bin (IsolateFilter::kBins) over the analyzed range.
struct FitSpectra {
    std::vector<double> guitar, rest, mix;
    bool hasGuitar = false;
    double sampleRate = 44100.0;
    // From the mix alone (no stem, no model): guitar / rest are the learned guitar share's estimate
    // (GuitarShare.h); FitFromSpectra then uses the mix-only band choice (kMixOnlySlackDb, kMixOnlyHighMidi).
    bool mixOnly = false;
};

struct FitResult {
    bool ok = false;
    double lowHz = 0, highHz = 0;
    double estGainDb = 0;          // estimated guitar-to-rest over the plain mix (dB)
    double estKeepDb = 0;          // estimated guitar kept (dB)
    double estSdrDb = 0;           // estimated SI-SDR of the result against the guitar (dB)
    std::string source;            // "guitar stem", "guitar listener", "spectrum"
    bool interim = false;          // a progressive step: more is coming
    int pieces = 0, piecesTotal = 0;   // listener pieces analyzed / planned
    double firstSeconds = 0;       // wall time to the first listener result
    std::string detail;            // why a fallback was used, or the analysis time
    int64_t a = 0, b = 0;          // range the handles were fitted to (source frames)
    int64_t wa = 0, wb = 0;        // audio the separation analyzed
    double seconds = 0;            // wall time
    std::vector<LoopNote> notes;   // notes of the loop (strongest first)
    double playedLowHz = 0, playedHighHz = 0;   // "Played notes": best band on the loop notes (0 = none)
    // Fit without a model: the learned guitar share per cell of the range, so "Keep harmonics" keeps the
    // kept notes' partials only where and when the guitar plays there (null otherwise: the plain comb).
    std::shared_ptr<const HarmShareGrid> harmShare;
    std::shared_ptr<const FitSpectra> spectra;
};

// Building blocks (also used by the self-test).
FitSpectra MeasureSpectra(const AudioData& mix, const float* guitar, int64_t guitarFrames, int64_t guitarOffset, int64_t a, int64_t b);
void AddSpectra(FitSpectra& acc, const FitSpectra& s);
FitResult FitFromSpectra(const FitSpectra& s, const Params& p, double keepWeight = kKeepWeight, double slackDb = kGainSlackDb,
                         int highMidi = kHighMidi);
// Spectrum only (no guitar estimate): a bin's power counts as guitar by how little the two channels
// agree there (1 - inter-channel coherence over ~0.2 s: double-tracked or widened guitars; voice, bass,
// kick and snare sit at one position); a mono mix falls back to the note band whose level is steadiest
// over the range.
// Since round 6 iteration 5 the guitar estimate is the learned guitar share of each spectrum cell
// (GuitarShare.h: small decision trees over mix features, compiled in, no model download) instead of
// the coherence proxy; the fit also lists the loop's notes from the mix masked by that share (`notes`)
// and the "Played notes" band (playedLowHz / playedHighHz).
FitResult FitFromMixOnly(const AudioData& mix, int64_t a, int64_t b, const Params& p);
// "Played notes": among the bands holding the fundamental of a loop note heard in at least
// kPlayedMinShare of the frames, the one the fit's own rule likes best (same estimate, same slack and
// weights). False when no note qualifies.
bool PlayedNotesBand(const FitSpectra& s, const std::vector<LoopNote>& notes, const Params& p, double& lowHz, double& highHz);
// The previous spectrum-only guess (stereo-coherence proxy alone; self-test and comparison).
FitResult FitFromStereoProxy(const AudioData& mix, int64_t a, int64_t b, const Params& p);
// Notes per analyzed frame, added up over several pieces.
struct NoteCounter {
    std::vector<int> count;
    int used = 0;
    void add(const float* interleaved, int64_t frames, int64_t a, int64_t b);
    std::vector<LoopNote> notes() const;
};
std::vector<LoopNote> FindLoopNotes(const float* interleaved, int64_t frames, int64_t a, int64_t b);
// "Lead line range": from the lowest to the highest note the loop plays often (share >= minShare).
bool LeadLineRange(const std::vector<LoopNote>& notes, double& lowHz, double& highHz, double minShare = 0.08);
// The notes whose fundamental or one of their overtones (2nd..6th) is inside the band ("kept notes").
std::vector<int> KeptNotes(const std::vector<LoopNote>& notes, double lowHz, double highHz);
// Notes of `notes` whose fundamental lies inside [lowHz, highHz], and those heard only through an
// overtone (2nd..6th harmonic) inside the band.
void NotesInBand(const std::vector<LoopNote>& notes, double lowHz, double highHz, std::vector<int>& fundamentals,
                 std::vector<int>& overtones);
std::string NoteLabel(int midi);                   // "D5", "F#3"

struct FitRequest {
    AudioDataPtr mix;               // the song (what plays)
    int64_t a = 0, b = 0;           // the loop / selection / window to fit
    AudioDataPtr guitar;            // the song's guitar stem when split (else null)
    int64_t guitarOffset = 0;       // stem frame = song frame - offset
    Params params;                  // mask settings the fit optimizes for (rest level, edges, Fuller tone)
    bool allowFinder = true;        // may run the quick guitar listener when there is no stem
    int maxPieces = kMaxListen;
};

// Blocking: what the worker runs (also the CLI). progress 0..1, stage text via the callback,
// progressive results (interim = true) via `step` (may be empty).
FitResult RunFit(const FitRequest& r, std::atomic<double>& progress, const std::atomic<bool>& cancel,
                 const std::function<void(const std::string&)>& stage,
                 const std::function<void(const FitResult&)>& step = {});
// The quick listener can run here (graph shipped, model prepared, runtime present).
bool ListenerAvailable();
// Frees the listener's network (kept loaded between fits) when it has been idle for `idleSeconds`.
void ReleaseIdleListener(double idleSeconds);

// UI-thread front end of RunFit with a worker thread. Keeps the last analysis, so fitting the same
// range again (or after changing the rest level / Fuller tone) is instant.
class SoloFinder {
public:
    SoloFinder() = default;
    ~SoloFinder();
    // A stem or a cached analysis finishes at once (poll()). prefetch: analyze only (the panel does
    // not apply it unless claim() turns it into a fit); the result is cached for the click.
    // Never waits for a previous run: that one is canceled and finishes its current piece on its own.
    void start(const FitRequest& r, bool prefetch = false);
    void cancel();                       // abandon the run (nothing more is reported)
    void stop() { if (m_run) m_run->cancel = true; }   // finish early: poll() reports what it has so far
    bool running() const { return m_run != nullptr; }
    bool prefetching() const { return m_run && m_run->prefetch; }
    bool sameRange(const FitRequest& r) const;   // the running analysis is for this range
    bool cached(const FitRequest& r) const;      // a finished analysis for this range
    void claim() { if (m_run) m_run->prefetch = false; }   // the user clicked Fit during a prefetch
    double progress() const { return m_run ? m_run->progress.load() : 1.0; }
    std::string stage() const;
    // True once when a started fit finished (also on cancel: ok = false); *prefetch: it was a prefetch
    // nobody claimed (cached, not to be applied).
    bool poll(FitResult& out, bool* prefetch = nullptr);
    bool pollStep(FitResult& out);      // the newest progressive result not yet taken
    // Testing / automation: start() + wait until done.
    FitResult runBlocking(const FitRequest& r);

private:
    struct Run {
        std::atomic<bool> cancel{false}, done{false}, prefetch{false};
        std::atomic<double> progress{0.0};
        std::mutex mutex;
        std::string stage = "Reading the spectrum";
        FitResult result, step;
        int stepSeq = 0, stepTaken = 0;
    };
    bool fromCache(const FitRequest& r, FitResult& out) const;
    void reap(bool all);                 // join finished (all: every) worker threads

    std::shared_ptr<Run> m_run;          // the current run (null when idle)
    std::vector<std::pair<std::thread, std::shared_ptr<Run>>> m_threads;
    // cache of the last analysis
    const AudioData* m_cacheMix = nullptr;
    int64_t m_cacheA = -1, m_cacheB = -1;
    bool m_cacheStem = false;
    bool m_cacheFinder = true;
    FitResult m_cache;
};

} // namespace rm::isolate
