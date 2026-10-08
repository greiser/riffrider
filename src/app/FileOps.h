#pragma once
// File operations that never pop up an error box. Owned by: app shell.
//
// wxRemoveFile reports a failure through wxLogSysError, which an interactive wx app shows as a
// message box - including the harmless case of deleting a file that does not exist. Use these instead.
#include <wx/string.h>

namespace rm {

// Deletes `path` if it exists. True when the file is gone afterwards. Never logs.
bool RemoveFileIfExists(const wxString& path);

// Moves `from` over `to`, replacing an existing `to` (a fresh install has none). True on success.
// (Not named ReplaceFile: windows.h defines that as a macro.)
// Never logs; callers report a failure in their own words.
bool MoveFileOver(const wxString& from, const wxString& to);

// --file-ops-selftest: runs both on scratch files while counting every warning/error wx logs
// (each would be a message box in the app). Returns true when every check passed.
bool FileOpsSelfTest();

} // namespace rm
