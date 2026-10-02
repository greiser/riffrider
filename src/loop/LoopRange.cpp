#include "loop/LoopRange.h"
#include "audio/AudioTypes.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace rm {

const char* RangeUnitName(RangeUnit u)
{
    switch (u) {
    case RangeUnit::Time: return "time";
    case RangeUnit::Bars: return "bars";
    case RangeUnit::Samples: return "samples";
    }
    return "?";
}

const char* RangeEdgeName(RangeEdge e)
{
    switch (e) {
    case RangeEdge::Start: return "start";
    case RangeEdge::End: return "end";
    case RangeEdge::Length: return "length";
    }
    return "?";
}

namespace {

std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string Trim(const std::string& s)
{
    size_t i = 0, j = s.size();
    while (i < j && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    while (j > i && std::isspace(static_cast<unsigned char>(s[j - 1]))) --j;
    return s.substr(i, j - i);
}

bool EndsWith(const std::string& s, const char* suf)
{
    const size_t n = std::char_traits<char>::length(suf);
    return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

int64_t FloorDiv(int64_t a, int64_t b)
{
    int64_t q = a / b;
    if ((a % b != 0) && ((a < 0) != (b < 0))) --q;
    return q;
}

// "123" / "123.4567" -> frames for that many seconds, exact decimal rounding
// (half up), no floating point. Returns false on junk.
bool DecimalSecondsToFrames(const std::string& s, int64_t& frames)
{
    if (s.empty()) return false;
    int64_t whole = 0, frac = 0, scale = 1;
    bool dot = false, any = false;
    for (char c : s) {
        if (c == '.') { if (dot) return false; dot = true; continue; }
        if (!std::isdigit(static_cast<unsigned char>(c))) return false;
        any = true;
        if (!dot) {
            whole = whole * 10 + (c - '0');
            if (whole > 100000000) return false;
        } else if (scale < 1000000000) {
            frac = frac * 10 + (c - '0');
            scale *= 10;
        }
    }
    if (!any) return false;
    frames = whole * kEngineSampleRate + (frac * kEngineSampleRate * 2 + scale) / (2 * scale);
    return true;
}

// Time text (no sign) -> frames. Accepts h:mm:ss.fff, m:ss.fff, ss.fff, with
// optional "s" or "ms" suffix.
bool ParseTimeFrames(std::string t, int64_t& out)
{
    t = Lower(Trim(t));
    bool ms = false;
    if (EndsWith(t, "ms")) { ms = true; t.resize(t.size() - 2); }
    else if (EndsWith(t, "s")) t.resize(t.size() - 1);
    t = Trim(t);
    if (t.empty()) return false;
    std::vector<std::string> parts;
    size_t p = 0;
    for (;;) {
        const size_t q = t.find(':', p);
        parts.push_back(t.substr(p, q == std::string::npos ? std::string::npos : q - p));
        if (q == std::string::npos) break;
        p = q + 1;
    }
    if (parts.size() > 3) return false;
    if (ms && parts.size() > 1) return false;
    int64_t secFrames = 0;
    if (!DecimalSecondsToFrames(parts.back(), secFrames)) return false;
    if (ms) {
        // value is milliseconds: frames = round(v * 44.1) -> reuse the decimal parser on v/1000
        int64_t f1000 = 0;   // frames for v seconds
        DecimalSecondsToFrames(parts.back(), f1000);
        secFrames = (f1000 * 2 + 1000) / 2000;
    }
    int64_t mult = 60, total = secFrames;
    for (int i = int(parts.size()) - 2; i >= 0; --i) {
        const std::string& s = parts[size_t(i)];
        if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos) return false;
        total += std::atoll(s.c_str()) * mult * kEngineSampleRate;
        mult *= 60;
    }
    out = total;
    return true;
}

// "33" / "33.2" / "33.2.480" -> {bar, beat, tick}; missing parts are `defBeat`/0.
bool ParseTriple(std::string t, int& a, int& b, int& c, int defB)
{
    t = Trim(t);
    if (t.empty()) return false;
    int v[3] = {0, defB, 0};
    int n = 0;
    std::string cur;
    for (size_t i = 0; i <= t.size(); ++i) {
        if (i == t.size() || t[i] == '.' || t[i] == ':' || t[i] == '|') {
            if (cur.empty() || n >= 3) return false;
            if (cur.find_first_not_of("0123456789") != std::string::npos) return false;
            if (cur.size() > 6) return false;
            v[n++] = std::atoi(cur.c_str());
            cur.clear();
        } else if (!std::isspace(static_cast<unsigned char>(t[i]))) {
            cur += t[i];
        }
    }
    a = v[0]; b = v[1]; c = v[2];
    return true;
}

} // namespace

std::optional<RangeUnit> ParseRangeUnit(const std::string& s)
{
    const std::string l = Lower(s);
    if (l == "time" || l == "t" || l == "sec" || l == "seconds") return RangeUnit::Time;
    if (l == "bars" || l == "bar" || l == "b" || l == "beats") return RangeUnit::Bars;
    if (l == "samples" || l == "sample" || l == "smp" || l == "s") return RangeUnit::Samples;
    return std::nullopt;
}

std::optional<RangeEdge> ParseRangeEdge(const std::string& s)
{
    const std::string l = Lower(s);
    if (l == "start" || l == "a" || l == "in") return RangeEdge::Start;
    if (l == "end" || l == "b" || l == "out") return RangeEdge::End;
    if (l == "length" || l == "len" || l == "duration" || l == "dur") return RangeEdge::Length;
    return std::nullopt;
}

// ---------------------------------------------------------------------------
// BeatGrid
// ---------------------------------------------------------------------------
double BeatGrid::beatPos(int64_t f) const
{
    if (beats.size() < 2) return double(f) / beatFrames;
    if (f < beats.front()) return double(f - beats.front()) / beatFrames;
    if (f >= beats.back()) return double(beats.size() - 1) + double(f - beats.back()) / beatFrames;
    const auto it = std::upper_bound(beats.begin(), beats.end(), f);
    const size_t j = size_t(it - beats.begin()) - 1;
    return double(j) + double(f - beats[j]) / double(beats[j + 1] - beats[j]);
}

int64_t BeatGrid::frameAtBeat(double x) const
{
    if (beats.size() < 2) return int64_t(std::llround(x * beatFrames));
    if (x < 0) return beats.front() + int64_t(std::llround(x * beatFrames));
    const double last = double(beats.size() - 1);
    if (x >= last) return beats.back() + int64_t(std::llround((x - last) * beatFrames));
    const size_t j = size_t(std::floor(x));
    const double fr = x - double(j);
    return beats[j] + int64_t(std::llround(fr * double(beats[j + 1] - beats[j])));
}

double BeatGrid::barBeat(int bar) const
{
    const int bpb = std::max(1, beatsPerBar);
    if (bars.size() < 2) return double(bar - 1) * bpb;
    // Anchor on bar 2 (bars[1] is always a real, unclamped downbeat).
    const double anchor = std::round(beatPos(bars[1]));
    return anchor + double(bar - 2) * bpb;
}

int64_t BeatGrid::frameAt(int bar, int beat, int tick) const
{
    if (beat == 1 && tick == 0 && bar >= 1 && size_t(bar) <= bars.size()) return bars[size_t(bar - 1)];
    return frameAtBeat(barBeat(bar) + double(beat - 1) + double(tick) / kTicks);
}

void BeatGrid::split(int64_t f, int& bar, int& beat, int& tick) const
{
    const int bpb = std::max(1, beatsPerBar);
    const auto it = std::lower_bound(bars.begin(), bars.end(), f);
    if (it != bars.end() && *it == f) { bar = int(it - bars.begin()) + 1; beat = 1; tick = 0; return; }
    double rel = beatPos(f) - barBeat(1);
    if (!bars.empty() && f >= bars.front() && rel < 0) rel = 0;   // clamped pickup bar 1
    const int64_t t = int64_t(std::llround(rel * kTicks));
    const int64_t perBar = int64_t(bpb) * kTicks;
    const int64_t bi = FloorDiv(t, perBar);
    const int64_t rem = t - bi * perBar;
    bar = int(bi) + 1;
    beat = int(rem / kTicks) + 1;
    tick = int(rem % kTicks);
}

// ---------------------------------------------------------------------------
// Formatting
// ---------------------------------------------------------------------------
std::string FormatTime(int64_t frames, bool)
{
    const bool neg = frames < 0;
    const int64_t ms = (std::llabs(frames) * 1000 * 2 + kEngineSampleRate) / (2 * kEngineSampleRate);
    const int64_t h = ms / 3600000, m = (ms / 60000) % 60, s = (ms / 1000) % 60, f = ms % 1000;
    char buf[48];
    if (h > 0)
        std::snprintf(buf, sizeof buf, "%s%lld:%02lld:%02lld.%03lld", neg ? "-" : "", (long long)h, (long long)m, (long long)s, (long long)f);
    else
        std::snprintf(buf, sizeof buf, "%s%lld:%02lld.%03lld", neg ? "-" : "", (long long)m, (long long)s, (long long)f);
    return buf;
}

std::string FormatBars(int64_t f, const BeatGrid& g)
{
    int bar, beat, tick;
    g.split(f, bar, beat, tick);
    char buf[48];
    std::snprintf(buf, sizeof buf, "%d.%d.%03d", bar, beat, tick);
    return buf;
}

std::string FormatBarsLength(int64_t a, int64_t b, const BeatGrid& g)
{
    const int bpb = std::max(1, g.beatsPerBar);
    int64_t t;
    // Exact bar counts when both edges sit on bar lines.
    const auto ia = std::lower_bound(g.bars.begin(), g.bars.end(), a), ib = std::lower_bound(g.bars.begin(), g.bars.end(), b);
    if (ia != g.bars.end() && *ia == a && ib != g.bars.end() && *ib == b)
        t = int64_t(ib - ia) * bpb * BeatGrid::kTicks;
    else
        t = int64_t(std::llround((g.beatPos(b) - g.beatPos(a)) * BeatGrid::kTicks));
    const bool neg = t < 0;
    t = std::llabs(t);
    const int64_t perBar = int64_t(bpb) * BeatGrid::kTicks;
    char buf[48];
    std::snprintf(buf, sizeof buf, "%s%lld.%lld.%03lld", neg ? "-" : "", (long long)(t / perBar),
                  (long long)((t % perBar) / BeatGrid::kTicks), (long long)(t % BeatGrid::kTicks));
    return buf;
}

std::string FormatSamples(int64_t f) { return std::to_string(f); }

std::string FormatPosition(int64_t f, RangeUnit u, const BeatGrid& g)
{
    switch (u) {
    case RangeUnit::Time: return FormatTime(f);
    case RangeUnit::Bars: return g.valid() ? FormatBars(f, g) : std::string("-");
    case RangeUnit::Samples: return FormatSamples(f);
    }
    return {};
}

std::string FormatLength(int64_t a, int64_t b, RangeUnit u, const BeatGrid& g)
{
    switch (u) {
    case RangeUnit::Time: return FormatTime(b - a, true);
    case RangeUnit::Bars: return g.valid() ? FormatBarsLength(a, b, g) : std::string("-");
    case RangeUnit::Samples: return FormatSamples(b - a);
    }
    return {};
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------
std::optional<double> ParseTimeSeconds(const std::string& text)
{
    int64_t f = 0;
    if (!ParseTimeFrames(text, f)) return std::nullopt;
    return double(f) / kEngineSampleRate;
}

std::optional<int64_t> ParseRangeField(const std::string& text, RangeEdge edge, RangeUnit unit, int64_t a, int64_t b,
                                       const BeatGrid& g, std::string* error)
{
    auto fail = [&](const std::string& m) -> std::optional<int64_t> {
        if (error) *error = m;
        return std::nullopt;
    };
    std::string t = Lower(Trim(text));
    if (t.empty()) return fail("empty value");
    int sign = 0;   // relative edit
    if (t[0] == '+' || t[0] == '-') { sign = t[0] == '+' ? 1 : -1; t = Trim(t.substr(1)); }
    // Explicit unit markers override the field's unit.
    RangeUnit u = unit;
    if (EndsWith(t, "samples")) { u = RangeUnit::Samples; t.resize(t.size() - 7); }
    else if (EndsWith(t, "smp")) { u = RangeUnit::Samples; t.resize(t.size() - 3); }
    else if (t.rfind("bar", 0) == 0) { u = RangeUnit::Bars; t = t.substr(3); }
    else if (!t.empty() && t[0] == 'b') { u = RangeUnit::Bars; t = t.substr(1); }
    else if (t.find(':') != std::string::npos || EndsWith(t, "s")) u = RangeUnit::Time;
    t = Trim(t);
    if (t.empty()) return fail("missing number");
    if (u == RangeUnit::Bars && !g.valid()) return fail("no bar grid yet (tempo not detected)");

    const int64_t base = edge == RangeEdge::Start ? a : b;
    const int bpb = std::max(1, g.beatsPerBar);

    // Duration in the unit (used for relative edits and for Length).
    auto duration = [&](int64_t from, int dir, int64_t& out) -> bool {
        if (u == RangeUnit::Time) {
            int64_t f;
            if (!ParseTimeFrames(t, f)) return false;
            out = from + dir * f;
            return true;
        }
        if (u == RangeUnit::Samples) {
            std::string d;
            for (char c : t) if (c != ',' && c != '_' && c != ' ' && c != '\'') d += c;
            if (d.empty() || d.find_first_not_of("0123456789") != std::string::npos || d.size() > 12) return false;
            out = from + dir * std::atoll(d.c_str());
            return true;
        }
        int nb, nbeat, ntick;
        if (!ParseTriple(t, nb, nbeat, ntick, 0)) return false;
        if (nbeat >= bpb || ntick >= BeatGrid::kTicks) return false;
        // Whole bars from a bar line: land exactly on the bar grid.
        const auto it = std::lower_bound(g.bars.begin(), g.bars.end(), from);
        if (nbeat == 0 && ntick == 0 && it != g.bars.end() && *it == from) {
            const int64_t j = int64_t(it - g.bars.begin()) + dir * nb;
            if (j >= 0 && j < int64_t(g.bars.size())) { out = g.bars[size_t(j)]; return true; }
        }
        const double beatsD = double(nb) * bpb + nbeat + double(ntick) / BeatGrid::kTicks;
        out = g.frameAtBeat(g.beatPos(from) + dir * beatsD);
        return true;
    };

    int64_t r = 0;
    if (sign != 0) {
        if (!duration(base, sign, r)) return fail("cannot read '" + text + "' as a " + RangeUnitName(u) + " offset");
        return r;
    }
    if (edge == RangeEdge::Length) {
        if (!duration(a, 1, r)) return fail("cannot read '" + text + "' as a " + RangeUnitName(u) + " length");
        return r;
    }
    switch (u) {
    case RangeUnit::Time:
        if (!ParseTimeFrames(t, r)) return fail("cannot read '" + text + "' as a time (m:ss.mmm)");
        return r;
    case RangeUnit::Samples: {
        std::string d;
        for (char c : t) if (c != ',' && c != '_' && c != ' ' && c != '\'') d += c;
        if (d.empty() || d.find_first_not_of("0123456789") != std::string::npos || d.size() > 12)
            return fail("cannot read '" + text + "' as a sample index");
        return std::atoll(d.c_str());
    }
    case RangeUnit::Bars: {
        int bar, beat, tick;
        if (!ParseTriple(t, bar, beat, tick, 1)) return fail("cannot read '" + text + "' as bar.beat.tick");
        if (beat < 1 || beat > bpb) return fail("beat must be 1.." + std::to_string(bpb));
        if (tick < 0 || tick >= BeatGrid::kTicks) return fail("tick must be 0..959");
        return g.frameAt(bar, beat, tick);
    }
    }
    return fail("unknown unit");
}

} // namespace rm
