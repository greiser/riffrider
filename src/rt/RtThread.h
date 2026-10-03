#pragma once
// Real-time thread helpers. Owned by: rt piece.
//
// PromoteAudioThread(): give the calling thread the scheduling class a
// professional audio callback gets. Windows: MMCSS "Pro Audio" task (avrt.dll,
// loaded at run time) plus THREAD_PRIORITY_TIME_CRITICAL; elsewhere a no-op
// (CoreAudio / ALSA / PulseAudio threads are already real-time or are promoted
// by miniaudio). The engine's device uses the same class through miniaudio
// (wasapi.usage = pro_audio), and the benchmark thread calls this so it is
// measured under the same conditions.
//
// ThreadCpuNow(): CPU time consumed by the calling thread so far, in
// microseconds (high resolution; used to tell "the callback did too much work"
// apart from "the callback was preempted").
#include <cstdint>

namespace rm::rt {

class AudioThreadScope {
public:
    AudioThreadScope();                  // promote the calling thread
    ~AudioThreadScope();                 // revert
    AudioThreadScope(const AudioThreadScope&) = delete;
    AudioThreadScope& operator=(const AudioThreadScope&) = delete;
    bool mmcss() const { return m_task != nullptr; }
private:
    void* m_task = nullptr;
    int m_oldPriority = 0;
};

double ThreadCpuMicros() noexcept;

} // namespace rm::rt
