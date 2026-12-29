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

// One argument for a command line given to wxExecute as a single string: quoted, so that no character of it
// (space, quote, backslash) ends the argument or starts another one. On Windows a file name cannot hold a
// double quote; any found is dropped (the program then reports a missing file).
wxString QuoteArg(const wxString& arg);

// A new, empty folder under the temp folder that only this user can use (POSIX: mode 0700, made in one step,
// so nobody can put a link there first). "" on failure. Files written inside it need no unpredictable name.
wxString CreatePrivateTempDir(const wxString& prefix);
// Deletes a folder made by CreatePrivateTempDir and what is in it. Never logs.
void RemovePrivateTempDir(const wxString& dir);

// Opens a folder in the system's file manager. The path is passed as a folder (with its trailing separator):
// without it the Windows shell may start a program of the same name beside it (Album.exe next to Album).
bool OpenFolder(const wxString& dir);
// Opens the folder of `file` with the file selected (Windows; elsewhere just the folder). Starts no program by
// name: a bare "explorer.exe" would also be looked for in the current folder.
bool ShowFileInFolder(const wxString& file);

// --file-ops-selftest: runs both on scratch files while counting every warning/error wx logs
// (each would be a message box in the app). Returns true when every check passed.
bool FileOpsSelfTest();

} // namespace rm
