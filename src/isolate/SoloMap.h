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
// (highlight 1). The estimate (spotG / spotR) is the stem's power and the mix's power less the stem's, per stem position
// step and bin: EstimateRegionGain's keepDb is then the share of the separated guitar a box holds (measured on the stem,
// not estimated from the mix). Round 11 ("iso-trim"): the stem view has NO numbered spots. Round 10 numbered the guitar's
// parts and guessed a second guitar (spot 1 "the likely lead", canceled with a stereo null); that guess held on 1 of 3
// independent two-guitar mixes and announced two guitars on 6 of 13 real excerpts, so it was removed with the parts.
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
    bool vouched = false;  // round 12 iteration 2: box 1 from the mix, the box whose calibrated range vouches for the most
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
    std::vector<double> readGa, readRa;   // round 12: the same over the loop's first half only (the range's features)
    std::vector<double> confP;            // round 12: power x |2 share - 1| (how sure the learned share is), cumulative like spotG
    std::vector<MapSpot> spots;           // best first (empty until the second stage)
    double spotSeconds = 0;               // wall time of the last spot search
    std::string source;                   // "energy", "learned share", "guitar stem"; round 11: "guitar stem view" (stem view)
    bool stemView = false;                // round 10: the map of the guitar stem itself (see above; no spots)
    std::vector<double> keptNLo, keptNHi; // round 11 iteration 2: keptN binned by the min / max of the stem's and the mix's position
    std::vector<double> keptW, keptN;     // round 11, stem view: the stem's power the filter's stem mask keeps, cumulative like
                                          // spotG: x share^2 (the whole guitar) / x share^(2 kStemNarrowPow) (a narrowing box)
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
// Round 11 ("iso-trim"), the stem view only: the share of the SEPARATED guitar (the stem) a box keeps through the filter's
// own stem mask (each bin x the stem's share, or its share ^ kStemNarrowPow in a box that narrows the guitar), dB of the
// stem's power. Measured from the stem and the mix, nothing estimated: what the readout says and what the stem state's
// border drag keeps (IsolateMapView.cpp kBorderMinKeepDb). False outside the stem view.
bool StemBoxKeptDb(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double& keptDb);
// Round 12 ("iso-refine"): without the stems the readout gives the guitar's gain over the rest in a box as a RANGE that is
// calibrated to hold the true gain (eval/range_study.py on the 29 dev windows only; checked on the 13 eval excerpts), not one
// number: the estimate's error is large (RMS about 4 dB) and depends on the box. Iteration 2: the two ends are linear
// quantile regressions of the estimate's error on its own features, widened by a conformal margin from leave-one-song-out
// residuals; box 1 from the mix is the box whose range's low end is highest (SoloMap.cpp VouchedBox), with its own margin.
// A range wider than kGuessMaxWidthDb is no useful guess and shows no number. Only for the settings it was calibrated at (Rest -40 dB, not
// muted, Fuller tone, Keep harmonics and Hear removed off): the panel checks them.
inline constexpr int kGuessFeatures = 21;
inline constexpr int kGuessBends = 3;   // iteration 2: three bent features after them (SoloMap.cpp GuessFrom)
inline constexpr double kGuessMaxWidthDb = 14.0;
// The features (the order eval/range_study.py reads them in): readout gain, readout keep, spot gain, spot keep, plain gain,
// plain keep, mix in the box (dB), band width (octaves), stereo width (0..2), the loop's estimated guitar-to-rest (readout),
// the same by the plain share, log2(low / 200 Hz), log2(high / 2 kHz), the readout's guitar share inside the box (dB), the
// difference of the estimate between the loop's halves, how sure the share is inside the box (0..1), the most the estimate
// moves when one edge moves a semitone or 0.08; the box is one of the map's numbered spots (1 / 0), that times the readout
// gain, the readout gain minus the plain one, the mix in the box (dB, at least -60).
bool BoxGuessFeatures(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double* f);
struct GainGuess {
    bool ok = false;              // a map with an estimate from the mix
    bool useful = false;          // the range is at most kGuessMaxWidthDb wide: show it
    bool box1 = false;            // the box is box 1 from the mix (the vouched box): its range carries its own dev margin too
    double estDb = 0;             // the readout's own estimate (EstimateRegionGain)
    double loDb = 0, hiDb = 0;    // the calibrated range
    int shownLo = 0, shownHi = 0; // as shown: rounded outward to whole dB
    double widthDb = 0;           // shownHi - shownLo
};
GainGuess NoStemGainGuess(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi);
// Round 12 iteration 3: a whole-register box (low edge 100 - 400 Hz, top 1.5 - 5.2 kHz, at least 0.24 of the stereo width): its
// range has its own dev-calibrated margins and box 1 without the stems is one of them.
bool InWholeRegister(double lowHz, double highHz, double panW);
// "+3 to +11 dB" (never "-0", "+0" or "-0 to")
std::string FormatGainRange(int lo, int hi);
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
