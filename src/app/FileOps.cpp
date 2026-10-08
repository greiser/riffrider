#include "app/FileOps.h"

#include "app/Log.h"

#include <wx/file.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/log.h>

namespace rm {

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
