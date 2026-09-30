// CLI flags owned by the waveform piece.
//   --zoom <A:B>   show seconds A..B (e.g. --zoom 30:45)
#include "app/Cli.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "waveform/WaveformPanel.h"

#include <wx/cmdline.h>

namespace rm {
namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("zoom", "waveform view range in seconds, A:B", wxCMD_LINE_VAL_STRING);
}

void Apply(CliContext& c)
{
    if (auto z = c.str("zoom")) {
        auto r = ParseSecondsRange(*z);
        if (!r) { c.fail("--zoom expects A:B seconds with B > A, got " + *z); return; }
        auto* wf = c.frame.practice()->waveform();
        wf->setView(SecondsToFrames(r->first), SecondsToFrames(r->second));
    }
}

} // namespace

const CliModule kWaveformCli{"waveform", Register, Apply};

} // namespace rm
