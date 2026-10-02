#pragma once
// Per-song stem cache. Owned by: stems piece.
//
// Layout (under AppContext::cacheDir()):
//   stems/<sha256 of the file bytes>/<variant>/{<stem>.wav..., stems.json}
// where <variant> is the model name (e.g. "htdemucs_ft") for the default
// quality (1 shift, the demucs CLI default) and "<model>-s<N>" otherwise.
// Keyed by *content*, so a renamed/moved copy of a song hits the cache and an
// edited file with the same name does not. A variant directory only exists
// once complete: separate.py writes to a temp dir and renames it at the end.
#include <atomic>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rm {

// Hex SHA-256 of a file's bytes; empty on error or when *cancel becomes true.
std::string HashFileSha256(const std::string& pathUtf8, const std::atomic<bool>* cancel = nullptr);
// Streaming SHA-256 (FIPS 180-4).
class Sha256Stream {
public:
    Sha256Stream();
    ~Sha256Stream();
    Sha256Stream(const Sha256Stream&) = delete;
    Sha256Stream& operator=(const Sha256Stream&) = delete;
    void update(const void* data, size_t size);
    std::string hex();          // finalises; call once
private:
    class Impl;
    Impl* m;
};
// Hex SHA-256 of a buffer (used by the self-test).
std::string Sha256Hex(const void* data, size_t size);

struct StemSet {
    std::string dir;                     // UTF-8 path of the variant directory
    std::string model;
    int shifts = 1;
    std::vector<std::string> sources;    // stem names in model order
    int64_t frames = 0;
    int sampleRate = 44100;
    double seconds = 0;                  // wall time the separation took
    double reconstructionDb = 0;         // sum(stems) vs mix, dB
    uint64_t bytes = 0;                  // on-disk size
    std::string created;
    std::string stemPath(const std::string& name) const;
};

namespace StemCache {
std::string Root();                                             // <cache>/stems
std::string SongDir(const std::string& hash);
std::string VariantName(const std::string& model, int shifts);
std::string VariantDir(const std::string& hash, const std::string& model, int shifts);
// Reads and validates <dir>/stems.json and that every stem file exists.
std::optional<StemSet> Read(const std::string& variantDir);
// All complete variants for a song, best first (preferred model first, then more shifts).
std::vector<StemSet> Find(const std::string& hash, const std::string& preferredModel = "htdemucs_ft");
bool DeleteSong(const std::string& hash);
uint64_t DirBytes(const std::string& dir);
// Remove leftover ".tmp-*" dirs from killed runs (older than a few minutes).
void CleanupStale(const std::string& hash);
// Separation speed measured on this computer, in seconds per "work unit" (one SW chunk of one pass;
// see StemsPanel::EstimateRange). Kept as a running average in <cache>/stems/speed.txt per quality.
void RecordSpeed(int shifts, double secondsPerUnit);
std::optional<double> MeasuredSpeed(int shifts);
} // namespace StemCache

} // namespace rm
