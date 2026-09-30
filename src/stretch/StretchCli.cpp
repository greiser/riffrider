// CLI flags owned by the time-stretch piece.
//   --speed <x>    playback speed factor, e.g. 0.5 (pitch preserved)
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "stretch/SpeedControl.h"

#include <wx/cmdline.h>

namespace rm {
namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("speed", "playback speed factor (0.25..1.5), pitch preserved", wxCMD_LINE_VAL_STRING);
}

void Apply(CliContext& c)
{
    if (auto s = c.number("speed")) {
        if (*s < 0.25 || *s > 1.5) { c.fail("--speed must be within 0.25..1.5"); return; }
        c.frame.practice()->speedControl()->setSpeed(*s);
        Log("speed: %.3f (stretcher: %s)", *s, c.app.engine().timeStretch().name());
    }
}

} // namespace

const CliModule kStretchCli{"stretch", Register, Apply};

} // namespace rm
