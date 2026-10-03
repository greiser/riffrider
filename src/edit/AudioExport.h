#pragma once
// Writing edited audio to disk: WAV (16 / 24-bit PCM, 32-bit float), FLAC
// (16 / 24-bit, native encoder: fixed predictors + partitioned Rice coding)
// and MP3 (through the ffmpeg executable when it is installed), at any of the
// common sample rates (native windowed-sinc polyphase resampler).
// Owned by: edit piece. No Python, no extra libraries.
//
// Integer formats clip at full scale (counted and reported); 32-bit float keeps
// overs. Files are written to a temporary name next to the target and renamed
// over it at the end, so overwriting the song you are editing is safe.
#include "audio/AudioTypes.h"

#include <cstdint>
#include <string>
#include <vector>

namespace rm::edit {

enum class Container { Wav, Flac, Mp3 };
enum class SampleType { S16, S24, F32 };

struct ExportFormat {
    Container container = Container::Wav;
    SampleType sample = SampleType::S16;     // ignored for MP3
    int sampleRate = kEngineSampleRate;
    int mp3Kbps = 320;                        // constant bit rate (or, with VBR, the expected average)
    int mp3VbrQuality = -1;                   // 0 (best) .. 9 = variable bit rate (LAME -V); -1 = constant
    bool dither = false;                      // TPDF dither when reducing to 16/24-bit

    std::string describe() const;             // "WAV 24-bit PCM, 48000 Hz"
    std::string extension() const;            // "wav" / "flac" / "mp3"
};

// "wav16", "wav24", "wav32f", "flac16", "flac24", "mp3" (+ optional "@<kbps>", e.g. "mp3@192", or "@v<0-9>" for VBR).
bool ParseFormatName(const std::string& name, ExportFormat& out);
// Guess from a file extension (".wav" -> 16-bit WAV, ".flac" -> 16-bit FLAC, ".mp3").
bool FormatFromExtension(const std::string& pathUtf8, ExportFormat& out);
const std::vector<int>& SupportedSampleRates();

struct WriteResult {
    bool ok = false;
    std::string error;
    int64_t clippedSamples = 0;   // samples beyond full scale in an integer format
    int64_t framesWritten = 0;
    double ms = 0;
};

WriteResult WriteAudioFile(const std::string& pathUtf8, const AudioData& audio, const ExportFormat& fmt);

// Estimated size in bytes of `frames` engine frames written in fmt.
double EstimateBytes(int64_t frames, int engineRate, const ExportFormat& fmt);

// What a file on disk is (for Save: write back the same kind of file).
struct ProbeResult {
    bool ok = false;
    Container container = Container::Wav;
    SampleType sample = SampleType::S16;
    int sampleRate = kEngineSampleRate;
    int channels = 2;
    bool writable = false;        // a container RiffMaster can write
    // MP3: how it was encoded, so Save writes it back the same way (not silently at another rate).
    int mp3Kbps = 0;              // constant bit rate, or the average of a VBR file (0 = unknown)
    int mp3VbrQuality = -1;       // VBR: LAME quality 0..9 (from its header, else from the average); -1 = CBR
};
ProbeResult ProbeAudioFile(const std::string& pathUtf8);

bool FfmpegAvailable();          // cached after the first call
int Mp3VbrAverageKbps(int quality);   // typical average bit rate of LAME -V<quality> (for sizes and labels)

// Sample-rate conversion of interleaved stereo float (windowed-sinc polyphase).
std::vector<float> Resample(const float* in, int64_t frames, int srcRate, int dstRate);

} // namespace rm::edit
