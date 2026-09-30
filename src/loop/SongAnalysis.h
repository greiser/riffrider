#pragma once
// Offline song analysis for loop practice. Owned by: loop/region piece.
//
//  * tempo + beat tracking (spectral-flux onset envelope, autocorrelation
//    tempo estimate, Ellis-style dynamic-programming beat tracker, then a
//    local linear fit so beat spacing is jitter-free)
//  * bar grid (downbeat phase from low-frequency onsets + harmonic change)
//  * automatic song sections (bar-synchronous chroma/timbre self-similarity,
//    checkerboard novelty, repeated parts get the same letter: A B A B C ...)
//
// Pure computation, no wx. Runs on a worker thread (~0.5 s for a 4 min song).
#include "audio/AudioTypes.h"

#include <string>
#include <vector>

namespace rm {

struct AutoSection {
    int64_t a = 0, b = 0;      // frames
    std::string label;         // "A", "B", ...
};

struct SongAnalysis {
    bool valid = false;
    double bpm = 0.0;
    int beatsPerBar = 4;
    std::vector<int64_t> beats;     // beat positions (frames), ascending
    int downbeat = 0;               // beats[i] starts a bar when (i - downbeat) % beatsPerBar == 0
    std::vector<AutoSection> sections;
    double seconds = 0.0;           // analysis time
    double onsetOffsetMs = 0.0;     // calibration applied to the beat tracker output

    // Bar start positions (frames), extrapolated to cover [0, length].
    std::vector<int64_t> bars(int64_t length) const;
    // Beat positions extended by extrapolation to cover [0, length].
    std::vector<int64_t> gridBeats(int64_t length) const;
    double beatFrames() const;      // median beat length in frames
};

SongAnalysis AnalyzeSong(const AudioData& audio);

} // namespace rm
