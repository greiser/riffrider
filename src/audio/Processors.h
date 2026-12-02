#pragma once
// The two plug-in seams of the PlaybackEngine. Owned by: app shell (foundation);
// implemented by the time-stretch piece (ITimeStretch) and the loop piece
// (ILoopController). Changing these signatures is an interface change: note it
// in ARCHITECTURE.md.
//
// Signal flow (audio thread, once per block):
//
//   IAudioSource --read--> SourceReader --pull--> ITimeStretch --> output
//                           ^   (read head, consults ILoopController
//                           |    to wrap A->B before crossing the end)
//                      pending seek
//
// The stretch processor PULLS source frames through ISourceReader as needed
// (at speed 0.5 it pulls ~half as many frames as it outputs). The reader
// handles loop wrap-around transparently, so the stretcher just sees a
// continuous stream; it is told about discontinuities via ISourceReader::
// consumeDiscontinuity() if it wants to crossfade / flush.
#include <cstddef>
#include <cstdint>
#include <memory>

namespace rm {

class IAudioSource;

class ISourceReader {
public:
    virtual ~ISourceReader() = default;
    // Pull up to `frames` interleaved stereo frames from the read head (loop
    // wrap already applied). Returns frames delivered; 0 = end of source.
    virtual size_t pull(float* dst, size_t frames) noexcept = 0;
    // Source-timeline frame index of the next frame pull() will deliver.
    virtual int64_t position() const noexcept = 0;
    // True once the source is exhausted (no loop to wrap to).
    virtual bool atEnd() const noexcept = 0;
    // True if a loop jump happened since the last call (clears the flag).
    virtual bool consumeDiscontinuity() noexcept = 0;
};

// Pitch-preserving time stretch. Implementations: PassthroughStretch (default,
// ignores speed), RubberBand R3 (time-stretch piece).
class ITimeStretch {
public:
    virtual ~ITimeStretch() = default;
    virtual const char* name() const noexcept = 0;
    // Non-RT. Called before playback starts or when the source changes.
    virtual void prepare(int sampleRate, int channels, size_t maxBlockFrames) = 0;
    // Any thread. 1.0 = normal, 0.5 = half speed. Pitch must be preserved.
    virtual void setSpeed(double speed) noexcept = 0;
    virtual double speed() const noexcept = 0;
    // Audio thread. Called after a seek (source position jumped); drop state.
    virtual void reset() noexcept = 0;
    // Audio thread. Like reset(), but the next process() call starts a new
    // stream after silence (a count-in just played instead of the music): prime
    // at once so output frame 0 is exactly the new source position, exactly as
    // the first block of a fresh render. Default: reset().
    virtual void resetCold() noexcept { reset(); }
    // Not the audio thread (UI timer, or between the blocks of an offline render): housekeeping that must
    // not run in a callback, e.g. building what the next resetCold() swaps in. Default: nothing.
    virtual void maintain() {}
    // Audio thread. Produce exactly `frames` output frames into `out`
    // (interleaved stereo) unless the source ends; return frames produced.
    virtual size_t process(ISourceReader& src, float* out, size_t frames) noexcept = 0;
    // Source frames that have been pulled but not yet heard. The engine
    // subtracts this from the reader position to report the audible playhead.
    virtual int64_t latencySourceFrames() const noexcept { return 0; }
};
using TimeStretchPtr = std::unique_ptr<ITimeStretch>;

// Loop decision for the next stretch of source frames from `pos`.
struct LoopDecision {
    int64_t readable;   // frames that may be read contiguously from pos
    int64_t jumpTo;     // after reading `readable` frames jump here; -1 = no jump
};

// A/B loop / practice-region logic. Implementations live in src/loop.
class ILoopController {
public:
    virtual ~ILoopController() = default;
    // Audio thread, real-time safe. `maxFrames` is how many frames the reader
    // wants. Return {maxFrames, -1} for "no loop boundary in range". To loop,
    // return {framesUntilEnd, loopStart} with framesUntilEnd <= maxFrames.
    virtual LoopDecision decide(int64_t pos, int64_t maxFrames) noexcept = 0;
    // Audio thread notification after a jump was taken (e.g. to count passes).
    virtual void onJump(int64_t from, int64_t to) noexcept {}
    // Audio thread. Called by the reader right after it copied `frames`
    // contiguous source frames starting at source position `pos` into `dst`
    // (never spanning a jump). The controller may rewrite them in place, e.g.
    // to crossfade across a loop seam (reading extra frames from `src`) or to
    // insert count-in clicks. Must be real-time safe.
    virtual void processRead(IAudioSource& src, int64_t pos, float* dst, size_t frames) noexcept {}
    // Audio thread. Asked right before the reader takes the jump `from` -> `to`
    // that decide() requested. true = stop the read head here instead (the
    // stretcher drains, so the pass ends exactly at `from`), play a count-in
    // (ICountIn, Trigger::LoopPass) and only then continue at `to`. onJump()
    // is still called, when the head moves to `to`.
    virtual bool countInBeforeJump(int64_t from, int64_t to) noexcept { return false; }
    // Audio thread. The next read starts at `pos` right after a count-in (from
    // silence, on the downbeat): it is not a seek inside running audio, so no
    // de-click fade-in is wanted.
    virtual void startsAfterCountIn(int64_t pos) noexcept {}
    // Any thread, real-time safe. The source frame (B) where the read head will stop for a count-in
    // before the next pass (countInBeforeJump), or -1 when no pass ends with one. Lets the render-ahead
    // thread fill further ahead before the drain at B (round 9).
    virtual int64_t countInStopAt() const noexcept { return -1; }
};
using LoopControllerPtr = std::shared_ptr<ILoopController>;

// Count-in before playback, in the OUTPUT domain (after the time-stretcher, so
// the clicks are never smeared and their spacing is exact at any speed). The
// engine asks for a plan whenever playback (re)starts: play(), a seek while
// playing, the start of an offline render, or a loop pass that asked for one
// (ILoopController::countInBeforeJump). It then renders `frames` output frames
// of clicks and starts the music (stretcher reset cold) on the next output
// frame, at source frame `startPos`. Implemented in src/countin.
class ICountIn {
public:
    enum class Trigger { Play, Seek, LoopPass };
    struct Plan {
        int64_t frames = 0;      // output frames of count-in (0 = none)
        int64_t startPos = -1;   // source frame the music starts at (-1 = the requested position)
    };
    virtual ~ICountIn() = default;
    // Any thread (UI thread for Play/Seek, audio thread for LoopPass; must be
    // real-time safe for LoopPass). `speed` is the current practice speed.
    virtual Plan plan(Trigger t, int64_t pos, double speed) noexcept = 0;
    // Audio thread: write count-in output frames [offset, offset + frames) of
    // the current plan (interleaved stereo, overwrites dst).
    virtual void render(float* dst, int64_t offset, size_t frames) noexcept = 0;
    // Audio thread: the count-in in progress was dropped (pause, new plan).
    virtual void cancel() noexcept {}
};
using CountInPtr = std::shared_ptr<ICountIn>;

// Source-domain filter (isolate piece): sits between the source and the reader, so it runs
// BEFORE the loop wrap and the time-stretcher (it follows loops, speed, count-in and edits
// for free). It is random access on the source timeline: read() must return what
// src.read(pos, dst, frames) would return, processed, as a pure function of the source
// around pos (look-ahead allowed, no added latency). Installed with
// PlaybackEngine::setSourceFilter(); a filter that is switched off must return
// src.read(...) unchanged (bit-identical renders).
class ISourceFilter {
public:
    virtual ~ISourceFilter() = default;
    // Audio thread (graph mutex held). Real-time safe.
    virtual size_t read(IAudioSource& src, int64_t pos, float* dst, size_t frames) noexcept = 0;
    // Graph mutex held: the engine's source was replaced (new song, stems, edit); drop caches.
    virtual void sourceChanged() noexcept {}
    // Graph thread, before each chunk (round 13 iteration 2): true when this chunk is rendered ahead for the device and
    // an output stage (IOutputStage) will process it after the FIFO; false on the direct path and in renderOffline().
    // A filter that hands part of its work to its output stage does only the rest while this is true.
    virtual void setOutputStageActive(bool) noexcept {}
};
using SourceFilterPtr = std::shared_ptr<ISourceFilter>;

// Round 13 iteration 2 (isolate piece): the FIFO's queued audio after the block an output stage is processing.
class IAheadReader {
public:
    virtual ~IAheadReader() = default;
    // Audio thread: copy up to n queued output frames starting `offset` frames after the block being processed
    // (count-in clicks read as silence). Returns the frames copied (fewer when less is queued).
    virtual size_t peek(int64_t offset, float* dst, size_t n) const noexcept = 0;
};

// Output-domain stage (round 13 iteration 2, isolate piece): runs in the device callback on the music about to be
// played, AFTER the render-ahead FIFO and the time-stretcher, so a change to it is heard at once (the FIFO and the
// stretcher's latency are in front of every source-domain change). It may look ahead into the FIFO (IAheadReader);
// the engine keeps lookaheadFrames() more queued while it asks for them. Count-in clicks bypass it. Only with
// render-ahead running (a device, or the paced test consumers); the direct path and renderOffline() never call it.
class IOutputStage {
public:
    virtual ~IOutputStage() = default;
    // Any thread: frames of look-ahead wanted beyond the block (0 = idle).
    virtual int64_t lookaheadFrames() const noexcept = 0;
    // Audio thread, real-time safe: process `frames` interleaved stereo frames of music in place.
    virtual void process(float* io, size_t frames, const IAheadReader& ahead) noexcept = 0;
    // Audio thread: the stream broke (seek, flush, new source): forget what was played before.
    virtual void reset() noexcept = 0;
};
using OutputStagePtr = std::shared_ptr<IOutputStage>;

} // namespace rm
