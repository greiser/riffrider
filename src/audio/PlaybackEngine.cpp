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

// ---------------------------------------------------------------------------

static void DataCallback(ma_device* dev, void* out, const void*, ma_uint32 frames)
{
    static_cast<PlaybackEngine*>(dev->pUserData)->renderBlock(static_cast<float*>(out), frames);
}

PlaybackEngine::PlaybackEngine()
    : m_stretch(CreateDefaultTimeStretch()), m_reader(std::make_unique<Reader>())
{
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
    m_length = m_source ? m_source->length() : 0;
    m_sampleRate = m_source ? m_source->sampleRate() : kEngineSampleRate;
    m_stretch->prepare(m_sampleRate, kChannels, kMaxBlock);
    m_pendingSeek = -1;
    m_playhead = 0;
}

void PlaybackEngine::swapSource(AudioSourcePtr src, int64_t seekTo)
{
    AudioSourcePtr old;
    {
        std::lock_guard lock(m_graphMutex);
        old = std::move(m_source);
        m_source = std::move(src);
        m_reader->source = m_source.get();
        const int64_t len = m_source ? m_source->length() : 0;
        m_length = len;
        if (seekTo >= 0) {
            seekTo = std::clamp<int64_t>(seekTo, 0, len);
            m_playhead = seekTo;
            if (m_playing.load()) m_pendingSeek = seekTo;
            else { m_pendingSeek = -1; m_reader->pos = seekTo; m_reader->ended = false; m_stretch->reset(); }
        } else if (m_reader->pos > len) {
            m_reader->pos = len;
            m_playhead = std::min<int64_t>(m_playhead.load(), len);
        }
    }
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
    m_playing = true;
}
void PlaybackEngine::pause() { m_playing = false; }
void PlaybackEngine::stop() { m_playing = false; seek(0); }

void PlaybackEngine::seek(int64_t frame)
{
    frame = std::clamp<int64_t>(frame, 0, m_length.load());
    m_pendingSeek = frame;
    m_playhead = frame;                 // report immediately for a responsive UI
    if (!m_playing) {
        // Paused: apply now so the position is exact even with no device callback.
        std::lock_guard lock(m_graphMutex);
        int64_t s = m_pendingSeek.exchange(-1);
        if (s >= 0) { m_reader->pos = s; m_reader->ended = false; m_stretch->reset(); }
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

void PlaybackEngine::renderChunk(float* out, size_t frames) noexcept
{
    const int64_t s = m_pendingSeek.exchange(-1);
    if (s >= 0) { m_reader->pos = s; m_reader->ended = false; m_stretch->reset(); }

    const size_t got = m_stretch->process(*m_reader, out, frames);
    if (got < frames) std::memset(out + got * kChannels, 0, (frames - got) * kChannels * sizeof(float));

    const int64_t ph = std::clamp<int64_t>(m_reader->pos - m_stretch->latencySourceFrames(), 0, m_length.load());
    if (m_pendingSeek.load() < 0) m_playhead = ph;

    if (got < frames && m_reader->atEnd()) {
        m_playing = false;
        m_playhead = m_length.load();
        if (onEndReached) onEndReached();
    }
}

void PlaybackEngine::renderBlock(float* out, uint32_t frames) noexcept
{
    std::unique_lock lock(m_graphMutex, std::try_to_lock);
    if (!lock.owns_lock() || !m_playing.load() || !m_source) {
        std::memset(out, 0, size_t(frames) * kChannels * sizeof(float));
        return;
    }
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
    m_playing = true;
    std::vector<float> block(kMaxBlock * kChannels);
    int64_t done = 0;
    while (done < frames && m_playing.load()) {
        const uint32_t n = uint32_t(std::min<int64_t>(int64_t(kMaxBlock), frames - done));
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
