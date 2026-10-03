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
    // Replace the source WITHOUT stopping playback (edit piece: edited audio, live level
    // preview). seekTo >= 0 moves the read head there (re-primes the stretcher); -1 keeps
    // the read head, so a same-length swap is seamless.
    void swapSource(AudioSourcePtr src, int64_t seekTo);
    void setTimeStretch(TimeStretchPtr ts);            // null -> passthrough
    ITimeStretch& timeStretch() { return *m_stretch; }
    void setLoopController(LoopControllerPtr lc);      // null -> no looping
    LoopControllerPtr loopController() const;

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

    ma_device* m_device = nullptr;
    std::string m_deviceName;

    mutable std::mutex m_graphMutex;                  // guards the 3 pointers below
    AudioSourcePtr m_source;
    TimeStretchPtr m_stretch;
    LoopControllerPtr m_loop;
    std::unique_ptr<Reader> m_reader;

    std::atomic<bool> m_playing{false};
    std::atomic<int64_t> m_pendingSeek{-1};
    std::atomic<int64_t> m_playhead{0};
    std::atomic<int64_t> m_length{0};
    std::atomic<int> m_sampleRate{kEngineSampleRate};
};

} // namespace rm
