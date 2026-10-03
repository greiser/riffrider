// CLI flags owned by the rt (real-time safety) piece. Applied after every other
// module (stretch, loop, waveform, stems), so the benchmark measures the graph
// the other flags set up: --speed, --pitch, --loop*, --count-in, --stem-solo /
// --stems-preset (stem mixer), --speed-schedule.
//   --rt-bench                 real-time deadline benchmark of the whole playback path
//                              (see rt/RtBench.h); exit 7 on any over-budget callback,
//                              underrun or graph-lock miss. Add --exit-after 0.1 to quit.
//   --rt-bench-runs <n>        runs (default 5)
//   --rt-bench-seconds <s>     output seconds per run (default 30)
//   --rt-bench-live            a second thread does what a user does while playing:
//                              speed changes, slider drags, pitch, seeks, loop on/off
//   --rt-bench-direct          measure the old path (graph inside the device callback,
//                              no render-ahead thread) for comparison
//   --rt-bench-ahead <ms>      render-ahead FIFO target for the run (default: the engine's)
//   --rt-bench-start <sec>     where each run starts (default: the current playhead, or
//                              30 s when the playhead is at 0)
//   --rt-bench-block <frames>  frames per callback (default 441 = 10 ms)
//   --rt-bench-csv <file>      per-callback and per-render-block CSV
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "rt/RtBench.h"

#include <wx/cmdline.h>

#include <algorithm>

namespace rm {
namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongSwitch("rt-bench", "real-time deadline benchmark of the playback path (exit 7 on a missed deadline)");
    p.AddLongOption("rt-bench-runs", "rt-bench: number of runs (default 5)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("rt-bench-seconds", "rt-bench: output seconds per run (default 30)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("rt-bench-live", "rt-bench: change speed/pitch, drag, seek and toggle the loop while playing");
    p.AddLongSwitch("rt-bench-direct", "rt-bench: measure the graph inside the callback (no render-ahead thread)");
    p.AddLongOption("rt-bench-ahead", "rt-bench: render-ahead FIFO target in ms (default: the engine's, 20..300)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("rt-bench-start", "rt-bench: start position in seconds (default: playhead, or 30 at 0)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("rt-bench-block", "rt-bench: frames per callback (default 441)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("rt-bench-csv", "rt-bench: write per-callback timings to this CSV file", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("rt-bench-wav", "rt-bench: write what the callbacks of run 1 output to this float WAV", wxCMD_LINE_VAL_STRING);
}

void Apply(CliContext& c)
{
    if (!c.has("rt-bench")) return;
    auto& engine = c.app.engine();
    if (engine.length() <= 0) { c.fail("--rt-bench needs --load"); return; }
    RtBenchOptions o;
    if (auto v = c.number("rt-bench-runs")) {
        if (*v < 1 || *v > 1000) { c.fail("--rt-bench-runs must be 1..1000"); return; }
        o.runs = int(*v);
    }
    if (auto v = c.number("rt-bench-seconds")) {
        if (*v < 0.1 || *v > 3600) { c.fail("--rt-bench-seconds must be 0.1..3600"); return; }
        o.seconds = *v;
    }
    if (auto v = c.number("rt-bench-block")) {
        if (*v < 16 || *v > 4096) { c.fail("--rt-bench-block must be 16..4096"); return; }
        o.block = uint32_t(*v);
    }
    const int sr = engine.sampleRate();
    if (auto v = c.number("rt-bench-start")) {
        if (*v < 0) { c.fail("--rt-bench-start must be >= 0"); return; }
        o.startFrame = std::min<int64_t>(SecondsToFrames(*v, sr), engine.length());
    } else {
        o.startFrame = engine.position() > 0 ? engine.position() : std::min<int64_t>(30 * int64_t(sr), engine.length() / 4);
    }
    if (c.exitCode) return;
    o.live = c.has("rt-bench-live");
    o.direct = c.has("rt-bench-direct");
    if (auto v = c.number("rt-bench-ahead")) {
        if (*v < 20 || *v > 300) { c.fail("--rt-bench-ahead must be 20..300 ms"); return; }
        o.aheadMs = *v;
    }
    if (c.exitCode) return;
    if (auto v = c.str("rt-bench-csv")) o.csv = *v;
    if (auto v = c.str("rt-bench-wav")) o.wav = *v;
    const RtBenchResult r = RunRtBench(engine, o);
    if (!r.pass()) {
        Log("error: rt-bench: %d callback(s) over the %.0f us budget, %llu underrun(s), %llu graph-lock miss(es)",
            r.overBudget, r.budgetUs, static_cast<unsigned long long>(r.underruns),
            static_cast<unsigned long long>(r.lockMisses));
        c.exitCode = 7;
    }
}

} // namespace

const CliModule kRtCli{"rt", Register, Apply};

} // namespace rm
