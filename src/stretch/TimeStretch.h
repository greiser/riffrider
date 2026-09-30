#pragma once
// Time-stretch processors. Owned by: time-stretch/speed piece.
//
// CreateDefaultTimeStretch() is what the engine installs at startup; the
// time-stretch piece changes it to return its Rubber Band R3 ("finer")
// implementation. rm::rubberband is already linked (see cmake/Dependencies.cmake).
#include "audio/Processors.h"

#include <atomic>

namespace rm {

// Placeholder: plays the source unchanged and IGNORES speed (logs once).
class PassthroughStretch final : public ITimeStretch {
public:
    const char* name() const noexcept override { return "passthrough"; }
    void prepare(int, int, size_t) override {}
    void setSpeed(double s) noexcept override { m_speed = s; }
    double speed() const noexcept override { return m_speed; }
    void reset() noexcept override {}
    size_t process(ISourceReader& src, float* out, size_t frames) noexcept override { return src.pull(out, frames); }
private:
    std::atomic<double> m_speed{1.0};
};

TimeStretchPtr CreateDefaultTimeStretch();

} // namespace rm
