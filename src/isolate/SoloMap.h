#pragma once
// The solo map (round 7): where the loop's sound sits by frequency AND stereo position, and where the guitar
// likely is. Owned by: isolate piece.
//
// Automatic isolation cannot find every solo, so the player tunes the region by hand; the map lets them
// see where to put it instead of guessing. For the loop (or selection, else the 13 s around the playhead)
// it accumulates the mix's spectrum (2048-point Hann STFT, hop 1024, the learned guitar share's own
// analysis) into cells of
//   frequency: kMapCols columns, log-spaced from kMapLoHz to kMapHiHz (one semitone each), and
//   stereo position: kMapRows rows from -1 (left) to +1 (right), each cell's position from its 3 frames x
//   3 bins of channel power (as the filter's stereo window measures it),
// and per cell:
//   energy     the mix's power (the map's brightness),
//   guitarFrac 0..1, how much of the cell's power is likely guitar:
//                - the song's guitar stem when it has been split (stem power / mix power per cell),
//                - else the built-in learned guitar share (GuitarShare.h; compiled-in trees, no model, what
//                  a fresh install has; the trees run on at most kMapTreeFrames frames, the frames in
//                  between interpolated, so a 25 s loop is ready in well under a second),
//   highlight  0..1, what the map paints (gray at 0.15 to full amber at 0.6): with the stem the share itself;
//              without it (iteration 3) the share stretched per loop through its own quantiles over the
//              visible cells (StretchHighlight: 20 % -> 0.15, the median -> 0.375 = half amber, 85 % -> 0.6),
//              because the learned share is not calibrated across songs; the order of the cells is kept.
//   contrast   dB, the cell's power per second in the loop against the rest of the song (empty = no outside).
//              Not part of the highlight since iteration 3 (it ranks guitar cells below the rest on the full
//              eval songs); the map can hatch the cells at least kLouderDb louder in the loop ("louder in this
//              loop", off by default).
// Progressive: the energy map first (tens of ms), then the highlight.
//
// Also kept per analysis frame: each bin's cell and power, for the time slice at the playhead (the cells
// sounding right now).
//
// Spots (round 7, iteration 2): where the guitar sounds most ALONE. A box drawn around all of the amber
// keeps the guitar but keeps most of the rest too (the amber shares its cells with other parts); what
// isolates is a box where little else plays. From the same estimate (each bin and frame of the map's
// analysis at its own stereo position, kSpotQ steps, split by its cell's guitar share: the guitar stem's when
// split, else the learned share pooled over the loop), every box of a half-semitone grid (3 to 36 semitones
// wide, edges on notes and quarter tones) x a stereo grid of 0.08 (at least 0.24 wide) is scored the way the
// filter will treat it
// (its soft band and stereo edges, the rest at -40 dB): the estimated guitar-to-rest gain over the plain mix.
// The best kMapSpots boxes that do not overlap are the map's numbered spots (1 = the best guess); clicking
// one makes it the region. On the 13 eval excerpts (true stems, src/isolate/eval/results/fit_eval.md) spot 1
// alone is the (s1) row and the best of the three (a player who tries each) the (s3) row. The same estimate
// gives the "about +N dB" readout of any region being drawn (EstimateRegionGain).
// Iteration 5: the spots keep the guitar's tone. A box qualifies only when it keeps at least kSpotMinKeepDb of the
// loop's estimated guitar (spot 1 of iteration 4 kept -21 dB on average: a thin sliver), and the estimate is made
// from each bin-frame's own learned share (the map's last pass runs the trees on every frame), sharpened
// (kSpotSharpen x its log-odds), instead of the share pooled per cell; with the stem, each bin-frame's stem share.
// Iteration 7: a spot's keep must hold by the unsharpened share too (kSpotPlainKeepDb; where the two disagree the trees are
// unsure and the true keep was -12 dB or less), spots 2 and 3 keep kSpotMinKeep23Db; the live readout (and the spots' shown
// estimates) use the share with its log-odds lifted by kReadoutLift before the sharpening (it under-read wide boxes by ~5 dB).
// Iteration 6: one to three spots that stand apart (kSpotGapSemis / kSpotGapPan) and each keep the tone and isolate
// (spots 2 and 3 at least kSpotMinGainDb), numbered only on the finished map (about 1 s for a 25 s loop: its last pass runs
// the trees on the bin-frames within kMapFinalDb of the loudest only), so the lit boxes never move.
//
// Round 10 ("iso-stem"): the STEM VIEW (MapRequest::stemView, the panel's map while the song's stems exist and the guitar
// plays from its stem): the map is the guitar stem itself, what lives inside the guitar part. Each cell's brightness is the
// stem's power, its stereo position the stem's own (3 frames x 3 bins of the stem's channel power), every cell is guitar
// (highlight 1). The spots are the guitar's PARTS (FindPartSpots): the stem's power over frequency x stereo position,
// smoothed (kPartSmoothSemis across, one row down), split into basins around its peaks where a valley runs between them
// (a saddle below kPartSaddle of the lower peak), each part's box the cells holding the middle kPartCoverQ of its power;
// spot 1 = the part with the most power (a lead over a rhythm guitar 6 dB under it), spots 2 and 3 the next parts holding
// at least kPartMinShare of the stem. The estimate (spotG / spotR) is the stem's power and the mix's power less the
// stem's, per stem position step and bin: EstimateRegionGain's keepDb is then the share of the separated guitar a box
// keeps (measured on the stem, not estimated from the mix).
#include "audio/AudioTypes.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rm::isolate {

inline constexpr int kMapCols = 100;           // one semitone each
inline constexpr double kMapLoHz = 40.0;       // ~E1 .. G9: the learned share's analyzed range ends at 12.9 kHz
inline constexpr double kMapHiHz = 12901.59;     // 40 Hz x 2^(100/12)
inline constexpr int kMapRows = 25;            // stereo position steps of 0.08
inline constexpr int kMapTreeFrames = 280;     // the learned share runs its trees on at most this many frames
inline constexpr double kMapVisibleDb = 50.0;  // the map shows cells within this of its loudest cell
inline constexpr int kSpotQ = 50;              // stereo position steps of the spot estimate (0.04)
inline constexpr int kMapSpots = 3;            // numbered spots on the map
inline constexpr double kLouderDb = 6.0;       // "louder in this loop": cells this much louder than in the rest of the song
inline constexpr double kSpotMinKeepDb = -7.5;  // iteration 5: a spot keeps at least this much of the loop's estimated guitar
inline constexpr double kSpotSharpen = 4.5;     // iteration 5: the learned share's log-odds x this in the spot estimate
inline constexpr double kSpotGapSemis = 2.0;    // iteration 6: a later spot is at least this far from an earlier one in frequency ...
inline constexpr double kSpotGapPan = 0.16;     // ... or this far in stereo position (spots never touch)
inline constexpr double kSpotMinGainDb = 3.0;   // iteration 6: spots 2 and 3 isolate at least this much (estimated), else fewer spots
inline constexpr double kMapFinalDb = 45.0;     // iteration 6: the map's last pass runs the trees on the bin-frames within this of the loudest
inline constexpr double kSpotPlainKeepDb = -14.0;  // iteration 7: a spot also keeps at least this much by the UNsharpened share
inline constexpr double kSpotMinKeep23Db = -6.0;   // iteration 7: spots 2 and 3 keep at least this much (estimated)
inline constexpr double kReadoutLift = 0.5;        // iteration 7: the readout's estimate: the share's log-odds + this before sharpening

// One numbered spot: a box (band x stereo window) and its estimated guitar-to-rest gain over the plain mix.
struct MapSpot {
    double lowHz = 0, highHz = 0, panLo = -1, panHi = 1;
    double gainDb = 0;     // estimated (the live readout's estimate, EstimateRegionGain), dB
    double keepDb = 0;     // estimated share of the loop's guitar kept, dB (the readout's)
    double selGainDb = 0, selKeepDb = 0;   // iteration 7: the same by the estimate the spots are chosen with
    double nullPan = 9.0;  // round 10 iteration 3: the stereo position the filter nulls with this spot (Params::nullPan; > 1 = none)
};

struct SoloMap {
    int cols = kMapCols, rows = kMapRows;
    double loHz = kMapLoHz, hiHz = kMapHiHz;
    int64_t a = 0, b = 0;                 // analyzed range (source frames)
    int64_t start = 0;                    // first analysis window's start
    int frames = 0, hop = 1024, window = 2048;
    std::vector<float> energy;            // rows x cols (row 0 = left), mix power
    std::vector<float> highlight;         // rows x cols, 0..1 (empty until the second stage)
    std::vector<float> guitarFrac;        // rows x cols, the guitar's share (the highlight before the display stretch)
    std::vector<float> contrast;          // rows x cols, dB (empty = no outside)
    std::vector<float> readyHighlight;    // the first (quick) highlight, as shown at readySeconds
    std::vector<uint16_t> cellOf;         // frames x bins (bins 0..kShareBins-1): cell index, 0xFFFF = none
    std::vector<float> power;             // frames x bins
    std::vector<double> spotG, spotR;     // kSpotQ x (kShareBins + 1): estimated guitar / rest power, cumulative over bins
    std::vector<double> plainG;           // iteration 7: the same guitar power by the unsharpened share (the spots' second keep check)
    std::vector<double> readG, readR;     // iteration 7: the live readout's estimate (empty = spotG / spotR)
    std::vector<MapSpot> spots;           // best first (empty until the second stage)
    double spotSeconds = 0;               // wall time of the last spot search
    std::string source;                   // "energy", "learned share", "guitar stem"; round 10: "guitar stem parts" (stem view)
    bool stemView = false;                // round 10: the map of the guitar stem itself (see above)
    std::vector<int> partOf;              // round 10, stem view: each cell's part (-1 = none), parts numbered by power
    std::string leadWhy;                  // round 10 iteration 2, stem view: why spot 1 is the likely lead (empty = the main part)
    double leadNull = 9.0;                // iteration 3: the position spot 1 nulls (> 1 = none)
    std::vector<double> panPlain, panInPhase;   // iteration 3, stem view: the stem's power over kSpotQ stereo steps (sum 1), plain / in phase
    bool done = false;
    double firstSeconds = 0, readySeconds = 0, seconds = 0;   // wall time to the energy map / the first highlight / finished
    double maxDb = -200.0;                // loudest cell (dB)

    int cell(int row, int col) const { return row * cols + col; }
    double colHz(double c) const;          // frequency at fractional column c (0 = loHz, cols = hiHz)
    double colOf(double hz) const;         // fractional column of hz
    static double rowPan(double r, int rows = kMapRows);   // stereo position at fractional row r (0 = -1, rows = +1)
    static double rowOf(double pan, int rows = kMapRows);
    // The cells sounding at source frame `pos` (energy of the analysis frames within +-1 of it), or empty.
    std::vector<float> sliceAt(int64_t pos) const;
};

struct MapRequest {
    AudioDataPtr mix;
    int64_t a = 0, b = 0;
    AudioDataPtr guitar;                  // the song's guitar stem (null = none)
    int64_t guitarOffset = 0;             // stem frame = song frame - offset
    bool contrast = true;                 // measure the contrast against the rest of the song outside [a, b)
    bool stemView = false;                // round 10: the map of the guitar stem itself (needs `guitar`)
};

// Estimated guitar-to-rest gain (dB over the plain mix) of a region on this map's estimate; false while the
// map has no guitar estimate yet. keepDb: the estimated share of the guitar kept.
bool EstimateRegionGain(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double& gainDb, double* keepDb = nullptr);
// Round 9 iteration 2: the same gain by the UNsharpened learned share (plainG; the rest is the mix less it). The widening
// warning weighs it with the readout's own (IsolatePanel.cpp, kWarnPlainW): where the two disagree the trees are unsure.
// False without it (a map from the guitar stem has no separate plain share).
// Iteration 3: keepDb = the guitar kept by that share (dB of its total), mixDb = the mix power in the region (dB of the
// loop's): the widening warning also weighs how much more mix a wider box takes than guitar (IsolatePanel.cpp kWarnShareDb).
bool EstimateRegionGainPlain(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double& gainDb,
                             double* keepDb = nullptr, double* mixDb = nullptr);
// Round 9 iteration 2: what the guidance may call "keeps its tone". On the 13 eval excerpts the readout's keep for box 1
// read about 1.5 dB above the true one (mean -7.9 against -8.7 dB, up to 3 dB), so only a box estimated at this or better
// is said to keep the tone (its true keep was -6.7 dB or better on all three that qualified); the rest are said to keep
// the notes, a little thinner.
inline constexpr double kGuideToneKeepDb = -7.5;
// Round 9 iteration 3: ONE wording of the guitar a box keeps, for the guidance card, the guidance line over the map and
// the live readout (iteration 2's readout judged by -9 dB while the card judged by kGuideToneKeepDb, so the same box 1 was
// "a little thin: widen it" in the readout and "use it as it is" on the card). Below kThinKeepDb a box is thin (most of the
// guitar's tone is outside it); between the two it keeps the guitar's notes, a little thinner, and nothing tells the player
// to widen it (widening is what let the band back in).
inline constexpr double kThinKeepDb = -12.0;
enum class ToneKept { Full, Notes, Thin };
inline ToneKept ToneOf(double keepDb) { return keepDb >= kGuideToneKeepDb ? ToneKept::Full : keepDb >= kThinKeepDb ? ToneKept::Notes : ToneKept::Thin; }
// The live readout's isolation estimate was this many dB off the true gain on average on the 13 eval excerpts (3.8 dB,
// results/fit_eval.md): the guidance gives its numbers as estimates that can be this far off.
inline constexpr double kEstimateErrDb = 4.0;
// The spot search (exposed for the self-test): fills m.spots from m.spotG / m.spotR.
void FindSpots(SoloMap& m);
// Round 10, the stem view's spots: the guitar's parts (see the top of this file), from m.energy. Fills m.spots and m.partOf.
inline constexpr double kPartSmoothSemis = 9.0;   // the smoothing across frequency (Gaussian sigma, semitones; eval/stem_parts_study.py)
inline constexpr double kPartSaddle = 0.4;        // two peaks are two parts when the valley between them is below this x the lower
inline constexpr double kPartCoverQ = 0.90;       // a part's box: the cells with the middle 90 % of its power (by frequency and position)
inline constexpr double kPartMinShare = 0.05;     // spots 2 and 3: a part with at least this share of the stem's power
void FindPartSpots(SoloMap& m);
struct MapRequest;
// Iteration 3: spot 1 nulls a guitar panned to one position (see kLeadRidge* below); true when it replaced m.spots.
bool FindLeadNull(const MapRequest& r, SoloMap& m, const std::atomic<bool>* cancel = nullptr);
// Round 10 iteration 2, "the lead rule": when the stem holds two guitars apart, spot 1 is the likely LEAD and spot 2 the
// other (FindLeadSplit, SoloMap.cpp): a guitar panned hard to one side (its two outermost rows hold kLeadEdgeShare of the
// stem and kLeadEdgeRatio x the two rows next to them) makes spot 1 everything but that side (the window stopping
// kLeadEdgeMargin short of it, so the filter nulls that side) in the band with the most stem over the rest that keeps
// kLeadKeepDb of the window's stem; else two registers (two peaks of the stem's power over frequency, kLeadGapCols apart,
// a valley kLeadValleyDb deep between them) make spot 1 the upper register (a lead usually plays above the rhythm).
inline constexpr double kLeadEdgeShare = 0.03, kLeadEdgeRatio = 1.3, kLeadEdgeMargin = 0.88, kLeadKeepDb = -3.0;
inline constexpr double kLeadOtherWidth = 0.32;     // spot 2 for a panned guitar: 0.32 wide around its position
inline constexpr double kLeadSmoothCols = 3.0, kLeadPeakDb = 12.0, kLeadValleyDb = 3.0;
inline constexpr int kLeadGapCols = 12;
// Iteration 3 (FindLeadNull, SoloMap.cpp; the i2 verifier's two-guitar mixes: a rhythm guitar panned to -0.75 was not seen,
// and nulling a hard-right one left the separation's own leak of the band as the limit). The guitar panned to ONE position
// is found from the stem's power over stereo position, kSpotQ steps, each bin-frame at its own position:
//  - at a hard side: the 4 outermost steps of one side hold kLeadEdgeShare of the stem and kLeadEdgeRatio x the 4 next;
//  - else a sharp ridge of in-phase power (each bin-frame weighted by its channels' phase agreement ^ kLeadCohPow, so a
//    mono-panned guitar stands out of a stereo-wide one): 3 steps at least kLeadRidgeRatio x the 4 steps either side,
//    holding kLeadRidgeCore of the in-phase power, at least kLeadRidgeCenter from the center, with at least
//    kLeadRidgeOutside of the stem's power outside 7 steps around it (else it is the only guitar).
// Spot 1 (the likely lead) then nulls that position (MapSpot::nullPan), its window stopping kLeadNullGap short of it, and
// takes the band (low edge from kLeadLowHz, high from kLeadHighHz) with the most stem over the rest AFTER the null (each
// bin-frame weighted by its stem share squared, as the filter applies it) that keeps at least kLeadEstKeepDb of the stem
// after the null; spot 2 is the panned guitar, kLeadOtherWidth around its position.
inline constexpr double kLeadRidgeRatio = 2.5, kLeadRidgeCore = 0.06, kLeadRidgeCenter = 0.2, kLeadRidgeOutside = 0.5;
inline constexpr double kLeadCohPow = 16.0, kLeadNullGap = 0.12, kLeadEstKeepDb = -4.5;
inline constexpr double kLeadLowHz[] = {20.0, 150.0, 200.0, 250.0, 300.0, 400.0, 500.0, 630.0, 800.0};
inline constexpr double kLeadHighHz[] = {20000.0, 8000.0, 5000.0};
// The no-model highlight as displayed (iteration 3): `share` stretched by its quantiles over m's visible cells.
void StretchHighlight(const SoloMap& m, const std::vector<float>& share, std::vector<float>& out);

// Blocking (the builder's worker, the CLI). `stage` gets the energy map first; may be empty.
bool BuildSoloMap(const MapRequest& r, SoloMap& out, const std::atomic<bool>* cancel = nullptr,
                  const std::function<void(const SoloMap&)>* stage = nullptr);

// UI-thread front end: one worker; a new request cancels the running one. latest() is the newest
// published (partial or finished) map.
class MapBuilder {
public:
    MapBuilder() = default;
    ~MapBuilder();
    void start(const MapRequest& r);
    void cancel();
    bool running() const;
    bool sameRequest(const MapRequest& r) const;
    const AudioData* latestMix() const { return m_mix; }
    std::shared_ptr<const SoloMap> latest() const;
    uint64_t serial() const { return m_serial.load(); }   // bumps on every publish
    SoloMap waitBlocking(const MapRequest& r);           // automation

private:
    struct Run { std::atomic<bool> cancel{false}, done{false}; };
    void publish(std::shared_ptr<const SoloMap> m);
    void reap(bool all);
    mutable std::mutex m_mutex;
    std::shared_ptr<const SoloMap> m_latest;
    std::atomic<uint64_t> m_serial{0};
    std::shared_ptr<Run> m_run;
    std::vector<std::pair<std::thread, std::shared_ptr<Run>>> m_threads;
    const AudioData* m_mix = nullptr;
    const AudioData* m_stem = nullptr;
    bool m_stemView = false;
    int64_t m_a = -1, m_b = -1;
};

} // namespace rm::isolate
