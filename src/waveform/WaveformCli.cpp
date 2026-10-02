// CLI flags owned by the waveform piece.
//   --zoom <A:B>              show seconds A..B (e.g. --zoom 30:45, --zoom 61.2:61.205)
//   --wave-view <v>           wave (default) | split | spectrum
//   --wave-freq <lo:hi>       spectral display range in Hz (default 50:10000)
//   --wave-style <s>          spectral (band colours, default) | classic
//   --wave-vzoom <x>          amplitude zoom 1..64
//   --wave-follow <on|off>    page the view to follow the playhead during playback
//   --wave-select <A:B>       show a selection (seconds) without enabling the loop
//   --wave-hover <sec[@hz]>   simulate the pointer (cursor readout / note crosshair in screenshots)
//   --wave-selftest           drive the real mouse/wheel/key handlers, log PASS/FAIL
//                             (exit code 3 on failure)
//   --wave-bench [csv]        run the zoom/pan/redraw timing sweep in all three views, log a
//                             summary (and write per-frame timings to csv if given)
// Any spectral view waits (up to 60 s) for the background analysis before the
// screenshot, so captures never show the "Analysing" placeholder.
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
    p.AddLongOption("wave-view", "waveform view: wave | split | spectrum", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-freq", "spectral display range in Hz, lo:hi (default 50:10000)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-style", "waveform colouring: spectral | classic", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-vzoom", "waveform amplitude zoom 1..64", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-follow", "follow the playhead during playback: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-select", "waveform selection in seconds, A:B", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("wave-hover", "simulated pointer for screenshots: seconds[@Hz]", wxCMD_LINE_VAL_STRING);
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
        if (*v < 1 || *v > 64) { c.fail("--wave-vzoom expects 1..64"); return; }
        wf->setVerticalZoom(*v);
    }
    if (c.exitCode) return;
    if (auto s = c.str("wave-follow")) {
        if (*s == "on") wf->setFollowPlayhead(true);
        else if (*s == "off") wf->setFollowPlayhead(false);
        else { c.fail("--wave-follow expects on|off, got " + *s); return; }
    }
    if (auto s = c.str("wave-view")) {
        if (*s == "wave" || *s == "waveform") wf->setViewMode(WaveView::Wave);
        else if (*s == "split") wf->setViewMode(WaveView::Split);
        else if (*s == "spectrum" || *s == "spectral") wf->setViewMode(WaveView::Spectrum);
        else { c.fail("--wave-view expects wave|split|spectrum, got " + *s); return; }
    }
    if (auto s = c.str("wave-freq")) {
        auto r = ParseSecondsRange(*s);
        if (!r || r->first < 20 || r->second > 20000) { c.fail("--wave-freq expects lo:hi in Hz within 20..20000, got " + *s); return; }
        wf->setFreqRange(r->first, r->second);
    }
    if (c.has("wave-selftest")) {
        c.frame.Update();
        bool ok = true;
        for (const auto& line : wf->runSelfTest(ok)) Log("%s", line.c_str());
        for (const auto& line : RunWaveRasterSelfTest(ok)) Log("%s", line.c_str());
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
        Log("zoom: view %.5f..%.5f s (%.3f ms, %.2f px per sample)", wf->viewStart() / double(kEngineSampleRate),
            wf->viewEnd() / double(kEngineSampleRate), (wf->viewEnd() - wf->viewStart()) * 1000.0 / kEngineSampleRate,
            wf->waveArea().width / std::max(1.0, double(wf->viewEnd() - wf->viewStart())));
    }
    if (auto z = c.str("wave-select")) {
        auto r = ParseSecondsRange(*z);
        if (!r) { c.fail("--wave-select expects A:B seconds with B > A, got " + *z); return; }
        wf->setSelection(SecondsToFrames(r->first), SecondsToFrames(r->second));
    }
    if (wf->viewMode() != WaveView::Wave) {
        const bool ok = wf->waitSpectrum(60);
        Log("wave: spectrum %s (%d log bins, %.0f ms), display %.0f..%.0f dBFS, %.0f..%.0f Hz", ok ? "ready" : "NOT ready",
            wf->spectrogram().bins(), wf->spectrogram().buildMs(), wf->spectrogram().displayLoDb(), wf->spectrogram().displayHiDb(),
            wf->freqLo(), wf->freqHi());
    }
    if (auto h = c.str("wave-hover")) {
        double sec = 0, hz = 0;
        const auto at = h->find('@');
        try {
            sec = std::stod(h->substr(0, at));
            if (at != std::string::npos) hz = std::stod(h->substr(at + 1));
        } catch (...) { c.fail("--wave-hover expects seconds[@Hz], got " + *h); return; }
        wf->setHover(sec * kEngineSampleRate, hz);
    }
}

} // namespace

const CliModule kWaveformCli{"waveform", Register, Apply};

} // namespace rm
