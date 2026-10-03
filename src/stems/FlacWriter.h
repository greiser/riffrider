#pragma once
// Minimal native FLAC encoder (no library, no ffmpeg). Owned by: stems piece.
//
// Fixed block size 4096, fixed linear predictors (orders 0-4) with partitioned Rice
// residuals, per-frame choice of independent / left-side / right-side / mid-side stereo,
// constant and verbatim subframes where they are smaller. Lossless and bit-exact: the
// decoder returns exactly the integers handed in. STREAMINFO carries a real MD5 of the
// samples, so `flac -t` / ffmpeg verify the stream. Typical compression on a mixed song:
// ~60 % of the WAV size (libFLAC -5 gets ~55 %).
#include <cstdint>
#include <string>
#include <vector>

namespace rm {

// `pcm`: interleaved integer samples already in range for `bits` (16 or 24).
// Returns false with *err on I/O error.
bool WriteFlacFile(const std::string& pathUtf8, const int32_t* pcm, int64_t frames, int channels, int sampleRate,
                   int bits, std::string* err);

// MD5 (RFC 1321), used for the STREAMINFO signature.
class Md5 {
public:
    Md5();
    void update(const void* data, size_t n);
    void final(uint8_t out[16]);
private:
    void block(const uint8_t* p);
    uint32_t m_s[4];
    uint64_t m_len = 0;
    uint8_t m_buf[64];
    size_t m_fill = 0;
};

} // namespace rm
