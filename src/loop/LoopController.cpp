#include "loop/LoopController.h"

namespace rm {

LoopDecision ABLoopController::decide(int64_t pos, int64_t maxFrames) noexcept
{
    const int64_t a = m_a.load(), b = m_b.load();
    if (!m_enabled.load() || b <= a) return {maxFrames, -1};
    // Only loop while the read head is inside [a, b]; playing from before A
    // runs into the loop, seeking past B plays on normally.
    if (pos < a || pos > b) return {maxFrames, -1};
    const int64_t untilEnd = b - pos;
    if (untilEnd > maxFrames) return {maxFrames, -1};
    return {untilEnd, a};
}

} // namespace rm
