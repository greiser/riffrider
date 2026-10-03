#pragma once
// Spectrogram for the waveform view's spectral display. Owned by: waveform piece.
//
// Log-frequency (48 bins per octave, A0 27.5 Hz .. 20 kHz) multi-resolution
// STFT of the mono fold: a 4096-point FFT below ~220 Hz (separates the low
// strings' semitones), 2048 in the middle and 1024 above ~2 kHz (sharp pick
// attacks), cross-faded per bin. Hann windows, magnitudes in dBFS (a full-scale
// sine reads 0 dB), stored as one byte per bin (0.5 dB steps).
//
// The whole song is analysed once on background threads at a 256-frame hop
// (5.8 ms) into a mean pyramid, so any zoomed-out column is O(1) cells. When a
// view column is narrower than the hop, columns() runs the STFT directly at
// the view's own resolution (hop down to 32 frames), so deep zoom stays sharp.
#include "audio/AudioTypes.h"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace rm {

class Spectrogram {
public:
    static constexpr int kHop = 256;
    static constexpr int kBinsPerOctave = 48;
    static constexpr double kFMin = 27.5;
    static constexpr double kFMax = 20000.0;

    Spectrogram();
    ~Spectrogram();

    // Starts analysing `audio` in the background (cancels any running job).
    void start(const AudioDataPtr& audio);
    void clear();
    // Same song, edited (edit piece; UI thread, returns at once): a background patch moves the
    // analysis of unchanged runs with the audio and analyzes only the changed cells (a long changed
    // range keeps its old look for a moment), then an exact pass follows when the patch had to
    // approximate. adoptPending() swaps results in. Edits during the first analysis are patched
    // onto it when it lands.
    void applyEdit(const AudioDataPtr& audio, const std::vector<AudioKeep>& keep);
    // UI thread: takes a finished background pass. True = new data (repaint).
    bool adoptPending();
    // Nothing pending: the shown analysis is exact and belongs to the latest audio.
    bool settled() const;
    bool refining() const { return !settled(); }
    double lastEditMs() const { return m_editMs; }      // UI-thread cost of applyEdit
    double lastPatchMs() const { return m_patchMs; }    // background patch of the last edit
    bool ready() const { return m_ready.load(); }
    float progress() const { return m_progress.load(); }
    // Blocks until the analysis is done (or timeoutSec passes). True = ready.
    bool wait(double timeoutSec);
    double buildMs() const { return m_buildMs; }
    // Bumps whenever new analysis data becomes ready (cache key).
    int generation() const { return m_gen.load(); }

    int bins() const { return m_bins; }
    static double BinFreq(double bin) { return kFMin * std::exp2(bin / kBinsPerOctave); }
    static double FreqBin(double f) { return std::log2(f / kFMin) * kBinsPerOctave; }
    // Byte <-> dBFS.
    static double ByteToDb(int v) { return v * 0.5 - 120.0; }
    // Display range (dBFS) chosen from this song's level distribution.
    double displayLoDb() const { return m_loDb; }
    double displayHiDb() const { return m_hiDb; }
    // Per-bin display offset in bytes (0.5 dB units): partial whitening, see run().
    const std::vector<float>& binOffsets() const { return m_offset; }

    struct ColumnStats { double ms = 0; bool detail = false; int ffts = 0; };
    // Fills out[x * bins() + b] (bytes) for `width` columns starting at frame
    // viewStart, framesPerPixel apart. UI thread only (uses the shared pool).
    ColumnStats columns(double viewStart, double framesPerPixel, int width, std::vector<uint8_t>& out) const;

    struct Analyzer;

private:
    void run(AudioDataPtr audio, std::shared_ptr<std::atomic<bool>> cancel, bool refine);
    void launchPatch();
    void patch(AudioDataPtr audio, std::vector<AudioKeep> keep, std::shared_ptr<std::atomic<bool>> cancel);
    void joinWorker();

    int m_bins = 0;
    AudioDataPtr m_audio;
    std::vector<float> m_mono;                       // mono fold (L+R)/2
    // pyramid: level 0 = one cell per kHop frames; each level merges 2 (max)
    std::vector<std::vector<uint8_t>> m_levels;      // [level][cell * bins + b]
    std::vector<int64_t> m_levelCells;
    std::unique_ptr<Analyzer> m_an;
    std::thread m_worker;
    std::shared_ptr<std::atomic<bool>> m_cancel;
    std::atomic<bool> m_ready{false};
    std::atomic<float> m_progress{0.f};
    std::atomic<int> m_gen{0};
    double m_buildMs = 0;
    double m_loDb = -96, m_hiDb = -12;
    std::vector<float> m_offset;                     // per-bin display offset (bytes), see run()
    // background exact pass after an edit (applyEdit): the worker fills m_pending, the UI thread adopts it
    struct Result;
    mutable std::mutex m_pendMutex;
    std::unique_ptr<Result> m_pending;
    std::atomic<bool> m_busy{false};                 // a worker (analysis, patch, exact pass) is running
    AudioDataPtr m_trackAudio;                       // the latest edited audio (m_audio: what is shown)
    std::vector<AudioKeep> m_trackKeep;              // its unchanged runs relative to m_audio
    double m_editMs = 0;
    std::atomic<double> m_patchMs{0};
    // last detail STFT frames (UI thread only): reused by the next columns() call
    struct Detail { double hop = 0; int64_t i0 = 0; int n = 0; std::vector<uint8_t> data; int gen = -1; };
    mutable Detail m_detail;
};

} // namespace rm
