#include "stretch/TimeStretch.h"

#include <rubberband/RubberBandStretcher.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace rm {

using RubberBand::RubberBandStretcher;

namespace {
constexpr size_t kFadeInFrames = 64;     // ~1.5 ms ramp on the first samples after a seek
constexpr size_t kFadeOutFrames = 256;   // ~6 ms of the old stream faded out on seek (no click)
constexpr int kWarmBudget = 6;           // Rubber Band process() calls per callback while re-priming
                                         // after a seek during playback (bounds the CPU spike)
constexpr auto kLiveGap = std::chrono::milliseconds(40);   // longer gap between callbacks = cold start

double PitchScaleFromSemitones(double s) { return std::pow(2.0, s / 12.0); }
} // namespace

// ---------------------------------------------------------------------------
// StretchConfig
// ---------------------------------------------------------------------------
bool StretchConfig::parse(const std::string& s, std::string* err)
{
    std::stringstream ss(s);
    std::string item;
    while (std::getline(ss, item, ',')) {
        if (item.empty()) continue;
        const auto eq = item.find('=');
        const std::string k = item.substr(0, eq);
        const std::string v = eq == std::string::npos ? "" : item.substr(eq + 1);
        if (k == "engine" && (v == "rb3" || v == "rubberband")) passthrough = false;
        else if (k == "engine" && v == "passthrough") passthrough = true;
        else if (k == "channels" && v == "together") channelsTogether = true;
        else if (k == "channels" && v == "apart") channelsTogether = false;
        else if (k == "formant" && v == "on") formantPreserved = true;
        else if (k == "formant" && v == "off") formantPreserved = false;
        else if (k == "window" && v == "standard") windowShort = false;
        else if (k == "window" && v == "short") windowShort = true;
        else if (k == "limiter" && v == "on") { limiter = true; softClip = false; }
        else if (k == "limiter" && v == "clip") { limiter = true; softClip = true; }
        else if (k == "release" && std::atof(v.c_str()) > 0) limiterReleaseMs = std::atof(v.c_str());
        else if (k == "ceiling" && !v.empty() && std::atof(v.c_str()) <= 0.0 && std::atof(v.c_str()) >= -12.0)
            limiterCeilingDb = std::atof(v.c_str());
        else if (k == "limiter" && v == "off") limiter = false;
        else if (k == "transients" && v == "restore") { restoreTransients = true; transientsAdaptive = true; }
        else if (k == "tdom" && !v.empty()) transientDominanceDb = std::atof(v.c_str());
        else if (k == "transients" && v == "legacy") { restoreTransients = true; transientsAdaptive = false; }
        else if (k == "transients" && v == "off") restoreTransients = false;
        else if (k == "pitchmode" && v == "speed") pitchMode = 0;
        else if (k == "pitchmode" && v == "quality") pitchMode = 1;
        else if (k == "pitchmode" && v == "consistency") pitchMode = 2;
        else if (k == "bypass" && v == "on") unityBypass = true;
        else if (k == "bypass" && v == "off") unityBypass = false;
        else { if (err) *err = "unknown stretch option '" + item + "'"; return false; }
    }
    return true;
}

std::string StretchConfig::describe() const
{
    if (passthrough) return "engine=passthrough";
    std::string d = "engine=rb3";
    d += channelsTogether ? ",channels=together" : ",channels=apart";
    d += formantPreserved ? ",formant=on" : ",formant=off";
    d += windowShort ? ",window=short" : ",window=standard";
    d += !limiter ? ",limiter=off" : softClip ? ",limiter=clip" : ",limiter=on";
    if (limiter && !softClip) {
        d += ",release=" + std::to_string(int(limiterReleaseMs));
        char buf[32];
        std::snprintf(buf, sizeof buf, ",ceiling=%.1f", limiterCeilingDb);
        d += buf;
    }
    d += !restoreTransients ? ",transients=off" : transientsAdaptive ? ",transients=restore" : ",transients=legacy";
    if (restoreTransients && transientsAdaptive) {
        char buf[32];
        std::snprintf(buf, sizeof buf, ",tdom=%.1f", transientDominanceDb);
        d += buf;
    }
    d += unityBypass ? ",bypass=on" : ",bypass=off";
    return d;
}

// ---------------------------------------------------------------------------
// PeakLimiter
// ---------------------------------------------------------------------------
void PeakLimiter::init(int sampleRate, float ceiling, double releaseMs, bool softClip)
{
    m_ceiling = ceiling;
    m_softClip = softClip;
    m_release = float(1.0 - std::exp(-1.0 / (releaseMs * 0.001 * sampleRate)));
    reset();
}

void PeakLimiter::reset() noexcept
{
    m_delay.fill(0.0f);
    m_hold.fill(1.0f);
    m_box.fill(1.0f);
    m_pos = m_holdPos = m_boxPos = 0;
    m_boxSum = kLookahead;
    m_env = 1.0f;
}

void PeakLimiter::process(float* lr, size_t frames, bool active) noexcept
{
    for (size_t i = 0; i < frames; ++i) {
        float* x = lr + 2 * i;
        if (m_softClip) {
            // Delay only (same latency as the limiter), then a smooth knee from
            // 0.9 up to the ceiling: no gain riding (no pumping / flux).
            float* d = &m_delay[size_t(m_pos) * 2];
            for (int c = 0; c < 2; ++c) {
                const float v = d[c];
                d[c] = x[c];
                const float a = std::fabs(v), k = 0.9f, room = m_ceiling - k;
                x[c] = !active || a <= k ? v : std::copysign(k + room * std::tanh((a - k) / room), v);
            }
            if (++m_pos == kLookahead) m_pos = 0;
            continue;
        }
        const float peak = std::max(std::fabs(x[0]), std::fabs(x[1]));
        m_hold[size_t(m_holdPos)] = active && peak > m_ceiling ? m_ceiling / peak : 1.0f;
        if (++m_holdPos == int(m_hold.size())) m_holdPos = 0;
        float hold = 1.0f;
        for (float h : m_hold) hold = std::min(hold, h);
        m_env = hold < m_env ? hold : m_env + (hold - m_env) * m_release;
        m_boxSum += double(m_env) - double(m_box[size_t(m_boxPos)]);
        m_box[size_t(m_boxPos)] = m_env;
        if (++m_boxPos == kLookahead) {
            m_boxPos = 0;
            double sum = 0;                                  // re-sum: no drift
            for (float b : m_box) sum += b;
            m_boxSum = sum;
        }
        const float g = active ? std::min(1.0f, float(m_boxSum / kLookahead)) : 1.0f;
        if (g < 0.99885f) { m_maxGrDb = std::min(m_maxGrDb, 20.0f * std::log10(g)); ++m_limited; }
        float* d = &m_delay[size_t(m_pos) * 2];
        const float o0 = d[0] * g, o1 = d[1] * g;
        d[0] = x[0];
        d[1] = x[1];
        x[0] = o0;
        x[1] = o1;
        if (++m_pos == kLookahead) m_pos = 0;
    }
}

// ---------------------------------------------------------------------------
// RubberBandStretch
//
//   reader --pull--> [feed] --> Rubber Band R3 (real-time) --> [produce]
//      \--> TransientRestorer input side        TransientRestorer FIFO
//                                                   --> [emit] --> PeakLimiter --> fades --> out
// ---------------------------------------------------------------------------
RubberBandStretch::RubberBandStretch(StretchConfig cfg) : m_cfg(cfg) {}
RubberBandStretch::~RubberBandStretch() { dropSpares(); }

std::unique_ptr<RubberBandStretcher> RubberBandStretch::makeRb(double sp, double ps) const
{
    RubberBandStretcher::Options o =
        RubberBandStretcher::OptionProcessRealTime |
        RubberBandStretcher::OptionEngineFiner |
        // Pitch can be changed while playing: the only R3 real-time mode
        // without discontinuities when the pitch scale moves (incl. across 1.0).
        (m_cfg.pitchMode == 2 ? RubberBandStretcher::OptionPitchHighConsistency
                          : m_cfg.pitchMode == 1 ? RubberBandStretcher::OptionPitchHighQuality
                                             : RubberBandStretcher::OptionPitchHighSpeed) |
        (m_cfg.formantPreserved ? RubberBandStretcher::OptionFormantPreserved
                                : RubberBandStretcher::OptionFormantShifted) |
        (m_cfg.channelsTogether ? RubberBandStretcher::OptionChannelsTogether
                                : RubberBandStretcher::OptionChannelsApart) |
        (m_cfg.windowShort ? RubberBandStretcher::OptionWindowShort
                           : RubberBandStretcher::OptionWindowStandard);

    return std::make_unique<RubberBandStretcher>(size_t(m_sampleRate), size_t(m_channels), o, 1.0 / sp, ps);
}

void RubberBandStretch::prepare(int sampleRate, int channels, size_t maxBlockFrames)
{
    dropSpares();
    m_sampleRate = sampleRate > 0 ? sampleRate : 44100;
    // The engine format is always interleaved stereo (rm::kChannels); the
    // restorer and limiter are written for exactly that.
    m_channels = 2;
    (void)channels;

    const double sp = std::clamp(m_speed.load(), 0.05, 4.0);
    const double ps = PitchScaleFromSemitones(m_pitchSemis.load());
    m_rb = makeRb(sp, ps);
    m_rb->setMaxProcessSize(m_inChunk);
    m_appliedSpeed = sp;
    m_appliedPitch = ps;

    const size_t outFrames = std::max<size_t>(maxBlockFrames, 4096);
    m_inter.assign(m_inChunk * size_t(m_channels), 0.0f);
    m_in.assign(size_t(m_channels), std::vector<float>(m_inChunk, 0.0f));
    m_out.assign(size_t(m_channels), std::vector<float>(outFrames, 0.0f));
    m_tmp.assign(outFrames * size_t(m_channels), 0.0f);
    m_inPtr.resize(size_t(m_channels));
    m_outPtr.resize(size_t(m_channels));
    for (int c = 0; c < m_channels; ++c) { m_inPtr[c] = m_in[c].data(); m_outPtr[c] = m_out[c].data(); }
    m_restorer.init(m_sampleRate, m_cfg.restoreTransients, m_cfg.unityBypass, m_cfg.transientsAdaptive,
                    float(m_cfg.transientDominanceDb));
    m_limiter.init(m_sampleRate,
                   m_cfg.softClip ? 0.9886f /* -0.1 dBFS */ : float(std::pow(10.0, m_cfg.limiterCeilingDb / 20.0)),
                   m_cfg.limiterReleaseMs, m_cfg.softClip);

    // Warm-up off the audio thread: run ~0.2 s of silence through the whole
    // chain so first-touch costs (page faults, FFT tables, ring buffers) are
    // paid here, not in the first real-time callback.
    {
        struct Silence final : ISourceReader {
            int64_t left = 8192;
            size_t pull(float* dst, size_t frames) noexcept override
            {
                const size_t n = size_t(std::min<int64_t>(left, int64_t(frames)));
                std::fill(dst, dst + n * 2, 0.0f);
                left -= int64_t(n);
                return n;
            }
            int64_t position() const noexcept override { return 8192 - left; }
            bool atEnd() const noexcept override { return left <= 0; }
            bool consumeDiscontinuity() noexcept override { return false; }
        } silence;
        m_needsPrime = true;
        m_resetPending = false;
        m_inputEnded = false;
        std::vector<float> scratch(4096 * 2);
        for (int i = 0; i < 4; ++i) process(silence, scratch.data(), 2048);
        m_rb->reset();
        m_lastProcess = {};
        m_warming = false;
        m_padLeft = 0;
    }

    m_needsPrime = true;
    m_resetPending = false;
    m_inputEnded = false;
    m_toDrop = 0;
    m_fadeIn = 0;
    m_inputFed = 0;
    m_heard = 0.0;
    m_prodSrc = 0.0;
    m_outCount = 0;
    m_schedNext = 0;
    m_latency = 0;
    m_startDelay = m_rb->getStartDelay();
    m_restorer.reset();
    m_limiter.reset();
    m_prepared = true;
    maintain();                                         // (countin) the spare for resetCold()
}

void RubberBandStretch::setSpeed(double speed) noexcept
{
    if (!(speed > 0.0)) return;
    m_speed = std::clamp(speed, 0.05, 4.0);
}

void RubberBandStretch::setPitchSemitones(double semitones) noexcept
{
    m_pitchSemis = std::clamp(semitones, -kMaxPitchSemitones, kMaxPitchSemitones);
}

void RubberBandStretch::reset() noexcept
{
    // Deferred to the next process() call (on the audio thread) so the old
    // stream can be faded out instead of being cut (no click on seek).
    m_resetPending = true;
    m_coldNoFade = false;
    m_latency = 0;
}

void RubberBandStretch::resetCold() noexcept
{
    // (countin) The old stream already ended (the count-in replaced it): no
    // fade-out, prime at once exactly as a fresh render's first block does.
    m_resetPending = true;
    m_latency = 0;
    m_lastProcess = {};
    m_coldNoFade = true;
    // Rubber Band's reset() keeps some analysis state from the stream before (R3 phase / scale data),
    // so a restart after music would not be the same audio as a fresh start. Swap in the spare: a new
    // stretcher warmed up off the audio thread exactly as prepare() warms one (maintain()). Pointer
    // swaps only; the used one is retired for maintain() to delete. No spare ready: plain reset().
    RubberBandStretcher* fresh = m_spare.exchange(nullptr, std::memory_order_acq_rel);
    if (!fresh) return;
    if (m_retired.load(std::memory_order_acquire) != nullptr) {
        m_spare.store(fresh, std::memory_order_release);
        return;
    }
    RubberBandStretcher* old = m_rb.release();
    m_rb.reset(fresh);
    m_appliedSpeed = m_spareSpeed;
    m_appliedPitch = m_sparePitch;
    m_retired.store(old, std::memory_order_release);
}

void RubberBandStretch::maintain()
{
    delete m_retired.exchange(nullptr, std::memory_order_acq_rel);
    if (m_spare.load(std::memory_order_acquire) || !m_prepared) return;   // never reads m_rb (the audio thread swaps it)
    // Built and warmed up at 100 % speed and no pitch shift, as prepare() builds one when a song is
    // loaded (the warm-up ratio stays in Rubber Band's state); the current speed and pitch are applied
    // when it starts. So every count-in start is the same audio as playback started on a freshly
    // loaded song, whatever played before.
    const double sp = 1.0, ps = 1.0;
    std::unique_ptr<RubberBandStretcher> rb = makeRb(sp, ps);
    rb->setMaxProcessSize(m_inChunk);
    // The warm-up prepare() gives a new stretcher: ~0.2 s of silence through it, then reset.
    std::vector<std::vector<float>> in(size_t(m_channels), std::vector<float>(m_inChunk, 0.0f));
    std::vector<std::vector<float>> out(size_t(m_channels), std::vector<float>(4096, 0.0f));
    std::vector<const float*> ip;
    std::vector<float*> op;
    for (int c = 0; c < m_channels; ++c) { ip.push_back(in[size_t(c)].data()); op.push_back(out[size_t(c)].data()); }
    for (size_t left = 8192; left > 0;) {
        const size_t req = std::min({rb->getSamplesRequired() == 0 ? size_t(256) : rb->getSamplesRequired(), m_inChunk, left});
        rb->process(ip.data(), req, false);
        left -= req;
        for (int avail = rb->available(); avail > 0; avail = rb->available()) rb->retrieve(op.data(), std::min<size_t>(size_t(avail), 4096));
    }
    rb->reset();
    m_spareSpeed = sp;
    m_sparePitch = ps;
    m_spare.store(rb.release(), std::memory_order_release);
}

void RubberBandStretch::dropSpares() noexcept
{
    delete m_spare.exchange(nullptr);
    delete m_retired.exchange(nullptr);
}

double RubberBandStretch::latencyMs() const noexcept
{
    const size_t extra = m_restorer.delayFrames() + (m_cfg.limiter ? size_t(PeakLimiter::kLookahead) : 0);
    return 1000.0 * double(m_startDelay.load() + extra) / double(m_sampleRate);
}

void RubberBandStretch::setSpeedSchedule(const std::vector<std::pair<double, double>>& points)
{
    m_schedCount = 0;
    m_schedNext = 0;
    for (const auto& [t, s] : points) {
        if (m_schedCount >= kMaxSchedule) break;
        m_sched[size_t(m_schedCount++)] = {int64_t(std::llround(t * m_sampleRate)), s};
    }
}

void RubberBandStretch::applyParams() noexcept
{
    while (m_schedNext < m_schedCount && m_sched[size_t(m_schedNext)].first <= m_outCount)
        setSpeed(m_sched[size_t(m_schedNext++)].second);

    const double s = m_speed.load();
    if (s != m_appliedSpeed) { m_rb->setTimeRatio(1.0 / s); m_appliedSpeed = s; }
    const double p = PitchScaleFromSemitones(m_pitchSemis.load());
    if (p != m_appliedPitch) { m_rb->setPitchScale(p); m_appliedPitch = p; }
}

void RubberBandStretch::prime() noexcept
{
    // Rubber Band's documented real-time start: feed the preferred start pad
    // of silence, then drop the start delay from the output, so output frame 0
    // is exactly source frame 0 of the new position (no latency offset, no
    // smeared onset).
    m_padLeft = m_rb->getPreferredStartPad();
    m_toDrop = 0;
    if (!m_warming)
        while (m_padLeft > 0) padStep();                // cold start: all at once
    m_fadeIn = m_coldNoFade ? 0 : kFadeInFrames;   // after a count-in the music enters on its first sample
    m_coldNoFade = false;
    m_restorer.reset();
    m_limiter.reset();
    m_limiterSkip = useLimiter() ? size_t(PeakLimiter::kLookahead) : 0;
    m_tailFlushed = !useLimiter();
    m_needsPrime = false;
}

void RubberBandStretch::padStep() noexcept
{
    for (auto& ch : m_in) std::fill(ch.begin(), ch.end(), 0.0f);
    const size_t n = std::min(m_padLeft, m_inChunk);
    m_rb->process(m_inPtr.data(), n, false);
    ++m_rbCalls;
    m_padLeft -= n;
    if (m_padLeft == 0) {
        m_toDrop = m_rb->getStartDelay();
        m_startDelay = m_toDrop;
    }
}

void RubberBandStretch::feed(ISourceReader& src) noexcept
{
    size_t req = m_rb->getSamplesRequired();
    if (req == 0) req = 256;
    req = std::min(req, m_inChunk);
    const size_t got = src.pull(m_inter.data(), req);
    const int ch = m_channels;
    for (size_t i = 0; i < got; ++i)
        for (int c = 0; c < ch; ++c) m_in[size_t(c)][i] = m_inter[i * size_t(ch) + size_t(c)];
    m_restorer.pushInput(m_inter.data(), got);
    const bool final = got == 0 || (got < req && src.atEnd());
    m_rb->process(m_inPtr.data(), got, final);
    ++m_rbCalls;
    m_inputFed += int64_t(got);
    if (final) m_inputEnded = true;
}

void RubberBandStretch::produce(size_t maxFrames) noexcept
{
    // Stretcher output -> restorer FIFO (after dropping the start delay).
    const int avail = m_rb->available();
    if (avail <= 0) return;
    const size_t outCap = m_out[0].size();
    if (m_toDrop > 0) {
        const size_t n = std::min({size_t(avail), m_toDrop, outCap});
        m_toDrop -= m_rb->retrieve(m_outPtr.data(), n);
        return;
    }
    const size_t room = m_restorer.capacity() - m_restorer.queued();
    const size_t n = std::min({size_t(avail), maxFrames, outCap, room});
    if (n == 0) return;
    const size_t got = m_rb->retrieve(m_outPtr.data(), n);
    const bool noPitch = m_appliedPitch == 1.0;
    const bool active = m_appliedSpeed < 0.97 && noPitch;
    const bool unity = m_appliedSpeed == 1.0 && noPitch;
    m_restorer.pushOutput(m_out[0].data(), m_out[1].data(), got, m_prodSrc, m_appliedSpeed, active, unity);
    m_prodSrc += double(got) * m_appliedSpeed;
}

size_t RubberBandStretch::emit(size_t n, float* o, bool fadeOut) noexcept
{
    // restorer FIFO -> limiter -> drop the limiter's start-up delay -> fades -> o.
    // `n` frames are taken from the FIFO; returns frames written to o.
    const int ch = m_channels;
    float* t = m_tmp.data();
    if (n > 0) m_heard = m_restorer.pop(t, n) + m_appliedSpeed;
    if (useLimiter()) m_limiter.process(t, n, !m_restorer.bypassing());
    const size_t skip = std::min(m_limiterSkip, n);
    m_limiterSkip -= skip;
    const size_t w = n - skip;
    const float* src = t + skip * size_t(ch);
    for (size_t i = 0; i < w; ++i) {
        float g = 1.0f;
        if (fadeOut) g = float(w - i) / (float(w) + 1.0f);
        else if (m_fadeIn > 0) { g = 1.0f - float(m_fadeIn) / float(kFadeInFrames + 1); --m_fadeIn; }
        for (int c = 0; c < ch; ++c) o[i * size_t(ch) + size_t(c)] = src[i * size_t(ch) + size_t(c)] * g;
    }
    m_outCount += int64_t(w);
    if (w > 0 && !fadeOut) m_warming = false;
    return w;
}

size_t RubberBandStretch::process(ISourceReader& src, float* out, size_t frames) noexcept
{
    if (!m_rb) return src.pull(out, frames);
    const int ch = m_channels;
    const size_t outCap = m_tmp.size() / size_t(ch);
    size_t produced = 0;

    // Callbacks arriving back to back = playing; a gap (paused, first play,
    // offline render start) = cold start.
    const auto now = std::chrono::steady_clock::now();
    const bool live = m_lastProcess.time_since_epoch().count() != 0 && now - m_lastProcess < kLiveGap;
    m_lastProcess = now;
    m_rbCalls = 0;

    if (m_resetPending) {
        // A seek while playing re-primes within a per-callback budget (a few
        // ms of silence at the jump point instead of one ~10 ms CPU spike);
        // a cold start primes at once, so renders start exactly on time.
        m_warming = live && !m_needsPrime;
        if (m_warming) {
            // Fade out a few ms of what the old stream still has queued instead
            // of cutting it: no click on seek.
            const size_t n = std::min({m_restorer.ready(true), kFadeOutFrames, frames, outCap});
            if (n > 0) produced = emit(n, out, true);
        }
        m_rb->reset();
        m_needsPrime = true;
        m_resetPending = false;
        m_inputEnded = false;
        m_inputFed = 0;
        m_heard = 0.0;
        m_prodSrc = 0.0;
        m_outCount = 0;
        m_schedNext = 0;
        m_toDrop = 0;
    }

    applyParams();
    if (m_needsPrime) prime();
    m_restorer.growDelay(frames / 2 + 1);

    int guard = 0;
    while (produced < frames && ++guard < 100000) {
        size_t want = frames - produced;
        if (m_schedNext < m_schedCount) {
            const int64_t until = m_sched[size_t(m_schedNext)].first - m_outCount;
            if (until > 0) want = std::min<size_t>(want, size_t(until));
        }
        applyParams();

        const int avail = m_rb->available();
        const bool drained = avail < 0;                 // source ended and everything retrieved
        const size_t ready = m_restorer.ready(drained);
        if (ready > 0) {
            // Take the limiter's start-up delay from the FIFO on top of `want`.
            const size_t n = std::min({ready, want + m_limiterSkip, outCap});
            produced += emit(n, out + produced * size_t(ch), false);
            continue;
        }
        if (drained) {
            if (!m_tailFlushed) {                       // push the limiter's last frames out
                m_tailFlushed = true;
                const size_t n = std::min(size_t(PeakLimiter::kLookahead), want);
                std::fill(m_tmp.begin(), m_tmp.begin() + ptrdiff_t(n * size_t(ch)), 0.0f);
                if (useLimiter()) m_limiter.process(m_tmp.data(), n);
                std::copy(m_tmp.begin(), m_tmp.begin() + ptrdiff_t(n * size_t(ch)), out + produced * size_t(ch));
                produced += n;
                m_outCount += int64_t(n);
            }
            break;
        }
        if (m_padLeft > 0) {                            // re-priming after a live seek
            if (m_warming && m_rbCalls >= kWarmBudget) break;   // rest next callback
            padStep();
            continue;
        }
        if (avail > 0) {
            // Enough to cover the request plus the restorer's delay.
            produce(want + m_limiterSkip);
            continue;
        }
        if (m_warming && !m_inputEnded && m_rbCalls >= kWarmBudget) break;
        if (m_inputEnded) {
            // Final block given but Rubber Band not yet reporting drained:
            // nothing more will arrive; flush the FIFO.
            const size_t rest = m_restorer.ready(true);
            if (rest == 0) break;
            const size_t n = std::min({rest, want + m_limiterSkip, outCap});
            produced += emit(n, out + produced * size_t(ch), false);
            continue;
        }
        feed(src);
    }

    if (m_warming && produced < frames) {                // still re-priming: silence
        std::fill(out + produced * size_t(ch), out + frames * size_t(ch), 0.0f);
        produced = frames;
    }
    m_latency = std::max<int64_t>(0, m_inputFed - int64_t(std::llround(m_heard)));
    return produced;
}

// ---------------------------------------------------------------------------

RubberBandStretch* AsRubberBand(ITimeStretch& ts) noexcept
{
    return dynamic_cast<RubberBandStretch*>(&ts);
}

TimeStretchPtr CreateTimeStretch(const StretchConfig& cfg)
{
    if (cfg.passthrough) return std::make_unique<PassthroughStretch>();
    return std::make_unique<RubberBandStretch>(cfg);
}

TimeStretchPtr CreateDefaultTimeStretch()
{
    return CreateTimeStretch(StretchConfig{});
}

} // namespace rm
