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

// The ffmpeg executable as an absolute UTF-8 path, "" when there is none. Looked for, in this order: the file
// RIFFRIDER_FFMPEG names (an absolute path), next to the app's executable, then in each absolute folder of PATH.
// Never the current folder and never a relative PATH entry: a file that merely sits beside a song the user opens
// must not be run. Every caller starts ffmpeg through this path, never by its bare name. Thread-safe.
std::string FindFfmpeg();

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

// Carries the user's settings (wxConfig) over from the old app/vendor name, once: every value of the old
// settings (Windows registry key / settings file) is merged into the new ones, also when the new ones
// already exist (a scripted run of the renamed exe may have written a value there first); values only in
// the new settings stay. The new settings then get a "settingsMigrated" marker, so later starts never
// overwrite changes made after the merge. The old settings stay as they are. Call after
// SetAppName/SetVendorName, on interactive starts.
void MigrateLegacySettings();

// Settings store for this run (call once, before anything reads settings). file non-empty: a private
// settings file (created on demand, its folder too), so the user's own settings are never read or
// written. file empty and scripted: an in-memory store that starts empty and is never saved. Otherwise
// the platform default (the user's settings). Returns true when the user's settings are NOT used.
bool UsePrivateSettings(const wxString& file, bool scripted);
// Where this run's settings live, for logs and reports: the file, "memory" or "user".
wxString SettingsLocation();
// Round 13: what is wrong with a settings file the store reads (bytes that are no text: NUL, control characters,
// invalid UTF-8), "" = nothing (or no such file). The store reads such a file silently, as far as it can.
wxString CheckSettingsFile(const wxString& path);

// The merge itself (registry paths under HKCU on Windows, settings files elsewhere). Returns the number
// of values copied, 0 when there was nothing to do (no old settings, or already merged), -1 on failure.
int MigrateSettings(const wxString& oldLocation, const wxString& newLocation);

// --settings-migration-selftest: runs MigrateSettings on scratch registry keys (never the user's real
// ones), seeded like a real pre-rename profile plus a value a scripted run left in the new key.
// Returns true when every check passed.
bool SettingsMigrationSelfTest();

} // namespace rm
