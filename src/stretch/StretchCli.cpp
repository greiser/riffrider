// CLI flags owned by the time-stretch piece.
//   --speed <x>               playback speed factor 0.25..2.0, pitch preserved (e.g. 0.5)
//   --pitch <semitones>       independent pitch shift, -12..12, fractions allowed (e.g. -2, 0.5)
//   --cents <c>               extra fine pitch shift in cents, -100..100 (added to --pitch)
//   --stretch-config <opts>   stretcher options for A/B tests, "key=value,...":
//                             engine=rb3|passthrough, channels=together|apart,
//                             formant=on|off, window=standard|short, limiter=on|clip|off, ceiling=<dBFS>,
//                             release=<ms>, transients=restore|legacy|off, tdom=<dB>, bypass=on|off,
//                             pitchmode=consistency|quality|speed
//   --speed-schedule <list>   speed automation during --render-wav, keyed on output
//                             seconds: "0=1.0,4=0.5,8=0.75" (tests live speed changes)
//   --stretch-bench           real-time safety benchmark: runs a separate stretcher
//                             over the loaded track in 441-frame (10 ms) callbacks with
//                             a seek and speed/pitch changes, logs per-callback CPU time
//                             (combine with --render-wav or --exit-after to quit)
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "stretch/SpeedControl.h"
#include "stretch/TimeStretch.h"

#include <wx/cmdline.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <sstream>
#include <vector>

namespace rm {
namespace {

// Minimal read head over a decoded track for the benchmark (no loop).
class BenchReader final : public ISourceReader {
public:
    explicit BenchReader(const AudioData& d) : m_d(d) {}
    size_t pull(float* dst, size_t frames) noexcept override
    {
        const int64_t len = m_d.frames();
        const size_t n = size_t(std::clamp<int64_t>(len - pos, 0, int64_t(frames)));
        std::memcpy(dst, m_d.samples.data() + pos * kChannels, n * kChannels * sizeof(float));
        pos += int64_t(n);
        return n;
    }
    int64_t position() const noexcept override { return pos; }
    bool atEnd() const noexcept override { return pos >= m_d.frames(); }
    bool consumeDiscontinuity() noexcept override { return false; }
    int64_t pos = 0;
private:
    const AudioData& m_d;
};

void RunBench(CliContext& c)
{
    auto track = c.app.track();
    if (!track || track->frames() < 60 * int64_t(track->sampleRate)) { c.fail("--stretch-bench needs a loaded track >= 60 s"); return; }
    using clock = std::chrono::steady_clock;
    const int sr = track->sampleRate;
    const size_t block = 441;                                   // 10 ms device period
    RubberBandStretch ts;
    ts.prepare(sr, kChannels, 4096);
    BenchReader rd(*track);
    rd.pos = 30 * int64_t(sr);
    ts.setSpeed(0.5);
    ts.reset();
    std::vector<float> out(block * kChannels);
    std::vector<double> us;
    double afterSeek = 0, firstBlock = 0;
    int silentAfterSeek = -1;
    const int calls = 3000;                                     // 30 s of output
    for (int i = 0; i < calls; ++i) {
        if (i == 1000) { rd.pos = 90 * int64_t(sr); ts.reset(); }  // seek while playing
        if (i == 1500) ts.setSpeed(0.75);
        if (i == 1800) ts.setPitchSemitones(-2.0);
        if (i == 2100) ts.setPitchSemitones(0.0);
        if (i == 2400) ts.setSpeed(1.0);
        if (i == 2700) ts.setSpeed(0.33);
        const auto t0 = clock::now();
        ts.process(rd, out.data(), block);
        const double dt = std::chrono::duration<double, std::micro>(clock::now() - t0).count();
        us.push_back(dt);
        if (i == 0) firstBlock = dt;
        if (i == 1000) afterSeek = dt;
        if (i >= 1000 && silentAfterSeek < 0) {
            bool silent = true;
            for (size_t k = 0; k < block * kChannels && silent; ++k) silent = out[k] == 0.0f;
            if (!silent && i > 1000) silentAfterSeek = i - 1001;     // whole silent blocks after the seek block
        }
    }
    const double liveMax = *std::max_element(us.begin() + 1, us.end());
    std::vector<double> sorted = us;
    std::sort(sorted.begin(), sorted.end());
    double mean = 0;
    for (double v : us) mean += v;
    mean /= double(us.size());
    const double budget = 1e6 * double(block) / sr;
    Log("stretch-bench: %d callbacks of %zu frames (budget %.0f us): mean %.0f us (%.1f%% CPU), p99 %.0f us, p99.9 %.0f us, "
        "max while playing %.0f us (incl. a live seek, speed and pitch changes), blocks over budget while playing: %d; "
        "cold start (first block, nothing playing yet) %.0f us; live seek block %.0f us + %d silent block(s) while re-priming "
        "(stretcher cost on the calling thread, back to back; the device deadline is measured by --rt-bench)",
        calls, block, budget, mean, 100.0 * mean / budget, sorted[size_t(calls * 0.99)], sorted[size_t(calls * 0.999)],
        liveMax, int(std::count_if(us.begin() + 1, us.end(), [&](double v) { return v > budget; })),
        firstBlock, afterSeek, silentAfterSeek);
}

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("speed", "playback speed factor (0.25..2.0), pitch preserved", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("pitch", "pitch shift in semitones (-12..12, fractional ok)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("cents", "fine pitch shift in cents (-100..100), added to --pitch", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stretch-config", "stretcher options (A/B tests): engine=rb3|passthrough,channels=together|apart,formant=on|off,window=standard|short,limiter=on|clip|off,release=<ms>,ceiling=<dBFS>,transients=restore|legacy|off,tdom=<dB>,bypass=on|off,pitchmode=consistency|quality|speed", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("speed-schedule", "speed automation for renders: \"t=speed,...\" (output seconds)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stretch-bench", "log per-callback CPU time of the stretcher (real-time safety check)");
}

void Apply(CliContext& c)
{
    auto& engine = c.app.engine();
    auto* ui = c.frame.practice()->speedControl();

    if (auto cfgStr = c.str("stretch-config")) {
        StretchConfig cfg;
        std::string err;
        if (!cfg.parse(*cfgStr, &err)) { c.fail("--stretch-config: " + err); return; }
        engine.setTimeStretch(CreateTimeStretch(cfg));
        Log("stretch-config: %s", cfg.describe().c_str());
    }
    auto speed = c.number("speed");
    if (c.exitCode) return;
    if (auto s = speed) {
        if (*s < kMinSpeed || *s > kMaxSpeed) { c.fail("--speed must be within 0.25..2.0"); return; }
        ui->setSpeed(*s);
    }
    if (c.has("pitch") || c.has("cents")) {
        double semis = 0.0;
        if (auto p = c.number("pitch")) {
            if (*p < -kMaxPitchSemitones || *p > kMaxPitchSemitones) { c.fail("--pitch must be within -12..12"); return; }
            semis = *p;
        }
        if (auto ct = c.number("cents")) {
            if (*ct < -100 || *ct > 100) { c.fail("--cents must be within -100..100"); return; }
            semis += *ct / 100.0;
        }
        if (c.exitCode) return;
        if (!AsRubberBand(engine.timeStretch())) { c.fail("--pitch needs the rb3 stretcher"); return; }
        ui->setPitch(semis);
    }
    if (auto sched = c.str("speed-schedule")) {
        auto* rb = AsRubberBand(engine.timeStretch());
        if (!rb) { c.fail("--speed-schedule needs the rb3 stretcher"); return; }
        std::vector<std::pair<double, double>> pts;
        std::stringstream ss(*sched);
        std::string item;
        while (std::getline(ss, item, ',')) {
            double t = 0, s = 0;
            char eq = 0;
            std::stringstream is(item);
            if (!(is >> t >> eq >> s) || eq != '=' || t < 0 || s < kMinSpeed || s > kMaxSpeed) {
                c.fail("--speed-schedule: bad entry '" + item + "' (want t=speed, speed 0.25..2.0)");
                return;
            }
            pts.emplace_back(t, s);
        }
        rb->setSpeedSchedule(pts);
        Log("speed-schedule: %zu points", pts.size());
    }

    if (c.has("stretch-bench")) RunBench(c);

    auto& ts = engine.timeStretch();
    if (auto* rb = AsRubberBand(ts))
        Log("stretch: %s speed %.3f pitch %+.2f st (%s), latency %.1f ms",
            ts.name(), ts.speed(), rb->pitchSemitones(), rb->config().describe().c_str(), rb->latencyMs());
    else
        Log("stretch: %s speed %.3f", ts.name(), ts.speed());
}

} // namespace

const CliModule kStretchCli{"stretch", Register, Apply};

} // namespace rm
