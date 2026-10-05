#pragma once
// App environment variables and the one-time move of the per-user data from the app's old name.
// Owned by: app shell.
//
// Every variable is RIFFRIDER_<name>. The same variable with the prefix it had before the rename (see
// Env.cpp) is still accepted as a fallback, so existing scripts and shell profiles keep working.
#include <string>

#include <wx/string.h>

namespace rm {

// Value of RIFFRIDER_<name>, else of the legacy name; empty when neither is set (or set to "").
// Thread-safe (reads the process environment only). name is e.g. "CACHE", "FFMPEG".
wxString AppEnv(const char* name);
inline std::string AppEnvUtf8(const char* name) { return AppEnv(name).utf8_string(); }

// The per-user data folder's name under the OS cache root (%LOCALAPPDATA% on Windows, ~/.cache on
// Linux, ~/Library/Caches on macOS) and the name it had before the rename.
extern const char* const kCacheFolderName;
extern const char* const kLegacyCacheFolderName;

// Default per-user data folder (stems, loops, models): <cache root>/RiffRider. On the first run after
// the rename, an existing <cache root>/<legacy name> folder is MOVED there (one rename, so cached stems,
// saved loops/sections and downloaded models are kept without re-splitting). If both exist the new one
// wins and the old one is left untouched. If the move fails (e.g. a file in it is open), the old folder
// is used as it is for this run and the move is tried again next time. Logs what it did.
// Not used when RIFFRIDER_CACHE (or the legacy variable) is set.
wxString DefaultCacheDir();

// Copies the user's settings (wxConfig) from the old app/vendor name to the new one the first time,
// when only the old ones exist (Windows registry key / settings file). The old settings stay as they
// are. Call after SetAppName/SetVendorName and before the first wxConfigBase::Get().
void MigrateLegacySettings();

} // namespace rm
