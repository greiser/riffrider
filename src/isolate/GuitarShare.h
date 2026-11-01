#pragma once
// Guitar share of the mix per time-frequency cell, from the mix alone. Owned by: isolate piece.
//
// What "Fit to the solo" uses when there is no guitar stem and no separation model on this computer
// (a fresh install): instead of a fixed rule ("incoherent bins are guitar"), a table of decision trees
// (gradient-boosted regression trees compiled into the app, no download, no neural network at run time)
// maps 23 features of each cell of the loop's spectrum to the share of its power that is guitar. The
// features are plain measurements of the mix: frequency, inter-channel coherence over three time spans,
// stereo position, side share, harmonic vs percussive (median filters), the cell's level against its
// frame, its neighbors, its own bin over ~3 s and over the loop, the level change from the previous frame
// (round 6 iteration 5), and since iteration 6 the loop context: what usually lives in this bin over the
// loop (its mean coherence, harmonic share, |pan|, side share), the level against the bins at f/2, f/3 and
// 2f (a partial of a lower note?), how long the level lasts, how much of the loop is below 80 Hz (is there
// a bass part at all?), how wide the whole mix is, and the frame's level against the loop.
//
// The trees (a bag of three models, the share = the mean of their clipped predictions) were fitted
// offline (src/isolate/eval/share_train.py, dev-only) to two kinds of music, neither of them in the
// guitar eval set: the guitar listener's output on the MUSDB18 previews, and mixes with a KNOWN guitar
// (src/isolate/eval/share_synth.py: public-domain guitar recordings with their own drums, under MUSDB18
// voices, bass and keys). The generated constants are in GuitarShareTrees.inc (share_export.py writes
// it, with reference cells the self-test checks).
//
// The analysis: 2048-point Hann STFT, hop 1024, bins 1..kShareBins-1 (up to 12.9 kHz; above that a
// cell counts as rest). Cost for a 13 s loop: about 340k cells x 1800 trees on worker threads (~1.2 s on
// the reference laptop); loops longer than kShareFullFrames frames run the trees on every 2nd frame.
#include "audio/AudioTypes.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace rm::isolate {

struct HarmShareGrid;   // IsolateFilter.h

inline constexpr int kShareN = 2048, kShareHop = 1024;
inline constexpr int kShareBins = 600;          // bins 0..599 analyzed (bin 0 always rest)
inline constexpr int kShareFeatures = 23;
inline constexpr int kShareFullFrames = 640;    // longer loops: trees on every 2nd (3rd, ...) frame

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
// How many frames the trees run on (round 7, the solo map): the trees run on every stride-th frame with
// stride = ceil(frames / maxTreeFrames); interpolate = the frames between get the linear blend of their two
// analyzed neighbors (else the left neighbor's shares, what Fit to the solo has always used).
struct ShareOptions {
    int maxTreeFrames = kShareFullFrames;
    bool interpolate = false;
    // Progressive (the solo map): first the trees on every (3 x stride)-th frame, this is called with that
    // (interpolated) map, then the frames in between down to the stride.
    std::function<void(const ShareMap&)> onFirst;
    // Iteration 5 (the map's spots): after the stride pass, call onSecond with that map and then run the trees on the
    // frames in between down to finalStride (1 = every frame). 0 = stop at the stride.
    int finalStride = 0;
    std::function<void(const ShareMap&)> onSecond;
    // Iteration 6: in that last pass only the bin-frames within finalMinDb of the loop's loudest one get the trees (the
    // quieter ones keep the interpolated shares; they carry almost none of the power the spots weigh). 0 = every bin.
    double finalMinDb = 0;
};
bool EstimateGuitarShare(const AudioData& mix, int64_t a, int64_t b, ShareMap& out, const ShareOptions& opt,
                         const std::atomic<bool>* cancel = nullptr);

// The trees' prediction for one feature vector (kShareFeatures floats): the mean over the bag's models of
// each model's prediction clipped to 0..1.
float PredictShare(const float* x) noexcept;
// The same for n consecutive feature vectors (n x kShareFeatures floats), tree-major (cache friendly).
void PredictShares(const float* x, int n, float* out) noexcept;
// Largest difference between PredictShare and the training script's predictions on the reference cells
// stored with the trees (share_export.py); the self-test wants it near 0.
double ShareTreesSelfCheck() noexcept;

// The share map on the source timeline for "Keep harmonics" that follows the guitar (IsolateFilter.h),
// with each bin's power-weighted share over the range for outside it. Null when the map is empty.
std::shared_ptr<const HarmShareGrid> MakeHarmShareGrid(const ShareMap& m);

// Weighted overlap-add of the mix with the share as an amplitude mask (sqrt of the power share) over
// [a, b): a rough guitar estimate for the notes readout (interleaved stereo, b - a frames).
std::vector<float> MaskedGuitar(const AudioData& mix, const ShareMap& m, int64_t a, int64_t b);

} // namespace rm::isolate
