#include "audio/PlaybackEngine.h"
#include "app/Log.h"
#include "rt/RtThread.h"
#include "stretch/TimeStretch.h"

#include <miniaudio.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace rm {

size_t BufferSource::read(int64_t pos, float* dst, size_t frames) noexcept
{
    if (!m_data || pos < 0) return 0;
    const int64_t len = m_data->frames();
    if (pos >= len) return 0;
    const size_t n = size_t(std::min<int64_t>(int64_t(frames), len - pos));
    std::memcpy(dst, m_data->samples.data() + pos * kChannels, n * kChannels * sizeof(float));
    return n;
}

// ---------------------------------------------------------------------------
// Reader: the read head over the source, applying loop decisions.
// ---------------------------------------------------------------------------
class PlaybackEngine::Reader final : public ISourceReader {
public:
    // The source as the reader (and the loop's seam crossfade) sees it: through the source filter.
    struct Filtered final : IAudioSource {
        IAudioSource* inner = nullptr;
        ISourceFilter* filter = nullptr;
        int sampleRate() const noexcept override { return inner->sampleRate(); }
        int64_t length() const noexcept override { return inner->length(); }
        size_t read(int64_t pos, float* dst, size_t frames) noexcept override { return filter->read(*inner, pos, dst, frames); }
    };
    IAudioSource* source = nullptr;
    ISourceFilter* filter = nullptr;
    Filtered filtered;
    ILoopController* loop = nullptr;
    int64_t pos = 0;
    bool ended = false;
    bool discontinuity = false;
    bool barrier = false;          // stopped before a loop jump for a count-in
    int64_t barrierTo = 0;         // where that jump goes
    int64_t jumpCount = 0;         // jumps taken (a pass end measured from a count-in start is only exact without one)

    size_t pull(float* dst, size_t frames) noexcept override
    {
        if (!source || barrier) return 0;
        IAudioSource* in = source;
        if (filter) { filtered.inner = source; filtered.filter = filter; in = &filtered; }
        size_t done = 0;
        int jumps = 0;
        while (done < frames) {
            const int64_t want = int64_t(frames - done);
            LoopDecision d = loop ? loop->decide(pos, want) : LoopDecision{want, -1};
            const int64_t n = std::clamp<int64_t>(d.readable, 0, want);
            if (n > 0) {
                const size_t got = in->read(pos, dst + done * kChannels, size_t(n));
                if (loop && got) loop->processRead(*in, pos, dst + done * kChannels, got);
                pos += int64_t(got);
                done += got;
                if (int64_t(got) < n) {           // hit end of source
                    if (d.jumpTo < 0) { ended = true; break; }
                }
            }
            if (d.jumpTo >= 0 && d.readable <= want) {
                if (loop && loop->countInBeforeJump(pos, d.jumpTo)) {
                    // Count-in between passes: end the stream here (the stretcher
                    // drains its tail); the engine takes the jump after the clicks.
                    barrier = true;
                    barrierTo = d.jumpTo;
                    ended = true;
                    break;
                }
                if (loop) loop->onJump(pos, d.jumpTo);
                pos = d.jumpTo;
                ++jumpCount;
                discontinuity = true;
                ended = false;
                if (++jumps > 8) break;           // degenerate (zero-length) loop guard
            } else if (n == 0) {
                ended = pos >= source->length();
                break;
            }
        }
        return done;
    }
    int64_t position() const noexcept override { return pos; }
    bool atEnd() const noexcept override { return ended; }
    bool consumeDiscontinuity() noexcept override { bool d = discontinuity; discontinuity = false; return d; }
};

// One render-ahead FIFO block (written by the render thread, read by the device callback).
struct PlaybackEngine::Slot {
    float data[kSlotFrames * kChannels];
    uint32_t frames = 0;
    uint32_t epoch = 0;          // m_epoch when rendered (stale after a flush)
    uint32_t gen = 0;            // m_seekGen when rendered (stale playhead after a seek)
    int64_t playhead = 0;        // audible position after this block (-1: unchanged)
    bool end = false;            // the source ended in this block
    int64_t ciHeard = -1;        // count-in frames done after this block (-1: none in progress)
    uint32_t ciOff = 0, ciLen = 0;   // frames holding count-in clicks (they bypass the output stage)
};

// ---------------------------------------------------------------------------

static void DataCallback(ma_device* dev, void* out, const void*, ma_uint32 frames)
{
    static_cast<PlaybackEngine*>(dev->pUserData)->renderBlock(static_cast<float*>(out), frames);
}

PlaybackEngine::PlaybackEngine()
    : m_stretch(CreateDefaultTimeStretch()), m_reader(std::make_unique<Reader>()), m_slots(std::make_unique<Slot[]>(kSlots))
{
    m_stage.assign(4 * kMaxBlock * kChannels, 0.0f);
    m_clickBuf.assign(size_t(kSlotFrames) * 8 * kChannels, 0.0f);
    m_stretch->prepare(kEngineSampleRate, kChannels, kMaxBlock);
    // First touch of the FIFO here, not in the first callback.
    for (uint32_t i = 0; i < kSlots; ++i) std::memset(m_slots[i].data, 0, sizeof m_slots[i].data);
}

PlaybackEngine::~PlaybackEngine()
{
    closeDevice();
    stopRenderAhead();
}

bool PlaybackEngine::openDevice()
{
    if (m_device || m_lowOut) return true;
    // Round 13 iteration 3: on Windows the low-latency output (LowLatencyOutput.h): a Focus tuning step reaches the
    // system mixer at its next pass instead of behind a full client buffer. RIFFRIDER_AUDIO=portable selects the
    // portable device layer below (comparison, troubleshooting).
    const char* pick = std::getenv("RIFFRIDER_AUDIO");
    if (!(pick && std::strcmp(pick, "portable") == 0)) {
        auto lo = std::make_unique<LowLatencyOutput>();
        startRenderAhead();
        if (lo->open(kEngineSampleRate, [](void* u, float* out, uint32_t n) { static_cast<PlaybackEngine*>(u)->renderBlock(out, n); },
                     this)) {
            m_lowOut = std::move(lo);
            m_deviceName = m_lowOut->deviceName();
            Log("audio: device '%s' @ %d Hz, low-latency shared stream: engine period %u frames, buffer %u, kept %u + %u frames, "
                "top-up %.1f ms after the period, render-ahead %.0f ms",
                m_deviceName.c_str(), kEngineSampleRate, m_lowOut->periodFrames(), m_lowOut->bufferFrames(), m_lowOut->periodFrames(),
                m_lowOut->marginFrames(), m_lowOut->delayMs(), 1000.0 * double(aheadTarget()) / std::max(1, m_sampleRate.load()));
            return true;
        }
        stopRenderAhead();
        Log("audio: low-latency output not available, using the portable device layer");
    }
    auto* dev = new ma_device;
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = kChannels;
    cfg.sampleRate = kEngineSampleRate;         // miniaudio resamples to the device rate if needed
    cfg.periodSizeInMilliseconds = 10;
    // Round 13 iteration 2: two periods (20 ms) in the device's buffer instead of miniaudio's default three. The callback
    // only copies from the render-ahead FIFO (and runs the Focus output stage, well under 1 ms), so it never needs the
    // third period's slack, and whatever the callback writes (a Focus tuning step) is heard ~10 ms sooner. Measured with
    // WASAPI loopback: callback to sound 20-35 ms with two periods, 42-52 ms with three (this laptop, shared mode).
    cfg.periods = 2;
    cfg.dataCallback = DataCallback;
    cfg.pUserData = this;
    cfg.wasapi.usage = ma_wasapi_usage_pro_audio;   // MMCSS "Pro Audio" for the device thread (Windows)
    if (ma_device_init(nullptr, &cfg, dev) != MA_SUCCESS) {
        delete dev;
        Log("audio: no playback device available (headless mode)");
        return false;
    }
    char name[256] = {};
    ma_device_get_name(dev, ma_device_type_playback, name, sizeof(name), nullptr);
    m_deviceName = name;
    startRenderAhead();
    if (ma_device_start(dev) != MA_SUCCESS) {
        ma_device_uninit(dev);
        delete dev;
        stopRenderAhead();
        Log("audio: failed to start device");
        return false;
    }
    m_device = dev;
    Log("audio: device '%s' @ %u Hz, period %u frames x %u, render-ahead %.0f ms", m_deviceName.c_str(), dev->playback.internalSampleRate,
        dev->playback.internalPeriodSizeInFrames, dev->playback.internalPeriods,
        1000.0 * double(aheadTarget()) / std::max(1, m_sampleRate.load()));
    return true;
}

void PlaybackEngine::closeDevice()
{
    if (m_lowOut) {
        const uint64_t late = m_lowOut->lateCount();
        const uint32_t margin = m_lowOut->marginFrames();
        const double delay = m_lowOut->delayMs();
        const uint32_t minPad = m_lowOut->minPadFrames();
        const double gap = double(m_lowOut->maxPeriodGapUs()), wake = double(m_lowOut->maxWakeLateUs());
        m_lowOut->close();          // joins the render thread: no callback runs after this
        m_lowOut.reset();
        stopRenderAhead();
        Log("audio: low-latency output closed (late top-ups %llu, margin %u frames, delay %.1f ms; least held %u frames, longest "
            "period gap %.1f ms, latest wake %.1f ms)", (unsigned long long)late, margin, delay, minPad, gap / 1000.0, wake / 1000.0);
        return;
    }
    if (!m_device) return;
    ma_device_uninit(m_device);     // blocks until the callback has returned
    delete m_device;
    m_device = nullptr;
    stopRenderAhead();
}

// ---------------------------------------------------------------------------
// Render-ahead thread
// ---------------------------------------------------------------------------
void PlaybackEngine::startRenderAhead()
{
    if (m_worker.joinable()) return;
    {
        std::lock_guard lock(m_graphMutex);
        m_slotR.store(m_slotW.load());
        m_fifoFrames = 0;
        m_readOffset = 0;
        m_audioGen = m_seekGen.load() & 0xFFFFFF;
        m_waitFrames = 0;
        m_audible = false;
        flushAhead();
    }
    m_workerStop = false;
    m_renderAhead = true;
    m_worker = std::thread([this] { workerLoop(); });
}

void PlaybackEngine::stopRenderAhead()
{
    if (!m_worker.joinable()) return;
    m_renderAhead = false;
    m_workerStop = true;
    wakeWorker();
    m_worker.join();
}

void PlaybackEngine::setRenderAheadMs(double ms)
{
    m_aheadMs = std::clamp(ms, 20.0, 300.0);
    wakeWorker();
}

int64_t PlaybackEngine::aheadTarget() const noexcept
{
    // kDefaultAheadMs, and at least two callbacks plus one block for devices
    // with longer periods.
    const int sr = m_sampleRate.load();
    const int64_t block = std::clamp<int64_t>(sr / 100, 64, kSlotFrames);
    const int64_t cb = m_lastCallbackFrames.load(std::memory_order_relaxed);
    const int64_t want = int64_t(m_aheadMs.load(std::memory_order_relaxed) * 0.001 * sr);
    // An output stage that looks ahead into the FIFO (round 13 iteration 2) gets that much more queued.
    const IOutputStage* st = m_outStage.load(std::memory_order_acquire);
    const int64_t look = st ? std::max<int64_t>(0, st->lookaheadFrames()) : 0;
    return std::min<int64_t>(std::max<int64_t>(want, 2 * cb + block) + look, int64_t(kSlots - 2) * block);
}

int64_t PlaybackEngine::fillTarget() const noexcept
{
    // How far the render thread fills the FIFO. Around an every-pass count-in it runs further ahead
    // (kCountInAheadMs): from shortly before the read head stops at B (the stretcher's whole tail is
    // drained in one block there: ~45 ms of CPU at 50 % with a stem soloed, measured with --rt-bench-csv)
    // through the clicks (cheap) to the music's cold start after them. Those blocks are then paid from
    // that reserve instead of the 60 ms target. The device still starts after aheadTarget() (no added
    // start latency); a speed / pitch change in that window is heard up to kCountInAheadMs later.
    const int64_t t = aheadTarget();
    if (m_ciRemainingPub.load(std::memory_order_relaxed) <= 0 && !m_nearCountIn.load(std::memory_order_relaxed)) return t;
    const int sr = m_sampleRate.load();
    const int64_t block = std::clamp<int64_t>(sr / 100, 64, kSlotFrames);
    return std::min<int64_t>(std::max<int64_t>(t, int64_t(kCountInAheadMs * 0.001 * sr)), int64_t(kSlots - 2) * block);
}

void PlaybackEngine::setRenderTimingSink(float* buf, size_t cap, std::atomic<size_t>* n) noexcept
{
    m_timingBuf = nullptr;
    m_timingN = n;
    m_timingCap = cap;
    m_timingBuf = buf;
}

void PlaybackEngine::wakeWorker() noexcept
{
    // seq_cst pairs with workerLoop(): either the render thread sees the new
    // sequence before it sleeps, or we see it sleeping and wake it. The kernel
    // call is made only when it actually sleeps.
    m_wakeSeq.fetch_add(1);
    if (m_workerSleeping.load()) m_wakeSeq.notify_one();
}

void PlaybackEngine::flushAhead()
{
    m_epoch.fetch_add(1, std::memory_order_release);
    m_endQueued = false;
}

bool PlaybackEngine::workerWants() const noexcept
{
    return m_playing.load() && !m_offline.load() && (m_pendingSeek.load() != kNoSeek || !m_endQueued.load()) &&
           m_slotW.load(std::memory_order_relaxed) - m_slotR.load(std::memory_order_acquire) < kSlots - 1 &&
           m_fifoFrames.load() < fillTarget();
}

bool PlaybackEngine::renderSlot()
{
    std::unique_lock lock(m_graphMutex);
    if (!workerWants() || !m_source) return false;
    const auto t0 = std::chrono::steady_clock::now();
    const double c0 = m_timingBuf.load(std::memory_order_relaxed) ? rt::ThreadCpuMicros() : 0.0;
    const uint32_t w = m_slotW.load(std::memory_order_relaxed);
    Slot& s = m_slots[w % kSlots];
    s.epoch = m_epoch.load(std::memory_order_relaxed);     // only changes under the graph mutex
    const uint32_t block = uint32_t(std::clamp(m_sampleRate.load() / 100, 64, int(kSlotFrames)));
    int64_t ph = -1;
    bool ended = false, seeked = false, counting = false;
    m_blockFrames = block;
    if (m_filter) m_filter->setOutputStageActive(m_outStage.load(std::memory_order_acquire) != nullptr);
    renderChunk(s.data, block, ph, ended, seeked, counting, false);
    s.ciOff = uint32_t(std::min<size_t>(m_chunkCiLo, block));
    s.ciLen = uint32_t(std::min<size_t>(m_chunkCiHi, block) - s.ciOff);
    if (seeked && !counting) {
        m_endQueued = false;
        // A seek while playing: the stretcher's first block is a short fade of
        // its stale queue followed by silence while it re-primes. That queue
        // continues from where the render thread was (ahead of the listener),
        // not from what was heard -- the callback has already faded that out --
        // so it becomes silence. (A cold start has audio in the second half:
        // left as it is.)
        bool tailSilent = true;
        for (size_t i = size_t(block / 2) * kChannels; i < size_t(block) * kChannels && tailSilent; ++i)
            tailSilent = s.data[i] == 0.0f;
        if (tailSilent) std::memset(s.data, 0, size_t(block) * kChannels * sizeof(float));
    }
    s.gen = m_renderGen;
    s.frames = block;
    s.playhead = ph;
    s.end = ended;
    s.ciHeard = m_ciAfterChunk;
    if (ended) m_endQueued = true;
    m_slotW.store(w + 1, std::memory_order_release);
    m_fifoFrames.fetch_add(block);
    lock.unlock();

    if (float* buf = m_timingBuf.load(std::memory_order_acquire)) {
        if (auto* n = m_timingN.load()) {
            const size_t i = n->load(std::memory_order_relaxed);
            if (2 * i + 1 < m_timingCap.load()) {
                buf[2 * i] = float(std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count());
                buf[2 * i + 1] = float(rt::ThreadCpuMicros() - c0);
                n->store(i + 1, std::memory_order_release);
            }
        }
    }
    return true;
}

void PlaybackEngine::workerLoop()
{
    rt::AudioThreadScope prio;          // same scheduling class as the device thread
    while (!m_workerStop.load()) {
        const uint32_t seq = m_wakeSeq.load();
        if (workerWants() && renderSlot()) continue;
        if (m_workerStop.load()) break;
        m_workerSleeping.store(true);
        if (m_wakeSeq.load() == seq) m_wakeSeq.wait(seq);
        m_workerSleeping.store(false);
    }
}

// Audio thread: release FIFO block r unplayed.
void PlaybackEngine::dropSlot(uint32_t r) noexcept
{
    m_fifoFrames.fetch_sub(int64_t(m_slots[r % kSlots].frames - m_readOffset));
    m_readOffset = 0;
    m_slotR.store(r + 1, std::memory_order_release);
}

// Audio thread: drop blocks rendered before the last flush or the latest seek.
void PlaybackEngine::dropStale(uint32_t epoch, uint32_t gen) noexcept
{
    for (;;) {
        const uint32_t r = m_slotR.load(std::memory_order_relaxed);
        if (r == m_slotW.load(std::memory_order_acquire)) return;
        const Slot& s = m_slots[r % kSlots];
        if (s.epoch == epoch && s.gen == gen) return;
        dropSlot(r);
    }
}

// Audio thread (render-ahead): copy from the FIFO. Lock-free, no allocation.
void PlaybackEngine::consume(float* out, uint32_t frames) noexcept
{
    constexpr uint32_t kSeekFade = 256;     // 5.8 ms, as the stretcher's own seek fade
    m_lastCallbackFrames.store(std::min<uint32_t>(frames, kSlotFrames * 4), std::memory_order_relaxed);
    const uint32_t epoch = m_epoch.load(std::memory_order_acquire);
    const uint32_t gen = m_seekGen.load(std::memory_order_acquire) & 0xFFFFFF;
    const int64_t block = std::clamp<int64_t>(m_sampleRate.load() / 100, 64, kSlotFrames);
    size_t done = 0;
    // Output stage bookkeeping (round 13 iteration 2): clicks are taken out of `out` while it runs.
    m_cbStage = frames <= m_clickBuf.size() / kChannels ? m_outStage.load(std::memory_order_acquire) : nullptr;
    m_cbClicks = m_cbStream = m_cbBreakAfter = false;
    m_cbEpoch = epoch;
    m_cbGen = gen;

    if (gen != m_audioGen) {
        // Seek requested since the last callback. Fade out what was queued
        // before it (it continues exactly what the listener heard), then wait
        // for ~30 ms of the new position before starting it.
        if (m_audible && m_playing.load()) {
            const uint32_t len = std::min(kSeekFade, frames);
            uint32_t i = 0;
            while (i < len) {
                const uint32_t r = m_slotR.load(std::memory_order_relaxed);
                if (r == m_slotW.load(std::memory_order_acquire)) break;
                const Slot& s = m_slots[r % kSlots];
                if (s.epoch != epoch || s.gen != m_audioGen) break;
                const uint32_t n = std::min(len - i, s.frames - m_readOffset);
                for (uint32_t k = 0; k < n; ++k) {
                    const float g = float(len - (i + k)) / (float(len) + 1.0f);
                    for (int c = 0; c < kChannels; ++c)
                        out[size_t(i + k) * kChannels + c] = s.data[size_t(m_readOffset + k) * kChannels + c] * g;
                }
                takeClicks(s, m_readOffset, n, out, i);
                m_cbStream = true;
                m_readOffset += n;
                i += n;
                m_fifoFrames.fetch_sub(n);
                if (m_readOffset == s.frames) { m_readOffset = 0; m_slotR.store(r + 1, std::memory_order_release); }
            }
            if (i < len) std::memset(out + size_t(i) * kChannels, 0, size_t(len - i) * kChannels * sizeof(float));
            done = len;
        }
        m_audioGen = gen;
        m_waitFrames = std::max(m_waitFrames, std::min(aheadTarget(), 3 * block));
        m_cbBreakAfter = true;                         // what follows is the new position
    }
    if (const uint32_t r0 = m_slotR.load(std::memory_order_relaxed); r0 != m_slotW.load(std::memory_order_acquire)) {
        const Slot& s0 = m_slots[r0 % kSlots];
        if (s0.epoch != epoch || s0.gen != gen) m_stageBreak = true;   // flushed: the stream starts over
    }
    dropStale(epoch, gen);

    auto silenceRest = [&] {
        if (done < frames) std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
    };
    if (m_fadeOutReq.load(std::memory_order_acquire)) {
        // pauseFaded(): fade what is queued (it continues exactly what was heard) to silence, then pause.
        bool faded = false;
        if (m_playing.load() && m_audible && m_waitFrames == 0) {
            const uint32_t len = std::min<uint32_t>(kSeekFade, uint32_t(frames - done));
            uint32_t i = 0;
            while (i < len) {
                const uint32_t r = m_slotR.load(std::memory_order_relaxed);
                if (r == m_slotW.load(std::memory_order_acquire)) break;
                const Slot& s = m_slots[r % kSlots];
                if (s.epoch != epoch || s.gen != gen) { dropSlot(r); continue; }
                const uint32_t n = std::min(len - i, s.frames - m_readOffset);
                for (uint32_t k = 0; k < n; ++k) {
                    const float g = float(len - (i + k)) / (float(len) + 1.0f);
                    for (int c = 0; c < kChannels; ++c)
                        out[(done + i + k) * kChannels + c] = s.data[size_t(m_readOffset + k) * kChannels + c] * g;
                }
                takeClicks(s, m_readOffset, n, out, done + i);
                m_cbStream = true;
                m_readOffset += n;
                i += n;
                m_fifoFrames.fetch_sub(n);
                if (m_readOffset == s.frames) { m_readOffset = 0; m_slotR.store(r + 1, std::memory_order_release); }
            }
            done += i;
            faded = true;
        }
        silenceRest();
        m_playing = false;
        m_audible = false;
        m_cbBreakAfter = true;
        m_fadeOutPlayed.store(faded, std::memory_order_relaxed);
        m_fadeOutReq.store(false, std::memory_order_release);
        return;
    }
    if (!m_playing.load()) {
        silenceRest();
        m_audible = false;
        return;
    }
    if (m_prerolling.exchange(false)) m_waitFrames = std::max(m_waitFrames, aheadTarget());
    if (m_waitFrames > 0) {
        // After play() or a seek: start once enough is queued (the render
        // thread pays any cold start / re-priming meanwhile).
        if (m_fifoFrames.load() >= m_waitFrames || m_endQueued.load()) {
            m_waitFrames = 0;
        } else {
            silenceRest();
            m_audible = false;
            m_stageBreak = true;                       // the music starts again after silence
            wakeWorker();
            return;
        }
    }
    if (const int64_t q = m_fifoFrames.load(); q < m_minAhead.load(std::memory_order_relaxed))
        m_minAhead.store(q, std::memory_order_relaxed);
    while (done < frames) {
        const uint32_t r = m_slotR.load(std::memory_order_relaxed);
        if (r == m_slotW.load(std::memory_order_acquire)) {          // FIFO empty
            silenceRest();
            if (!m_endQueued.load()) m_underruns.fetch_add(1, std::memory_order_relaxed);
            break;
        }
        const Slot& s = m_slots[r % kSlots];
        if (s.epoch != epoch || s.gen != gen) { dropSlot(r); m_stageBreak = true; continue; }   // flushed / sought meanwhile
        const uint32_t n = std::min<uint32_t>(uint32_t(frames - done), s.frames - m_readOffset);
        std::memcpy(out + done * kChannels, s.data + size_t(m_readOffset) * kChannels, size_t(n) * kChannels * sizeof(float));
        takeClicks(s, m_readOffset, n, out, done);
        m_cbStream = true;
        m_readOffset += n;
        done += n;
        m_fifoFrames.fetch_sub(n);
        if (m_readOffset == s.frames) {
            if (s.playhead >= 0 && m_pendingSeek.load() == kNoSeek) m_playhead = s.playhead;
            m_ciHeard.store(s.ciHeard, std::memory_order_relaxed);
            const bool end = s.end;
            m_readOffset = 0;
            m_slotR.store(r + 1, std::memory_order_release);
            if (end) {
                silenceRest();
                m_playing = false;
                m_playhead = m_length.load();
                if (onEndReached) onEndReached();
                break;
            }
        }
    }
    m_audible = true;
    wakeWorker();
}

// Audio thread: frames [from, from + n) of slot s were just copied to out[at..]; move its count-in clicks (if any) into
// the click buffer so the output stage never processes them (runOutputStage adds them back after it).
void PlaybackEngine::takeClicks(const Slot& s, uint32_t from, uint32_t n, float* out, size_t at) noexcept
{
    if (!m_cbStage || s.ciLen == 0) return;
    const uint32_t a = std::max(from, s.ciOff), b = std::min(from + n, s.ciOff + s.ciLen);
    if (a >= b) return;
    if (!m_cbClicks) {
        std::memset(m_clickBuf.data(), 0, m_clickBuf.size() * sizeof(float));
        m_cbClicks = true;
    }
    const size_t off = at + size_t(a - from);
    std::memcpy(m_clickBuf.data() + off * kChannels, out + off * kChannels, size_t(b - a) * kChannels * sizeof(float));
    std::memset(out + off * kChannels, 0, size_t(b - a) * kChannels * sizeof(float));
}

// Audio thread: the FIFO after the read head, for an output stage's look-ahead (the slots between the read and the
// write index are not touched by the render thread). Stops at a stale slot (a flush or seek since this callback).
size_t PlaybackEngine::peekAhead(int64_t offset, float* dst, size_t n) const noexcept
{
    size_t got = 0;
    uint32_t r = m_slotR.load(std::memory_order_relaxed);
    const uint32_t w = m_slotW.load(std::memory_order_acquire);
    int64_t skip = offset + int64_t(m_readOffset);
    while (got < n && r != w) {
        const Slot& s = m_slots[r % kSlots];
        if (s.epoch != m_cbEpoch || s.gen != m_cbGen) break;
        if (skip >= int64_t(s.frames)) { skip -= int64_t(s.frames); ++r; continue; }
        const uint32_t from = uint32_t(skip);
        const uint32_t k = uint32_t(std::min<int64_t>(int64_t(n - got), int64_t(s.frames) - skip));
        std::memcpy(dst + got * kChannels, s.data + size_t(from) * kChannels, size_t(k) * kChannels * sizeof(float));
        if (s.ciLen > 0) {                                  // clicks read as silence
            const uint32_t a = std::max(from, s.ciOff), b = std::min(from + k, s.ciOff + s.ciLen);
            if (a < b) std::memset(dst + (got + (a - from)) * kChannels, 0, size_t(b - a) * kChannels * sizeof(float));
        }
        got += k;
        skip = 0;
        ++r;
    }
    return got;
}

void PlaybackEngine::runOutputStage(float* out, uint32_t frames) noexcept
{
    IOutputStage* st = m_cbStage;
    if (!st) return;
    if (m_cbStream) {
        if (m_stageBreak) { st->reset(); m_stageBreak = false; }
        struct Ahead final : IAheadReader {
            const PlaybackEngine* e;
            explicit Ahead(const PlaybackEngine* x) : e(x) {}
            size_t peek(int64_t offset, float* dst, size_t n) const noexcept override { return e->peekAhead(offset, dst, n); }
        } ahead(this);
        st->process(out, frames, ahead);
    }
    if (m_cbClicks)
        for (size_t i = 0, m = size_t(frames) * kChannels; i < m; ++i) out[i] += m_clickBuf[i];
    if (m_cbBreakAfter) m_stageBreak = true;
}

void PlaybackEngine::setOutputStage(OutputStagePtr s)
{
    m_outStage.store(s.get(), std::memory_order_release);
    m_outStageHold[1] = std::move(m_outStageHold[0]);
    m_outStageHold[0] = std::move(s);
    wakeWorker();
}

// ---------------------------------------------------------------------------
// Graph and transport
// ---------------------------------------------------------------------------
void PlaybackEngine::setSource(AudioSourcePtr src)
{
    m_playing = false;
    std::lock_guard lock(m_graphMutex);
    m_source = std::move(src);
    m_reader->source = m_source.get();
    if (m_filter) m_filter->sourceChanged();
    m_reader->pos = 0;
    m_reader->ended = false;
    m_reader->barrier = false;
    m_ciPendingFrames = 0;
    m_segExact = false;
    stopStage();
    m_ciCancel = true;
    m_length = m_source ? m_source->length() : 0;
    m_sampleRate = m_source ? m_source->sampleRate() : kEngineSampleRate;
    m_stretch->prepare(m_sampleRate, kChannels, kMaxBlock);
    m_pendingSeek = kNoSeek;
    m_renderGen = nextSeekGen();
    m_playhead = 0;
    flushAhead();
}

void PlaybackEngine::swapSource(AudioSourcePtr src, int64_t seekTo)
{
    AudioSourcePtr old;
    {
        std::lock_guard lock(m_graphMutex);
        old = std::move(m_source);
        m_source = std::move(src);
        m_reader->source = m_source.get();
        if (m_filter) m_filter->sourceChanged();
        const int64_t len = m_source ? m_source->length() : 0;
        m_length = len;
        const bool playing = m_playing.load();
        auto moveHead = [&](int64_t to) {           // paused: apply now, drop what render-ahead queued
            stopStage();
            m_segExact = false;
            m_reader->pos = to;
            m_reader->ended = false;
            m_reader->barrier = false;
            m_stretch->reset();
            flushAhead();
        };
        if (seekTo >= 0) {
            seekTo = std::clamp<int64_t>(seekTo, 0, len);
            m_playhead = seekTo;
            // An edit moving the playhead is a plain seek (never a count-in).
            const uint32_t gen = nextSeekGen();
            if (playing) {
                m_pendingSeek.store(PackSeek(gen, seekTo), std::memory_order_seq_cst);
            } else {
                m_pendingSeek = kNoSeek;
                m_renderGen = gen;
                moveHead(seekTo);
            }
        } else {
            if (m_reader->pos > len) {
                m_reader->pos = len;
                m_playhead = std::min<int64_t>(m_playhead.load(), len);
            }
            // Render-ahead while paused: the FIFO holds the old audio and the read head is ahead
            // of what was heard; resume from the playhead on the new audio instead.
            if (!playing && m_worker.joinable()) moveHead(std::clamp<int64_t>(m_playhead.load(), 0, len));
        }
    }
    wakeWorker();
    // `old` (possibly the last owner of a whole song) is freed here, outside the graph lock.
}

AudioSourcePtr PlaybackEngine::source() const { std::lock_guard lock(m_graphMutex); return m_source; }

void PlaybackEngine::setTimeStretch(TimeStretchPtr ts)
{
    if (!ts) ts = CreateDefaultTimeStretch();
    ts->prepare(m_sampleRate, kChannels, kMaxBlock);
    std::lock_guard lock(m_graphMutex);
    ts->setSpeed(m_stretch ? m_stretch->speed() : 1.0);
    m_stretch = std::move(ts);
    flushAhead();
}

void PlaybackEngine::setLoopController(LoopControllerPtr lc)
{
    std::lock_guard lock(m_graphMutex);
    m_loop = std::move(lc);
    m_reader->loop = m_loop.get();
}

LoopControllerPtr PlaybackEngine::loopController() const { std::lock_guard lock(m_graphMutex); return m_loop; }

void PlaybackEngine::setSourceFilter(SourceFilterPtr f)
{
    SourceFilterPtr old;
    {
        std::lock_guard lock(m_graphMutex);
        old = std::move(m_filter);
        m_filter = std::move(f);
        m_reader->filter = m_filter.get();
        if (m_filter) m_filter->sourceChanged();
    }
}

void PlaybackEngine::setCountIn(CountInPtr ci)
{
    std::lock_guard lock(m_graphMutex);
    m_countIn = std::move(ci);
    m_ciPendingFrames = 0;
    m_ciCancel = true;
}

int64_t PlaybackEngine::countInFramesForStart() const
{
    CountInPtr ci;
    {
        std::lock_guard lock(m_graphMutex);
        ci = m_countIn;
    }
    return ci ? ci->plan(ICountIn::Trigger::Play, position(), m_stretch->speed()).frames : 0;
}

bool PlaybackEngine::armCountIn(ICountIn::Trigger t, int64_t pos, uint32_t seekGen, int64_t& start)
{
    CountInPtr ci;
    {
        std::lock_guard lock(m_graphMutex);
        ci = m_countIn;
    }
    if (!ci) return false;
    const ICountIn::Plan p = ci->plan(t, pos, m_stretch->speed());
    if (p.frames <= 0) return false;
    start = std::clamp<int64_t>(p.startPos >= 0 ? p.startPos : pos, 0, m_length.load());
    m_ciPendingPos.store(start, std::memory_order_relaxed);
    m_ciPendingTrigger.store(int(t), std::memory_order_relaxed);
    m_ciPendingGen.store(seekGen, std::memory_order_relaxed);
    m_ciPendingFrames.store(p.frames, std::memory_order_seq_cst);
    return true;
}

void PlaybackEngine::play()
{
    if (m_length.load() <= 0) return;
    if (position() >= m_length.load()) seek(0);
    if (!m_playing.load()) {
        m_freshStart = true;
        int64_t start = 0;
        if (armCountIn(ICountIn::Trigger::Play, position(), kNoGen, start)) {
            m_playhead = start;
            // Render-ahead: what was queued before the pause continues the old
            // position; the count-in restarts at `start` instead.
            if (m_worker.joinable()) {
                std::lock_guard lock(m_graphMutex);
                flushAhead();
            }
        }
    }
    m_prerolling = true;
    m_playing = true;
    wakeWorker();
}
void PlaybackEngine::pause()
{
    m_playing = false;
    m_ciPendingFrames = 0;
    m_ciCancel = true;
}
void PlaybackEngine::stop() { pause(); seek(0); }

bool PlaybackEngine::pauseFaded(int timeoutMs)
{
    if (!m_playing.load() || !renderAheadRunning()) { pause(); return false; }
    m_fadeOutPlayed = false;
    m_fadeOutReq.store(true, std::memory_order_release);
    const auto t0 = std::chrono::steady_clock::now();
    while (m_fadeOutReq.load(std::memory_order_acquire) &&
           std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(timeoutMs))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    const bool played = !m_fadeOutReq.exchange(false) && m_fadeOutPlayed.load();
    pause();
    return played;
}

void PlaybackEngine::seek(int64_t frame)
{
    frame = std::clamp<int64_t>(frame, 0, m_length.load());
    const uint32_t gen = nextSeekGen();
    int64_t shown = frame;
    // A seek while playing counts in (when on). The plan is armed BEFORE the
    // seek is published, so the graph thread never sees the seek without it.
    if (m_playing.load()) {
        int64_t start = 0;
        if (armCountIn(ICountIn::Trigger::Seek, frame, gen, start)) shown = start;
    }
    m_pendingSeek.store(PackSeek(gen, frame), std::memory_order_seq_cst);
    m_playhead = shown;                 // report immediately for a responsive UI
    if (!m_playing) {
        // Paused: apply now so the position is exact even with no device callback.
        std::lock_guard lock(m_graphMutex);
        const uint64_t v = m_pendingSeek.exchange(kNoSeek);
        if (v != kNoSeek) {
            stopStage();
            m_segExact = false;
            m_reader->pos = SeekFrame(v);
            m_reader->ended = false;
            m_reader->barrier = false;
            m_stretch->reset();
            m_renderGen = SeekGen(v);
        }
        flushAhead();
    }
    wakeWorker();
}

int64_t PlaybackEngine::position() const { return m_playhead.load(); }
int64_t PlaybackEngine::length() const { return m_length.load(); }
int PlaybackEngine::sampleRate() const { return m_sampleRate.load(); }

// No graph mutex: m_stretch is only replaced by setTimeStretch() on the UI
// thread, and ITimeStretch::setSpeed()/speed() are atomic. (Taking the mutex
// here let a slider drag make the direct path drop whole blocks.)
void PlaybackEngine::setSpeed(double speed)
{
    speed = std::clamp(speed, 0.05, 4.0);
    m_stretch->setSpeed(speed);
}
double PlaybackEngine::speed() const { return m_stretch->speed(); }

// Music through the stretcher. After a count-in the music is produced in whole
// blocks aligned to its first frame (the stage), exactly as a fresh start would
// call the stretcher, so the music after the clicks is the same audio as
// starting playback (or a render) at that frame without a count-in.
// A loop pass that asked for a count-in ends the stream at the seam (the
// reader's barrier): the stretcher drains its tail, then the jump is taken here
// and the count-in plan starts (m_ciTotal > 0).
size_t PlaybackEngine::renderMusic(float* out, size_t frames) noexcept
{
    size_t done = 0;
    int guard = 0;
    if (m_segExact && (m_stretch->speed() != m_segSpeed || m_reader->jumpCount != m_segJumps)) m_segExact = false;
    while (done < frames && ++guard < 64) {
        if (m_stagePos < m_stageLen) {
            const size_t n = std::min(frames - done, m_stageLen - m_stagePos);
            std::memcpy(out + done * kChannels, m_stage.data() + m_stagePos * kChannels, n * kChannels * sizeof(float));
            m_stagePos += n;
            done += n;
            continue;
        }
        bool shortRead;
        if (m_reader->barrier || (m_stageBlock > 0 && !m_stageEnded)) {
            if (m_stageEnded) {
                shortRead = true;                        // stage drained after the last (short) block
            } else {
                // Staged blocks; or, once the read head stopped at a loop seam for a count-in, the
                // whole drained tail at once, so trailing digital silence can be dropped and the
                // count-in starts as soon as the pass has sounded.
                const size_t blk = m_stageBlock > 0 ? m_stageBlock : kMaxBlock;
                const size_t cap = m_stage.size() / kChannels;
                m_stageLen = m_stagePos = 0;
                bool cut = false;
                do {
                    const size_t want = std::min(blk, cap - m_stageLen);
                    const size_t got0 = m_stretch->process(*m_reader, m_stage.data() + m_stageLen * kChannels, want);
                    const size_t got = passClip(got0, cut);
                    m_stageLen += got;
                    if (cut || got0 < want) { m_stageEnded = true; break; }
                } while (m_reader->barrier && m_stageLen + blk <= cap);
                if (m_stageEnded && m_reader->barrier && !cut)
                    while (m_stageLen > 0 && m_stage[m_stageLen * kChannels - 1] == 0.0f && m_stage[m_stageLen * kChannels - 2] == 0.0f)
                        --m_stageLen;
                continue;
            }
        } else {
            const size_t want = frames - done;
            bool cut = false;
            const size_t got = passClip(m_stretch->process(*m_reader, out + done * kChannels, want), cut);
            done += got;
            shortRead = got < want;
            if (shortRead && m_reader->barrier && !cut)  // drained in this call (inexact pass): drop trailing digital silence
                for (size_t keep = done - got; done > keep && out[done * kChannels - 1] == 0.0f && out[done * kChannels - 2] == 0.0f;) --done;
        }
        if (!shortRead) continue;
        if (!m_reader->barrier) break;                   // end of the song
        const int64_t from = m_reader->pos, to = m_reader->barrierTo;
        m_reader->barrier = false;
        m_reader->ended = false;
        stopStage();
        if (m_loop) m_loop->onJump(from, to);         // passes / trainer speed step happen here
        m_reader->pos = to;
        m_segExact = false;
        m_stretch->resetCold();
        const ICountIn::Plan p = m_countIn ? m_countIn->plan(ICountIn::Trigger::LoopPass, to, m_stretch->speed())
                                           : ICountIn::Plan{};
        if (p.frames > 0) {
            if (m_loop) m_loop->startsAfterCountIn(to);
            m_ciTotal = p.frames;
            m_ciDone = 0;
            m_ciTrigger = int(ICountIn::Trigger::LoopPass);
            m_ciSource = to;
            break;
        }
    }
    return done;
}

size_t PlaybackEngine::passClip(size_t got, bool& cut) noexcept
{
    // A loop pass that started cold after a count-in: its output frame k is source frame start + k x speed,
    // so the pass ends exactly at output frame round((B - start) / speed). The stretcher's drained tail
    // after B (a decaying smear) is dropped there, and the next count-in starts on the loop's beat grid.
    cut = false;
    if (!m_segExact) return got;
    if (m_reader->barrier) {
        const int64_t allowed = std::llround(double(m_reader->pos - m_segSrc) / m_segSpeed);
        const int64_t keep = std::clamp<int64_t>(allowed - m_segOut, 0, int64_t(got));
        cut = m_segOut + int64_t(got) >= allowed;
        got = size_t(keep);
    }
    m_segOut += int64_t(got);
    return got;
}

void PlaybackEngine::stopStage() noexcept
{
    m_stageBlock = 0;
    m_stageLen = m_stagePos = 0;
    m_stageEnded = false;
}

void PlaybackEngine::renderChunk(float* out, size_t frames, int64_t& playhead, bool& ended, bool& seeked, bool& counting,
                                 bool fadeOld) noexcept
{
    playhead = -1;
    ended = seeked = counting = false;
    m_chunkCiLo = m_chunkCiHi = 0;
    size_t shift = 0;                                   // frames of the old stream's fade before `out`
    int64_t outBase = m_outCount;
    m_outCount += int64_t(frames);
    if (m_freshStart.exchange(false)) m_musicLive = false;
    if (m_ciCancel.exchange(false) && m_ciTotal > 0) {
        m_ciTotal = m_ciDone = 0;
        if (m_countIn) m_countIn->cancel();
    }
    // The seek first, then the count-in plan: seek() arms its plan before it
    // publishes the seek, so a seek seen here is seen with its plan.
    const uint64_t v = m_pendingSeek.exchange(kNoSeek, std::memory_order_seq_cst);
    const int64_t ciFrames = m_ciPendingFrames.exchange(0, std::memory_order_seq_cst);
    if (v != kNoSeek) {
        seeked = true;
        m_renderGen = SeekGen(v);
    }
    if (ciFrames > 0) {
        m_ciGen = m_ciPendingGen.load(std::memory_order_relaxed);
        const int64_t start = m_ciPendingPos.load(std::memory_order_relaxed);
        if (fadeOld && m_musicLive && frames > 0 && m_ciTotal == 0) {
            // Seek while playing: fade the old stream out over ~3 ms, then count in.
            const size_t n = std::min<size_t>(frames, 128);
            const size_t got = renderMusic(out, n);
            for (size_t i = 0; i < got; ++i) {
                const float g = float(got - i) / float(got + 1);
                out[i * kChannels] *= g;
                out[i * kChannels + 1] *= g;
            }
            if (got < n) std::memset(out + got * kChannels, 0, (n - got) * kChannels * sizeof(float));
            out += n * kChannels;
            frames -= n;
            outBase += int64_t(n);
            shift = n;
        }
        stopStage();
        m_reader->pos = start;                          // the plan's start position wins
        m_reader->ended = false;
        m_reader->barrier = false;
        m_segExact = false;
        m_stretch->resetCold();
        if (m_loop) m_loop->startsAfterCountIn(start);
        if (m_ciTotal > 0 && m_countIn) m_countIn->cancel();
        m_ciTotal = ciFrames;
        m_ciDone = 0;
        m_ciTrigger = m_ciPendingTrigger.load(std::memory_order_relaxed);
        m_ciSource = start;
        playhead = start;
    } else if (v != kNoSeek && SeekGen(v) != m_ciGen) {
        // A plain seek (one whose count-in plan was taken already is done).
        stopStage();
        m_segExact = false;
        m_reader->pos = SeekFrame(v);
        m_reader->ended = false;
        m_reader->barrier = false;
        m_stretch->reset();
    }

    size_t done = 0;
    while (done < frames) {
        if (m_ciDone < m_ciTotal) {
            counting = true;
            if (m_ciDone == 0) {
                const int k = m_ciEventCount.load(std::memory_order_relaxed);
                if (k < int(m_ciEvents.size())) {
                    m_ciEvents[size_t(k)] = {m_ciTrigger, outBase + int64_t(done), m_ciTotal, m_ciSource, m_stretch->speed()};
                    m_ciEventCount.store(k + 1, std::memory_order_release);
                }
            }
            const size_t n = size_t(std::min<int64_t>(int64_t(frames - done), m_ciTotal - m_ciDone));
            if (m_countIn) m_countIn->render(out + done * kChannels, m_ciDone, n);
            else std::memset(out + done * kChannels, 0, n * kChannels * sizeof(float));
            if (m_chunkCiHi == m_chunkCiLo) m_chunkCiLo = shift + done;
            m_chunkCiHi = shift + done + n;
            m_ciDone += int64_t(n);
            done += n;
            m_musicLive = false;
            playhead = m_ciSource;
            if (m_ciDone >= m_ciTotal) {
                m_ciTotal = m_ciDone = 0;
                // Music from here in whole blocks aligned to its first frame.
                m_stageBlock = std::clamp<size_t>(m_blockFrames, 1, kMaxBlock);
                m_stageLen = m_stagePos = 0;
                m_stageEnded = false;
                // The music starts cold here: track the pass so it can end exactly at B.
                m_segSrc = m_reader->pos;
                m_segOut = 0;
                m_segSpeed = m_stretch->speed();
                m_segJumps = m_reader->jumpCount;
                m_segExact = true;
            }
            m_ciRemainingPub = m_ciTotal - m_ciDone;
            continue;
        }
        const size_t want = frames - done;
        const size_t got = renderMusic(out + done * kChannels, want);
        if (got > 0) m_musicLive = true;
        done += got;
        if (m_ciTotal > 0) {                            // loop-pass count-in starts now
            playhead = m_ciSource;
            continue;
        }

        const int64_t staged = int64_t(std::llround(double(m_stageLen - m_stagePos) * m_stretch->speed()));
        playhead = std::clamp<int64_t>(m_reader->pos - m_stretch->latencySourceFrames() - staged, 0, m_length.load());

        if (got < want) {
            std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
            if (m_reader->atEnd()) {
                ended = true;
                playhead = m_length.load();
                m_musicLive = false;
                stopStage();
            }
            break;
        }
    }
    if (m_ciPendingFrames.load() != 0) playhead = -1;   // a new plan is waiting: keep the UI's position
    m_ciRemainingPub = m_ciTotal - m_ciDone;
    m_ciAfterChunk = m_ciTotal > 0 ? m_ciDone : -1;
    // The read head is about to stop at B for an every-pass count-in (within kCountInLeadSec of output).
    bool near = false;
    if (m_loop && m_ciTotal == 0) {
        const int64_t b = m_loop->countInStopAt();
        if (b >= 0 && m_reader->pos <= b)
            near = m_reader->barrier ||
                   double(b - m_reader->pos) <= kCountInLeadSec * double(m_sampleRate.load()) * m_stretch->speed();
    }
    m_nearCountIn.store(near, std::memory_order_relaxed);
}

void PlaybackEngine::renderDirect(float* out, uint32_t frames) noexcept
{
    std::unique_lock lock(m_graphMutex, std::try_to_lock);
    if (!lock.owns_lock() && m_playing.load()) m_lockMisses.fetch_add(1, std::memory_order_relaxed);
    if (!lock.owns_lock() || !m_playing.load() || !m_source) {
        std::memset(out, 0, size_t(frames) * kChannels * sizeof(float));
        return;
    }
    renderDirectLocked(out, frames);
}

void PlaybackEngine::renderDirectLocked(float* out, uint32_t frames) noexcept
{
    m_blockFrames = std::min<size_t>(frames, kMaxBlock);
    if (m_filter) m_filter->setOutputStageActive(false);   // no output stage on the direct path (and in renders)
    size_t done = 0;
    while (done < frames) {
        const size_t n = std::min<size_t>(kMaxBlock, frames - done);
        if (!m_playing.load()) {
            std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
            break;
        }
        int64_t ph = -1;
        bool ended = false, seeked = false, counting = false;
        renderChunk(out + done * kChannels, n, ph, ended, seeked, counting, true);
        m_ciHeard.store(m_ciAfterChunk, std::memory_order_relaxed);
        if (ph >= 0 && m_pendingSeek.load() == kNoSeek) m_playhead = ph;
        if (ended) {
            m_playing = false;
            m_playhead = m_length.load();
            if (onEndReached) onEndReached();
        }
        done += n;
    }
}

void PlaybackEngine::renderBlock(float* out, uint32_t frames) noexcept
{
    if (m_renderAhead.load(std::memory_order_acquire)) {
        consume(out, frames);
        runOutputStage(out, frames);
    } else {
        renderDirect(out, frames);
    }
    applyChannelMute(out, frames, m_chanGain);
}

void PlaybackEngine::applyChannelMute(float* out, uint32_t frames, float* gain) const noexcept
{
    const int m = m_chanMute.load(std::memory_order_relaxed);
    const float target[2] = {(m & 1) ? 0.0f : 1.0f, (m & 2) ? 0.0f : 1.0f};
    if (gain[0] == 1.0f && gain[1] == 1.0f && target[0] == 1.0f && target[1] == 1.0f) return;   // the usual case: nothing to do
    const float step = 1.0f / (0.005f * float(std::max(1, m_sampleRate.load(std::memory_order_relaxed))));   // 5 ms ramp
    for (int c = 0; c < 2; ++c) {
        float g = gain[c];
        const float t = target[c];
        for (uint32_t i = 0; i < frames; ++i) {
            if (g != t) g = g < t ? std::min(t, g + step) : std::max(t, g - step);
            out[size_t(i) * kChannels + size_t(c)] *= g;
        }
        gain[c] = g;
    }
}

std::vector<float> PlaybackEngine::renderOffline(int64_t frames)
{
    std::vector<float> result;
    if (m_length.load() <= 0 || frames <= 0) return result;
    const bool hadDevice = m_device != nullptr;
    if (hadDevice) ma_device_stop(m_device);
    if (m_lowOut) m_lowOut->pause();    // returns once no callback runs
    m_offline = true;                   // render thread idles from here on
    result.reserve(size_t(frames) * kChannels);
    // A render is a fresh "play": it counts in like play() does.
    m_freshStart = true;
    m_ciCancel = true;
    m_ciPendingFrames = 0;
    m_outCount = 0;
    m_ciEventCount = 0;
    if (int64_t start = 0; armCountIn(ICountIn::Trigger::Play, position(), kNoGen, start)) m_playhead = start;
    m_playing = true;
    std::vector<float> block(kMaxBlock * kChannels);
    int64_t done = 0;
    float muteGain[2] = {leftMuted() ? 0.0f : 1.0f, rightMuted() ? 0.0f : 1.0f};   // a render starts at the mute as set
    // Seeks while playing at given output frames (--render-seek): exactly what a click on the
    // waveform during playback does (seek() -> count-in when it is on).
    std::vector<std::pair<int64_t, int64_t>> seeks = m_renderSeeks;
    std::sort(seeks.begin(), seeks.end());
    size_t nextSeek = 0;
    while (done < frames && m_playing.load()) {
        while (nextSeek < seeks.size() && seeks[nextSeek].first <= done) seek(seeks[nextSeek++].second);
        int64_t lim = std::min<int64_t>(int64_t(kMaxBlock), frames - done);
        if (nextSeek < seeks.size()) lim = std::min<int64_t>(lim, seeks[nextSeek].first - done);
        const uint32_t n = uint32_t(lim);
        m_stretch->maintain();                       // what the UI timer does while playing
        {
            // Blocking lock (a render never drops a block); the render thread
            // does not take it for a block while m_offline is set.
            std::lock_guard lock(m_graphMutex);
            if (m_playing.load() && m_source) renderDirectLocked(block.data(), n);
            else std::memset(block.data(), 0, size_t(n) * kChannels * sizeof(float));
        }
        applyChannelMute(block.data(), n, muteGain);
        result.insert(result.end(), block.begin(), block.begin() + size_t(n) * kChannels);
        done += n;
    }
    // Trim trailing silence produced after the source ended.
    if (!m_playing.load()) {
        size_t last = result.size();
        while (last > 0 && result[last - 1] == 0.0f) --last;
        result.resize((last + kChannels - 1) / kChannels * kChannels);
    }
    m_playing = false;
    {
        std::lock_guard lock(m_graphMutex);
        flushAhead();                   // the read head moved: anything queued is stale
    }
    m_offline = false;
    if (hadDevice) ma_device_start(m_device);
    if (m_lowOut) m_lowOut->resume();
    return result;
}

} // namespace rm
