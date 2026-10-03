#include "audio/PlaybackEngine.h"
#include "app/Log.h"
#include "rt/RtThread.h"
#include "stretch/TimeStretch.h"

#include <miniaudio.h>

#include <algorithm>
#include <chrono>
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
    IAudioSource* source = nullptr;
    ILoopController* loop = nullptr;
    int64_t pos = 0;
    bool ended = false;
    bool discontinuity = false;

    size_t pull(float* dst, size_t frames) noexcept override
    {
        if (!source) return 0;
        size_t done = 0;
        int jumps = 0;
        while (done < frames) {
            const int64_t want = int64_t(frames - done);
            LoopDecision d = loop ? loop->decide(pos, want) : LoopDecision{want, -1};
            const int64_t n = std::clamp<int64_t>(d.readable, 0, want);
            if (n > 0) {
                const size_t got = source->read(pos, dst + done * kChannels, size_t(n));
                if (loop && got) loop->processRead(*source, pos, dst + done * kChannels, got);
                pos += int64_t(got);
                done += got;
                if (int64_t(got) < n) {           // hit end of source
                    if (d.jumpTo < 0) { ended = true; break; }
                }
            }
            if (d.jumpTo >= 0 && d.readable <= want) {
                if (loop) loop->onJump(pos, d.jumpTo);
                pos = d.jumpTo;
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
    int64_t playhead = 0;        // audible position after this block
    bool end = false;            // the source ended in this block
};

// ---------------------------------------------------------------------------

static void DataCallback(ma_device* dev, void* out, const void*, ma_uint32 frames)
{
    static_cast<PlaybackEngine*>(dev->pUserData)->renderBlock(static_cast<float*>(out), frames);
}

PlaybackEngine::PlaybackEngine()
    : m_stretch(CreateDefaultTimeStretch()), m_reader(std::make_unique<Reader>()), m_slots(std::make_unique<Slot[]>(kSlots))
{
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
    if (m_device) return true;
    auto* dev = new ma_device;
    ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
    cfg.playback.format = ma_format_f32;
    cfg.playback.channels = kChannels;
    cfg.sampleRate = kEngineSampleRate;         // miniaudio resamples to the device rate if needed
    cfg.periodSizeInMilliseconds = 10;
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
    Log("audio: device '%s' @ %u Hz, render-ahead %.0f ms", m_deviceName.c_str(), dev->playback.internalSampleRate,
        1000.0 * double(aheadTarget()) / std::max(1, m_sampleRate.load()));
    return true;
}

void PlaybackEngine::closeDevice()
{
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
    return std::min<int64_t>(std::max<int64_t>(want, 2 * cb + block), int64_t(kSlots - 2) * block);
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
           m_fifoFrames.load() < aheadTarget();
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
    int64_t ph = 0;
    bool ended = false, seeked = false;
    renderChunk(s.data, block, ph, ended, seeked);
    if (seeked) {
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
    }
    dropStale(epoch, gen);

    auto silenceRest = [&] {
        if (done < frames) std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
    };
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
        if (s.epoch != epoch || s.gen != gen) { dropSlot(r); continue; }   // flushed / sought meanwhile
        const uint32_t n = std::min<uint32_t>(uint32_t(frames - done), s.frames - m_readOffset);
        std::memcpy(out + done * kChannels, s.data + size_t(m_readOffset) * kChannels, size_t(n) * kChannels * sizeof(float));
        m_readOffset += n;
        done += n;
        m_fifoFrames.fetch_sub(n);
        if (m_readOffset == s.frames) {
            if (m_pendingSeek.load() == kNoSeek) m_playhead = s.playhead;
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

// ---------------------------------------------------------------------------
// Graph and transport
// ---------------------------------------------------------------------------
void PlaybackEngine::setSource(AudioSourcePtr src)
{
    m_playing = false;
    std::lock_guard lock(m_graphMutex);
    m_source = std::move(src);
    m_reader->source = m_source.get();
    m_reader->pos = 0;
    m_reader->ended = false;
    m_length = m_source ? m_source->length() : 0;
    m_sampleRate = m_source ? m_source->sampleRate() : kEngineSampleRate;
    m_stretch->prepare(m_sampleRate, kChannels, kMaxBlock);
    m_pendingSeek = kNoSeek;
    m_renderGen = nextSeekGen();
    m_playhead = 0;
    flushAhead();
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

void PlaybackEngine::play()
{
    if (m_length.load() <= 0) return;
    if (position() >= m_length.load()) seek(0);
    m_prerolling = true;
    m_playing = true;
    wakeWorker();
}
void PlaybackEngine::pause() { m_playing = false; }
void PlaybackEngine::stop() { m_playing = false; seek(0); }

void PlaybackEngine::seek(int64_t frame)
{
    frame = std::clamp<int64_t>(frame, 0, m_length.load());
    const uint32_t gen = nextSeekGen();
    m_pendingSeek.store(PackSeek(gen, frame), std::memory_order_release);
    m_playhead = frame;                 // report immediately for a responsive UI
    if (!m_playing) {
        // Paused: apply now so the position is exact even with no device callback.
        std::lock_guard lock(m_graphMutex);
        const uint64_t v = m_pendingSeek.exchange(kNoSeek);
        if (v != kNoSeek) {
            m_reader->pos = SeekFrame(v);
            m_reader->ended = false;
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

size_t PlaybackEngine::renderChunk(float* out, size_t frames, int64_t& playhead, bool& ended, bool& seeked) noexcept
{
    const uint64_t v = m_pendingSeek.exchange(kNoSeek, std::memory_order_acq_rel);
    seeked = v != kNoSeek;
    if (seeked) {
        m_reader->pos = SeekFrame(v);
        m_reader->ended = false;
        m_stretch->reset();
        m_renderGen = SeekGen(v);
    }

    const size_t got = m_stretch->process(*m_reader, out, frames);
    if (got < frames) std::memset(out + got * kChannels, 0, (frames - got) * kChannels * sizeof(float));

    playhead = std::clamp<int64_t>(m_reader->pos - m_stretch->latencySourceFrames(), 0, m_length.load());
    ended = got < frames && m_reader->atEnd();
    return got;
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
    size_t done = 0;
    while (done < frames) {
        const size_t n = std::min<size_t>(kMaxBlock, frames - done);
        if (!m_playing.load()) {
            std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
            break;
        }
        int64_t ph = 0;
        bool ended = false, seeked = false;
        renderChunk(out + done * kChannels, n, ph, ended, seeked);
        if (m_pendingSeek.load() == kNoSeek) m_playhead = ph;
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
    if (m_renderAhead.load(std::memory_order_acquire)) consume(out, frames);
    else renderDirect(out, frames);
}

std::vector<float> PlaybackEngine::renderOffline(int64_t frames)
{
    std::vector<float> result;
    if (m_length.load() <= 0 || frames <= 0) return result;
    const bool hadDevice = m_device != nullptr;
    if (hadDevice) ma_device_stop(m_device);
    m_offline = true;                   // render thread idles from here on
    result.reserve(size_t(frames) * kChannels);
    m_playing = true;
    std::vector<float> block(kMaxBlock * kChannels);
    int64_t done = 0;
    while (done < frames && m_playing.load()) {
        const uint32_t n = uint32_t(std::min<int64_t>(int64_t(kMaxBlock), frames - done));
        {
            // Blocking lock (a render never drops a block); the render thread
            // does not take it for a block while m_offline is set.
            std::lock_guard lock(m_graphMutex);
            if (m_playing.load() && m_source) renderDirectLocked(block.data(), n);
            else std::memset(block.data(), 0, size_t(n) * kChannels * sizeof(float));
        }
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
    return result;
}

} // namespace rm
