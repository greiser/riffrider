#pragma once
// ModelStore: the separation models RiffRider can run natively, and their per-user files.
// Owned by: stems piece.
//
// For every model the app ships only its *graph* (<exe>/models/<id>.onnx, no learned weights) and
// a recipe file (<id>.tensors.tsv) produced by src/stems/export/export_roformer.py. The weights are
// the model author's original PyTorch checkpoint, downloaded on first use from its public URL into
//   <cacheDir>/models/<id>/<checkpoint file>       (SHA-256 verified)
// and rebuilt once into ONNX external data:
//   <cacheDir>/models/<id>/<id>.onnx + <id>.weights (SHA-256 verified against the recipe)
// after which the checkpoint is deleted. Nothing here needs Python.
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rm::sep {

struct ModelSpec {
    std::string id;             // "bs_roformer_sw"
    std::string title;          // shown in the UI
    std::string author;
    std::string license;        // what is known about the weights' license (see src/stems/MODELS.md)
    std::string url;            // public download URL of the original checkpoint
    std::string fileName;       // checkpoint file name
    uint64_t bytes = 0;         // checkpoint size
    std::string sha256;         // checkpoint SHA-256 (lower-case hex)
    std::vector<std::string> stems;   // output order of the model's mask heads
    int nfft = 2048, hop = 512, chunk = 588800;
};

const std::vector<ModelSpec>& Models();
const ModelSpec* FindModel(const std::string& id);

namespace ModelStore {
std::string Dir(const ModelSpec& m);              // <cacheDir>/models/<id>
std::string GraphSource(const ModelSpec& m);      // shipped graph (<exe>/models/<id>.onnx, or the source tree)
std::string RecipePath(const ModelSpec& m);       // shipped <id>.tensors.tsv
std::string ModelPath(const ModelSpec& m);        // prepared graph in Dir() (next to its weights)
std::string CpuModelPath(const ModelSpec& m);     // CPU-tuned graph (contrib attention ops) if shipped, else ModelPath()
// Graph of the same model for a short chunk (<id>.<variant>.onnx, shipped next to the others and kept
// next to the weights). Empty if not shipped or the model is not prepared. Used by the isolate piece's
// quick guitar listener ("listen.cpu": 2 s chunks).
std::string VariantModelPath(const ModelSpec& m, const std::string& variant);
bool Ready(const ModelSpec& m);                   // prepared and verified
std::string DownloadPath(const ModelSpec& m);     // where a download is stored: Dir()/<fileName>
// A local copy of the original checkpoint that can be used instead of downloading (an earlier
// download, $RIFFRIDER_MODEL_DIR/<fileName>, or <deps>/models/sep/<id>/<fileName>). Empty if none.
std::string FindLocalCheckpoint(const ModelSpec& m);

using Progress = std::function<void(double fraction, const std::string& stage)>;
// Worker thread: verifies the checkpoint's SHA-256, rebuilds and verifies the weights file and
// copies the graph next to it. Deletes `checkpoint` afterwards if it lives in Dir().
bool Prepare(const ModelSpec& m, const std::string& checkpoint, const Progress& progress,
             const std::atomic<bool>& cancel, std::string& error);
bool Delete(const ModelSpec& m);
} // namespace ModelStore

} // namespace rm::sep
