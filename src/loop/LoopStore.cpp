#include "loop/LoopStore.h"
#include "app/AppContext.h"

#include <wx/file.h>
#include <wx/fileconf.h>
#include <wx/filename.h>
#include <wx/wfstream.h>

#include <algorithm>
#include <cstdio>

namespace rm {

namespace {
constexpr long kMaxStoredSections = 1000;   // far more than a song has
}

std::string SongKey(const std::string& pathUtf8)
{
    wxFile f;
    if (!f.Open(wxString::FromUTF8(pathUtf8))) return {};
    const wxFileOffset size = f.Length();
    uint64_t h = 1469598103934665603ULL;
    auto mix = [&h](const unsigned char* p, size_t n) {
        for (size_t i = 0; i < n; ++i) { h ^= p[i]; h *= 1099511628211ULL; }
    };
    mix(reinterpret_cast<const unsigned char*>(&size), sizeof(size));
    std::vector<unsigned char> buf(256 * 1024);
    ssize_t n = f.Read(buf.data(), buf.size());
    if (n > 0) mix(buf.data(), size_t(n));
    if (size > wxFileOffset(buf.size() * 2)) {
        f.Seek(size - wxFileOffset(buf.size()));
        n = f.Read(buf.data(), buf.size());
        if (n > 0) mix(buf.data(), size_t(n));
    }
    char out[17];
    std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(h));
    return out;
}

std::string SongStatePath(const std::string& pathUtf8)
{
    const std::string key = SongKey(pathUtf8);
    if (key.empty()) return {};
    wxFileName fn(wxString::FromUTF8(AppContext::Get().cacheDir()), "");
    fn.AppendDir("loops");
    fn.Mkdir(wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    fn.SetFullName(wxString::FromUTF8(key) + ".ini");
    return fn.GetFullPath().utf8_string();
}

bool LoadSongLoopState(const std::string& pathUtf8, SongLoopState& st)
{
    st = SongLoopState{};
    const std::string p = SongStatePath(pathUtf8);
    if (p.empty() || !wxFileExists(wxString::FromUTF8(p))) return false;
    wxFileInputStream in(wxString::FromUTF8(p));
    if (!in.IsOk()) return false;
    wxFileConfig cfg(in, wxConvUTF8);
    wxString s;
    st.analyzed = cfg.ReadBool("/song/analyzed", false);
    st.downbeat = int(cfg.ReadLong("/song/downbeat", -1));
    st.beatsPerBar = int(cfg.ReadLong("/song/beatsPerBar", 0));
    cfg.Read("/loop/a", &s); st.loopA = std::strtoll(s.utf8_str(), nullptr, 10);
    cfg.Read("/loop/b", &s); st.loopB = std::strtoll(s.utf8_str(), nullptr, 10);
    st.loopOn = cfg.ReadBool("/loop/on", false);
    st.zeroCross = cfg.ReadBool("/loop/zeroCross", false);
    st.countInBeats = int(cfg.ReadLong("/trainer/countInBeats", 0));
    st.countInEveryPass = cfg.ReadBool("/trainer/countInEveryPass", false);
    st.speedUp = cfg.ReadBool("/trainer/speedUp", false);
    st.speedStart = int(cfg.ReadLong("/trainer/speedStart", 70));
    st.speedStep = int(cfg.ReadLong("/trainer/speedStep", 5));
    st.speedEvery = int(cfg.ReadLong("/trainer/speedEvery", 2));
    st.speedTarget = int(cfg.ReadLong("/trainer/speedTarget", 100));
    // The count is read from the file: bounded, so a damaged file cannot keep the load busy.
    const long n = std::clamp(cfg.ReadLong("/sections/count", 0), 0L, kMaxStoredSections);
    for (long i = 0; i < n; ++i) {
        const wxString g = wxString::Format("/section%ld/", i);
        Section sec;
        sec.name = cfg.Read(g + "name", "").utf8_string();
        cfg.Read(g + "a", &s); sec.a = std::strtoll(s.utf8_str(), nullptr, 10);
        cfg.Read(g + "b", &s); sec.b = std::strtoll(s.utf8_str(), nullptr, 10);
        sec.detected = cfg.ReadBool(g + "detected", false);
        if (sec.a >= 0 && sec.b > sec.a) st.sections.push_back(sec);
    }
    return true;
}

bool SaveSongLoopState(const std::string& pathUtf8, const SongLoopState& st)
{
    const std::string p = SongStatePath(pathUtf8);
    if (p.empty()) return false;
    wxFileConfig cfg(wxEmptyString, wxEmptyString, wxEmptyString, wxEmptyString, 0);
    cfg.Write("/song/path", wxString::FromUTF8(pathUtf8));
    cfg.Write("/song/analyzed", st.analyzed);
    cfg.Write("/song/downbeat", long(st.downbeat));
    cfg.Write("/song/beatsPerBar", long(st.beatsPerBar));
    cfg.Write("/loop/a", wxString::Format("%lld", static_cast<long long>(st.loopA)));
    cfg.Write("/loop/b", wxString::Format("%lld", static_cast<long long>(st.loopB)));
    cfg.Write("/loop/on", st.loopOn);
    cfg.Write("/loop/zeroCross", st.zeroCross);
    cfg.Write("/trainer/countInBeats", long(st.countInBeats));
    cfg.Write("/trainer/countInEveryPass", st.countInEveryPass);
    cfg.Write("/trainer/speedUp", st.speedUp);
    cfg.Write("/trainer/speedStart", long(st.speedStart));
    cfg.Write("/trainer/speedStep", long(st.speedStep));
    cfg.Write("/trainer/speedEvery", long(st.speedEvery));
    cfg.Write("/trainer/speedTarget", long(st.speedTarget));
    const size_t count = std::min(st.sections.size(), size_t(kMaxStoredSections));
    cfg.Write("/sections/count", long(count));
    for (size_t i = 0; i < count; ++i) {
        const wxString g = wxString::Format("/section%zu/", i);
        cfg.Write(g + "name", wxString::FromUTF8(st.sections[i].name));
        cfg.Write(g + "a", wxString::Format("%lld", static_cast<long long>(st.sections[i].a)));
        cfg.Write(g + "b", wxString::Format("%lld", static_cast<long long>(st.sections[i].b)));
        cfg.Write(g + "detected", st.sections[i].detected);
    }
    const wxString tmp = wxString::FromUTF8(p) + ".tmp";
    {
        wxFileOutputStream out(tmp);
        if (!out.IsOk() || !cfg.Save(out, wxConvUTF8)) return false;
    }
    return wxRenameFile(tmp, wxString::FromUTF8(p), true);
}

} // namespace rm
