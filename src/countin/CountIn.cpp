#include "countin/CountIn.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "audio/AudioTypes.h"

#include <wx/config.h>

#include <cmath>
#include <cstdio>

namespace rm {
namespace {
constexpr double kPi = 3.14159265358979323846;
} // namespace

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
std::string CountInSettings::lengthLabel() const
{
    char b[32];
    if (bars > 0) std::snprintf(b, sizeof(b), "%d bar%s", bars, bars == 1 ? "" : "s");
    else std::snprintf(b, sizeof(b), "%d beat%s", beats, beats == 1 ? "" : "s");
    return b;
}

bool CountInSettings::parseLength(const std::string& in, CountInSettings& io, std::string* err)
{
    std::string s;
    for (char c : in) if (c != ' ') s += char(std::tolower(static_cast<unsigned char>(c)));
    auto bad = [&](const char* why) { if (err) *err = why; return false; };
    if (s == "off" || s == "0" || s == "none") { io.enabled = false; return true; }
    int n = 0;
    char unit[16] = {};
    if (std::sscanf(s.c_str(), "bars:%d", &n) == 1) std::snprintf(unit, sizeof(unit), "bar");
    else if (std::sscanf(s.c_str(), "beats:%d", &n) == 1) std::snprintf(unit, sizeof(unit), "beat");
    else if (std::sscanf(s.c_str(), "%d%15s", &n, unit) < 1) return bad("expected off, 1bar, 2bars, or a number of beats (1..16)");
    const std::string u = unit;
    if (u.empty() || u == "beat" || u == "beats" || u == "b") {
        if (n < 1 || n > 16) return bad("beats must be 1..16");
        io.bars = 0;
        io.beats = n;
    } else if (u == "bar" || u == "bars") {
        if (n < 1 || n > 2) return bad("bars must be 1 or 2");
        io.bars = n;
    } else {
        return bad("unknown unit (use bar/bars or beats)");
    }
    io.enabled = true;
    return true;
}

// ---------------------------------------------------------------------------
// Generator
// ---------------------------------------------------------------------------
void CountInGenerator::setSettings(const CountInSettings& s)
{
    m_bars = std::clamp(s.bars, 0, 2);
    m_beatsN = std::clamp(s.beats, 1, 16);
    m_gain = float(std::clamp(s.volume, 0, 100)) / 100.0f;
    m_everyPass = s.everyPass;
    m_align = s.alignToBar;
    m_enabled = s.enabled;
}

void CountInGenerator::setTempo(double beatFramesSource, int beatsPerBar, std::vector<int64_t> bars, std::vector<int64_t> beats)
{
    m_beatSrc = beatFramesSource > 1000 ? beatFramesSource : 60.0 * kEngineSampleRate / 120.0;
    m_bpb = std::max(1, beatsPerBar);
    std::lock_guard lock(m_barsMutex);
    m_barStarts = std::move(bars);
    m_beatGrid = std::move(beats);
}

namespace {
int64_t Nearest(const std::vector<int64_t>& grid, int64_t pos)
{
    auto it = std::upper_bound(grid.begin(), grid.end(), pos);
    int64_t best = it == grid.begin() ? *it : *(it - 1);
    if (it != grid.end() && std::llabs(*it - pos) < std::llabs(best - pos)) best = *it;
    return std::max<int64_t>(0, best);
}
// The last grid point at or before `pos` (before the first one: the grid continued backwards by `step`).
int64_t AtOrBefore(const std::vector<int64_t>& grid, int64_t pos, double step)
{
    auto it = std::upper_bound(grid.begin(), grid.end(), pos);
    if (it != grid.begin()) return *(it - 1);
    if (step < 1.0) return pos;
    const double k = std::ceil(double(grid.front() - pos) / step);
    const int64_t b = grid.front() - int64_t(std::llround(k * step));
    return b >= 0 ? b : pos;
}
} // namespace

bool CountInGenerator::Accented(int click, int beats, int beatsPerBar) noexcept
{
    // Counted backwards from the music: the beat the music enters on is beat 1 of a bar (it is the
    // downbeat the count leads to), so the click a whole bar before it is accented. 1 bar / 2 bars:
    // clicks 1 (and 5); 5 beats in 4/4: click 2 ("4 | 1 2 3 4 | music"); 3 beats: no accent
    // (they are beats 2, 3, 4 of the bar before).
    const int bpb = std::max(1, beatsPerBar);
    return (beats - click) % bpb == 0;
}

double CountInGenerator::bpm() const { return 60.0 * kEngineSampleRate / m_beatSrc.load(); }

int64_t CountInGenerator::beatFramesAt(double speed) const
{
    return std::max<int64_t>(1, std::llround(m_beatSrc.load() / std::max(0.05, speed)));
}

ICountIn::Plan CountInGenerator::plan(Trigger t, int64_t pos, double speed) noexcept
{
    if (!m_enabled.load()) return {};
    if (t == Trigger::LoopPass && !m_everyPass.load()) return {};
    const int bpb = m_bpb.load();
    const int bars = m_bars.load();
    const int beats = bars > 0 ? bars * bpb : m_beatsN.load();
    const int64_t beatOut = beatFramesAt(speed);

    int64_t start = pos;
    // Play / Seek plans are made on the UI thread: ask the loop for its start now
    // (the timer-fed m_loopStart can lag a loop that was just set).
    const int64_t loopStart = t != Trigger::LoopPass && m_loopStartQuery ? m_loopStartQuery() : m_loopStart.load();
    if (t != Trigger::LoopPass && pos != loopStart) {
        // The clicks are a beat grid ending one beat before the music, so the music must start ON a
        // beat of the song or the song's beats fall between the clicks. Starting between beats moves
        // the start back to the beat at or before it (or, with "start on the nearest bar line", the nearest bar
        // line, so the music enters on a downbeat). The loop's own start (A) is never moved.
        std::unique_lock lock(m_barsMutex, std::try_to_lock);
        if (lock.owns_lock()) {
            // Between beats: the beat at or BEFORE the request, so nothing the user asked to hear (a
            // pickup, a lick that starts just before a beat) is skipped; at most one beat more plays.
            if (m_align.load() && !m_barStarts.empty()) start = Nearest(m_barStarts, pos);
            else if (!m_beatGrid.empty()) start = AtOrBefore(m_beatGrid, pos, m_beatSrc.load());
        }
    }

    m_planBeatFrames = beatOut;
    m_planBeats = beats;
    m_planBpb = bpb;
    m_curBeat = -1;
    if (std::unique_lock lock(m_infoMutex, std::try_to_lock); lock.owns_lock()) {
        m_info.bpm = bpm();
        m_info.speed = speed;
        m_info.beats = beats;
        m_info.beatsPerBar = bpb;
        m_info.beatFrames = beatOut;
        m_info.frames = int64_t(beats) * beatOut;
        m_info.requestedPos = pos;
        m_info.startPos = start;
        m_info.trigger = int(t);
        if (t == Trigger::Play) m_startInfo = m_info;
    }
    return {int64_t(beats) * beatOut, start};
}

CountInPlanInfo CountInGenerator::lastPlan() const
{
    std::lock_guard lock(m_infoMutex);
    return m_info;
}

CountInPlanInfo CountInGenerator::startPlan() const
{
    std::lock_guard lock(m_infoMutex);
    return m_startInfo;
}

float CountInGenerator::ClickSample(int64_t off, bool accent, float gain, int64_t beatFrames) noexcept
{
    // Short pitched "woodblock" click: starts on its first sample (cosine phase,
    // 8-sample attack), decays in ~8 ms, ends after 40 ms (or 60 % of a beat).
    const int64_t len = std::min<int64_t>(kEngineSampleRate * 40 / 1000, beatFrames * 6 / 10);
    if (off < 0 || off >= len) return 0.0f;
    const double f = accent ? 1760.0 : 1320.0;      // A6 accent, E6 other beats
    const double amp = (accent ? 0.75 : 0.45) * gain;
    const double t = double(off) / kEngineSampleRate;
    const int64_t taper = std::min<int64_t>(88, len / 4);
    double env = std::min(1.0, double(off + 1) / 8.0) * std::exp(-t / 0.008);
    if (off >= len - taper) env *= double(len - off) / double(taper + 1);
    return float(amp * env * std::cos(2 * kPi * f * t));
}

void CountInGenerator::render(float* dst, int64_t offset, size_t frames) noexcept
{
    const int64_t beatOut = std::max<int64_t>(1, m_planBeatFrames.load());
    const int bpb = std::max(1, m_planBpb.load());
    const int beats = m_planBeats.load();
    const float gain = m_gain.load();
    for (size_t i = 0; i < frames; ++i) {
        const int64_t p = offset + int64_t(i);
        const int64_t beat = p / beatOut, off = p % beatOut;
        const float s = ClickSample(off, Accented(int(beat), beats, bpb), gain, beatOut);
        dst[i * kChannels] = s;
        dst[i * kChannels + 1] = s;
    }
    const int64_t end = offset + int64_t(frames);
    m_curBeat = end >= int64_t(beats) * beatOut ? -1 : int((end > 0 ? end - 1 : 0) / beatOut);
}

// ---------------------------------------------------------------------------
// Singleton
// ---------------------------------------------------------------------------
CountIn& CountIn::Get()
{
    static CountIn instance;
    return instance;
}

CountIn::CountIn() : m_gen(std::make_shared<CountInGenerator>())
{
    load();
    m_gen->setSettings(m_settings);
}

void CountIn::useDefaultsForAutomation()
{
    m_persist = false;
    m_settings = CountInSettings{};
    m_gen->setSettings(m_settings);
    for (auto& fn : m_listeners) fn();
}

void CountIn::load()
{
    wxConfigBase* cfg = wxConfigBase::Get();
    if (!cfg) return;
    CountInSettings s;
    s.enabled = cfg->ReadBool("/countin/enabled", false);
    s.bars = int(cfg->ReadLong("/countin/bars", 1));
    s.beats = int(cfg->ReadLong("/countin/beats", 2));
    s.volume = int(cfg->ReadLong("/countin/volume", 80));
    s.everyPass = cfg->ReadBool("/countin/everyPass", false);
    s.alignToBar = cfg->ReadBool("/countin/alignToBar", false);
    s.bars = std::clamp(s.bars, 0, 2);
    s.beats = std::clamp(s.beats, 1, 16);
    s.volume = std::clamp(s.volume, 0, 100);
    m_settings = s;
}

void CountIn::save() const
{
    wxConfigBase* cfg = wxConfigBase::Get();
    if (!cfg) return;
    cfg->Write("/countin/enabled", m_settings.enabled);
    cfg->Write("/countin/bars", long(m_settings.bars));
    cfg->Write("/countin/beats", long(m_settings.beats));
    cfg->Write("/countin/volume", long(m_settings.volume));
    cfg->Write("/countin/everyPass", m_settings.everyPass);
    cfg->Write("/countin/alignToBar", m_settings.alignToBar);
    cfg->Flush();
}

void CountIn::setSettings(const CountInSettings& in)
{
    CountInSettings s = in;
    s.bars = std::clamp(s.bars, 0, 2);
    s.beats = std::clamp(s.beats, 1, 16);
    s.volume = std::clamp(s.volume, 0, 100);
    const bool changed = !(s == m_settings);
    m_settings = s;
    m_gen->setSettings(s);
    if (!changed) return;
    if (m_persist) save();
    for (auto& fn : m_listeners) fn();
}

std::string CountInPlanJson()
{
    const CountInPlanInfo p = CountIn::Get().generator()->lastPlan();
    const char* trig = p.trigger == int(ICountIn::Trigger::Play) ? "play" : p.trigger == int(ICountIn::Trigger::Seek) ? "seek" : "loop-pass";
    char b[640];
    std::snprintf(b, sizeof(b),
                  "{\"enabled\": %s, \"trigger\": \"%s\", \"sampleRate\": %d, \"songBpm\": %.6f, \"speed\": %.6f, "
                  "\"countBpm\": %.6f, \"beats\": %d, \"beatsPerBar\": %d, \"beatFrames\": %lld, \"beatSeconds\": %.9f, "
                  "\"frames\": %lld, \"musicStartOutputFrame\": %lld, \"requestedSourceFrame\": %lld, \"musicStartSourceFrame\": %lld, "
                  "\"volume\": %d}",
                  CountIn::Get().settings().enabled ? "true" : "false", trig, kEngineSampleRate, p.bpm, p.speed,
                  p.bpm * p.speed, p.beats, p.beatsPerBar, static_cast<long long>(p.beatFrames),
                  double(p.beatFrames) / kEngineSampleRate, static_cast<long long>(p.frames), static_cast<long long>(p.frames),
                  static_cast<long long>(p.requestedPos), static_cast<long long>(p.startPos), CountIn::Get().settings().volume);
    return b;
}

std::vector<FoundClick> FindCountInClicks(const std::vector<float>& x, int64_t beatFrames, float gain)
{
    std::vector<FoundClick> out;
    constexpr int kMatch = 48;
    float tmpl[2][kMatch];
    for (int a = 0; a < 2; ++a)
        for (int k = 0; k < kMatch; ++k) tmpl[a][k] = CountInGenerator::ClickSample(k, a == 1, gain, beatFrames);
    const int64_t n = int64_t(x.size() / kChannels);
    for (int64_t i = 0; i + kMatch <= n; ++i) {
        const float s = x[size_t(i) * kChannels];
        for (int a = 0; a < 2; ++a) {
            if (s != tmpl[a][0]) continue;
            bool ok = true;
            for (int k = 0; k < kMatch && ok; ++k)
                ok = x[size_t(i + k) * kChannels] == tmpl[a][k] && x[size_t(i + k) * kChannels + 1] == tmpl[a][k];
            if (!ok) continue;
            float peak = 0;
            const int64_t len = std::min<int64_t>(n - i, std::min<int64_t>(kEngineSampleRate * 40 / 1000, beatFrames));
            for (int64_t k = 0; k < len; ++k) peak = std::max(peak, std::abs(x[size_t(i + k) * kChannels]));
            out.push_back({i, a == 1, peak});
            i += kMatch - 1;
            break;
        }
    }
    return out;
}

void LogCountInPlan(const char* what, bool start)
{
    if (!CountIn::Get().settings().enabled) return;
    const auto gen = CountIn::Get().generator();
    const CountInPlanInfo p = start ? gen->startPlan() : gen->lastPlan();
    if (p.beats <= 0) return;
    std::string clicks;
    for (int i = 0; i < p.beats; ++i) clicks += (i ? "," : "") + std::to_string(int64_t(i) * p.beatFrames);
    std::string acc;
    for (int i = 0; i < p.beats; ++i)
        if (CountInGenerator::Accented(i, p.beats, p.beatsPerBar)) acc += (acc.empty() ? "" : ",") + std::to_string(i + 1);
    Log("count-in: %s: %d clicks, beat %lld frames = %.6f s (%.3f BPM = song %.3f BPM x speed %.3f), %d/4, accented click(s) %s; "
        "clicks at output frames %s; music at output frame %lld = source frame %lld (asked %lld)",
        what, p.beats, static_cast<long long>(p.beatFrames), double(p.beatFrames) / kEngineSampleRate,
        60.0 * kEngineSampleRate / double(p.beatFrames), p.bpm, p.speed, p.beatsPerBar, acc.empty() ? "none" : acc.c_str(), clicks.c_str(),
        static_cast<long long>(p.frames), static_cast<long long>(p.startPos), static_cast<long long>(p.requestedPos));
    if (!start) return;
    // Every count-in the render played (start, seeks while playing, loop passes), where it is in the output.
    const auto events = AppContext::Get().engine().countInEvents();
    for (size_t k = 0; k < events.size(); ++k) {
        const auto& ev = events[k];
        const int64_t bf = gen->beatFramesAt(ev.speed);
        const int n = int(ev.frames / std::max<int64_t>(1, bf));
        std::string evAcc;
        for (int i = 0; i < n; ++i)
            if (CountInGenerator::Accented(i, n, p.beatsPerBar)) evAcc += (evAcc.empty() ? "" : ",") + std::to_string(i + 1);
        const char* trig = ev.trigger == int(ICountIn::Trigger::Play) ? "play" : ev.trigger == int(ICountIn::Trigger::Seek) ? "seek" : "loop pass";
        Log("count-in: %s: count-in %zu (%s) at output frame %lld: %d clicks every %lld frames (%.3f BPM = song %.3f BPM x speed %.3f), "
            "accented click(s) %s; music at output frame %lld = source frame %lld%s",
            what, k + 1, trig, static_cast<long long>(ev.outputFrame), n, static_cast<long long>(bf), 60.0 * kEngineSampleRate / double(bf),
            p.bpm, ev.speed, evAcc.empty() ? "none" : evAcc.c_str(), static_cast<long long>(ev.outputFrame + ev.frames),
            static_cast<long long>(ev.sourceFrame),
            k > 0 && ev.speed != events[0].speed && ev.trigger == int(ICountIn::Trigger::LoopPass)
                ? " (speed from the song's loop trainer speed-up; --trainer off holds the speed)" : "");
    }
}

} // namespace rm
