#pragma once
// Core audio data types shared by every module. Owned by: app shell (foundation).
//
// Conventions (all modules):
//   * Engine format is 32-bit float, interleaved STEREO (kChannels = 2),
//     at kEngineSampleRate (44.1 kHz, same as Demucs output).
//   * Positions are int64 frame indices into the *source* timeline
//     (i.e. independent of playback speed).
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace rm {

inline constexpr int kChannels = 2;
inline constexpr int kEngineSampleRate = 44100;

// Immutable decoded audio. Shared via shared_ptr<const AudioData> between the
// UI (waveform), the engine (playback) and the stems module.
struct AudioData {
    int sampleRate = kEngineSampleRate;
    int channels = kChannels;          // always kChannels after decode
    std::vector<float> samples;        // interleaved, size = frames * channels
    std::string sourcePath;            // UTF-8 path it was decoded from (may be empty)

    int64_t frames() const { return channels ? int64_t(samples.size()) / channels : 0; }
    double durationSeconds() const { return sampleRate ? double(frames()) / sampleRate : 0.0; }
};
using AudioDataPtr = std::shared_ptr<const AudioData>;

// How edited audio relates to buffers / to the audio before the edit (edit piece), so
// consumers can update incrementally instead of re-analyzing a whole song:
//   AudioPiece  the edited audio is the concatenation of these frame ranges of buffers
//   AudioKeep   an unchanged run: new frames [newStart, newStart + len) equal the previous
//               audio's frames [oldStart, oldStart + len) sample for sample
struct AudioPiece {
    AudioDataPtr buf;
    int64_t off = 0, len = 0;
};
struct AudioKeep {
    int64_t newStart = 0, oldStart = 0, len = 0;
};

inline int64_t SecondsToFrames(double s, int sr = kEngineSampleRate) { return int64_t(s * sr + 0.5); }
inline double FramesToSeconds(int64_t f, int sr = kEngineSampleRate) { return double(f) / sr; }

} // namespace rm
