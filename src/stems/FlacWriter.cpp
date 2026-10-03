#include "stems/FlacWriter.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>

#ifdef _WIN32
#include <windows.h>
#endif

namespace rm {
namespace {

constexpr int kBlock = 4096;
constexpr int kMaxOrder = 4;
constexpr int kMaxPartitionOrder = 8;
constexpr int kMaxRice = 14;

class BitWriter {
public:
    std::vector<uint8_t> buf;
    void put(uint64_t v, int n)          // n <= 32
    {
        if (n <= 0) return;
        m_acc = (m_acc << n) | (v & ((uint64_t(1) << n) - 1));
        m_bits += n;
        while (m_bits >= 8) {
            m_bits -= 8;
            buf.push_back(uint8_t(m_acc >> m_bits));
        }
        m_acc &= (uint64_t(1) << m_bits) - 1;
    }
    void putSigned(int64_t v, int n) { put(uint64_t(v), n); }
    void zeros(uint64_t n)
    {
        while (n >= 32) { put(0, 32); n -= 32; }
        put(0, int(n));
    }
    void align() { if (m_bits) put(0, 8 - m_bits); }
    size_t bytes() const { return buf.size(); }
private:
    uint64_t m_acc = 0;
    int m_bits = 0;
};

uint8_t Crc8(const uint8_t* p, size_t n)
{
    uint8_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = uint8_t((c & 0x80) ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}

uint16_t Crc16(const uint8_t* p, size_t n)
{
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint16_t(p[i]) << 8;
        for (int k = 0; k < 8; ++k) c = uint16_t((c & 0x8000) ? (c << 1) ^ 0x8005 : c << 1);
    }
    return c;
}

// Subframe plan for one channel of one block.
struct Plan {
    enum Kind { Constant, Verbatim, Fixed } kind = Verbatim;
    int order = 0, partitionOrder = 0;
    std::array<int, 1 << kMaxPartitionOrder> rice{};
    uint64_t bits = 0;
};

void Residual(const int64_t* x, int n, int order, int64_t* e)
{
    for (int i = order; i < n; ++i) {
        switch (order) {
        case 0: e[i] = x[i]; break;
        case 1: e[i] = x[i] - x[i - 1]; break;
        case 2: e[i] = x[i] - 2 * x[i - 1] + x[i - 2]; break;
        case 3: e[i] = x[i] - 3 * x[i - 1] + 3 * x[i - 2] - x[i - 3]; break;
        default: e[i] = x[i] - 4 * x[i - 1] + 6 * x[i - 2] - 4 * x[i - 3] + x[i - 4]; break;
        }
    }
}

inline uint64_t Zig(int64_t v) { return v >= 0 ? uint64_t(v) << 1 : (uint64_t(-(v + 1)) << 1) | 1; }

// Best Rice parameter for a partition from its count and sum of zigzagged residuals (estimate).
int BestRice(uint64_t count, uint64_t sum, uint64_t& bits)
{
    int best = 0;
    uint64_t bestBits = ~uint64_t(0);
    for (int k = 0; k <= kMaxRice; ++k) {
        const uint64_t b = count * uint64_t(k + 1) + (k ? (sum >> k) : sum);
        if (b < bestBits) { bestBits = b; best = k; }
    }
    bits = bestBits + 4;
    return best;
}

Plan Analyse(const int64_t* x, int n, int bps, std::vector<int64_t>& e, std::vector<uint64_t>& u)
{
    Plan best;
    best.kind = Plan::Verbatim;
    best.bits = 8 + uint64_t(bps) * n;
    bool constant = true;
    for (int i = 1; i < n && constant; ++i) constant = x[i] == x[0];
    if (constant) { best.kind = Plan::Constant; best.bits = 8 + bps; return best; }

    int pmax = 0;
    while (pmax < kMaxPartitionOrder && (n % (2 << pmax)) == 0 && (n >> (pmax + 1)) > kMaxOrder) ++pmax;
    std::vector<uint64_t> sums(size_t(1) << pmax);
    for (int order = 0; order <= kMaxOrder && order < n; ++order) {
        Residual(x, n, order, e.data());
        for (int i = 0; i < order; ++i) u[size_t(i)] = 0;
        for (int i = order; i < n; ++i) u[size_t(i)] = Zig(e[size_t(i)]);
        // finest partition sums, then merge pairs for the coarser orders
        const int parts = 1 << pmax, ps = n >> pmax;
        for (int j = 0; j < parts; ++j) {
            uint64_t s = 0;
            for (int i = j * ps; i < (j + 1) * ps; ++i) s += u[size_t(i)];
            sums[size_t(j)] = s;
        }
        for (int p = pmax; p >= 0; --p) {
            const int np = 1 << p, psz = n >> p;
            uint64_t bits = 8 + uint64_t(order) * bps + 2 + 4;
            std::array<int, 1 << kMaxPartitionOrder> rice{};
            for (int j = 0; j < np; ++j) {
                const uint64_t cnt = uint64_t(psz - (j == 0 ? order : 0));
                uint64_t pb = 0;
                rice[size_t(j)] = BestRice(cnt, sums[size_t(j)], pb);
                bits += pb;
            }
            if (bits < best.bits) {
                best.kind = Plan::Fixed;
                best.order = order;
                best.partitionOrder = p;
                best.rice = rice;
                best.bits = bits;
            }
            if (p > 0) for (int j = 0; j < np / 2; ++j) sums[size_t(j)] = sums[size_t(2 * j)] + sums[size_t(2 * j + 1)];
        }
    }
    return best;
}

void Encode(BitWriter& w, const int64_t* x, int n, int bps, const Plan& plan, std::vector<int64_t>& e)
{
    w.put(0, 1);
    if (plan.kind == Plan::Constant) {
        w.put(0, 6); w.put(0, 1);
        w.putSigned(x[0], bps);
        return;
    }
    if (plan.kind == Plan::Verbatim) {
        w.put(1, 6); w.put(0, 1);
        for (int i = 0; i < n; ++i) w.putSigned(x[i], bps);
        return;
    }
    w.put(uint64_t(8 | plan.order), 6); w.put(0, 1);
    for (int i = 0; i < plan.order; ++i) w.putSigned(x[i], bps);
    Residual(x, n, plan.order, e.data());
    w.put(0, 2);                                   // Rice, 4-bit parameters
    w.put(uint64_t(plan.partitionOrder), 4);
    const int np = 1 << plan.partitionOrder, psz = n >> plan.partitionOrder;
    for (int j = 0; j < np; ++j) {
        const int k = plan.rice[size_t(j)];
        w.put(uint64_t(k), 4);
        for (int i = std::max(j * psz, plan.order); i < (j + 1) * psz; ++i) {
            const uint64_t v = Zig(e[size_t(i)]);
            w.zeros(v >> k);
            w.put(1, 1);
            if (k) w.put(v & ((uint64_t(1) << k) - 1), k);
        }
    }
}

void PutUtf8(BitWriter& w, uint64_t v)
{
    if (v < 0x80) { w.put(v, 8); return; }
    int n = 2;
    while (n < 7 && v >= (uint64_t(1) << (5 * n + 1))) ++n;
    const int firstBits = 7 - n;
    w.put(uint64_t((0xFF00 >> n) & 0xFF) | (v >> (6 * (n - 1))) & ((1u << firstBits) - 1), 8);
    for (int i = n - 2; i >= 0; --i) w.put(0x80 | ((v >> (6 * i)) & 0x3F), 8);
}

int RateCode(int sr)
{
    switch (sr) {
    case 88200: return 1; case 176400: return 2; case 192000: return 3; case 8000: return 4;
    case 16000: return 5; case 22050: return 6; case 24000: return 7; case 32000: return 8;
    case 44100: return 9; case 48000: return 10; case 96000: return 11;
    default: return sr < 65536 ? 13 : 14;
    }
}

FILE* OpenWrite(const std::string& path)
{
#ifdef _WIN32
    const int len = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring w(size_t(std::max(0, len)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), len);
    return _wfopen(w.c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

} // namespace

// ---------------------------------------------------------------------------------------------
// MD5 (RFC 1321)

namespace {
constexpr uint32_t kMd5K[64] = {
    0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
    0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
    0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
    0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
    0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
    0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
    0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
    0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
constexpr int kMd5R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 5, 9,  14, 20, 5, 9,
                           14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                           4, 11, 16, 23, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
inline uint32_t Rotl(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
} // namespace

Md5::Md5() : m_s{0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476} {}

void Md5::block(const uint8_t* p)
{
    uint32_t m[16];
    for (int i = 0; i < 16; ++i)
        m[i] = uint32_t(p[4 * i]) | uint32_t(p[4 * i + 1]) << 8 | uint32_t(p[4 * i + 2]) << 16 | uint32_t(p[4 * i + 3]) << 24;
    uint32_t a = m_s[0], b = m_s[1], c = m_s[2], d = m_s[3];
    for (int i = 0; i < 64; ++i) {
        uint32_t f;
        int g;
        if (i < 16) { f = (b & c) | (~b & d); g = i; }
        else if (i < 32) { f = (d & b) | (~d & c); g = (5 * i + 1) & 15; }
        else if (i < 48) { f = b ^ c ^ d; g = (3 * i + 5) & 15; }
        else { f = c ^ (b | ~d); g = (7 * i) & 15; }
        const uint32_t t = d;
        d = c;
        c = b;
        b = b + Rotl(a + f + kMd5K[i] + m[g], kMd5R[i]);
        a = t;
    }
    m_s[0] += a; m_s[1] += b; m_s[2] += c; m_s[3] += d;
}

void Md5::update(const void* data, size_t n)
{
    const uint8_t* p = static_cast<const uint8_t*>(data);
    m_len += n;
    while (n) {
        const size_t take = std::min(n, size_t(64) - m_fill);
        std::memcpy(m_buf + m_fill, p, take);
        m_fill += take; p += take; n -= take;
        if (m_fill == 64) { block(m_buf); m_fill = 0; }
    }
}

void Md5::final(uint8_t out[16])
{
    const uint64_t bits = m_len * 8;
    const uint8_t pad = 0x80;
    update(&pad, 1);
    const uint8_t z = 0;
    while (m_fill != 56) update(&z, 1);
    uint8_t lenBytes[8];
    for (int i = 0; i < 8; ++i) lenBytes[i] = uint8_t(bits >> (8 * i));
    update(lenBytes, 8);
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) out[4 * i + k] = uint8_t(m_s[i] >> (8 * k));
}

// ---------------------------------------------------------------------------------------------

bool WriteFlacFile(const std::string& pathUtf8, const int32_t* pcm, int64_t frames, int channels, int sampleRate,
                   int bits, std::string* err)
{
    auto fail = [&](const char* m) { if (err) *err = m; return false; };
    if (channels < 1 || channels > 8 || (bits != 16 && bits != 24)) return fail("unsupported FLAC layout");

    // MD5 of the samples as signed little-endian bytes, interleaved.
    Md5 md5;
    {
        const int bytesPer = bits / 8;
        std::vector<uint8_t> tmp;
        tmp.reserve(size_t(65536) * channels * bytesPer);
        for (int64_t i = 0; i < frames * channels;) {
            tmp.clear();
            const int64_t n = std::min<int64_t>(int64_t(65536) * channels, frames * channels - i);
            for (int64_t k = 0; k < n; ++k) {
                const uint32_t v = uint32_t(pcm[i + k]);
                for (int b = 0; b < bytesPer; ++b) tmp.push_back(uint8_t(v >> (8 * b)));
            }
            md5.update(tmp.data(), tmp.size());
            i += n;
        }
    }

    BitWriter out;
    out.buf.reserve(size_t(frames) * channels * size_t(bits) / 16 + 1024);
    const int nch = channels;
    std::vector<std::vector<int64_t>> ch(size_t(nch + 2), std::vector<int64_t>(kBlock));
    std::vector<int64_t> e(kBlock);
    std::vector<uint64_t> u(kBlock);
    uint32_t minFrame = ~0u, maxFrame = 0;
    uint64_t frameNo = 0;
    for (int64_t start = 0; start < frames; start += kBlock, ++frameNo) {
        const int n = int(std::min<int64_t>(kBlock, frames - start));
        for (int c = 0; c < nch; ++c)
            for (int i = 0; i < n; ++i) ch[size_t(c)][size_t(i)] = pcm[(start + i) * nch + c];
        int assign = nch - 1;
        Plan plans[8];
        const int64_t* data[8] = {};
        int bps[8];
        for (int c = 0; c < 8; ++c) bps[c] = bits;
        auto setPair = [&](const Plan& a, const Plan& b, const int64_t* da, const int64_t* db, int ba, int bb) {
            plans[0] = a; plans[1] = b; data[0] = da; data[1] = db; bps[0] = ba; bps[1] = bb;
        };
        if (nch == 2) {
            auto& side = ch[2];
            auto& mid = ch[3];
            for (int i = 0; i < n; ++i) {
                side[size_t(i)] = ch[0][size_t(i)] - ch[1][size_t(i)];
                mid[size_t(i)] = (ch[0][size_t(i)] + ch[1][size_t(i)]) >> 1;
            }
            const Plan pl = Analyse(ch[0].data(), n, bits, e, u), pr = Analyse(ch[1].data(), n, bits, e, u);
            const Plan ps = Analyse(side.data(), n, bits + 1, e, u), pm = Analyse(mid.data(), n, bits, e, u);
            const uint64_t c[4] = {pl.bits + pr.bits, pl.bits + ps.bits, ps.bits + pr.bits, pm.bits + ps.bits};
            const int best = int(std::min_element(c, c + 4) - c);
            if (best == 0) { assign = 1; setPair(pl, pr, ch[0].data(), ch[1].data(), bits, bits); }
            if (best == 1) { assign = 8; setPair(pl, ps, ch[0].data(), side.data(), bits, bits + 1); }
            if (best == 2) { assign = 9; setPair(ps, pr, side.data(), ch[1].data(), bits + 1, bits); }
            if (best == 3) { assign = 10; setPair(pm, ps, mid.data(), side.data(), bits, bits + 1); }
        } else {
            for (int c = 0; c < nch; ++c) { plans[c] = Analyse(ch[size_t(c)].data(), n, bits, e, u); data[c] = ch[size_t(c)].data(); }
        }

        const size_t frameStart = out.bytes();
        const int bsCode = n == kBlock ? 12 : 7;
        const int rateCode = RateCode(sampleRate);
        out.put(0xFFF8, 16);
        out.put(uint64_t(bsCode), 4);
        out.put(uint64_t(rateCode), 4);
        out.put(uint64_t(assign), 4);
        out.put(bits == 16 ? 4 : 6, 3);
        out.put(0, 1);
        PutUtf8(out, frameNo);
        if (bsCode == 7) out.put(uint64_t(n - 1), 16);
        if (rateCode == 13) out.put(uint64_t(sampleRate), 16);
        if (rateCode == 14) out.put(uint64_t(sampleRate / 10), 16);
        out.put(Crc8(out.buf.data() + frameStart, out.bytes() - frameStart), 8);
        for (int c = 0; c < nch; ++c) Encode(out, data[c], n, bps[c], plans[c], e);
        out.align();
        out.put(Crc16(out.buf.data() + frameStart, out.bytes() - frameStart), 16);
        const uint32_t fsz = uint32_t(out.bytes() - frameStart);
        minFrame = std::min(minFrame, fsz);
        maxFrame = std::max(maxFrame, fsz);
    }

    BitWriter head;
    head.put('f', 8); head.put('L', 8); head.put('a', 8); head.put('C', 8);
    head.put(1, 1); head.put(0, 7); head.put(34, 24);                       // last block, STREAMINFO, 34 bytes
    const int minBlock = frames >= kBlock ? kBlock : int(std::max<int64_t>(16, frames));
    head.put(uint64_t(minBlock), 16);
    head.put(uint64_t(frames >= kBlock ? kBlock : minBlock), 16);
    head.put(frames > 0 ? minFrame : 0, 24);
    head.put(maxFrame, 24);
    head.put(uint64_t(sampleRate), 20);
    head.put(uint64_t(nch - 1), 3);
    head.put(uint64_t(bits - 1), 5);
    head.put(uint64_t(frames) >> 32, 4);
    head.put(uint64_t(frames) & 0xFFFFFFFFu, 32);
    uint8_t sig[16];
    md5.final(sig);
    for (uint8_t b : sig) head.put(b, 8);

    FILE* f = OpenWrite(pathUtf8);
    if (!f) return fail("cannot create the file");
    bool ok = std::fwrite(head.buf.data(), 1, head.buf.size(), f) == head.buf.size();
    ok = ok && std::fwrite(out.buf.data(), 1, out.buf.size(), f) == out.buf.size();
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) return fail("write failed (disk full?)");
    return true;
}

} // namespace rm
