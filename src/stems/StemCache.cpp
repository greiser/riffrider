#include "stems/StemCache.h"
#include "app/AppContext.h"

#include <wx/dir.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/ffile.h>
#include <wx/log.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>

namespace rm {

// ---------------------------------------------------------------------------
// SHA-256 (FIPS 180-4), small portable implementation.
// ---------------------------------------------------------------------------
namespace {

// --- minimal extraction from the flat stems.json written by separate.py ---------
std::string JsonRaw(const std::string& js, const std::string& key)
{
    const std::string pat = "\"" + key + "\"";
    size_t p = js.find(pat);
    if (p == std::string::npos) return {};
    p = js.find(':', p + pat.size());
    if (p == std::string::npos) return {};
    ++p;
    while (p < js.size() && std::isspace(static_cast<unsigned char>(js[p]))) ++p;
    if (p >= js.size()) return {};
    size_t e = p;
    if (js[p] == '"') {
        e = p + 1;
        while (e < js.size() && js[e] != '"') e += (js[e] == '\\') ? 2 : 1;
        return js.substr(p, e - p + 1);
    }
    if (js[p] == '[') { e = js.find(']', p); return e == std::string::npos ? std::string{} : js.substr(p, e - p + 1); }
    while (e < js.size() && js[e] != ',' && js[e] != '}' && js[e] != '\n') ++e;
    return js.substr(p, e - p);
}

std::string Unquote(std::string s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    if (s.size() >= 2 && s.front() == '"' && s.back() == '"') s = s.substr(1, s.size() - 2);
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) { ++i; out += s[i] == 'n' ? '\n' : s[i]; }
        else out += s[i];
    }
    return out;
}

std::vector<std::string> JsonStringArray(const std::string& raw)
{
    std::vector<std::string> v;
    size_t p = 0;
    while ((p = raw.find('"', p)) != std::string::npos) {
        const size_t e = raw.find('"', p + 1);
        if (e == std::string::npos) break;
        v.push_back(raw.substr(p + 1, e - p - 1));
        p = e + 1;
    }
    return v;
}

wxString W(const std::string& s) { return wxString::FromUTF8(s); }

} // namespace

class Sha256Stream::Impl {
public:
    Impl() { reset(); }
    void reset()
    {
        static const uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                         0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
        std::memcpy(m_h, init, sizeof m_h);
        m_len = 0;
        m_fill = 0;
    }
    void update(const uint8_t* p, size_t n)
    {
        m_len += n;
        if (m_fill) {
            const size_t take = std::min(n, size_t(64) - m_fill);
            std::memcpy(m_buf + m_fill, p, take);
            m_fill += take; p += take; n -= take;
            if (m_fill == 64) { block(m_buf); m_fill = 0; }
        }
        while (n >= 64) { block(p); p += 64; n -= 64; }
        if (n) { std::memcpy(m_buf, p, n); m_fill = n; }
    }
    std::string hex()
    {
        const uint64_t bits = m_len * 8;
        const uint8_t pad = 0x80;
        update(&pad, 1);
        const uint8_t zero = 0;
        while (m_fill != 56) update(&zero, 1);
        uint8_t lenBytes[8];
        for (int i = 0; i < 8; ++i) lenBytes[i] = uint8_t(bits >> (56 - 8 * i));
        update(lenBytes, 8);
        static const char* digits = "0123456789abcdef";
        std::string s;
        for (uint32_t w : m_h)
            for (int i = 28; i >= 0; i -= 4) s += digits[(w >> i) & 15];
        return s;
    }

private:
    static uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
    void block(const uint8_t* p)
    {
        static const uint32_t k[64] = {
            0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
            0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
            0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
            0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
            0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
            0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
            0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
            0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = uint32_t(p[4 * i]) << 24 | uint32_t(p[4 * i + 1]) << 16 | uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = m_h[0], b = m_h[1], c = m_h[2], d = m_h[3], e = m_h[4], f = m_h[5], g = m_h[6], h = m_h[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + k[i] + w[i];
            const uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
            h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
        }
        m_h[0] += a; m_h[1] += b; m_h[2] += c; m_h[3] += d; m_h[4] += e; m_h[5] += f; m_h[6] += g; m_h[7] += h;
    }

    uint32_t m_h[8];
    uint64_t m_len = 0;
    uint8_t m_buf[64];
    size_t m_fill = 0;
};

Sha256Stream::Sha256Stream() : m(new Impl) {}
Sha256Stream::~Sha256Stream() { delete m; }
void Sha256Stream::update(const void* p, size_t n) { m->update(static_cast<const uint8_t*>(p), n); }
std::string Sha256Stream::hex() { return m->hex(); }

std::string Sha256Hex(const void* data, size_t size)
{
    Sha256Stream h;
    h.update(data, size);
    return h.hex();
}

std::string HashFileSha256(const std::string& pathUtf8, const std::atomic<bool>* cancel)
{
    wxLogNull quiet;
    wxFFile f(W(pathUtf8), "rb");
    if (!f.IsOpened()) return {};
    Sha256Stream h;
    std::unique_ptr<uint8_t[]> buf(new uint8_t[1 << 20]);
    for (;;) {
        if (cancel && cancel->load()) return {};
        const size_t n = f.Read(buf.get(), 1 << 20);
        if (n) h.update(buf.get(), n);
        if (n < (1u << 20)) {
            if (f.Error()) return {};
            break;
        }
    }
    return h.hex();
}

std::string StemSet::stemPath(const std::string& name) const
{
    return (W(dir) + wxFILE_SEP_PATH + W(name) + ".wav").utf8_string();
}

namespace StemCache {

std::string Root()
{
    return (W(AppContext::Get().cacheDir()) + wxFILE_SEP_PATH + "stems").utf8_string();
}

std::string SongDir(const std::string& hash) { return (W(Root()) + wxFILE_SEP_PATH + W(hash)).utf8_string(); }

std::string VariantName(const std::string& model, int shifts)
{
    return shifts == 1 ? model : model + "-s" + std::to_string(shifts);
}

std::string VariantDir(const std::string& hash, const std::string& model, int shifts)
{
    return (W(SongDir(hash)) + wxFILE_SEP_PATH + W(VariantName(model, shifts))).utf8_string();
}

uint64_t DirBytes(const std::string& dirUtf8)
{
    wxArrayString files;
    if (!wxDir::Exists(W(dirUtf8))) return 0;
    wxDir::GetAllFiles(W(dirUtf8), &files, wxEmptyString, wxDIR_FILES | wxDIR_DIRS);
    uint64_t total = 0;
    for (const auto& f : files) {
        const wxULongLong sz = wxFileName::GetSize(f);
        if (sz != wxInvalidSize) total += sz.GetValue();
    }
    return total;
}

std::optional<StemSet> Read(const std::string& variantDir)
{
    const wxString manifest = W(variantDir) + wxFILE_SEP_PATH + "stems.json";
    if (!wxFileName::FileExists(manifest)) return std::nullopt;
    wxLogNull quiet;
    wxFFile f(manifest, "rb");
    if (!f.IsOpened()) return std::nullopt;
    wxString content;
    if (!f.ReadAll(&content, wxConvUTF8)) return std::nullopt;
    const std::string js = content.utf8_string();

    StemSet s;
    s.dir = variantDir;
    s.model = Unquote(JsonRaw(js, "model"));
    s.sources = JsonStringArray(JsonRaw(js, "sources"));
    s.frames = std::atoll(JsonRaw(js, "frames").c_str());
    s.sampleRate = std::atoi(JsonRaw(js, "sample_rate").c_str());
    const std::string sh = JsonRaw(js, "shifts");
    s.shifts = sh.empty() ? 1 : std::atoi(sh.c_str());
    s.seconds = std::atof(JsonRaw(js, "seconds").c_str());
    s.reconstructionDb = std::atof(JsonRaw(js, "reconstruction_db").c_str());
    s.created = Unquote(JsonRaw(js, "created"));
    if (s.model.empty() || s.sources.empty() || s.frames <= 0 || s.sampleRate <= 0) return std::nullopt;
    // A stem's name becomes a file name in this folder: plain names only, never a path out of it.
    if (s.sources.size() > 32) return std::nullopt;
    for (const auto& name : s.sources) {
        if (name.empty() || name.size() > 64) return std::nullopt;
        for (const char c : name)
            if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-')) return std::nullopt;
    }
    for (const auto& name : s.sources)
        if (!wxFileName::FileExists(W(s.stemPath(name)))) return std::nullopt;
    s.bytes = DirBytes(variantDir);
    return s;
}

std::vector<StemSet> Find(const std::string& hash, const std::string& preferredModel)
{
    std::vector<StemSet> out;
    const wxString song = W(SongDir(hash));
    wxDir d(song);
    if (!wxDir::Exists(song) || !d.IsOpened()) return out;
    wxString name;
    for (bool ok = d.GetFirst(&name, wxEmptyString, wxDIR_DIRS); ok; ok = d.GetNext(&name)) {
        if (name.StartsWith(".")) continue;
        if (auto s = Read((song + wxFILE_SEP_PATH + name).utf8_string())) out.push_back(std::move(*s));
    }
    std::sort(out.begin(), out.end(), [&](const StemSet& a, const StemSet& b) {
        const bool pa = a.model == preferredModel, pb = b.model == preferredModel;
        if (pa != pb) return pa;
        if (a.sources.size() != b.sources.size()) return a.sources.size() < b.sources.size();
        return a.shifts > b.shifts;
    });
    return out;
}

bool DeleteSong(const std::string& hash)
{
    if (hash.empty()) return false;
    const wxString dir = W(SongDir(hash));
    if (!wxDir::Exists(dir)) return true;
    return wxFileName::Rmdir(dir, wxPATH_RMDIR_RECURSIVE);
}

void CleanupStale(const std::string& hash)
{
    const wxString song = W(SongDir(hash));
    wxDir d(song);
    if (!wxDir::Exists(song) || !d.IsOpened()) return;
    wxString name;
    wxArrayString stale;
    const time_t now = std::time(nullptr);
    for (bool ok = d.GetFirst(&name, ".tmp-*", wxDIR_DIRS | wxDIR_HIDDEN); ok; ok = d.GetNext(&name)) {
        const wxString full = song + wxFILE_SEP_PATH + name;
        if (now - wxFileModificationTime(full) > 600) stale.push_back(full);
    }
    for (const auto& s : stale) wxFileName::Rmdir(s, wxPATH_RMDIR_RECURSIVE);
}

} // namespace StemCache
namespace {
std::string SpeedFile() { return StemCache::Root() + "/speed.txt"; }
std::vector<std::pair<int, double>> ReadSpeeds()
{
    std::vector<std::pair<int, double>> v;
    wxFFile ff;
    if (wxFileName::FileExists(wxString::FromUTF8(SpeedFile())) && ff.Open(wxString::FromUTF8(SpeedFile()), "rb")) {
        int s = 0;
        double x = 0;
        while (std::fscanf(ff.fp(), "%d %lf", &s, &x) == 2)
            if (x > 0 && x < 1e4) v.emplace_back(s, x);
    }
    return v;
}
} // namespace

void StemCache::RecordSpeed(int shifts, double secondsPerUnit)
{
    if (!(secondsPerUnit > 0) || secondsPerUnit > 1e4) return;
    shifts = shifts >= 2 ? 2 : 1;
    auto v = ReadSpeeds();
    bool found = false;
    for (auto& [s, x] : v)
        if (s == shifts) { x = 0.5 * x + 0.5 * secondsPerUnit; found = true; }   // running average, recent-weighted
    if (!found) v.emplace_back(shifts, secondsPerUnit);
    wxFileName::Mkdir(wxString::FromUTF8(Root()), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    wxFFile ff;
    if (ff.Open(wxString::FromUTF8(SpeedFile()), "wb"))
        for (auto& [s, x] : v) std::fprintf(ff.fp(), "%d %.3f\n", s, x);
}

std::optional<double> StemCache::MeasuredSpeed(int shifts)
{
    shifts = shifts >= 2 ? 2 : 1;
    for (auto& [s, x] : ReadSpeeds())
        if (s == shifts) return x;
    return std::nullopt;
}

} // namespace rm
