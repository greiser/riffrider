// CLI flags owned by the count-in piece (see ARCHITECTURE.md, "CLI").
//   --count-in <len>            count-in before playback: off | 1bar | 2bars | N (beats, 1..16) | beats:N | bars:N
//   --count-in-every-pass       also count in before every loop pass (trainer)
//   --count-in-volume <0..100>  click volume in percent (default 80)
//   --count-in-align on|off     starting mid-bar: start on the nearest bar line instead
//   --count-in-preview <beat>   show the visual countdown at count-in beat N (1-based) for screenshots
//   --count-in-settings <png>   open the count-in settings popover and save it to <png> (screenshots)
//   --render-seek <out>=<src>[,...]  during --render-wav, seek (as a click while playing) to <src> seconds
//                               when the output reaches <out> seconds (a count-in plays when it is on)
//   --count-in-report <json>    after --render-wav: every count-in of the render with each click's output frame,
//                               grid position, beat of the bar and accent, the entry, and the song's beat / bar grid
//   --count-in-check <dir>      render count-ins at 100 %, 70 %, from a loop start, before every loop pass and
//                               aligned to a bar line; verify click count / spacing / accents and that the music
//                               starts exactly one beat after the last click, bit-identical to a plain render
//                               from that source frame. WAVs + countin-check.json in <dir>; exit 3 on failure.
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/Screenshot.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "countin/CountIn.h"
#include "countin/CountInControls.h"
#include "loop/LoopControls.h"
#include "stretch/SpeedControl.h"
#include "ui/Widgets.h"

#include <wx/cmdline.h>
#include <wx/filename.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace rm {
namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("count-in", "count-in before playback: off | 1bar | 2bars | N beats | beats:N | bars:N", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("count-in-every-pass", "also count in before every loop pass");
    p.AddLongOption("count-in-volume", "count-in click volume 0..100 (default 80)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("count-in-align", "start on the nearest bar line when starting mid-bar: on|off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("count-in-preview", "show the visual countdown at count-in beat N (1-based), for screenshots", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("time-sig", "time signature for this run (bar grid, count-in): auto | 3/4 | 4/4 | N (beats per bar 2..7); not saved", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("count-in-settings", "open the count-in settings popover and save a screenshot of it to <png>", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("render-seek", "during --render-wav: seek to <src> s when the output reaches <out> s: <out>=<src>[,...]", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("count-in-check", "verify count-in timing through the render path, outputs into <dir>", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("count-in-report", "after --render-wav: write every count-in of the render (clicks, grid positions, accents, entry) and the song's grid to <json>", wxCMD_LINE_VAL_STRING);
}

struct CaseResult {
    std::string name;
    bool pass = true;
    std::vector<std::string> fails;
    std::ostringstream json;
};

class Checker {
public:
    Checker(CliContext& c, LoopControls* L, SpeedControl* sc, const std::string& dir) : m_c(c), m_L(L), m_sc(sc), m_dir(dir) {}

    int failures = 0;
    std::vector<std::string> caseJson;

    void setSpeed(double s)
    {
        if (m_sc) m_sc->setSpeed(s);
        else AppContext::Get().engine().setSpeed(s);
    }

    std::vector<float> render(int64_t pos, int64_t frames)
    {
        auto& e = AppContext::Get().engine();
        // A pristine stretcher and a cold start, exactly like a fresh --render-wav run (Rubber Band's
        // reset() does not forget everything, so renders in one process depend on what played before):
        // built at 100 % as on loading a song, then the practice speed.
        auto& ts = e.timeStretch();
        const double sp = ts.speed();
        ts.setSpeed(1.0);
        ts.prepare(e.sampleRate(), kChannels, PlaybackEngine::kMaxBlock);
        ts.setSpeed(sp);
        wxMilliSleep(80);
        e.seek(pos);
        std::vector<float> v = e.renderOffline(frames);
        v.resize(size_t(frames) * kChannels, 0.0f);
        e.seek(pos);
        return v;
    }

    // The clicks found from output frame `base` on are the layout's: where the song's grid puts them
    // (within half a sample), one local beat apart, each the song's beat of its index (the nearest beat the app
    // shows), accented exactly on the beats that are bar lines of the song's bar list.
    template <class Expect>
    void checkClicks(Expect& expect, const std::vector<FoundClick>& clicks, size_t first, const CountInLayout& lay, int64_t base)
    {
        bool at = first + size_t(lay.n) <= clicks.size(), acc = at, grid = true, spacing = true, bars = true, onBeats = true;
        double worst = 0, worstGap = 0, worstBeat = 0;
        std::string which, beatsOf;
        const auto& gb = m_L->beats();
        const auto& bl = m_L->bars();
        for (int k = 0; k < lay.n; ++k) {
            const double implied = double(lay.frames) - (double(lay.entry) - lay.src[k]) / lay.speed;
            worst = std::max(worst, std::abs(double(lay.at[k]) - implied));
            grid = grid && std::abs(double(lay.at[k]) - implied) <= 0.5 + 1e-9;
            if (k > 0) {
                const double d = double(lay.at[k] - lay.at[k - 1]);
                spacing = spacing && std::abs(d - lay.period / lay.speed) <= 1.0;
                worstGap = std::max(worstGap, std::abs(d - lay.period / lay.speed));
            }
            if (lay.index[k] >= 0 && lay.index[k] < int64_t(gb.size())) {
                // The click is beat `index` of the song: of all the beats the app shows, that one is the nearest.
                const int64_t beat = gb[size_t(lay.index[k])];
                auto it = std::lower_bound(gb.begin(), gb.end(), std::llround(lay.src[k]));
                int64_t nearest = it == gb.end() ? gb.back() : *it;
                if (it != gb.begin() && std::llabs(*(it - 1) - std::llround(lay.src[k])) < std::llabs(nearest - std::llround(lay.src[k]))) nearest = *(it - 1);
                onBeats = onBeats && nearest == beat;
                worstBeat = std::max(worstBeat, std::abs(double(beat) - lay.src[k]));
                bars = bars && std::binary_search(bl.begin(), bl.end(), beat) == lay.accent[k];
            }
            if (lay.accent[k]) which += (which.empty() ? "" : ",") + std::to_string(k + 1);
            beatsOf += (k ? "," : "") + std::to_string(lay.beatOfBar[k]);
            if (first + size_t(k) < clicks.size()) {
                at = at && clicks[first + size_t(k)].frame == base + lay.at[k];
                acc = acc && clicks[first + size_t(k)].accent == lay.accent[k];
            }
        }
        char buf[400];
        std::snprintf(buf, sizeof(buf), "%d clicks at the layout's output frames (from %lld) with its accents: click(s) %s (beats of the bar %s)",
                      lay.n, static_cast<long long>(base), which.empty() ? "none" : which.c_str(), beatsOf.c_str());
        expect(at && acc, buf);
        std::snprintf(buf, sizeof(buf), "every click on the song's local beat grid continued back from the entry (worst %.3f samples, <= 0.5)", worst);
        expect(grid, buf);
        std::snprintf(buf, sizeof(buf), "clicks one local beat apart at this speed (%.1f frames, worst %.2f samples, <= 1)", lay.period / lay.speed, worstGap);
        expect(spacing, buf);
        std::snprintf(buf, sizeof(buf), "each click is the song's own beat of its index, the nearest beat shown (the detected beats are up to %.2f ms away)",
                      worstBeat * 1000.0 / kEngineSampleRate);
        expect(onBeats, buf);
        expect(bars, "accented clicks are exactly the song's bar lines (beats in the bar list)");
        expect(bars, "accented clicks are exactly the clicks on the song's bar lines (bar list, 2 ms)");
        float accPeak = 1e9f, otherPeak = 0;
        for (size_t k = first; k < std::min(clicks.size(), first + size_t(lay.n)); ++k) {
            if (clicks[k].accent) accPeak = std::min(accPeak, clicks[k].peak);
            else otherPeak = std::max(otherPeak, clicks[k].peak);
        }
        if (otherPeak > 0 && accPeak < 1e8f) {
            std::snprintf(buf, sizeof(buf), "accent louder: %.3f vs %.3f peak", accPeak, otherPeak);
            expect(accPeak > 1.3f * otherPeak, buf);
        }
    }

    // Nothing but the clicks in the count-in [base, base + frames): no music before the entry.
    static bool silentOutsideClicks(const std::vector<float>& v, int64_t base, const CountInLayout& lay)
    {
        int k = 0;
        for (int64_t i = 0; i < lay.frames; ++i) {
            while (k + 1 < lay.n && lay.at[k + 1] <= i) ++k;
            if (lay.n > 0 && i >= lay.at[k] && i < lay.at[k] + lay.clickLen) continue;
            const size_t f = size_t(base + i);
            if (f * kChannels + 1 >= v.size()) break;
            if (v[f * kChannels] != 0.0f || v[f * kChannels + 1] != 0.0f) return false;
        }
        return true;
    }

    // One count-in case: render with the count-in, then a plain render from where the music starts.
    void runCase(const std::string& name, const CountInSettings& s, double speed, int64_t pos, double musicSeconds,
                 int64_t expectStart = -1)
    {
        auto& ci = CountIn::Get();
        auto& e = AppContext::Get().engine();
        const int sr = e.sampleRate();
        ci.setSettings(s);
        setSpeed(speed);
        const int bpb = m_L->analysisReady() ? m_L->analysis().beatsPerBar : 4;
        const double bpm = ci.generator()->bpm();
        e.seek(pos);
        const int64_t ciFrames = e.countInFramesForStart();
        // Compare within the first pass when a loop starts here (a short 3/4 loop wraps before 3 s).
        int64_t music = SecondsToFrames(musicSeconds, sr);
        if (m_L->enabled() && m_L->hasRegion() && pos >= m_L->loopA() && pos < m_L->loopB())
            music = std::min<int64_t>(music, std::llround(double(m_L->loopB() - pos) / speed) - sr / 4);   // the stretcher sees the seam ~0.1 s early
        std::vector<float> withCi = render(pos, ciFrames + music);
        const CountInPlanInfo plan = ci.generator()->startPlan();
        LogCountInPlan(name.c_str(), true);
        WriteWavFile(m_dir + "/" + name + ".wav", withCi.data(), int64_t(withCi.size() / kChannels), sr, kChannels, true);

        CountInSettings off = s;
        off.enabled = false;
        ci.setSettings(off);
        // Reference: playback started at startPos without a count-in (loop off so its seek fade-in is not in it).
        const bool loopOn = m_L->enabled();
        if (loopOn) m_L->setEnabled(false);
        std::vector<float> plain = render(plan.startPos, music);
        if (loopOn) m_L->setEnabled(true);
        WriteWavFile(m_dir + "/" + name + "-plain.wav", plain.data(), music, sr, kChannels, true);
        ci.setSettings(s);

        std::vector<std::string> fails;
        auto expect = [&](bool ok, const std::string& what) {
            Log("count-in-check %s: %s: %s", ok ? "PASS" : "FAIL", name.c_str(), what.c_str());
            if (!ok) fails.push_back(what);
        };
        const int beats = s.totalBeats(bpb);
        const int64_t bf = plan.beatFrames;
        const CountInLayout lay = ci.generator()->layoutFor(plan.startPos, speed);
        const double localBpm = 60.0 * sr / lay.period;
        const double wantBeatSec = 60.0 / (localBpm * speed);
        const double gotBeatSec = double(bf) / sr;
        char buf[512];

        std::snprintf(buf, sizeof(buf), "beat %lld frames = %.6f s, 60/(local %.3f BPM x %.2f) = %.6f s, error %.4f ms (< 1 ms); "
                      "local tempo at the entry %.3f BPM vs the song's %.3f BPM (< 10 %%)",
                      static_cast<long long>(bf), gotBeatSec, localBpm, speed, wantBeatSec, (gotBeatSec - wantBeatSec) * 1000, localBpm, bpm);
        expect(std::abs(gotBeatSec - wantBeatSec) < 0.001 && std::abs(localBpm - bpm) < 0.1 * bpm, buf);
        std::snprintf(buf, sizeof(buf), "count-in length %lld frames = %d clicks on the song's grid before the entry (layout %lld frames)",
                      static_cast<long long>(ciFrames), beats, static_cast<long long>(lay.frames));
        expect(ciFrames == lay.frames && plan.frames == ciFrames && lay.n == beats, buf);

        // Clicks: exact template matches in the count-in region, where the grid puts them, accents on bar lines.
        std::vector<float> head(withCi.begin(), withCi.begin() + ptrdiff_t(ciFrames * kChannels));
        const auto clicks = FindCountInClicks(head, bf, float(s.volume) / 100.0f);
        std::snprintf(buf, sizeof(buf), "%zu clicks found, want %d", clicks.size(), beats);
        expect(int(clicks.size()) == beats, buf);
        checkClicks(expect, clicks, 0, lay, 0);
        // Between the clicks: nothing but the clicks (no music leaking in before the entry).
        expect(silentOutsideClicks(withCi, 0, lay), "silence between the clicks until the music comes in");
        // (The plain start fades in over its first 64 frames, the stretcher's de-click after a seek; the
        // count-in start does not: the music enters on its own first sample. Compared from frame 64 on.)
        constexpr int64_t kSeekFade = 64;
        double maxDiff = 0;
        int64_t firstNonZero = -1;
        for (int64_t k = 0; k < music; ++k) {
            for (int c = 0; c < kChannels; ++c) {
                const float a = withCi[size_t(ciFrames + k) * kChannels + c], b = plain[size_t(k) * kChannels + c];
                if (k >= kSeekFade) maxDiff = std::max(maxDiff, double(std::abs(a - b)));
                if (firstNonZero < 0 && a != 0.0f) firstNonZero = k;
            }
        }
        std::snprintf(buf, sizeof(buf), "music after the count-in is bit-identical to playback started at source frame %lld without one (max diff %.3g)",
                      static_cast<long long>(plan.startPos), maxDiff);
        expect(maxDiff == 0.0, buf);
        std::snprintf(buf, sizeof(buf), "first music sample is output frame %lld (first non-zero: +%lld)",
                      static_cast<long long>(ciFrames), static_cast<long long>(firstNonZero));
        expect(firstNonZero >= 0 && firstNonZero < 4, buf);
        if (expectStart >= 0) {
            std::snprintf(buf, sizeof(buf), "music starts at source frame %lld, want %lld (asked %lld)", static_cast<long long>(plan.startPos),
                          static_cast<long long>(expectStart), static_cast<long long>(pos));
            expect(plan.startPos == expectStart, buf);
        }
        if (!s.alignToBar) {
            // Round 9: the music starts exactly where it was asked to (on a beat or between beats), and the
            // clicks are the song's beats before it, so it is in time with them either way.
            std::snprintf(buf, sizeof(buf), "music starts exactly at the request (source frame %lld, asked %lld, %s)",
                          static_cast<long long>(plan.startPos), static_cast<long long>(pos), lay.entryOnBeat ? "on a beat" : "between beats");
            expect(plan.startPos == pos, buf);
        }
        // At 100 % the stretcher bypasses (bit-exact unity path): the music IS the song from startPos.
        double srcDiff = -1;
        if (std::abs(speed - 1.0) < 1e-9 && AppContext::Get().track()) {
            const auto& tr = AppContext::Get().track()->samples;
            srcDiff = 0;
            for (int64_t k = 0; k < music; ++k)
                for (int c = 0; c < kChannels; ++c)
                    srcDiff = std::max(srcDiff, double(std::abs(withCi[size_t(ciFrames + k) * kChannels + c] -
                                                                tr[size_t(plan.startPos + k) * kChannels + c])));
            Log("count-in-check info: %s: music vs decoded song from source frame %lld: max diff %.3g "
                "(first output sample %.6f, song sample %.6f)",
                name.c_str(), static_cast<long long>(plan.startPos), srcDiff, withCi[size_t(ciFrames) * kChannels],
                tr[size_t(plan.startPos) * kChannels]);
            std::snprintf(buf, sizeof(buf), "at 100%% the music is the song itself from source frame %lld, first sample on (max diff %.3g < 1e-6)",
                          static_cast<long long>(plan.startPos), srcDiff);
            expect(srcDiff < 1e-6, buf);   // the unity path is exact to float rounding (< -120 dB)
        }

        std::ostringstream j;
        j << "    {\"name\": \"" << name << "\", \"pass\": " << (fails.empty() ? "true" : "false") << ", \"speed\": " << speed
          << ", \"songBpm\": " << bpm << ", \"countBpm\": " << 60.0 * sr / double(bf) << ", \"beats\": " << beats
          << ", \"beatsPerBar\": " << bpb << ", \"beatFrames\": " << bf << ", \"beatSeconds\": " << gotBeatSec
          << ", \"expectedBeatSeconds\": " << wantBeatSec << ", \"countInFrames\": " << ciFrames
          << ", \"requestedSourceFrame\": " << pos << ", \"musicStartSourceFrame\": " << plan.startPos
          << ", \"musicStartOutputFrame\": " << ciFrames << ", \"clicks\": [";
        for (size_t k = 0; k < clicks.size(); ++k)
            j << (k ? ", " : "") << "{\"frame\": " << clicks[k].frame << ", \"accent\": " << (clicks[k].accent ? "true" : "false")
              << ", \"peak\": " << clicks[k].peak << "}";
        j << "], \"musicMaxDiffVsPlain\": " << maxDiff << ", \"musicMaxDiffVsSong\": " << srcDiff
          << ", \"layout\": " << CountInLayoutJson(lay, 0)
          << ", \"wav\": \"" << name << ".wav\", \"plainWav\": \"" << name << "-plain.wav\", \"fails\": " << fails.size() << "}";
        caseJson.push_back(j.str());
        failures += int(fails.size());
    }

    // Before every loop pass: count-in, pass A..B, count-in, A again on the downbeat.
    void runEveryPass(const std::string& name, CountInSettings s, double speed, int64_t a, int64_t b)
    {
        auto& ci = CountIn::Get();
        auto& e = AppContext::Get().engine();
        const int sr = e.sampleRate();
        s.everyPass = true;
        ci.setSettings(s);
        setSpeed(speed);
        m_L->setRegion(a, b, true);
        m_L->controller()->resetPasses();
        const int bpb = m_L->analysisReady() ? m_L->analysis().beatsPerBar : 4;
        const int beats = s.totalBeats(bpb);
        e.seek(a);
        const int64_t ciFrames = e.countInFramesForStart();
        const int64_t bf = ci.generator()->beatFramesAt(speed);
        const int64_t passOut = std::llround(double(b - a) / speed);
        // Up to 1.5 s of pass 2, but end well before a short loop (one 3/4 bar) reaches B again
        // and starts a third count-in.
        const int64_t music = std::max<int64_t>(sr / 4, std::min<int64_t>(SecondsToFrames(1.5, sr), passOut - sr / 2 - sr / 8));
        const int64_t total = ciFrames + passOut + sr / 2 + ciFrames + music;
        std::vector<float> v = render(a, total);
        WriteWavFile(m_dir + "/" + name + ".wav", v.data(), total, sr, kChannels, true);
        const int passes = m_L->controller()->passes();

        std::vector<std::string> fails;
        auto expect = [&](bool ok, const std::string& what) {
            Log("count-in-check %s: %s: %s", ok ? "PASS" : "FAIL", name.c_str(), what.c_str());
            if (!ok) fails.push_back(what);
        };
        char buf[400];
        const auto clicks = FindCountInClicks(v, bf, float(s.volume) / 100.0f);
        std::snprintf(buf, sizeof(buf), "%zu clicks in two count-ins, want %d", clicks.size(), 2 * beats);
        expect(int(clicks.size()) == 2 * beats, buf);
        int64_t second = -1;
        if (int(clicks.size()) == 2 * beats) {
            second = clicks[size_t(beats)].frame;
            const CountInLayout lay = ci.generator()->layoutFor(a, speed);
            checkClicks(expect, clicks, 0, lay, 0);
            checkClicks(expect, clicks, size_t(beats), lay, second);
            expect(silentOutsideClicks(v, 0, lay) && silentOutsideClicks(v, second, lay), "both count-ins: silence between the clicks");
            const int64_t passLen = second - ciFrames;
            std::snprintf(buf, sizeof(buf), "pass plays exactly round((B - A) / speed) = %lld output frames (%.6f s) for %lld source frames at %.2fx, "
                          "then counts in on the loop's beat grid (got %lld, %+lld)", static_cast<long long>(passOut), double(passOut) / sr,
                          static_cast<long long>(b - a), speed, static_cast<long long>(passLen), static_cast<long long>(passLen - passOut));
            expect(passLen == passOut, buf);
            if (std::abs(speed - 1.0) < 1e-9) {
                std::snprintf(buf, sizeof(buf), "at 1.0x the count-in starts exactly at B (pass = %lld frames = B - A)", static_cast<long long>(passLen));
                expect(passLen == b - a, buf);
                // ... and the pass is the song A..B itself, to its last sample (no stale or extra audio
                // before the second count-in, whatever the loop length).
                if (passLen == b - a && AppContext::Get().track()) {
                    const auto& tr = AppContext::Get().track()->samples;
                    // The last X frames before B are the song faded out (the loop's de-click, an equal-power
                    // fade with nothing from A mixed in, since the count-in follows).
                    const int64_t X = std::min<int64_t>(m_L->controller()->crossfadeFrames(), (b - a) / 2);
                    double d = 0;
                    int64_t firstBad = -1, lastBad = -1;
                    for (int64_t k = 0; k < passLen; ++k) {
                        const int64_t kf = k - (passLen - X);
                        const double g = kf < 0 ? 1.0 : std::cos(0.5 * 3.14159265358979323846 * (double(kf) + 0.5) / double(X));
                        for (int c = 0; c < kChannels; ++c) {
                            const double e1 = std::abs(double(v[size_t(ciFrames + k) * kChannels + c]) - double(tr[size_t(a + k) * kChannels + c]) * g);
                            d = std::max(d, e1);
                            if (e1 >= 1e-6) { if (firstBad < 0) firstBad = k; lastBad = k; }
                        }
                    }
                    std::snprintf(buf, sizeof(buf), "at 1.0x the pass is the song from A to B, last sample included, its last %lld frames "
                                  "faded out (max diff %.3g < 1e-6; differing pass frames %lld..%lld of %lld)", static_cast<long long>(X), d,
                                  static_cast<long long>(firstBad), static_cast<long long>(lastBad), static_cast<long long>(passLen));
                    expect(d < 1e-6, buf);
                }
            }
            // The second pass starts on its downbeat: the same music as the first pass, time-aligned to the
            // sample (best cross-correlation lag 0). At 1.0x it is the same samples; at other speeds Rubber
            // Band's reset() keeps some state from the pass before, so it is near-identical, not bit-identical.
            const int64_t m2 = second + ciFrames;
            const int64_t n = std::min<int64_t>(music, total - m2);
            auto corr = [&](int lag) {
                double xy = 0, xx = 0, yy = 0;
                for (int64_t k = 512; k < n - 512; ++k) {
                    const double x = v[size_t(ciFrames + k) * kChannels], y = v[size_t(m2 + k + lag) * kChannels];
                    xy += x * y; xx += x * x; yy += y * y;
                }
                return xy / std::sqrt(std::max(1e-30, xx * yy));
            };
            int bestLag = 0;
            double best = -2;
            for (int lag = -256; lag <= 256; ++lag) { const double r = corr(lag); if (r > best) { best = r; bestLag = lag; } }
            std::snprintf(buf, sizeof(buf), "pass 2 starts one beat after its last click (output frame %lld), aligned with pass 1 "
                          "(best lag %d frames, correlation %.4f)", static_cast<long long>(m2), bestLag, best);
            expect(bestLag == 0 && best > 0.98, buf);
            {
                // Every pass is the same audio: the stretcher restarts cold (as new) after each count-in.
                double d = 0;
                for (int64_t k = 0; k < n; ++k)
                    for (int c = 0; c < kChannels; ++c)
                        d = std::max(d, double(std::abs(v[size_t(ciFrames + k) * kChannels + c] - v[size_t(m2 + k) * kChannels + c])));
                std::snprintf(buf, sizeof(buf), "pass 2 is bit-identical to pass 1 at %.2fx (max diff %.3g over %.2f s)", speed, d, double(n) / sr);
                expect(d == 0.0, buf);
            }
            {
                // ... and to playback started at A without a loop or count-in (after its 64-frame seek fade-in).
                CountInSettings off = s;
                off.enabled = false;
                ci.setSettings(off);
                m_L->setEnabled(false);
                std::vector<float> plain = render(a, n);
                m_L->setEnabled(true);
                ci.setSettings(s);
                double d = 0;
                for (int64_t k = 64; k < n; ++k)
                    for (int c = 0; c < kChannels; ++c)
                        d = std::max(d, double(std::abs(plain[size_t(k) * kChannels + c] - v[size_t(m2 + k) * kChannels + c])));
                std::snprintf(buf, sizeof(buf), "pass 2 is bit-identical to a plain start at A at %.2fx (max diff %.3g)", speed, d);
                expect(d == 0.0, buf);
            }
        }
        std::snprintf(buf, sizeof(buf), "loop passes counted: %d", passes);
        expect(passes == 1, buf);

        std::ostringstream j;
        j << "    {\"name\": \"" << name << "\", \"pass\": " << (fails.empty() ? "true" : "false") << ", \"speed\": " << speed
          << ", \"loopA\": " << a << ", \"loopB\": " << b << ", \"beats\": " << beats << ", \"beatFrames\": " << bf
          << ", \"countInFrames\": " << ciFrames << ", \"secondCountInOutputFrame\": " << second << ", \"clicks\": [";
        for (size_t k = 0; k < clicks.size(); ++k) j << (k ? ", " : "") << clicks[k].frame;
        j << "], \"wav\": \"" << name << ".wav\", \"fails\": " << fails.size() << "}";
        caseJson.push_back(j.str());
        failures += int(fails.size());
    }

    // Trainer speed-up on (start 70 %, +10 % every pass): the every-pass count-in follows the new speed.
    // Count-in at 70 %, pass 1, count-in at 80 %, pass 2 on its downbeat, the same music as a plain 80 % start at A.
    void runEveryPassSpeedUp(const std::string& name, CountInSettings s, int64_t a, int64_t b)
    {
        auto& ci = CountIn::Get();
        auto& e = AppContext::Get().engine();
        const int sr = e.sampleRate();
        s.everyPass = true;
        ci.setSettings(s);
        setSpeed(0.7);
        m_L->setRegion(a, b, true);
        m_L->controller()->setSpeedTrainer(true, 0.7, 0.1, 1, 1.0);
        m_L->controller()->resetPasses();
        const int bpb = m_L->analysisReady() ? m_L->analysis().beatsPerBar : 4;
        const int beats = s.totalBeats(bpb);
        e.seek(a);
        const int64_t ciFrames = e.countInFramesForStart();
        const int64_t bf1 = ci.generator()->beatFramesAt(0.7), bf2 = ci.generator()->beatFramesAt(0.8);
        const CountInLayout lay1 = ci.generator()->layoutFor(a, 0.7), lay2 = ci.generator()->layoutFor(a, 0.8);
        const int64_t pass1 = std::llround(double(b - a) / 0.7), pass2 = std::llround(double(b - a) / 0.8);
        const int64_t music = std::max<int64_t>(sr / 4, std::min<int64_t>(SecondsToFrames(1.5, sr), pass2 - sr / 2 - sr / 8));
        const int64_t total = ciFrames + pass1 + sr / 2 + lay2.frames + music;
        std::vector<float> v = render(a, total);
        WriteWavFile(m_dir + "/" + name + ".wav", v.data(), total, sr, kChannels, true);
        m_L->controller()->setSpeedTrainer(false, 1.0, 0.0, 1, 1.0);

        std::vector<std::string> fails;
        auto expect = [&](bool ok, const std::string& what) {
            Log("count-in-check %s: %s: %s", ok ? "PASS" : "FAIL", name.c_str(), what.c_str());
            if (!ok) fails.push_back(what);
        };
        char buf[400];
        const auto clicks = FindCountInClicks(v, bf1, float(s.volume) / 100.0f);
        std::snprintf(buf, sizeof(buf), "%zu clicks in two count-ins, want %d", clicks.size(), 2 * beats);
        expect(int(clicks.size()) == 2 * beats, buf);
        int64_t second = -1, m2 = -1;
        if (int(clicks.size()) == 2 * beats) {
            second = clicks[size_t(beats)].frame;
            std::snprintf(buf, sizeof(buf), "pass 1 at 70 %% ends exactly at B: count-in 2 at output frame %lld = %lld + round((B - A) / 0.7) %lld",
                          static_cast<long long>(second), static_cast<long long>(ciFrames), static_cast<long long>(pass1));
            expect(second == ciFrames + pass1, buf);
            std::snprintf(buf, sizeof(buf), "count-in 1 at 70 %% (beat %lld frames), count-in 2 at 80 %% (beat %lld frames = the same local beat / 0.8)",
                          static_cast<long long>(lay1.beatOut), static_cast<long long>(lay2.beatOut));
            expect(lay1.beatOut == std::llround(lay1.period / 0.7) && lay2.beatOut == std::llround(lay2.period / 0.8) && lay1.period == lay2.period, buf);
            checkClicks(expect, clicks, 0, lay1, 0);
            checkClicks(expect, clicks, size_t(beats), lay2, second);
            m2 = second + lay2.frames;
            int64_t firstNonZero = -1;
            for (int64_t k = 0; k < 16 && m2 + k < total && firstNonZero < 0; ++k)
                if (v[size_t(m2 + k) * kChannels] != 0.0f || v[size_t(m2 + k) * kChannels + 1] != 0.0f) firstNonZero = k;
            const bool pre = silentOutsideClicks(v, second, lay2);
            std::snprintf(buf, sizeof(buf), "pass 2 music comes in at output frame %lld on the 80 %% grid (first non-zero +%lld, silence before: %s)",
                          static_cast<long long>(m2), static_cast<long long>(firstNonZero), pre ? "yes" : "NO");
            expect(firstNonZero >= 0 && firstNonZero < 4 && pre, buf);
        }
        std::snprintf(buf, sizeof(buf), "trainer advanced to pass %d", m_L->controller()->passes());
        expect(m_L->controller()->passes() == 1, buf);
        // Pass 2 is A at 80 %: compare with a plain 80 % start at A (loop, trainer and count-in off).
        if (m2 >= 0) {
            CountInSettings off = s;
            off.enabled = false;
            ci.setSettings(off);
            m_L->setEnabled(false);
            setSpeed(0.8);
            const int64_t n = std::min<int64_t>(music, total - m2);
            std::vector<float> plain = render(a, n);
            WriteWavFile(m_dir + "/" + name + "-plain.wav", plain.data(), n, sr, kChannels, true);
            m_L->setEnabled(true);
            ci.setSettings(s);
            auto corr = [&](int lag) {
                double xy = 0, xx = 0, yy = 0;
                for (int64_t k = 512; k < n - 512; ++k) {
                    const double x = plain[size_t(k) * kChannels], y = v[size_t(m2 + k + lag) * kChannels];
                    xy += x * y; xx += x * x; yy += y * y;
                }
                return xy / std::sqrt(std::max(1e-30, xx * yy));
            };
            int bestLag = 0;
            double best = -2;
            for (int lag = -256; lag <= 256; ++lag) { const double r = corr(lag); if (r > best) { best = r; bestLag = lag; } }
            std::snprintf(buf, sizeof(buf), "pass 2 is the song from A at 80 %%, aligned to the sample (best lag %d frames, correlation %.4f)", bestLag, best);
            expect(bestLag == 0 && best > 0.98, buf);
            double d = 0;
            for (int64_t k = 64; k < n; ++k)
                for (int c = 0; c < kChannels; ++c)
                    d = std::max(d, double(std::abs(plain[size_t(k) * kChannels + c] - v[size_t(m2 + k) * kChannels + c])));
            std::snprintf(buf, sizeof(buf), "pass 2 is bit-identical to a plain 80 %% start at A (max diff %.3g)", d);
            expect(d == 0.0, buf);
        }

        std::ostringstream j;
        j << "    {\"name\": \"" << name << "\", \"pass\": " << (fails.empty() ? "true" : "false") << ", \"speedPass1\": 0.7, \"speedPass2\": 0.8"
          << ", \"loopA\": " << a << ", \"loopB\": " << b << ", \"beats\": " << beats << ", \"beatFramesPass1\": " << bf1
          << ", \"beatFramesPass2\": " << bf2 << ", \"countInFrames\": " << ciFrames << ", \"secondCountInOutputFrame\": " << second
          << ", \"pass2MusicOutputFrame\": " << m2 << ", \"clicks\": [";
        for (size_t k = 0; k < clicks.size(); ++k) j << (k ? ", " : "") << clicks[k].frame;
        j << "], \"wav\": \"" << name << ".wav\", \"fails\": " << fails.size() << "}";
        caseJson.push_back(j.str());
        failures += int(fails.size());
    }

    // Seek while playing (a click on the waveform during playback): the old music fades out over 128
    // frames, the count-in follows at once, and the music enters one beat after its last click at the
    // beat at or before the seek target, bit-identical to playback started there without a count-in.
    void runSeekCase(const std::string& name, const CountInSettings& s, double speed, int64_t from, double seekAtSec, int64_t to)
    {
        auto& ci = CountIn::Get();
        auto& e = AppContext::Get().engine();
        const int sr = e.sampleRate();
        ci.setSettings(s);
        setSpeed(speed);
        const int bpb = m_L->analysisReady() ? m_L->analysis().beatsPerBar : 4;
        const int beats = s.totalBeats(bpb);
        e.seek(from);
        const int64_t ci1 = e.countInFramesForStart();
        const int64_t seekOut = ci1 + SecondsToFrames(seekAtSec, sr);
        const int64_t bf = ci.generator()->beatFramesAt(speed);
        const int64_t music = SecondsToFrames(2.0, sr);
        const int64_t total = seekOut + 128 + int64_t(beats + 1) * bf + music;
        e.setRenderSeeks({{seekOut, to}});
        std::vector<float> v = render(from, total);
        e.setRenderSeeks({});
        const auto ev = e.countInEvents();
        const CountInPlanInfo plan = ci.generator()->lastPlan();
        LogCountInPlan(name.c_str(), true);
        WriteWavFile(m_dir + "/" + name + ".wav", v.data(), total, sr, kChannels, true);

        std::vector<std::string> fails;
        auto expect = [&](bool ok, const std::string& what) {
            Log("count-in-check %s: %s: %s", ok ? "PASS" : "FAIL", name.c_str(), what.c_str());
            if (!ok) fails.push_back(what);
        };
        char buf[400];
        std::snprintf(buf, sizeof(buf), "%zu count-ins played (Play, then the seek), the second one triggered by the seek", ev.size());
        expect(ev.size() == 2 && ev[1].trigger == int(ICountIn::Trigger::Seek), buf);
        int64_t ciAt = -1, musicAt = -1;
        if (ev.size() == 2) {
            ciAt = ev[1].outputFrame;
            musicAt = ciAt + ev[1].frames;
            std::snprintf(buf, sizeof(buf), "seek at output frame %lld: old music faded out over 128 frames, count-in at %lld",
                          static_cast<long long>(seekOut), static_cast<long long>(ciAt));
            expect(ciAt == seekOut + 128, buf);
            std::vector<float> part(v.begin() + ptrdiff_t(ciAt * kChannels), v.begin() + ptrdiff_t(musicAt * kChannels));
            const auto clicks = FindCountInClicks(part, bf, float(s.volume) / 100.0f);
            const CountInLayout lay = ci.generator()->layoutFor(ev[1].sourceFrame, speed);
            std::snprintf(buf, sizeof(buf), "%zu clicks, want %d; count-in %lld frames = layout %lld", clicks.size(), beats,
                          static_cast<long long>(ev[1].frames), static_cast<long long>(lay.frames));
            expect(int(clicks.size()) == beats && ev[1].frames == lay.frames, buf);
            checkClicks(expect, clicks, 0, lay, 0);
            expect(silentOutsideClicks(part, 0, lay), "silence between the clicks until the music comes in");
            std::snprintf(buf, sizeof(buf), "music after the seek starts exactly at the target, source frame %lld (target %lld)",
                          static_cast<long long>(ev[1].sourceFrame), static_cast<long long>(to));
            expect(ev[1].sourceFrame == to && ev[1].sourceFrame == plan.startPos, buf);
            // The same audio as playback started there without a count-in.
            CountInSettings off = s;
            off.enabled = false;
            ci.setSettings(off);
            std::vector<float> plain = render(ev[1].sourceFrame, music);
            ci.setSettings(s);
            double d = 0;
            for (int64_t k = 64; k < music; ++k)
                for (int c = 0; c < kChannels; ++c)
                    d = std::max(d, double(std::abs(plain[size_t(k) * kChannels + c] - v[size_t(musicAt + k) * kChannels + c])));
            int64_t firstNonZero = -1;
            for (int64_t k = 0; k < 16 && firstNonZero < 0; ++k)
                if (v[size_t(musicAt + k) * kChannels] != 0.0f || v[size_t(musicAt + k) * kChannels + 1] != 0.0f) firstNonZero = k;
            std::snprintf(buf, sizeof(buf), "music at output frame %lld (first non-zero +%lld) is bit-identical to a plain start at source frame %lld (max diff %.3g)",
                          static_cast<long long>(musicAt), static_cast<long long>(firstNonZero), static_cast<long long>(ev[1].sourceFrame), d);
            expect(d == 0.0 && firstNonZero >= 0 && firstNonZero < 4, buf);
        }
        std::ostringstream j;
        j << "    {\"name\": \"" << name << "\", \"pass\": " << (fails.empty() ? "true" : "false") << ", \"speed\": " << speed
          << ", \"seekOutputFrame\": " << seekOut << ", \"seekTargetSourceFrame\": " << to << ", \"countInOutputFrame\": " << ciAt
          << ", \"musicStartOutputFrame\": " << musicAt << ", \"musicStartSourceFrame\": " << (ev.size() == 2 ? ev[1].sourceFrame : -1)
          << ", \"beatFrames\": " << bf << ", \"beats\": " << beats << ", \"wav\": \"" << name << ".wav\", \"fails\": " << fails.size() << "}";
        caseJson.push_back(j.str());
        failures += int(fails.size());
    }

private:
    CliContext& m_c;
    LoopControls* m_L;
    SpeedControl* m_sc;
    std::string m_dir;
};

int RunCountInCheck(CliContext& c, const std::string& dir)
{
    LoopControls* L = c.frame.practice()->loopControls();
    SpeedControl* sc = c.frame.practice()->speedControl();
    auto& e = AppContext::Get().engine();
    auto& ci = CountIn::Get();
    L->waitForAnalysis();
    if (c.frame.countIn()) c.frame.countIn()->syncTempo();
    const auto& bars = L->bars();
    if (bars.size() < 24) { Log("count-in-check FAIL: no bar grid"); return 1; }
    wxFileName::Mkdir(wxString::FromUTF8(dir), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);

    const CountInSettings saved = ci.settings();
    const double savedSpeed = e.speed();
    const bool loopWas = L->enabled();
    const int64_t la = L->loopA(), lb = L->loopB();
    L->setRegion(la, lb, false);
    // The song's saved trainer (speed-up) must not change the speed between passes of the fixed-speed
    // cases; it is restored at the end, and one case turns speed-up on explicitly.
    L->suspendSpeedTrainer(true);

    Checker k(c, L, sc, dir);
    CountInSettings oneBar;
    oneBar.enabled = true;
    oneBar.bars = 1;
    oneBar.volume = 80;
    k.runCase("speed100", oneBar, 1.0, bars[8], 3.0);
    k.runCase("speed70", oneBar, 0.7, bars[8], 3.0);
    CountInSettings twoBars = oneBar;
    twoBars.bars = 2;
    L->setRegion(bars[12], bars[14], true);
    k.runCase("loopstart", twoBars, 0.85, bars[12], 3.0, bars[12]);
    L->setRegion(bars[12], bars[14], false);
    k.runEveryPass("everypass", oneBar, 0.7, bars[12], bars[13]);
    k.runEveryPass("everypass100", oneBar, 1.0, bars[12], bars[13]);
    // A loop longer than the stretcher's dry ring (131072 frames): the drained pass must still end at B.
    k.runEveryPass("everypass100-long", oneBar, 1.0, bars[12], bars[14]);
    {
        // A loop whose start is off the beat grid, set and played in one go (no UI tick in between):
        // the loop's own start is never moved.
        const int64_t offA = bars[30] + (bars[31] - bars[30]) * 3 / 7;
        L->setRegion(offA, offA + (bars[31] - bars[30]) * 2, true);
        k.runCase("loopstart-offgrid", oneBar, 1.0, offA, 3.0, offA);
        L->setRegion(bars[12], bars[13], false);
    }
    k.runEveryPassSpeedUp("everypass-speedup", oneBar, bars[12], bars[14]);
    L->setRegion(bars[12], bars[13], false);
    // Starting between beats (alignment off, the default): the music comes in exactly at the request, the
    // clicks are the song's beats before it (round 9; before, the start moved back to the beat).
    const auto& grid = L->beats();
    const auto bi = size_t(std::lower_bound(grid.begin(), grid.end(), bars[16]) - grid.begin());
    const int bpbNow = L->analysisReady() ? L->analysis().beatsPerBar : 4;
    if (bi + size_t(bpbNow) + 3 < grid.size()) {
        const int64_t g0 = grid[bi + 1], g1 = grid[bi + 2];
        k.runCase("midbeat", oneBar, 1.0, g0 + (g1 - g0) * 2 / 5, 3.0, g0 + (g1 - g0) * 2 / 5);      // 40 % into beat 2
        k.runCase("midbeat70", oneBar, 0.7, g0 + (g1 - g0) * 3 / 5, 3.0, g0 + (g1 - g0) * 3 / 5);    // 60 % into beat 2
        k.runCase("justafterbeat", oneBar, 1.0, g0 + 300, 3.0, g0 + 300);    // 6.8 ms after beat 2: that beat is not clicked
        // Seek while playing, to 30 % into a beat, at 100 % and 70 %.
        k.runSeekCase("seek100", oneBar, 1.0, bars[8], 1.0, g0 + (g1 - g0) * 3 / 10);
        k.runSeekCase("seek70", oneBar, 0.7, bars[8], 1.0, g0 + (g1 - g0) * 3 / 10);
        // Play from beats 2, 3 and 4 (the last beat of a 3/4 bar): the accent stays on the song's beat 1.
        for (int b = 2; b <= std::min(4, bpbNow); ++b)
            k.runCase("beat" + std::to_string(b), oneBar, b == 3 ? 0.75 : 1.0, grid[bi + size_t(b - 1)], 3.0, grid[bi + size_t(b - 1)]);
        // Every pass from a loop that starts on beat 2, and one that starts between beats 2 and 3.
        const int64_t barLen = bars[17] - bars[16];
        k.runEveryPass("everypass-beat2", oneBar, 1.25, g0, g0 + barLen);
        L->setRegion(bars[12], bars[13], false);
        k.runEveryPass("everypass-offbeat", oneBar, 0.5, (g0 + g1) / 2, (g0 + g1) / 2 + barLen);
        L->setRegion(bars[12], bars[13], false);
    }
    CountInSettings align = oneBar;
    align.bars = 0;
    align.beats = 3;
    align.alignToBar = true;
    const int64_t mid = bars[20] + (bars[21] - bars[20]) * 2 / 5;   // 40 % into bar 21: nearest bar line is bar 21's start
    k.runCase("align", align, 1.25, mid, 3.0, bars[20]);
    // N beats: the accent is on the song's bar line (5 beats before a bar line in 4/4: click 2).
    CountInSettings five = oneBar;
    five.bars = 0;
    five.beats = 5;
    k.runCase("beats5", five, 1.0, bars[24], 2.0, bars[24]);

    std::ofstream f(wxString::FromUTF8(dir + "/countin-check.json").fn_str());
    f << "{\n  \"sampleRate\": " << e.sampleRate() << ",\n  \"songBpm\": " << ci.generator()->bpm()
      << ",\n  \"beatsPerBar\": " << L->analysis().beatsPerBar << ",\n  \"detectedBeatsPerBar\": " << L->analysis().detectedBeatsPerBar
      << ",\n  \"failures\": " << k.failures << ",\n  \"cases\": [\n";
    for (size_t i = 0; i < k.caseJson.size(); ++i) f << k.caseJson[i] << (i + 1 < k.caseJson.size() ? ",\n" : "\n");
    f << "  ]\n}\n";

    ci.setSettings(saved);
    L->suspendSpeedTrainer(false);
    L->controller()->resetPasses();
    k.setSpeed(savedSpeed);
    L->setRegion(la, lb, loopWas);
    Log("count-in-check: %d failure(s); WAVs and countin-check.json in %s", k.failures, dir.c_str());
    return k.failures;
}

void Apply(CliContext& c)
{
    auto& ci = CountIn::Get();
    CountInSettings s = ci.settings();
    bool changed = false;
    if (auto v = c.str("count-in")) {
        std::string err;
        if (!CountInSettings::parseLength(*v, s, &err)) { c.fail("--count-in: " + err); return; }
        changed = true;
    }
    if (c.has("count-in-every-pass")) { s.everyPass = true; s.enabled = true; changed = true; }
    if (auto v = c.number("count-in-volume")) {
        if (*v < 0 || *v > 100) { c.fail("--count-in-volume expects 0..100"); return; }
        s.volume = int(std::lround(*v));
        changed = true;
    }
    if (auto v = c.str("count-in-align")) {
        if (*v != "on" && *v != "off") { c.fail("--count-in-align expects on|off"); return; }
        s.alignToBar = *v == "on";
        changed = true;
    }
    int timeSig = -1;
    if (auto v = c.str("time-sig")) {
        const std::string t = *v;
        if (t == "auto") timeSig = 0;
        else {
            const int n = std::atoi(t.c_str());
            const auto slash = t.find('/');
            if (n < 2 || n > 7 || (slash != std::string::npos && t.substr(slash) != "/4")) { c.fail("--time-sig expects auto | 3/4 | 4/4 | N (2..7)"); return; }
            timeSig = n;
        }
        if (!AppContext::Get().track()) { c.fail("--time-sig needs --load"); return; }
    }
    if (c.exitCode) return;
    if (changed) ci.setSettings(s);
    if (timeSig >= 0) {
        LoopControls* L = c.frame.practice()->loopControls();
        L->waitForAnalysis();
        L->setBeatsPerBar(timeSig, false);
        if (c.frame.countIn()) c.frame.countIn()->syncTempo();
    }

    const bool needTempo = changed || c.has("count-in-preview") || c.has("count-in-check");
    if (needTempo && AppContext::Get().track()) {
        LoopControls* L = c.frame.practice()->loopControls();
        L->waitForAnalysis();
        if (c.frame.countIn()) c.frame.countIn()->syncTempo();
    }
    if (changed) {
        const auto gen = ci.generator();
        const int bpb = c.frame.practice()->loopControls()->analysisReady() ? c.frame.practice()->loopControls()->analysis().beatsPerBar : 4;
        Log("count-in: %s, %s (%d clicks), volume %d%%, every loop pass %s, nearest bar line %s, song %.3f BPM %d/4",
            s.enabled ? "on" : "off", s.lengthLabel().c_str(), s.totalBeats(bpb), s.volume, s.everyPass ? "on" : "off",
            s.alignToBar ? "on" : "off", gen->bpm(), bpb);
    }
    if (auto v = c.number("count-in-preview")) {
        const int bpb = c.frame.practice()->loopControls()->analysisReady() ? c.frame.practice()->loopControls()->analysis().beatsPerBar : 4;
        const int n = s.totalBeats(bpb);
        if (*v < 1 || *v > n) { c.fail("--count-in-preview expects a beat 1.." + std::to_string(n)); return; }
        auto& e = AppContext::Get().engine();
        e.countInFramesForStart();                 // plan at the current position / speed (for the BPM shown)
        ci.generator()->setPreview(int(*v) - 1);
        if (c.frame.countIn()) c.frame.countIn()->tick();
        Log("count-in: preview beat %d of %d", int(*v), n);
    }
    if (auto v = c.str("render-seek")) {
        std::vector<std::pair<int64_t, int64_t>> seeks;
        std::stringstream ss(*v);
        std::string item;
        const int sr = AppContext::Get().engine().sampleRate();
        while (std::getline(ss, item, ',')) {
            double o = 0, t = 0;
            if (std::sscanf(item.c_str(), "%lf=%lf", &o, &t) != 2 || o < 0 || t < 0) { c.fail("--render-seek expects <out s>=<src s>[,...]"); return; }
            seeks.push_back({SecondsToFrames(o, sr), SecondsToFrames(t, sr)});
            Log("render-seek: at output %.3f s (frame %lld) seek to %.3f s (source frame %lld)", o, static_cast<long long>(seeks.back().first), t,
                static_cast<long long>(seeks.back().second));
        }
        AppContext::Get().engine().setRenderSeeks(std::move(seeks));
    }
    if (auto png = c.str("count-in-settings")) {
        if (!c.frame.countIn()) { c.fail("--count-in-settings: no count-in controls"); return; }
        ui::Popover* pop = c.frame.countIn()->showSettings();
        pop->Update();
        wxSafeYield();
        const bool ok = SaveWindowScreenshot(pop->panel(), wxString::FromUTF8(*png));
        Log("count-in: settings popover %s -> %s", ok ? "saved" : "NOT saved", png->c_str());
        if (!ok) { c.fail("--count-in-settings: screenshot failed"); return; }
    }
    if (auto rep = c.str("count-in-report")) SetCountInReportPath(*rep);
    if (auto dir = c.str("count-in-check")) {
        if (!AppContext::Get().track()) { c.fail("--count-in-check needs --load"); return; }
        const int fails = RunCountInCheck(c, *dir);
        if (fails) c.exitCode = 3;
    }
}

} // namespace

const CliModule kCountInCli{"countin", &Register, &Apply};

} // namespace rm
