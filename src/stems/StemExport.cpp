#include "stems/StemExport.h"
#include "app/Env.h"
#include "app/FileOps.h"

#include <wx/filename.h>

#include "audio/AudioSource.h"
#include "audio/PlaybackEngine.h"
#include "stems/FlacWriter.h"
#include "stems/StemMixer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <set>

#ifdef _WIN32
#include <windows.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif

namespace rm {
namespace fs = std::filesystem;

namespace {

fs::path U8Path(const std::string& s)
{
#ifdef _WIN32
    const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), nullptr, 0);
    std::wstring w(size_t(std::max(0, len)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), int(s.size()), w.data(), len);
    return fs::path(w);
#else
    return fs::path(s);
#endif
}

std::string PathU8(const fs::path& p)
{
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}

FILE* OpenWrite(const std::string& path)
{
#ifdef _WIN32
    return _wfopen(U8Path(path).c_str(), L"wb");
#else
    return std::fopen(path.c_str(), "wb");
#endif
}

void Le16(std::vector<uint8_t>& b, uint32_t v) { b.push_back(uint8_t(v)); b.push_back(uint8_t(v >> 8)); }
void Le32(std::vector<uint8_t>& b, uint32_t v) { Le16(b, v & 0xFFFF); Le16(b, v >> 16); }
void Tag(std::vector<uint8_t>& b, const char* t) { b.insert(b.end(), t, t + 4); }

// Exactly the integer each format stores for a float sample (soundfile convention: x * 2^(bits-1)).
inline int32_t Quantize(float v, int bits, int64_t* clipped)
{
    const double scale = double(int64_t(1) << (bits - 1));
    const double q = std::nearbyint(double(v) * scale);
    if (q > scale - 1) { if (clipped) ++*clipped; return int32_t(scale - 1); }
    if (q < -scale) { if (clipped) ++*clipped; return int32_t(-scale); }
    return int32_t(q);
}

bool WriteWav(const std::string& path, const float* x, int64_t frames, int sr, int bits, bool isFloat, int64_t* clipped,
              std::string* err)
{
    const int bytesPer = bits / 8;
    const uint64_t dataBytes = uint64_t(frames) * kChannels * bytesPer;
    if (dataBytes > 0xFFFFFF00ull) { if (err) *err = "file too large for WAV (over 4 GB)"; return false; }
    std::vector<uint8_t> h;
    Tag(h, "RIFF");
    Le32(h, uint32_t(4 + (8 + 16) + (isFloat ? 12 : 0) + 8 + dataBytes));
    Tag(h, "WAVE");
    Tag(h, "fmt ");
    Le32(h, 16);
    Le16(h, isFloat ? 3 : 1);
    Le16(h, kChannels);
    Le32(h, uint32_t(sr));
    Le32(h, uint32_t(sr * kChannels * bytesPer));
    Le16(h, uint16_t(kChannels * bytesPer));
    Le16(h, uint16_t(bits));
    if (isFloat) { Tag(h, "fact"); Le32(h, 4); Le32(h, uint32_t(frames)); }
    Tag(h, "data");
    Le32(h, uint32_t(dataBytes));
    FILE* f = OpenWrite(path);
    if (!f) { if (err) *err = "cannot create " + path; return false; }
    bool ok = std::fwrite(h.data(), 1, h.size(), f) == h.size();
    std::vector<uint8_t> buf;
    const int64_t total = frames * kChannels;
    for (int64_t i = 0; i < total && ok;) {
        const int64_t n = std::min<int64_t>(int64_t(1) << 16, total - i);
        buf.resize(size_t(n) * bytesPer);
        uint8_t* p = buf.data();
        if (isFloat) std::memcpy(p, x + i, size_t(n) * 4);
        else
            for (int64_t k = 0; k < n; ++k) {
                const uint32_t q = uint32_t(Quantize(x[i + k], bits, clipped));
                for (int b = 0; b < bytesPer; ++b) *p++ = uint8_t(q >> (8 * b));
            }
        ok = std::fwrite(buf.data(), 1, buf.size(), f) == buf.size();
        i += n;
    }
    ok = (std::fclose(f) == 0) && ok;
    if (!ok && err) *err = "write failed (disk full?)";
    return ok;
}

#ifdef _WIN32
bool RunProcess(const std::wstring& cmdLine, std::string* err)
{
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::wstring cmd = cmdLine;
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS,
                        nullptr, nullptr, &si, &pi)) {
        if (err) *err = "cannot start ffmpeg";
        return false;
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (code != 0 && err) *err = "ffmpeg failed (exit code " + std::to_string(code) + ")";
    return code == 0;
}
#else
// Starts the program with its arguments as a list: no shell reads them, so no character of a file name
// ($, backtick, quote) can run a command or add an argument.
bool RunProcess(const std::vector<std::string>& args, std::string* err)
{
    std::vector<char*> argv;
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawn(&pid, argv[0], nullptr, nullptr, argv.data(), environ) != 0) {
        if (err) *err = "cannot start ffmpeg";
        return false;
    }
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) { if (err) *err = "ffmpeg failed"; return false; }
    }
    const bool ok = WIFEXITED(status) && WEXITSTATUS(status) == 0;
    if (!ok && err) *err = "ffmpeg failed";
    return ok;
}
#endif

bool WriteMp3(const std::string& path, const float* x, int64_t frames, int sr, int kbps, int64_t* clipped,
              std::string* err)
{
    const std::string ff = FindFfmpeg();
    if (ff.empty()) { if (err) *err = "MP3 needs ffmpeg, which was not found"; return false; }
    for (int64_t i = 0; i < frames * kChannels; ++i)
        if (std::fabs(x[i]) > 1.f && clipped) ++*clipped;
    // A folder of its own for the intermediate WAV: nobody else can put a file or a link of that name there first.
    const wxString tmpDir = CreatePrivateTempDir("riffrider_export");
    if (tmpDir.empty()) { if (err) *err = "cannot create a temp folder"; return false; }
    struct TempDirGuard { wxString dir; ~TempDirGuard() { RemovePrivateTempDir(dir); } } const cleanup{tmpDir};
    const std::string tmpU8 = (tmpDir + wxFILE_SEP_PATH + "export.wav").utf8_string();
    const fs::path tmp = U8Path(tmpU8);
    if (!WriteWav(tmpU8, x, frames, sr, 32, true, nullptr, err)) return false;
    bool ok = false;
#ifdef _WIN32
    const std::wstring cmd = L"\"" + U8Path(ff).wstring() + L"\" -hide_banner -loglevel error -nostdin -y -i \"" +
                             tmp.wstring() + L"\" -c:a libmp3lame -b:a " + std::to_wstring(kbps) + L"k -f mp3 \"" +
                             U8Path(path).wstring() + L"\"";
    ok = RunProcess(cmd, err);
#else
    (void)tmp;
    ok = RunProcess({ff, "-hide_banner", "-loglevel", "error", "-nostdin", "-y", "-i", tmpU8, "-c:a", "libmp3lame",
                     "-b:a", std::to_string(kbps) + "k", "-f", "mp3", path}, err);
#endif
    return ok;
}

std::string Lower(std::string s)
{
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string Sanitize(std::string s)
{
    for (auto& c : s)
        if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32) c = '-';
    while (!s.empty() && (s.back() == ' ' || s.back() == '.')) s.pop_back();
    return s;
}

std::string TimeTag(int64_t f, int sr)
{
    const double s = double(f) / sr;
    const int m = int(s / 60);
    char b[32];
    std::snprintf(b, sizeof b, "%dm%06.3fs", m, s - 60.0 * m);
    return b;
}

std::string Suffix(const StemExportOptions& o, int sr)
{
    std::vector<std::string> tags;
    if (o.rangeIsLoop && o.end > o.start) tags.push_back("loop " + TimeTag(o.start, sr) + "-" + TimeTag(o.end, sr));
    const bool speed = o.applySpeed && std::fabs(o.speed - 1.0) > 1e-9;
    const bool pitch = o.applySpeed && std::fabs(o.pitch) > 1e-9;
    char b[64];
    if (speed) { std::snprintf(b, sizeof b, "%g%% speed", std::round(o.speed * 1000.0) / 10.0); tags.push_back(b); }
    if (pitch) {
        const int cents = int(std::lround(o.pitch * 100.0));
        if (cents % 100 == 0) std::snprintf(b, sizeof b, "pitch %+d st", cents / 100);
        else std::snprintf(b, sizeof b, "pitch %+d c", cents);
        tags.push_back(b);
    }
    if (tags.empty()) return {};
    std::string s = " (";
    for (size_t i = 0; i < tags.size(); ++i) s += (i ? ", " : "") + tags[i];
    return s + ")";
}

// One output file: which stems, with which gains.
struct Part {
    std::vector<int> stems;
    std::vector<float> gl, gr;
};

std::vector<Part> PlanParts(const StemExportOptions& o, const StemMixSnapshot& s)
{
    std::vector<Part> parts;
    auto gains = [&](int i, bool combined, float& l, float& r) {
        if (!o.applyMix) { l = r = 1.f; return; }
        const bool on = !combined || s.audible[size_t(i)];
        l = on ? s.gainL[size_t(i)] : 0.f;
        r = on ? s.gainR[size_t(i)] : 0.f;
    };
    if (o.combined) {
        Part p;
        for (int i : o.stems) { float l, r; gains(i, true, l, r); p.stems.push_back(i); p.gl.push_back(l); p.gr.push_back(r); }
        parts.push_back(std::move(p));
    } else {
        for (int i : o.stems) { Part p; float l, r; gains(i, false, l, r); p.stems = {i}; p.gl = {l}; p.gr = {r}; parts.push_back(std::move(p)); }
    }
    return parts;
}

bool IntegerFormat(ExportFormat f)
{
    return f == ExportFormat::Wav16 || f == ExportFormat::Wav24 || f == ExportFormat::Flac16 || f == ExportFormat::Flac24;
}

} // namespace

// ---------------------------------------------------------------------------------------------

const std::vector<ExportFormatInfo>& ExportFormats()
{
    static const std::vector<ExportFormatInfo> v = {
        {ExportFormat::Wav16, "wav16", "WAV 16-bit", "wav", 16},
        {ExportFormat::Wav24, "wav24", "WAV 24-bit", "wav", 24},
        {ExportFormat::Wav32f, "wav32f", "WAV 32-bit float", "wav", 32},
        {ExportFormat::Flac16, "flac16", "FLAC 16-bit", "flac", 16},
        {ExportFormat::Flac24, "flac24", "FLAC 24-bit", "flac", 24},
        {ExportFormat::Mp3, "mp3", "MP3 320 kbps", "mp3", 0},
    };
    return v;
}

const ExportFormatInfo& FormatInfo(ExportFormat f)
{
    for (const auto& i : ExportFormats()) if (i.format == f) return i;
    return ExportFormats().front();
}

bool ParseExportFormat(const std::string& id, ExportFormat& out)
{
    const std::string l = Lower(id);
    for (const auto& i : ExportFormats())
        if (l == i.id) { out = i.format; return true; }
    if (l == "wav") { out = ExportFormat::Wav24; return true; }
    if (l == "flac") { out = ExportFormat::Flac24; return true; }
    if (l == "wav32" || l == "float") { out = ExportFormat::Wav32f; return true; }
    return false;
}

StemMixSnapshot StemMixSnapshot::From(const StemMixer& m)
{
    StemMixSnapshot s;
    s.offset = m.stemOffset();
    s.length = m.length();
    s.sampleRate = m.sampleRate();
    for (int i = 0; i < m.stemCount(); ++i) {
        s.names.push_back(m.name(i));
        s.stems.push_back(m.stem(i));
        const float v = std::clamp(m.volume(i), 0.f, StemMixer::kMaxVolume);
        const float p = std::clamp(m.pan(i), -1.f, 1.f);
        s.gainL.push_back(v * std::min(1.f, 1.f - p));     // same balance law as StemMixer
        s.gainR.push_back(v * std::min(1.f, 1.f + p));
        s.audible.push_back(m.audible(i));
    }
    return s;
}

std::string StemLabel(const std::string& stem)
{
    if (stem == "piano") return "Keys";
    std::string s = stem;
    if (!s.empty()) s[0] = char(std::toupper(static_cast<unsigned char>(s[0])));
    return s;
}

std::string CombinedLabel(const StemMixSnapshot& s, const std::vector<int>& stems)
{
    const size_t n = s.names.size();
    std::set<int> sel(stems.begin(), stems.end());
    if (sel.size() == n && n > 1) return "All stems mix";
    if (sel.size() == 1) return StemLabel(s.names[size_t(*sel.begin())]);
    if (n >= 4 && sel.size() + 2 >= n) {
        std::string missing;
        for (size_t i = 0; i < n; ++i)
            if (!sel.count(int(i))) missing += (missing.empty() ? "" : " and ") + Lower(StemLabel(s.names[i]));
        return "Mix without " + missing;
    }
    std::string l;
    for (int i : stems) l += (l.empty() ? "" : " + ") + StemLabel(s.names[size_t(i)]);
    return l + " mix";
}

std::vector<std::string> PlannedFileNames(const StemExportOptions& o, const StemMixSnapshot& s)
{
    const std::string ext = std::string(".") + FormatInfo(o.format).ext;
    const std::string base = Sanitize(o.baseName.empty() ? std::string("Song") : o.baseName);
    const std::string suf = Suffix(o, s.sampleRate);
    std::vector<std::string> v;
    if (o.combined) v.push_back(Sanitize(base + " - " + CombinedLabel(s, o.stems) + suf) + ext);
    else
        for (int i : o.stems) v.push_back(Sanitize(base + " - " + StemLabel(s.names[size_t(i)]) + suf) + ext);
    return v;
}

std::vector<std::string> UniqueFileNames(const StemExportOptions& o, const StemMixSnapshot& s)
{
    std::vector<std::string> v = PlannedFileNames(o, s);
    std::set<std::string> taken;
    const fs::path dir = U8Path(o.outDir);
    for (auto& name : v) {
        const std::string stem = name.substr(0, name.rfind('.')), ext = name.substr(name.rfind('.'));
        std::string cand = name;
        std::error_code ec;
        for (int k = 2; taken.count(Lower(cand)) || fs::exists(dir / U8Path(cand), ec); ++k)
            cand = stem + " (" + std::to_string(k) + ")" + ext;
        taken.insert(Lower(cand));
        name = cand;
    }
    return v;
}

double PlannedPeak(const StemExportOptions& oIn, const StemMixSnapshot& s)
{
    StemExportOptions o = oIn;
    if (o.end <= o.start) { o.start = 0; o.end = s.length; }
    double peak = 0;
    std::vector<double> acc;
    for (const Part& p : PlanParts(o, s)) {
        const int64_t chunk = 1 << 16;
        for (int64_t c0 = o.start; c0 < o.end; c0 += chunk) {
            const int64_t n = std::min(chunk, o.end - c0);
            acc.assign(size_t(n) * kChannels, 0.0);
            for (size_t k = 0; k < p.stems.size(); ++k) {
                const AudioData& st = *s.stems[size_t(p.stems[k])];
                const double gl = p.gl[k], gr = p.gr[k];
                const int64_t a = std::max<int64_t>(0, c0 - s.offset), b = std::min<int64_t>(st.frames(), c0 + n - s.offset);
                const float* x = st.samples.data();
                for (int64_t si = a; si < b; ++si) {
                    const size_t t = size_t(si + s.offset - c0);
                    acc[2 * t] += gl * x[2 * si];
                    acc[2 * t + 1] += gr * x[2 * si + 1];
                }
            }
            for (double v : acc) peak = std::max(peak, std::fabs(v));
        }
    }
    return peak;
}

bool WriteExportFile(const std::string& path, const float* x, int64_t frames, int sr, ExportFormat f, int kbps,
                     int64_t* clipped, std::string* err)
{
    switch (f) {
    case ExportFormat::Wav16: return WriteWav(path, x, frames, sr, 16, false, clipped, err);
    case ExportFormat::Wav24: return WriteWav(path, x, frames, sr, 24, false, clipped, err);
    case ExportFormat::Wav32f: return WriteWav(path, x, frames, sr, 32, true, clipped, err);
    case ExportFormat::Flac16:
    case ExportFormat::Flac24: {
        const int bits = f == ExportFormat::Flac16 ? 16 : 24;
        std::vector<int32_t> pcm(size_t(frames) * kChannels);
        for (size_t i = 0; i < pcm.size(); ++i) pcm[i] = Quantize(x[i], bits, clipped);
        return WriteFlacFile(path, pcm.data(), frames, kChannels, sr, bits, err);
    }
    case ExportFormat::Mp3: return WriteMp3(path, x, frames, sr, kbps, clipped, err);
    }
    return false;
}

// ---------------------------------------------------------------------------------------------

StemExportResult StemExportJob::Run(const StemExportOptions& oIn, const StemMixSnapshot& s, std::atomic<double>* progress,
                                    const std::atomic<bool>* cancel, std::function<void(const std::string&)> stage)
{
    const auto t0 = std::chrono::steady_clock::now();
    StemExportResult res;
    StemExportOptions o = oIn;
    if (o.end <= o.start) { o.start = 0; o.end = s.length; o.rangeIsLoop = false; }
    o.start = std::clamp<int64_t>(o.start, 0, s.length);
    o.end = std::clamp<int64_t>(o.end, o.start, s.length);
    if (o.stems.empty()) { res.error = "no stems selected"; return res; }
    for (int i : o.stems)
        if (i < 0 || size_t(i) >= s.stems.size() || !s.stems[size_t(i)]) { res.error = "invalid stem"; return res; }
    if (o.end <= o.start) { res.error = "empty range"; return res; }
    if (o.format == ExportFormat::Mp3 && FindFfmpeg().empty()) {
        res.error = "MP3 export needs ffmpeg (install it or set RIFFRIDER_FFMPEG); choose WAV or FLAC instead";
        return res;
    }
    std::error_code ec;
    fs::create_directories(U8Path(o.outDir), ec);
    if (!fs::is_directory(U8Path(o.outDir), ec)) { res.error = "cannot create the folder " + o.outDir; return res; }

    const bool stretch = o.applySpeed && (std::fabs(o.speed - 1.0) > 1e-9 || std::fabs(o.pitch) > 1e-9);
    const bool quantizeStems = !stretch && IntegerFormat(o.format) && !o.avoidClip;   // avoidClip scales the float sum first
    const int bits = FormatInfo(o.format).bits;
    const int64_t len = o.end - o.start;
    const int64_t outLen = stretch ? int64_t(std::llround(double(len) / std::clamp(o.speed, kMinSpeed, kMaxSpeed))) : len;
    const std::vector<Part> parts = PlanParts(o, s);
    const std::vector<std::string> names = UniqueFileNames(o, s);
    res.framesPerFile = outLen;

    std::vector<double> prog(parts.size(), 0.0);
    std::mutex mtx;
    std::vector<std::string> errors(parts.size());
    std::vector<int64_t> clipped(parts.size(), 0);
    std::vector<std::string> paths(parts.size());
    double gainDb = 0;
    auto report = [&] {
        if (!progress) return;
        double sum = 0;
        for (double p : prog) sum += p;
        progress->store(sum / double(parts.size()));
    };
    auto setProg = [&](size_t pi, double v) {
        std::lock_guard lk(mtx);
        prog[pi] = v;
        report();
    };
    auto canceled = [&] { return cancel && cancel->load(); };
    if (stage) stage(stretch ? "Rendering at the practice speed" : "Mixing");

    auto work = [&](size_t pi) {
        const Part& p = parts[pi];
        auto data = std::make_shared<AudioData>();
        data->sampleRate = s.sampleRate;
        const int64_t pad = stretch ? s.sampleRate : 0;            // let the stretcher run out past the end
        data->samples.assign(size_t(len + pad) * kChannels, 0.f);
        float* out = data->samples.data();
        const int64_t chunk = 1 << 16;
        std::vector<double> acc;
        int64_t stemClips = 0;   // overs clipped when a stem is quantized (counted once per sample)
        for (int64_t c0 = 0; c0 < len; c0 += chunk) {
            if (canceled()) return;
            const int64_t n = std::min(chunk, len - c0);
            acc.assign(size_t(n) * kChannels, 0.0);
            for (size_t k = 0; k < p.stems.size(); ++k) {
                const AudioData& st = *s.stems[size_t(p.stems[k])];
                const double gl = p.gl[k], gr = p.gr[k];
                if (gl == 0.0 && gr == 0.0) continue;
                const int64_t sf = st.frames();
                for (int64_t t = 0; t < n; ++t) {
                    const int64_t si = o.start + c0 + t - s.offset;
                    if (si < 0 || si >= sf) continue;
                    float l = float(gl * st.samples[size_t(2 * si)]);
                    float r = float(gr * st.samples[size_t(2 * si + 1)]);
                    if (quantizeStems) {   // exactly what this stem's own file would hold
                        const double sc = double(int64_t(1) << (bits - 1));
                        l = float(Quantize(l, bits, &stemClips) / sc);
                        r = float(Quantize(r, bits, &stemClips) / sc);
                    }
                    acc[size_t(2 * t)] += l;
                    acc[size_t(2 * t + 1)] += r;
                }
            }
            for (int64_t i = 0; i < n * kChannels; ++i) out[(c0 * kChannels) + i] = float(acc[size_t(i)]);
            setProg(pi, (stretch ? 0.1 : 0.6) * double(c0 + n) / double(len));
        }
        if (o.avoidClip && o.format != ExportFormat::Wav32f && !stretch) {   // (the stretcher has its own limiter)
            float peak = 0.f;
            for (int64_t i = 0; i < len * kChannels; ++i) peak = std::max(peak, std::fabs(out[i]));
            const double limit = o.format == ExportFormat::Mp3 ? std::pow(10.0, -0.3 / 20.0)
                                                               : double((int64_t(1) << (bits - 1)) - 1) / double(int64_t(1) << (bits - 1));
            if (peak > limit) {
                const float g = float(limit / peak);
                for (int64_t i = 0; i < len * kChannels; ++i) out[i] *= g;
                std::lock_guard lk(mtx);
                gainDb = std::min(gainDb, 20.0 * std::log10(double(g)));
            }
        }
        std::vector<float> rendered;
        const float* src = out;
        if (stretch) {
            PlaybackEngine eng;   // private, no device: the same render path and stretcher as playback
            eng.setTimeStretch(CreateTimeStretch(o.stretch));
            eng.setSource(std::make_shared<BufferSource>(data));
            eng.setSpeed(std::clamp(o.speed, kMinSpeed, kMaxSpeed));
            if (RubberBandStretch* rb = AsRubberBand(eng.timeStretch())) rb->setPitchSemitones(o.pitch);
            eng.seek(0);
            rendered.reserve(size_t(outLen) * kChannels);
            const int64_t step = s.sampleRate;
            while (int64_t(rendered.size() / kChannels) < outLen) {
                if (canceled()) return;
                const int64_t want = std::min(step, outLen - int64_t(rendered.size() / kChannels));
                std::vector<float> b = eng.renderOffline(want);
                if (b.empty()) break;
                rendered.insert(rendered.end(), b.begin(), b.end());
                setProg(pi, 0.1 + 0.8 * double(rendered.size() / kChannels) / double(outLen));
            }
            rendered.resize(size_t(outLen) * kChannels, 0.f);
            data.reset();
            src = rendered.data();
        }
        if (canceled()) return;
        const fs::path final = U8Path(o.outDir) / U8Path(names[pi]);
        const fs::path part = fs::path(final).concat(L".part");
        std::string err;
        int64_t clip = 0;
        if (!WriteExportFile(PathU8(part), src, outLen, s.sampleRate, o.format, o.mp3Kbps, &clip, &err)) {
            std::error_code e2;
            fs::remove(part, e2);
            errors[pi] = names[pi] + ": " + err;
            return;
        }
        std::error_code e2;
        fs::rename(part, final, e2);
        if (e2) { fs::remove(part, e2); errors[pi] = names[pi] + ": cannot rename the finished file"; return; }
        clipped[pi] = clip + stemClips;
        paths[pi] = PathU8(final);
        setProg(pi, 1.0);
    };

    // Stems render in parallel (each has its own stretcher); keep a few cores for playback / UI.
    const unsigned hw = std::max(1u, std::thread::hardware_concurrency());
    const size_t workers = std::min<size_t>(parts.size(), std::max<size_t>(1, stretch ? hw / 2 : std::min(4u, hw / 2)));
    std::atomic<size_t> next{0};
    std::vector<std::thread> pool;
    for (size_t w = 0; w + 1 < workers; ++w)
        pool.emplace_back([&] { for (size_t i; (i = next++) < parts.size();) work(i); });
    for (size_t i; (i = next++) < parts.size();) work(i);
    for (auto& t : pool) t.join();

    res.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (canceled()) {
        for (const auto& p : paths) if (!p.empty()) fs::remove(U8Path(p), ec);   // all or nothing
        res.canceled = true;
        res.error = "canceled";
        return res;
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        if (!errors[i].empty()) { res.error += (res.error.empty() ? "" : "; ") + errors[i]; continue; }
        res.files.push_back(paths[i]);
        res.clippedSamples += clipped[i];
    }
    res.gainDb = gainDb;
    res.ok = res.error.empty();
    if (progress) progress->store(1.0);
    return res;
}

StemExportJob::~StemExportJob()
{
    cancel();
    join();
}

void StemExportJob::join()
{
    if (m_thread.joinable()) m_thread.join();
}

std::string StemExportJob::stage() const
{
    std::lock_guard lk(m_mutex);
    return m_stage;
}

bool StemExportJob::start(StemExportOptions o, StemMixSnapshot s)
{
    if (m_running.load()) return false;
    join();
    m_cancel = false;
    m_finished = false;
    m_progress = 0;
    m_running = true;
    m_result = {};
    m_thread = std::thread([this, o = std::move(o), s = std::move(s)] {
        StemExportResult r = Run(o, s, &m_progress, &m_cancel, [this](const std::string& st) {
            std::lock_guard lk(m_mutex);
            m_stage = st;
        });
        m_result = std::move(r);
        m_running = false;
        m_finished = true;
    });
    return true;
}

} // namespace rm
