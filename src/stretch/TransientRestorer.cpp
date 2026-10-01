#include "stretch/TransientRestorer.h"

#include <algorithm>
#include <cmath>

namespace rm {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kSplitHz = 1200.0;      // LF (kept from the stretcher) / HF (restorable) crossover
constexpr double kDetectHz = 4000.0;     // onset detector band
constexpr float kOnsetRatioDb = 8.0f;    // block energy vs previous 23 ms
constexpr float kOnsetFloorDb = -55.0f;  // ignore attacks buried in silence/noise
constexpr float kMinCorrelation = 0.3f;  // below: splice at the predicted position
constexpr int kCorrLead = 64;            // frames before the onset included in the alignment
} // namespace

void TransientRestorer::Biquad::setLowpass(double fc, double sr)
{
    const double w = 2 * kPi * fc / sr, c = std::cos(w), s = std::sin(w), alpha = s / (2 * 0.70710678);
    const double a0 = 1 + alpha;
    b0 = float((1 - c) / 2 / a0); b1 = float((1 - c) / a0); b2 = b0;
    a1 = float(-2 * c / a0); a2 = float((1 - alpha) / a0);
    clear();
}

void TransientRestorer::Biquad::setHighpass(double fc, double sr)
{
    const double w = 2 * kPi * fc / sr, c = std::cos(w), s = std::sin(w), alpha = s / (2 * 0.70710678);
    const double a0 = 1 + alpha;
    b0 = float((1 + c) / 2 / a0); b1 = float(-(1 + c) / a0); b2 = b0;
    a1 = float(-2 * c / a0); a2 = float((1 - alpha) / a0);
    clear();
}

void TransientRestorer::init(int sampleRate, bool enabled, bool unityBypass)
{
    m_enabled = enabled;
    m_unityBypass = unityBypass;
    m_sr = sampleRate > 0 ? sampleRate : 44100;
    auto ms = [this](double v) { return int(std::lround(v * 0.001 * m_sr)); };
    m_pre = ms(15.0);
    m_post = ms(12.0);
    m_xf = std::max(1, ms(3.0));
    m_search = ms(5.0);
    m_minGap = ms(40.0);
    m_gateWin = ms(6.0);
    // Everything a splice touches must still be in the FIFO when it is decided.
    m_delay = size_t(m_pre + m_post + 2 * m_xf + 2 * m_search + 2 * kCorrLead);
    m_delayActive = std::max<size_t>(m_enabled ? m_delay : 0, m_unityBypass ? size_t(kUnityXfade) : 0);
    m_crossfade.resize(size_t(m_xf));
    for (int i = 0; i < m_xf; ++i) m_crossfade[size_t(i)] = float(0.5 - 0.5 * std::cos(kPi * (i + 0.5) / m_xf));

    m_inLpL.setLowpass(kSplitHz, m_sr);
    m_inLpR.setLowpass(kSplitHz, m_sr);
    m_outLpL.setLowpass(kSplitHz, m_sr);
    m_outLpR.setLowpass(kSplitHz, m_sr);
    m_detHp.setHighpass(kDetectHz, m_sr);
    m_inHf.assign(kInRing * 2, 0.0f);
    m_inDry.assign(kInRing * 2, 0.0f);
    m_dryMix.assign(kOutRing, 0.0f);
    m_lo.assign(kOutRing * 2, 0.0f);
    m_hi.assign(kOutRing * 2, 0.0f);
    m_src.assign(kOutRing, 0.0);
    m_active.assign(kOutRing, 0);
    m_speedAt.assign(kOutRing, 1.0f);
    reset();
}

void TransientRestorer::reset() noexcept
{
    m_inLpL.clear(); m_inLpR.clear(); m_outLpL.clear(); m_outLpR.clear(); m_detHp.clear();
    m_fed = 0;
    m_blkAcc = 0.0f;
    m_blkN = 0;
    m_blkHistN = m_blkHistPos = 0;
    m_lastOnset = INT64_MIN / 2;
    m_onHead = m_onTail = 0;
    m_w = m_r = m_scan = 0;
    m_bypass = m_unityBypass;
    m_curDelay = 0;
}

void TransientRestorer::pushInput(const float* lr, size_t frames) noexcept
{
    constexpr size_t mask = kInRing - 1;
    for (size_t i = 0; i < frames; ++i) {
        const float l = lr[2 * i], r = lr[2 * i + 1];
        float* dry = &m_inDry[(size_t(m_fed) & mask) * 2];
        dry[0] = l;
        dry[1] = r;
        float* h = &m_inHf[(size_t(m_fed) & mask) * 2];
        h[0] = l - m_inLpL(l);
        h[1] = r - m_inLpR(r);
        const float d = m_detHp(0.5f * (l + r));
        m_blkAcc += d * d;
        ++m_fed;
        if (++m_blkN == kBlock) detectBlock();
    }
}

void TransientRestorer::detectBlock() noexcept
{
    const int64_t start = m_fed - kBlock;
    const float e = m_blkAcc / kBlock + 1e-12f;
    m_blkAcc = 0.0f;
    m_blkN = 0;
    if (m_blkHistN == kHist) {
        float ref = 0.0f;
        for (float v : m_blkHist) ref += v;
        ref /= kHist;
        const float rise = 10.0f * std::log10(e / (ref + 1e-12f));
        const float level = 10.0f * std::log10(e);
        if (rise > kOnsetRatioDb && level > kOnsetFloorDb && start - m_lastOnset > m_minGap) {
            m_lastOnset = start;
            const size_t next = (m_onTail + 1) % kOnsetCap;
            if (next != m_onHead) { m_onsets[m_onTail] = start; m_onTail = next; }
        }
    }
    m_blkHist[size_t(m_blkHistPos)] = e;
    m_blkHistPos = (m_blkHistPos + 1) % kHist;
    m_blkHistN = std::min(m_blkHistN + 1, kHist);
}

void TransientRestorer::pushOutput(const float* l, const float* r, size_t frames, double srcPos, double speed,
                                   bool active, bool unity) noexcept
{
    constexpr size_t mask = kOutRing - 1;
    if (m_bypass && !unity && frames > 0) {
        // Leaving the unity bypass: crossfade dry -> stretched over the last
        // frames still queued (they were produced at unity, so both signals
        // are sample-aligned there).
        m_bypass = false;
        const int64_t n = std::min<int64_t>(kUnityXfade, m_w - m_r);
        for (int64_t i = 0; i < n; ++i)
            m_dryMix[size_t(m_w - n + i) & mask] = float(0.5 + 0.5 * std::cos(kPi * (double(i) + 0.5) / double(n)));
    }
    for (size_t i = 0; i < frames; ++i) {
        const size_t k = size_t(m_w) & mask;
        const float lo0 = m_outLpL(l[i]), lo1 = m_outLpR(r[i]);
        m_lo[2 * k] = lo0;
        m_lo[2 * k + 1] = lo1;
        m_hi[2 * k] = l[i] - lo0;
        m_hi[2 * k + 1] = r[i] - lo1;
        m_src[k] = srcPos + double(i) * speed;
        m_active[k] = active ? 1 : 0;
        m_speedAt[k] = float(speed);
        m_dryMix[k] = m_bypass ? 1.0f : 0.0f;
        ++m_w;
    }
    if (m_enabled) trySplices();
}

void TransientRestorer::trySplices() noexcept
{
    constexpr size_t imask = kInRing - 1, omask = kOutRing - 1;
    while (m_onHead != m_onTail) {
        const int64_t p = m_onsets[m_onHead];
        auto drop = [this] { m_onHead = (m_onHead + 1) % kOnsetCap; };
        if (p - m_pre - m_xf - kCorrLead < 0 || m_fed - (p - m_pre - m_xf - kCorrLead) >= int64_t(kInRing) - 1) {
            drop();
            continue;
        }
        if (m_scan < m_r) m_scan = m_r;
        while (m_scan < m_w && m_src[size_t(m_scan) & omask] < double(p)) ++m_scan;
        if (m_scan >= m_w) return;                                        // not produced yet
        const int64_t q0 = m_scan;
        if (q0 + m_post + m_xf + m_search + kCorrLead >= m_w) return;     // need more output
        if (p + m_post + m_xf >= m_fed) return;                           // need more input
        drop();
        if (!m_active[size_t(q0) & omask]) continue;
        if (q0 - m_pre - m_xf - m_search - kCorrLead < m_r) continue;     // too late: partly heard

        // Fine alignment: HF cross-correlation of the source attack against
        // the stretcher's output around the predicted position.
        const int len = kCorrLead + m_post;
        float eo = 0.0f;
        for (int j = 0; j < len; ++j) {
            const float* h = &m_inHf[(size_t(p - kCorrLead + j) & imask) * 2];
            eo += (h[0] + h[1]) * (h[0] + h[1]);
        }
        float best = -1.0f;
        int bestLag = 0;
        for (int lag = -m_search; lag <= m_search; lag += 2) {
            float dot = 0.0f, ec = 0.0f;
            const int64_t c0 = q0 + lag - kCorrLead;
            for (int j = 0; j < len; ++j) {
                const float* h = &m_inHf[(size_t(p - kCorrLead + j) & imask) * 2];
                const float* c = &m_hi[(size_t(c0 + j) & omask) * 2];
                const float o = h[0] + h[1], cc = c[0] + c[1];
                dot += o * cc;
                ec += cc * cc;
            }
            const float corr = dot / (std::sqrt(eo * ec) + 1e-9f);
            if (corr > best) { best = corr; bestLag = lag; }
        }
        const int64_t q = best > kMinCorrelation ? q0 + bestLag : q0;

        // Smear gate (moderate slow-downs only): skip attacks the stretcher
        // already kept sharp, i.e. whose HF pre/post energy ratio around the
        // attack is no worse than the original's. Every splice has a small
        // spectral cost, so only pay it where it buys a sharper attack.
        if (m_speedAt[size_t(q0) & omask] >= kGateFromSpeed) {
            float eoPre = 1e-12f, eoPost = 1e-12f, ecPre = 1e-12f, ecPost = 1e-12f;
            for (int j = 0; j < m_gateWin; ++j) {
                const float* a = &m_inHf[(size_t(p - m_gateWin + j) & imask) * 2];
                const float* b = &m_inHf[(size_t(p + j) & imask) * 2];
                const float* c = &m_hi[(size_t(q - m_gateWin + j) & omask) * 2];
                const float* d = &m_hi[(size_t(q + j) & omask) * 2];
                eoPre += a[0] * a[0] + a[1] * a[1];
                eoPost += b[0] * b[0] + b[1] * b[1];
                ecPre += c[0] * c[0] + c[1] * c[1];
                ecPost += d[0] * d[0] + d[1] * d[1];
            }
            if ((ecPre / ecPost) <= (eoPre / eoPost)) continue;   // not smeared: leave it
        }

        // Replace the HF band over [q - pre, q + post] by the source's HF band
        // over [p - pre, p + post], raised-cosine crossfades at both ends.
        const int n = m_pre + m_post + 2 * m_xf;
        const int64_t ks = q - m_pre - m_xf, js = p - m_pre - m_xf;
        for (int i = 0; i < n; ++i) {
            float w = 1.0f;
            if (i < m_xf) w = m_crossfade[size_t(i)];
            else if (i >= n - m_xf) w = m_crossfade[size_t(n - 1 - i)];
            float* c = &m_hi[(size_t(ks + i) & omask) * 2];
            const float* h = &m_inHf[(size_t(js + i) & imask) * 2];
            c[0] += (h[0] - c[0]) * w;
            c[1] += (h[1] - c[1]) * w;
        }
        ++m_restored;
    }
}

size_t TransientRestorer::ready(bool flush) const noexcept
{
    const size_t q = size_t(m_w - m_r);
    if (flush) return q;
    return q > m_curDelay ? q - m_curDelay : 0;
}

double TransientRestorer::pop(float* dst, size_t n) noexcept
{
    constexpr size_t mask = kOutRing - 1;
    for (size_t i = 0; i < n; ++i) {
        const size_t k = size_t(m_r) & mask;
        float o0 = m_lo[2 * k] + m_hi[2 * k];
        float o1 = m_lo[2 * k + 1] + m_hi[2 * k + 1];
        const float mix = m_dryMix[k];
        if (mix > 0.0f) {
            const float* d = &m_inDry[(size_t(std::llround(m_src[k])) & (kInRing - 1)) * 2];
            o0 += (d[0] - o0) * mix;
            o1 += (d[1] - o1) * mix;
        }
        dst[2 * i] = o0;
        dst[2 * i + 1] = o1;
        ++m_r;
    }
    return n ? m_src[size_t(m_r - 1) & mask] : 0.0;
}

} // namespace rm
