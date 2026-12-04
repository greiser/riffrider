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
// Count-in (ICountIn, count-in piece) is part of the graph: renderChunk() plays
// its clicks and starts the music after them on whichever thread runs the graph
// (render thread or direct path). seek() arms a seek's count-in plan before it
// publishes the seek (same generation), so the graph never sees one without the
// other. countInHeard() follows the block the device is playing.
//
// Direct path (no device, renderOffline(), --rt-bench-direct): the graph runs
// inside renderBlock(), exactly as before; graph changes take a short mutex
// that this path only try_locks (silence for one block if it loses the race).
// renderOffline() always uses the direct path, so renders are unchanged.
#include "audio/AudioSource.h"
#include "audio/LowLatencyOutput.h"
#include "audio/Processors.h"

#include <algorithm>
#include <array>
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
    static constexpr double kCountInAheadMs = 300.0;   // ... around an every-pass count-in (capped by the FIFO size)
    static constexpr double kCountInLeadSec = 0.6;     // ... from this much output before the read head stops at B

    PlaybackEngine();
    ~PlaybackEngine();
    PlaybackEngine(const PlaybackEngine&) = delete;
    PlaybackEngine& operator=(const PlaybackEngine&) = delete;

    // Device. Returns false when no output device is available (headless CI):
    // everything except audible output (incl. offline render) still works.
    // Opening the device starts the render-ahead thread; closing stops it.
    bool openDevice();
    void closeDevice();
    bool hasDevice() const { return m_device != nullptr || m_lowOut != nullptr; }
    // The low-latency output (Windows): its pacing, for the measurement reports. Null with the portable device layer.
    const LowLatencyOutput* lowLatencyOutput() const { return m_lowOut.get(); }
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
    // Replace the source WITHOUT stopping playback (edit piece: edited audio, live level
    // preview). seekTo >= 0 moves the read head there (re-primes the stretcher); -1 keeps
    // the read head, so a same-length swap is seamless.
    void swapSource(AudioSourcePtr src, int64_t seekTo);
    void setTimeStretch(TimeStretchPtr ts);            // null -> passthrough
    ITimeStretch& timeStretch() { return *m_stretch; }
    void setLoopController(LoopControllerPtr lc);      // null -> no looping
    // Source-domain filter between the source and the reader (isolate piece). null = none.
    void setSourceFilter(SourceFilterPtr f);
    // Output-domain stage after the render-ahead FIFO (isolate piece, round 13 iteration 2; see IOutputStage). null = none.
    // The previous stage stays alive until the next change, so a callback still using it never sees a freed object.
    void setOutputStage(OutputStagePtr s);
    LoopControllerPtr loopController() const;
    // Count-in (output domain, see ICountIn). null = none.
    void setCountIn(CountInPtr ci);
    // Output frames of count-in that starting playback now would play (for
    // sizing a render), 0 when count-in is off.
    int64_t countInFramesForStart() const;
    // Output frames of count-in still to play (0 = none in progress). With
    // render-ahead running this is the render thread's state (up to the FIFO
    // target ahead of what is heard).
    int64_t countInRemaining() const { return m_ciRemainingPub.load(); }
    // Output frames of the count-in already HEARD (the block the device last played; render-ahead
    // runs up to the FIFO target ahead of it), -1 when no count-in is being heard. For the countdown.
    int64_t countInHeard() const { return m_ciHeard.load(); }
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
    // UI thread (count-in timer): stretcher housekeeping off the audio thread (ITimeStretch::maintain()).
    void maintain() { m_stretch->maintain(); }
    // renderOffline(): seek (as if clicked while playing) to source frame `second` when the render's
    // output reaches frame `first`. Testing aid for count-ins after a seek.
    void setRenderSeeks(std::vector<std::pair<int64_t, int64_t>> s) { m_renderSeeks = std::move(s); }

    // Transport.
    void play();
    void pause();
    void stop();                                       // pause + seek to 0
    // Pause with a short fade-out instead of a cut (switching songs while playing, library piece):
    // with render-ahead running, the device callback fades the next 256 queued frames (5.8 ms, as a
    // seek) to silence and pauses; this waits until it has (at most timeoutMs, then a plain pause).
    // Without render-ahead it is pause(). Returns true when the fade was played.
    bool pauseFaded(int timeoutMs = 120);
    bool isPlaying() const { return m_playing.load(); }
    void seek(int64_t frame);                          // clamped to [0, length]
    void seekSeconds(double s) { seek(SecondsToFrames(s, sampleRate())); }
    int64_t position() const;                          // audible playhead (source frames)
    double positionSeconds() const { return FramesToSeconds(position(), sampleRate()); }
    int64_t length() const;
    int sampleRate() const;

    // Mute the left and / or right output channel (any thread, lock-free). Applied last, in the device callback, so it
    // is heard at once (with a 5 ms ramp: no click); count-in clicks are muted with it. renderOffline() applies it too.
    void setChannelMute(bool left, bool right) noexcept { m_chanMute.store((left ? 1 : 0) | (right ? 2 : 0)); }
    bool leftMuted() const noexcept { return (m_chanMute.load() & 1) != 0; }
    bool rightMuted() const noexcept { return (m_chanMute.load() & 2) != 0; }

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
    int64_t fillTarget() const noexcept;     // render thread: aheadTarget(), more while counting in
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
    static constexpr uint32_t kNoGen = ~uint32_t(0);
    static uint64_t PackSeek(uint32_t gen, int64_t frame) { return (uint64_t(gen & 0xFFFFFF) << 40) | uint64_t(frame); }
    static int64_t SeekFrame(uint64_t v) { return int64_t(v & ((uint64_t(1) << 40) - 1)); }
    static uint32_t SeekGen(uint64_t v) { return uint32_t(v >> 40); }
    uint32_t nextSeekGen() noexcept { return (m_seekGen.fetch_add(1) + 1) & 0xFFFFFF; }

    // Runs the graph for one chunk (count-in clicks and/or music); applies a
    // pending seek or count-in plan. Fills `out` completely (silence after the
    // end). Outputs: the playhead after the chunk (-1 = leave it), whether the
    // source ended, whether a seek was applied, whether count-in clicks are in
    // it. `fadeOld`: a seek's count-in fades the music that was playing out
    // over 128 frames first (direct path; with render-ahead the device
    // callback fades what the listener hears instead).
    void renderChunk(float* out, size_t frames, int64_t& playhead, bool& ended, bool& seeked, bool& counting,
                     bool fadeOld) noexcept;
    size_t renderMusic(float* out, size_t frames) noexcept;
    size_t passClip(size_t got, bool& cut) noexcept;
    void stopStage() noexcept;
    bool armCountIn(ICountIn::Trigger t, int64_t pos, uint32_t seekGen, int64_t& start);   // UI thread
    void renderDirect(float* out, uint32_t frames) noexcept;
    void renderDirectLocked(float* out, uint32_t frames) noexcept;   // graph mutex held
    void consume(float* out, uint32_t frames) noexcept;
    void runOutputStage(float* out, uint32_t frames) noexcept;
    void takeClicks(const Slot& s, uint32_t from, uint32_t n, float* out, size_t at) noexcept;   // clicks out of the stage's way
    size_t peekAhead(int64_t offset, float* dst, size_t n) const noexcept;
    void dropSlot(uint32_t r) noexcept;
    void dropStale(uint32_t epoch, uint32_t gen) noexcept;
    void workerLoop();
    bool workerWants() const noexcept;
    bool renderSlot();
    void flushAhead();                                 // graph mutex held
    void wakeWorker() noexcept;
    // Channel mute on interleaved stereo output; `gain` (left, right) ramps toward the target and keeps its state.
    void applyChannelMute(float* out, uint32_t frames, float* gain) const noexcept;

    ma_device* m_device = nullptr;
    std::unique_ptr<LowLatencyOutput> m_lowOut;     // Windows: preferred over m_device (see LowLatencyOutput.h)
    std::string m_deviceName;

    mutable std::mutex m_graphMutex;                  // guards the 3 pointers below + the reader
    AudioSourcePtr m_source;
    TimeStretchPtr m_stretch;
    LoopControllerPtr m_loop;
    std::unique_ptr<Reader> m_reader;
    CountInPtr m_countIn;
    SourceFilterPtr m_filter;
    OutputStagePtr m_outStageHold[2];                 // UI thread (the current one and the one before)
    std::atomic<IOutputStage*> m_outStage{nullptr};

    // ---- count-in (graph thread = render thread or direct path, under the graph mutex) ----
    // UI -> graph: a plan armed by play()/seek()/renderOffline().
    std::atomic<int64_t> m_ciPendingFrames{0};
    std::atomic<int64_t> m_ciPendingPos{-1};
    std::atomic<uint32_t> m_ciPendingGen{kNoGen};     // seek generation the plan belongs to (kNoGen: Play)
    std::atomic<bool> m_ciCancel{false};
    std::atomic<bool> m_freshStart{true};            // play()/render start: nothing audible to fade out
    uint32_t m_ciGen = kNoGen;                        // generation of the last plan taken (its seek is done)
    bool m_musicLive = false;                         // the previous output frames were music
    // music staged in whole blocks aligned to its first frame after a count-in
    std::vector<float> m_stage;
    size_t m_stageBlock = 0, m_stageLen = 0, m_stagePos = 0;
    bool m_stageEnded = false;
    size_t m_blockFrames = kMaxBlock;               // frames per graph call (device callback / render block / offline chunk)
    int64_t m_ciTotal = 0, m_ciDone = 0;
    std::atomic<int64_t> m_ciRemainingPub{0};
    std::atomic<bool> m_nearCountIn{false};           // render thread: the read head stops at B for a count-in soon
    std::atomic<int64_t> m_ciHeard{-1};               // count-in frames heard (see countInHeard())
    int64_t m_ciAfterChunk = -1;                      // count-in frames done after the last chunk (-1: none)
    size_t m_chunkCiLo = 0, m_chunkCiHi = 0;          // output frames of the last chunk that hold count-in clicks
    std::atomic<int> m_ciPendingTrigger{0};
    int m_ciTrigger = 0;
    int64_t m_ciSource = 0;
    int64_t m_outCount = 0;                           // output frames rendered
    std::array<CountInEvent, 64> m_ciEvents{};
    std::atomic<int> m_ciEventCount{0};
    std::vector<std::pair<int64_t, int64_t>> m_renderSeeks;
    // the music since the last cold start after a count-in (exact loop-pass end)
    int64_t m_segSrc = 0, m_segOut = 0, m_segJumps = 0;
    double m_segSpeed = 1.0;
    bool m_segExact = false;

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
    // output stage (audio thread): this callback's count-in clicks (kept out of the stage), whether it played queued
    // music, where the read head and the FIFO's epoch / generation were, and stream breaks (seek, flush, wait)
    std::vector<float> m_clickBuf;
    bool m_cbClicks = false, m_cbStream = false, m_cbBreakAfter = false, m_stageBreak = true;
    IOutputStage* m_cbStage = nullptr;
    uint32_t m_cbEpoch = 0, m_cbGen = 0;
    std::atomic<bool> m_fadeOutReq{false};             // pauseFaded(): fade out, then pause (callback clears it)
    std::atomic<bool> m_fadeOutPlayed{false};
    std::atomic<int> m_chanMute{0};                    // bit 0 left, bit 1 right (setChannelMute)
    float m_chanGain[2] = {1.0f, 1.0f};                // audio thread: the gains now (ramping to the mute target)
    // diagnostics
    std::atomic<float*> m_timingBuf{nullptr};
    std::atomic<size_t> m_timingCap{0};
    std::atomic<std::atomic<size_t>*> m_timingN{nullptr};
};

} // namespace rm
