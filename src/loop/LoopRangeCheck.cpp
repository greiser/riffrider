// --loop-range-check <dir> and --loop-analyze <wav>: objective proof that typed
// loop ranges are exact and the loop seams are click-free at any speed.
// Pure C++ inside the app (no Python). Owned by: loop piece.
//
// For each case the check types values into the real Loop range fields (or the
// Sections list editors) exactly like a user (set text, press Enter), reads the
// resulting loop back, computes the expected frames independently, renders 4
// passes through PlaybackEngine::renderOffline (the path --render-wav uses),
// writes the 16-bit WAV like --render-wav does, decodes that file again and
// measures:
//   * typed -> state error (frames) for start and end
//   * wrap log: the source frames of every loop wrap the controller performed
//     during the render (from must equal B, to must equal A) - exact at any speed
//   * speed 1.0: where each pass really starts / ends in the rendered audio
//     (sample-domain search against the source, +-2000 samples) -> start/end
//     error in samples; bit-exactness of every pass outside the 2 ms head fade
//     and the pre-seam crossfade
//   * speed != 1.0: output pass period vs (B-A)/speed (cross-correlation)
//   * seam clicks. Speed 1.0 (same detectors as round 1's loop_seams.py):
//       hf_excess_dB = 8 kHz+ energy (4th-order Butterworth, zero phase) in a
//       1.5 ms window on the seam vs the louder of the same window at A and at B
//       in the source; step_ratio = sample jump across the seam vs the largest
//       jump the song itself makes within 20 ms of A and B. CLICK if
//       hf_excess_dB > 3 or step_ratio > 1.5.
//     Speed != 1.0: peak 8 kHz+ short-time energy in a window around each seam
//       vs the same window around A and around B in an unlooped render at the
//       same speed (the stretcher's own sound cancels out). CLICK if > 3 dB.
//   Hard-splice renders (--loop-xfade 0) are included as detector validation:
//   the detector must flag them, otherwise the check fails.
#include "app/AppContext.h"
#include "app/Log.h"
#include "audio/AudioDecoder.h"
#include "audio/PlaybackEngine.h"
#include "loop/LoopControls.h"
#include "loop/LoopRangePanel.h"
#include "loop/LoopSidePanel.h"
#include "waveform/WaveformPanel.h"

#include <wx/filename.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <thread>
#include <chrono>
#include <sstream>
#include <string>
#include <vector>

namespace rm {
namespace {

constexpr double kPi = 3.14159265358979323846;

// ---------------------------------------------------------------------------
// DSP helpers on interleaved stereo float buffers
// ---------------------------------------------------------------------------
struct Buf {
    const float* x;
    int64_t n;   // frames
    float at(int64_t i, int ch) const { return (i >= 0 && i < n) ? x[i * kChannels + ch] : 0.0f; }
};

struct Biquad {
    double b0, b1, b2, a1, a2;
};

Biquad HighPass(double fc, double q)
{
    const double K = std::tan(kPi * fc / kEngineSampleRate);
    const double norm = 1.0 / (1.0 + K / q + K * K);
    return {norm, -2.0 * norm, norm, 2.0 * (K * K - 1.0) * norm, (1.0 - K / q + K * K) * norm};
}

void RunBiquad(const Biquad& f, std::vector<double>& v)
{
    double z1 = 0, z2 = 0;
    for (double& s : v) {
        const double y = f.b0 * s + z1;
        z1 = f.b1 * s - f.a1 * y + z2;
        z2 = f.b2 * s - f.a2 * y;
        s = y;
    }
}

// Zero-phase 4th-order Butterworth 8 kHz high-pass of channel ch over [c-r, c+r).
std::vector<double> Hp8k(const Buf& b, int64_t c, int64_t r, int ch)
{
    static const Biquad s1 = HighPass(8000.0, 0.54119610), s2 = HighPass(8000.0, 1.30656296);
    std::vector<double> v(size_t(2 * r));
    for (int64_t i = 0; i < 2 * r; ++i) v[size_t(i)] = b.at(c - r + i, ch);
    for (int pass = 0; pass < 2; ++pass) {
        RunBiquad(s1, v);
        RunBiquad(s2, v);
        std::reverse(v.begin(), v.end());
    }
    return v;
}

double HfEnergy(const Buf& b, int64_t c, int64_t h = 32)
{
    double e = 1e-15;
    const int64_t r = 2048;
    for (int ch = 0; ch < kChannels; ++ch) {
        const auto v = Hp8k(b, c, r, ch);
        for (int64_t i = r - h; i < r + h; ++i) e += v[size_t(i)] * v[size_t(i)];
    }
    return e;
}

// Peak short-time (1.5 ms) HF energy within [c0, c1).
double HfPeak(const Buf& b, int64_t c0, int64_t c1)
{
    const int64_t mid = (c0 + c1) / 2, r = (c1 - c0) / 2 + 2048;
    double best = 1e-15;
    std::vector<double> e(size_t(2 * r), 0.0);
    for (int ch = 0; ch < kChannels; ++ch) {
        const auto v = Hp8k(b, mid, r, ch);
        for (size_t i = 0; i < v.size(); ++i) e[i] += v[i] * v[i];
    }
    const int64_t w = 66;   // 1.5 ms
    double run = 0;
    const int64_t lo = r - (mid - c0), hi = r + (c1 - mid);
    for (int64_t i = lo; i < lo + w; ++i) run += e[size_t(i)];
    for (int64_t i = lo + w; i < hi; ++i) {
        best = std::max(best, run);
        run += e[size_t(i)] - e[size_t(i - w)];
    }
    return best;
}

double StepLsb(const Buf& b, int64_t s)
{
    double m = 0;
    for (int ch = 0; ch < kChannels; ++ch) m = std::max(m, double(std::abs(b.at(s, ch) - b.at(s - 1, ch))));
    return m * 32768.0;
}

double NaturalStep(const Buf& b, int64_t c, int64_t r = 882)
{
    double m = 0;
    for (int64_t i = c - r + 1; i < c + r; ++i) m = std::max(m, StepLsb(b, i));
    return m;
}

// Lag d in [-D, D] minimizing the squared difference between y[p..p+n) and
// src[q+d..q+d+n) (mono sum). 0 when they already match.
int64_t BestLag(const Buf& y, int64_t p, const Buf& src, int64_t q, int64_t n = 4096, int64_t D = 2000)
{
    auto ssd = [&](int64_t d, double cap) {
        double s = 0;
        for (int64_t i = 0; i < n; ++i) {
            const double e = (double(y.at(p + i, 0)) + y.at(p + i, 1)) - (double(src.at(q + d + i, 0)) + src.at(q + d + i, 1));
            s += e * e;
            if (s > cap) break;
        }
        return s;
    };
    double best = ssd(0, 1e300);
    if (best < n * 1e-9) return 0;
    int64_t bestD = 0;
    for (int64_t d = -D; d <= D; ++d) {
        if (d == 0) continue;
        const double s = ssd(d, best);
        if (s < best) { best = s; bestD = d; }
    }
    return bestD;
}

// Energy-envelope version (16-sample blocks) for stretched audio, whose
// waveform phase differs from pass to pass but whose envelope repeats.
int64_t BestEnvLag(const Buf& y, int64_t p0, int64_t p1, int64_t n, int64_t D)
{
    const int64_t h = 16, nb = n / h, db = D / h;
    auto env = [&](int64_t p, int64_t count) {
        std::vector<double> e(static_cast<size_t>(count));
        for (int64_t k = 0; k < count; ++k) {
            double s = 0;
            for (int64_t i = 0; i < h; ++i) {
                const double v = double(y.at(p + k * h + i, 0)) + y.at(p + k * h + i, 1);
                s += v * v;
            }
            e[size_t(k)] = std::sqrt(s);
        }
        return e;
    };
    const auto ea = env(p0, nb);
    const auto eb = env(p1 - db * h, nb + 2 * db);
    double best = -2;
    int64_t bestD = 0;
    for (int64_t d = 0; d <= 2 * db; ++d) {
        double sxy = 0, sxx = 0, syy = 0, ma = 0, mb = 0;
        for (int64_t i = 0; i < nb; ++i) { ma += ea[size_t(i)]; mb += eb[size_t(i + d)]; }
        ma /= double(nb); mb /= double(nb);
        for (int64_t i = 0; i < nb; ++i) {
            const double x = ea[size_t(i)] - ma, z = eb[size_t(i + d)] - mb;
            sxy += x * z; sxx += x * x; syy += z * z;
        }
        const double c = sxy / std::sqrt(sxx * syy + 1e-30);
        if (c > best) { best = c; bestD = d - db; }
    }
    return bestD * h;
}

std::string Num(double v, int prec = 3)
{
    if (!std::isfinite(v)) return "null";
    char b[64];
    std::snprintf(b, sizeof b, "%.*f", prec, v);
    return b;
}

std::string Esc(const std::string& s)
{
    std::string o;
    for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; }
    return o;
}

// ---------------------------------------------------------------------------
// Analysis of one loop render
// ---------------------------------------------------------------------------
struct Analysis {
    int64_t A = 0, B = 0;          // expected (typed) range
    double speed = 1.0;
    int xfade = 0;
    int passes = 0;
    std::vector<int64_t> startErr, endErr, periodErr;
    int64_t bitDiff = -1, bitChecked = 0;
    int wraps = 0;
    int64_t wrapFromErr = 0, wrapToErr = 0;
    struct Seam { int64_t frame; double hfExcess, stepRatio, stepLsb; bool click; };
    std::vector<Seam> seams;
    double ctrlHfP99 = NAN, ctrlHfMax = NAN;
    int clicks = 0;
    std::string json() const
    {
        std::ostringstream j;
        auto arr = [&](const std::vector<int64_t>& v) {
            std::string s = "[";
            for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + std::to_string(v[i]);
            return s + "]";
        };
        j << "{\"expectedA\": " << A << ", \"expectedB\": " << B << ", \"speed\": " << Num(speed) << ", \"crossfadeFrames\": " << xfade
          << ", \"passesRendered\": " << passes << ", \"wraps\": " << wraps << ", \"wrapFromErrMax\": " << wrapFromErr
          << ", \"wrapToErrMax\": " << wrapToErr << ", \"passStartErr\": " << arr(startErr) << ", \"passEndErr\": " << arr(endErr)
          << ", \"outputPeriodErr\": " << arr(periodErr) << ", \"bitExactDiffering\": " << bitDiff << ", \"bitExactChecked\": " << bitChecked
          << ", \"controlHfExcessP99_dB\": " << Num(ctrlHfP99) << ", \"controlHfExcessMax_dB\": " << Num(ctrlHfMax) << ", \"clicks\": " << clicks
          << ", \"seams\": [";
        for (size_t i = 0; i < seams.size(); ++i)
            j << (i ? ", " : "") << "{\"frame\": " << seams[i].frame << ", \"hfExcess_dB\": " << Num(seams[i].hfExcess, 2)
              << ", \"stepRatio\": " << Num(seams[i].stepRatio, 3) << ", \"stepLSB\": " << Num(seams[i].stepLsb, 1)
              << ", \"click\": " << (seams[i].click ? "true" : "false") << "}";
        j << "]}";
        return j.str();
    }
    int64_t maxAbs(const std::vector<int64_t>& v) const
    {
        int64_t m = 0;
        for (auto x : v) m = std::max(m, std::llabs(x));
        return m;
    }
    double maxExcess() const
    {
        double m = -1e9;
        for (auto& s : seams) m = std::max(m, s.hfExcess);
        return m;
    }
    double maxStep() const
    {
        double m = 0;
        for (auto& s : seams) m = std::max(m, s.stepRatio);
        return m;
    }
};

// Render `frames` output frames from `from` with the loop on/off, through the
// engine's offline path (= --render-wav).
std::vector<float> Render(LoopControls& L, int64_t from, int64_t frames, bool loopOn)
{
    auto& engine = AppContext::Get().engine();
    auto ctrl = L.controller();
    const bool was = ctrl->enabled();
    ctrl->setEnabled(loopOn);
    ctrl->resetPasses();
    ctrl->clearWraps();
    // Like a fresh --render-wav run: the stretcher treats callbacks less than
    // 40 ms apart as live playback (a seek then re-primes with a short gap), so
    // let it see a cold start.
    std::this_thread::sleep_for(std::chrono::milliseconds(80));
    engine.seek(from);
    auto out = engine.renderOffline(frames);
    ctrl->setEnabled(was);
    return out;
}

// Analyze rendered loop audio `y` (starting at A, `passes` passes).
Analysis Analyze(LoopControls& L, const Buf& y, int64_t A, int64_t B, double speed, const std::vector<ABLoopController::Wrap>& wraps)
{
    Analysis R;
    R.A = A;
    R.B = B;
    R.speed = speed;
    const AudioDataPtr track = AppContext::Get().track();
    const Buf src{track->samples.data(), track->frames()};
    const int64_t Lt = B - A;
    R.xfade = int(std::min<int64_t>(L.controller()->crossfadeFrames(), Lt / 2));
    const int64_t X = R.xfade;
    R.wraps = int(wraps.size());
    for (auto& w : wraps) {
        R.wrapFromErr = std::max(R.wrapFromErr, std::llabs(w.from - B));
        R.wrapToErr = std::max(R.wrapToErr, std::llabs(w.to - A));
    }

    if (std::abs(speed - 1.0) < 1e-9) {
        R.passes = int(y.n / Lt);
        for (int k = 0; k < R.passes; ++k) {
            R.startErr.push_back(BestLag(y, k * Lt + 256, src, A + 256));
            const int64_t n = 4096;
            const int64_t pe = (k + 1) * Lt - X - 64 - n;
            if (pe > k * Lt + 256 && pe + n <= y.n) R.endErr.push_back(BestLag(y, pe, src, B - X - 64 - n));
        }
        // bit-exactness outside the head fade and the pre-seam crossfade
        int64_t diff = 0, checked = 0;
        for (int k = 0; k < R.passes; ++k)
            for (int64_t i = 128; i < Lt - X - 1; ++i)
                for (int ch = 0; ch < kChannels; ++ch) {
                    const long long got = std::llround(double(y.at(k * Lt + i, ch)) * 32768.0);
                    const long long want = std::lrint(src.at(A + i, ch) * 32767.0f);
                    ++checked;
                    if (std::llabs(got - want) > 1) ++diff;
                }
        R.bitDiff = diff;
        R.bitChecked = checked;
        // seams
        const int64_t off = R.startErr.empty() ? 0 : -R.startErr[0];
        const double nat = std::max({NaturalStep(src, A), NaturalStep(src, B), 1.0});
        const double hfNat = std::max(HfEnergy(src, A), HfEnergy(src, B));
        for (int k = 1; k <= R.passes; ++k) {
            const int64_t s = k * Lt + off;
            if (s + 4500 >= y.n) break;
            Analysis::Seam sm;
            sm.frame = s;
            sm.stepLsb = StepLsb(y, s);
            sm.stepRatio = sm.stepLsb / nat;
            sm.hfExcess = 10.0 * std::log10(HfEnergy(y, s) / hfNat);
            sm.click = sm.hfExcess > 3.0 || sm.stepRatio > 1.5;
            R.clicks += sm.click;
            R.seams.push_back(sm);
        }
        // controls: random interior positions vs the same musical position in the source
        std::mt19937 rng(1);
        std::vector<double> ctl;
        for (int t = 0; t < 2000 && ctl.size() < 120; ++t) {
            const int64_t p = 5000 + int64_t(rng() % uint64_t(std::max<int64_t>(1, y.n - 10000)));
            const int64_t o = p % Lt;
            if (o < 5000 || o > Lt - 5000) continue;
            ctl.push_back(10.0 * std::log10(HfEnergy(y, p) / HfEnergy(src, A + o)));
        }
        if (!ctl.empty()) {
            std::sort(ctl.begin(), ctl.end());
            R.ctrlHfP99 = ctl[std::min(ctl.size() - 1, size_t(ctl.size() * 0.99))];
            R.ctrlHfMax = ctl.back();
        }
    } else {
        const double Lout = double(Lt) / speed;
        R.passes = int(double(y.n) / Lout);
        const int64_t n = int64_t(Lout * 0.6);
        const int64_t p0 = int64_t(Lout * 0.2);
        for (int k = 1; k < R.passes; ++k) {
            const int64_t p1 = p0 + int64_t(std::llround(k * Lout));
            if (p1 + n + 2100 > y.n) break;
            R.periodErr.push_back(BestEnvLag(y, p0, p1, n, 2048));
        }
        // Seams vs the natural song at the same speed: one unlooped render from
        // 1 s before A to 1 s past B. A cold-started render is primed so output
        // frame 0 is exactly the first source frame (RubberBandStretch::prime),
        // so source frame p is heard at output (p - from) / speed; the +-15 ms
        // window allows for the stretcher's hop jitter.
        const int64_t w0 = -kEngineSampleRate * 15 / 1000, w1 = kEngineSampleRate * 15 / 1000;
        const int64_t from = std::max<int64_t>(0, A - kEngineSampleRate);
        const auto natOut = Render(L, from, int64_t(double(B - from) / speed) + 2 * kEngineSampleRate, false);
        const Buf nat{natOut.data(), int64_t(natOut.size() / kChannels)};
        auto natAt = [&](int64_t srcFrame) {
            const int64_t c = int64_t(double(srcFrame - from) / speed);
            return HfPeak(nat, c + w0, c + w1);
        };
        const double hfNat = std::max(natAt(A), natAt(B));
        for (int k = 1; k <= R.passes; ++k) {
            const int64_t c = int64_t(std::llround(k * Lout));
            if (c + w1 + 4500 >= y.n) break;
            Analysis::Seam sm;
            sm.frame = c;
            sm.hfExcess = 10.0 * std::log10(HfPeak(y, c + w0, c + w1) / hfNat);
            sm.stepLsb = NAN;
            sm.stepRatio = NAN;
            sm.click = sm.hfExcess > 3.0;
            R.clicks += sm.click;
            R.seams.push_back(sm);
        }
        // Controls: the same measure at random non-seam positions of the looped
        // render vs the same musical position in the unlooped render. Shows how
        // much two renders of the same music differ at this speed by themselves.
        std::mt19937 rng(1);
        std::vector<double> ctl;
        for (int t = 0; t < 4000 && ctl.size() < 120; ++t) {
            const int64_t p = 5000 + int64_t(rng() % uint64_t(std::max<int64_t>(1, y.n - 10000)));
            const int64_t k = int64_t(double(p) / Lout);
            const double o = (double(p) - k * Lout) * speed;    // source offset from A
            if (o < 0.15 * kEngineSampleRate || o > double(Lt) - 0.15 * kEngineSampleRate) continue;
            const double hy = HfPeak(y, p + w0, p + w1), hn = natAt(A + int64_t(o));
            ctl.push_back(10.0 * std::log10(hy / hn));
        }
        if (!ctl.empty()) {
            std::sort(ctl.begin(), ctl.end());
            R.ctrlHfP99 = ctl[std::min(ctl.size() - 1, size_t(ctl.size() * 0.99))];
            R.ctrlHfMax = ctl.back();
        }
    }
    return R;
}

struct Case {
    std::string name;
    std::vector<std::pair<std::string, std::string>> typed;   // "start.time" -> "1:04.700"
    double speed = 1.0;
    double xfadeMs = -1;        // <0: default
    bool validation = false;    // hard splice: the detector must flag it
    bool zeroCross = false;
    int section = -1;           // >=0: type into this section's editors, then loop it
};

} // namespace

// Exposed to LoopCli.cpp
bool TypeLoopField(LoopControls& L, const std::string& key, const std::string& value, std::string& err)
{
    const auto dot = key.find('.');
    auto e = ParseRangeEdge(key.substr(0, dot));
    auto u = dot == std::string::npos ? std::optional<RangeUnit>(RangeUnit::Time) : ParseRangeUnit(key.substr(dot + 1));
    if (!e || !u) { err = "unknown field '" + key + "' (use start|end|length . time|bars|samples)"; return false; }
    return L.rangePanel()->typeInto(*e, *u, wxString::FromUTF8(value), &err);
}

bool TypeSectionField(LoopControls& L, int section, const std::string& edge, const std::string& value, std::string& err)
{
    auto e = ParseRangeEdge(edge);
    if (!e || *e == RangeEdge::Length) { err = "section field must be start or end, got '" + edge + "'"; return false; }
    return L.sidePanelImpl()->typeSection(section, *e, wxString::FromUTF8(value), &err);
}

std::string AnalyzeCurrentLoopWav(LoopControls& L, const std::string& wav, bool& ok)
{
    ok = false;
    DecodeResult d = DecodeAudioFile(wav);
    if (!d.audio) return "cannot decode " + wav + ": " + d.error;
    const Buf y{d.audio->samples.data(), d.audio->frames()};
    const double speed = AppContext::Get().engine().speed();
    // Wraps are not known for an external file; the analysis is audio-only.
    Analysis R = Analyze(L, y, L.loopA(), L.loopB(), speed, {});
    ok = true;
    Log("loop-analyze: %s A=%lld B=%lld speed %.3f passes %d start err max %lld, end err max %lld, period err max %lld, "
        "bit-exact differing %lld/%lld, seams %zu, clicks %d, max hf excess %.2f dB, max step ratio %.3f",
        wav.c_str(), (long long)R.A, (long long)R.B, speed, R.passes, (long long)R.maxAbs(R.startErr), (long long)R.maxAbs(R.endErr),
        (long long)R.maxAbs(R.periodErr), (long long)R.bitDiff, (long long)R.bitChecked, R.seams.size(), R.clicks, R.maxExcess(), R.maxStep());
    return R.json();
}

int RunLoopRangeCheck(LoopControls& L, const std::string& dir)
{
    auto& engine = AppContext::Get().engine();
    L.waitForAnalysis();
    const AudioDataPtr track = AppContext::Get().track();
    if (!track || track->frames() < kEngineSampleRate * 150) { Log("range-check FAIL: needs a song of at least 2:30"); return 1; }
    wxFileName::Mkdir(wxString::FromUTF8(dir), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    const auto& bars = L.bars();
    const auto& beats = L.beats();
    if (bars.size() < 60 || beats.size() < 240) { Log("range-check FAIL: no bar grid"); return 1; }
    const double sr = kEngineSampleRate;
    auto tsec = [&](long double s) { return int64_t(std::llroundl(s * sr)); };
    // Independent expectation for bar.beat.tick: interpolate on the beat list directly.
    auto beatIdx = [&](int64_t f) { return int64_t(std::lower_bound(beats.begin(), beats.end(), f) - beats.begin()); };
    auto atBeat = [&](int64_t j, double frac) { return beats[size_t(j)] + int64_t(std::llround(frac * double(beats[size_t(j + 1)] - beats[size_t(j)]))); };
    const int bpb = L.analysis().beatsPerBar;
    const int64_t jb41 = beatIdx(bars[40]);
    const int64_t a3 = atBeat(jb41 + 1, 0.5);                                // 41.2.480
    const double len3 = 2.0 * bpb + 1 + 240.0 / 960.0;                          // 2.1.240
    const double e3 = double(jb41) + 1.5 + len3;
    const int64_t b3 = atBeat(int64_t(std::floor(e3)), e3 - std::floor(e3));

    std::vector<Case> cases = {
        {"time", {{"start.time", "1:04.700"}, {"end.time", "1:15.200"}}, 1.0},
        {"bars", {{"start.bars", "33"}, {"end.bars", "37"}}, 1.0},
        {"bars_ticks_075", {{"start.bars", "41.2.480"}, {"length.bars", "2.1.240"}}, 0.75},
        {"samples_050", {{"start.samples", "1817640"}, {"end.samples", "2037421"}}, 0.5},
        {"time_length", {{"start.time", "2:01.150"}, {"length.time", "0:03.333"}}, 1.0},
        {"section_edit", {{"start", "1:30.250"}, {"end", "b52.3"}}, 1.0, -1, false, false, 1},
        {"zero_cross", {{"start.time", "1:04.700"}, {"end.time", "1:15.200"}}, 1.0, -1, false, true},
        {"hardsplice", {{"start.time", "1:04.700"}, {"end.time", "1:15.200"}}, 1.0, 0, true},
        {"time_050", {{"start.time", "1:12.000"}, {"end.time", "1:15.200"}}, 0.5},
        {"hardsplice_050", {{"start.time", "1:12.000"}, {"end.time", "1:15.200"}}, 0.5, 0, true},
        {"bars_125", {{"start.bars", "57"}, {"end.bars", "59"}}, 1.25},
    };
    const int64_t jb52 = beatIdx(bars[51]);
    std::vector<std::pair<int64_t, int64_t>> expected = {
        {tsec(64.7L), tsec(75.2L)},
        {bars[32], bars[36]},
        {a3, b3},
        {1817640, 2037421},
        {tsec(121.15L), tsec(121.15L) + tsec(3.333L)},
        {tsec(90.25L), beats[size_t(jb52 + 2)]},
        {tsec(64.7L), tsec(75.2L)},
        {tsec(64.7L), tsec(75.2L)},
        {tsec(72.0L), tsec(75.2L)},
        {tsec(72.0L), tsec(75.2L)},
        {bars[56], bars[58]},
    };

    const double defaultXfadeMs = ABLoopController::kDefaultCrossfadeMs;
    std::ostringstream js;
    js << "{\n  \"song\": \"" << Esc(AppContext::Get().trackPath()) << "\",\n  \"sampleRate\": " << kEngineSampleRate
       << ",\n  \"bpm\": " << Num(L.analysis().bpm, 2) << ",\n  \"cases\": [\n";
    int fails = 0;
    Log("range-check: %-15s %-30s %6s %9s %9s %7s %7s %7s %8s %6s %8s %8s %s", "case", "typed", "speed", "stateErrA", "stateErrB", "wrapErr",
        "startE", "endE", "periodE", "clicks", "maxHFdB", "maxStep", "verdict");
    for (size_t ci = 0; ci < cases.size(); ++ci) {
        const Case& c = cases[ci];
        L.setZeroCross(c.zeroCross);
        L.setCrossfadeMs(c.xfadeMs < 0 ? defaultXfadeMs : c.xfadeMs);
        std::string typed, err;
        bool typedOk = true;
        int target = -1;
        if (c.section >= 0) {
            if (int(L.sections().size()) <= c.section) L.addSection("Riff", tsec(80.0L), tsec(85.0L));
            target = c.section;
        }
        for (auto& [k, v] : c.typed) {
            typed += (typed.empty() ? "" : " ") + k + "=" + v;
            bool ok;
            if (target >= 0) {
                ok = TypeSectionField(L, target, k, v, err);
                target = L.lastEditedSection();
            } else {
                ok = TypeLoopField(L, k, v, err);
            }
            if (!ok) { typedOk = false; Log("range-check FAIL %s: typing %s=%s: %s", c.name.c_str(), k.c_str(), v.c_str(), err.c_str()); }
        }
        if (target >= 0) L.loopSection(target, true);
        if (!typedOk) { ++fails; continue; }
        const int64_t ea = expected[ci].first, eb = expected[ci].second;
        const int64_t A = L.loopA(), B = L.loopB();
        const int64_t errA = A - ea, errB = B - eb;
        double zcA = 0, zcB = 0;
        if (c.zeroCross) {
            auto mid = [&](int64_t f) { return std::abs(track->samples[size_t(f) * 2] + track->samples[size_t(f) * 2 + 1]) * 0.5; };
            zcA = mid(A);
            zcB = mid(B);
        }
        // render 4 passes (plus 0.2 s) exactly like --render-wav does
        engine.setSpeed(c.speed);
        const int64_t frames = int64_t(std::ceil(4.0 * double(B - A) / c.speed)) + kEngineSampleRate / 5;
        auto out = Render(L, A, frames, true);
        const auto wraps = L.controller()->wraps();
        const std::string wav = dir + "/range_" + c.name + ".wav";
        if (!WriteWavFile(wav, out.data(), int64_t(out.size() / kChannels))) { Log("range-check FAIL: cannot write %s", wav.c_str()); ++fails; continue; }
        DecodeResult d = DecodeAudioFile(wav);
        if (!d.audio) { Log("range-check FAIL: cannot decode %s", wav.c_str()); ++fails; continue; }
        const Buf y{d.audio->samples.data(), d.audio->frames()};
        // zero-cross case: the analysis expects the edges the app chose (typed value moved to a crossing)
        Analysis R = Analyze(L, y, c.zeroCross ? A : ea, c.zeroCross ? B : eb, c.speed, wraps);
        engine.setSpeed(1.0);

        bool pass;
        const bool exact = (c.zeroCross ? (std::llabs(errA) <= 441 && std::llabs(errB) <= 441) : (errA == 0 && errB == 0)) &&
                           R.wrapFromErr == 0 && R.wrapToErr == 0 && R.wraps >= 3;
        const bool audioExact = std::abs(c.speed - 1.0) > 1e-9 || (R.maxAbs(R.startErr) == 0 && R.maxAbs(R.endErr) == 0 && R.bitDiff == 0);
        if (c.validation) pass = exact && R.clicks > 0;          // detector must fire on a hard splice
        else pass = exact && audioExact && R.clicks == 0 && (std::abs(c.speed - 1.0) < 1e-9 || R.maxAbs(R.periodErr) <= 1024);
        if (!pass) ++fails;
        Log("range-check: %-15s %-30s %6.2f %9lld %9lld %7lld %7lld %7lld %8lld %6d %8.2f %8s %s", c.name.c_str(), typed.substr(0, 30).c_str(),
            c.speed, (long long)errA, (long long)errB, (long long)std::max(R.wrapFromErr, R.wrapToErr), (long long)R.maxAbs(R.startErr),
            (long long)R.maxAbs(R.endErr), (long long)R.maxAbs(R.periodErr), R.clicks, R.maxExcess(),
            std::abs(c.speed - 1.0) < 1e-9 ? Num(R.maxStep(), 3).c_str() : "-",
            pass ? (c.validation ? "PASS (detector fires on hard splice)" : "PASS") : "FAIL");
        js << "    {\"name\": \"" << c.name << "\", \"typed\": \"" << Esc(typed) << "\", \"target\": \"" << (c.section >= 0 ? "section" : "loop")
           << "\", \"validationHardSplice\": " << (c.validation ? "true" : "false") << ", \"zeroCross\": " << (c.zeroCross ? "true" : "false")
           << ", \"expectedA\": " << ea << ", \"expectedB\": " << eb << ", \"stateA\": " << A << ", \"stateB\": " << B
           << ", \"stateErrA\": " << errA << ", \"stateErrB\": " << errB;
        if (c.zeroCross) js << ", \"edgeAbsSampleA\": " << Num(zcA, 6) << ", \"edgeAbsSampleB\": " << Num(zcB, 6);
        js << ", \"fields\": {\"time\": [\"" << L.rangePanel()->fieldText(RangeEdge::Start, RangeUnit::Time).utf8_string() << "\", \""
           << L.rangePanel()->fieldText(RangeEdge::End, RangeUnit::Time).utf8_string() << "\", \""
           << L.rangePanel()->fieldText(RangeEdge::Length, RangeUnit::Time).utf8_string() << "\"], \"bars\": [\""
           << L.rangePanel()->fieldText(RangeEdge::Start, RangeUnit::Bars).utf8_string() << "\", \""
           << L.rangePanel()->fieldText(RangeEdge::End, RangeUnit::Bars).utf8_string() << "\", \""
           << L.rangePanel()->fieldText(RangeEdge::Length, RangeUnit::Bars).utf8_string() << "\"], \"samples\": [\""
           << L.rangePanel()->fieldText(RangeEdge::Start, RangeUnit::Samples).utf8_string() << "\", \""
           << L.rangePanel()->fieldText(RangeEdge::End, RangeUnit::Samples).utf8_string() << "\", \""
           << L.rangePanel()->fieldText(RangeEdge::Length, RangeUnit::Samples).utf8_string() << "\"]}"
           << ", \"wav\": \"" << Esc(wav) << "\", \"pass\": " << (pass ? "true" : "false") << ", \"render\": " << R.json() << "}"
           << (ci + 1 < cases.size() ? ",\n" : "\n");
    }
    js << "  ],\n";

    // Keyboard nudges inside the fields (synthesized key events into the real text controls).
    L.setZeroCross(false);
    L.setCrossfadeMs(defaultXfadeMs);
    std::string err;
    TypeLoopField(L, "start.time", "1:04.700", err);
    TypeLoopField(L, "end.time", "1:15.200", err);
    struct Nudge { const char* what; int64_t got, want; };
    std::vector<Nudge> nudges;
    auto* P = L.rangePanel();
    L.setNudgeStep(LoopControls::NudgeStep::Ms1);
    P->keyInto(RangeEdge::Start, RangeUnit::Time, WXK_UP);
    nudges.push_back({"Up in Start (step 1 ms): 1:04.700 -> 1:04.701", L.loopA(), tsec(64.701L)});
    L.setNudgeStep(LoopControls::NudgeStep::Ms10);
    P->keyInto(RangeEdge::Start, RangeUnit::Time, WXK_DOWN);
    nudges.push_back({"Down in Start (step 10 ms): -> 1:04.691", L.loopA(), tsec(64.691L)});
    P->keyInto(RangeEdge::Start, RangeUnit::Samples, WXK_UP, false, true);
    nudges.push_back({"Alt+Up in Start: +1 sample", L.loopA(), tsec(64.691L) + 1});
    TypeLoopField(L, "start.bars", "33", err);
    TypeLoopField(L, "end.bars", "35", err);
    L.setNudgeStep(LoopControls::NudgeStep::Beat);
    P->keyInto(RangeEdge::End, RangeUnit::Bars, WXK_UP);
    nudges.push_back({"Up in End (step beat): 35.1 -> 35.2", L.loopB(), beats[size_t(beatIdx(bars[34]) + 1)]});
    P->keyInto(RangeEdge::End, RangeUnit::Bars, WXK_UP, true);
    nudges.push_back({"Shift+Up in End: +1 bar -> 36.2", L.loopB(), beats[size_t(beatIdx(bars[34]) + 1 + bpb)]});
    P->keyInto(RangeEdge::Length, RangeUnit::Bars, WXK_PAGEDOWN);
    nudges.push_back({"PgDn in Length: -1 bar -> 35.2", L.loopB(), beats[size_t(beatIdx(bars[34]) + 1)]});
    L.setNudgeStep(LoopControls::NudgeStep::Ms10);
    js << "  \"nudges\": [\n";
    for (size_t i = 0; i < nudges.size(); ++i) {
        const bool ok = nudges[i].got == nudges[i].want;
        if (!ok) ++fails;
        Log("range-check: nudge %-48s got %lld want %lld %s", nudges[i].what, (long long)nudges[i].got, (long long)nudges[i].want, ok ? "PASS" : "FAIL");
        js << "    {\"what\": \"" << nudges[i].what << "\", \"got\": " << nudges[i].got << ", \"want\": " << nudges[i].want
           << ", \"pass\": " << (ok ? "true" : "false") << "}" << (i + 1 < nudges.size() ? ",\n" : "\n");
    }
    // Live update while dragging: grab the loop end on the waveform with
    // synthesized mouse events and read the End fields between motion events
    // (before the button is released).
    {
        WaveformPanel* w = L.waveform();
        w->setView(L.loopA() - 2 * kEngineSampleRate, L.loopB() + 2 * kEngineSampleRate);
        const wxRect wa = w->waveArea();
        const int y0 = wa.y + wa.height / 2;
        auto mouse = [&](wxEventType t, int x) {
            wxMouseEvent e(t);
            e.m_x = x;
            e.m_y = y0;
            e.SetEventObject(w);
            w->GetEventHandler()->ProcessEvent(e);
        };
        const int64_t b0 = L.loopB();
        const int x0 = w->frameToX(b0);
        bool live = true;
        int steps = 0;
        mouse(wxEVT_LEFT_DOWN, x0);
        for (int dx : {25, 60, 95}) {
            mouse(wxEVT_MOTION, x0 + dx);
            const wxString t = P->fieldText(RangeEdge::End, RangeUnit::Time), s = P->fieldText(RangeEdge::End, RangeUnit::Samples);
            const bool ok = L.loopB() != b0 && t == wxString(FormatTime(L.loopB())) && s == wxString(FormatSamples(L.loopB()));
            Log("range-check: drag end +%d px -> B=%lld, fields show %s / %s %s", dx, (long long)L.loopB(), t.utf8_str().data(),
                s.utf8_str().data(), ok ? "PASS" : "FAIL");
            live = live && ok;
            ++steps;
        }
        mouse(wxEVT_LEFT_UP, x0 + 95);
        if (!live) ++fails;
        js << "  ],\n  \"liveDragFieldsUpdate\": " << (live ? "true" : "false") << ",\n  \"dragSteps\": " << steps;
    }
    // Parser rejects junk without touching the loop.
    const int64_t keepA = L.loopA();
    const bool rejected = !TypeLoopField(L, "start.time", "1:6x.2", err) && L.loopA() == keepA;
    if (!rejected) ++fails;
    Log("range-check: invalid text '1:6x.2' rejected (%s), loop unchanged: %s", err.c_str(), rejected ? "PASS" : "FAIL");
    js << ",\n  \"invalidRejected\": " << (rejected ? "true" : "false") << ",\n  \"fails\": " << fails << "\n}\n";

    const std::string jp = dir + "/range_check.json";
    if (FILE* f = std::fopen(jp.c_str(), "wb")) {
        const std::string s = js.str();
        std::fwrite(s.data(), 1, s.size(), f);
        std::fclose(f);
    }
    Log("range-check: %s -> %s", fails ? "FAIL" : "ALL PASS", jp.c_str());
    return fails;
}

} // namespace rm
