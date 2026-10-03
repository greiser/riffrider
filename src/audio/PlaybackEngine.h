#pragma once
// PlaybackEngine: owns the audio device (miniaudio, own audio thread) and the
// per-block processing graph  source -> reader(+loop) -> time-stretch -> out.
// Owned by: app shell (foundation). The stretch and loop pieces plug in via
// setTimeStretch()/setLoopController(); the stems piece via setSource().
//
// Threading: all public methods are UI-thread methods unless marked. The audio
// thread only ever runs renderBlock(). Graph changes (source/stretch/loop) take
// a short mutex that the audio thread try_locks (it outputs silence for one
// block if it loses the race), so they are glitch-free at worst.
#include "audio/AudioSource.h"
#include "audio/Processors.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

struct ma_device;

namespace rm {

class PlaybackEngine {
public:
    static constexpr size_t kMaxBlock = 4096;   // max frames per internal process() call

    PlaybackEngine();
    ~PlaybackEngine();
    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    // Device. Returns false when no output device is available (headless CI):
    // everything except audible output (incl. offline render) still works.
    bool openDevice();
    void closeDevice();
    bool hasDevice() const { return m_device != nullptr; }
    std::string deviceName() const { return m_deviceName; }

    // Graph. Setting a source stops playback and seeks to 0.
    void setSource(AudioSourcePtr src);
    AudioSourcePtr source() const;
    void setTimeStretch(TimeStretchPtr ts);            // null -> passthrough
    ITimeStretch& timeStretch() { return *m_stretch; }
    void setLoopController(LoopControllerPtr lc);      // null -> no looping
    LoopControllerPtr loopController() const;
    // Count-in (output domain, see ICountIn). null = none.
    void setCountIn(CountInPtr ci);
    // Output frames of count-in that starting playback now would play (for
    // sizing a render), 0 when count-in is off.
    int64_t countInFramesForStart() const;
    // Output frames of count-in still to play (0 = none in progress).
    int64_t countInRemaining() const { return m_ciRemainingPub.load(); }
    // Count-ins played by the last renderOffline() (where each started in the render's output).
    struct CountInEvent {
        int trigger = 0;            // ICountIn::Trigger
        int64_t outputFrame = 0;    // first click, output frames from the render start
        int64_t frames = 0;         // count-in length (output frames); the music starts right after
        int64_t sourceFrame = 0;    // where the music starts
        double speed = 1.0;
    };
    std::vector<CountInEvent> countInEvents() const
    {
        const int n = m_ciEventCount.load(std::memory_order_acquire);
        return {m_ciEvents.begin(), m_ciEvents.begin() + std::clamp(n, 0, int(m_ciEvents.size()))};
    }
    // renderOffline(): seek (as if clicked while playing) to source frame `second` when the render's
    // output reaches frame `first`. Testing aid for count-ins after a seek.
    // UI thread (count-in timer): stretcher housekeeping off the audio thread (ITimeStretch::maintain()).
    void maintain() { m_stretch->maintain(); }
    void setRenderSeeks(std::vector<std::pair<int64_t, int64_t>> s) { m_renderSeeks = std::move(s); }

    // Transport.
    void play();
    void pause();
    void stop();                                       // pause + seek to 0
    bool isPlaying() const { return m_playing.load(); }
    void seek(int64_t frame);                          // clamped to [0, length]
    void seekSeconds(double s) { seek(SecondsToFrames(s, sampleRate())); }
    int64_t position() const;                          // audible playhead (source frames)
    double positionSeconds() const { return FramesToSeconds(position(), sampleRate()); }
    int64_t length() const;
    int sampleRate() const;

    // Speed forwards to the time-stretch processor (pitch preserved).
    void setSpeed(double speed);
    double speed() const;

    // Offline render through the *exact* same path the device uses (same
    // reader, loop controller and stretcher). Pauses the device while it runs.
    // Renders from the current position for `frames` output frames (or until
    // the source ends). Returns rendered interleaved stereo samples.
    std::vector<float> renderOffline(int64_t frames);

    // Audio thread entry point (also used by renderOffline). Always fills
    // `frames` frames (silence when paused/ended).
    void renderBlock(float* out, uint32_t frames) noexcept;

    // Fired (on the audio thread!) when playback reaches the end of the source.
    // Keep it trivial (set a flag); the UI polls isPlaying() anyway.
    std::function<void()> onEndReached;

private:
    class Reader;
    void renderChunk(float* out, size_t frames) noexcept;
    size_t renderMusic(float* out, size_t frames) noexcept;
    size_t passClip(size_t got, bool& cut) noexcept;
    void stopStage() noexcept;
    void armCountIn(ICountIn::Trigger t, int64_t pos);   // UI thread

    ma_device* m_device = nullptr;
    std::string m_deviceName;

    mutable std::mutex m_graphMutex;                  // guards the 3 pointers below
    AudioSourcePtr m_source;
    TimeStretchPtr m_stretch;
    LoopControllerPtr m_loop;
    std::unique_ptr<Reader> m_reader;
    CountInPtr m_countIn;

    // Count-in: UI -> audio (a plan armed by play()/seek()/renderOffline()).
    std::atomic<int64_t> m_ciPendingFrames{0};
    std::atomic<int64_t> m_ciPendingPos{-1};
    std::atomic<bool> m_ciCancel{false};
    std::atomic<bool> m_freshStart{true};            // play()/render start: nothing audible to fade out
    bool m_musicLive = false;                         // the previous output frames were music
    // music staged in whole blocks aligned to its first frame after a count-in
    std::vector<float> m_stage;
    size_t m_stageBlock = 0, m_stageLen = 0, m_stagePos = 0;
    bool m_stageEnded = false;
    size_t m_blockFrames = kMaxBlock;               // frames of the current renderBlock call
    // audio-thread count-in state
    int64_t m_ciTotal = 0, m_ciDone = 0;
    int m_ciFadeOut = 0;                              // frames of old stream to fade before the clicks
    std::atomic<int64_t> m_ciRemainingPub{0};
    std::atomic<int> m_ciPendingTrigger{0};
    int m_ciTrigger = 0;
    int64_t m_ciSource = 0;
    int64_t m_outCount = 0;                           // output frames rendered (audio thread)
    std::array<CountInEvent, 64> m_ciEvents{};
    std::atomic<int> m_ciEventCount{0};
    std::vector<std::pair<int64_t, int64_t>> m_renderSeeks;
    // the music since the last cold start after a count-in (exact loop-pass end)
    int64_t m_segSrc = 0, m_segOut = 0, m_segJumps = 0;
    double m_segSpeed = 1.0;
    bool m_segExact = false;

    std::atomic<bool> m_playing{false};
    std::atomic<int64_t> m_pendingSeek{-1};
    std::atomic<int64_t> m_playhead{0};
    std::atomic<int64_t> m_length{0};
    std::atomic<int> m_sampleRate{kEngineSampleRate};
};

} // namespace rm
