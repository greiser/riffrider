#include "app/Cli.h"
#include "app/Log.h"

#include <wx/cmdline.h>

#include <cstdlib>

namespace rm {

bool CliContext::has(const char* name) const { return parser.Found(name); }

std::optional<std::string> CliContext::str(const char* name) const
{
    wxString v;
    if (!parser.Found(name, &v)) return std::nullopt;
    return v.utf8_string();
}

std::optional<double> CliContext::number(const char* name) const
{
    auto s = str(name);
    if (!s) return std::nullopt;
    char* end = nullptr;
    double d = std::strtod(s->c_str(), &end);
    if (end == s->c_str() || *end) {
        const_cast<CliContext*>(this)->fail(std::string("--") + name + ": not a number: " + *s);
        return std::nullopt;
    }
    return d;
}

void CliContext::fail(const std::string& msg)
{
    Log("error: %s", msg.c_str());
    exitCode = 3;
}

std::optional<std::pair<double, double>> ParseSecondsRange(const std::string& s)
{
    auto colon = s.find(':');
    if (colon == std::string::npos) return std::nullopt;
    char* e1 = nullptr;
    char* e2 = nullptr;
    std::string a = s.substr(0, colon), b = s.substr(colon + 1);
    double x = std::strtod(a.c_str(), &e1);
    double y = std::strtod(b.c_str(), &e2);
    if (a.empty() || b.empty() || *e1 || *e2 || y <= x || x < 0) return std::nullopt;
    return std::make_pair(x, y);
}

std::optional<std::pair<int, int>> ParseSize(const std::string& s)
{
    auto x = s.find_first_of("xX");
    if (x == std::string::npos) return std::nullopt;
    int w = std::atoi(s.substr(0, x).c_str());
    int h = std::atoi(s.substr(x + 1).c_str());
    if (w < 100 || h < 100 || w > 10000 || h > 10000) return std::nullopt;
    return std::make_pair(w, h);
}

} // namespace rm
