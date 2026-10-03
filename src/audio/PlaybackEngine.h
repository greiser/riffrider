#pragma once
// PlaybackEngine: owns the audio device (miniaudio, own audio thread) and the
// per-block processing graph  source -> reader(+loop) -> time-stretch -> out.
// Owned by: app shell (foundation). The stretch and loop pieces plug in via
// setTimeStretch()/setLoopController(); the stems piece via setSource().
//
// Threading: all public methods are UI-thread methods unless marked.
//
// Real-time path (render-ahead; on whenever a device is open). A dedicated
// render thread (MMCSS "Pro Audio", like the device thread) runs the graph in
// 10 ms blocks and keeps a lock-free FIFO kDefaultAheadMs ahead of the device.
// The device callback (renderBlock) only copies from that FIFO: no locks, no
// allocation, no Rubber Band calls, a few microseconds whatever the stretcher
// does. Why: one Rubber Band R3 process() call costs anywhere from 0.3 to 5 ms
// (more on a busy or clocked-down laptop core) and a cold start up to ~10 ms,
// so with the graph inside the callback some callbacks came close to or over
// the 10 ms deadline (clicks); the FIFO gives the render thread tens of ms of
// slack for those bursts.
//  * Speed/pitch/mixer/loop-switch changes are heard kDefaultAheadMs later than
//    before (on top of the stretcher's own ~93 ms).
//  * Seek while playing: the callback fades out the next 256 queued frames
//    (what the listener hears continues, then a 5.8 ms fade, as the stretcher
//    did before), drops the rest of the queue, and starts the new position as
//    soon as ~30 ms of it is queued; the stretcher's own fade of its stale
//    queue (discontinuous with what was heard) is replaced by silence.
//  * Pause keeps the FIFO, so resuming continues seamlessly; play() waits
//    (silence) until the FIFO holds its target, so a cold start never underruns.
//  * Seeking while paused, setSource() and setTimeStretch() flush the FIFO.
//  * The playhead is published by the device callback for the block it is
//    actually playing (blocks rendered before the latest seek never publish).
//
// Direct path (no device, renderOffline(), --rt-bench-direct): the graph runs
// inside renderBlock(), exactly as before; graph changes take a short mutex
// that this path only try_locks (silence for one block if it loses the race).
// renderOffline() always uses the direct path, so renders are unchanged.
#include "audio/AudioSource.h"
#include "audio/Processors.h"

#include <atomic>
#include <climits>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ma_device;

namespace rm {

class PlaybackEngine {
public:
    static constexpr size_t kMaxBlock = 4096;          // max frames per internal process() call
    static constexpr double kDefaultAheadMs = 60.0;    // render-ahead FIFO target

    PlaybackEngine();
    ~PlaybackEngine();
    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    // Device. Returns false when no output device is available (headless CI):
    // everything except audible output (incl. offline render) still works.
    // Opening the device starts the render-ahead thread; closing stops it.
    bool openDevice();
    void closeDevice();
    bool hasDevice() const { return m_device != nullptr; }
    std::string deviceName() const { return m_deviceName; }

    // Render-ahead thread (see the header comment). openDevice() starts it;
    // the real-time benchmark starts it without a device. While it runs,
    // renderBlock() is the FIFO consumer. Not while a device callback runs.
    void startRenderAhead();
    void stopRenderAhead();
    bool renderAheadRunning() const { return m_worker.joinable(); }
    void setRenderAheadMs(double ms);                  // FIFO target, clamped to 20..300 ms
    double renderAheadMs() const { return m_aheadMs.load(); }

    // Graph. Setting a source stops playback and seeks to 0.
    void setSource(AudioSourcePtr src);
    AudioSourcePtr source() const;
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

    // Speed forwards to the time-stretch processor (pitch preserved). Lock-free.
    void setSpeed(double speed);
    double speed() const;

    // Offline render through the *exact* same graph the device uses (same
    // reader, loop controller and stretcher), synchronously in kMaxBlock
    // chunks (the direct path). Pauses the device while it runs.
    // Renders from the current position for `frames` output frames (or until
    // the source ends). Returns rendered interleaved stereo samples.
    std::vector<float> renderOffline(int64_t frames);

    // Audio thread entry point. Always fills `frames` frames (silence when
    // paused/ended). Render-ahead running: copies from the FIFO (lock-free);
    // otherwise runs the graph directly.
    void renderBlock(float* out, uint32_t frames) noexcept;

    // Fired (on the audio thread!) when playback reaches the end of the source.
    // Keep it trivial (set a flag); the UI polls isPlaying() anyway.
    std::function<void()> onEndReached;

    // ---- real-time diagnostics (any thread; --rt-bench) ----
    // Direct path: callbacks that output silence because another thread held
    // the graph mutex (a dropout).
    uint64_t lockMisses() const noexcept { return m_lockMisses.load(std::memory_order_relaxed); }
    // Render-ahead: callbacks that found the FIFO short of frames while playing
    // (a dropout: the render thread fell behind by more than the FIFO).
    uint64_t underruns() const noexcept { return m_underruns.load(std::memory_order_relaxed); }
    // Render-ahead: frames currently queued, and the fill the render thread aims for.
    int64_t aheadFrames() const noexcept { return m_fifoFrames.load(std::memory_order_relaxed); }
    int64_t aheadTarget() const noexcept;
    // Render-ahead: the smallest FIFO fill (frames) seen at the start of a
    // callback while playing steadily (not waiting after play()/a seek) since
    // the last call; INT64_MAX if none. Resets it.
    int64_t takeMinAhead() noexcept { return m_minAhead.exchange(INT64_MAX); }
    // Render-ahead: when set, the render thread stores each block's wall and
    // own CPU time in microseconds into buf[2n], buf[2n+1] while 2n+1 < cap and
    // increments n (set before playing, clear with nullptr afterwards).
    void setRenderTimingSink(float* buf, size_t cap, std::atomic<size_t>* n) noexcept;

private:
    class Reader;
    struct Slot;
    static constexpr uint64_t kNoSeek = ~uint64_t(0);
    static uint64_t PackSeek(uint32_t gen, int64_t frame) { return (uint64_t(gen & 0xFFFFFF) << 40) | uint64_t(frame); }
    static int64_t SeekFrame(uint64_t v) { return int64_t(v & ((uint64_t(1) << 40) - 1)); }
    static uint32_t SeekGen(uint64_t v) { return uint32_t(v >> 40); }
    uint32_t nextSeekGen() noexcept { return (m_seekGen.fetch_add(1) + 1) & 0xFFFFFF; }

    // Runs the graph for one chunk; applies a pending seek. Returns frames
    // produced (the rest of `out` is zeroed) and the playhead after the chunk.
    size_t renderChunk(float* out, size_t frames, int64_t& playhead, bool& ended, bool& seeked) noexcept;
    void renderDirect(float* out, uint32_t frames) noexcept;
    void renderDirectLocked(float* out, uint32_t frames) noexcept;   // graph mutex held
    void consume(float* out, uint32_t frames) noexcept;
    void dropSlot(uint32_t r) noexcept;
    void dropStale(uint32_t epoch, uint32_t gen) noexcept;
    void workerLoop();
    bool workerWants() const noexcept;
    bool renderSlot();
    void flushAhead();                                 // graph mutex held
    void wakeWorker() noexcept;

    ma_device* m_device = nullptr;
    std::string m_deviceName;

    mutable std::mutex m_graphMutex;                  // guards the 3 pointers below + the reader
    AudioSourcePtr m_source;
    TimeStretchPtr m_stretch;
    LoopControllerPtr m_loop;
    std::unique_ptr<Reader> m_reader;

    std::atomic<bool> m_playing{false};
    std::atomic<uint64_t> m_pendingSeek{kNoSeek};     // PackSeek(gen, frame)
    std::atomic<int64_t> m_playhead{0};
    std::atomic<int64_t> m_length{0};
    std::atomic<int> m_sampleRate{kEngineSampleRate};
    std::atomic<uint64_t> m_lockMisses{0};

    // ---- render-ahead ----
    static constexpr uint32_t kSlots = 40;
    static constexpr uint32_t kSlotFrames = 1024;
    std::unique_ptr<Slot[]> m_slots;
    std::atomic<uint32_t> m_slotW{0}, m_slotR{0};      // monotonic; writer = render thread, reader = audio
    std::atomic<int64_t> m_fifoFrames{0};              // queued frames (not yet played or dropped)
    std::atomic<uint32_t> m_epoch{0};                  // bumped (graph mutex held) to flush the FIFO
    std::atomic<uint32_t> m_seekGen{0};                // latest requested seek (24-bit generation)
    uint32_t m_renderGen = 0;                          // graph mutex: generation of the last applied seek
    std::atomic<bool> m_endQueued{false};              // render thread queued the end of the source
    std::atomic<bool> m_prerolling{false};             // play(): wait for the FIFO target before starting
    std::atomic<bool> m_offline{false};                // renderOffline() running: render thread idle
    std::atomic<bool> m_renderAhead{false};
    std::atomic<bool> m_workerStop{false};
    std::atomic<double> m_aheadMs{kDefaultAheadMs};
    std::atomic<uint32_t> m_lastCallbackFrames{441};
    std::atomic<uint64_t> m_underruns{0};
    std::atomic<int64_t> m_minAhead{INT64_MAX};
    std::atomic<uint32_t> m_wakeSeq{0};                // render thread waits on changes (atomic wait/notify)
    std::atomic<bool> m_workerSleeping{false};
    std::thread m_worker;
    // audio-thread state
    uint32_t m_readOffset = 0;                         // frames of slot m_slotR already played
    uint32_t m_audioGen = 0;                           // seek generation the callback is playing
    int64_t m_waitFrames = 0;                          // > 0: silence until this many current frames are queued
    bool m_audible = false;                            // the last callback played queued audio
    // diagnostics
    std::atomic<float*> m_timingBuf{nullptr};
    std::atomic<size_t> m_timingCap{0};
    std::atomic<std::atomic<size_t>*> m_timingN{nullptr};
};

} // namespace rm
