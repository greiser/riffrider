#pragma once
// File decoding to the engine format (f32 stereo @ 44.1 kHz). Owned by: app shell.
//
// miniaudio decodes WAV/MP3/FLAC natively. Anything else (OGG, M4A/AAC, OPUS,
// AIFF, WMA, video containers...) is transcoded by the `ffmpeg` executable
// (FindFfmpeg in app/Env.h: $RIFFRIDER_FFMPEG, next to the app, or on PATH)
// into a temp WAV, then decoded.
#include "audio/AudioTypes.h"

#include <string>

namespace rm {

struct DecodeResult {
    AudioDataPtr audio;      // null on failure
    std::string error;       // human-readable reason on failure
    bool usedFfmpeg = false;
};

// Blocking. `pathUtf8` is a UTF-8 path. Safe to call from a worker thread.
DecodeResult DecodeAudioFile(const std::string& pathUtf8);

// Write interleaved stereo float frames as a 16-bit or float WAV. Returns false on error.
bool WriteWavFile(const std::string& pathUtf8, const float* interleaved, int64_t frames,
                  int sampleRate = kEngineSampleRate, int channels = kChannels, bool asFloat = false);

} // namespace rm
