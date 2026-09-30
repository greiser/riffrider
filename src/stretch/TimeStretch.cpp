#include "stretch/TimeStretch.h"

// Compile-time check that the Rubber Band headers/lib are wired up for the
// time-stretch piece (the library itself is linked via rm::rubberband).
#include <rubberband/RubberBandStretcher.h>

namespace rm {

TimeStretchPtr CreateDefaultTimeStretch()
{
    return std::make_unique<PassthroughStretch>();
}

} // namespace rm
