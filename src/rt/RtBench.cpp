#include "rt/RtBench.h"
#include "rt/RtThread.h"

#include "app/Log.h"
#include "audio/AudioDecoder.h"
#include "audio/PlaybackEngine.h"
#include "loop/LoopController.h"
#include "stretch/TimeStretch.h"

#include <algorithm>
#include <climits>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#    define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#  endif
#endif

namespace rm {
namespace {

using Clock = std::chrono::steady_clock;

// Sleeps until an absolute steady_clock time point with sub-millisecond
// precision (high-resolution waitable timer on Windows, then a short spin).
class Pacer {
public:
    Pacer()
    {
#ifdef _WIN32
        m_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
    }
    ~Pacer()
    {
#ifdef _WIN32
        if (m_timer) CloseHandle(m_timer);
#endif
    }
    void until(Clock::time_point t)
    {
        const auto spin = std::chrono::microseconds(300);
        const auto now = Clock::now();
        if (t - now > spin) {
#ifdef _WIN32
            if (m_timer) {
                LARGE_INTEGER due;
                due.QuadPart = -std::chrono::duration_cast<std::chrono::nanoseconds>(t - now - spin).count() / 100;
                if (SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(m_timer, INFINITE);
            } else
#endif
                std::this_thread::sleep_until(t - spin);
        }
        while (Clock::now() < t) std::this_thread::yield();
    }
private:
#ifdef _WIN32
    HANDLE m_timer = nullptr;
#endif
};


double Percentile(const std::vector<double>& sorted, double q)
{
    if (sorted.empty()) return 0;
    const size_t i = std::min(sorted.size() - 1, size_t(q * double(sorted.size())));
    return sorted[i];
}

// What a user does while the song plays, from a second ("UI") thread.
void LiveDriver(PlaybackEngine& engine, std::atomic<bool>& stop, int64_t start, uint64_t seed)
{
    static const double kSpeeds[] = {0.5, 0.75, 1.0, 1.25, 0.33, 0.6, 1.5, 0.9, 0.25, 2.0, 0.8, 1.0};
    static const double kPitches[] = {0.0, -2.0, 0.0, 1.0, -0.5, 0.0};
    auto* rb = AsRubberBand(engine.timeStretch());
    auto loop = std::dynamic_pointer_cast<ABLoopController>(engine.loopController());
    const auto t0 = Clock::now();
    int step = 0;
    uint64_t rng = seed * 6364136223846793005ull + 1442695040888963407ull;
    auto rnd = [&rng] {
        rng = rng * 6364136223846793005ull + 1442695040888963407ull;
        return double(rng >> 11) / 9007199254740992.0;
    };
    while (!stop.load()) {
        const auto due = t0 + std::chrono::milliseconds(1700) * (step + 1);
        while (!stop.load() && Clock::now() < due) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        if (stop.load()) break;
        const int what = step % 6;
        if (what == 2) {
            // Slider drag: 25 speed updates 16 ms apart (one per mouse move).
            const double from = engine.speed(), to = kSpeeds[size_t(step) % std::size(kSpeeds)];
            for (int k = 1; k <= 25 && !stop.load(); ++k) {
                engine.setSpeed(from + (to - from) * k / 25.0);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        } else if (what == 3 && rb) {
            rb->setPitchSemitones(kPitches[size_t(step / 6) % std::size(kPitches)]);
        } else if (what == 4) {
            // Seek while playing (waveform click, -5 s / +5 s).
            const int64_t len = engine.length();
            const int64_t to = start + int64_t(rnd() * double(std::max<int64_t>(1, len / 3)));
            engine.seek(std::clamp<int64_t>(to, 0, std::max<int64_t>(0, len - 60 * int64_t(engine.sampleRate()))));
        } else if (what == 5 && loop && loop->end() > loop->start()) {
            loop->setEnabled(!loop->enabled());
        } else {
            engine.setSpeed(kSpeeds[size_t(step) % std::size(kSpeeds)]);
        }
        ++step;
    }
}

} // namespace

namespace {

struct Dist {
    double mean = 0, p50 = 0, p99 = 0, p999 = 0, max = 0;
    size_t n = 0;
};

Dist Distribution(std::vector<double> v)
{
    Dist d;
    d.n = v.size();
    if (v.empty()) return d;
    double sum = 0;
    for (double x : v) sum += x;
    std::sort(v.begin(), v.end());
    d.mean = sum / double(v.size());
    d.p50 = Percentile(v, 0.5);
    d.p99 = Percentile(v, 0.99);
    d.p999 = Percentile(v, 0.999);
    d.max = v.back();
    return d;
}

} // namespace

RtBenchResult RunRtBench(PlaybackEngine& engine, const RtBenchOptions& opt)
{
    RtBenchResult total;
    if (engine.length() <= 0) { Log("rt-bench: no source loaded"); total.overBudget = -1; return total; }

    const bool hadDevice = engine.hasDevice();
    if (hadDevice) engine.closeDevice();
    const bool hadAhead = engine.renderAheadRunning();
    const double origAhead = engine.renderAheadMs();
    if (opt.aheadMs > 0) engine.setRenderAheadMs(opt.aheadMs);
    if (opt.direct) engine.stopRenderAhead();
    else engine.startRenderAhead();
    const int64_t origPos = engine.position();
    const double origSpeed = engine.speed();
    auto* rb = AsRubberBand(engine.timeStretch());
    const double origPitch = rb ? rb->pitchSemitones() : 0.0;
    auto loop = std::dynamic_pointer_cast<ABLoopController>(engine.loopController());
    const bool origLoopOn = loop && loop->enabled();
    engine.pause();

    const int sr = engine.sampleRate();
    const uint32_t block = std::max<uint32_t>(16, std::min<uint32_t>(opt.block, uint32_t(PlaybackEngine::kMaxBlock)));
    const double budgetUs = 1e6 * double(block) / double(sr);
    const double periodUs = 1e6 * double(std::clamp(sr / 100, 64, 1024)) / double(sr);   // render-thread block
    const int calls = std::max(1, int(opt.seconds * sr / block));
    const int runs = std::max(1, opt.runs);
    const int64_t start = opt.startFrame >= 0 ? opt.startFrame : origPos;
    total.budgetUs = budgetUs;

    FILE* csv = nullptr;
    if (!opt.csv.empty()) {
        csv = std::fopen(opt.csv.c_str(), "w");
        if (csv) std::fprintf(csv, "run,kind,index,wall_us,cpu_us,rb_calls,ahead_frames\n");
    }
    Log("rt-bench: %d run(s) x %d device callbacks of %u frames (%.1f s each, budget %.0f us), paced like a device, %s, "
        "%s; speed %.3f, pitch %+.2f st, loop %s, start %.2f s, stretcher %s",
        runs, calls, block, double(calls) * block / sr, budgetUs,
        (opt.direct ? std::string("DIRECT path (graph inside the callback, as before render-ahead)")
                    : "render-ahead path (what a device gets), FIFO target " +
                          std::to_string(int(engine.renderAheadMs())) + " ms").c_str(),
        opt.live ? "live UI changes (speed, slider drag, pitch, seek, loop on/off)" : "no UI changes", origSpeed,
        origPitch, origLoopOn ? "on" : "off", double(start) / sr, engine.timeStretch().name());

    std::vector<double> allCb, allWorker;
    for (int run = 0; run < runs; ++run) {
        engine.setSpeed(origSpeed);
        if (rb) rb->setPitchSemitones(origPitch);
        if (loop) loop->setEnabled(origLoopOn);
        engine.seek(start);
        const uint64_t missesBefore = engine.lockMisses(), underrunsBefore = engine.underruns();
        engine.takeMinAhead();

        struct Sample { float wall, cpu; int rbCalls; int ahead; };
        std::vector<Sample> samples(static_cast<size_t>(calls));
        std::vector<float> workerUs(static_cast<size_t>(calls) * 8 + 64);
        std::atomic<size_t> workerN{0};
        if (!opt.direct) engine.setRenderTimingSink(workerUs.data(), workerUs.size(), &workerN);
        std::vector<float> out(size_t(block) * kChannels);
        // --rt-bench-wav: what the callbacks of run 1 output (preallocated, copied after each callback).
        std::vector<float> cap(run == 0 && !opt.wav.empty() ? size_t(calls) * block * kChannels : 0);
        std::atomic<bool> stop{false};
        bool mmcss = false;
        std::thread audio([&] {
            rt::AudioThreadScope prio;
            rt::ThreadCpuMicros();                  // calibrates the cycle counter outside the timed loop
            mmcss = prio.mmcss();
            Pacer pacer;
            engine.play();
            const auto t0 = Clock::now();
            const auto period = std::chrono::duration<double>(double(block) / sr);
            for (int i = 0; i < calls; ++i) {
                pacer.until(t0 + std::chrono::duration_cast<Clock::duration>(period * i));
                if (!engine.isPlaying()) { engine.seek(start); engine.play(); }   // song ended: start over
                const int ahead = int(engine.aheadFrames());
                const double c0 = rt::ThreadCpuMicros();
                const auto w0 = Clock::now();
                engine.renderBlock(out.data(), block);
                const auto w1 = Clock::now();
                const double c1 = rt::ThreadCpuMicros();
                if (!cap.empty()) std::copy(out.begin(), out.end(), cap.begin() + std::ptrdiff_t(size_t(i) * block * kChannels));
                auto* ts = opt.direct ? AsRubberBand(engine.timeStretch()) : nullptr;
                samples[size_t(i)] = {float(std::chrono::duration<double, std::micro>(w1 - w0).count()), float(c1 - c0),
                                      ts ? ts->lastProcessCalls() : -1, ahead};
            }
            engine.pause();
        });
        std::thread ui;
        if (opt.live) ui = std::thread([&] { LiveDriver(engine, stop, start, uint64_t(run + 1)); });
        audio.join();
        stop = true;
        if (ui.joinable()) ui.join();
        engine.setRenderTimingSink(nullptr, 0, nullptr);
        if (!cap.empty()) {
            const bool ok = WriteWavFile(opt.wav, cap.data(), int64_t(cap.size() / kChannels), sr, kChannels, true);
            Log("rt-bench: run 1 output (what the device callbacks played) %s %s", ok ? "written to" : "NOT written to", opt.wav.c_str());
        }

        const uint64_t misses = engine.lockMisses() - missesBefore;
        const uint64_t underruns = engine.underruns() - underrunsBefore;
        std::vector<double> w(static_cast<size_t>(calls));
        int over = 0, overHalf = 0;
        const int64_t minAheadFrames = engine.takeMinAhead();
        const int minAhead = minAheadFrames == INT64_MAX ? INT32_MAX : int(minAheadFrames);
        for (int i = 0; i < calls; ++i) {
            const Sample& s = samples[size_t(i)];
            w[size_t(i)] = s.wall;
            over += s.wall > budgetUs;
            overHalf += s.wall > budgetUs * 0.5;
            if (csv) std::fprintf(csv, "%d,cb,%d,%.1f,%.1f,%d,%d\n", run, i, s.wall, s.cpu, s.rbCalls, s.ahead);
        }
        const size_t nw = std::min(workerN.load(), workerUs.size() / 2);
        std::vector<double> wk(nw);
        int workerOverPeriod = 0;
        size_t worstBlock = 0;
        for (size_t i = 0; i < nw; ++i) {
            wk[i] = workerUs[2 * i];
            workerOverPeriod += wk[i] > periodUs;
            if (wk[i] > wk[worstBlock]) worstBlock = i;
            if (csv) std::fprintf(csv, "%d,worker,%zu,%.1f,%.1f,,\n", run, i, workerUs[2 * i], workerUs[2 * i + 1]);
        }
        allCb.insert(allCb.end(), w.begin(), w.end());
        allWorker.insert(allWorker.end(), wk.begin(), wk.end());
        const Dist d = Distribution(w), dw = Distribution(wk);

        // The slowest callbacks, with their own CPU time (and Rubber Band calls on the direct path).
        std::vector<int> idx(static_cast<size_t>(calls));
        for (int i = 0; i < calls; ++i) idx[size_t(i)] = i;
        const size_t k = std::min<size_t>(3, idx.size());
        std::partial_sort(idx.begin(), idx.begin() + ptrdiff_t(k), idx.end(),
                          [&](int a, int b) { return samples[size_t(a)].wall > samples[size_t(b)].wall; });
        std::string worst;
        for (size_t j = 0; j < k; ++j) {
            const Sample& s = samples[size_t(idx[j])];
            char buf[96];
            if (opt.direct) std::snprintf(buf, sizeof buf, "%s#%d %.0f/%.0f us rb%d", j ? ", " : "", idx[j], s.wall, s.cpu, s.rbCalls);
            else std::snprintf(buf, sizeof buf, "%s#%d %.0f/%.0f us", j ? ", " : "", idx[j], s.wall, s.cpu);
            worst += buf;
        }
        std::string workerText = "-";
        if (!opt.direct) {
            char buf[320];
            std::snprintf(buf, sizeof buf,
                          "%zu blocks: mean %.0f, p99 %.0f, p99.9 %.0f, max %.0f us (cpu %.0f), %d over one period; "
                          "min FIFO ahead %.1f ms",
                          dw.n, dw.mean, dw.p99, dw.p999, dw.max, nw ? double(workerUs[2 * worstBlock + 1]) : 0.0,
                          workerOverPeriod, minAhead == INT32_MAX ? 0.0 : 1000.0 * minAhead / sr);
            workerText = buf;
        }
        Log("rt-bench: run %d/%d: callbacks mean %.1f us (%.2f%% of budget), p50 %.1f, p99 %.1f, p99.9 %.1f, max %.1f us; "
            "over budget %d, over half budget %d, underruns %llu, graph-lock misses %llu; MMCSS %s; slowest (wall/cpu): %s; "
            "render thread: %s",
            run + 1, runs, d.mean, 100.0 * d.mean / budgetUs, d.p50, d.p99, d.p999, d.max, over, overHalf,
            static_cast<unsigned long long>(underruns), static_cast<unsigned long long>(misses), mmcss ? "yes" : "no",
            worst.c_str(), workerText.c_str());

        total.callbacks += calls;
        total.overBudget += over;
        total.overHalf += overHalf;
        total.lockMisses += misses;
        total.underruns += underruns;
        total.workerOverPeriod += workerOverPeriod;
        if (minAhead != INT32_MAX) total.minAheadMs = std::min(total.minAheadMs, 1000.0 * minAhead / sr);
    }
    if (csv) std::fclose(csv);

    const Dist d = Distribution(allCb), dw = Distribution(allWorker);
    total.meanUs = d.mean;
    total.p50Us = d.p50;
    total.p99Us = d.p99;
    total.p999Us = d.p999;
    total.maxUs = d.max;
    total.workerP99Us = dw.p99;
    total.workerP999Us = dw.p999;
    total.workerMaxUs = dw.max;
    Log("rt-bench: RESULT %s: %d device callbacks (%s), budget %.0f us: mean %.1f us, p50 %.1f, p99 %.1f, p99.9 %.1f "
        "(%.1f%% of budget), max %.1f us (%.1f%% of budget); over budget %d, over half budget %d, underruns %llu, "
        "graph-lock misses %llu%s",
        total.pass() ? "PASS" : "FAIL", total.callbacks, opt.direct ? "direct" : "render-ahead", budgetUs, d.mean, d.p50,
        d.p99, d.p999, 100.0 * d.p999 / budgetUs, d.max, 100.0 * d.max / budgetUs, total.overBudget, total.overHalf,
        static_cast<unsigned long long>(total.underruns), static_cast<unsigned long long>(total.lockMisses),
        opt.direct ? "" : "");
    if (!opt.direct)
        Log("rt-bench: render thread: %zu blocks of %.0f us audio: mean %.0f us, p99 %.0f, p99.9 %.0f, max %.0f us, %d over "
            "one period (absorbed by the FIFO); min FIFO ahead while playing %.1f ms",
            dw.n, periodUs, dw.mean, dw.p99, dw.p999, dw.max, total.workerOverPeriod,
            total.minAheadMs > 1e8 ? 0.0 : total.minAheadMs);

    engine.setSpeed(origSpeed);
    if (rb) rb->setPitchSemitones(origPitch);
    if (loop) loop->setEnabled(origLoopOn);
    engine.seek(origPos);
    engine.setRenderAheadMs(origAhead);
    if (hadAhead) engine.startRenderAhead();
    else engine.stopRenderAhead();
    if (hadDevice) engine.openDevice();
    return total;
}

} // namespace rm
