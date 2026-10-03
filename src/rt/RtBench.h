#pragma once
// Real-time deadline benchmark of the WHOLE playback path. Owned by: rt piece.
//
// Drives PlaybackEngine::renderBlock() -- the exact function the device
// callback runs -- in device-sized callbacks (441 frames = 10 ms), paced like
// a device (one callback per period, high-resolution timer), on a thread
// promoted exactly like the device's audio thread (MMCSS "Pro Audio",
// time-critical). By default the engine's render-ahead thread is running, as
// it is whenever a device is open: the graph -- source (BufferSource or the
// StemMixer) -> loop controller -> Rubber Band stretcher -> transient restorer
// -> limiter -- runs there, and the callback copies from the FIFO. `direct`
// measures the old path instead (graph inside the callback), for comparison.
// Whatever the CLI set up before (speed, pitch, --loop, --stem-solo,
// --speed-schedule, count-in) is what gets measured. `live` adds a second
// "UI" thread that does what a user does while it plays: speed changes and
// slider drags through engine.setSpeed(), pitch changes, seeks and loop on/off.
//
// A run FAILS on any device callback over its budget (the device period), any
// underrun (callback found the FIFO short: an audible dropout) and any
// graph-lock miss (direct path: silence because the UI held the mutex).
// Reported per run and over all runs: callback mean, p50, p99, p99.9, max,
// over budget, over half budget, underruns, lock misses, the slowest callbacks
// with their own CPU time (wall >> cpu = preempted, not too much work), and
// for the render thread its per-block times and the minimum FIFO fill seen
// while playing (the slack left).
#include <cstdint>
#include <string>

namespace rm {

class PlaybackEngine;

struct RtBenchOptions {
    int runs = 5;
    double seconds = 30.0;        // output seconds per run
    bool live = false;            // UI thread changes speed/pitch, drags, seeks, toggles the loop
    bool direct = false;          // measure the graph inside the callback (no render-ahead)
    double aheadMs = 0;           // render-ahead FIFO target (0: the engine's, PlaybackEngine::kDefaultAheadMs)
    int64_t startFrame = -1;      // -1: the engine's current position
    uint32_t block = 441;         // frames per callback (10 ms at 44.1 kHz)
    std::string csv;              // optional per-callback / per-block CSV
    std::string wav;              // optional: float WAV of what run 1's callbacks output (integration check)
};

struct RtBenchResult {
    int callbacks = 0;
    double budgetUs = 0, meanUs = 0, p50Us = 0, p99Us = 0, p999Us = 0, maxUs = 0;
    int overBudget = 0, overHalf = 0;
    uint64_t lockMisses = 0, underruns = 0;
    double workerP99Us = 0, workerP999Us = 0, workerMaxUs = 0;
    int workerOverPeriod = 0;
    double minAheadMs = 1e9;
    bool pass() const { return overBudget == 0 && lockMisses == 0 && underruns == 0; }
};

// Runs the benchmark (blocks the calling thread until done). The engine must
// have a source. Its device, if open, is closed meanwhile and reopened; the
// position, speed, pitch, loop switch and render-ahead state are restored.
// Logs one line per run plus "rt-bench: RESULT PASS|FAIL ...".
RtBenchResult RunRtBench(PlaybackEngine& engine, const RtBenchOptions& opt);

} // namespace rm
