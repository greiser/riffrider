#pragma once
// Offline song analysis for loop practice. Owned by: loop/region piece.
//
//  * tempo + beat tracking (spectral-flux onset envelope, autocorrelation
//    tempo estimate, Ellis-style dynamic-programming beat tracker, then a
//    local linear fit so beat spacing is jitter-free)
//  * meter (3/4 or 4/4 from beat-synchronous accents) and bar grid (downbeat phase: where the short-range
//    change, chord changes and low-band onsets are strongest; loop/SongSections.*)
//  * automatic song sections (loop/SongSections.*: boundaries from the section network, loop/SectionNet.*,
//    on bar lines where one is within a beat; Intro / Outro for noise at the ends, repeated parts share a
//    letter, Solo). The network also gives the downbeat phase. Without it (RIFFRIDER_SECNET=off, dev) the
//    boosted trees on beat novelty features find the boundaries as before.
//
// Pure computation, no wx. Runs on a worker thread (~0.5 s for a 4 min song).
#include "audio/AudioTypes.h"
#include "loop/SongSections.h"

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
    int beatsPerBar = 4;            // detected meter: 3 or 4 (see meterScore*)
    int detectedBeatsPerBar = 4;    // what the analysis found (beatsPerBar may be a user override)
    double meterScore3 = 0, meterScore4 = 0;   // phase-explained accent variance for 3 and 4 beats per bar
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

// Beat-synchronous features behind the sections (one row per beat of SongAnalysis::beats).
// Filled on request for the dev tools (--sections-batch); the app never asks for them.
struct SongFeatures {
    std::vector<std::vector<double>> chroma;   // 12 pitch classes, unit length
    std::vector<std::vector<double>> mfcc;     // 20 MFCC (40 log-mel bands 40 Hz .. 10 kHz)
    std::vector<std::vector<double>> pitch;    // 60 semitone bands MIDI 36 .. 95, dB
    std::vector<std::vector<double>> spread;   // 12: spread (std) of the frame MFCC 1..12 inside the beat
    std::vector<std::vector<double>> motion;   // 16: frame-to-frame change (MFCC, semitone bands), band peakiness
    std::vector<double> lowOnset, onset;       // low-band and full-band onset strength at the beat
    SectionDebug debug;                        // the section trees' inputs and outputs
};

SongAnalysis AnalyzeSong(const AudioData& audio, SongFeatures* features = nullptr);

} // namespace rm
