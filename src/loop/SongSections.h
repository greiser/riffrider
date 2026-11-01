#pragma once
// Automatic song sections from beat-synchronous features. Owned by: loop/region piece.
//
// Pure computation, no wx, no allocation on any audio thread (runs inside AnalyzeSong on a worker).
// Round 7, iterations 2 and 3 (see ARCHITECTURE.md and src/loop/eval/sections_train.py):
//  * bar grid: the downbeat phase is the one where the short-range change (4-beat checkerboard novelty
//    of timbre and harmony), the chord change and the low-band onsets are strongest on average; the
//    sections and the app's bar ruler both use it.
//  * boundaries: two small tables of boosted decision trees (compiled in, no download, no neural
//    network) read 49 numbers per beat (novelty of timbre / harmony at 4, 16 and 32 beats, structural
//    features of the repetition, loudness change, noise change, chord change, onsets, bar / 4-bar /
//    8-bar position, place in the song):
//      - "a section change is near" (within 3 beats): its peaks above 0.15, at least 8 beats apart,
//        are the candidate boundaries; how many follows the music, not the song's length;
//      - "the change is exactly here": each boundary goes to the bar line within +-2 beats where it is
//        highest. Every boundary is on a bar line.
//    A second look (iteration 3, "cut" trees on 24 numbers per candidate): the boundary in the context
//    of the sections on either side (how alike they are in harmony, timbre and pitch, how much each
//    resembles another section of the song, their lengths, the loudness step, noise). The least likely
//    candidate is dropped while it is below 0.3 and the rest are looked at again.
//  * noise at either end (crowd, talk, tuning, silence): trees on 312 numbers per beat (timbre, its
//    spread and frame-to-frame motion inside the beat, pitch bands, onsets, smoothed over 8 and 32 beats). Consecutive noise
//    pieces are one Intro / Outro; a lead-in or tail under 2 s joins it (so 0:00 is always covered).
//  * labels: Laplacian spectral clustering of the beats (McFee & Ellis 2014, 3 clusters), each section
//    takes its beats' majority cluster: A, B, C. Two neighbors with the same letter across a boundary
//    the cut trees give less than 0.5 are one section (no "A1 A2 A3" runs of one verse).
//  * Solo: trees on the same 312 numbers (+ the place in the song) give "this is a solo" and "a voice
//    leads here"; a music section of at least 8 s with a mean solo probability above 0.4 and a mean
//    voice probability below 0.6 is a Solo (precise rather than complete: about 7 of 10 sections it
//    names are solos, about 1 in 6 solos is found; see ARCHITECTURE.md).
// The per-beat trees were fitted on 71 SALAMI songs and the cut trees on 151 further ones, none of
// them in either eval set (sections_train.py writes SongSectionsTrees.inc from the features this code
// dumps with --sections-batch-features).
#include <cstdint>
#include <string>
#include <vector>

namespace rm {

struct SectionInput {
    std::vector<double> beatTimes;                 // seconds, one per beat
    int beatsPerBar = 4;
    std::vector<std::vector<double>> chroma;       // 12, unit length
    std::vector<std::vector<double>> mfcc;         // 20 (c0 = loudness)
    std::vector<std::vector<double>> pitch;        // 60 semitone bands, dB
    std::vector<std::vector<double>> spread;       // 12: spread of the frame MFCC 1..12 inside the beat
    std::vector<std::vector<double>> motion;       // 16: frame-to-frame change (MFCC 1..12, 3 octaves), band peakiness
    std::vector<double> lowOnset, onset;           // low-band / full-band onset strength at the beat
    double durationSeconds = 0;
};

struct SectionCut {
    int beat = 0;              // first beat of the section (0 = song start)
    std::string label;         // "A", "B", ... or "Intro" / "Outro" / "Solo"
};

// Dev dump (--sections-batch-features): the per-beat inputs and outputs of the trees.
struct SectionDebug {
    std::vector<std::vector<double>> boundaryFeatures;   // n x kBoundaryFeatures
    std::vector<std::vector<double>> beatFeatures;       // n x kBeatFeatures
    std::vector<double> pNear, pExact, pNoise, pVoice, pSolo;
    std::vector<int> cutBeats;                           // the candidate boundaries (before the cut trees)
    std::vector<std::vector<double>> cutFeatures;        // their kCutFeatures numbers
};

struct SectionResult {
    std::vector<SectionCut> cuts;   // the first is beat 0, the song start; empty for too few beats
    int downbeat = 0;               // beats[i] starts a bar when (i - downbeat) % beatsPerBar == 0
};

inline constexpr int kBoundaryFeatures = 49;
inline constexpr int kBeatFeatures = 312;
inline constexpr int kCutFeatures = 24;

SectionResult DetectSections(const SectionInput& in, SectionDebug* debug = nullptr);

// Largest difference between the compiled trees and the training script's predictions on the reference
// rows stored with them (sections_train.py); --loop-selftest wants it near 0.
double SectionTreesSelfCheck();

// Symmetric eigen decomposition (Householder tridiagonalization + implicit QL, as in EISPACK
// tred2/tql2). a: n x n row-major, in; values ascending; vectors[i] = eigenvector of values[i].
void SymmetricEigen(const std::vector<double>& a, int n, std::vector<double>& values, std::vector<std::vector<double>>& vectors);

} // namespace rm
