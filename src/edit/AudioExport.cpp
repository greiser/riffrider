#include "edit/AudioExport.h"
#include "app/FileOps.h"
#include "app/Env.h"
#include "app/Log.h"

#include <miniaudio.h>

#include <wx/filename.h>
#include <wx/utils.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <random>
#include <thread>

namespace rm::edit {
namespace {

wxString W(const std::string& s) { return wxString::FromUTF8(s); }

std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

FILE* OpenWrite(const std::string& path)
{
#ifdef _WIN32
    return _wfopen(W(path).wc_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

wxString FfmpegExe() { return W(FindFfmpeg()); }   // absolute path or "" (app/Env.h), never the bare name

// ---------------------------------------------------------------- sample conversion

struct Quantizer {
    int bits;
    bool dither;
    std::mt19937 rng{12345};
    std::uniform_real_distribution<double> uni{-0.5, 0.5};
    int64_t clipped = 0;
    int32_t operator()(float v)
    {
        const double maxv = double((int64_t(1) << (bits - 1)) - 1);
        double x = double(v) * (maxv + 1.0);
        if (dither) x += uni(rng) + uni(rng);   // TPDF, +-1 LSB
        double r = std::nearbyint(x);
        if (r > maxv) { r = maxv; ++clipped; }
        else if (r < -maxv - 1.0) { r = -maxv - 1.0; ++clipped; }
        return int32_t(r);
    }
};

// ---------------------------------------------------------------- WAV

bool WriteWav(FILE* f, const float* x, int64_t frames, int sr, SampleType st, bool dither, int64_t& clipped)
{
    const int ch = kChannels;
    const int bytesPer = st == SampleType::S16 ? 2 : st == SampleType::S24 ? 3 : 4;
    const uint64_t dataBytes = uint64_t(frames) * ch * bytesPer;
    if (dataBytes > 0xFFFFFFFFull - 64) return false;
    auto u32 = [&](uint32_t v) { unsigned char b[4] = {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; std::fwrite(b, 1, 4, f); };
    auto u16 = [&](uint16_t v) { unsigned char b[2] = {uint8_t(v), uint8_t(v >> 8)}; std::fwrite(b, 1, 2, f); };
    std::fwrite("RIFF", 1, 4, f);
    u32(uint32_t(36 + dataBytes + (dataBytes & 1)));
    std::fwrite("WAVEfmt ", 1, 8, f);
    u32(16);
    u16(st == SampleType::F32 ? 3 : 1);
    u16(uint16_t(ch));
    u32(uint32_t(sr));
    u32(uint32_t(sr * ch * bytesPer));
    u16(uint16_t(ch * bytesPer));
    u16(uint16_t(bytesPer * 8));
    std::fwrite("data", 1, 4, f);
    u32(uint32_t(dataBytes));
    const size_t n = size_t(frames) * ch;
    if (st == SampleType::F32) {
        if (std::fwrite(x, sizeof(float), n, f) != n) return false;
    } else {
        Quantizer q{st == SampleType::S16 ? 16 : 24, dither};
        std::vector<unsigned char> buf;
        const size_t block = 65536;
        buf.resize(block * bytesPer);
        for (size_t i = 0; i < n; i += block) {
            const size_t k = std::min(block, n - i);
            unsigned char* w = buf.data();
            for (size_t j = 0; j < k; ++j) {
                const int32_t v = q(x[i + j]);
                *w++ = uint8_t(v);
                *w++ = uint8_t(v >> 8);
                if (bytesPer == 3) *w++ = uint8_t(v >> 16);
            }
            if (std::fwrite(buf.data(), 1, k * bytesPer, f) != k * bytesPer) return false;
        }
        clipped = q.clipped;
    }
    if (dataBytes & 1) std::fputc(0, f);
    return true;
}

// ---------------------------------------------------------------- FLAC encoder

class BitWriter {
public:
    void bits(uint64_t v, int n)   // n <= 57
    {
        if (n == 0) return;
        m_acc = (m_acc << n) | (v & ((uint64_t(1) << n) - 1));
        m_n += n;
        while (m_n >= 8) {
            m_n -= 8;
            m_out.push_back(uint8_t(m_acc >> m_n));
        }
    }
    void sbits(int64_t v, int n) { bits(uint64_t(v), n); }
    void unary(uint64_t q)   // q zeros then a one
    {
        while (q >= 32) { bits(0, 32); q -= 32; }
        bits(1, int(q) + 1);
    }
    void align() { if (m_n) bits(0, 8 - m_n); }
    std::vector<uint8_t>& bytes() { return m_out; }
private:
    uint64_t m_acc = 0;
    int m_n = 0;
    std::vector<uint8_t> m_out;
};

uint8_t Crc8(const uint8_t* d, size_t n)
{
    uint8_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= d[i];
        for (int b = 0; b < 8; ++b) c = uint8_t((c & 0x80) ? (c << 1) ^ 0x07 : (c << 1));
    }
    return c;
}

uint16_t Crc16(const uint8_t* d, size_t n)
{
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint16_t(d[i]) << 8;
        for (int b = 0; b < 8; ++b) c = uint16_t((c & 0x8000) ? (c << 1) ^ 0x8005 : (c << 1));
    }
    return c;
}

void FixedResidual(const int64_t* x, int n, int order, int64_t* r)
{
    for (int i = order; i < n; ++i) {
        switch (order) {
        case 0: r[i] = x[i]; break;
        case 1: r[i] = x[i] - x[i - 1]; break;
        case 2: r[i] = x[i] - 2 * x[i - 1] + x[i - 2]; break;
        case 3: r[i] = x[i] - 3 * x[i - 1] + 3 * x[i - 2] - x[i - 3]; break;
        default: r[i] = x[i] - 4 * x[i - 1] + 6 * x[i - 2] - 4 * x[i - 3] + x[i - 4]; break;
        }
    }
}

inline uint64_t Zig(int64_t v) { return (uint64_t(v) << 1) ^ uint64_t(v >> 63); }

// Best fixed order (0..4) by sum of |residual|; returns the sum.
int BestOrder(const int64_t* x, int n, uint64_t& bestSum)
{
    std::vector<int64_t> r(static_cast<size_t>(n));
    int best = 0;
    bestSum = ~0ull;
    for (int o = 0; o <= 4 && o < n; ++o) {
        FixedResidual(x, n, o, r.data());
        uint64_t s = 0;
        for (int i = o; i < n; ++i) s += uint64_t(r[i] < 0 ? -r[i] : r[i]);
        if (s < bestSum) { bestSum = s; best = o; }
    }
    return best;
}

uint64_t RiceCost(const uint64_t* u, int n, int k)
{
    uint64_t c = uint64_t(n) * (k + 1);
    for (int i = 0; i < n; ++i) c += u[i] >> k;
    return c;
}

int RiceParam(const uint64_t* u, int n, uint64_t& cost)
{
    uint64_t sum = 0;
    for (int i = 0; i < n; ++i) sum += u[i];
    int k0 = 0;
    if (n > 0) { const uint64_t mean = sum / uint64_t(n); while (k0 < 14 && (uint64_t(1) << (k0 + 1)) <= mean) ++k0; }
    int best = k0;
    cost = ~0ull;
    for (int k = std::max(0, k0 - 1); k <= std::min(14, k0 + 1); ++k) {
        const uint64_t c = RiceCost(u, n, k);
        if (c < cost) { cost = c; best = k; }
    }
    return best;
}

void EncodeSubframe(BitWriter& bw, const int64_t* x, int n, int bps)
{
    // constant block (digital silence) -> constant subframe
    bool constant = true;
    for (int i = 1; i < n && constant; ++i) constant = x[i] == x[0];
    if (constant) {
        bw.bits(0, 1); bw.bits(0, 6); bw.bits(0, 1);
        bw.sbits(x[0], bps);
        return;
    }
    uint64_t sum;
    const int order = BestOrder(x, n, sum);
    std::vector<int64_t> r(static_cast<size_t>(n));
    FixedResidual(x, n, order, r.data());
    std::vector<uint64_t> u(static_cast<size_t>(n));
    for (int i = order; i < n; ++i) u[size_t(i)] = Zig(r[size_t(i)]);
    // partition order search
    int bestP = 0;
    uint64_t bestCost = ~0ull;
    for (int p = 0; p <= 8; ++p) {
        if (n % (1 << p)) break;
        const int psize = n >> p;
        if (psize <= order) break;
        uint64_t total = 0;
        for (int part = 0; part < (1 << p); ++part) {
            const int s = part == 0 ? order : part * psize, e = (part + 1) * psize;
            uint64_t c;
            RiceParam(u.data() + s, e - s, c);
            total += c + 4;
        }
        if (total < bestCost) { bestCost = total; bestP = p; }
    }
    const uint64_t verbatimBits = uint64_t(n) * bps;
    if (bestCost + uint64_t(order) * bps + 6 >= verbatimBits) {
        bw.bits(0, 1); bw.bits(1, 6); bw.bits(0, 1);
        for (int i = 0; i < n; ++i) bw.sbits(x[i], bps);
        return;
    }
    bw.bits(0, 1); bw.bits(uint64_t(8 | order), 6); bw.bits(0, 1);
    for (int i = 0; i < order; ++i) bw.sbits(x[i], bps);
    bw.bits(0, 2);              // Rice, 4-bit parameters
    bw.bits(uint64_t(bestP), 4);
    const int psize = n >> bestP;
    for (int part = 0; part < (1 << bestP); ++part) {
        const int s = part == 0 ? order : part * psize, e = (part + 1) * psize;
        uint64_t c;
        const int k = RiceParam(u.data() + s, e - s, c);
        bw.bits(uint64_t(k), 4);
        for (int i = s; i < e; ++i) {
            bw.unary(u[size_t(i)] >> k);
            if (k) bw.bits(u[size_t(i)] & ((uint64_t(1) << k) - 1), k);
        }
    }
}

void Utf8Number(BitWriter& bw, uint64_t v)
{
    if (v < 0x80) { bw.bits(v, 8); return; }
    int n = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : 6;
    const uint64_t lead = (0xFF00u >> n) & 0xFF;
    bw.bits(lead | (v >> (6 * (n - 1))), 8);
    for (int i = n - 2; i >= 0; --i) bw.bits(0x80 | ((v >> (6 * i)) & 0x3F), 8);
}

int SampleRateCode(int sr)
{
    switch (sr) {
    case 88200: return 1; case 176400: return 2; case 192000: return 3; case 8000: return 4; case 16000: return 5;
    case 22050: return 6; case 24000: return 7; case 32000: return 8; case 44100: return 9; case 48000: return 10;
    case 96000: return 11; default: return 0;
    }
}

std::vector<uint8_t> EncodeFlacFrame(const int32_t* l, const int32_t* r, int n, uint64_t frameNo, int sr, int bps)
{
    std::vector<int64_t> L(static_cast<size_t>(n)), R(static_cast<size_t>(n)), M(static_cast<size_t>(n)), S(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        L[size_t(i)] = l[i]; R[size_t(i)] = r[i];
        M[size_t(i)] = (int64_t(l[i]) + r[i]) >> 1;
        S[size_t(i)] = int64_t(l[i]) - r[i];
    }
    uint64_t cl, cr, cm, cs;
    BestOrder(L.data(), n, cl); BestOrder(R.data(), n, cr); BestOrder(M.data(), n, cm); BestOrder(S.data(), n, cs);
    // 1 = independent, 8 = left/side, 9 = side/right, 10 = mid/side
    int mode = 1;
    uint64_t best = cl + cr;
    if (cl + cs < best) { best = cl + cs; mode = 8; }
    if (cs + cr < best) { best = cs + cr; mode = 9; }
    if (cm + cs < best) { best = cm + cs; mode = 10; }

    BitWriter bw;
    bw.bits(0xFFF8, 16);
    bw.bits(7, 4);                               // block size: 16-bit (n-1) at the end of the header
    bw.bits(uint64_t(SampleRateCode(sr)), 4);
    bw.bits(uint64_t(mode), 4);
    bw.bits(bps == 16 ? 4 : 6, 3);
    bw.bits(0, 1);
    Utf8Number(bw, frameNo);
    bw.bits(uint64_t(n - 1), 16);
    bw.bytes().push_back(Crc8(bw.bytes().data(), bw.bytes().size()));
    switch (mode) {
    case 1: EncodeSubframe(bw, L.data(), n, bps); EncodeSubframe(bw, R.data(), n, bps); break;
    case 8: EncodeSubframe(bw, L.data(), n, bps); EncodeSubframe(bw, S.data(), n, bps + 1); break;
    case 9: EncodeSubframe(bw, S.data(), n, bps + 1); EncodeSubframe(bw, R.data(), n, bps); break;
    default: EncodeSubframe(bw, M.data(), n, bps); EncodeSubframe(bw, S.data(), n, bps + 1); break;
    }
    bw.align();
    const uint16_t crc = Crc16(bw.bytes().data(), bw.bytes().size());
    bw.bytes().push_back(uint8_t(crc >> 8));
    bw.bytes().push_back(uint8_t(crc));
    return std::move(bw.bytes());
}

bool WriteFlac(FILE* f, const float* x, int64_t frames, int sr, SampleType st, bool dither, int64_t& clipped)
{
    const int bps = st == SampleType::S16 ? 16 : 24;
    const int block = 4096;
    // quantize
    std::vector<int32_t> L(static_cast<size_t>(frames)), R(static_cast<size_t>(frames));
    Quantizer q{bps, dither};
    for (int64_t i = 0; i < frames; ++i) { L[size_t(i)] = q(x[2 * i]); R[size_t(i)] = q(x[2 * i + 1]); }
    clipped = q.clipped;

    // header + STREAMINFO
    BitWriter h;
    h.bits('f', 8); h.bits('L', 8); h.bits('a', 8); h.bits('C', 8);
    h.bits(1, 1); h.bits(0, 7); h.bits(34, 24);
    h.bits(block, 16); h.bits(block, 16);
    h.bits(0, 24); h.bits(0, 24);
    h.bits(uint64_t(sr), 20); h.bits(kChannels - 1, 3); h.bits(uint64_t(bps - 1), 5);
    h.bits(uint64_t(frames) >> 32, 4); h.bits(uint64_t(frames) & 0xFFFFFFFFu, 32);
    for (int i = 0; i < 16; ++i) h.bits(0, 8);   // MD5 unknown (allowed by the spec)
    if (std::fwrite(h.bytes().data(), 1, h.bytes().size(), f) != h.bytes().size()) return false;

    const int64_t nFrames = (frames + block - 1) / block;
    std::vector<std::vector<uint8_t>> out(static_cast<size_t>(nFrames));
    const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> th;
    for (unsigned t = 0; t < hw; ++t)
        th.emplace_back([&, t] {
            for (int64_t i = t; i < nFrames; i += hw) {
                const int64_t s = i * block;
                const int n = int(std::min<int64_t>(block, frames - s));
                out[size_t(i)] = EncodeFlacFrame(L.data() + s, R.data() + s, n, uint64_t(i), sr, bps);
            }
        });
    for (auto& t : th) t.join();
    for (const auto& fr : out)
        if (std::fwrite(fr.data(), 1, fr.size(), f) != fr.size()) return false;
    return true;
}

// ---------------------------------------------------------------- resampler

double BesselI0(double x)
{
    double s = 1, t = 1;
    for (int k = 1; k < 40; ++k) { t *= (x / (2 * k)) * (x / (2 * k)); s += t; if (t < 1e-12 * s) break; }
    return s;
}

} // namespace

// ------------------------------------------------------------------------- public

std::string ExportFormat::describe() const
{
    char buf[128];
    if (container == Container::Mp3 && mp3VbrQuality >= 0)
        std::snprintf(buf, sizeof buf, "MP3 VBR V%d (about %d kbps), %d Hz", mp3VbrQuality, mp3Kbps, sampleRate);
    else if (container == Container::Mp3) std::snprintf(buf, sizeof buf, "MP3 %d kbps, %d Hz", mp3Kbps, sampleRate);
    else
        std::snprintf(buf, sizeof buf, "%s %s, %d Hz", container == Container::Wav ? "WAV" : "FLAC",
                      sample == SampleType::S16 ? "16-bit PCM" : sample == SampleType::S24 ? "24-bit PCM" : "32-bit float",
                      sampleRate);
    return buf;
}

std::string ExportFormat::extension() const
{
    return container == Container::Wav ? "wav" : container == Container::Flac ? "flac" : "mp3";
}

bool ParseFormatName(const std::string& nameIn, ExportFormat& out)
{
    std::string name = Lower(nameIn);
    int kbps = 0, vbr = -1;
    if (auto at = name.find('@'); at != std::string::npos) {
        if (at + 1 < name.size() && name[at + 1] == 'v') vbr = std::clamp(std::atoi(name.c_str() + at + 2), 0, 9);
        else kbps = std::atoi(name.c_str() + at + 1);
        name = name.substr(0, at);
    }
    if (name == "wav16" || name == "wav") { out.container = Container::Wav; out.sample = SampleType::S16; }
    else if (name == "wav24") { out.container = Container::Wav; out.sample = SampleType::S24; }
    else if (name == "wav32f" || name == "wav32" || name == "wavf") { out.container = Container::Wav; out.sample = SampleType::F32; }
    else if (name == "flac16" || name == "flac") { out.container = Container::Flac; out.sample = SampleType::S16; }
    else if (name == "flac24") { out.container = Container::Flac; out.sample = SampleType::S24; }
    else if (name == "mp3") {
        out.container = Container::Mp3;
        if (kbps) out.mp3Kbps = std::clamp(kbps, 32, 320);
        if (vbr >= 0) { out.mp3VbrQuality = vbr; out.mp3Kbps = Mp3VbrAverageKbps(vbr); }
    }
    else return false;
    return true;
}

bool FormatFromExtension(const std::string& pathUtf8, ExportFormat& out)
{
    const std::string ext = Lower(wxFileName(W(pathUtf8)).GetExt().utf8_string());
    if (ext == "wav") { out.container = Container::Wav; out.sample = SampleType::S16; return true; }
    if (ext == "flac") { out.container = Container::Flac; out.sample = SampleType::S16; return true; }
    if (ext == "mp3") { out.container = Container::Mp3; return true; }
    return false;
}

const std::vector<int>& SupportedSampleRates()
{
    static const std::vector<int> rates = {8000, 11025, 16000, 22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000};
    return rates;
}

double EstimateBytes(int64_t frames, int engineRate, const ExportFormat& fmt)
{
    const double secs = double(frames) / std::max(1, engineRate);
    if (fmt.container == Container::Mp3)
        return secs * (fmt.mp3VbrQuality >= 0 ? Mp3VbrAverageKbps(fmt.mp3VbrQuality) : fmt.mp3Kbps) * 1000.0 / 8.0;
    const double bytesPer = fmt.sample == SampleType::S16 ? 2 : fmt.sample == SampleType::S24 ? 3 : 4;
    const double pcm = secs * fmt.sampleRate * kChannels * bytesPer;
    return fmt.container == Container::Flac ? pcm * 0.62 : pcm + 44;   // FLAC: typical ~60 % on full mixes
}

std::vector<float> Resample(const float* in, int64_t frames, int srcRate, int dstRate)
{
    if (srcRate == dstRate || frames <= 0) return std::vector<float>(in, in + frames * kChannels);
    const int g = std::gcd(srcRate, dstRate);
    const int64_t L = dstRate / g, M = srcRate / g;   // output time step = M / L input samples
    const double fc = std::min(1.0, double(L) / double(M)) * 0.96;   // cutoff relative to input Nyquist
    const int T = int(std::ceil(24.0 / fc));            // half-length in input samples
    const int taps = 2 * T;
    const double beta = 9.0;
    const double i0b = BesselI0(beta);
    std::vector<float> table(size_t(L) * taps);
    for (int64_t p = 0; p < L; ++p) {
        const double frac = double(p) / double(L);
        double sum = 0;
        for (int m = 0; m < taps; ++m) {
            const double xx = frac + double(T - 1 - m);    // distance (input samples) from tap to output time
            const double a = 3.14159265358979323846 * fc * xx;
            const double sinc = std::fabs(xx) < 1e-12 ? 1.0 : std::sin(a) / a;
            const double wr = xx / double(T);
            const double win = std::fabs(wr) >= 1.0 ? 0.0 : BesselI0(beta * std::sqrt(1.0 - wr * wr)) / i0b;
            const double v = fc * sinc * win;
            table[size_t(p * taps + m)] = float(v);
            sum += v;
        }
        for (int m = 0; m < taps; ++m) table[size_t(p * taps + m)] = float(table[size_t(p * taps + m)] / sum);
    }
    const int64_t outFrames = frames * L / M;
    std::vector<float> out(size_t(outFrames) * kChannels);
    auto work = [&](int64_t j0, int64_t j1) {
        for (int64_t j = j0; j < j1; ++j) {
            const int64_t tn = j * M, n = tn / L, p = tn % L;
            const float* h = table.data() + p * taps;
            double accL = 0, accR = 0;
            const int64_t k0 = n - T + 1;
            if (k0 >= 0 && k0 + taps <= frames) {
                const float* s = in + k0 * kChannels;
                for (int m = 0; m < taps; ++m) { accL += double(h[m]) * s[2 * m]; accR += double(h[m]) * s[2 * m + 1]; }
            } else {
                for (int m = 0; m < taps; ++m) {
                    const int64_t k = k0 + m;
                    if (k < 0 || k >= frames) continue;
                    accL += double(h[m]) * in[2 * k];
                    accR += double(h[m]) * in[2 * k + 1];
                }
            }
            out[size_t(2 * j)] = float(accL);
            out[size_t(2 * j + 1)] = float(accR);
        }
    };
    const unsigned hw = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    const int64_t per = (outFrames + hw - 1) / hw;
    std::vector<std::thread> th;
    for (unsigned t = 0; t < hw; ++t) {
        const int64_t a = int64_t(t) * per, b = std::min(outFrames, a + per);
        if (a < b) th.emplace_back(work, a, b);
    }
    for (auto& t : th) t.join();
    return out;
}

bool FfmpegAvailable()
{
    static int state = -1;
    if (state < 0) {
        wxArrayString o, e;
        const wxString ffmpeg = FfmpegExe();
        const long rc = ffmpeg.empty() ? -1 : wxExecute(QuoteArg(ffmpeg) + " -hide_banner -version", o, e, wxEXEC_SYNC | wxEXEC_HIDE_CONSOLE | wxEXEC_NODISABLE);
        state = rc == 0 ? 1 : 0;
        Log("edit: ffmpeg %s", state ? "found (MP3 export available)" : "not found (MP3 export unavailable)");
    }
    return state == 1;
}

WriteResult WriteAudioFile(const std::string& pathUtf8, const AudioData& audio, const ExportFormat& fmtIn)
{
    const auto t0 = std::chrono::steady_clock::now();
    WriteResult res;
    ExportFormat fmt = fmtIn;
    if (std::find(SupportedSampleRates().begin(), SupportedSampleRates().end(), fmt.sampleRate) == SupportedSampleRates().end()) {
        res.error = "unsupported sample rate " + std::to_string(fmt.sampleRate);
        return res;
    }
    if (fmt.container == Container::Mp3 && !FfmpegAvailable()) {
        res.error = "MP3 needs ffmpeg (put ffmpeg.exe next to the app or on PATH, or set RIFFRIDER_FFMPEG)";
        return res;
    }
    if (fmt.container == Container::Mp3 && fmt.sampleRate > 48000) fmt.sampleRate = 48000;   // MPEG-1 layer III limit
    // Resample when needed.
    std::vector<float> resampled;
    const float* x = audio.samples.data();
    int64_t frames = audio.frames();
    if (fmt.sampleRate != audio.sampleRate) {
        resampled = Resample(x, frames, audio.sampleRate, fmt.sampleRate);
        x = resampled.data();
        frames = int64_t(resampled.size() / kChannels);
    }

    const wxFileName target(W(pathUtf8));
    if (!target.GetPath().empty() && !wxFileName::DirExists(target.GetPath())) {
        res.error = "folder does not exist: " + target.GetPath().utf8_string();
        return res;
    }
    const std::string tmp = pathUtf8 + ".rm-tmp";
    bool ok = false;
    if (fmt.container == Container::Mp3) {
        const std::string wav = pathUtf8 + ".rm-tmp.wav";
        FILE* f = OpenWrite(wav);
        if (!f) { res.error = "cannot write " + wav; return res; }
        int64_t clipped = 0;
        ok = WriteWav(f, x, frames, fmt.sampleRate, SampleType::F32, false, clipped);
        ok = std::fclose(f) == 0 && ok;
        if (ok) {
            const wxString cmd = wxString::Format(
                "%s -hide_banner -loglevel error -nostdin -y -i %s -c:a libmp3lame %s -f mp3 %s", QuoteArg(FfmpegExe()), QuoteArg(W(wav)),
                fmt.mp3VbrQuality >= 0 ? wxString::Format("-q:a %d", fmt.mp3VbrQuality) : wxString::Format("-b:a %dk", fmt.mp3Kbps), QuoteArg(W(tmp)));
            wxArrayString o, e;
            const long rc = wxExecute(cmd, o, e, wxEXEC_SYNC | wxEXEC_HIDE_CONSOLE | wxEXEC_NODISABLE);
            ok = rc == 0 && wxFileExists(W(tmp));
            if (!ok) res.error = "ffmpeg failed (rc=" + std::to_string(rc) + ")" + (e.empty() ? std::string() : ": " + e[0].utf8_string());
            // MP3 decoders clip overs at full scale: count them for the report.
            for (int64_t i = 0; i < frames * kChannels; ++i) if (std::fabs(x[i]) > 1.0f) ++res.clippedSamples;
        } else {
            res.error = "cannot write " + wav;
        }
        RemoveFileIfExists(W(wav));
    } else {
        FILE* f = OpenWrite(tmp);
        if (!f) { res.error = "cannot write " + pathUtf8 + " (folder read-only or file in use?)"; return res; }
        ok = fmt.container == Container::Wav ? WriteWav(f, x, frames, fmt.sampleRate, fmt.sample, fmt.dither, res.clippedSamples)
                                             : WriteFlac(f, x, frames, fmt.sampleRate, fmt.sample, fmt.dither, res.clippedSamples);
        ok = std::fclose(f) == 0 && ok;
        if (!ok) res.error = "write failed (disk full?)";
    }
    if (ok) {
        ok = wxRenameFile(W(tmp), W(pathUtf8), true);
        if (!ok) res.error = "could not replace " + pathUtf8 + " (is it open in another program?)";
    }
    if (!ok) RemoveFileIfExists(W(tmp));
    res.ok = ok;
    res.framesWritten = frames;
    res.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return res;
}

int Mp3VbrAverageKbps(int quality)
{
    static const int kAvg[10] = {245, 225, 190, 175, 165, 130, 115, 100, 85, 65};
    return kAvg[std::clamp(quality, 0, 9)];
}

namespace {

int NearestVbrQuality(int avgKbps)
{
    int best = 0;
    for (int k = 1; k < 10; ++k)
        if (std::abs(Mp3VbrAverageKbps(k) - avgKbps) < std::abs(Mp3VbrAverageKbps(best) - avgKbps)) best = k;
    return best;
}

// How an MP3 was encoded, from its first frame header and the Xing / Info / VBRI header after it.
void ProbeMp3(const std::string& pathUtf8, ProbeResult& pr)
{
    FILE* fp = nullptr;
#ifdef _WIN32
    fp = _wfopen(W(pathUtf8).wc_str(), L"rb");
#else
    fp = std::fopen(pathUtf8.c_str(), "rb");
#endif
    if (!fp) return;
    std::fseek(fp, 0, SEEK_END);
    const long long fileSize = std::ftell(fp);
    std::fseek(fp, 0, SEEK_SET);
    unsigned char id3[10] = {};
    long long start = 0;
    if (std::fread(id3, 1, 10, fp) == 10 && std::memcmp(id3, "ID3", 3) == 0) {
        start = 10 + ((id3[6] & 0x7F) << 21 | (id3[7] & 0x7F) << 14 | (id3[8] & 0x7F) << 7 | (id3[9] & 0x7F));
        if (id3[5] & 0x10) start += 10;   // footer
    }
    std::vector<unsigned char> b(1 << 16);
    std::fseek(fp, long(start), SEEK_SET);
    const size_t n = std::fread(b.data(), 1, b.size(), fp);
    std::fclose(fp);
    static const int kBr1[16] = {0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 0};
    static const int kBr2[16] = {0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160, 0};
    static const int kSr[3][3] = {{44100, 48000, 32000}, {22050, 24000, 16000}, {11025, 12000, 8000}};
    struct Hdr { int ver, br, sr, pad, mono, len; };
    auto parse = [&](size_t i, Hdr& h) -> bool {
        if (i + 4 > n || b[i] != 0xFF || (b[i + 1] & 0xE0) != 0xE0) return false;
        const int v = (b[i + 1] >> 3) & 3, layer = (b[i + 1] >> 1) & 3, bri = b[i + 2] >> 4, sri = (b[i + 2] >> 2) & 3;
        if (v == 1 || layer != 1 || bri == 0 || bri == 15 || sri == 3) return false;
        h.ver = v == 3 ? 0 : v == 2 ? 1 : 2;   // MPEG-1, 2, 2.5
        h.br = h.ver == 0 ? kBr1[bri] : kBr2[bri];
        h.sr = kSr[h.ver][sri];
        h.pad = (b[i + 2] >> 1) & 1;
        h.mono = (b[i + 3] >> 6) == 3;
        h.len = (h.ver == 0 ? 144 : 72) * h.br * 1000 / h.sr + h.pad;
        return h.len > 4;
    };
    for (size_t i = 0; i + 4 <= n; ++i) {
        Hdr h, h2;
        if (!parse(i, h)) continue;
        // A real frame is followed by another one (or is the Xing frame, which may be followed by padding).
        const bool chained = parse(i + size_t(h.len), h2) && h2.ver == h.ver && h2.sr == h.sr;
        const size_t side = h.ver == 0 ? (h.mono ? 17 : 32) : (h.mono ? 9 : 17);
        const size_t x = i + 4 + side;
        auto be32 = [&](size_t p) { return p + 4 <= n ? (uint32_t(b[p]) << 24 | uint32_t(b[p + 1]) << 16 | uint32_t(b[p + 2]) << 8 | b[p + 3]) : 0u; };
        const int spf = h.ver == 0 ? 1152 : 576;
        if (x + 8 <= n && (std::memcmp(&b[x], "Xing", 4) == 0 || std::memcmp(&b[x], "Info", 4) == 0)) {
            const bool vbr = std::memcmp(&b[x], "Xing", 4) == 0;
            const uint32_t flags = be32(x + 4);
            size_t p = x + 8;
            uint32_t frames = 0, bytes = 0, scale = 0;
            if (flags & 1) { frames = be32(p); p += 4; }
            if (flags & 2) { bytes = be32(p); p += 4; }
            if (flags & 4) p += 100;
            if (flags & 8) { scale = be32(p); p += 4; }
            if (!bytes) bytes = uint32_t(std::max<long long>(0, fileSize - start - (long long)i));
            const double secs = frames ? double(frames) * spf / h.sr : 0;
            const int avg = secs > 0 ? int(std::lround(bytes * 8.0 / secs / 1000.0)) : h.br;
            if (vbr) {
                pr.mp3Kbps = avg;
                int q = -1;
                // LAME stores 100 - 10 x V - quality; other muxers (ffmpeg) leave the field 0: use the average then.
                const bool lame = p + 4 <= n && std::memcmp(&b[p], "LAME", 4) == 0;
                if ((flags & 8) && lame && scale > 0 && scale <= 100) q = std::clamp(int(100 - scale) / 10, 0, 9);
                if (q < 0) q = NearestVbrQuality(avg);
                pr.mp3VbrQuality = q;
            } else {
                pr.mp3Kbps = h.br;   // "Info": a constant-bit-rate file written by LAME
                pr.mp3VbrQuality = -1;
            }
            return;
        }
        if (x + 18 <= n && std::memcmp(&b[i + 4 + 32], "VBRI", 4) == 0) {
            const size_t v = i + 4 + 32;
            const uint32_t bytes = be32(v + 10), frames = be32(v + 14);
            const double secs = frames ? double(frames) * spf / h.sr : 0;
            pr.mp3Kbps = secs > 0 ? int(std::lround(bytes * 8.0 / secs / 1000.0)) : h.br;
            pr.mp3VbrQuality = NearestVbrQuality(pr.mp3Kbps);
            return;
        }
        if (!chained) continue;
        pr.mp3Kbps = h.br;   // no header: constant bit rate (the first frame's)
        pr.mp3VbrQuality = -1;
        return;
    }
}

} // namespace

ProbeResult ProbeAudioFile(const std::string& pathUtf8)
{
    ProbeResult pr;
    ExportFormat f;
    pr.writable = FormatFromExtension(pathUtf8, f);
    pr.container = f.container;
    ma_decoder_config cfg = ma_decoder_config_init_default();
    ma_decoder dec;
#ifdef _WIN32
    if (ma_decoder_init_file_w(W(pathUtf8).wc_str(), &cfg, &dec) != MA_SUCCESS) return pr;
#else
    if (ma_decoder_init_file(pathUtf8.c_str(), &cfg, &dec) != MA_SUCCESS) return pr;
#endif
    ma_format fmt;
    ma_uint32 ch = 0, sr = 0;
    if (ma_decoder_get_data_format(&dec, &fmt, &ch, &sr, nullptr, 0) == MA_SUCCESS) {
        pr.ok = true;
        pr.sampleRate = int(sr);
        pr.channels = int(ch);
        pr.sample = fmt == ma_format_s16 || fmt == ma_format_u8 ? SampleType::S16
                    : fmt == ma_format_f32                      ? SampleType::F32
                                                                : SampleType::S24;
    }
    ma_decoder_uninit(&dec);
    if (pr.container == Container::Flac && pr.sample == SampleType::F32) pr.sample = SampleType::S24;
    if (pr.container == Container::Wav && pr.ok) {
        // miniaudio reports s32 for 24-bit and 32-bit PCM alike: read the header's bit depth.
        FILE* fp = nullptr;
#ifdef _WIN32
        fp = _wfopen(W(pathUtf8).wc_str(), L"rb");
#else
        fp = std::fopen(pathUtf8.c_str(), "rb");
#endif
        if (fp) {
            unsigned char hdr[4096] = {};
            const size_t n = std::fread(hdr, 1, sizeof hdr, fp);
            std::fclose(fp);
            for (size_t i = 12; i + 24 <= n; ++i) {
                if (std::memcmp(hdr + i, "fmt ", 4) == 0) {
                    const int tag = hdr[i + 8] | (hdr[i + 9] << 8);
                    const int bits = hdr[i + 22] | (hdr[i + 23] << 8);
                    pr.sample = (tag == 3 || (tag == 0xFFFE && bits == 32 && fmt == ma_format_f32)) ? SampleType::F32
                                : bits <= 16 ? SampleType::S16 : SampleType::S24;
                    break;
                }
            }
        }
    }
    if (pr.container == Container::Mp3 && pr.writable) ProbeMp3(pathUtf8, pr);
    if (std::find(SupportedSampleRates().begin(), SupportedSampleRates().end(), pr.sampleRate) == SupportedSampleRates().end())
        pr.sampleRate = kEngineSampleRate;
    return pr;
}

} // namespace rm::edit
