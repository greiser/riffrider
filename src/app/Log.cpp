#include "app/Log.h"

#include <cstdarg>
#include <cstdio>
#include <mutex>

#ifdef _WIN32
#include <windows.h>
#endif

namespace rm {
namespace {
std::mutex g_mutex;
FILE* g_file = nullptr;
}

void InitLogConsole()
{
#ifdef _WIN32
    HANDLE h = GetStdHandle(STD_ERROR_HANDLE);
    const bool redirected = h && h != INVALID_HANDLE_VALUE && GetFileType(h) != FILE_TYPE_UNKNOWN;
    if (!redirected && AttachConsole(ATTACH_PARENT_PROCESS)) {
        freopen("CONOUT$", "w", stderr);
        freopen("CONOUT$", "w", stdout);
    }
#endif
}

void SetLogFile(const std::string& path)
{
    std::lock_guard lock(g_mutex);
    if (g_file) fclose(g_file);
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, nullptr, 0);
    std::wstring w(size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, path.c_str(), -1, w.data(), n);
    g_file = _wfopen(w.c_str(), L"w");
#else
    g_file = fopen(path.c_str(), "w");
#endif
}

void Log(const char* fmt, ...)
{
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    std::lock_guard lock(g_mutex);
    fprintf(stderr, "[riffmaster] %s\n", buf);
    fflush(stderr);
    if (g_file) { fprintf(g_file, "[riffmaster] %s\n", buf); fflush(g_file); }
}

} // namespace rm
