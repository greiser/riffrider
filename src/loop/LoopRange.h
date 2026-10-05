#pragma once
// Exact loop ranges: formatting and parsing of positions and lengths in the
// three units a musician types (audio-editor Selection/View style), plus the
// musical-grid arithmetic behind "bars.beats.ticks". Pure code, no wx, so the
// UI fields, the sections list and the CLI all share one code path.
// Owned by: loop/region piece.
//
// Units
//   Time     m:ss.mmm  (h:mm:ss.mmm past an hour). Typing accepts 1:04.7,
//            64.7, 64.7s, 1:04:05.250, 1m4.7s ... rounded to the nearest sample.
//   Bars     bar.beat.tick, 1-based bar and beat, 960 ticks per beat (so
//            triplets land on whole ticks). Typing accepts 33, 33.2, 33.2.480.
//            Lengths are zero-based durations: 4 (= 4.0.000), 0.2 (= 2 beats).
//   Samples  integer frame index at 44.1 kHz (exact).
//
// In any field an explicit form overrides the field's own unit: a colon or a
// trailing "s"/"ms" means time, a "b"/"bar" prefix means bars, a "smp" suffix
// means samples. A leading + or - is relative to the current value
// ("+1" in a Bars field = one bar later, "-0.010" in a Time field = 10 ms earlier).
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace rm {

enum class RangeUnit { Time = 0, Bars = 1, Samples = 2 };
enum class RangeEdge { Start = 0, End = 1, Length = 2 };

const char* RangeUnitName(RangeUnit u);      // "time" / "bars" / "samples"
const char* RangeEdgeName(RangeEdge e);      // "start" / "end" / "length"
std::optional<RangeUnit> ParseRangeUnit(const std::string& s);
std::optional<RangeEdge> ParseRangeEdge(const std::string& s);

// Beat grid snapshot used for bars.beats.ticks (frames at 44.1 kHz).
struct BeatGrid {
    static constexpr int kTicks = 960;        // ticks per beat
    std::vector<int64_t> beats;               // ascending beat frames covering the song
    std::vector<int64_t> bars;                // bar starts (bar n = bars[n-1]); bars[0] may be a clamped pickup bar
    int beatsPerBar = 4;
    double beatFrames = 22050.0;              // median beat length (extrapolation)
    int64_t length = 0;                       // track frames

    bool valid() const { return beats.size() >= 2 && bars.size() >= 2; }

    // Continuous beat coordinate: integer values sit on grid beats, linear in
    // between, extrapolated with beatFrames outside the grid.
    double beatPos(int64_t f) const;
    int64_t frameAtBeat(double beat) const;
    // Beat coordinate of bar n (1-based), beat 1, tick 0.
    double barBeat(int bar) const;
    // Frame of bar.beat.tick (1-based bar and beat). Exactly bars[bar-1] for beat 1 tick 0.
    int64_t frameAt(int bar, int beat, int tick) const;
    // Decompose a frame into bar.beat.tick (rounded to the nearest tick).
    void split(int64_t f, int& bar, int& beat, int& tick) const;
};

std::string FormatTime(int64_t frames, bool forLength = false);          // "1:04.700"
std::string FormatBars(int64_t f, const BeatGrid& g);                    // "33.2.480"
std::string FormatBarsLength(int64_t a, int64_t b, const BeatGrid& g);   // "4.0.000"
std::string FormatSamples(int64_t f);                                    // "2853270"
std::string FormatPosition(int64_t f, RangeUnit u, const BeatGrid& g);
std::string FormatLength(int64_t a, int64_t b, RangeUnit u, const BeatGrid& g);

// Parse a typed value for one field of a range [a, b). Returns the new frame
// for Start / End, or the new END frame for Length (start is kept). nullopt +
// error message when the text does not parse. No clamping here.
std::optional<int64_t> ParseRangeField(const std::string& text, RangeEdge edge, RangeUnit unit, int64_t a, int64_t b,
                                       const BeatGrid& g, std::string* error = nullptr);

// Parse one free-form time value in seconds ("1:04.700", "64.7", "64.7s", "250ms").
std::optional<double> ParseTimeSeconds(const std::string& text);

} // namespace rm
