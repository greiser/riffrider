#include "app/FileOps.h"

#include "app/Log.h"

#include <wx/file.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/log.h>
#include <wx/utils.h>

#ifdef _WIN32
#include <windows.h>
#include <shlobj.h>
#else
#include <cstdlib>
#include <string>
#endif

namespace rm {

wxString QuoteArg(const wxString& arg)
{
    wxString out = "\"";
    for (const wxUniChar ch : arg) {
#ifdef _WIN32
        if (ch == '"') continue;
#else
        if (ch == '"' || ch == '\\') out += '\\';   // wxExecute splits like a shell: a backslash quotes the next character
#endif
        out += ch;
    }
#ifdef _WIN32
    // "C:\dir\" would end in an escaped quote for the program that parses the command line.
    if (out.length() > 1 && out.Last() == '\\') out += '\\';
#endif
    return out + "\"";
}

wxString CreatePrivateTempDir(const wxString& prefix)
{
    wxLogNull quiet;
#ifdef _WIN32
    // The temp folder belongs to the user. The unique name is taken as a file first, then made a folder
    // (creating it fails when anything of that name exists).
    const wxString name = wxFileName::CreateTempFileName(prefix);
    if (name.empty()) return {};
    wxRemoveFile(name);
    return wxFileName::Mkdir(name, wxS_DIR_DEFAULT, 0) ? name : wxString();
#else
    wxString base = wxFileName::GetTempDir();
    if (base.empty()) return {};
    if (!wxIsPathSeparator(base.Last())) base += wxFILE_SEP_PATH;
    std::string tmpl = (base + prefix + "XXXXXX").utf8_string();
    return mkdtemp(tmpl.data()) ? wxString::FromUTF8(tmpl) : wxString();
#endif
}

void RemovePrivateTempDir(const wxString& dir)
{
    if (dir.empty() || !wxDirExists(dir)) return;
    wxLogNull quiet;
    wxFileName::Rmdir(dir, wxPATH_RMDIR_RECURSIVE);
}

bool OpenFolder(const wxString& dirIn)
{
    wxString dir = dirIn;
    if (dir.empty() || !wxDirExists(dir)) return false;
    if (!wxIsPathSeparator(dir.Last())) dir += wxFILE_SEP_PATH;
    return wxLaunchDefaultApplication(dir);
}

bool ShowFileInFolder(const wxString& file)
{
    wxFileName fn(file);
    fn.MakeAbsolute();
#ifdef _WIN32
    if (fn.FileExists()) {
        if (PIDLIST_ABSOLUTE item = ILCreateFromPathW(fn.GetFullPath().wc_str())) {
            const HRESULT hr = SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
            ILFree(item);
            if (SUCCEEDED(hr)) return true;
        }
    }
#endif
    return OpenFolder(fn.GetPath());
}

bool RemoveFileIfExists(const wxString& path)
{
    if (!wxFileExists(path)) return true;
    wxLogNull quiet;
    wxRemoveFile(path);
    return !wxFileExists(path);
}

bool MoveFileOver(const wxString& from, const wxString& to)
{
    wxLogNull quiet;
    return wxRenameFile(from, to, /*overwrite=*/true);
}

namespace {

// Counts what would have been shown as message boxes.
class CountingLog final : public wxLog {
public:
    int problems = 0;
protected:
    void DoLogRecord(wxLogLevel level, const wxString& msg, const wxLogRecordInfo&) override
    {
        if (level <= wxLOG_Warning) {
            ++problems;
            Log("file-ops-selftest: logged: %s", msg.utf8_str().data());
        }
    }
};

bool Touch(const wxString& path, const char* text)
{
    wxFile f;
    return f.Create(path, true) && f.Write(wxString::FromUTF8(text)) && f.Close();
}

wxString Read(const wxString& path)
{
    wxFile f(path);
    wxString s;
    if (f.IsOpened()) f.ReadAll(&s);
    return s;
}

} // namespace

bool FileOpsSelfTest()
{
    int fails = 0;
    auto check = [&](bool ok, const char* what) {
        Log("file-ops-selftest: %s %s", ok ? "PASS" : "FAIL", what);
        if (!ok) ++fails;
    };

    const wxString dir = wxFileName::CreateTempFileName("riffrider-fileops");
    wxRemoveFile(dir);
    wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    const wxString missing = dir + "/missing.bin", part = dir + "/model.ckpt.part", dst = dir + "/model.ckpt";

    auto* counter = new CountingLog;
    wxLog* old = wxLog::SetActiveTarget(counter);

    check(RemoveFileIfExists(missing), "deleting a file that does not exist succeeds");
    check(Touch(part, "new") && MoveFileOver(part, dst) && Read(dst) == "new" && !wxFileExists(part),
          "replace onto a target that does not exist yet (first download)");
    check(Touch(part, "newer") && MoveFileOver(part, dst) && Read(dst) == "newer" && !wxFileExists(part),
          "replace onto an existing target");
    check(RemoveFileIfExists(dst) && !wxFileExists(dst), "deleting an existing file");
    check(!MoveFileOver(missing, dst), "replacing from a missing file fails (and says nothing)");
    const int problems = counter->problems;

    wxLog::SetActiveTarget(old);
    delete counter;
    wxFileName::Rmdir(dir, wxPATH_RMDIR_RECURSIVE);

    check(problems == 0, "no warning or error was logged (each would be a message box)");

    // Arguments for command lines: quoted so that no file name can add an argument.
    {
        const wxString plain = QuoteArg("C:/Music/My Song.mp3");
        check(plain == "\"C:/Music/My Song.mp3\"", "a path with a space is one quoted argument");
#ifdef _WIN32
        check(QuoteArg("a\" -y \"b") == "\"a -y b\"", "a double quote cannot end the argument (dropped on Windows)");
        check(QuoteArg("C:\\dir\\") == "\"C:\\dir\\\\\"", "a trailing backslash does not swallow the closing quote");
#else
        check(QuoteArg("a\" -y \"b") == "\"a\\\" -y \\\"b\"", "a double quote cannot end the argument (escaped)");
        check(QuoteArg("a\\b") == "\"a\\\\b\"", "a backslash is kept as a character");
#endif
    }
    // A private temp folder: new, empty, and gone afterwards.
    {
        const wxString a = CreatePrivateTempDir("riffrider-private"), b = CreatePrivateTempDir("riffrider-private");
        check(!a.empty() && wxDirExists(a) && !b.empty() && a != b, "two private temp folders are made, each its own");
        check(Touch(a + wxFILE_SEP_PATH + "audio.wav", "x"), "a file can be written inside");
        RemovePrivateTempDir(a);
        RemovePrivateTempDir(b);
        check(!wxDirExists(a) && !wxDirExists(b), "the private temp folders are removed with their content");
    }
    check(!OpenFolder(missing), "opening a folder that does not exist does nothing");

    // Why this exists: plain wxRemoveFile on a missing file logs an error (= a message box in the app).
    {
        auto* raw = new CountingLog;
        wxLog* prev = wxLog::SetActiveTarget(raw);
        wxRemoveFile(missing);
        const int n = raw->problems;
        wxLog::SetActiveTarget(prev);
        delete raw;
        check(n > 0, "(reference) plain wxRemoveFile on a missing file does log an error");
    }
    Log("file-ops-selftest: %s", fails ? "FAIL" : "PASS");
    return fails == 0;
}

} // namespace rm
