#pragma once
// A/B loop controller plugged into PlaybackEngine. Owned by: loop/region piece.
#include "audio/Processors.h"

#include <atomic>

namespace rm {

class ABLoopController final : public ILoopController {
public:
    // UI thread.
    void setRegion(int64_t a, int64_t b) { m_a = a; m_b = b; }
    void setEnabled(bool on) { m_enabled = on; }
    int64_t start() const { return m_a; }
    int64_t end() const { return m_b; }
    bool enabled() const { return m_enabled; }
    int passes() const { return m_passes; }   // completed loop passes

    // Audio thread.
    LoopDecision decide(int64_t pos, int64_t maxFrames) noexcept override;
    void onJump(int64_t, int64_t) noexcept override { ++m_passes; }

private:
    std::atomic<int64_t> m_a{0}, m_b{0};
    std::atomic<bool> m_enabled{false};
    std::atomic<int> m_passes{0};
};

} // namespace rm
