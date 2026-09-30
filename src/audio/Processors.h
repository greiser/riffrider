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
};
using LoopControllerPtr = std::shared_ptr<ILoopController>;

} // namespace rm
