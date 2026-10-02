#pragma once
// Separation recipes: which models / passes make a stem set. Owned by: stems piece.
//
//   Standard  ("bs_roformer_sw", 1 pass)  BS-RoFormer SW: guitar, vocals, drums, bass, piano, other.
//   Max       ("bs_roformer_sw", 2 passes) SW + a polarity-inverted, channel-swapped SW pass (averaged),
//             the vocals averaged 50/50 with the dedicated BS-RoFormer viperx 1297 vocal model, and the
//             residual (mix - sum of stems) redistributed over the stems.
// Choices measured on the guitar eval set (src/stems/eval/README.md).
#include "stems/native/ModelStore.h"
#include "stems/native/Separator.h"

#include <memory>
#include <string>
#include <vector>

namespace rm::sep {

struct RecipeStep {
    const ModelSpec* model = nullptr;
    std::vector<int> passes;          // TTA passes (bit 0 invert polarity, bit 1 swap L/R)
    std::string onlyStem;             // empty: all stems (the first step); else blend this stem in
    float weight = 1.f;               // blend weight of onlyStem against the first step's estimate
};
// Max quality ends with RedistributeResidual() (measured on the guitar set: guitar +0.1 dB, stems sum to the mix).

std::vector<RecipeStep> RecipeFor(const std::string& model, int shifts);

// Mixture consistency: what no stem took (mix - sum of stems) is handed back to the stems in proportion
// to their energy in each time-frequency bin (STFT 4096 / 1024, per channel). Afterwards the stems sum
// to the mix exactly. Streaming, in place, O(song) time and O(stems x 4096) extra memory.
void RedistributeResidual(const float* mixInterleaved, int64_t frames, std::vector<std::vector<float>>& stems);
std::vector<const ModelSpec*> RecipeModels(const std::string& model, int shifts);
// Relative cost of separating `songSeconds` of audio, in units of one first-model chunk pass
// (MSST chunking, overlap 2). Max quality = 4 units per chunk (measured: 1171 vs 291 s per audio
// minute). Seconds = units x the per-unit speed of this computer (StemCache::MeasuredSpeed).
double WorkUnits(const std::string& model, int shifts, double songSeconds);

class RecipeRunner {
public:
    // Creates every step's sessions. Worker thread. The models must be prepared.
    bool load(const std::string& model, int shifts, const SeparatorOptions& base, std::string& error);
    // interleaved stereo 44.1 kHz -> stems (first step's model order). Worker thread.
    bool run(const float* interleaved, int64_t frames, SeparationResult& out, const Separator::Progress& progress,
             const std::atomic<bool>& cancel, std::string& error);
    std::string devices() const;

private:
    std::vector<RecipeStep> m_steps;
    int m_shifts = 1;
    std::vector<std::unique_ptr<Separator>> m_seps;
};

} // namespace rm::sep
