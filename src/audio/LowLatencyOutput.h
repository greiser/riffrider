#pragma once
// LowLatencyOutput (round 13 iteration 3): the playback device on Windows, written so that what the device callback
// produces reaches the system mixer as early as the shared-mode engine allows. Owned by: audio core.
//
// Why: a Focus tuning step is applied in the device callback (isolate::FocusStage), so the time from the callback to
// the speakers is the time a step takes to be heard. A general-purpose device layer keeps the client buffer full
// (about 23 ms here, on top of the engine's own 10 ms period) and renders a period before it can hand it over.
// Measured with WASAPI loopback that was 20-50 ms from the callback to the sound.
//
// How: one shared-mode, event-driven WASAPI stream at the engine rate (Windows converts the rate). On each engine
// period (the event) the thread tops the client buffer up to ONE engine period plus a 2 ms margin, rendering exactly
// the frames the engine takes at its next pass (the buffer itself is larger: headroom only). A change made in the
// callback is therefore heard at the engine's next pass. If a top-up ever comes too late (the buffer ran dry), the
// margin grows by a quarter period, so a loaded machine trades a few milliseconds for no dropouts. An optional wait
// after the event (dev: RIFFRIDER_AUDIO_PACE) would hand the frames over later still; measured, it saved ~2 ms but a
// late timer wake (up to ~10 ms under load) dropped out, so it is off. The default output device is followed (a
// device change or loss re-opens the stream on the new default device).
//
// Real-time safety: the render thread runs at MMCSS "Pro Audio" priority; while it streams it only waits, asks the
// device for buffer space and calls the callback (no allocation, no locks, no logging). Opening or re-opening the
// stream (start, device change) is not on that path.
//
// Not Windows, or the stream cannot be opened: open() returns false and the engine uses its portable device layer.
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

namespace rm {

class LowLatencyOutput {
public:
    using Callback = void (*)(void* user, float* out, uint32_t frames);

    LowLatencyOutput();
    ~LowLatencyOutput();
    LowLatencyOutput(const LowLatencyOutput&) = delete;
    LowLatencyOutput& operator=(const LowLatencyOutput&) = delete;

    // Opens the default output device (stereo float at sampleRate) and starts streaming. False: not available.
    bool open(int sampleRate, Callback cb, void* user);
    void close();
    // Stop calling the callback (returns once no callback runs) / resume.
    void pause();
    void resume();

    std::string deviceName() const;
    uint32_t periodFrames() const noexcept { return m_period.load(std::memory_order_relaxed); }
    uint32_t bufferFrames() const noexcept { return m_bufferFrames.load(std::memory_order_relaxed); }
    // Measurement: top-ups that found the buffer already empty (a likely dropout), the current margin and delay.
    uint64_t lateCount() const noexcept { return m_late.load(std::memory_order_relaxed); }
    uint32_t marginFrames() const noexcept { return m_margin.load(std::memory_order_relaxed); }
    double delayMs() const noexcept { return m_delayUs.load(std::memory_order_relaxed) / 1000.0; }

    // Pacing diagnostics: the least the buffer held at a top-up, the longest gap between the engine's periods and the
    // latest a top-up woke after its due time (microseconds).
    uint32_t minPadFrames() const noexcept { return m_minPad.load(std::memory_order_relaxed); }
    int64_t maxPeriodGapUs() const noexcept { return m_maxGapUs.load(std::memory_order_relaxed); }
    int64_t maxWakeLateUs() const noexcept { return m_maxWakeLateUs.load(std::memory_order_relaxed); }

    struct Impl;

private:
    std::unique_ptr<Impl> m_impl;
    std::atomic<uint32_t> m_period{0};
    std::atomic<uint32_t> m_bufferFrames{0};
    std::atomic<uint64_t> m_late{0};
    std::atomic<uint32_t> m_margin{0};
    std::atomic<int32_t> m_delayUs{0};
    std::atomic<uint32_t> m_minPad{UINT32_MAX};
    std::atomic<int64_t> m_maxGapUs{0};
    std::atomic<int64_t> m_maxWakeLateUs{0};
    friend struct Impl;
};

} // namespace rm
