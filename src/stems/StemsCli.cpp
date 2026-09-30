// CLI flags owned by the stems piece. (None yet; add e.g. --stems-separate,
// --stem-gains drums=0,vocals=1 here. `--tab stems` is a shell flag.)
#include "app/Cli.h"

#include <wx/cmdline.h>

namespace rm {
namespace {
void Register(wxCmdLineParser&) {}
void Apply(CliContext&) {}
} // namespace

const CliModule kStemsCli{"stems", Register, Apply};

} // namespace rm
