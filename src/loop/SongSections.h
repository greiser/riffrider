#pragma once
// Automatic song sections from beat-synchronous features. Owned by: loop/region piece.
//
// Pure computation, no wx, no allocation on any audio thread (runs inside AnalyzeSong on a worker).
//  * boundaries: novelty of three views of the song, all per beat:
//      - timbre and harmony change (Foote checkerboard kernel, 2 x 32 beats, on the MFCC and chroma
//        self-similarity),
//      - repetition structure (structural features, Serra et al. 2014: the time-lag recurrence of
//        8-beat chroma + MFCC histories; a repeated verse starts where the lag pattern changes),
//      - music vs crowd noise / talk / silence (live recordings),
//    peaks at least 8 beats apart, about one per 16 s, then each one snapped to the bar line within
//    +-2 beats with the sharpest local change (a beat in between only when no bar line there changes).
//  * noise segments at the start / end (quiet against the song and without a clear pitch class):
//    "Intro" / "Outro".
//  * labels: the song's repeated parts (Laplacian spectral clustering of the beat recurrence,
//    McFee & Ellis 2014: 3 clusters), each section takes its beats' majority cluster: A, B, C.
// See ARCHITECTURE.md (round 7, sections) and src/loop/eval/sections_eval.py for the measurement.
#include <cstdint>
#include <string>
#include <vector>

namespace rm {

struct SectionInput {
    std::vector<double> beatTimes;                 // seconds, one per beat
    std::vector<bool> barStart;                    // beat starts a bar
    std::vector<std::vector<double>> chroma;       // 12, unit length
    std::vector<std::vector<double>> mfcc;         // 20 (c0 = loudness)
    std::vector<std::vector<double>> pitch;        // 60 semitone bands, dB
    double durationSeconds = 0;
};

struct SectionCut {
    int beat = 0;              // first beat of the section (0 = song start)
    std::string label;         // "A", "B", ... or "Intro" / "Outro"
};

// Sections as cuts at beat indices (the first is beat 0, the song start). Empty for too few beats.
std::vector<SectionCut> DetectSections(const SectionInput& in);

// Symmetric eigen decomposition (Householder tridiagonalization + implicit QL, as in EISPACK
// tred2/tql2). a: n x n row-major, in; values ascending; vectors[i] = eigenvector of values[i].
void SymmetricEigen(const std::vector<double>& a, int n, std::vector<double>& values, std::vector<std::vector<double>>& vectors);

} // namespace rm
