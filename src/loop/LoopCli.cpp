// CLI flags owned by the loop piece.
//   --loop <A:B>   enable an A-B loop in seconds and seek to A
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "loop/LoopControls.h"

#include <wx/cmdline.h>

namespace rm {
namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("loop", "enable A-B loop in seconds, A:B (seeks to A)", wxCMD_LINE_VAL_STRING);
}

void Apply(CliContext& c)
{
    if (auto l = c.str("loop")) {
        auto r = ParseSecondsRange(*l);
        if (!r) { c.fail("--loop expects A:B seconds with B > A, got " + *l); return; }
        const int64_t a = SecondsToFrames(r->first), b = SecondsToFrames(r->second);
        c.frame.practice()->loopControls()->setRegion(a, b, true);
        c.app.engine().seek(a);
        Log("loop: %.3f..%.3f s", r->first, r->second);
    }
}

} // namespace

const CliModule kLoopCli{"loop", Register, Apply};

} // namespace rm
