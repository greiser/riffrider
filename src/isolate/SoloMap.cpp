#include "isolate/SoloMap.h"

#include "isolate/GuitarShare.h"
#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <memory>
#include <numeric>
#include <unordered_map>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kN = kShareN, kH = kShareHop, kB = kShareBins;
constexpr uint16_t kNone = 0xFFFF;
// Contrast against the rest of the song (round 7 iteration 3): no longer weighs the guitar highlight. Measured on
// the 10 full songs behind the AlbumDB eval excerpts (loop = the excerpt, the rest of the song outside it;
// src/isolate/eval/results/fit_eval.md) the contrast alone ranks guitar-dominant cells BELOW the rest (ROC AUC
// 0.40: the guitars play all song long, what swells in a section is mostly something else), and any weight on it
// lowered the highlight's AUC (the old x1.26 cap: -0.001; x2: -0.006). It is kept as its own cue the player can switch on
// ("Louder here": a hatch over cells at least kLouderDb louder per second than in the rest of the song). Those few
// cells (2 % of the visible ones) ARE enriched for guitar: 59 % guitar-dominant against 34 % of all visible cells on
// the excerpt loops, 48 % against 32 % on 13 s loops: a hint where a solo enters, too sparse to rank the map by.
// Display stretch of the no-model highlight (iteration 3): the learned share is not calibrated across songs (its
// median over the map's visible cells runs from 0.18 to 0.83 on the eval excerpts), so a fixed color scale left
// some maps almost gray (Take On The Seas: 5 % of the guitar-dominant cells half amber) and others all amber
// (Lunar Yank: 92 % of the other cells). The displayed highlight is the share mapped per loop through its own
// quantiles over the visible cells: kStretchLoQ -> 0.15 (gray), the median -> 0.375 (half amber), kStretchHiQ ->
// 0.6 (full amber), piecewise linear and strictly increasing (the order of the cells, so the AUC, is unchanged).
// The median is held within kStretchMidMin..kStretchMidMax so a loop with little or no guitar is not painted amber.
// With the guitar stem the share is a real power share and is shown as it is.
constexpr double kStretchLoQ = 0.20, kStretchHiQ = 0.85, kStretchMidMin = 0.12, kStretchMidMax = 0.80;
constexpr int kOutsideFrames = 600;   // analysis frames sampled from the rest of the song (at most)

std::vector<float> HannWin()
{
    std::vector<float> w(static_cast<size_t>(kN));
    for (int j = 0; j < kN; ++j) w[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / kN));
    return w;
}

// Channel powers of one window starting at `st` (bins 0..kB-1). `frames` = the audio's length.
void FramePowers(const AudioData& x, int64_t st, int64_t offset, const Fft& fft, const std::vector<float>& win,
                 std::vector<std::complex<float>>& z, float* l2, float* r2)
{
    const int64_t len = x.frames();
    for (int j = 0; j < kN; ++j) {
        const int64_t p = st + j - offset;
        float l = 0.f, r = 0.f;
        if (p >= 0 && p < len) { l = x.samples[size_t(2 * p)]; r = x.samples[size_t(2 * p + 1)]; }
        z[size_t(j)] = {win[size_t(j)] * l, win[size_t(j)] * r};
    }
    fft.forward(z.data());
    for (int k = 0; k < kB; ++k) {
        const std::complex<float> zb = z[size_t(k)], zm = std::conj(z[size_t((kN - k) % kN)]);
        l2[k] = std::norm(0.5f * (zb + zm));
        r2[k] = std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm));
    }
}

std::vector<int> ColumnOfBin(const SoloMap& m)
{
    std::vector<int> col(size_t(kB), -1);
    for (int k = 1; k < kB; ++k) {
        const double hz = k * double(kEngineSampleRate) / kN;
        const int c = int(std::floor(m.colOf(hz)));
        if (c >= 0 && c < m.cols) col[size_t(k)] = c;
    }
    return col;
}

int RowOfPan(double pan, int rows) { return std::clamp(int(std::floor((pan + 1.0) / 2.0 * rows)), 0, rows - 1); }
} // namespace

double SoloMap::colHz(double c) const { return loHz * std::pow(hiHz / loHz, c / cols); }
double SoloMap::colOf(double hz) const { return std::log(std::max(hz, 1e-9) / loHz) / std::log(hiHz / loHz) * cols; }
double SoloMap::rowPan(double r, int rows) { return r / rows * 2.0 - 1.0; }
double SoloMap::rowOf(double pan, int rows) { return (pan + 1.0) / 2.0 * rows; }

std::vector<float> SoloMap::sliceAt(int64_t pos) const
{
    std::vector<float> e;
    if (frames <= 0 || cellOf.size() < size_t(frames) * kB) return e;
    const int64_t f = int64_t(std::floor(double(pos - start - window / 2) / hop + 0.5));
    if (f < -1 || f > frames) return e;
    e.assign(size_t(rows) * cols, 0.f);
    for (int64_t t = std::max<int64_t>(0, f - 1); t <= std::min<int64_t>(frames - 1, f + 1); ++t)
        for (int k = 1; k < kB; ++k) {
            const uint16_t c = cellOf[size_t(t) * kB + k];
            if (c != kNone) e[c] += power[size_t(t) * kB + k];
        }
    return e;
}

// ---------------------------------------------------------------------------
// Spots and the region estimate. A region's kept power as the filter will treat it: inside the band and the
// stereo window at full level, in each soft edge (+-1 semitone around a band edge = the filter's 1/6 octave
// edge, +-0.06 around a stereo edge = kPanEdge) at kEdgePow (the mean of the edge's raised-cosine weight
// squared), everything at least at the rest level (-40 dB, kRestPow). Checked against the true stems through
// the filter's own mask in src/isolate/eval/fit_eval.py (the (s1) / (s3) rows).
namespace {
constexpr double kEdgePow = 0.375, kRestPow = 1e-4;
constexpr double kSpotLoMidi = 28.0;                 // E1 (41 Hz)
constexpr double kSpotHiHz = 11000.0;
constexpr int kSpotMinHalf = 6, kSpotMaxHalf = 72;   // 3 .. 36 semitones, in half-semitone steps
constexpr int kSpotMinQ = 6, kSpotStepQ = 2;         // at least 0.24 wide, on a 0.08 grid (the map's rows)
constexpr int kVouchStepQ = 4;   // round 12: box 1's stereo grid (VouchedBox)
constexpr double kVouchPreferWidthDb = 10.0;   // round 12 iteration 3: box 1's range at most this wide when one is
// Round 12 iteration 3: the whole-register boxes (range_study.py CLASS_*): a box like the ones players draw around the guitar,
// its low edge 100 - 400 Hz, its top 1.5 - 5.2 kHz, at least 0.24 of the stereo width. Their range has its own margins
// (kGuessClassLo / Hi) and box 1 without the stems is one of them.
constexpr double kWholeLoMin = 100.0, kWholeLoMax = 400.0, kWholeHiMin = 1500.0, kWholeHiMax = 5200.0, kWholePanW = 0.24;
// Iteration 5: a spot must keep the guitar's tone. The best box by isolation alone is usually one tight cell that keeps
// a twentieth of the guitar or less (spot 1 of iteration 4: -21 dB of the guitar kept on average, and +0.5 dB on No More
// Mr Nice Guy, where it sat on almost no guitar); a player who follows it hears a thin sliver. So every spot is the
// best box by the estimated isolation among the boxes that keep at least kSpotMinKeepDb of the loop's estimated guitar
// (iteration 6: spots 2 and 3 too, see FindSpots). Measured on the 13 eval excerpts with the true stems through a model of the filter's mask
// (src/isolate/eval/spot_study.py; results/spot_study.md).
// (kSpotMinKeepDb, kSpotGapSemis, kSpotGapPan, kSpotMinGainDb: SoloMap.h)
// The estimate itself (iteration 5): each bin-frame's OWN learned share (the map's per-frame shares; its last pass runs
// the trees on every frame), sharpened by a logistic of kSpotSharpen x its log-odds (a share of 0.7 counts as 0.98,
// 0.3 as 0.02). The trees' shares are soft (a guitar-dominant bin often scores 0.6 - 0.7), which spread the estimated
// guitar over every box and made every box's estimate look alike (spot 1 read +4 to +8 dB where the true gains were +7 to
// +30); the share pooled per cell over the loop (iterations 2 - 4) also mixes the frames where the guitar plays with the
// ones where it rests. With the guitar stem each bin-frame's share is the stem's power over the mix's, not sharpened.
// kSpotSharpen and kSpotMinKeepDb were chosen together on the eval excerpts (sharpening 3 to 5 x keep -6.5 to
// -9 dB; spot_study.md). On 29 windows of the same songs outside the excerpts (where the guitar is loudest, mostly not a
// solo) the sharpening isolates more too (spot 1 +7.1 against +5.1 dB) but keeps much less than the estimate says
// (-14.2 dB at an estimated -7.5): there the trees take other parts for guitar.
// (kSpotSharpen: SoloMap.h)

int BinAt(double hz) { return std::clamp(int(std::ceil(hz / (double(kEngineSampleRate) / kN))), 1, kB); }
double HzOfMidi(double midi) { return 440.0 * std::exp2((midi - 69.0) / 12.0); }

struct BandBins { int b0, b1, b2, b3; };   // edge [b0, b1), inside [b1, b2), edge [b2, b3)
BandBins BandOf(double lo, double hi)
{
    const double e = std::exp2(1.0 / 12.0);
    BandBins b{BinAt(lo / e), BinAt(lo * e), BinAt(hi / e), BinAt(hi * e)};
    b.b1 = std::max(b.b1, b.b0);
    b.b2 = std::max(b.b2, b.b1);
    b.b3 = std::max(b.b3, b.b2);
    return b;
}
struct PanSteps { int a0, a1, a2, a3; };   // edge [a0, a1), inside [a1, a2), edge [a2, a3), in kSpotQ steps
PanSteps PanOf(double pl, double ph)
{
    const double q0 = (pl + 1.0) / 2.0 * kSpotQ, q1 = (ph + 1.0) / 2.0 * kSpotQ, h = 0.5 * kPanEdge / (2.0 / kSpotQ);
    auto rq = [](double v) { return std::clamp(int(std::floor(v + 0.5)), 0, kSpotQ); };
    PanSteps p{pl <= -1.0 ? 0 : rq(q0 - h), pl <= -1.0 ? 0 : rq(q0 + h), ph >= 1.0 ? kSpotQ : rq(q1 - h), ph >= 1.0 ? kSpotQ : rq(q1 + h)};
    p.a1 = std::max(p.a1, p.a0);
    p.a2 = std::max(p.a2, p.a1);
    p.a3 = std::max(p.a3, p.a2);
    return p;
}
// Per stereo step the band's kept power (edges weighted), cumulative over the steps (kSpotQ + 1 values).
void BandColumn(const std::vector<double>& cum, const BandBins& b, double* out)
{
    out[0] = 0;
    for (int q = 0; q < kSpotQ; ++q) {
        const double* c = cum.data() + size_t(q) * (kB + 1);
        out[q + 1] = out[q] + kEdgePow * (c[b.b1] - c[b.b0]) + (c[b.b2] - c[b.b1]) + kEdgePow * (c[b.b3] - c[b.b2]);
    }
}
double PanSum(const double* col, const PanSteps& p)
{
    return kEdgePow * (col[p.a1] - col[p.a0]) + (col[p.a2] - col[p.a1]) + kEdgePow * (col[p.a3] - col[p.a2]);
}
bool Totals(const SoloMap& m, double& gt, double& rt)
{
    gt = rt = 0;
    if (m.spotG.size() != size_t(kSpotQ) * (kB + 1) || m.spotR.size() != m.spotG.size()) return false;
    for (int q = 0; q < kSpotQ; ++q) {
        gt += m.spotG[size_t(q) * (kB + 1) + kB];
        rt += m.spotR[size_t(q) * (kB + 1) + kB];
    }
    return gt > 0 && rt > 0;
}
} // namespace

bool EstimateRegionGain(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double& gainDb, double* keepDb)
{
    // iteration 7: the readout's own estimate when there is one (kReadoutLift), else the spots'
    const bool own = m.readG.size() == size_t(kSpotQ) * (kB + 1) && m.readR.size() == m.readG.size();
    const std::vector<double>& G = own ? m.readG : m.spotG;
    const std::vector<double>& R = own ? m.readR : m.spotR;
    double gt = 0, rt = 0;
    if (G.size() != size_t(kSpotQ) * (kB + 1) || R.size() != G.size()) return false;
    for (int q = 0; q < kSpotQ; ++q) {
        gt += G[size_t(q) * (kB + 1) + kB];
        rt += R[size_t(q) * (kB + 1) + kB];
    }
    if (!(gt > 0 && rt > 0)) return false;
    double cg[kSpotQ + 1], cr[kSpotQ + 1];
    const BandBins b = BandOf(lowHz, highHz);
    BandColumn(G, b, cg);
    BandColumn(R, b, cr);
    const PanSteps p = PanOf(panLo, panHi);
    const double sg = kRestPow * gt + PanSum(cg, p), sr = kRestPow * rt + PanSum(cr, p);
    gainDb = 10.0 * std::log10(sg / sr) - 10.0 * std::log10(gt / rt);
    if (keepDb) *keepDb = 10.0 * std::log10(sg / gt);
    return true;
}

bool StemBoxKeptDb(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double& keptDb)
{
    const size_t n = size_t(kSpotQ) * (kB + 1);
    if (!m.stemView || m.keptN.size() != n || m.keptW.size() != n || m.spotG.size() != n) return false;
    double gt = 0;
    for (int q = 0; q < kSpotQ; ++q) gt += m.spotG[size_t(q) * (kB + 1) + kB];
    if (!(gt > 0)) return false;
    // as the filter decides it (IsolateFilter.cpp advanceGlide): a box narrower than 30 Hz - 15 kHz or the full stereo width
    const bool narrow = std::min(lowHz, highHz) > 30.0 || std::max(lowHz, highHz) < 15000.0 || panLo > -0.999 || panHi < 0.999;
    // round 11 iteration 2: a window reaching one border by the min / max of the stem's and the mix's positions (keptNLo /
    // keptNHi); a window inside the field by the stem's alone (an upper bound: the filter takes the smaller weight)
    const std::vector<double>* t = narrow ? &m.keptN : &m.keptW;
    if (narrow && panLo > -0.999 && panHi >= 0.999 && m.keptNLo.size() == n) t = &m.keptNLo;
    else if (narrow && panHi < 0.999 && panLo <= -0.999 && m.keptNHi.size() == n) t = &m.keptNHi;
    double c[kSpotQ + 1];
    BandColumn(*t, BandOf(lowHz, highHz), c);
    keptDb = 10.0 * std::log10(std::max(PanSum(c, PanOf(panLo, panHi)), 1e-30) / gt);
    return true;
}

bool EstimateRegionGainPlain(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double& gainDb, double* keepDb, double* mixDb)
{
    const size_t n = size_t(kSpotQ) * (kB + 1);
    if (m.plainG.size() != n || m.spotG.size() != n || m.spotR.size() != n) return false;
    double gt = 0, mt = 0;
    for (int q = 0; q < kSpotQ; ++q) {
        const size_t e = size_t(q) * (kB + 1) + kB;
        gt += m.plainG[e];
        mt += m.spotG[e] + m.spotR[e];
    }
    const double rt = mt - gt;
    if (!(gt > 0 && rt > 0)) return false;
    double cg[kSpotQ + 1], cs[kSpotQ + 1], cr[kSpotQ + 1];
    const BandBins b = BandOf(lowHz, highHz);
    BandColumn(m.plainG, b, cg);
    BandColumn(m.spotG, b, cs);
    BandColumn(m.spotR, b, cr);
    const PanSteps p = PanOf(panLo, panHi);
    const double sg = kRestPow * gt + PanSum(cg, p), sm = PanSum(cs, p) + PanSum(cr, p);
    const double sr = kRestPow * rt + std::max(0.0, sm - PanSum(cg, p));
    if (!(sr > 0)) return false;
    gainDb = 10.0 * std::log10(sg / sr) - 10.0 * std::log10(gt / rt);
    if (keepDb) *keepDb = 10.0 * std::log10(sg / gt);
    if (mixDb) *mixDb = 10.0 * std::log10(std::max(sm, 1e-30) / mt);
    return true;
}

// ---------------------------------------------------------------------------
// Round 12 ("iso-refine"): the no-stem readout's calibrated range (SoloMap.h GainGuess). The constants below are fitted by
// src/isolate/eval/range_study.py on the 29 dev windows only (25 s of the AlbumDB songs outside the eval excerpts, true stems
// through the app's own mask); the 13 eval excerpts are only the check. Iteration 2: two linear quantile regressions of the
// estimate's error on its own features give the low and the high end (lo = estimate + kGuessLo . (1, features), hi = estimate
// + kGuessHi . (1, features)), each widened by kGuessAdj, the conformal margin from leave-one-song-out residuals on the dev
// windows; box 1 (the vouched box, VouchedBox below: the best of many boxes) is widened by kGuessBox1Lo / kGuessBox1Hi more,
// fitted on the dev windows' own box 1.
// ---------------------------------------------------------------------------
namespace {
#include "isolate/GuessCoef.inc"

// One band's kept power per stereo step (BandColumn) for every estimate the range's features read.
struct GuessCols {
    double rg[kSpotQ + 1], rr[kSpotQ + 1], sg[kSpotQ + 1], sr[kSpotQ + 1], pg[kSpotQ + 1], ga[kSpotQ + 1], ra[kSpotQ + 1], cf[kSpotQ + 1];
};
// The band columns (kept per band when `keep`: VouchedBox reads thousands of boxes on a few thousand bands) and the loop's totals.
class GuessColumns {
public:
    GuessColumns(const SoloMap& m, bool keep) : m_(m), keep_(keep)
    {
        const size_t n = size_t(kSpotQ) * (kB + 1);
        ok = !m.stemView && m.spotG.size() == n && m.spotR.size() == n && m.readG.size() == n && m.readR.size() == n && m.plainG.size() == n;
        half = m.readGa.size() == n && m.readRa.size() == n;
        conf = m.confP.size() == n;
        if (!ok) return;
        for (int q = 0; q < kSpotQ; ++q) {   // summed in the order iteration 1's GainOn / SumsOn / EstimateRegionGainPlain did
            const size_t e = size_t(q) * (kB + 1) + kB;
            rgt += m.readG[e];
            rrt += m.readR[e];
            sgt += m.spotG[e];
            srt += m.spotR[e];
            pgt += m.plainG[e];
            mt += m.spotG[e] + m.spotR[e];
            if (half) {
                gat += m.readGa[e];
                rat += m.readRa[e];
            }
        }
    }
    const GuessCols& band(const BandBins& b)
    {
        if (!keep_) {
            next_ ^= 1;
            fill(b, scratch_[next_]);
            return scratch_[next_];
        }
        const uint64_t key = uint64_t(b.b0) | uint64_t(b.b1) << 16 | uint64_t(b.b2) << 32 | uint64_t(b.b3) << 48;
        auto it = cache_.find(key);
        if (it != cache_.end()) return *it->second;
        auto c = std::make_unique<GuessCols>();
        fill(b, *c);
        return *cache_.emplace(key, std::move(c)).first->second;
    }
    bool ok = false, half = false, conf = false;
    double rgt = 0, rrt = 0, sgt = 0, srt = 0, pgt = 0, mt = 0, gat = 0, rat = 0;

private:
    void fill(const BandBins& b, GuessCols& c) const
    {
        BandColumn(m_.readG, b, c.rg);
        BandColumn(m_.readR, b, c.rr);
        BandColumn(m_.spotG, b, c.sg);
        BandColumn(m_.spotR, b, c.sr);
        BandColumn(m_.plainG, b, c.pg);
        if (half) {
            BandColumn(m_.readGa, b, c.ga);
            BandColumn(m_.readRa, b, c.ra);
        }
        if (conf) BandColumn(m_.confP, b, c.cf);
    }
    const SoloMap& m_;
    bool keep_;
    std::unordered_map<uint64_t, std::unique_ptr<GuessCols>> cache_;
    GuessCols scratch_[2];
    int next_ = 0;
};

// a box's guitar / rest power inside it and over the loop on one estimate
struct BoxSums { double ig = 0, ir = 0, gt = 0, rt = 0; };
double GainOf(const BoxSums& s)
{
    const double sg = kRestPow * s.gt + s.ig, sr = kRestPow * s.rt + s.ir;
    return 10.0 * std::log10(std::max(sg, 1e-30) / std::max(sr, 1e-30)) - 10.0 * std::log10(std::max(s.gt, 1e-30) / std::max(s.rt, 1e-30));
}
// gain, keep, the loop's guitar-to-rest and the guitar's share inside the box on one estimate
double GainOn(const double* cg, const double* cr, double gt, double rt, const PanSteps& p, double& keepDb, double& g0Db, double& shareDb)
{
    const double ig = PanSum(cg, p), ir = PanSum(cr, p);
    const double sg = kRestPow * gt + ig, sr = kRestPow * rt + ir;
    keepDb = 10.0 * std::log10(std::max(sg, 1e-30) / std::max(gt, 1e-30));
    g0Db = 10.0 * std::log10(std::max(gt, 1e-30) / std::max(rt, 1e-30));
    shareDb = 10.0 * std::log10(std::max(ig, 1e-30) / std::max(ig + ir, 1e-30));
    return 10.0 * std::log10(std::max(sg, 1e-30) / std::max(sr, 1e-30)) - g0Db;
}

// BoxGuessFeatures on the band columns. box1Keeps: false at once when the box keeps less than a spot must (VouchedBox).
bool FeaturesOn(const SoloMap& m, GuessColumns& gc, double lowHz, double highHz, double panLo, double panHi, double* f, bool box1Keeps = false)
{
    if (!gc.ok) return false;
    const double lo = std::min(lowHz, highHz), hi = std::max(lowHz, highHz);
    const double pl = std::clamp(std::min(panLo, panHi), -1.0, 1.0), ph = std::clamp(std::max(panLo, panHi), -1.0, 1.0);
    const BandBins b = BandOf(lo, hi);
    const PanSteps p = PanOf(pl, ph);
    const GuessCols& c = gc.band(b);
    double k = 0, g0 = 0, sh = 0, sk = 0, sg0 = 0, ssh = 0;
    const double e = GainOn(c.rg, c.rr, gc.rgt, gc.rrt, p, k, g0, sh);
    if (box1Keeps && k < kSpotMinKeepDb) return false;
    // EstimateRegionGainPlain on the same columns
    double pg = 0, pk = 0, mx = 0;
    {
        const double gt = gc.pgt, rt = gc.mt - gc.pgt;
        if (!(gt > 0 && rt > 0)) return false;
        const double cgp = PanSum(c.pg, p);
        const double sg = kRestPow * gt + cgp, sm = PanSum(c.sg, p) + PanSum(c.sr, p);
        const double sr = kRestPow * rt + std::max(0.0, sm - cgp);
        if (!(sr > 0)) return false;
        pg = 10.0 * std::log10(sg / sr) - 10.0 * std::log10(gt / rt);
        pk = 10.0 * std::log10(sg / gt);
        mx = 10.0 * std::log10(std::max(sm, 1e-30) / gc.mt);
    }
    if (box1Keeps && pk < kSpotPlainKeepDb) return false;
    const double s = GainOn(c.sg, c.sr, gc.sgt, gc.srt, p, sk, sg0, ssh);
    f[0] = e;
    f[1] = k;
    f[2] = s;
    f[3] = sk;
    f[4] = pg;
    f[5] = pk;
    f[6] = mx;
    f[7] = std::log2(std::max(hi, lo * 1.0000001) / lo);
    f[8] = ph - pl;
    f[9] = g0;
    f[10] = 10.0 * std::log10(std::max(gc.pgt, 1e-30) / std::max(gc.mt - gc.pgt, 1e-30));
    f[11] = std::log2(lo / 200.0);
    f[12] = std::log2(hi / 2000.0);
    f[13] = sh;
    // the two halves of the loop: how much the estimate changes over time (first half against the second)
    f[14] = 0;
    if (gc.half) {
        const BoxSums a{PanSum(c.ga, p), PanSum(c.ra, p), gc.gat, gc.rat}, all{PanSum(c.rg, p), PanSum(c.rr, p), gc.rgt, gc.rrt};
        const BoxSums bb{all.ig - a.ig, all.ir - a.ir, all.gt - a.gt, all.rt - a.rt};
        f[14] = std::min(30.0, std::abs(GainOf(a) - GainOf(bb)));
    }
    // how sure the learned share is inside the box (0 = a coin flip everywhere, 1 = sure everywhere)
    f[15] = 0;
    if (gc.conf) f[15] = std::clamp(PanSum(c.cf, p) / std::max(PanSum(c.sg, p) + PanSum(c.sr, p), 1e-30), 0.0, 1.0);
    // how much the estimate moves when an edge moves a semitone or 0.08 of the stereo width (an unsteady estimate)
    {
        double worst = 0;
        const double st = std::exp2(1.0 / 12.0);
        const double boxes[8][4] = {{lo / st, hi, pl, ph}, {lo * st, hi, pl, ph}, {lo, hi / st, pl, ph}, {lo, hi * st, pl, ph},
                                    {lo, hi, pl - 0.08, ph}, {lo, hi, pl + 0.08, ph}, {lo, hi, pl, ph - 0.08}, {lo, hi, pl, ph + 0.08}};
        for (const auto& q : boxes) {
            if (q[1] <= q[0] * 1.001 || q[3] <= q[2] + 0.01) continue;
            const GuessCols& c2 = gc.band(BandOf(q[0], q[1]));
            const PanSteps p2 = PanOf(std::clamp(q[2], -1.0, 1.0), std::clamp(q[3], -1.0, 1.0));
            const BoxSums s2{PanSum(c2.rg, p2), PanSum(c2.rr, p2), gc.rgt, gc.rrt};
            worst = std::max(worst, std::abs(GainOf(s2) - e));
        }
        f[16] = std::min(worst, 30.0);
    }
    // the box is one of the map's numbered spots, with its estimate (the range does not read them: weight 0); the two
    // estimates' disagreement; the mix in the box (floored)
    bool isSpot = false;
    for (const MapSpot& sp : m.spots)
        if (std::abs(sp.lowHz - lo) < 0.01 * lo && std::abs(sp.highHz - hi) < 0.01 * hi && std::abs(sp.panLo - pl) < 0.005 && std::abs(sp.panHi - ph) < 0.005)
            isSpot = true;
    f[17] = isSpot ? 1.0 : 0.0;
    f[18] = isSpot ? e : 0.0;
    f[19] = e - pg;
    f[20] = std::max(mx, -60.0);
    for (int i = 0; i < kGuessFeatures; ++i)
        if (!std::isfinite(f[i])) return false;
    return true;
}

// The range from the features (box1: the vouched box 1, widened by its own dev margin). Iteration 3: a whole-register box
// (InWholeRegister, read from the box's own edges: features 11, 12 and 8) takes the class's own margins instead of kGuessAdj.
GainGuess GuessFrom(const double* f, bool box1)
{
    GainGuess g;
    double lo = kGuessLo[0], hi = kGuessHi[0];
    double x[kGuessFeatures];
    for (int i = 0; i < kGuessFeatures; ++i) {
        x[i] = std::clamp(f[i], kGuessFMin[i], kGuessFMax[i]);   // never past the dev windows' range
        lo += kGuessLo[i + 1] * x[i];
        hi += kGuessHi[i + 1] * x[i];
    }
    // three bends (range_study.py fit): how far the two estimates disagree either way, a positive estimate, a box with
    // almost none of the loop's sound in it
    const double bend[kGuessBends] = {std::abs(x[19]), std::max(x[0], 0.0), std::max(-x[20] - 30.0, 0.0)};
    for (int i = 0; i < kGuessBends; ++i) {
        lo += kGuessLo[kGuessFeatures + 1 + i] * bend[i];
        hi += kGuessHi[kGuessFeatures + 1 + i] * bend[i];
    }
    g.ok = true;
    g.box1 = box1;
    g.estDb = f[0];
    const bool whole = InWholeRegister(200.0 * std::exp2(f[11]), 2000.0 * std::exp2(f[12]), f[8]);
    g.loDb = f[0] + lo - (whole ? kGuessClassLo : kGuessAdj) - (box1 ? kGuessBox1Lo : 0.0);
    g.hiDb = f[0] + hi + (whole ? kGuessClassHi : kGuessAdj) + (box1 ? kGuessBox1Hi : 0.0);
    if (g.hiDb < g.loDb) g.loDb = g.hiDb = 0.5 * (g.loDb + g.hiDb);   // the two quantiles crossed: one value, widened by the rounding
    g.shownLo = int(std::floor(g.loDb));
    g.shownHi = int(std::ceil(g.hiDb));
    if (g.shownHi <= g.shownLo) g.shownHi = g.shownLo + 1;
    g.widthDb = g.shownHi - g.shownLo;
    g.useful = g.widthDb <= kGuessMaxWidthDb;
    return g;
}
bool IsBox1(const SoloMap& m, double lo, double hi, double pl, double ph)
{
    if (m.spots.empty() || !m.spots[0].vouched) return false;
    const MapSpot& s = m.spots[0];
    return std::abs(s.lowHz - lo) < 0.01 * lo && std::abs(s.highHz - hi) < 0.01 * hi && std::abs(s.panLo - pl) < 0.005 && std::abs(s.panHi - ph) < 0.005;
}

// Round 12 iteration 2: box 1 without the stems is the box the mix vouches for most: the one whose range's LOW end is
// highest (then the narrower range, then the higher estimate) of the boxes on a semitone x 0.16 grid that keep the tone as a
// spot must (kSpotMinKeepDb, kSpotPlainKeepDb), whose own features lie inside what the dev windows cover and whose range
// (with box 1's margin) is a useful guess. Iteration 1's box 1 was the box with the highest estimate; the best estimate of
// thousands reads high (on the dev windows it was off by -31 .. +4.5 dB) and no range could vouch for it. Iteration 3: only
// whole-register boxes (InWholeRegister: low edge 100 - 400 Hz, top 1.5 - 5.2 kHz), the kind of box players draw around the
// guitar: iteration 2's box 1 was often a narrow box in the bass register (58 - 220 Hz, 92 - 233 Hz) or a single third.
// Of those, a range at most kVouchPreferWidthDb (10 dB) wide first.
bool VouchedBox(const SoloMap& m, MapSpot& out)
{
    GuessColumns gc(m, true);
    if (!gc.ok) return false;
    const double hiMidi = 69.0 + 12.0 * std::log2(kSpotHiHz / 440.0);
    bool found = false;
    int bestLo = 0;
    double bestW = 0, bestE = 0;
    double f[kGuessFeatures];
    const double loA = std::ceil(69.0 + 12.0 * std::log2(kWholeLoMin / 440.0) - 1e-9), loB = 69.0 + 12.0 * std::log2(kWholeLoMax / 440.0);
    const double hiA = std::ceil(69.0 + 12.0 * std::log2(kWholeHiMin / 440.0) - 1e-9), hiB = std::min(hiMidi, 69.0 + 12.0 * std::log2(kWholeHiMax / 440.0));
    for (double a = loA; a <= loB + 1e-9; a += 1.0)
        for (double b = hiA; b <= hiB + 1e-9; b += 1.0) {
            const double lo = HzOfMidi(a), hi = HzOfMidi(b);
            for (int qa = 0; qa <= kSpotQ; qa += kVouchStepQ)
                for (int qc = qa + kSpotMinQ; qc <= kSpotQ; qc += kVouchStepQ) {
                    const double pl = qa * 2.0 / kSpotQ - 1.0, ph = qc * 2.0 / kSpotQ - 1.0;
                    if (!FeaturesOn(m, gc, lo, hi, pl, ph, f, true)) continue;
                    // never a box unlike every box the range was calibrated on (a feature of the box itself past the dev
                    // windows' range: the range would be extrapolated there)
                    bool inside = true;
                    for (int i : {0, 1, 2, 3, 4, 5, 7, 8, 11, 12, 13, 14, 15, 16, 19, 20})
                        if (f[i] < kGuessFMin[i] - 1e-6 || f[i] > kGuessFMax[i] + 1e-6) inside = false;
                    if (!inside) continue;
                    const GainGuess g = GuessFrom(f, true);
                    if (!g.useful) continue;
                    // iteration 3: a range at most kVouchPreferWidthDb wide first (a default that says something specific)
                    const bool narrow = g.widthDb <= kVouchPreferWidthDb + 1e-9, bestNarrow = found && bestW <= kVouchPreferWidthDb + 1e-9;
                    const bool better = !found || (narrow && !bestNarrow) ||
                                        (narrow == bestNarrow && (g.shownLo > bestLo ||
                                                                  (g.shownLo == bestLo && (g.widthDb < bestW || (g.widthDb == bestW && g.estDb > bestE)))));
                    if (!better) continue;
                    found = true;
                    bestLo = g.shownLo;
                    bestW = g.widthDb;
                    bestE = g.estDb;
                    out = MapSpot{};
                    out.lowHz = lo;
                    out.highHz = hi;
                    out.panLo = pl;
                    out.panHi = ph;
                    out.gainDb = g.estDb;
                    out.keepDb = f[1];
                    out.vouched = true;
                }
        }
    return found;
}
} // namespace

bool InWholeRegister(double lowHz, double highHz, double panW)
{
    return lowHz >= kWholeLoMin && lowHz <= kWholeLoMax && highHz >= kWholeHiMin && highHz <= kWholeHiMax && panW >= kWholePanW - 1e-9;
}

bool BoxGuessFeatures(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi, double* f)
{
    GuessColumns gc(m, false);
    return FeaturesOn(m, gc, lowHz, highHz, panLo, panHi, f);
}

GainGuess NoStemGainGuess(const SoloMap& m, double lowHz, double highHz, double panLo, double panHi)
{
    double f[kGuessFeatures];
    if (!BoxGuessFeatures(m, lowHz, highHz, panLo, panHi, f)) return {};
    const double lo = std::min(lowHz, highHz), hi = std::max(lowHz, highHz);
    const double pl = std::clamp(std::min(panLo, panHi), -1.0, 1.0), ph = std::clamp(std::max(panLo, panHi), -1.0, 1.0);
    return GuessFrom(f, IsBox1(m, lo, hi, pl, ph));
}

std::string FormatGainRange(int lo, int hi)
{
    auto one = [](int v) { return v == 0 ? std::string("0") : (v > 0 ? "+" : "-") + std::to_string(std::abs(v)); };
    return one(lo) + " to " + one(hi) + " dB";
}

void FindSpots(SoloMap& m)
{
    m.spots.clear();
    double gt, rt;
    if (!Totals(m, gt, rt)) return;
    const double grr0 = 10.0 * std::log10(gt / rt);
    // the grids: band edges on half semitones from E1 up to 11 kHz; stereo windows on the map's rows
    const double hiMidi = 69.0 + 12.0 * std::log2(kSpotHiHz / 440.0);
    const int nGrid = int(std::floor((hiMidi - kSpotLoMidi) * 2.0)) + 1;
    std::vector<PanSteps> pans;
    std::vector<std::pair<double, double>> panV;
    for (int a = 0; a <= kSpotQ; a += kSpotStepQ)
        for (int c = a + kSpotMinQ; c <= kSpotQ; c += kSpotStepQ) {
            const double pl = a * 2.0 / kSpotQ - 1.0, ph = c * 2.0 / kSpotQ - 1.0;
            pans.push_back(PanOf(pl, ph));
            panV.emplace_back(pl, ph);
        }
    // the bands' columns once (they do not change between the passes)
    struct Band { double lo, hi; };
    std::vector<Band> bands;
    for (int i = 0; i < nGrid; ++i)
        for (int w = kSpotMinHalf; w <= kSpotMaxHalf && i + w < nGrid; ++w)
            bands.push_back({HzOfMidi(kSpotLoMidi + 0.5 * i), HzOfMidi(kSpotLoMidi + 0.5 * (i + w))});
    const size_t W = kSpotQ + 1;
    std::vector<double> colG(bands.size() * W), colR(bands.size() * W);
    // iteration 7: the unsharpened share's guitar per band too (a spot's keep must hold by it as well, kSpotPlainKeepDb)
    const bool plain = m.plainG.size() == m.spotG.size();
    double pt = 0;
    if (plain)
        for (int q = 0; q < kSpotQ; ++q) pt += m.plainG[size_t(q) * (kB + 1) + kB];
    std::vector<double> colP(plain ? bands.size() * W : 0);
    for (size_t i = 0; i < bands.size(); ++i) {
        const BandBins b = BandOf(bands[i].lo, bands[i].hi);
        BandColumn(m.spotG, b, colG.data() + i * W);
        BandColumn(m.spotR, b, colR.data() + i * W);
        if (plain) BandColumn(m.plainG, b, colP.data() + i * W);
    }
    const double needP = pt * std::pow(10.0, kSpotPlainKeepDb / 10.0);
    // Iteration 6: the spots stand apart. Iteration 5's spots often touched (three boxes edge to edge in one row read as
    // one strip cut into three), and spots 2 and 3 fell back to any box when nothing else kept the tone (4 of 39 spots
    // isolated less than the plain mix, 3 kept less than -12 dB of the guitar). Now a later spot is at least
    // kSpotGapSemis away in frequency or kSpotGapPan in stereo position from every earlier one, keeps at least
    // kSpotMinKeepDb too (no fallback: fewer spots rather than a poor one) and is estimated to isolate at least
    // kSpotMinGainDb. On the 13 eval excerpts (spot_study.py, model of the mask): spots 2 and 3 +6.1 dB on average (was
    // +5.0), none below the plain mix (was 4), 2 under -12 dB kept (was 3); 24 spots in all (was 39).
    auto apart = [&](double lo, double hi, double pl, double ph) {
        const double g = std::exp2(kSpotGapSemis / 12.0);
        for (const MapSpot& o : m.spots) {
            const bool fsep = lo >= o.highHz * g * 0.9999 || hi * g <= o.lowHz * 1.0001;
            const bool psep = pl >= o.panHi + kSpotGapPan - 1e-9 || ph <= o.panLo - kSpotGapPan + 1e-9;
            if (!fsep && !psep) return false;
        }
        return true;
    };
    // Round 12 iteration 2: box 1 from the mix is the box whose calibrated range vouches for the most (VouchedBox); spots 2
    // and 3 as before, apart from it. Without such a box (no useful range anywhere) box 1 is the best estimate as before.
    if (!m.stemView) {
        MapSpot v;
        if (VouchedBox(m, v)) {
            v.selGainDb = v.gainDb;
            v.selKeepDb = v.keepDb;
            m.spots.push_back(v);
        }
    }
    for (int pass = int(m.spots.size()); pass < kMapSpots; ++pass) {
        // the guitar a box must keep (estimated); iteration 7: spots 2 and 3 more (kSpotMinKeep23Db)
        const double needG = gt * std::pow(10.0, (pass == 0 ? kSpotMinKeepDb : std::max(kSpotMinKeepDb, kSpotMinKeep23Db)) / 10.0);
        double best = pass == 0 ? 0.0 : (rt > 0 ? (gt / rt) * std::pow(10.0, kSpotMinGainDb / 10.0) : 0.0);
        bool found = false;
        MapSpot bs;
        for (size_t i = 0; i < bands.size(); ++i) {
            const double* cg = colG.data() + i * W;
            const double* cr = colR.data() + i * W;
            const double* cp = plain ? colP.data() + i * W : nullptr;
            if (kRestPow * gt + cg[kSpotQ] < needG) continue;   // even the whole width of this band keeps too little
            if (cp && kRestPow * pt + cp[kSpotQ] < needP) continue;
            for (size_t j = 0; j < pans.size(); ++j) {
                const double sg = kRestPow * gt + PanSum(cg, pans[j]);
                if (sg < needG) continue;
                if (cp && kRestPow * pt + PanSum(cp, pans[j]) < needP) continue;
                const double sr = kRestPow * rt + PanSum(cr, pans[j]);
                const double v = sg / sr;   // the ratio (no log in the inner loop)
                if (v <= best) continue;
                if (!m.spots.empty() && !apart(bands[i].lo, bands[i].hi, panV[j].first, panV[j].second)) continue;
                best = v;
                found = true;
                bs.lowHz = bands[i].lo;
                bs.highHz = bands[i].hi;
                bs.panLo = panV[j].first;
                bs.panHi = panV[j].second;
                bs.keepDb = 10.0 * std::log10(sg / gt);
            }
        }
        if (!found) break;   // nothing else keeps the tone and isolates: fewer spots
        bs.gainDb = 10.0 * std::log10(best) - grr0;
        bs.selGainDb = bs.gainDb;
        bs.selKeepDb = bs.keepDb;
        // iteration 7: what the map shows for a spot is what the readout would say for that box
        double g = 0, k = 0;
        if (EstimateRegionGain(m, bs.lowHz, bs.highHz, bs.panLo, bs.panHi, g, &k)) { bs.gainDb = g; bs.keepDb = k; }
        m.spots.push_back(bs);
    }
}

// The no-model highlight as displayed: the share through its own quantiles over the visible cells (see
// kStretchLoQ above). Strictly increasing in the share.
void StretchHighlight(const SoloMap& m, const std::vector<float>& share, std::vector<float>& out)
{
    const size_t n = share.size();
    out.assign(n, 0.f);
    std::vector<float> v;
    v.reserve(n);
    for (size_t i = 0; i < n && i < m.energy.size(); ++i)
        if (10.0 * std::log10(std::max(1e-30, double(m.energy[i]))) >= m.maxDb - kMapVisibleDb) v.push_back(share[i]);
    if (v.size() < 8) { out = share; return; }
    std::sort(v.begin(), v.end());
    auto q = [&](double p) { return double(v[std::min(v.size() - 1, size_t(p * double(v.size() - 1) + 0.5))]); };
    const double mid = std::clamp(q(0.5), kStretchMidMin, kStretchMidMax);
    const double lo = std::clamp(q(kStretchLoQ), 0.005, mid - 0.01);
    const double hi = std::clamp(q(kStretchHiQ), mid + 0.01, 0.995);
    const double xs[5] = {0.0, lo, mid, hi, 1.0}, ys[5] = {0.0, 0.15, 0.375, 0.6, 1.0};
    for (size_t i = 0; i < n; ++i) {
        const double x = std::clamp(double(share[i]), 0.0, 1.0);
        int k = 0;
        while (k < 3 && x > xs[k + 1]) ++k;
        out[i] = float(ys[k] + (ys[k + 1] - ys[k]) * (x - xs[k]) / (xs[k + 1] - xs[k]));
    }
}

bool BuildSoloMap(const MapRequest& r, SoloMap& m, const std::atomic<bool>* cancel, const std::function<void(const SoloMap&)>* stage)
{
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    m = {};
    if (!r.mix) return false;
    const AudioData& mix = *r.mix;
    const int64_t len = mix.frames();
    const int64_t a = std::clamp<int64_t>(r.a, 0, len), b = std::clamp<int64_t>(r.b, a, len);
    if (b - a < kN) return false;
    const int F = int((b - a - kN) / kH + 1);
    m.a = a;
    m.b = b;
    m.start = a;
    m.frames = F;
    m.hop = kH;
    m.window = kN;
    const int cells = m.rows * m.cols;
    const std::vector<int> col = ColumnOfBin(m);
    // round 10: the stem view reads the guitar stem itself (its power, its stereo position); the mix only for the rest
    const bool sv = r.stemView && r.guitar && r.guitar->frames() > 0;
    m.stemView = sv;
    const AudioData& src = sv ? *r.guitar : mix;
    const int64_t srcOff = sv ? r.guitarOffset : 0;

    // ---- stage 1: the mix's power per cell (frequency column x stereo position row)
    const Fft fft(kN);
    const std::vector<float> win = HannWin();
    std::vector<std::complex<float>> z(static_cast<size_t>(kN));
    std::vector<float> l2(size_t(F) * kB), r2(size_t(F) * kB);
    for (int f = 0; f < F; ++f) {
        if (cancel && *cancel) return false;
        FramePowers(src, a + int64_t(f) * kH, srcOff, fft, win, z, l2.data() + size_t(f) * kB, r2.data() + size_t(f) * kB);
    }
    m.cellOf.assign(size_t(F) * kB, kNone);
    m.power.assign(size_t(F) * kB, 0.f);
    m.energy.assign(size_t(cells), 0.f);
    std::vector<uint8_t> panQ(size_t(F) * kB, uint8_t(kSpotQ / 2));   // each bin-frame's stereo step (the spots)
    for (int f = 0; f < F; ++f)
        for (int k = 1; k < kB; ++k) {
            const size_t i = size_t(f) * kB + k;
            m.power[i] = l2[i] + r2[i];
            // stereo position from 3 frames x 3 bins of channel power (as the filter's stereo window)
            double sl = 0, sr = 0;
            for (int df = -1; df <= 1; ++df) {
                const int ff = std::clamp(f + df, 0, F - 1);
                for (int dk = -1; dk <= 1; ++dk) {
                    const int kk = std::clamp(k + dk, 1, kB - 1);
                    sl += l2[size_t(ff) * kB + kk];
                    sr += r2[size_t(ff) * kB + kk];
                }
            }
            const double al = std::sqrt(sl), ar = std::sqrt(sr);
            const double pan = al + ar > 1e-20 ? (ar - al) / (ar + al) : 0.0;
            panQ[i] = uint8_t(RowOfPan(pan, kSpotQ));
            if (col[size_t(k)] < 0) continue;
            const int c = m.cell(RowOfPan(pan, m.rows), col[size_t(k)]);
            m.cellOf[i] = uint16_t(c);
            m.energy[size_t(c)] += m.power[i];
        }
    for (float e : m.energy) m.maxDb = std::max(m.maxDb, 10.0 * std::log10(std::max(1e-30, double(e))));
    m.source = "energy";
    m.firstSeconds = std::chrono::duration<double>(Clock::now() - t0).count();
    if (stage && *stage) (*stage)(m);

    // ---- contrast against the rest of the song outside the loop (sampled frames, 1 frame x 3 bins pan)
    const int64_t outside = a + (len - b);
    if (r.contrast && outside >= 4 * kN) {
        const int64_t step = std::max<int64_t>(kH, outside / kOutsideFrames);
        std::vector<double> eo(size_t(cells), 0.0);
        int nOut = 0;
        std::vector<float> ol(static_cast<size_t>(kB)), orr(static_cast<size_t>(kB));
        auto take = [&](int64_t st) {
            FramePowers(src, st, srcOff, fft, win, z, ol.data(), orr.data());
            for (int k = 1; k < kB; ++k) {
                if (col[size_t(k)] < 0) continue;
                double sl = 0, sr = 0;
                for (int dk = -1; dk <= 1; ++dk) {
                    const int kk = std::clamp(k + dk, 1, kB - 1);
                    sl += ol[size_t(kk)];
                    sr += orr[size_t(kk)];
                }
                const double al = std::sqrt(sl), ar = std::sqrt(sr);
                const double pan = al + ar > 1e-20 ? (ar - al) / (ar + al) : 0.0;
                eo[size_t(m.cell(RowOfPan(pan, m.rows), col[size_t(k)]))] += ol[size_t(k)] + orr[size_t(k)];
            }
            ++nOut;
        };
        for (int64_t st = 0; st + kN <= a; st += step) { if (cancel && *cancel) return false; take(st); }
        for (int64_t st = b; st + kN <= len; st += step) { if (cancel && *cancel) return false; take(st); }
        if (nOut > 0) {
            double mx = 0;
            for (int c = 0; c < cells; ++c) mx = std::max(mx, double(m.energy[size_t(c)]) / F);
            const double eps = std::max(1e-30, mx * 1e-6);
            m.contrast.assign(size_t(cells), 0.f);
            for (int c = 0; c < cells; ++c) {
                const double inD = double(m.energy[size_t(c)]) / F, outD = eo[size_t(c)] / nOut;
                const double cdb = 10.0 * std::log10((inD + eps) / (outD + eps));
                m.contrast[size_t(c)] = float(cdb);
            }
        }
    }
    // The spot estimate: per stereo step and bin, the guitar / rest power (each bin-frame of the map's analysis
    // split by its cell's guitar share), cumulative over bins; then the spot search. The cell's share (its
    // frames' shares pooled over the loop), not each frame's own: on the eval excerpts the pooled share picks
    // better spots (the per-frame shares are noisy where the trees are unsure: spot 1 +12.5 dB mean, 11 of 13
    // above +5 dB, against the pooled share's numbers in results/fit_eval.md). Measured too and not kept: the
    // stereo position from the filter's own analysis (hop 512) instead of the map's: no better (+12.6 dB mean),
    // and 0.1-0.3 s more before the first highlight.
    // `frameShare` (frames x kB): each bin-frame's guitar share (the learned share's own, sharpened, or the stem's).
    // Iteration 6: the quick pass fills the estimate (the live readout works at once) but numbers no spots: the spots
    // come with the finished map (about 1 s for a 25 s loop), so the lit boxes never move once shown.
    auto spotsFrom = [&](const std::vector<float>& frameShare, bool sharpen, bool numbered = true) {
        const auto ts = Clock::now();
        std::vector<double> g(size_t(kSpotQ) * kB, 0.0), rr(size_t(kSpotQ) * kB, 0.0);
        // iteration 7: the unsharpened guitar (the spots' second keep check) and the readout's estimate (log-odds lifted)
        std::vector<double> gp(sharpen ? size_t(kSpotQ) * kB : 0, 0.0), g2(gp.size(), 0.0), r2(gp.size(), 0.0);
        // round 12: the readout's estimate over the loop's first half alone, and how sure the share is (power x |2 share - 1|):
        // features of the no-stem range (BoxGuessFeatures)
        std::vector<double> g2a(gp.size(), 0.0), r2a(gp.size(), 0.0), conf(gp.size(), 0.0);
        const double a = kSpotSharpen;
        float lut[1025], lut2[1025];   // the sharpened share on a 1/1024 grid (the logistic is smooth; the error is < 0.002)
        for (int t = 0; t <= 1024; ++t) {
            const double x = std::clamp(t / 1024.0, 1e-4, 1.0 - 1e-4);
            lut[t] = sharpen ? float(1.0 / (1.0 + std::pow((1.0 - x) / x, a))) : float(t / 1024.0);
            lut2[t] = float(1.0 / (1.0 + std::pow((1.0 - x) / x, a) * std::exp(-a * kReadoutLift)));
        }
        const bool have = frameShare.size() == size_t(F) * kB;
        for (int f = 0; f < F; ++f)
            for (int k = 1; k < kB; ++k) {
                const size_t i = size_t(f) * kB + k;
                const double p = m.power[i];
                const double raw = have ? std::clamp(double(frameShare[i]), 0.0, 1.0) : 0.0;
                const double sh = lut[int(raw * 1024.0 + 0.5)];
                const size_t j = size_t(panQ[i]) * kB + k;
                g[j] += sh * p;
                rr[j] += (1.0 - sh) * p;
                if (sharpen) {
                    const double s2 = lut2[int(raw * 1024.0 + 0.5)];
                    gp[j] += raw * p;
                    g2[j] += s2 * p;
                    r2[j] += (1.0 - s2) * p;
                    conf[j] += std::abs(2.0 * raw - 1.0) * p;
                    if (2 * f < F) {
                        g2a[j] += s2 * p;
                        r2a[j] += (1.0 - s2) * p;
                    }
                }
            }
        auto cumulate = [&](const std::vector<double>& src, std::vector<double>& dst) {
            if (src.empty()) { dst.clear(); return; }
            dst.assign(size_t(kSpotQ) * (kB + 1), 0.0);
            for (int q = 0; q < kSpotQ; ++q)
                for (int k = 0; k < kB; ++k) dst[size_t(q) * (kB + 1) + k + 1] = dst[size_t(q) * (kB + 1) + k] + src[size_t(q) * kB + k];
        };
        cumulate(g, m.spotG);
        cumulate(rr, m.spotR);
        cumulate(gp, m.plainG);
        cumulate(g2, m.readG);
        cumulate(r2, m.readR);
        cumulate(g2a, m.readGa);
        cumulate(r2a, m.readRa);
        cumulate(conf, m.confP);
        if (numbered) FindSpots(m);
        else m.spots.clear();
        m.spotSeconds = std::chrono::duration<double>(Clock::now() - ts).count();
    };
    // ---- stage 2: the guitar's share of each cell
    auto finish = [&](const std::vector<double>& gsum) {
        m.guitarFrac.assign(size_t(cells), 0.f);
        for (int c = 0; c < cells; ++c) {
            const double e = m.energy[size_t(c)];
            m.guitarFrac[size_t(c)] = e > 0 ? float(std::clamp(gsum[size_t(c)] / e, 0.0, 1.0)) : 0.f;
        }
        if (r.guitar && r.guitar->frames() > 0) m.highlight = m.guitarFrac;
        else StretchHighlight(m, m.guitarFrac, m.highlight);
    };
    std::vector<double> gsum(size_t(cells), 0.0);
    std::vector<float> frameShare;   // each bin-frame's guitar share, for the spots
    bool sharpen = false;
    if (sv) {
        // round 10, the stem view: every cell is guitar; the estimate is the stem's power and the mix's less it, per the
        // stem's position step and bin (the readout's share of the separated guitar a box holds). Round 11 ("iso-trim"): no
        // numbered spots here (the whole guitar plays; round 10's parts and its two-guitar guess are gone)
        std::vector<float> ml(static_cast<size_t>(kB)), mr(static_cast<size_t>(kB));
        std::vector<double> g(size_t(kSpotQ) * kB, 0.0), rr(size_t(kSpotQ) * kB, 0.0);
        // round 11: what the filter's stem mask keeps of the stem (IsolateFilter.cpp): each bin's gain is the stem's share S
        // of it (the whole guitar) or S ^ kStemNarrowPow (a box that narrows it), so the stem's power kept is x S^2 / x S^4
        std::vector<double> kw(size_t(kSpotQ) * kB, 0.0), kn(size_t(kSpotQ) * kB, 0.0);
        // round 11 iteration 2: a narrowing box weights a bin by the smaller of its stereo weights by the stem's and the mix's
        // position (IsolateFilter.h); for a window that reaches one border that is the weight at the min (window up to +1) or
        // the max (from -1) of the two positions, so the narrowed share is also binned by those
        std::vector<double> knLo(size_t(kSpotQ) * kB, 0.0), knHi(size_t(kSpotQ) * kB, 0.0);
        std::vector<float> mL(size_t(F) * kB, 0.f), mR(size_t(F) * kB, 0.f);
        for (int f = 0; f < F; ++f) {
            if (cancel && *cancel) return false;
            FramePowers(mix, a + int64_t(f) * kH, 0, fft, win, z, ml.data(), mr.data());
            std::copy(ml.begin(), ml.end(), mL.begin() + ptrdiff_t(size_t(f) * kB));
            std::copy(mr.begin(), mr.end(), mR.begin() + ptrdiff_t(size_t(f) * kB));
        }
        for (int f = 0; f < F; ++f) {
            if (cancel && *cancel) return false;
            for (int k = 1; k < kB; ++k) {
                const size_t i = size_t(f) * kB + k;
                const double sp = m.power[i], mp = double(mL[i]) + double(mR[i]);
                const size_t j = size_t(panQ[i]) * kB + k;
                g[j] += sp;
                rr[j] += std::max(0.0, mp - sp);
                const double sh = mp > 1e-24 ? std::min(1.0, sp / mp) : 0.0;
                kw[j] += sp * sh * sh;
                const double vn = sp * std::pow(sh, 2.0 * kStemNarrowPow);
                kn[j] += vn;
                double sl = 0, sr = 0;   // the mix's position from 3 frames x 3 bins (as the filter's stereo window)
                for (int df = -1; df <= 1; ++df) {
                    const int ff = std::clamp(f + df, 0, F - 1);
                    for (int dk = -1; dk <= 1; ++dk) {
                        const int kk = std::clamp(k + dk, 1, kB - 1);
                        sl += mL[size_t(ff) * kB + kk];
                        sr += mR[size_t(ff) * kB + kk];
                    }
                }
                const double al = std::sqrt(sl), ar = std::sqrt(sr);
                const int qm = RowOfPan(al + ar > 1e-20 ? (ar - al) / (ar + al) : 0.0, kSpotQ), qs = int(panQ[i]);
                knLo[size_t(std::min(qm, qs)) * kB + k] += vn;
                knHi[size_t(std::max(qm, qs)) * kB + k] += vn;
            }
        }
        auto cumulate = [&](const std::vector<double>& from, std::vector<double>& dst) {
            dst.assign(size_t(kSpotQ) * (kB + 1), 0.0);
            for (int q = 0; q < kSpotQ; ++q)
                for (int k = 0; k < kB; ++k) dst[size_t(q) * (kB + 1) + k + 1] = dst[size_t(q) * (kB + 1) + k] + from[size_t(q) * kB + k];
        };
        const auto ts = Clock::now();
        cumulate(g, m.spotG);
        cumulate(rr, m.spotR);
        cumulate(kw, m.keptW);
        cumulate(kn, m.keptN);
        cumulate(knLo, m.keptNLo);
        cumulate(knHi, m.keptNHi);
        m.guitarFrac.assign(size_t(cells), 0.f);
        for (int c = 0; c < cells; ++c) m.guitarFrac[size_t(c)] = m.energy[size_t(c)] > 0 ? 1.f : 0.f;
        m.highlight = m.guitarFrac;
        m.readyHighlight = m.highlight;
        m.source = "guitar stem view";
        m.spots.clear();
        m.spotSeconds = std::chrono::duration<double>(Clock::now() - ts).count();
        m.readySeconds = std::chrono::duration<double>(Clock::now() - t0).count();
        m.done = true;
        m.seconds = m.readySeconds;
        return !(cancel && *cancel);
    }
    if (r.guitar && r.guitar->frames() > 0) {
        std::vector<float> gl(static_cast<size_t>(kB)), gr(static_cast<size_t>(kB));
        frameShare.assign(size_t(F) * kB, 0.f);
        for (int f = 0; f < F; ++f) {
            if (cancel && *cancel) return false;
            FramePowers(*r.guitar, a + int64_t(f) * kH, r.guitarOffset, fft, win, z, gl.data(), gr.data());
            for (int k = 1; k < kB; ++k) {
                const size_t i = size_t(f) * kB + k;
                const double gp = std::min(double(gl[size_t(k)] + gr[size_t(k)]), double(m.power[i]));
                frameShare[i] = m.power[i] > 0 ? float(gp / m.power[i]) : 0.f;
                if (m.cellOf[i] == kNone) continue;
                gsum[m.cellOf[i]] += gp;
            }
        }
        m.source = "guitar stem";
    } else {
        auto accumulate = [&](const ShareMap& sm) {
            std::fill(gsum.begin(), gsum.end(), 0.0);
            for (int f = 0; f < F; ++f)
                for (int k = 1; k < kB; ++k) {
                    const size_t i = size_t(f) * kB + k;
                    if (m.cellOf[i] == kNone) continue;
                    gsum[m.cellOf[i]] += double(sm.share[i]) * m.power[i];
                }
        };
        ShareMap sm;
        ShareOptions opt;
        opt.maxTreeFrames = kMapTreeFrames;
        opt.interpolate = true;
        // progressive: the quick pass (every 3rd analyzed frame) is the map's first highlight
        opt.onFirst = [&](const ShareMap& first) {
            if (first.frames != F) return;
            accumulate(first);
            m.source = "learned share";
            finish(gsum);
            spotsFrom(first.share, true, false);
            m.readySeconds = std::chrono::duration<double>(Clock::now() - t0).count();
            m.readyHighlight = m.highlight;
            if (stage && *stage) (*stage)(m);
        };
        // iteration 5: then the trees on every frame (the spots need each frame's own share: with the frames between
        // the trees' interpolated, spot 1 kept its tone but isolated 1.9 dB less on the eval excerpts)
        opt.finalStride = 1;
        opt.finalMinDb = kMapFinalDb;   // iteration 6: the trees only where the loop is loud enough to matter
        opt.onSecond = [&](const ShareMap& second) {
            if (second.frames != F) return;
            accumulate(second);
            finish(gsum);
            spotsFrom(second.share, true, false);
            if (stage && *stage) (*stage)(m);
        };
        if (!EstimateGuitarShare(mix, a, b, sm, opt, cancel)) return false;
        if (sm.frames != F) return false;
        accumulate(sm);
        m.source = "learned share";
        frameShare = std::move(sm.share);
        sharpen = true;
    }
    finish(gsum);
    spotsFrom(frameShare, sharpen);
    if (m.readySeconds <= 0) { m.readySeconds = std::chrono::duration<double>(Clock::now() - t0).count(); m.readyHighlight = m.highlight; }
    m.done = true;
    m.seconds = std::chrono::duration<double>(Clock::now() - t0).count();
    return !(cancel && *cancel);
}

// ---------------------------------------------------------------------------
MapBuilder::~MapBuilder()
{
    cancel();
    reap(true);
}

void MapBuilder::reap(bool all)
{
    for (auto it = m_threads.begin(); it != m_threads.end();) {
        if (all || it->second->done) {
            if (it->first.joinable()) it->first.join();
            it = m_threads.erase(it);
        } else {
            ++it;
        }
    }
}

void MapBuilder::cancel()
{
    if (m_run) m_run->cancel = true;
    m_run = nullptr;
}

bool MapBuilder::running() const { return m_run && !m_run->done; }

bool MapBuilder::sameRequest(const MapRequest& r) const
{
    return r.mix.get() == m_mix && r.guitar.get() == m_stem && r.a == m_a && r.b == m_b && r.stemView == m_stemView;
}

std::shared_ptr<const SoloMap> MapBuilder::latest() const
{
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_latest;
}

void MapBuilder::publish(std::shared_ptr<const SoloMap> m)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_latest = std::move(m);
    }
    ++m_serial;
}

void MapBuilder::start(const MapRequest& r)
{
    cancel();
    reap(false);
    m_mix = r.mix.get();
    m_stem = r.guitar.get();
    m_stemView = r.stemView;
    m_a = r.a;
    m_b = r.b;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_latest = nullptr;
    }
    ++m_serial;
    auto run = std::make_shared<Run>();
    m_run = run;
    const MapRequest req = r;
    std::thread t([this, run, req] {
        SoloMap m;
        const std::function<void(const SoloMap&)> stage = [&](const SoloMap& s) {
            if (!run->cancel) publish(std::make_shared<SoloMap>(s));
        };
        const bool ok = BuildSoloMap(req, m, &run->cancel, &stage);
        if (ok && !run->cancel) publish(std::make_shared<SoloMap>(std::move(m)));
        run->done = true;
    });
    m_threads.emplace_back(std::move(t), run);
}

SoloMap MapBuilder::waitBlocking(const MapRequest& r)
{
    // the same range already finished or under way: wait for that one instead of starting over
    const auto have = latest();
    const bool same = sameRequest(r) && m_run;
    if (!(same && (running() || (have && have->done)))) start(r);
    for (;;) {
        if (m_run && m_run->done) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    reap(false);
    auto m = latest();
    return m ? *m : SoloMap{};
}

} // namespace rm::isolate
