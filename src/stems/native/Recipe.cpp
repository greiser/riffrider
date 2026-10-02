#include "stems/native/Recipe.h"
#include "app/Log.h"
#include "stems/native/Stft.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>

namespace rm::sep {

std::vector<RecipeStep> RecipeFor(const std::string& model, int shifts)
{
    std::vector<RecipeStep> steps;
    const ModelSpec* m = FindModel(model);
    if (!m) return steps;
    RecipeStep first;
    first.model = m;
    first.passes = shifts >= 2 ? std::vector<int>{0, 3} : std::vector<int>{0};
    if (shifts >= 3) first.passes = {0, 1, 2, 3};
    steps.push_back(first);
    if (shifts >= 2 && model == "bs_roformer_sw") {
        if (const ModelSpec* vx = FindModel("bs_roformer_viperx1297")) {
            RecipeStep v;
            v.model = vx;
            v.passes = {0};
            v.onlyStem = "vocals";
            v.weight = 0.5f;
            steps.push_back(v);
        }
    }
    return steps;
}

double WorkUnits(const std::string& model, int shifts, double songSeconds)
{
    const ModelSpec* spec = FindModel(model);
    const double chunk = spec ? double(spec->chunk) / 44100.0 : 13.35;
    const double step = chunk / 2;
    const double chunks = std::ceil((std::max(0.0, songSeconds) + 2 * (chunk - step)) / step);
    return chunks * (shifts >= 2 ? 4.0 : 1.0);
}

std::vector<const ModelSpec*> RecipeModels(const std::string& model, int shifts)
{
    std::vector<const ModelSpec*> v;
    for (const auto& s : RecipeFor(model, shifts)) v.push_back(s.model);
    return v;
}

bool RecipeRunner::load(const std::string& model, int shifts, const SeparatorOptions& base, std::string& error)
{
    m_steps = RecipeFor(model, shifts);
    m_shifts = shifts;
    m_seps.clear();
    if (m_steps.empty()) { error = "unknown separation model " + model; return false; }
    for (const auto& st : m_steps) {
        SeparatorOptions o = base;
        o.passes = st.passes;
        auto s = std::make_unique<Separator>();
        if (!s->load(*st.model, o, error)) return false;
        m_seps.push_back(std::move(s));
    }
    return true;
}

std::string RecipeRunner::devices() const
{
    return m_seps.empty() ? std::string() : m_seps.front()->devices();
}

bool RecipeRunner::run(const float* interleaved, int64_t frames, SeparationResult& out, const Separator::Progress& progress,
                       const std::atomic<bool>& cancel, std::string& error)
{
    if (m_seps.empty()) { error = "recipe not loaded"; return false; }
    // Progress weights: chunks x passes x relative cost per chunk (measured: viperx ~1.3x SW per chunk).
    std::vector<double> w;
    double total = 0;
    for (const auto& st : m_steps) {
        const double chunkSec = double(st.model->chunk) / 44100.0;
        const double chunks = std::ceil((double(frames) / 44100.0 + chunkSec) / (chunkSec / 2));
        const double cost = chunks * double(st.passes.size()) * (st.model->id == "bs_roformer_sw" ? 1.0 : 1.3);
        w.push_back(cost);
        total += cost;
    }
    double before = 0;
    out = {};
    for (size_t i = 0; i < m_steps.size(); ++i) {
        const auto& st = m_steps[i];
        SeparationResult r;
        auto prog = [&](double f) { if (progress) progress((before + f * w[i]) / total); };
        if (!m_seps[i]->separate(interleaved, frames, r, prog, cancel, error)) return false;
        before += w[i];
        if (i == 0) { out = std::move(r); continue; }
        out.seconds += r.seconds;
        out.chunksGpu += r.chunksGpu;
        out.chunksCpu += r.chunksCpu;
        const auto dst = std::find(out.stems.begin(), out.stems.end(), st.onlyStem);
        const auto src = std::find(r.stems.begin(), r.stems.end(), st.onlyStem);
        if (dst == out.stems.end() || src == r.stems.end()) continue;
        auto& a = out.audio[size_t(dst - out.stems.begin())];
        const auto& b = r.audio[size_t(src - r.stems.begin())];
        for (size_t k = 0; k < a.size() && k < b.size(); ++k) a[k] = (1.f - st.weight) * a[k] + st.weight * b[k];
        Log("stems: %s blended with %s (weight %.2f)", st.onlyStem.c_str(), st.model->id.c_str(), st.weight);
    }
    // Max quality only: measured on the guitar set it lifts guitar SDR (+0.1 dB) and bass in Max, but in
    // Standard it costs bass 0.09 dB and guitar bleed 0.09 dB, so Standard stays exactly BS-RoFormer SW.
    if (m_shifts < 2) return true;
    if (out.audio.size() < 4) return true;   // a partial set (e.g. vocals only): nothing to redistribute
    const auto t0 = std::chrono::steady_clock::now();
    RedistributeResidual(interleaved, frames, out.audio);
    const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    out.seconds += dt;
    Log("stems: residual redistributed in %.1f s (stems now sum to the mix)", dt);
    return true;
}

} // namespace rm::sep

namespace rm::sep {

void RedistributeResidual(const float* mix, int64_t L, std::vector<std::vector<float>>& stems)
{
    const int N = 4096, hop = 1024, half = N / 2;
    const size_t S = stems.size();
    if (S == 0 || L <= 0) return;
    const Stft fftEngine(N, hop);
    const auto& win = fftEngine.window();
    const int64_t T = L / hop + 1;
    // ring buffers (indexed by absolute sample % ring): additions per stem/channel and the window envelope
    const int64_t ring = 2 * N;
    std::vector<std::vector<float>> add(S * 2, std::vector<float>(size_t(ring), 0.f));
    std::vector<float> env(static_cast<size_t>(ring), 0.f);
    std::vector<std::complex<float>> R(static_cast<size_t>(N)), B(static_cast<size_t>(N));
    std::vector<std::vector<std::complex<float>>> E(S, std::vector<std::complex<float>>(size_t(N)));
    std::vector<float> eL(S * size_t(N / 2 + 1)), eR(S * size_t(N / 2 + 1));
    std::vector<std::complex<float>> rL(size_t(N / 2 + 1)), rR(size_t(N / 2 + 1));
    auto at = [&](const float* x, int64_t j, int c) {   // reflect-padded sample (torch "reflect")
        while (j < 0 || j >= L) {
            if (j < 0) j = -j;
            if (j >= L) j = 2 * (L - 1) - j;
        }
        return x[size_t(j) * 2 + size_t(c)];
    };
    int64_t flushed = 0;   // samples [0, flushed) are final
    auto flushUpTo = [&](int64_t end) {
        for (; flushed < end && flushed < L; ++flushed) {
            const size_t r = size_t(flushed % ring);
            const float e = env[r];
            for (size_t s = 0; s < S; ++s)
                for (int c = 0; c < 2; ++c) {
                    float& v = add[s * 2 + size_t(c)][r];
                    if (e > 1e-11f) stems[s][size_t(flushed) * 2 + size_t(c)] += v / e;
                    v = 0.f;
                }
            env[r] = 0.f;
        }
    };
    for (int64_t t = 0; t < T; ++t) {
        const int64_t s0 = t * hop - half;
        // samples before s0 are no longer read by this or later frames: finalise them
        flushUpTo(s0);
        // Stereo in one complex FFT: channel 0 = real, channel 1 = imaginary.
        for (int i = 0; i < N; ++i) {
            const float w = win[size_t(i)];
            const int64_t j = s0 + i;
            const float ml = at(mix, j, 0), mr = at(mix, j, 1);
            float sl = 0, sr = 0;
            for (size_t s = 0; s < S; ++s) {
                const float a = at(stems[s].data(), j, 0), b = at(stems[s].data(), j, 1);
                E[s][size_t(i)] = {a * w, b * w};
                sl += a; sr += b;
            }
            R[size_t(i)] = {(ml - sl) * w, (mr - sr) * w};
        }
        fftEngine.fft(R.data(), false);
        for (size_t s = 0; s < S; ++s) fftEngine.fft(E[s].data(), false);
        // Per bin and channel: split the residual by the stems' energies.
        const int nb = N / 2 + 1;
        auto unpack = [&](const std::vector<std::complex<float>>& Z, int k, std::complex<float>& Lc, std::complex<float>& Rc) {
            const std::complex<float> z = Z[size_t(k)], zc = std::conj(Z[size_t((N - k) % N)]);
            Lc = 0.5f * (z + zc);
            Rc = std::complex<float>(0.f, -0.5f) * (z - zc);
        };
        for (int k = 0; k < nb; ++k) {
            std::complex<float> a, b;
            float totL = 1e-12f, totR = 1e-12f;
            for (size_t q = 0; q < S; ++q) {
                unpack(E[q], k, a, b);
                eL[q * size_t(nb) + size_t(k)] = std::norm(a);
                eR[q * size_t(nb) + size_t(k)] = std::norm(b);
                totL += std::norm(a);
                totR += std::norm(b);
            }
            unpack(R, k, rL[size_t(k)], rR[size_t(k)]);
            rL[size_t(k)] /= totL;
            rR[size_t(k)] /= totR;
        }
        for (size_t s = 0; s < S; ++s) {
            for (int k = 0; k < nb; ++k) {
                const std::complex<float> yl = rL[size_t(k)] * eL[s * size_t(nb) + size_t(k)];
                const std::complex<float> yr = rR[size_t(k)] * eR[s * size_t(nb) + size_t(k)];
                B[size_t(k)] = yl + std::complex<float>(0.f, 1.f) * yr;   // re-pack Y = YL + i YR (Hermitian)
                if (k > 0 && k < N / 2) B[size_t(N - k)] = std::conj(yl) + std::complex<float>(0.f, 1.f) * std::conj(yr);
            }
            fftEngine.fft(B.data(), true);
            for (int i = 0; i < N; ++i) {
                const int64_t j = s0 + i;
                if (j < 0 || j >= L) continue;
                const float w = win[size_t(i)] / float(N);
                add[s * 2][size_t(j % ring)] += B[size_t(i)].real() * w;
                add[s * 2 + 1][size_t(j % ring)] += B[size_t(i)].imag() * w;
            }
        }
        for (int i = 0; i < N; ++i) {
            const int64_t j = s0 + i;
            if (j < 0 || j >= L) continue;
            env[size_t(j % ring)] += win[size_t(i)] * win[size_t(i)];
        }
    }
    flushUpTo(L);
}

} // namespace rm::sep
