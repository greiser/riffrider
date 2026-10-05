// See Env.h. This file holds the app's legacy (pre-rename) name on purpose: it is the migration code.
#include "app/Env.h"
#include "app/Log.h"

#include <wx/app.h>
#include <wx/log.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>
#ifdef __WXMSW__
#include <wx/msw/registry.h>
#else
#include <wx/fileconf.h>
#endif

#include <filesystem>
#include <system_error>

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

void MigrateLegacySettings()
{
#ifdef __WXMSW__
    // wxRegConfig keeps the settings in HKCU\Software\<vendor>\<app>.
    const wxString oldPath = wxString("Software\\") + kLegacyName + "\\" + kLegacyName;
    const wxString newPath = "Software\\" + wxTheApp->GetVendorName() + "\\" + wxTheApp->GetAppName();
    wxLogNull quiet;
    wxRegKey oldKey(wxRegKey::HKCU, oldPath), newKey(wxRegKey::HKCU, newPath);
    if (newKey.Exists() || !oldKey.Exists()) return;
    if (oldKey.Copy(newKey)) Log("settings: copied %s -> %s", oldPath.utf8_str().data(), newPath.utf8_str().data());
    else Log("settings: could not copy %s (starting with default settings)", oldPath.utf8_str().data());
#else
    // wxFileConfig keeps them in one per-user file named after the app.
    const wxString newFile = wxFileConfig::GetLocalFileName(wxTheApp->GetAppName(), wxCONFIG_USE_LOCAL_FILE);
    const wxString oldFile = wxFileConfig::GetLocalFileName(kLegacyName, wxCONFIG_USE_LOCAL_FILE);
    if (wxFileExists(newFile) || !wxFileExists(oldFile)) return;
    wxFileName::Mkdir(wxFileName(newFile).GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    if (wxCopyFile(oldFile, newFile, false)) Log("settings: copied %s -> %s", oldFile.utf8_str().data(), newFile.utf8_str().data());
#endif
}

} // namespace rm
