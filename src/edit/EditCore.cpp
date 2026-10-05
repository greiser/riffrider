#include "edit/EditCore.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace rm::edit {

Timeline::Timeline(AudioDataPtr whole)
{
    if (whole && whole->frames() > 0) {
        m_len = whole->frames();
        m_segs.push_back({std::move(whole), 0, m_len});
    }
}

Timeline Timeline::slice(int64_t a, int64_t b) const
{
    Timeline out;
    a = std::clamp<int64_t>(a, 0, m_len);
    b = std::clamp<int64_t>(b, a, m_len);
    int64_t pos = 0;
    for (const Segment& s : m_segs) {
        const int64_t s0 = pos, s1 = pos + s.len;
        pos = s1;
        if (s1 <= a) continue;
        if (s0 >= b) break;
        const int64_t c0 = std::max(a, s0), c1 = std::min(b, s1);
        out.m_segs.push_back({s.buf, s.off + (c0 - s0), c1 - c0});
        out.m_len += c1 - c0;
    }
    return out;
}

void Timeline::erase(int64_t a, int64_t b)
{
    a = std::clamp<int64_t>(a, 0, m_len);
    b = std::clamp<int64_t>(b, a, m_len);
    if (b <= a) return;
    std::vector<Segment> out;
    int64_t pos = 0;
    for (const Segment& s : m_segs) {
        const int64_t s0 = pos, s1 = pos + s.len;
        pos = s1;
        if (s1 <= a || s0 >= b) { out.push_back(s); continue; }
        if (s0 < a) out.push_back({s.buf, s.off, a - s0});
        if (s1 > b) out.push_back({s.buf, s.off + (b - s0), s1 - b});
    }
    m_segs = std::move(out);
    m_len -= b - a;
    merge();
}

void Timeline::insert(int64_t at, const Timeline& t)
{
    if (t.m_len <= 0) return;
    at = std::clamp<int64_t>(at, 0, m_len);
    std::vector<Segment> out;
    int64_t pos = 0;
    bool done = false;
    for (const Segment& s : m_segs) {
        const int64_t s0 = pos, s1 = pos + s.len;
        pos = s1;
        if (!done && at <= s0) {
            out.insert(out.end(), t.m_segs.begin(), t.m_segs.end());
            done = true;
        }
        if (!done && at < s1) {
            out.push_back({s.buf, s.off, at - s0});
            out.insert(out.end(), t.m_segs.begin(), t.m_segs.end());
            out.push_back({s.buf, s.off + (at - s0), s1 - at});
            done = true;
            continue;
        }
        out.push_back(s);
    }
    if (!done) out.insert(out.end(), t.m_segs.begin(), t.m_segs.end());
    m_segs = std::move(out);
    m_len += t.m_len;
    merge();
}

void Timeline::merge()
{
    std::vector<Segment> out;
    out.reserve(m_segs.size());
    for (const Segment& s : m_segs) {
        if (s.len <= 0) continue;
        if (!out.empty() && out.back().buf == s.buf && out.back().off + out.back().len == s.off) out.back().len += s.len;
        else out.push_back(s);
    }
    m_segs = std::move(out);
}

void Timeline::read(int64_t a, int64_t b, float* dst) const
{
    a = std::clamp<int64_t>(a, 0, m_len);
    b = std::clamp<int64_t>(b, a, m_len);
    int64_t pos = 0;
    float* w = dst;
    for (const Segment& s : m_segs) {
        const int64_t s0 = pos, s1 = pos + s.len;
        pos = s1;
        if (s1 <= a) continue;
        if (s0 >= b) break;
        const int64_t c0 = std::max(a, s0), c1 = std::min(b, s1);
        const int ch = s.buf->channels;
        std::memcpy(w, s.buf->samples.data() + (s.off + (c0 - s0)) * ch, size_t(c1 - c0) * ch * sizeof(float));
        w += (c1 - c0) * ch;
    }
}

AudioDataPtr Timeline::materialize(std::shared_ptr<AudioData> reuse) const
{
    // A recycled buffer (no one else holds it) has its pages committed already: filling it is a
    // plain parallel copy, while a fresh 80 MB allocation pays a zero-fill plus page faults first.
    const size_t n = size_t(m_len) * kChannels;
    std::shared_ptr<AudioData> out;
    if (reuse && reuse.use_count() == 1 && reuse->samples.capacity() >= n) {
        out = std::move(reuse);
        out->samples.resize(n);          // shrinks for free; a small growth zero-fills only the tail
    } else {
        out = std::make_shared<AudioData>();
        out->samples.reserve(n + n / 8); // room for later pastes into a recycled copy (address space only)
        out->samples.resize(n);
    }
    out->sampleRate = m_segs.empty() ? kEngineSampleRate : m_segs.front().buf->sampleRate;
    out->channels = kChannels;
    out->sourcePath = m_segs.empty() ? std::string() : m_segs.front().buf->sourcePath;
    // Large copies in parallel (a full song is ~80 MB): segment-wise, split into chunks.
    struct Job { const float* src; float* dst; size_t n; };
    std::vector<Job> jobs;
    float* w = out->samples.data();
    const size_t chunk = size_t(1) << 22;   // floats
    for (const Segment& s : m_segs) {
        const float* src = s.buf->samples.data() + s.off * kChannels;
        size_t left = size_t(s.len) * kChannels;
        while (left) {
            const size_t k = std::min(left, chunk);
            jobs.push_back({src, w, k});
            src += k; w += k; left -= k;
        }
    }
    if (jobs.size() <= 1) {
        for (const Job& j : jobs) std::memcpy(j.dst, j.src, j.n * sizeof(float));
    } else {
        const unsigned hw = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
        std::vector<std::thread> th;
        for (unsigned t = 0; t < hw; ++t)
            th.emplace_back([&, t] {
                for (size_t i = t; i < jobs.size(); i += hw) std::memcpy(jobs[i].dst, jobs[i].src, jobs[i].n * sizeof(float));
            });
        for (auto& x : th) x.join();
    }
    return out;
}

int64_t MapFrame(int64_t f, const std::vector<Splice>& splices)
{
    for (const Splice& s : splices) {
        if (f < s.at) continue;
        if (f >= s.at + s.removed) f = f - s.removed + s.inserted;
        else f = s.at;
    }
    return f;
}

const char* FadeCurveName(FadeCurve c)
{
    switch (c) {
    case FadeCurve::Linear: return "linear";
    case FadeCurve::Logarithmic: return "logarithmic";
    case FadeCurve::Cosine: return "cosine";
    }
    return "linear";
}

bool ParseFadeCurve(const std::string& s, FadeCurve& out)
{
    if (s == "linear" || s == "lin") out = FadeCurve::Linear;
    else if (s == "log" || s == "logarithmic") out = FadeCurve::Logarithmic;
    else if (s == "cos" || s == "cosine" || s == "s") out = FadeCurve::Cosine;
    else return false;
    return true;
}

double FadeInGain(int64_t i, int64_t n, FadeCurve c)
{
    if (n <= 1) return 1.0;
    const double t = std::clamp(double(i) / double(n - 1), 0.0, 1.0);
    switch (c) {
    case FadeCurve::Linear: return t;
    // Audio-editor-style "logarithmic" fade in: slow start, fast finish (-40 dB .. 0 dB on a dB scale,
    // pinned to exactly 0 at the first sample).
    case FadeCurve::Logarithmic: return t <= 0 ? 0.0 : (std::pow(10.0, 2.0 * t) - 1.0) / 99.0;
    case FadeCurve::Cosine: return 0.5 - 0.5 * std::cos(3.14159265358979323846 * t);
    }
    return t;
}

void ApplyGain(float* x, int64_t frames, double gainL, double gainR)
{
    for (int64_t i = 0; i < frames; ++i) {
        x[2 * i] = float(double(x[2 * i]) * gainL);
        x[2 * i + 1] = float(double(x[2 * i + 1]) * gainR);
    }
}

void ApplyFade(float* x, int64_t frames, bool fadeIn, FadeCurve c)
{
    for (int64_t i = 0; i < frames; ++i) {
        const double g = fadeIn ? FadeInGain(i, frames, c) : FadeInGain(frames - 1 - i, frames, c);
        x[2 * i] = float(double(x[2 * i]) * g);
        x[2 * i + 1] = float(double(x[2 * i + 1]) * g);
    }
}

void MeasurePeak(const float* x, int64_t frames, float& peakL, float& peakR)
{
    float l = 0, r = 0;
    for (int64_t i = 0; i < frames; ++i) {
        l = std::max(l, std::fabs(x[2 * i]));
        r = std::max(r, std::fabs(x[2 * i + 1]));
    }
    peakL = l;
    peakR = r;
}

double GainToDb(double g) { return g > 0 ? 20.0 * std::log10(g) : -200.0; }

} // namespace rm::edit
