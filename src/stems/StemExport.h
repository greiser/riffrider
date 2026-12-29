#pragma once
// Stem export engine (no UI). Owned by: stems piece.
//
// Exports the selected stems of the loaded song, either one file per stem or combined into one
// file (a mixdown of the selected stems), over the whole song or the current loop, optionally
// through the practice speed / pitch (rendered offline by a private PlaybackEngine with the same
// Rubber Band stretcher configuration the user hears), as WAV 16 / 24-bit / 32-bit float, FLAC
// 16 / 24-bit (native encoder) or MP3 (ffmpeg, only when it is installed).
//
// Sample accuracy (speed 100 %, pitch 0):
//   * one file per stem, flat: the cached stem samples on the song's timeline (float WAV =
//     bit-exact; integer formats = round(x * 2^(bits-1)), clipped to the integer range).
//   * combined: the sum of the selected stems. For integer formats every stem is quantized
//     exactly as its own file would be and the integers are added, so a combined export equals
//     the sum of the per-stem exports of the same format exactly (no dither). For 32-bit float
//     the sum is formed in double precision and rounded once.
//   * range = loop: exactly loopB - loopA frames starting at loopA.
//   * "Apply mixer settings": stem volume and pan (balance law, as the mixer plays them); in a
//     combined file also mute / solo. Otherwise every stem is taken at unity ("flat").
#include "app/Env.h"
#include "audio/AudioTypes.h"
#include "stretch/TimeStretch.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rm {

class StemMixer;

enum class ExportFormat { Wav16, Wav24, Wav32f, Flac16, Flac24, Mp3 };

struct ExportFormatInfo {
    ExportFormat format;
    const char* id;        // CLI id: wav16 | wav24 | wav32f | flac16 | flac24 | mp3
    const char* label;     // UI label
    const char* ext;       // file extension without the dot
    int bits;              // 16 / 24 / 32 (float); MP3: 0
};
const std::vector<ExportFormatInfo>& ExportFormats();
const ExportFormatInfo& FormatInfo(ExportFormat f);
bool ParseExportFormat(const std::string& id, ExportFormat& out);

// ffmpeg for MP3: rm::FindFfmpeg() in app/Env.h (an absolute path; empty = not installed).

// What the mixer looked like when the export started (UI thread snapshot; the export runs on
// worker threads and never touches the live mixer).
struct StemMixSnapshot {
    std::vector<std::string> names;
    std::vector<AudioDataPtr> stems;
    std::vector<float> gainL, gainR;      // volume x pan (balance law), mute/solo NOT applied
    std::vector<bool> audible;            // after mute / solo
    int64_t offset = 0;                   // stemFrame = timelineFrame - offset
    int64_t length = 0;                   // timeline length (frames)
    int sampleRate = kEngineSampleRate;
    static StemMixSnapshot From(const StemMixer& m);
};

struct StemExportOptions {
    std::vector<int> stems;               // indices into the snapshot, in output order
    bool combined = false;                // false: one file per stem
    bool applyMix = false;                // honor volume / pan (and mute / solo when combined)
    int64_t start = 0, end = 0;           // timeline frames [start, end); end <= start = whole song
    bool rangeIsLoop = false;
    bool applySpeed = false;              // render through the stretcher at speed / pitch
    double speed = 1.0, pitch = 0.0;      // pitch in semitones (fractions = cents)
    StretchConfig stretch;
    ExportFormat format = ExportFormat::Wav24;
    int mp3Kbps = 320;
    bool avoidClip = false;               // lower a file that would clip (integer / MP3) just enough; float never clips
    std::string outDir;                   // UTF-8
    std::string baseName;                 // usually the song title
};

// "Guitar", "Guitar + Bass", "All stems", "No guitar" (everything but guitar), ...
std::string CombinedLabel(const StemMixSnapshot& s, const std::vector<int>& stems);
std::string StemLabel(const std::string& stem);
// File names (without directory) the export will write, before de-duplication.
std::vector<std::string> PlannedFileNames(const StemExportOptions& o, const StemMixSnapshot& s);
// File names made unique against files already in outDir ("name (2).wav").
std::vector<std::string> UniqueFileNames(const StemExportOptions& o, const StemMixSnapshot& s);
// Highest absolute sample over all files the export would write (before speed / pitch), 1.0 = full scale.
// Used by the dialog to warn before a combined file clips.
double PlannedPeak(const StemExportOptions& o, const StemMixSnapshot& s);

struct StemExportResult {
    bool ok = false;
    bool canceled = false;
    std::string error;
    std::vector<std::string> files;       // full UTF-8 paths written
    int64_t framesPerFile = 0;            // output length
    int64_t clippedSamples = 0;           // integer / MP3 overs that were clipped
    double gainDb = 0;                    // most gain reduction applied by avoidClip (0 = none)
    double seconds = 0;                   // wall time
};

class StemExportJob {
public:
    ~StemExportJob();
    // Starts the worker; false if one is already running.
    bool start(StemExportOptions o, StemMixSnapshot s);
    bool running() const { return m_running.load(); }
    bool finished() const { return m_finished.load(); }
    double progress() const { return m_progress.load(); }      // 0..1
    std::string stage() const;
    void cancel() { m_cancel = true; }
    const StemExportResult& result() const { return m_result; }  // valid once finished()
    void join();

    // Synchronous (CLI, tests): runs on the calling thread.
    static StemExportResult Run(const StemExportOptions& o, const StemMixSnapshot& s, std::atomic<double>* progress,
                                const std::atomic<bool>* cancel, std::function<void(const std::string&)> stage = {});

private:
    std::thread m_thread;
    std::atomic<bool> m_running{false}, m_finished{false}, m_cancel{false};
    std::atomic<double> m_progress{0};
    mutable std::mutex m_mutex;
    std::string m_stage;
    StemExportResult m_result;
};

// Low-level writer: interleaved stereo float -> file. Integer formats round x * 2^(bits-1) and clip
// (clipped samples counted in *clipped). Returns false with *err.
bool WriteExportFile(const std::string& pathUtf8, const float* interleaved, int64_t frames, int sampleRate,
                     ExportFormat f, int mp3Kbps, int64_t* clipped, std::string* err);

} // namespace rm
