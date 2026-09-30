// CLI flags owned by the waveform piece.
//   --zoom <A:B>              show seconds A..B (e.g. --zoom 30:45)
//   --wave-style <s>          spectral (default) | classic
//   --wave-vzoom <x>          amplitude zoom 1..16
//   --wave-follow <on|off>    page the view to follow the playhead during playback
//   --wave-select <A:B>       show a selection (seconds) without enabling the loop
//   --wave-selftest           drive the real mouse/wheel/key handlers, log PASS/FAIL
//                             (exit code 3 on failure)
//   --wave-bench [csv]        run the zoom/pan/redraw timing sweep, log a summary
//                             (and write per-frame timings to csv if given)
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "waveform/WaveformPanel.h"

#include <wx/cmdline.h>

namespace rm {
namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("zoom", "waveform view range in seconds, A:B", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-style", "waveform colouring: spectral | classic", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-vzoom", "waveform amplitude zoom 1..16", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-follow", "follow the playhead during playback: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-select", "waveform selection in seconds, A:B", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("wave-selftest", "run the waveform interaction self-test (synthetic mouse/wheel/key events)");
    p.AddLongOption("wave-bench", "run the waveform zoom/redraw benchmark; value: CSV path or '-'", wxCMD_LINE_VAL_STRING,
                    wxCMD_LINE_PARAM_OPTIONAL);
}

void Apply(CliContext& c)
{
    auto* wf = c.frame.practice()->waveform();
    if (auto s = c.str("wave-style")) {
        if (*s == "spectral") wf->setStyle(WaveStyle::Spectral);
        else if (*s == "classic") wf->setStyle(WaveStyle::Classic);
        else { c.fail("--wave-style expects spectral|classic, got " + *s); return; }
    }
    if (auto v = c.number("wave-vzoom")) {
        if (*v < 1 || *v > 16) { c.fail("--wave-vzoom expects 1..16"); return; }
        wf->setVerticalZoom(*v);
    }
    if (c.exitCode) return;
    if (auto s = c.str("wave-follow")) {
        if (*s == "on") wf->setFollowPlayhead(true);
        else if (*s == "off") wf->setFollowPlayhead(false);
        else { c.fail("--wave-follow expects on|off, got " + *s); return; }
    }
    if (c.has("wave-selftest")) {
        c.frame.Update();
        bool ok = true;
        for (const auto& line : wf->runSelfTest(ok)) Log("%s", line.c_str());
        Log("wave-selftest: %s", ok ? "ALL PASS" : "FAILED");
        if (!ok) { c.fail("wave-selftest failed"); return; }
    }
    if (c.has("wave-bench")) {
        std::string csv = c.str("wave-bench").value_or("");
        if (csv == "-") csv.clear();
        c.frame.Update();
        for (const auto& line : wf->runBenchmark(csv)) Log("%s", line.c_str());
        if (!csv.empty()) Log("wave-bench: per-frame timings -> %s", csv.c_str());
    }
    if (auto z = c.str("zoom")) {
        auto r = ParseSecondsRange(*z);
        if (!r) { c.fail("--zoom expects A:B seconds with B > A, got " + *z); return; }
        wf->setViewExact(r->first * kEngineSampleRate, r->second * kEngineSampleRate, false);
        Log("zoom: view %.4f..%.4f s", wf->viewStart() / double(kEngineSampleRate), wf->viewEnd() / double(kEngineSampleRate));
    }
    if (auto z = c.str("wave-select")) {
        auto r = ParseSecondsRange(*z);
        if (!r) { c.fail("--wave-select expects A:B seconds with B > A, got " + *z); return; }
        wf->setSelection(SecondsToFrames(r->first), SecondsToFrames(r->second));
    }
}

} // namespace

const CliModule kWaveformCli{"waveform", Register, Apply};

} // namespace rm
