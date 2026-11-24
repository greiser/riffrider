#include "isolate/SoloMap.h"

#include "isolate/GuitarShare.h"
#include "isolate/IsolateFilter.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <numeric>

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

// Round 10 iteration 3: the same window's channel spectra (bins 0..kB-1), for the lead rule's null (FindLeadNull).
void FrameSpectra(const AudioData& x, int64_t st, int64_t offset, const Fft& fft, const std::vector<float>& win,
                  std::vector<std::complex<float>>& z, std::complex<float>* l, std::complex<float>* r)
{
    const int64_t len = x.frames();
    for (int j = 0; j < kN; ++j) {
        const int64_t p = st + j - offset;
        float a = 0.f, b = 0.f;
        if (p >= 0 && p < len) { a = x.samples[size_t(2 * p)]; b = x.samples[size_t(2 * p + 1)]; }
        z[size_t(j)] = {win[size_t(j)] * a, win[size_t(j)] * b};
    }
    fft.forward(z.data());
    for (int k = 0; k < kB; ++k) {
        const std::complex<float> zb = z[size_t(k)], zm = std::conj(z[size_t((kN - k) % kN)]);
        l[k] = 0.5f * (zb + zm);
        r[k] = std::complex<float>(0.f, -0.5f) * (zb - zm);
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
    for (int pass = 0; pass < kMapSpots; ++pass) {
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

// Round 10: the stem view's spots, the guitar's parts (SoloMap.h). The stem's power over frequency x stereo position is
// smoothed (a Gaussian of kPartSmoothSemis across, 1/4 1/2 1/4 down), every visible cell climbs to its peak, and two
// neighboring basins stay two parts only when the valley between them falls below kPartSaddle of the lower peak (a merge
// tree, highest saddles first). Each part's box holds the middle kPartCoverQ of the part's power along frequency and
// along stereo position.
bool FindLeadSplit(const SoloMap& m, const std::vector<double>& E, MapSpot& lead, MapSpot& other, std::string& why);

void FindPartSpots(SoloMap& m)
{
    m.spots.clear();
    const int R = m.rows, C = m.cols, N = R * C;
    m.partOf.assign(size_t(N), -1);
    if (m.energy.size() != size_t(N)) return;
    std::vector<double> E(size_t(N), 0.0);
    for (int i = 0; i < N; ++i) {
        const double e = m.energy[size_t(i)];
        if (e > 0 && 10.0 * std::log10(e) >= m.maxDb - kMapVisibleDb) E[size_t(i)] = e;
    }
    const double total = std::accumulate(E.begin(), E.end(), 0.0);
    if (!(total > 0)) return;
    // smoothing: across (frequency) a Gaussian, down (stereo position) 1/4 1/2 1/4
    const int reach = int(std::ceil(3.0 * kPartSmoothSemis));
    std::vector<double> w(size_t(2 * reach + 1));
    for (int d = -reach; d <= reach; ++d) w[size_t(d + reach)] = std::exp(-0.5 * (d / kPartSmoothSemis) * (d / kPartSmoothSemis));
    std::vector<double> T(size_t(N), 0.0), S(size_t(N), 0.0);
    for (int r = 0; r < R; ++r)
        for (int c = 0; c < C; ++c) {
            double a = 0, ws = 0;
            for (int d = -reach; d <= reach; ++d) {
                const int cc = c + d;
                if (cc < 0 || cc >= C) continue;
                a += w[size_t(d + reach)] * E[size_t(r * C + cc)];
                ws += w[size_t(d + reach)];
            }
            T[size_t(r * C + c)] = a / ws;
        }
    for (int r = 0; r < R; ++r)
        for (int c = 0; c < C; ++c) {
            double a = 0.5 * T[size_t(r * C + c)], ws = 0.5;
            if (r > 0) { a += 0.25 * T[size_t((r - 1) * C + c)]; ws += 0.25; }
            if (r + 1 < R) { a += 0.25 * T[size_t((r + 1) * C + c)]; ws += 0.25; }
            S[size_t(r * C + c)] = a / ws;
        }
    // every cell climbs to its peak (the steepest neighbor; ties go to the lower index, so the climb always ends)
    auto up = [&](int i) {
        const int r = i / C, c = i % C;
        int best = i;
        for (int dr = -1; dr <= 1; ++dr)
            for (int dc = -1; dc <= 1; ++dc) {
                const int rr = r + dr, cc = c + dc;
                if ((dr == 0 && dc == 0) || rr < 0 || rr >= R || cc < 0 || cc >= C) continue;
                const int j = rr * C + cc;
                if (S[size_t(j)] > S[size_t(best)] || (S[size_t(j)] == S[size_t(best)] && j < best)) best = j;
            }
        return best;
    };
    std::vector<int> peak(size_t(N), -1);
    for (int i = 0; i < N; ++i) {
        if (!(S[size_t(i)] > 0)) continue;
        int j = i;
        for (int guard = 0; guard < N; ++guard) {
            const int k = up(j);
            if (k == j) break;
            j = k;
        }
        peak[size_t(i)] = j;
    }
    // the merge tree: neighboring basins joined, highest saddles first, while the valley between them is shallow
    std::vector<int> parent(static_cast<size_t>(N));
    std::iota(parent.begin(), parent.end(), 0);
    auto find = [&](int x) {
        while (parent[size_t(x)] != x) x = parent[size_t(x)] = parent[size_t(parent[size_t(x)])];
        return x;
    };
    struct Edge { double saddle; int a, b; };
    std::vector<Edge> edges;
    for (int i = 0; i < N; ++i) {
        if (peak[size_t(i)] < 0) continue;
        const int r = i / C, c = i % C;
        static const int nb[4][2] = {{0, 1}, {1, 0}, {1, 1}, {1, -1}};
        for (const auto& d : nb) {
            const int rr = r + d[0], cc = c + d[1];
            if (rr >= R || cc < 0 || cc >= C) continue;
            const int j = rr * C + cc;
            if (peak[size_t(j)] < 0 || peak[size_t(j)] == peak[size_t(i)]) continue;
            edges.push_back({std::min(S[size_t(i)], S[size_t(j)]), peak[size_t(i)], peak[size_t(j)]});
        }
    }
    std::sort(edges.begin(), edges.end(), [](const Edge& x, const Edge& y) { return x.saddle > y.saddle; });
    std::vector<double> top(size_t(N), 0.0);   // a basin's highest point
    for (int i = 0; i < N; ++i) if (peak[size_t(i)] == i) top[size_t(i)] = S[size_t(i)];
    for (const Edge& e : edges) {
        const int a = find(e.a), b = find(e.b);
        if (a == b) continue;
        if (e.saddle >= kPartSaddle * std::min(top[size_t(a)], top[size_t(b)])) {
            parent[size_t(b)] = a;
            top[size_t(a)] = std::max(top[size_t(a)], top[size_t(b)]);
        }
    }
    // the parts by power
    std::vector<double> mass(size_t(N), 0.0);
    for (int i = 0; i < N; ++i)
        if (peak[size_t(i)] >= 0) mass[size_t(find(peak[size_t(i)]))] += E[size_t(i)];
    std::vector<int> roots;
    for (int i = 0; i < N; ++i) if (mass[size_t(i)] > 0) roots.push_back(i);
    std::sort(roots.begin(), roots.end(), [&](int x, int y) { return mass[size_t(x)] > mass[size_t(y)]; });
    std::vector<int> rank(size_t(N), -1);
    for (size_t k = 0; k < roots.size(); ++k) rank[size_t(roots[k])] = int(k);
    for (int i = 0; i < N; ++i)
        if (peak[size_t(i)] >= 0) m.partOf[size_t(i)] = rank[size_t(find(peak[size_t(i)]))];
    const double tail = 0.5 * (1.0 - kPartCoverQ);
    for (size_t k = 0; k < roots.size() && m.spots.size() < size_t(kMapSpots); ++k) {
        if (k > 0 && mass[size_t(roots[k])] < kPartMinShare * total) break;
        std::vector<double> byC(size_t(C), 0.0), byR(size_t(R), 0.0);
        double pm = 0;
        for (int i = 0; i < N; ++i)
            if (m.partOf[size_t(i)] == int(k)) { byC[size_t(i % C)] += E[size_t(i)]; byR[size_t(i / C)] += E[size_t(i)]; pm += E[size_t(i)]; }
        auto span = [&](const std::vector<double>& v, int& lo, int& hi) {
            double acc = 0;
            lo = 0;
            while (lo + 1 < int(v.size()) && acc + v[size_t(lo)] <= tail * pm) acc += v[size_t(lo++)];
            acc = 0;
            hi = int(v.size()) - 1;
            while (hi > lo && acc + v[size_t(hi)] <= tail * pm) acc += v[size_t(hi--)];
        };
        int c0, c1, r0, r1;
        span(byC, c0, c1);
        span(byR, r0, r1);
        if (c1 - c0 < 2) { c0 = std::max(0, c0 - 1); c1 = std::min(C - 1, c1 + 1); }   // at least 3 semitones
        MapSpot sp;
        sp.lowHz = m.colHz(c0);
        sp.highHz = m.colHz(c1 + 1);
        sp.panLo = r0 <= 0 ? -1.0 : SoloMap::rowPan(r0, R);
        sp.panHi = r1 >= R - 1 ? 1.0 : SoloMap::rowPan(r1 + 1, R);
        bool clash = false;   // the parts stand apart like the map's other spots (kSpotGapSemis / kSpotGapPan), else no spot
        for (const MapSpot& o : m.spots) {
            const double gs = std::exp2(kSpotGapSemis / 12.0);
            const bool fsep = sp.lowHz >= o.highHz * gs * 0.9999 || sp.highHz * gs <= o.lowHz * 1.0001;
            const bool psep = sp.panLo >= o.panHi + kSpotGapPan - 1e-9 || sp.panHi <= o.panLo - kSpotGapPan + 1e-9;
            if (!fsep && !psep) clash = true;
        }
        if (clash) continue;
        double g = 0, kk = 0;
        if (EstimateRegionGain(m, sp.lowHz, sp.highHz, sp.panLo, sp.panHi, g, &kk)) { sp.gainDb = g; sp.keepDb = kk; }
        sp.selGainDb = sp.gainDb;
        sp.selKeepDb = sp.keepDb;
        m.spots.push_back(sp);
    }
    // Iteration 2: two guitars apart (a hard-panned one, or two registers): spot 1 the likely lead, spot 2 the other
    MapSpot lead, other;
    m.leadWhy.clear();
    if (FindLeadSplit(m, E, lead, other, m.leadWhy)) {
        for (MapSpot* sp : {&lead, &other}) {
            double g = 0, kk = 0;
            if (EstimateRegionGain(m, sp->lowHz, sp->highHz, sp->panLo, sp->panHi, g, &kk)) { sp->gainDb = g; sp->keepDb = kk; }
            sp->selGainDb = sp->gainDb;
            sp->selKeepDb = sp->keepDb;
        }
        m.spots = {lead, other};
    }
}

// Round 10 iteration 2: the likely LEAD of two guitars in the stem (SoloMap.h, "the lead rule"). The i1 verifier found spot 1
// (the part with the most power) taking in both guitars of a two-guitar mix (+2.7, +0.3, +1.3 dB of lead over the rest;
// the bar is +6). Tuned on the three "apart" two-guitar mixes with the true parts through a static model of the filter
// (src/isolate/eval/stem_lead_study.py); nothing in it reads a true part.
bool FindLeadSplit(const SoloMap& m, const std::vector<double>& E, MapSpot& lead, MapSpot& other, std::string& why)
{
    const int R = m.rows, C = m.cols;
    if (R < 8 || C < 30 || E.size() != size_t(R) * C) return false;
    const double total = std::accumulate(E.begin(), E.end(), 0.0);
    if (!(total > 0)) return false;
    std::vector<double> byCol(size_t(C), 0.0);
    for (int r = 0; r < R; ++r)
        for (int c = 0; c < C; ++c) byCol[size_t(c)] += E[size_t(r * C + c)];
    // (iteration 3: a guitar panned to one position is FindLeadNull's, which comes first; here only two registers)
    // two registers: the stem's power over frequency (a Gaussian of kLeadSmoothCols across, the ends mirrored) has two
    //    peaks within kLeadPeakDb of the loudest, kLeadGapCols or more apart, with a valley at least kLeadValleyDb deep
    //    between them (the deepest such pair): the lead is the upper register, from the valley up
    const int reach = int(std::ceil(4.0 * kLeadSmoothCols));
    std::vector<double> w(size_t(2 * reach + 1));
    double ws = 0;
    for (int d = -reach; d <= reach; ++d) ws += w[size_t(d + reach)] = std::exp(-0.5 * (d / kLeadSmoothCols) * (d / kLeadSmoothCols));
    std::vector<double> fd(static_cast<size_t>(C));
    for (int c = 0; c < C; ++c) {
        double a = 0;
        for (int d = -reach; d <= reach; ++d) {
            int i = c + d;
            while (i < 0 || i >= C) i = i < 0 ? -i - 1 : 2 * C - i - 1;
            a += w[size_t(d + reach)] * byCol[size_t(i)];
        }
        fd[size_t(c)] = 10.0 * std::log10(std::max(a / ws, 1e-30));
    }
    const double top = *std::max_element(fd.begin(), fd.end());
    std::vector<int> pk;
    for (int c = 1; c + 1 < C; ++c)
        if (fd[size_t(c)] >= fd[size_t(c - 1)] && fd[size_t(c)] >= fd[size_t(c + 1)] && fd[size_t(c)] > top - kLeadPeakDb) pk.push_back(c);
    double bestDepth = -1;
    int valley = -1;
    for (size_t i = 0; i < pk.size(); ++i)
        for (size_t j = i + 1; j < pk.size(); ++j) {
            const int a = pk[i], b = pk[j];
            if (b - a < kLeadGapCols) continue;
            int v = a;
            for (int c = a; c <= b; ++c) if (fd[size_t(c)] < fd[size_t(v)]) v = c;
            const double depth = std::min(fd[size_t(a)], fd[size_t(b)]) - fd[size_t(v)];
            if (depth >= kLeadValleyDb && depth > bestDepth) { bestDepth = depth; valley = v; }
        }
    if (valley < 0) return false;
    lead.lowHz = std::clamp(m.colHz(valley), kMinHz, kMaxHz);
    lead.highHz = kMaxHz;
    lead.panLo = -1.0;
    lead.panHi = 1.0;
    other.lowHz = kMinHz;
    other.highHz = std::clamp(m.colHz(valley), kMinHz, kMaxHz);
    other.panLo = -1.0;
    other.panHi = 1.0;
    why = "two registers: 1 is the upper one (the likely lead)";
    return true;
}

namespace {
// Iteration 3: where a mono-panned guitar sits in the stem (SoloMap.h, kLeadRidge*), from m.panPlain / m.panInPhase. Returns
// its stereo position, or a value > 1 for none.
double FindPannedGuitar(const SoloMap& m, std::string& why)
{
    const int Q = kSpotQ;
    const std::vector<double>& hp = m.panPlain;
    const std::vector<double>& hc = m.panInPhase;
    if (hp.size() != size_t(Q) || hc.size() != size_t(Q)) return 9.0;
    auto sum = [](const std::vector<double>& v, int a, int b) {   // steps [a, b)
        double s = 0;
        for (int i = std::max(0, a); i < std::min(int(v.size()), b); ++i) s += v[size_t(i)];
        return s;
    };
    const double eL = sum(hp, 0, 4), aL = sum(hp, 4, 8), eR = sum(hp, Q - 4, Q), aR = sum(hp, Q - 8, Q - 4);
    if (eL >= kLeadEdgeShare && eL >= kLeadEdgeRatio * aL && eL >= eR) { why = "a guitar panned hard left: 1 is the other (the likely lead)"; return -1.0; }
    if (eR >= kLeadEdgeShare && eR >= kLeadEdgeRatio * aR) { why = "a guitar panned hard right: 1 is the other (the likely lead)"; return 1.0; }
    double best = 9.0, bestCore = 0;
    for (int q = 1; q + 1 < Q; ++q) {
        if (hc[size_t(q)] < hc[size_t(q - 1)] || hc[size_t(q)] < hc[size_t(q + 1)]) continue;
        const double pos = -1.0 + (q + 0.5) * 2.0 / Q;
        if (std::abs(pos) < kLeadRidgeCenter) continue;
        const double core = sum(hc, q - 1, q + 2);
        int ns = 0;
        double side = 0;
        for (int i = q - 5; i < q - 1; ++i) if (i >= 0) { side += hc[size_t(i)]; ++ns; }
        for (int i = q + 2; i < q + 6; ++i) if (i < Q) { side += hc[size_t(i)]; ++ns; }
        const double sideMean = ns > 0 ? side / ns : 0.0;
        const double ratio = (core / 3.0) / std::max(sideMean, 1e-9);
        const double outside = 1.0 - sum(hp, q - 3, q + 4);
        if (ratio >= kLeadRidgeRatio && core >= kLeadRidgeCore && outside >= kLeadRidgeOutside && core > bestCore) {
            const double w0 = hc[size_t(q - 1)], w1 = hc[size_t(q)], w2 = hc[size_t(q + 1)];
            const double c = (w0 * (q - 0.5) + w1 * (q + 0.5) + w2 * (q + 1.5)) / std::max(w0 + w1 + w2, 1e-30);
            best = std::clamp(-1.0 + c * 2.0 / Q, -1.0, 1.0);
            bestCore = core;
        }
    }
    if (HasNullPan(best)) why = best < 0 ? "a guitar panned left: 1 is the other (the likely lead)" : "a guitar panned right: 1 is the other (the likely lead)";
    return best;
}

double BandWeight(double hz, double lo, double hi)
{
    // the filter's band and its 1/6 octave raised-cosine edges (IsolateFilter KeepWeight without Fuller tone)
    if (hz <= 0) return 0.0;
    const double e = 1.0 / 6.0, lf = std::log2(hz);
    const double a = std::clamp((lf - (std::log2(lo) - e / 2)) / e, 0.0, 1.0), b = std::clamp(((std::log2(hi) + e / 2) - lf) / e, 0.0, 1.0);
    return 0.5 - 0.5 * std::cos(kPi * std::min(a, b));
}
} // namespace

// Iteration 3: spot 1 nulls a guitar panned to one position (SoloMap.h). Reads the stem and the mix again over the map's range
// (the share after the null per bin-frame). Replaces m.spots with {lead, other} when it finds one.
bool FindLeadNull(const MapRequest& r, SoloMap& m, const std::atomic<bool>* cancel)
{
    m.leadNull = 9.0;
    std::string why;
    const double at = FindPannedGuitar(m, why);
    if (!HasNullPan(at) || !r.guitar || !r.mix) return false;
    const double al = std::atan2(1.0 + at, 1.0 - at);
    const float n0 = float(std::sin(al)), n1 = float(-std::cos(al));
    const Fft fft(kN);
    const std::vector<float> win = HannWin();
    std::vector<std::complex<float>> z(static_cast<size_t>(kN));
    std::vector<std::complex<float>> sl(static_cast<size_t>(kB)), sr(static_cast<size_t>(kB)), ml(static_cast<size_t>(kB)), mr(static_cast<size_t>(kB));
    std::vector<double> gs(static_cast<size_t>(kB), 0.0), rs(static_cast<size_t>(kB), 0.0);
    double post = 0, stem = 0, rest = 0;
    for (int f = 0; f < m.frames; ++f) {
        if (cancel && *cancel) return false;
        const int64_t st = m.start + int64_t(f) * kH;
        FrameSpectra(*r.guitar, st, r.guitarOffset, fft, win, z, sl.data(), sr.data());
        FrameSpectra(*r.mix, st, 0, fft, win, z, ml.data(), mr.data());
        for (int k = 1; k < kB; ++k) {
            const double qs = std::norm(n0 * sl[size_t(k)] + n1 * sr[size_t(k)]), qm = std::norm(n0 * ml[size_t(k)] + n1 * mr[size_t(k)]);
            const double ps = double(std::norm(sl[size_t(k)])) + double(std::norm(sr[size_t(k)]));
            const double pm = double(std::norm(ml[size_t(k)])) + double(std::norm(mr[size_t(k)]));
            // the filter keeps the plain share squared in a narrowed box, on the sound after the null
            const double sh = pm > 1e-24 ? std::min(1.0, ps / pm) : 0.0, w = sh * sh;
            gs[size_t(k)] += w * qs;
            rs[size_t(k)] += w * std::max(0.0, qm - qs);
            post += qs;
            stem += ps;
            rest += std::max(0.0, pm - ps);
        }
    }
    if (!(post > 0 && stem > 0 && rest > 0)) return false;
    double bestRatio = -1e300, blo = kMinHz, bhi = kMaxHz, bg = 0, br = 0;
    for (double lo : kLeadLowHz)
        for (double hi : kLeadHighHz) {
            double g = 0, q = 0;
            for (int k = 1; k < kB; ++k) {
                const double wgt = BandWeight(k * double(kEngineSampleRate) / kN, lo, hi);
                g += wgt * gs[size_t(k)];
                q += wgt * rs[size_t(k)];
            }
            if (!(g > 0)) continue;
            const double keep = 10.0 * std::log10(g / post), ratio = 10.0 * std::log10(g / std::max(q, 1e-30));
            if (keep >= kLeadEstKeepDb && ratio > bestRatio) { bestRatio = ratio; blo = lo; bhi = hi; bg = g; br = q; }
        }
    if (!(bg > 0)) return false;
    MapSpot lead, other;
    lead.lowHz = std::max(kMinHz, blo);
    lead.highHz = std::min(kMaxHz, bhi);
    lead.panLo = at < 0 ? std::min(1.0, at + kLeadNullGap) : -1.0;
    lead.panHi = at < 0 ? 1.0 : std::max(-1.0, at - kLeadNullGap);
    lead.nullPan = at;
    // the estimate the readout shows: the share of the separated guitar spot 1 keeps (after the null), and its guitar over the
    // rest against the plain mix (both from the stem, not the true parts)
    lead.keepDb = 10.0 * std::log10(bg / stem);
    lead.gainDb = 10.0 * std::log10(bg / std::max(br, 1e-30)) - 10.0 * std::log10(stem / rest);
    lead.selGainDb = lead.gainDb;
    lead.selKeepDb = lead.keepDb;
    other.lowHz = kMinHz;
    other.highHz = kMaxHz;
    other.panLo = std::max(-1.0, at - 0.5 * kLeadOtherWidth);
    other.panHi = std::min(1.0, at + 0.5 * kLeadOtherWidth);
    if (at <= -1.0) other.panHi = -1.0 + kLeadOtherWidth;
    if (at >= 1.0) other.panLo = 1.0 - kLeadOtherWidth;
    double g = 0, kk = 0;
    if (EstimateRegionGain(m, other.lowHz, other.highHz, other.panLo, other.panHi, g, &kk)) { other.gainDb = g; other.keepDb = kk; }
    other.selGainDb = other.gainDb;
    other.selKeepDb = other.keepDb;
    m.spots = {lead, other};
    m.leadWhy = why;
    m.leadNull = at;
    return true;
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
        // stem's position step and bin; the spots are the guitar's parts
        std::vector<float> ml(static_cast<size_t>(kB)), mr(static_cast<size_t>(kB));
        std::vector<double> g(size_t(kSpotQ) * kB, 0.0), rr(size_t(kSpotQ) * kB, 0.0);
        // iteration 3: the stem's power over stereo position per bin-frame (no smoothing), plain and in phase (FindLeadNull)
        std::vector<std::complex<float>> cl(static_cast<size_t>(kB)), cr(static_cast<size_t>(kB));
        m.panPlain.assign(size_t(kSpotQ), 0.0);
        m.panInPhase.assign(size_t(kSpotQ), 0.0);
        const int k40 = int(std::ceil(40.0 * kN / double(kEngineSampleRate))), k129 = int(std::floor(12900.0 * kN / double(kEngineSampleRate)));
        for (int f = 0; f < F; ++f) {
            if (cancel && *cancel) return false;
            FramePowers(mix, a + int64_t(f) * kH, 0, fft, win, z, ml.data(), mr.data());
            FrameSpectra(src, a + int64_t(f) * kH, srcOff, fft, win, z, cl.data(), cr.data());
            for (int k = 1; k < kB; ++k) {
                const size_t i = size_t(f) * kB + k;
                const double sp = m.power[i], mp = double(ml[size_t(k)]) + double(mr[size_t(k)]);
                const size_t j = size_t(panQ[i]) * kB + k;
                g[j] += sp;
                rr[j] += std::max(0.0, mp - sp);
                if (k < k40 || k > k129) continue;
                const double al = std::abs(cl[size_t(k)]), ar = std::abs(cr[size_t(k)]);
                if (!(al + ar > 1e-20)) continue;
                const int q = RowOfPan((ar - al) / (ar + al), kSpotQ);
                const double c = std::clamp(double((cl[size_t(k)] * std::conj(cr[size_t(k)])).real()) / std::max(al * ar, 1e-30), 0.0, 1.0);
                m.panPlain[size_t(q)] += sp;
                m.panInPhase[size_t(q)] += sp * std::pow(c, kLeadCohPow);
            }
        }
        for (auto* h : {&m.panPlain, &m.panInPhase}) {
            const double s = std::accumulate(h->begin(), h->end(), 0.0);
            if (s > 0) for (double& v : *h) v /= s;
        }
        auto cumulate = [&](const std::vector<double>& from, std::vector<double>& dst) {
            dst.assign(size_t(kSpotQ) * (kB + 1), 0.0);
            for (int q = 0; q < kSpotQ; ++q)
                for (int k = 0; k < kB; ++k) dst[size_t(q) * (kB + 1) + k + 1] = dst[size_t(q) * (kB + 1) + k] + from[size_t(q) * kB + k];
        };
        const auto ts = Clock::now();
        cumulate(g, m.spotG);
        cumulate(rr, m.spotR);
        m.guitarFrac.assign(size_t(cells), 0.f);
        for (int c = 0; c < cells; ++c) m.guitarFrac[size_t(c)] = m.energy[size_t(c)] > 0 ? 1.f : 0.f;
        m.highlight = m.guitarFrac;
        m.readyHighlight = m.highlight;
        m.source = "guitar stem parts";
        FindPartSpots(m);
        FindLeadNull(r, m, cancel);   // iteration 3: a guitar panned to one position comes before two registers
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
