#pragma once
// "Fit to the solo": sets the Low / High handles from the current loop or selection. Owned by: isolate piece.
//
// The kept band is still a plain frequency band of the mix (the filter does not change); this only
// decides where the handles go. Where a single band keeps the most guitar against the rest depends
// on the song (distorted leads: often a few semitones around 2-2.5 kHz; acoustic parts: their low
// body; a riff: a note band around 900 Hz), and the mix alone cannot tell which instrument is which.
// So the fit listens for the guitar first:
//
//   1. the song's guitar stem when it is already split (instant), else
//   2. "guitar finder": the separation network run on at most one 13.4 s chunk around the loop
//      (worker thread, below-normal priority, about 20 s on a laptop CPU; cancelable), else
//   3. (no separation model on this computer) a spectrum-only guess: the note band whose level is
//      steadiest over the loop.
//
// From the guitar estimate and the rest (mix - guitar) it takes the long-term power per STFT bin
// (the filter's own 2048-point analysis) and searches every band on the semitone grid (note to note,
// up to three octaves wide) with the panel's own mask (edges, rest level, Fuller tone): it keeps the
// band with the most guitar-to-rest, but among the bands within kToneToleranceDb of that best one it
// takes the one that keeps the most guitar (wider: less thin), so the result keeps tone.
//
// It also lists the notes the loop plays (harmonic salience of the guitar estimate, or the mix), for
// the panel's "notes in the band" readout.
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

inline constexpr double kToneToleranceDb = 1.0;   // guitar-to-rest traded for a wider (fuller) band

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
};

struct FitResult {
    bool ok = false;
    double lowHz = 0, highHz = 0;
    double estGainDb = 0;          // estimated guitar-to-rest over the plain mix (dB)
    double estKeepDb = 0;          // estimated guitar kept (dB)
    std::string source;            // "guitar stem", "guitar finder", "spectrum"
    std::string detail;            // why a fallback was used, or the analysis time
    int64_t a = 0, b = 0;          // range the handles were fitted to (source frames)
    int64_t wa = 0, wb = 0;        // audio the separation analyzed
    double seconds = 0;            // wall time
    std::vector<LoopNote> notes;   // notes of the loop (strongest first)
    std::shared_ptr<const FitSpectra> spectra;
};

// Building blocks (also used by the self-test).
FitSpectra MeasureSpectra(const AudioData& mix, const float* guitar, int64_t guitarFrames, int64_t guitarOffset, int64_t a, int64_t b);
FitResult FitFromSpectra(const FitSpectra& s, const Params& p, double toleranceDb = kToneToleranceDb);
FitResult FitFromMixOnly(const AudioData& mix, int64_t a, int64_t b, const Params& p);
std::vector<LoopNote> FindLoopNotes(const float* interleaved, int64_t frames, int64_t a, int64_t b);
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
    bool allowFinder = true;        // may run the separation network when there is no stem
};

// Blocking: what the worker runs (also the CLI). progress 0..1, stage text via the callback.
FitResult RunFit(const FitRequest& r, std::atomic<double>& progress, const std::atomic<bool>& cancel,
                 const std::function<void(const std::string&)>& stage);

// UI-thread front end of RunFit with a worker thread. Keeps the last analysis, so fitting the same
// range again (or after changing the rest level / Fuller tone) is instant.
class SoloFinder {
public:
    SoloFinder() = default;
    ~SoloFinder();
    void start(const FitRequest& r);    // a stem or a cached analysis finishes at once (poll())
    void cancel();
    bool running() const { return m_running; }
    double progress() const { return m_progress.load(); }
    std::string stage() const;
    bool poll(FitResult& out);          // true once when a started fit finished (also on cancel: ok = false)
    // Testing / automation: start() + wait until done.
    FitResult runBlocking(const FitRequest& r);

private:
    void join();
    bool fromCache(const FitRequest& r, FitResult& out) const;

    std::thread m_worker;
    bool m_running = false;
    std::atomic<bool> m_cancel{false}, m_done{false};
    std::atomic<double> m_progress{0.0};
    mutable std::mutex m_mutex;
    std::string m_stage;
    FitResult m_result;
    bool m_hasResult = false;
    // cache of the last analysis
    const AudioData* m_cacheMix = nullptr;
    int64_t m_cacheA = -1, m_cacheB = -1;
    bool m_cacheStem = false;
    FitResult m_cache;
};

} // namespace rm::isolate
