#pragma once
// Guitar share of the mix per time-frequency cell, from the mix alone. Owned by: isolate piece.
//
// What "Fit to the solo" uses when there is no guitar stem and no separation model on this computer
// (a fresh install): instead of a fixed rule ("incoherent bins are guitar"), a small table of decision
// trees (gradient-boosted regression trees, ~100 KB of constants compiled into the app, no download,
// no neural network at run time) maps 12 features of each cell of the loop's spectrum to the share of
// its power that is guitar. The features are plain measurements of the mix: frequency, inter-channel
// coherence over three time spans, stereo position, side share, harmonic vs percussive (median
// filters), the cell's level against its frame, its neighbors, its own bin over ~3 s and over the
// loop, and the level change from the previous frame.
//
// The trees were fitted offline (src/isolate/eval/share_train.py, dev-only) to the guitar listener's
// output on music that is NOT in the guitar eval set, so the eval set measures them fairly. The
// generated constants are in GuitarShareTrees.inc (src/isolate/eval/share_export.py writes it).
//
// The analysis: 2048-point Hann STFT, hop 1024, bins 1..kShareBins-1 (up to 12.9 kHz; above that a
// cell counts as rest). Cost for a 13 s loop: about 340k cells x the trees, spread over worker threads
// (a few tenths of a second).
#include "audio/AudioTypes.h"

#include <atomic>
#include <cstdint>
#include <vector>

namespace rm::isolate {

inline constexpr int kShareN = 2048, kShareHop = 1024;
inline constexpr int kShareBins = 600;          // bins 0..599 analyzed (bin 0 always rest)
inline constexpr int kShareFeatures = 12;

struct ShareMap {
    int64_t start = 0;            // source frame of the first window
    int frames = 0;               // windows (start + f * kShareHop, kShareN long)
    std::vector<float> share;     // frames x kShareBins, 0..1 (bin 0 = 0)
    std::vector<float> power;     // frames x (kShareN / 2 + 1): mix power L^2 + R^2 per bin
    std::vector<float> features;  // optional (dev dump): frames x kShareBins x kShareFeatures
};

// The guitar share of [a, b) of `mix` (full windows inside the range). False when the range is shorter
// than one window or `cancel` was set. keepFeatures: also fill `features` (parity checks).
bool EstimateGuitarShare(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const std::atomic<bool>* cancel = nullptr,
                         bool keepFeatures = false);

// The trees' prediction for one feature vector (kShareFeatures floats), clipped to 0..1.
float PredictShare(const float* x) noexcept;

// Weighted overlap-add of the mix with the share as an amplitude mask (sqrt of the power share) over
// [a, b): a rough guitar estimate for the notes readout (interleaved stereo, b - a frames).
std::vector<float> MaskedGuitar(const AudioData& mix, const ShareMap& m, int64_t a, int64_t b);

} // namespace rm::isolate
