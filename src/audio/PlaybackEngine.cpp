#include "audio/PlaybackEngine.h"
#include "app/Log.h"
#include "stretch/TimeStretch.h"

#include <miniaudio.h>

#include <algorithm>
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
    bool barrier = false;          // stopped before a loop jump for a count-in
    int64_t barrierTo = 0;         // where that jump goes
    int64_t jumpCount = 0;         // jumps taken (a pass end measured from a count-in start is only exact without one)

    size_t pull(float* dst, size_t frames) noexcept override
    {
        if (!source || barrier) return 0;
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

// ---------------------------------------------------------------------------

static void DataCallback(ma_device* dev, void* out, const void*, ma_uint32 frames)
{
    static_cast<PlaybackEngine*>(dev->pUserData)->renderBlock(static_cast<float*>(out), frames);
}

PlaybackEngine::PlaybackEngine()
    : m_stretch(CreateDefaultTimeStretch()), m_reader(std::make_unique<Reader>())
{
    m_stage.assign(4 * kMaxBlock * kChannels, 0.0f);
    m_stretch->prepare(kEngineSampleRate, kChannels, kMaxBlock);
}

PlaybackEngine::~PlaybackEngine() { closeDevice(); }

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
    if (ma_device_init(nullptr, &cfg, dev) != MA_SUCCESS) {
        delete dev;
        Log("audio: no playback device available (headless mode)");
        return false;
    }
    char name[256] = {};
    ma_device_get_name(dev, ma_device_type_playback, name, sizeof(name), nullptr);
    m_deviceName = name;
    if (ma_device_start(dev) != MA_SUCCESS) {
        ma_device_uninit(dev);
        delete dev;
        Log("audio: failed to start device");
        return false;
    }
    m_device = dev;
    Log("audio: device '%s' @ %u Hz", m_deviceName.c_str(), dev->playback.internalSampleRate);
    return true;
}

void PlaybackEngine::closeDevice()
{
    if (!m_device) return;
    ma_device_uninit(m_device);     // blocks until the callback has returned
    delete m_device;
    m_device = nullptr;
}

void PlaybackEngine::setSource(AudioSourcePtr src)
{
    m_playing = false;
    std::lock_guard lock(m_graphMutex);
    m_source = std::move(src);
    m_reader->source = m_source.get();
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
    m_pendingSeek = -1;
    m_playhead = 0;
}

AudioSourcePtr PlaybackEngine::source() const { std::lock_guard lock(m_graphMutex); return m_source; }

void PlaybackEngine::setTimeStretch(TimeStretchPtr ts)
{
    if (!ts) ts = CreateDefaultTimeStretch();
    ts->prepare(m_sampleRate, kChannels, kMaxBlock);
    std::lock_guard lock(m_graphMutex);
    ts->setSpeed(m_stretch ? m_stretch->speed() : 1.0);
    m_stretch = std::move(ts);
}

void PlaybackEngine::setLoopController(LoopControllerPtr lc)
{
    std::lock_guard lock(m_graphMutex);
    m_loop = std::move(lc);
    m_reader->loop = m_loop.get();
}

LoopControllerPtr PlaybackEngine::loopController() const { std::lock_guard lock(m_graphMutex); return m_loop; }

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
    double sp;
    {
        std::lock_guard lock(m_graphMutex);
        ci = m_countIn;
        sp = m_stretch->speed();
    }
    return ci ? ci->plan(ICountIn::Trigger::Play, position(), sp).frames : 0;
}

void PlaybackEngine::armCountIn(ICountIn::Trigger t, int64_t pos)
{
    CountInPtr ci;
    double sp;
    {
        std::lock_guard lock(m_graphMutex);
        ci = m_countIn;
        sp = m_stretch->speed();
    }
    if (!ci) return;
    const ICountIn::Plan p = ci->plan(t, pos, sp);
    if (p.frames <= 0) return;
    const int64_t start = std::clamp<int64_t>(p.startPos >= 0 ? p.startPos : pos, 0, m_length.load());
    m_ciPendingPos.store(start, std::memory_order_relaxed);
    m_ciPendingTrigger.store(int(t), std::memory_order_relaxed);
    m_ciPendingFrames.store(p.frames, std::memory_order_release);
    m_playhead = start;
}

void PlaybackEngine::play()
{
    if (m_length.load() <= 0) return;
    if (position() >= m_length.load()) seek(0);
    if (!m_playing.load()) {
        m_freshStart = true;
        armCountIn(ICountIn::Trigger::Play, position());
    }
    m_playing = true;
}
void PlaybackEngine::pause()
{
    m_playing = false;
    m_ciPendingFrames = 0;
    m_ciCancel = true;
}
void PlaybackEngine::stop() { pause(); seek(0); }

void PlaybackEngine::seek(int64_t frame)
{
    frame = std::clamp<int64_t>(frame, 0, m_length.load());
    m_pendingSeek = frame;
    m_playhead = frame;                 // report immediately for a responsive UI
    if (!m_playing) {
        // Paused: apply now so the position is exact even with no device callback.
        std::lock_guard lock(m_graphMutex);
        int64_t s = m_pendingSeek.exchange(-1);
        if (s >= 0) { stopStage(); m_segExact = false; m_reader->pos = s; m_reader->ended = false; m_reader->barrier = false; m_stretch->reset(); }
    } else {
        armCountIn(ICountIn::Trigger::Seek, frame);
    }
}

int64_t PlaybackEngine::position() const { return m_playhead.load(); }
int64_t PlaybackEngine::length() const { return m_length.load(); }
int PlaybackEngine::sampleRate() const { return m_sampleRate.load(); }

void PlaybackEngine::setSpeed(double speed)
{
    speed = std::clamp(speed, 0.05, 4.0);
    std::lock_guard lock(m_graphMutex);
    m_stretch->setSpeed(speed);
}
double PlaybackEngine::speed() const { std::lock_guard lock(m_graphMutex); return m_stretch->speed(); }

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
            m_playhead = to;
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

void PlaybackEngine::renderChunk(float* out, size_t frames) noexcept
{
    int64_t outBase = m_outCount;
    m_outCount += int64_t(frames);
    if (m_freshStart.exchange(false)) m_musicLive = false;
    if (m_ciCancel.exchange(false) && m_ciTotal > 0) {
        m_ciTotal = m_ciDone = 0;
        if (m_countIn) m_countIn->cancel();
    }
    if (const int64_t ciFrames = m_ciPendingFrames.exchange(0, std::memory_order_acquire); ciFrames > 0) {
        const int64_t start = m_ciPendingPos.load(std::memory_order_relaxed);
        if (m_musicLive && frames > 0 && m_ciTotal == 0) {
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
        }
        stopStage();
        m_pendingSeek.store(-1);                       // the plan's start position wins
        m_reader->pos = start;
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
        m_playhead = start;
    }

    size_t done = 0;
    while (done < frames) {
        if (m_ciDone < m_ciTotal) {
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
            m_ciDone += int64_t(n);
            done += n;
            m_musicLive = false;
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
        const int64_t s = m_pendingSeek.exchange(-1);
        if (s >= 0) { stopStage(); m_segExact = false; m_reader->pos = s; m_reader->ended = false; m_reader->barrier = false; m_stretch->reset(); }

        const size_t want = frames - done;
        const size_t got = renderMusic(out + done * kChannels, want);
        if (got > 0) m_musicLive = true;
        done += got;
        if (m_ciTotal > 0) continue;                    // loop-pass count-in starts now

        const int64_t staged = int64_t(std::llround(double(m_stageLen - m_stagePos) * m_stretch->speed()));
        const int64_t ph = std::clamp<int64_t>(m_reader->pos - m_stretch->latencySourceFrames() - staged, 0, m_length.load());
        if (m_pendingSeek.load() < 0 && m_ciPendingFrames.load() == 0) m_playhead = ph;

        if (got < want) {
            std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
            if (m_reader->atEnd()) {
                m_playing = false;
                m_playhead = m_length.load();
                m_musicLive = false;
                stopStage();
                if (onEndReached) onEndReached();
            }
            break;
        }
    }
    m_ciRemainingPub = m_ciTotal - m_ciDone;
}

void PlaybackEngine::renderBlock(float* out, uint32_t frames) noexcept
{
    std::unique_lock lock(m_graphMutex, std::try_to_lock);
    if (!lock.owns_lock() || !m_playing.load() || !m_source) {
        std::memset(out, 0, size_t(frames) * kChannels * sizeof(float));
        return;
    }
    m_blockFrames = std::min<size_t>(frames, kMaxBlock);
    size_t done = 0;
    while (done < frames) {
        const size_t n = std::min<size_t>(kMaxBlock, frames - done);
        if (!m_playing.load()) {
            std::memset(out + done * kChannels, 0, (frames - done) * kChannels * sizeof(float));
            break;
        }
        renderChunk(out + done * kChannels, n);
        done += n;
    }
}

std::vector<float> PlaybackEngine::renderOffline(int64_t frames)
{
    std::vector<float> result;
    if (m_length.load() <= 0 || frames <= 0) return result;
    const bool hadDevice = m_device != nullptr;
    if (hadDevice) ma_device_stop(m_device);
    result.reserve(size_t(frames) * kChannels);
    // A render is a fresh "play": it counts in like play() does.
    m_freshStart = true;
    m_ciCancel = true;
    m_ciPendingFrames = 0;
    m_outCount = 0;
    m_ciEventCount = 0;
    armCountIn(ICountIn::Trigger::Play, position());
    m_playing = true;
    std::vector<float> block(kMaxBlock * kChannels);
    int64_t done = 0;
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
        renderBlock(block.data(), n);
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
    if (hadDevice) ma_device_start(m_device);
    return result;
}

} // namespace rm
