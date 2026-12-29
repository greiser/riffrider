#pragma once
// Automatic song sections from beat-synchronous features. Owned by: loop/region piece.
//
// Pure computation, no wx, no allocation on any audio thread (runs inside AnalyzeSong on a worker).
//
// Round 8: when the caller passes the section network's curves (SectionInput::net*, loop/SectionNet.*),
//  * the bar grid's downbeat phase is the one where the network's "a bar starts here" is highest on average;
//  * the boundaries are the peaks of its "a section starts here" curve (above 0.4, the highest within 6 s),
//    each moved to the bar line within one beat of its nearest beat, or left on that beat when there is none
//    (a change in the middle of a bar); at least 8 beats apart, the strongest first;
//  * the second look of the cut trees is skipped; two neighbors with the same letter across a peak below
//    0.55 are one section.
// Noise ends, letters and Solo are as below. Without the curves everything below applies unchanged.
// Round 7, iterations 2 to 4 (see ARCHITECTURE.md and src/loop/eval/sections_train.py):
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
//    resembles another section of the song, their lengths, the loudness step, noise; iteration 4: whether
//    either side repeats the other or another section, the same chords in the same order at any lag).
//    The least likely candidate is dropped while it is below 0.3 and the rest are looked at again.
//  * noise at either end (crowd, talk, tuning, silence): trees on 312 numbers per beat (timbre, its
//    spread and frame-to-frame motion inside the beat, pitch bands, onsets, smoothed over 8 and 32 beats). Consecutive noise
//    pieces are one Intro / Outro; a lead-in or tail under 2 s joins it (so 0:00 is always covered).
//  * labels (iteration 4): the sections are grouped by how well they repeat each other (the best mean
//    harmony similarity along one diagonal, plus a bonus when their beats share a Laplacian spectral
//    cluster, McFee & Ellis 2014), average linkage while the closest groups are above 0.3: a verse and
//    its repeat share a letter, a passage that repeats nothing gets its own. Two neighbors with the same
//    letter across a boundary the cut trees give less than 0.5 are one section; two Solo pieces always.
//  * Solo: trees on the same 312 numbers (+ the place in the song) give "this is a solo" and "a voice
//    leads here"; a music section of at least 8 s with a mean solo probability above 0.5 and a mean
//    voice probability below 0.6 is a Solo (precise rather than complete: about 8 of 10 Solo chips are
//    solos, most solos are not named; see ARCHITECTURE.md).
// The per-beat trees were fitted on 71 SALAMI songs and the cut trees on those and 151 further ones, none
// of them in either eval set (sections_train.py writes SongSectionsTrees.inc from the features this code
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
    // What the section network hears (loop/SectionNet.*). netStep 0: no network, the trees find the boundaries.
    double netStep = 0;                            // seconds per step; step i is centered on (i + 0.5) * netStep
    std::vector<float> netBoundary, netDownbeat;   // per step: a section starts here / a bar starts here
    // Dev switches for measurements (RIFFRIDER_SECNET_*); the defaults are what ships.
    double netThreshold = 0.4;                     // boundary peaks above this ...
    int netWindow = 64;                            // ... that are the highest within +-this many steps
    int netPhase = 1;                              // bar grid: 0 as without the network, 1 from its bar starts, 2 both
    bool netCutTrees = false;                      // also the second look of the cut trees
    double netMerge = 0.55;                        // same label on both sides and a peak below this: one section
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
    std::vector<int> keptBeats;                          // the boundaries the cut trees keep ...
    std::vector<double> keptProb;                        // ... and their cut probability
    std::vector<int> beatCluster;                        // spectral cluster of each beat (0 outside the music)
};

struct SectionResult {
    std::vector<SectionCut> cuts;   // the first is beat 0, the song start; empty for too few beats
    int downbeat = 0;               // beats[i] starts a bar when (i - downbeat) % beatsPerBar == 0
};

inline constexpr int kBoundaryFeatures = 49;
inline constexpr int kBeatFeatures = 312;
inline constexpr int kCutFeatures = 31;

SectionResult DetectSections(const SectionInput& in, SectionDebug* debug = nullptr);

// Largest difference between the compiled trees and the training script's predictions on the reference
// rows stored with them (sections_train.py); --loop-selftest wants it near 0.
double SectionTreesSelfCheck();

// Symmetric eigen decomposition (Householder tridiagonalization + implicit QL, as in EISPACK
// tred2/tql2). a: n x n row-major, in; values ascending; vectors[i] = eigenvector of values[i].
void SymmetricEigen(const std::vector<double>& a, int n, std::vector<double>& values, std::vector<std::vector<double>>& vectors);

} // namespace rm
