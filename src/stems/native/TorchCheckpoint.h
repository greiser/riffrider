#pragma once
// TorchCheckpoint: reads the tensors of a PyTorch checkpoint (.ckpt / .pt / .pth written by
// torch.save in the zip format) WITHOUT Python. Owned by: stems piece.
//
// The model authors publish their weights only as PyTorch checkpoints. RiffMaster downloads the
// original file (verified by SHA-256) and rebuilds the ONNX external-weights file from it with
// this reader, so no converted weights have to be hosted anywhere.
//
// Supported: the zip container (stored entries, ZIP64), and the subset of the pickle protocol
// torch.save emits for a (possibly nested) state dict: OrderedDict / dict of tensors built by
// torch._utils._rebuild_tensor_v2 / _rebuild_parameter over typed storages (float32, float16,
// bfloat16, float64). Anything else in the pickle (optimizer state, hyper-parameters...) is parsed
// as opaque values and ignored. Nothing is ever executed: unknown callables are never called.
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace rm::sep {

struct TorchTensor {
    std::string dtype;               // "float32" | "float16" | "bfloat16" | "float64"
    std::vector<int64_t> shape, stride;
    int64_t storageOffset = 0;       // elements
    std::string storageKey;          // zip entry <archive>/data/<key>
    int64_t numel() const;
};

class TorchCheckpoint {
public:
    ~TorchCheckpoint();
    // Opens the zip and parses data.pkl. Returns false with error().
    bool open(const std::string& pathUtf8);
    const std::string& error() const { return m_error; }

    // Flattened state dict: "a.b.c" -> tensor. If the top-level object holds a "state_dict" /
    // "state" / "model" dict, that dict is used.
    const std::map<std::string, TorchTensor>& tensors() const { return m_tensors; }

    // Reads a tensor as contiguous float32 (row-major over `shape`). False on error.
    bool readFloat32(const TorchTensor& t, std::vector<float>& out);

private:
    struct Entry { uint64_t offset = 0, size = 0; uint16_t method = 0; };
    bool readZipDirectory();
    bool entryData(const std::string& name, uint64_t& dataOffset, uint64_t& size);
    bool readAt(uint64_t off, void* dst, size_t n);

    std::FILE* m_f = nullptr;
    uint64_t m_fileSize = 0;
    std::map<std::string, Entry> m_entries;
    std::string m_prefix;            // "archive/" etc. (directory holding data.pkl)
    std::map<std::string, TorchTensor> m_tensors;
    std::string m_error;
};

} // namespace rm::sep
