#pragma once
// Separator: runs an exported RoFormer graph with ONNX Runtime, in-process (no Python).
// Owned by: stems piece.
//
// Pipeline (identical math to ZFTurbo MSST's demix(), which produced the bar's numbers):
//   reflect-pad the song by (chunk - step), cut it into chunks of `chunk` samples every
//   step = chunk / overlap, STFT each chunk (Stft), run the network (spectrum -> complex masks),
//   mask, iSTFT, and overlap-add with linear fades (chunk/10), normalized by the summed fades.
// Test-time augmentation: extra passes over polarity-inverted and/or channel-swapped input,
// un-done on the output and averaged (the network is non-linear, so they really differ).
//
// Devices: on Windows a DirectML session (GPU) and a CPU session work on different chunks at the
// same time; on macOS CoreML + CPU; elsewhere CPU only. Either can be forced.
#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rm::sep {

struct ModelSpec;

enum class Device { Auto, Gpu, Cpu, Both };

struct SeparatorOptions {
    Device device = Device::Auto;
    int cpuThreads = 0;          // 0 = physical cores - 1
    int overlap = 2;             // chunks per chunk length (MSST num_overlap)
    std::vector<int> passes = {0};   // TTA passes: bit 0 = invert polarity, bit 1 = swap L/R
    // A CPU graph of the same model exported for a shorter chunk (same weights file, e.g. the isolate
    // piece's 2 s "listen" graph). Empty: the model's own graphs. With it, CPU only and `chunk` frames.
    std::string cpuGraphPath;
    int chunk = 0;
};

struct SeparationResult {
    std::vector<std::string> stems;               // model order
    std::vector<std::vector<float>> audio;        // per stem: interleaved stereo, same length as the input
    double seconds = 0;
    std::string devices;                          // e.g. "DirectML + CPU (7 threads)"
    int chunksGpu = 0, chunksCpu = 0;
};

class Separator {
public:
    Separator();
    ~Separator();

    static bool Available();                       // built with ONNX Runtime
    static std::string RuntimeInfo();              // version + execution providers

    // Creates the session(s). Worker thread.
    bool load(const ModelSpec& m, const SeparatorOptions& opt, std::string& error);
    std::string devices() const;

    using Progress = std::function<void(double fraction)>;
    // interleaved stereo float at 44.1 kHz. Worker thread. False on error or cancel.
    bool separate(const float* interleaved, int64_t frames, SeparationResult& out, const Progress& progress,
                  const std::atomic<bool>& cancel, std::string& error);

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace rm::sep
