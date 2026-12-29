// See Env.h. This file holds the app's legacy (pre-rename) name on purpose: it is the migration code.
#include "app/Env.h"
#include "app/Log.h"

#include <wx/app.h>
#include <wx/log.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>
#include <wx/fileconf.h>
#include <wx/ffile.h>
#ifdef __WXMSW__
#include <wx/msw/registry.h>
#endif

#include <filesystem>
#include <system_error>
#include <vector>

namespace rm {

namespace {
constexpr const char kLegacyName[] = "RiffMaster";            // names-check: legacy (migration)
constexpr const char kLegacyEnvPrefix[] = "RIFFMASTER_";      // names-check: legacy (migration)

std::filesystem::path FsPath(const wxString& s)
{
#ifdef _WIN32
    return std::filesystem::path(s.ToStdWstring());
#else
    return std::filesystem::path(s.utf8_string());
#endif
}

bool DirExists(const wxString& d) { return !d.empty() && wxFileName::DirExists(d); }
} // namespace

const char* const kCacheFolderName = "RiffRider";
const char* const kLegacyCacheFolderName = kLegacyName;

wxString AppEnv(const char* name)
{
    wxString v;
    if (wxGetEnv(wxString("RIFFRIDER_") + name, &v) && !v.empty()) return v;
    if (wxGetEnv(wxString(kLegacyEnvPrefix) + name, &v) && !v.empty()) return v;
    return {};
}

std::string FindFfmpeg()
{
#ifdef _WIN32
    const wxString exeName = "ffmpeg.exe";
    const wxChar listSep = ';';
#else
    const wxString exeName = "ffmpeg";
    const wxChar listSep = ':';
#endif
    const auto usable = [](const wxString& file) { return wxFileName(file).IsAbsolute() && wxFileExists(file); };
    const auto inFolder = [&](wxString dir) -> wxString {
        dir.Trim(true).Trim(false);
        if (dir.length() >= 2 && dir.StartsWith("\"") && dir.EndsWith("\"")) dir = dir.Mid(1, dir.length() - 2);
        if (dir.empty() || !wxFileName::DirName(dir).IsAbsolute()) return {};   // "", "." and relative entries
        const wxString file = wxFileName(dir, exeName).GetFullPath();
        return usable(file) ? file : wxString();
    };
    if (const wxString env = AppEnv("FFMPEG"); !env.empty() && usable(env)) return env.utf8_string();
    if (const wxString f = inFolder(wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath()); !f.empty())
        return f.utf8_string();
    wxString path;
    if (!wxGetEnv("PATH", &path)) return {};
    size_t a = 0;
    while (a <= path.length()) {
        size_t b = path.find(listSep, a);
        if (b == wxString::npos) b = path.length();
        if (const wxString f = inFolder(path.Mid(a, b - a)); !f.empty()) return f.utf8_string();
        a = b + 1;
    }
    return {};
}

wxString DefaultCacheDir()
{
    wxString root;
#ifdef __WXMSW__
    // %LOCALAPPDATA% when set (it is the same folder as the known-folder API returns, and lets a test
    // point the app at a scratch profile); the known folder otherwise.
    wxGetEnv("LOCALAPPDATA", &root);
#endif
    if (root.empty()) {
        wxStandardPaths& sp = wxStandardPaths::Get();
        sp.SetFileLayout(wxStandardPaths::FileLayout_XDG);
        root = sp.GetUserDir(wxStandardPaths::Dir_Cache);
    }
    if (!root.empty() && !wxIsPathSeparator(root.Last())) root += wxFILE_SEP_PATH;
    const wxString dir = root + kCacheFolderName;
    const wxString legacy = root + kLegacyCacheFolderName;
    if (DirExists(dir) || !DirExists(legacy)) return dir;   // nothing to move (or the new one wins)

    std::error_code ec;
    std::filesystem::rename(FsPath(legacy), FsPath(dir), ec);
    if (!ec) {
        Log("cache: moved %s -> %s (stems, loops and models kept)", legacy.utf8_str().data(), dir.utf8_str().data());
        return dir;
    }
    Log("cache: could not move %s to %s (%s); using it where it is for now",
        legacy.utf8_str().data(), dir.utf8_str().data(), ec.message().c_str());
    return legacy;
}

namespace {
wxString g_settingsLocation = "user";
}

bool UsePrivateSettings(const wxString& file, bool scripted)
{
    if (!file.empty()) {
        wxFileName fn(file);
        fn.MakeAbsolute();
        wxFileName::Mkdir(fn.GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
        auto* cfg = new wxFileConfig("RiffRider", "RiffRider", fn.GetFullPath(), wxEmptyString, wxCONFIG_USE_LOCAL_FILE, wxConvUTF8);
        delete wxConfigBase::Set(cfg);
        g_settingsLocation = fn.GetFullPath();
        Log("settings: private file %s", g_settingsLocation.utf8_str().data());
        return true;
    }
    if (scripted) {
        // No file: style 0 = neither the user's nor a global file is read, and nothing is ever written.
        auto* cfg = new wxFileConfig("RiffRider", "RiffRider", wxEmptyString, wxEmptyString, 0);
        delete wxConfigBase::Set(cfg);
        g_settingsLocation = "memory";
        Log("settings: scripted run, in-memory store (pass --settings <file> to keep settings between runs)");
        return true;
    }
    g_settingsLocation = "user";
    return false;
}

wxString SettingsLocation() { return g_settingsLocation; }

wxString CheckSettingsFile(const wxString& path)
{
    if (path.empty() || !wxFileName::FileExists(path)) return {};
    wxFFile f(path, "rb");
    if (!f.IsOpened()) return "the settings file " + path + " could not be opened";
    std::string bytes;
    char buf[65536];
    for (size_t n; (n = f.Read(buf, sizeof buf)) > 0;) bytes.append(buf, n);
    size_t bad = 0;
    for (size_t i = 0; i < bytes.size();) {
        const unsigned char c = static_cast<unsigned char>(bytes[i]);
        int len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (len == 1 && c < 0x20 && c != '\t' && c != '\r' && c != '\n') ++bad;
        if (len == 0 || i + len > bytes.size()) { ++bad; ++i; continue; }
        for (int k = 1; k < len; ++k)
            if ((static_cast<unsigned char>(bytes[i + k]) >> 6) != 2) { ++bad; len = 1; break; }
        i += size_t(len);
    }
    if (!bad) return {};
    return wxString::Format("the settings file %s is damaged (%zu bytes are not text); the song list may be incomplete", path, bad);
}

namespace {
constexpr const char kMigratedMarker[] = "settingsMigrated";   // set in the new settings once they were merged

#ifdef __WXMSW__
// Copies every value and subkey of from into to (creating keys as needed); values only in to stay.
bool MergeKey(wxRegKey& from, wxRegKey& to, int& copied)
{
    if (!to.Exists() && !to.Create(false)) return false;
    wxString name;
    long idx = 0;
    for (bool more = from.GetFirstValue(name, idx); more; more = from.GetNextValue(name, idx)) {
        if (!from.CopyValue(name, to)) return false;
        ++copied;
    }
    for (bool more = from.GetFirstKey(name, idx); more; more = from.GetNextKey(name, idx)) {
        wxRegKey f(from, name), t(to, name);
        if (!MergeKey(f, t, copied)) return false;
    }
    return true;
}
#else
void MergeGroup(wxFileConfig& from, wxFileConfig& to, const wxString& path, int& copied)
{
    from.SetPath(path.empty() ? "/" : path);
    wxString name;
    long idx = 0;
    std::vector<wxString> entries, groups;
    for (bool more = from.GetFirstEntry(name, idx); more; more = from.GetNextEntry(name, idx)) entries.push_back(name);
    for (bool more = from.GetFirstGroup(name, idx); more; more = from.GetNextGroup(name, idx)) groups.push_back(name);
    for (const auto& e : entries) {
        to.Write(path + "/" + e, from.Read(path + "/" + e, wxString()));
        ++copied;
    }
    for (const auto& g : groups) MergeGroup(from, to, path + "/" + g, copied);
}
#endif
} // namespace

int MigrateSettings(const wxString& oldLocation, const wxString& newLocation)
{
    int copied = 0;
#ifdef __WXMSW__
    wxLogNull quiet;
    wxRegKey oldKey(wxRegKey::HKCU, oldLocation), newKey(wxRegKey::HKCU, newLocation);
    if (!oldKey.Exists()) return 0;
    if (newKey.Exists() && newKey.HasValue(kMigratedMarker)) return 0;
    if (!MergeKey(oldKey, newKey, copied)) return -1;
    if (!newKey.SetValue(kMigratedMarker, 1L)) return -1;
#else
    if (!wxFileExists(oldLocation)) return 0;
    wxFileName::Mkdir(wxFileName(newLocation).GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    wxFileConfig from(wxEmptyString, wxEmptyString, oldLocation, wxEmptyString, wxCONFIG_USE_LOCAL_FILE);
    wxFileConfig to(wxEmptyString, wxEmptyString, newLocation, wxEmptyString, wxCONFIG_USE_LOCAL_FILE);
    if (to.HasEntry(wxString("/") + kMigratedMarker)) return 0;
    MergeGroup(from, to, wxString(), copied);
    to.Write(wxString("/") + kMigratedMarker, 1L);
    if (!to.Flush()) return -1;
#endif
    return copied;
}

void MigrateLegacySettings()
{
#ifdef __WXMSW__
    // wxRegConfig keeps the settings in HKCU\Software\<vendor>\<app>.
    const wxString oldLoc = wxString("Software\\") + kLegacyName + "\\" + kLegacyName;
    const wxString newLoc = "Software\\" + wxTheApp->GetVendorName() + "\\" + wxTheApp->GetAppName();
#else
    // wxFileConfig keeps them in one per-user file named after the app.
    const wxString oldLoc = wxFileConfig::GetLocalFileName(kLegacyName, wxCONFIG_USE_LOCAL_FILE);
    const wxString newLoc = wxFileConfig::GetLocalFileName(wxTheApp->GetAppName(), wxCONFIG_USE_LOCAL_FILE);
#endif
    const int n = MigrateSettings(oldLoc, newLoc);
    if (n > 0) Log("settings: merged %d value(s) %s -> %s", n, oldLoc.utf8_str().data(), newLoc.utf8_str().data());
    else if (n < 0) Log("settings: could not merge %s into %s (will try again next start)", oldLoc.utf8_str().data(), newLoc.utf8_str().data());
}

#ifdef __WXMSW__
bool SettingsMigrationSelfTest()
{
    // Scratch keys only (deleted afterwards): the user's real settings are never read or written.
    const wxString base = "Software\\RiffRider-selftest";
    const wxString oldLoc = base + "\\Old", newLoc = base + "\\New";
    wxLogNull quiet;
    wxRegKey root(wxRegKey::HKCU, base);
    if (root.Exists()) root.DeleteSelf();
    bool ok = true;
    auto check = [&](bool c, const char* what) { Log("settings-selftest: %s %s", c ? "PASS" : "FAIL", what); ok = ok && c; };
    {
        wxRegKey o(wxRegKey::HKCU, oldLoc), ci(o, "countin"), iso(o, "isolate"), ed(o, "edit");
        ci.Create(); iso.Create(); ed.Create();
        ci.SetValue("bars", 1L); ci.SetValue("beats", 2L); ci.SetValue("volume", 80L);
        iso.SetValue("low", 250L); iso.SetValue("high", 3150L); iso.SetValue("amount", -40L);
        ed.SetValue("lastDir", "C:\\Music\\Practice");
        // what a scripted run of the renamed exe already left in the new settings (the state that blocked
        // the old copy-only-when-missing migration)
        wxRegKey n(wxRegKey::HKCU, newLoc), ned(n, "edit");
        ned.Create(); ned.SetValue("linkLoop", 0L);
    }
    const int first = MigrateSettings(oldLoc, newLoc);
    check(first == 7, "first start merges all 7 old values although the new key already exists");
    {
        wxRegKey n(wxRegKey::HKCU, newLoc), ci(n, "countin"), iso(n, "isolate"), ed(n, "edit");
        long v = 0;
        wxString s;
        check(ci.QueryValue("bars", &v) && v == 1 && ci.QueryValue("beats", &v) && v == 2 && ci.QueryValue("volume", &v) && v == 80,
              "countin bars=1 beats=2 volume=80 copied");
        check(iso.QueryValue("low", &v) && v == 250 && iso.QueryValue("high", &v) && v == 3150 && iso.QueryValue("amount", &v) && v == -40,
              "isolate low=250 high=3150 amount=-40 copied");
        check(ed.QueryValue("lastDir", s) && s == "C:\\Music\\Practice", "edit lastDir copied");
        check(ed.QueryValue("linkLoop", &v) && v == 0, "value only in the new key kept (edit linkLoop=0)");
        // a later change in the new settings must survive the next start
        iso.SetValue("low", 500L);
    }
    check(MigrateSettings(oldLoc, newLoc) == 0, "second start does nothing (merged once)");
    {
        wxRegKey iso(wxRegKey::HKCU, newLoc + "\\isolate");
        long v = 0;
        check(iso.QueryValue("low", &v) && v == 500, "a setting changed after the merge is not overwritten");
        wxRegKey o(wxRegKey::HKCU, oldLoc + "\\countin");
        check(o.QueryValue("bars", &v) && v == 1, "old key left as it was");
    }
    check(MigrateSettings(base + "\\Missing", base + "\\New2") == 0 && !wxRegKey(wxRegKey::HKCU, base + "\\New2").Exists(),
          "no old key: nothing created");
    root.DeleteSelf();
    Log("settings-selftest: %s", ok ? "ALL PASS" : "FAILED");
    return ok;
}
#else
bool SettingsMigrationSelfTest() { Log("settings-selftest: registry test is Windows-only; skipped"); return true; }
#endif

} // namespace rm
