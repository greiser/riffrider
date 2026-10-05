#include "isolate/SoloFit.h"

#include "app/Log.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Separator.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr int kLowMidi = 31;          // G1 (49 Hz): lowest handle the fit uses
constexpr int kHighMidi = 119;        // B8 (7.9 kHz)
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

FitResult FitFromSpectra(const FitSpectra& s, const Params& p, double toleranceDb)
{
    FitResult r;
    constexpr int B = IsolateFilter::kBins, N = IsolateFilter::kN;
    double gTot = 0, rTot = 0;
    for (int b = 1; b < B; ++b) { gTot += s.guitar[size_t(b)]; rTot += s.rest[size_t(b)]; }
    if (!s.hasGuitar || gTot <= 1e-12 || rTot <= 1e-12) return r;
    const double g = OutsideGain(p.amountDb, p.mute), g2 = g * g;
    const double grrIn = Db(gTot / rTot);
    // reach of the mask beyond the handles (octaves): half an edge, plus the Fuller tone skirt
    const double reach = p.edgeOct / 2.0 + (p.fuller ? kFullerOct + kFullerEdgeOct / 2.0 : 0.0) + 0.01;
    std::vector<double> hz(B);
    for (int b = 0; b < B; ++b) hz[size_t(b)] = b * s.sampleRate / N;
    struct Cand { int lo, hi; double gain, keep; };
    std::vector<Cand> cands;
    cands.reserve(size_t(kHighMidi - kLowMidi + 1) * (kMaxWidth + 1));
    for (int lo = kLowMidi; lo <= kHighMidi; ++lo) {
        for (int hi = lo; hi <= std::min(kHighMidi, lo + kMaxWidth); ++hi) {
            const double lHz = NoteHz(lo), hHz = NoteHz(hi);
            const double fa = lHz * std::exp2(-reach), fb = hHz * std::exp2(reach);
            const int b0 = std::max(1, int(std::floor(fa * N / s.sampleRate))), b1 = std::min(B - 1, int(std::ceil(fb * N / s.sampleRate)));
            double sg = g2 * gTot, sr = g2 * rTot;
            for (int b = b0; b <= b1; ++b) {
                const double h = g + (1.0 - g) * KeepWeight(hz[size_t(b)], lHz, hHz, p.edgeOct, p.fuller ? 1.0 : 0.0);
                const double d = h * h - g2;
                sg += d * s.guitar[size_t(b)];
                sr += d * s.rest[size_t(b)];
            }
            cands.push_back({lo, hi, Db(sg / std::max(sr, 1e-30)) - grrIn, Db(sg / gTot)});
        }
    }
    double best = -1e9;
    for (const auto& c : cands) best = std::max(best, c.gain);
    const Cand* pick = nullptr;
    for (const auto& c : cands)
        if (c.gain >= best - toleranceDb && (!pick || c.keep > pick->keep)) pick = &c;
    if (!pick) return r;
    r.ok = true;
    r.lowHz = NoteHz(pick->lo);
    r.highHz = NoteHz(pick->hi);
    r.estGainDb = pick->gain;
    r.estKeepDb = pick->keep;
    return r;
}

FitResult FitFromMixOnly(const AudioData& mix, int64_t a, int64_t b, const Params&)
{
    // No guitar estimate: the note band (E2 .. E7) whose level is the steadiest over the range
    // (highest 10th percentile of its level per frame: a sustained part rather than drums or a
    // voice that comes and goes), two semitones either side.
    FitResult r;
    constexpr int N = IsolateFilter::kN, H = IsolateFilter::kHop, B = IsolateFilter::kBins;
    const int64_t len = mix.frames();
    a = std::clamp<int64_t>(a, 0, len);
    b = std::clamp<int64_t>(b, a, len);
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

std::vector<LoopNote> FindLoopNotes(const float* x, int64_t frames, int64_t a, int64_t b)
{
    // Harmonic salience per note (8192-point frames, hop 4096): sum of the first five partials'
    // magnitudes (weights 0.8^k). Per frame the strongest note and any other within 6 dB of it
    // count as sounding, unless its own fundamental is missing (a sub-octave) or it is an overtone of
    // a stronger note of that frame; a note is listed when it sounds in at least 4 % of the frames.
    constexpr int N = 8192, H = 4096;
    std::vector<LoopNote> out;
    a = std::clamp<int64_t>(a, 0, frames);
    b = std::clamp<int64_t>(b, a, frames);
    if (b - a < N) return out;
    const Fft fft(N);
    const std::vector<float> win = HannWindow(N);
    std::vector<std::complex<float>> z(N);
    std::vector<double> mag(N / 2 + 1);
    const double binHz = double(kEngineSampleRate) / N;
    std::vector<int> count(kNoteHi - kNoteLo + 1, 0);
    std::vector<double> energy;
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
    if (fr.empty()) return out;
    double emax = 0;
    for (const auto& f : fr) emax = std::max(emax, f.e);
    int used = 0;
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
        std::sort(cand.begin(), cand.end(), [&](size_t x, size_t y) { return f.s[x] > f.s[y]; });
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
    for (size_t i = 0; i < count.size(); ++i) {
        const double share = used ? double(count[i]) / used : 0.0;
        if (share >= 0.04) out.push_back({int(i) + kNoteLo, share});
    }
    std::sort(out.begin(), out.end(), [](const LoopNote& x, const LoopNote& y) { return x.share > y.share; });
    if (out.size() > 16) out.resize(16);
    return out;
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

// ---------------------------------------------------------------------------
namespace {
// The guitar estimate of [wa, wb) of the mix with the separation network (first model of the
// Standard recipe, one pass, no overlap: one chunk). False with `err` when the model is missing.
bool SeparateGuitar(const AudioData& mix, int64_t wa, int64_t wb, std::vector<float>& guitar, std::atomic<double>& progress,
                    const std::atomic<bool>& cancel, const std::function<void(const std::string&)>& stage, std::string& err)
{
    if (!sep::Separator::Available()) { err = "the separation runtime is not available"; return false; }
    const sep::ModelSpec* spec = sep::FindModel("bs_roformer_sw");
    if (!spec) { err = "no separation model"; return false; }
    if (!sep::ModelStore::Ready(*spec)) {
        const std::string ck = sep::ModelStore::FindLocalCheckpoint(*spec);
        if (ck.empty()) { err = "the separation model is not on this computer yet (split a song into stems once)"; return false; }
        stage("Preparing the guitar finder (first use only)");
        if (!sep::ModelStore::Prepare(*spec, ck, [&](double f, const std::string&) { progress = 0.1 * f; }, cancel, err)) return false;
    }
    if (cancel) return false;
    stage("Loading the guitar finder");
    sep::SeparatorOptions opt;
    opt.overlap = 1;
    opt.passes = {0};
    sep::Separator s;
    if (!s.load(*spec, opt, err)) return false;
    if (cancel) return false;
    stage("Listening for the guitar");
    progress = 0.15;
    sep::SeparationResult res;
    if (!s.separate(mix.samples.data() + 2 * wa, wb - wa, res, [&](double f) { progress = 0.15 + 0.85 * f; }, cancel, err)) return false;
    for (size_t i = 0; i < res.stems.size(); ++i)
        if (res.stems[i] == "guitar") { guitar = std::move(res.audio[i]); return true; }
    err = "the model has no guitar stem";
    return false;
}
} // namespace

FitResult RunFit(const FitRequest& rq, std::atomic<double>& progress, const std::atomic<bool>& cancel,
                 const std::function<void(const std::string&)>& stage)
{
    const auto t0 = std::chrono::steady_clock::now();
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
    std::shared_ptr<FitSpectra> spectra;
    std::vector<LoopNote> notes;
    std::string source, detail;
    int64_t wa = a, wb = b;
    if (rq.guitar) {
        stage("Reading the guitar stem");
        spectra = std::make_shared<FitSpectra>(MeasureSpectra(mix, rq.guitar->samples.data(), rq.guitar->frames(), rq.guitarOffset, a, b));
        // notes of the stem over the range (on the stem's own timeline)
        notes = FindLoopNotes(rq.guitar->samples.data(), rq.guitar->frames(), a - rq.guitarOffset, b - rq.guitarOffset);
        source = "guitar stem";
    } else if (rq.allowFinder) {
        const sep::ModelSpec* spec = sep::FindModel("bs_roformer_sw");
        const int64_t chunk = spec ? spec->chunk : 588800;
        const int64_t mid = (a + b) / 2;
        wa = std::clamp<int64_t>(mid - chunk / 2, 0, std::max<int64_t>(0, len - chunk));
        wb = std::min(len, wa + chunk);
        std::vector<float> guitar;
        std::string err;
        if (SeparateGuitar(mix, wa, wb, guitar, progress, cancel, stage, err)) {
            const int64_t ma = std::max(a, wa), mb = std::min(b, wb);
            spectra = std::make_shared<FitSpectra>(MeasureSpectra(mix, guitar.data(), int64_t(guitar.size() / 2), wa, ma, mb));
            notes = FindLoopNotes(guitar.data(), int64_t(guitar.size() / 2), ma - wa, mb - wa);
            source = "guitar finder";
        } else if (cancel) {
            r.detail = "canceled";
            return r;
        } else {
            detail = err;
        }
    }
    if (spectra) {
        r = FitFromSpectra(*spectra, rq.params);
        r.spectra = spectra;
    }
    if (!r.ok) {
        stage("Reading the spectrum");
        r = FitFromMixOnly(mix, a, b, rq.params);
        notes = FindLoopNotes(mix.samples.data(), len, a, b);
        source = "spectrum";
        if (detail.empty() && !rq.allowFinder) detail = "guitar finder off";
    }
    r.source = source;
    r.detail = detail;
    r.notes = std::move(notes);
    r.a = a;
    r.b = b;
    r.wa = wa;
    r.wb = wb;
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    progress = 1.0;
    return r;
}

// ---------------------------------------------------------------------------
SoloFinder::~SoloFinder()
{
    m_cancel = true;
    join();
}

void SoloFinder::join()
{
    if (m_worker.joinable()) m_worker.join();
}

std::string SoloFinder::stage() const
{
    std::lock_guard<std::mutex> lk(m_mutex);
    return m_stage;
}

bool SoloFinder::fromCache(const FitRequest& r, FitResult& out) const
{
    if (!m_cache.spectra && m_cache.source != "spectrum") return false;
    if (r.mix.get() != m_cacheMix || r.a != m_cacheA || r.b != m_cacheB || bool(r.guitar) != m_cacheStem) return false;
    if (m_cache.source == "spectrum" && r.allowFinder) return false;   // try the finder again
    if (m_cache.spectra) {
        FitResult f = FitFromSpectra(*m_cache.spectra, r.params);
        if (!f.ok) return false;
        out = m_cache;
        out.lowHz = f.lowHz;
        out.highHz = f.highHz;
        out.estGainDb = f.estGainDb;
        out.estKeepDb = f.estKeepDb;
    } else {
        out = m_cache;
    }
    out.seconds = 0;
    return true;
}

void SoloFinder::start(const FitRequest& r)
{
    cancel();
    join();
    m_cancel = false;
    m_done = false;
    m_progress = 0.0;
    m_hasResult = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_stage = "Listening for the guitar";
    }
    FitResult cached;
    if (fromCache(r, cached)) {
        m_result = cached;
        m_hasResult = true;
        m_running = true;
        m_done = true;
        return;
    }
    m_running = true;
    const FitRequest req = r;
    m_worker = std::thread([this, req] {
        FitResult res = RunFit(req, m_progress, m_cancel, [this](const std::string& s) {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_stage = s;
        });
        {
            std::lock_guard<std::mutex> lk(m_mutex);
            m_result = std::move(res);
        }
        m_done = true;
    });
    m_cacheMix = r.mix.get();
    m_cacheA = r.a;
    m_cacheB = r.b;
    m_cacheStem = bool(r.guitar);
    m_cache = {};
}

void SoloFinder::cancel()
{
    if (m_running) m_cancel = true;
}

bool SoloFinder::poll(FitResult& out)
{
    if (!m_running || !m_done) return false;
    join();
    m_running = false;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        out = m_result;
    }
    if (out.ok && out.seconds > 0) m_cache = out;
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
