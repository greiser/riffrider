#include "isolate/SoloFit.h"

#include "app/Log.h"
#include "isolate/GuitarShare.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Separator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kLowMidi = 31;          // G1 (49 Hz): lowest handle the fit uses
constexpr int kMaxWidth = 36;         // semitones (three octaves)
constexpr int kNoteLo = 40, kNoteHi = 96;   // E2 .. C7: notes listed for the loop

double Db(double v) { return 10.0 * std::log10(std::max(v, 1e-30)); }

// Power per bin (L + R) of one 2048-frame Hann window of interleaved stereo starting at `start`
// (frames outside [0, len) are silence), added to `acc`.
void AddWindowPower(const Fft& fft, const std::vector<float>& win, const float* x, int64_t len, int64_t start,
                    std::vector<std::complex<float>>& z, double* acc)
{
    const int n = fft.size();
    for (int j = 0; j < n; ++j) {
        const int64_t p = start + j;
        float l = 0.f, r = 0.f;
        if (p >= 0 && p < len) { l = x[2 * p]; r = x[2 * p + 1]; }
        z[size_t(j)] = {win[size_t(j)] * l, win[size_t(j)] * r};
    }
    fft.forward(z.data());
    for (int b = 0; b <= n / 2; ++b) {
        const std::complex<float> zb = z[size_t(b)], zm = std::conj(z[size_t((n - b) % n)]);
        acc[b] += double(std::norm(0.5f * (zb + zm))) + double(std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm)));
    }
}

std::vector<float> HannWindow(int n)
{
    std::vector<float> w(static_cast<size_t>(n));
    for (int j = 0; j < n; ++j) w[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / n));
    return w;
}
} // namespace

double NoteHz(double midi) { return 440.0 * std::exp2((midi - 69.0) / 12.0); }
double MidiOf(double hz) { return 69.0 + 12.0 * std::log2(std::max(hz, 1e-6) / 440.0); }
double SnapToNote(double hz) { return std::clamp(NoteHz(std::round(MidiOf(hz))), kMinHz, kMaxHz); }

std::string NoteLabel(int midi)
{
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(names[((midi % 12) + 12) % 12]) + std::to_string(midi / 12 - 1);
}

// ---------------------------------------------------------------------------
FitSpectra MeasureSpectra(const AudioData& mix, const float* guitar, int64_t guitarFrames, int64_t guitarOffset, int64_t a, int64_t b)
{
    constexpr int N = IsolateFilter::kN, H = IsolateFilter::kHop, B = IsolateFilter::kBins;
    FitSpectra s;
    s.sampleRate = mix.sampleRate > 0 ? mix.sampleRate : kEngineSampleRate;
    s.mix.assign(B, 0.0);
    s.guitar.assign(B, 0.0);
    s.rest.assign(B, 0.0);
    s.hasGuitar = guitar != nullptr;
    const Fft fft(N);
    const std::vector<float> win = HannWindow(N);
    std::vector<std::complex<float>> z(N);
    const int64_t len = mix.frames();
    a = std::clamp<int64_t>(a, 0, len);
    b = std::clamp<int64_t>(b, a, len);
    std::vector<float> buf(size_t(N) * 2), rest(size_t(N) * 2);
    for (int64_t st = a; st == a || st + N <= b; st += H) {
        // mix
        AddWindowPower(fft, win, mix.samples.data(), len, st, z, s.mix.data());
        if (!guitar) continue;
        // guitar estimate and rest = mix - guitar over the same window
        for (int j = 0; j < N; ++j) {
            const int64_t p = st + j, q = p - guitarOffset;
            const float ml = p >= 0 && p < len ? mix.samples[size_t(2 * p)] : 0.f;
            const float mr = p >= 0 && p < len ? mix.samples[size_t(2 * p + 1)] : 0.f;
            const float gl = q >= 0 && q < guitarFrames ? guitar[2 * q] : 0.f;
            const float gr = q >= 0 && q < guitarFrames ? guitar[2 * q + 1] : 0.f;
            buf[size_t(2 * j)] = gl;
            buf[size_t(2 * j + 1)] = gr;
            rest[size_t(2 * j)] = ml - gl;
            rest[size_t(2 * j + 1)] = mr - gr;
        }
        AddWindowPower(fft, win, buf.data(), N, 0, z, s.guitar.data());
        AddWindowPower(fft, win, rest.data(), N, 0, z, s.rest.data());
    }
    return s;
}

void AddSpectra(FitSpectra& acc, const FitSpectra& s)
{
    if (acc.mix.empty()) { acc = s; return; }
    for (size_t b = 0; b < acc.mix.size() && b < s.mix.size(); ++b) {
        acc.mix[b] += s.mix[b];
        acc.guitar[b] += s.guitar[b];
        acc.rest[b] += s.rest[b];
    }
    acc.hasGuitar = acc.hasGuitar || s.hasGuitar;
}

namespace {
struct BandCand { int lo, hi; double gain, keep, sdr; };

// Every note-to-note band (kLowMidi .. highMidi, up to kMaxWidth semitones) scored with the panel's own
// mask from per-bin guitar and rest power: guitar-to-rest over the plain mix, guitar kept, SI-SDR.
std::vector<BandCand> ScoreBands(const std::vector<double>& guitar, const std::vector<double>& rest, double sampleRate, const Params& p,
                                 int highMidi)
{
    std::vector<BandCand> cands;
    constexpr int B = IsolateFilter::kBins, N = IsolateFilter::kN;
    if (guitar.size() < size_t(B) || rest.size() < size_t(B)) return cands;
    double gTot = 0, rTot = 0;
    for (int b = 1; b < B; ++b) { gTot += guitar[size_t(b)]; rTot += rest[size_t(b)]; }
    if (gTot <= 1e-12 || rTot <= 1e-12) return cands;
    const double g = OutsideGain(p.amountDb, p.mute), g2 = g * g;
    const double grrIn = Db(gTot / rTot);
    // reach of the mask beyond the handles (octaves): half an edge, plus the Fuller tone skirt
    const double reach = p.edgeOct / 2.0 + (p.fuller ? kFullerOct + kFullerEdgeOct / 2.0 : 0.0) + 0.01;
    std::vector<double> hz(B);
    for (int b = 0; b < B; ++b) hz[size_t(b)] = b * sampleRate / N;
    cands.reserve(size_t(kHighMidi - kLowMidi + 1) * (kMaxWidth + 1));
    for (int lo = kLowMidi; lo <= highMidi; ++lo) {
        for (int hi = lo; hi <= std::min(highMidi, lo + kMaxWidth); ++hi) {
            const double lHz = NoteHz(lo), hHz = NoteHz(hi);
            const double fa = lHz * std::exp2(-reach), fb = hHz * std::exp2(reach);
            const int b0 = std::max(1, int(std::floor(fa * N / sampleRate))), b1 = std::min(B - 1, int(std::ceil(fb * N / sampleRate)));
            double sg = g2 * gTot, sr = g2 * rTot, s1 = g * gTot;   // sum H^2 Pg, sum H^2 Pr, sum H Pg
            for (int b = b0; b <= b1; ++b) {
                const double h = g + (1.0 - g) * KeepWeight(hz[size_t(b)], lHz, hHz, p.edgeOct, p.fuller ? 1.0 : 0.0);
                const double d = h * h - g2;
                sg += d * guitar[size_t(b)];
                sr += d * rest[size_t(b)];
                s1 += (h - g) * guitar[size_t(b)];
            }
            // SI-SDR of the masked mix against the guitar (static mask, guitar and rest uncorrelated):
            // target = a * guitar with a = sum H Pg / sum Pg; error = (H - a) guitar + H rest.
            const double al = s1 / gTot;
            const double err = std::max(sg - 2.0 * al * s1 + al * al * gTot + sr, 1e-30);
            cands.push_back({lo, hi, Db(sg / std::max(sr, 1e-30)) - grrIn, Db(sg / gTot), Db(al * al * gTot / err)});
        }
    }
    return cands;
}
} // namespace

FitResult FitFromSpectra(const FitSpectra& s, const Params& p, double keepWeight, double slackDb, int highMidi)
{
    FitResult r;
    if (!s.hasGuitar) return r;
    if (s.mixOnly) {   // the learned estimate is rougher than the listener's: less slack, no bands above D#7
        slackDb = kMixOnlySlackDb;
        highMidi = kMixOnlyHighMidi;
    }
    const std::vector<BandCand> cands = ScoreBands(s.guitar, s.rest, s.sampleRate, p, highMidi);
    if (cands.empty()) return r;
    double bestGain = -1e18;
    for (const auto& c : cands) bestGain = std::max(bestGain, c.gain);
    // Among the bands within kGainSlackDb of the most isolating one, the best mix of isolation, guitar
    // kept and SI-SDR (a band that keeps more of the guitar's tone wins over a slightly more isolating
    // sliver).
    const BandCand* pick = nullptr;
    double bestScore = -1e18;
    for (const auto& c : cands) {
        if (c.gain < bestGain - slackDb) continue;
        const double score = c.gain + keepWeight * c.keep + kSdrWeight * c.sdr;
        if (score > bestScore) { bestScore = score; pick = &c; }
    }
    if (!pick) return r;
    r.ok = true;
    r.lowHz = NoteHz(pick->lo);
    r.highHz = NoteHz(pick->hi);
    r.estGainDb = pick->gain;
    r.estKeepDb = pick->keep;
    r.estSdrDb = pick->sdr;
    return r;
}

bool PlayedNotesBand(const FitSpectra& s, const std::vector<LoopNote>& notes, const Params& p, double& lowHz, double& highHz)
{
    if (!s.hasGuitar) return false;
    std::vector<double> f0;
    for (const auto& n : notes)
        if (n.share >= kPlayedMinShare) f0.push_back(NoteHz(n.midi));
    if (f0.empty()) return false;
    const double slack = s.mixOnly ? kMixOnlySlackDb : kGainSlackDb;
    const std::vector<BandCand> cands = ScoreBands(s.guitar, s.rest, s.sampleRate, p, s.mixOnly ? kMixOnlyHighMidi : kHighMidi);
    std::vector<char> holds(cands.size(), 0);
    double bestGain = -1e18;
    for (size_t i = 0; i < cands.size(); ++i) {
        const double lo = NoteHz(cands[i].lo - 0.5), hi = NoteHz(cands[i].hi + 0.5);
        for (double f : f0) holds[i] |= f >= lo && f <= hi;
        if (holds[i]) bestGain = std::max(bestGain, cands[i].gain);
    }
    const BandCand* pick = nullptr;
    double bestScore = -1e18;
    for (size_t i = 0; i < cands.size(); ++i) {
        if (!holds[i] || cands[i].gain < bestGain - slack) continue;
        const double score = cands[i].gain + kKeepWeight * cands[i].keep + kSdrWeight * cands[i].sdr;
        if (score > bestScore) { bestScore = score; pick = &cands[i]; }
    }
    if (!pick) return false;
    lowHz = NoteHz(pick->lo);
    highHz = NoteHz(pick->hi);
    return true;
}

namespace {
// The old spectrum-only guess (mono mixes): the note band (E2 .. E7) whose level is the steadiest
// over the range (highest 10th percentile of its level per frame: a sustained part rather than drums
// or a voice that comes and goes), two semitones either side.
FitResult SteadiestNoteBand(const AudioData& mix, int64_t a, int64_t b)
{
    FitResult r;
    constexpr int N = IsolateFilter::kN, H = IsolateFilter::kHop, B = IsolateFilter::kBins;
    const int64_t len = mix.frames();
    const Fft fft(N);
    const std::vector<float> win = HannWindow(N);
    std::vector<std::complex<float>> z(N);
    const double sr = mix.sampleRate > 0 ? mix.sampleRate : kEngineSampleRate;
    constexpr int kLo = 40, kHi = 100;
    std::vector<std::vector<double>> lev(kHi - kLo + 1);
    std::vector<double> pw(B);
    std::vector<std::vector<double>> wt(kHi - kLo + 1, std::vector<double>(B));
    for (int m = kLo; m <= kHi; ++m)
        for (int bb = 1; bb < B; ++bb) wt[size_t(m - kLo)][size_t(bb)] = BandWeight(bb * sr / N, NoteHz(m), NoteHz(m), 1.0 / 6.0);
    for (int64_t st = a; st + N <= b; st += H * 4) {
        std::fill(pw.begin(), pw.end(), 0.0);
        AddWindowPower(fft, win, mix.samples.data(), len, st, z, pw.data());
        for (int m = kLo; m <= kHi; ++m) {
            double e = 0;
            const auto& w = wt[size_t(m - kLo)];
            for (int bb = 1; bb < B; ++bb) e += pw[size_t(bb)] * w[size_t(bb)];
            lev[size_t(m - kLo)].push_back(Db(e));
        }
    }
    double best = -1e9;
    int bm = 64;
    for (int m = kLo; m <= kHi; ++m) {
        auto v = lev[size_t(m - kLo)];
        if (v.empty()) continue;
        std::nth_element(v.begin(), v.begin() + v.size() / 10, v.end());
        const double p10 = v[v.size() / 10];
        if (p10 > best) { best = p10; bm = m; }
    }
    r.ok = true;
    r.lowHz = NoteHz(bm - 2);
    r.highHz = NoteHz(bm + 2);
    return r;
}
} // namespace

FitResult FitFromStereoProxy(const AudioData& mix, int64_t a, int64_t b, const Params& p)
{
    // Guitar proxy from the stereo image: per STFT bin and frame, how little the two channels agree.
    // The inter-channel coherence |sum L conj(R)| / sqrt(sum |L|^2 sum |R|^2) over kCohFrames frames
    // (~0.2 s) and 3 neighboring bins is 1 for a source mixed to one position (lead voice, bass, kick,
    // snare, a single panned keyboard) and drops where two takes or a stereo spread share the bin
    // (double-tracked or widened guitars). The bin's power counts as guitar by 1 - coherence or by its
    // distance from the center (min(1, |pan| / 0.4): one part panned to a side), whichever is larger,
    // the rest as rest. Measured on the guitar eval set (src/isolate/eval/results/fit_eval.md) it finds the
    // guitar's band better than the stereo position alone (the previous proxy).
    constexpr int N = IsolateFilter::kN, H = IsolateFilter::kHop, B = IsolateFilter::kBins;
    constexpr int kCohFrames = 9, kHalf = kCohFrames / 2;
    const int64_t len = mix.frames();
    a = std::clamp<int64_t>(a, 0, len);
    b = std::clamp<int64_t>(b, a, len);
    const Fft fft(N);
    const std::vector<float> win = HannWindow(N);
    std::vector<std::complex<float>> z(N);
    FitSpectra s;
    s.sampleRate = mix.sampleRate > 0 ? mix.sampleRate : kEngineSampleRate;
    s.mix.assign(B, 0.0);
    s.guitar.assign(B, 0.0);
    s.rest.assign(B, 0.0);
    s.hasGuitar = true;
    struct Frame { std::vector<float> xr, xi, l2, r2; };
    std::vector<Frame> ring(kCohFrames);
    for (auto& f : ring) { f.xr.assign(B, 0.f); f.xi.assign(B, 0.f); f.l2.assign(B, 0.f); f.r2.assign(B, 0.f); }
    int64_t frames = 0;
    for (int64_t st = a; st + N <= b; st += 2 * H) ++frames;
    auto analyze = [&](int64_t f) {
        const int64_t st = a + f * 2 * H;
        for (int j = 0; j < N; ++j) {
            const int64_t q = st + j;
            z[size_t(j)] = {win[size_t(j)] * mix.samples[size_t(2 * q)], win[size_t(j)] * mix.samples[size_t(2 * q + 1)]};
        }
        fft.forward(z.data());
        Frame& fr = ring[size_t(f % kCohFrames)];
        for (int bb = 0; bb < B; ++bb) {
            const std::complex<float> zb = z[size_t(bb)], zm = std::conj(z[size_t((N - bb) % N)]);
            const std::complex<float> l = 0.5f * (zb + zm), r = std::complex<float>(0.f, -0.5f) * (zb - zm);
            const std::complex<float> x = l * std::conj(r);
            fr.xr[size_t(bb)] = x.real();
            fr.xi[size_t(bb)] = x.imag();
            fr.l2[size_t(bb)] = std::norm(l);
            fr.r2[size_t(bb)] = std::norm(r);
        }
    };
    std::vector<double> sxr(B), sxi(B), sl(B), sr(B);
    double wide = 0, all = 0;
    for (int64_t f = 0; f < frames + kHalf; ++f) {
        if (f < frames) analyze(f);
        const int64_t c = f - kHalf;
        if (c < 0) continue;
        const int64_t f0 = std::max<int64_t>(0, c - kHalf), f1 = std::min<int64_t>(frames - 1, c + kHalf);
        std::fill(sxr.begin(), sxr.end(), 0.0);
        std::fill(sxi.begin(), sxi.end(), 0.0);
        std::fill(sl.begin(), sl.end(), 0.0);
        std::fill(sr.begin(), sr.end(), 0.0);
        for (int64_t k = f0; k <= f1; ++k) {
            const Frame& fr = ring[size_t(k % kCohFrames)];
            for (int bb = 0; bb < B; ++bb) {
                sxr[size_t(bb)] += fr.xr[size_t(bb)];
                sxi[size_t(bb)] += fr.xi[size_t(bb)];
                sl[size_t(bb)] += fr.l2[size_t(bb)];
                sr[size_t(bb)] += fr.r2[size_t(bb)];
            }
        }
        const Frame& cf = ring[size_t(c % kCohFrames)];
        for (int bb = 1; bb < B; ++bb) {
            double xr = 0, xi = 0, el = 0, er = 0;
            for (int d = std::max(0, bb - 1); d <= std::min(B - 1, bb + 1); ++d) {
                xr += sxr[size_t(d)];
                xi += sxi[size_t(d)];
                el += sl[size_t(d)];
                er += sr[size_t(d)];
            }
            const double den = std::sqrt(el * er);
            const double coh = den > 1e-30 ? std::min(1.0, std::sqrt(xr * xr + xi * xi) / den) : 1.0;
            // a single part panned to one side is coherent too: its stereo position counts as well
            const double al = std::sqrt(double(cf.l2[size_t(bb)])), ar = std::sqrt(double(cf.r2[size_t(bb)]));
            const double pan = al + ar > 1e-20 ? std::abs(ar - al) / (ar + al) : 0.0;
            const double w = std::max(1.0 - coh, std::min(1.0, pan / 0.4));
            const double pw = double(cf.l2[size_t(bb)]) + double(cf.r2[size_t(bb)]);
            s.mix[size_t(bb)] += pw;
            s.guitar[size_t(bb)] += w * pw;
            s.rest[size_t(bb)] += (1.0 - w) * pw;
            wide += (1.0 - coh) * pw;
            all += pw;
        }
    }
    FitResult r;
    if (all > 0 && wide / all > kMinWideShare) r = FitFromSpectra(s, p, kKeepWeight, kProxySlackDb, kMixOnlyHighMidi);
    if (!r.ok) r = SteadiestNoteBand(mix, a, b);
    return r;
}

FitResult FitFromMixOnly(const AudioData& mix, int64_t a, int64_t b, const Params& p)
{
    // The learned guitar share of every cell of the loop's spectrum (GuitarShare.h) as the guitar
    // estimate, the band by FitFromSpectra's mix-only rule; the loop's notes from the mix masked by it.
    const int64_t len = mix.frames();
    a = std::clamp<int64_t>(a, 0, len);
    b = std::clamp<int64_t>(b, a, len);
    ShareMap m;
    if (!EstimateGuitarShare(mix, a, b, m)) return FitFromStereoProxy(mix, a, b, p);
    constexpr int B = IsolateFilter::kBins, SB = kShareBins;
    static_assert(IsolateFilter::kN == kShareN, "the share analysis must use the filter's bins");
    auto s = std::make_shared<FitSpectra>();
    s->sampleRate = mix.sampleRate > 0 ? mix.sampleRate : kEngineSampleRate;
    s->mix.assign(B, 0.0);
    s->guitar.assign(B, 0.0);
    s->rest.assign(B, 0.0);
    s->hasGuitar = true;
    s->mixOnly = true;
    for (int f = 0; f < m.frames; ++f) {
        const float* pw = m.power.data() + size_t(f) * B;
        for (int k = 1; k < B; ++k) {
            const double e = pw[k], sh = k < SB ? double(m.share[size_t(f) * SB + k]) : 0.0;
            s->mix[size_t(k)] += e;
            s->guitar[size_t(k)] += sh * e;
            s->rest[size_t(k)] += (1.0 - sh) * e;
        }
    }
    FitResult r = FitFromSpectra(*s, p);
    if (!r.ok) return SteadiestNoteBand(mix, a, b);
    r.spectra = s;
    r.harmShare = MakeHarmShareGrid(m);
    const std::vector<float> g = MaskedGuitar(mix, m, a, b);
    r.notes = FindLoopNotes(g.data(), b - a, 0, b - a);
    PlayedNotesBand(*s, r.notes, p, r.playedLowHz, r.playedHighHz);
    return r;
}

void NoteCounter::add(const float* x, int64_t frames, int64_t a, int64_t b)
{
    // Harmonic salience per note (8192-point frames, hop 4096): sum of the first five partials'
    // magnitudes (weights 0.8^k). Per frame the strongest note and any other within 6 dB of it
    // count as sounding, unless its own fundamental is missing (a sub-octave) or it is an overtone of
    // a stronger note of that frame; a note is listed when it sounds in at least 4 % of the frames.
    constexpr int N = 8192, H = 4096;
    if (count.empty()) count.assign(kNoteHi - kNoteLo + 1, 0);
    a = std::clamp<int64_t>(a, 0, frames);
    b = std::clamp<int64_t>(b, a, frames);
    if (b - a < N) return;
    const Fft fft(N);
    const std::vector<float> win = HannWindow(N);
    std::vector<std::complex<float>> z(N);
    std::vector<double> mag(N / 2 + 1);
    const double binHz = double(kEngineSampleRate) / N;
    struct Frame { std::vector<double> s; double e; };
    std::vector<Frame> fr;
    for (int64_t st = a; st + N <= b; st += H) {
        double e = 0;
        for (int j = 0; j < N; ++j) {
            const float v = 0.5f * (x[2 * (st + j)] + x[2 * (st + j) + 1]);
            z[size_t(j)] = {win[size_t(j)] * v, 0.f};
            e += double(v) * v;
        }
        fft.forward(z.data());
        for (int k = 0; k <= N / 2; ++k) mag[size_t(k)] = std::abs(z[size_t(k)]);
        Frame f;
        f.e = e;
        f.s.resize(count.size());
        for (int m = kNoteLo; m <= kNoteHi; ++m) {
            double s = 0, w = 1, top = 0, fund = 0;
            for (int h = 1; h <= 5; ++h, w *= 0.8) {
                const int k = int(std::lround(h * NoteHz(m) / binHz));
                if (k + 1 > N / 2) break;
                const double v = std::max({mag[size_t(k - 1)], mag[size_t(k)], mag[size_t(k + 1)]});
                if (h == 1) fund = v;
                top = std::max(top, v);
                s += w * v;
            }
            f.s[size_t(m - kNoteLo)] = fund >= 0.2 * top ? s : 0.0;   // no fundamental: not this note
        }
        fr.push_back(std::move(f));
    }
    if (fr.empty()) return;
    double emax = 0;
    for (const auto& f : fr) emax = std::max(emax, f.e);
    for (const auto& f : fr) {
        if (f.e < emax * 1e-3) continue;   // near-silent frame
        ++used;
        const double top = *std::max_element(f.s.begin(), f.s.end());
        if (top <= 0) continue;
        std::vector<size_t> cand;
        for (size_t i = 0; i < f.s.size(); ++i) {
            if (f.s[i] < top * 0.5) continue;
            // a local maximum in pitch (not the slope next to a stronger note)
            if ((i > 0 && f.s[i - 1] > f.s[i]) || (i + 1 < f.s.size() && f.s[i + 1] > f.s[i])) continue;
            cand.push_back(i);
        }
        std::sort(cand.begin(), cand.end(), [&](size_t p, size_t q) { return f.s[p] > f.s[q]; });
        std::vector<size_t> took;
        for (size_t i : cand) {
            bool overtone = false;
            for (size_t j : took) {
                const double ratio = NoteHz(double(i + kNoteLo)) / NoteHz(double(j + kNoteLo));
                const double h = std::round(ratio);
                overtone |= h >= 2 && h <= 6 && std::abs(1200.0 * std::log2(ratio / h)) < 30.0;
            }
            if (overtone) continue;
            took.push_back(i);
            ++count[i];
        }
    }
}

std::vector<LoopNote> NoteCounter::notes() const
{
    std::vector<LoopNote> out;
    for (size_t i = 0; i < count.size(); ++i) {
        const double share = used ? double(count[i]) / used : 0.0;
        if (share >= 0.04) out.push_back({int(i) + kNoteLo, share});
    }
    std::sort(out.begin(), out.end(), [](const LoopNote& x, const LoopNote& y) { return x.share > y.share; });
    if (out.size() > 16) out.resize(16);
    return out;
}

std::vector<LoopNote> FindLoopNotes(const float* x, int64_t frames, int64_t a, int64_t b)
{
    NoteCounter c;
    c.add(x, frames, a, b);
    return c.notes();
}

void NotesInBand(const std::vector<LoopNote>& notes, double lowHz, double highHz, std::vector<int>& fundamentals,
                 std::vector<int>& overtones)
{
    fundamentals.clear();
    overtones.clear();
    const double lo = lowHz * std::exp2(-0.5 / 12.0), hi = highHz * std::exp2(0.5 / 12.0);
    for (const auto& n : notes) {
        const double f = NoteHz(n.midi);
        if (f >= lo && f <= hi) { fundamentals.push_back(n.midi); continue; }
        for (int h = 2; h <= 6; ++h)
            if (f * h >= lo && f * h <= hi) { overtones.push_back(n.midi); break; }
    }
    std::sort(fundamentals.begin(), fundamentals.end());
    std::sort(overtones.begin(), overtones.end());
}

std::vector<int> KeptNotes(const std::vector<LoopNote>& notes, double lowHz, double highHz)
{
    std::vector<int> in, over;
    NotesInBand(notes, lowHz, highHz, in, over);
    in.insert(in.end(), over.begin(), over.end());
    std::sort(in.begin(), in.end());
    return in;
}

bool LeadLineRange(const std::vector<LoopNote>& notes, double& lowHz, double& highHz, double minShare)
{
    int lo = 1000, hi = -1;
    for (const auto& n : notes)
        if (n.share >= minShare) { lo = std::min(lo, n.midi); hi = std::max(hi, n.midi); }
    if (hi < 0) return false;
    if (hi - lo < 2) { lo -= 1; hi += 1; }   // a one- or two-note line: a little room either side
    lowHz = NoteHz(lo);
    highHz = NoteHz(hi);
    return true;
}

// ---------------------------------------------------------------------------
// The quick guitar listener
// ---------------------------------------------------------------------------
namespace {
constexpr int kListenFrames = 173;                         // STFT frames of the 2 s graph
constexpr int64_t kListenChunk = int64_t(kListenFrames - 1) * 512;   // 88064 samples (2.0 s)
constexpr size_t kSettlePieces = 4;

struct ListenerHold {
    std::mutex mutex;
    std::unique_ptr<sep::Separator> sep;
    bool busy = false;
    std::chrono::steady_clock::time_point last;
};
ListenerHold& Hold()
{
    static ListenerHold h;
    return h;
}

const sep::ModelSpec* ListenSpec() { return sep::FindModel("bs_roformer_sw"); }

// Loads (once; kept between fits) the 2 s graph. False with `err` when it cannot run here.
sep::Separator* AcquireListener(std::atomic<double>& progress, const std::atomic<bool>& cancel,
                                const std::function<void(const std::string&)>& stage, std::string& err)
{
    if (!sep::Separator::Available()) { err = "the separation runtime is not available"; return nullptr; }
    const sep::ModelSpec* spec = ListenSpec();
    if (!spec) { err = "no separation model"; return nullptr; }
    if (!sep::ModelStore::Ready(*spec)) {
        const std::string ck = sep::ModelStore::FindLocalCheckpoint(*spec);
        if (ck.empty()) { err = "the separation model is not on this computer yet (split a song into stems once)"; return nullptr; }
        stage("Preparing the guitar listener (first use only)");
        if (!sep::ModelStore::Prepare(*spec, ck, [&](double f, const std::string&) { progress = 0.1 * f; }, cancel, err)) return nullptr;
    }
    const std::string graph = sep::ModelStore::VariantModelPath(*spec, "listen.cpu");
    if (graph.empty()) { err = "the guitar listener's graph is missing"; return nullptr; }
    ListenerHold& h = Hold();
    std::lock_guard<std::mutex> lk(h.mutex);
    h.busy = true;
    h.last = std::chrono::steady_clock::now();
    if (!h.sep) {
        stage("Loading the guitar listener");
        auto s = std::make_unique<sep::Separator>();
        sep::SeparatorOptions opt;
        opt.overlap = 1;
        opt.passes = {0};
        opt.device = sep::Device::Cpu;
        opt.cpuGraphPath = graph;
        opt.chunk = int(kListenChunk);
        if (!s->load(*spec, opt, err)) { h.busy = false; return nullptr; }
        h.sep = std::move(s);
    }
    return h.sep.get();
}

void ReleaseListenerUse()
{
    ListenerHold& h = Hold();
    std::lock_guard<std::mutex> lk(h.mutex);
    h.busy = false;
    h.last = std::chrono::steady_clock::now();
}

// Piece starts (kListenChunk long) covering [a, b): evenly spread, then ordered so that every next
// piece is the farthest from those already analyzed (middle first), so early results see the range.
std::vector<int64_t> PieceStarts(int64_t a, int64_t b, int64_t len, int maxPieces)
{
    std::vector<int64_t> s;
    const int64_t L = b - a;
    if (len <= kListenChunk) return {0};
    if (L <= kListenChunk) {
        s.push_back(std::clamp<int64_t>((a + b) / 2 - kListenChunk / 2, 0, len - kListenChunk));
        return s;
    }
    const int k = int(std::clamp<int64_t>(L / kListenChunk, 1, std::max(1, maxPieces)));
    for (int i = 0; i < k; ++i) {
        const int64_t st = k == 1 ? a + (L - kListenChunk) / 2 : a + (L - kListenChunk) * i / (k - 1);
        s.push_back(std::clamp<int64_t>(st, 0, len - kListenChunk));
    }
    std::vector<int64_t> order;
    std::vector<bool> done(s.size(), false);
    const int64_t mid = (a + b) / 2 - kListenChunk / 2;
    size_t first = 0;
    for (size_t i = 1; i < s.size(); ++i)
        if (std::llabs(s[i] - mid) < std::llabs(s[first] - mid)) first = i;
    order.push_back(s[first]);
    done[first] = true;
    while (order.size() < s.size()) {
        size_t pick = 0;
        int64_t bestD = -1;
        for (size_t i = 0; i < s.size(); ++i) {
            if (done[i]) continue;
            int64_t d = INT64_MAX;
            for (int64_t o : order) d = std::min(d, std::llabs(s[i] - o));
            if (d > bestD) { bestD = d; pick = i; }
        }
        done[pick] = true;
        order.push_back(s[pick]);
    }
    return order;
}

struct AvailCache {
    std::mutex mutex;
    bool value = false;
    std::chrono::steady_clock::time_point at{};
    bool valid = false;
};
} // namespace

bool ListenerAvailable()
{
    static AvailCache c;
    std::lock_guard<std::mutex> lk(c.mutex);
    const auto now = std::chrono::steady_clock::now();
    if (c.valid && now - c.at < std::chrono::seconds(10)) return c.value;
    const sep::ModelSpec* spec = ListenSpec();
    c.value = sep::Separator::Available() && spec && sep::ModelStore::Ready(*spec) &&
              !sep::ModelStore::VariantModelPath(*spec, "listen.cpu").empty();
    c.at = now;
    c.valid = true;
    return c.value;
}

void ReleaseIdleListener(double idleSeconds)
{
    ListenerHold& h = Hold();
    std::unique_lock<std::mutex> lk(h.mutex, std::try_to_lock);
    if (!lk.owns_lock() || h.busy || !h.sep) return;
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - h.last).count() < idleSeconds) return;
    h.sep.reset();
    Log("isolate: guitar listener released (idle)");
}

FitResult RunFit(const FitRequest& rq, std::atomic<double>& progress, const std::atomic<bool>& cancel,
                 const std::function<void(const std::string&)>& stage, const std::function<void(const FitResult&)>& step)
{
    const auto t0 = std::chrono::steady_clock::now();
    auto elapsed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
    FitResult r;
    if (!rq.mix || rq.mix->frames() <= 0) { r.detail = "no song"; return r; }
    const AudioData& mix = *rq.mix;
    const int64_t len = mix.frames();
    int64_t a = std::clamp<int64_t>(rq.a, 0, len), b = std::clamp<int64_t>(rq.b, 0, len);
    if (b - a < SecondsToFrames(1.0)) {   // too short to hear anything: 6 s around it
        const int64_t mid = (a + b) / 2, half = SecondsToFrames(3.0);
        a = std::max<int64_t>(0, mid - half);
        b = std::min(len, mid + half);
    }
    auto finish = [&](FitResult& x) {
        x.a = a;
        x.b = b;
        x.seconds = elapsed();
    };
    if (rq.guitar) {
        stage("Reading the guitar stem");
        auto spectra = std::make_shared<FitSpectra>(MeasureSpectra(mix, rq.guitar->samples.data(), rq.guitar->frames(), rq.guitarOffset, a, b));
        r = FitFromSpectra(*spectra, rq.params);
        r.spectra = spectra;
        r.notes = FindLoopNotes(rq.guitar->samples.data(), rq.guitar->frames(), a - rq.guitarOffset, b - rq.guitarOffset);
        PlayedNotesBand(*spectra, r.notes, rq.params, r.playedLowHz, r.playedHighHz);
        r.source = "guitar stem";
        r.wa = a;
        r.wb = b;
        if (r.ok) { finish(r); progress = 1.0; return r; }
    }
    // Instant first guess from the stereo image (~0.1 s for a 13 s loop), then the learned guitar share
    // (~0.5 s): the mix-only result, also the result when the listener cannot run.
    stage("Reading the spectrum");
    double quickSeconds = 0;
    if (step) {
        FitResult quick = FitFromStereoProxy(mix, a, b, rq.params);
        if (quick.ok) {
            quick.source = "spectrum";
            quick.interim = true;
            quick.wa = a;
            quick.wb = b;
            finish(quick);
            quickSeconds = quick.firstSeconds = quick.seconds;
            step(quick);
        }
    }
    if (cancel) { r = {}; r.detail = "canceled"; return r; }
    FitResult guess = FitFromMixOnly(mix, a, b, rq.params);
    if (guess.notes.empty()) guess.notes = FindLoopNotes(mix.samples.data(), len, a, b);
    guess.source = "spectrum";
    guess.wa = a;
    guess.wb = b;
    finish(guess);
    guess.firstSeconds = quickSeconds > 0 ? quickSeconds : guess.seconds;
    std::string detail;
    if (rq.allowFinder) {
        std::string err;
        static std::mutex listenerRun;   // one run at a time uses the network (a canceled one finishes its piece)
        std::unique_lock<std::mutex> runLock(listenerRun);
        if (cancel) { r = {}; r.detail = "canceled"; return r; }
        sep::Separator* s = AcquireListener(progress, cancel, stage, err);
        if (s) {
            guess.interim = true;
            if (step) step(guess);
            const std::vector<int64_t> starts = PieceStarts(a, b, len, rq.maxPieces);
            auto spectra = std::make_shared<FitSpectra>();
            NoteCounter notes;
            int64_t wa = INT64_MAX, wb = 0;
            FitResult last;
            for (size_t i = 0; i < starts.size(); ++i) {
                if (cancel) break;
                char buf[96];
                std::snprintf(buf, sizeof buf, "Listening for the guitar (%zu of %zu)", i + 1, starts.size());
                stage(buf);
                const int64_t ws = starts[i], n = std::min<int64_t>(kListenChunk, len - ws);
                sep::SeparationResult res;
                const double base = double(i) / double(starts.size());
                if (!s->separate(mix.samples.data() + 2 * ws, n, res, [&](double f) { progress = base + f / double(starts.size()); }, cancel, err))
                    break;
                const std::vector<float>* g = nullptr;
                for (size_t k = 0; k < res.stems.size(); ++k)
                    if (res.stems[k] == "guitar") g = &res.audio[k];
                if (!g) { err = "the model has no guitar stem"; break; }
                const int64_t ma = std::max(a, ws), mb = std::min(b, ws + n);
                AddSpectra(*spectra, MeasureSpectra(mix, g->data(), int64_t(g->size() / 2), ws, ma, mb));
                notes.add(g->data(), int64_t(g->size() / 2), ma - ws, mb - ws);
                wa = std::min(wa, ws);
                wb = std::max(wb, ws + n);
                FitResult x = FitFromSpectra(*spectra, rq.params);
                if (!x.ok) continue;
                x.spectra = std::make_shared<FitSpectra>(*spectra);
                x.notes = notes.notes();
                PlayedNotesBand(*spectra, x.notes, rq.params, x.playedLowHz, x.playedHighHz);
                x.source = "guitar listener";
                x.pieces = int(i + 1);
                x.piecesTotal = int(starts.size());
                x.wa = wa;
                x.wb = wb;
                x.firstSeconds = last.ok ? last.firstSeconds : elapsed();
                // Settled: from the 4th piece on, a piece that leaves the band where it was ends the fit
                // (measured on the eval set: the same result as all six pieces, 4.6 pieces on average).
                const bool settled = i + 1 >= kSettlePieces && last.ok && x.lowHz == last.lowHz && x.highHz == last.highHz;
                x.interim = i + 1 < starts.size() && !settled;
                finish(x);
                last = x;
                if (settled) break;
                if (step && x.interim) step(x);
            }
            ReleaseListenerUse();
            if (cancel && !last.ok) { r = {}; r.detail = "canceled"; return r; }
            if (last.ok) {
                last.interim = false;
                if (cancel) last.detail = "stopped after " + std::to_string(last.pieces) + " of " + std::to_string(last.piecesTotal) + " pieces";
                finish(last);
                progress = 1.0;
                return last;
            }
            detail = err;
        } else {
            detail = err;
        }
    } else {
        detail = "guitar listener off";
    }
    if (cancel) { r = {}; r.detail = "canceled"; return r; }
    guess.interim = false;
    guess.detail = detail;
    finish(guess);
    progress = 1.0;
    return guess;
}

// ---------------------------------------------------------------------------
SoloFinder::~SoloFinder()
{
    if (m_run) m_run->cancel = true;
    reap(true);
}

void SoloFinder::reap(bool all)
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

std::string SoloFinder::stage() const
{
    if (!m_run) return {};
    std::lock_guard<std::mutex> lk(m_run->mutex);
    return m_run->stage;
}

bool SoloFinder::sameRange(const FitRequest& r) const
{
    return r.mix.get() == m_cacheMix && r.a == m_cacheA && r.b == m_cacheB && bool(r.guitar) == m_cacheStem && r.allowFinder == m_cacheFinder;
}

bool SoloFinder::cached(const FitRequest& r) const
{
    if (m_run || !sameRange(r)) return false;
    return m_cache.spectra || (m_cache.ok && m_cache.source == "spectrum" && !r.allowFinder);
}

bool SoloFinder::fromCache(const FitRequest& r, FitResult& out) const
{
    if (!cached(r)) return false;
    if (m_cache.spectra) {
        FitResult f = FitFromSpectra(*m_cache.spectra, r.params);
        if (!f.ok) return false;
        out = m_cache;
        out.lowHz = f.lowHz;
        out.highHz = f.highHz;
        out.estGainDb = f.estGainDb;
        out.estKeepDb = f.estKeepDb;
        out.estSdrDb = f.estSdrDb;
        out.playedLowHz = out.playedHighHz = 0;
        PlayedNotesBand(*m_cache.spectra, m_cache.notes, r.params, out.playedLowHz, out.playedHighHz);
    } else {
        out = m_cache;
    }
    out.seconds = 0;
    out.firstSeconds = 0;
    out.interim = false;
    return true;
}

void SoloFinder::start(const FitRequest& r, bool prefetch)
{
    FitResult cachedResult;
    const bool hit = fromCache(r, cachedResult);
    cancel();
    reap(false);
    auto run = std::make_shared<Run>();
    run->prefetch = prefetch;
    m_run = run;
    if (hit) {
        run->result = cachedResult;
        run->progress = 1.0;
        run->done = true;
        return;
    }
    m_cacheMix = r.mix.get();
    m_cacheA = r.a;
    m_cacheB = r.b;
    m_cacheStem = bool(r.guitar);
    m_cacheFinder = r.allowFinder;
    m_cache = {};
    const FitRequest req = r;
    std::thread t([run, req] {
        FitResult res = RunFit(
            req, run->progress, run->cancel,
            [run](const std::string& s) {
                std::lock_guard<std::mutex> lk(run->mutex);
                run->stage = s;
            },
            [run](const FitResult& x) {
                std::lock_guard<std::mutex> lk(run->mutex);
                run->step = x;
                ++run->stepSeq;
            });
        {
            std::lock_guard<std::mutex> lk(run->mutex);
            run->result = std::move(res);
        }
        run->done = true;
    });
    m_threads.emplace_back(std::move(t), run);
}

void SoloFinder::cancel()
{
    if (m_run) {
        m_run->cancel = true;
        m_run.reset();   // its thread finishes the current piece on its own; reap() joins it later
    }
}

bool SoloFinder::pollStep(FitResult& out)
{
    if (!m_run || m_run->prefetch) return false;
    std::lock_guard<std::mutex> lk(m_run->mutex);
    if (m_run->stepSeq == m_run->stepTaken) return false;
    m_run->stepTaken = m_run->stepSeq;
    out = m_run->step;
    return true;
}

bool SoloFinder::poll(FitResult& out, bool* prefetch)
{
    reap(false);
    if (!m_run || !m_run->done) return false;
    {
        std::lock_guard<std::mutex> lk(m_run->mutex);
        out = m_run->result;
    }
    if (prefetch) *prefetch = m_run->prefetch.load();
    m_run.reset();
    reap(false);
    if (out.ok && out.seconds > 0 && (out.spectra || out.source == "spectrum") && out.detail.find("stopped") == std::string::npos) m_cache = out;
    return true;
}

FitResult SoloFinder::runBlocking(const FitRequest& r)
{
    start(r);
    FitResult out;
    while (!poll(out)) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    return out;
}

} // namespace rm::isolate
