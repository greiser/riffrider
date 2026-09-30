#pragma once
// Minimal thread-safe logging to stderr (+ optional --log file). Owned by: app shell.
// Lines are prefixed "[riffmaster] " so critics can grep them.
#include <string>

namespace rm {

// Windows GUI apps have no console: attach to the parent console if there is
// one and stderr isn't already redirected (pipe/file). No-op elsewhere.
void InitLogConsole();
void SetLogFile(const std::string& pathUtf8);
void Log(const char* fmt, ...)
#if defined(__GNUC__) || defined(__clang__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

} // namespace rm
