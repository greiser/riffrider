#include "countin/CountIn.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "audio/AudioTypes.h"

#include <wx/config.h>

#include <cmath>
#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>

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
    // Which beats are bar lines: the first beat of the grid that starts a bar whose next bar line is
    // also a beat of the grid (the bar list and the beat grid share the detected beats exactly).
    m_barIndex0 = -1;
    const int bpb = m_bpb.load();
    auto isBar = [&](size_t i) { return std::binary_search(m_barStarts.begin(), m_barStarts.end(), m_beatGrid[i]); };
    for (size_t i = 0; i + size_t(bpb) < m_beatGrid.size(); ++i)
        if (isBar(i) && isBar(i + size_t(bpb))) { m_barIndex0 = int64_t(i); break; }
}

void CountInGenerator::gridSnapshot(std::vector<int64_t>& beats, std::vector<int64_t>& bars, int64_t& barIndex0) const
{
    std::lock_guard lock(m_barsMutex);
    beats = m_beatGrid;
    bars = m_barStarts;
    barIndex0 = m_barIndex0;
}

void CountInGenerator::layoutLocked(int64_t entry, double speed, int clicks, int bpb, bool useGrid, CountInLayout& L) const noexcept
{
    const double Pmed = m_beatSrc.load();
    speed = std::max(0.05, speed);
    bpb = std::max(1, bpb);
    L = CountInLayout{};
    L.n = std::clamp(clicks, 0, CountInLayout::kMax);
    L.entry = entry;
    L.speed = speed;
    L.beatsPerBar = bpb;
    // g = the song's beat at or before the entry (index ig on the grid, continued by the median beat past its ends).
    double g = double(entry);
    int64_t ig = 0, barIdx0 = 0;
    const std::vector<int64_t>& G = m_beatGrid;
    const int64_t gn = int64_t(G.size());
    double P = Pmed;
    if (useGrid && !G.empty()) {
        L.gridKnown = true;
        if (entry < G.front()) {
            const int64_t k = int64_t(std::floor(double(entry - G.front()) / Pmed));
            ig = k;
            g = double(G.front()) + double(k) * Pmed;
        } else if (entry >= G.back()) {
            const int64_t k = int64_t(std::floor(double(entry - G.back()) / Pmed));
            ig = gn - 1 + k;
            g = double(G.back()) + double(k) * Pmed;
        } else {
            const auto it = std::upper_bound(G.begin(), G.end(), entry) - 1;
            ig = int64_t(it - G.begin());
            g = double(*it);
        }
        barIdx0 = m_barIndex0 >= 0 ? m_barIndex0 : ig;
        // The count's beat (round 9 i2): the song's mean beat over the beats the count-in counts, from the
        // detected beat N beats before g to g itself (N = clicks; fewer near the song's start). The clicks
        // then start on the song's own beat N beats back and land on g, with the song's tempo of exactly
        // those beats (only what comes BEFORE the entry: what follows it does not pull the clicks). If those
        // beats are not steady (a missed or doubled beat: one interval 35 % off the song's median, or their
        // mean 10 % off), the song's median beat through g is used instead.
        if (ig >= 1 && ig < gn && L.n > 0) {
            const int64_t np = std::min<int64_t>(L.n, ig);
            const double Pm = double(G[size_t(ig)] - G[size_t(ig - np)]) / double(np);
            bool steady = std::abs(Pm - Pmed) < 0.1 * Pmed;
            for (int64_t i = ig - np + 1; i <= ig && steady; ++i)
                steady = std::abs(double(G[size_t(i)] - G[size_t(i - 1)]) - Pmed) < 0.35 * Pmed;
            if (steady) { P = Pm; L.periodBeats = int(np); }
        }
    }
    L.period = P;
    L.beatOut = std::max<int64_t>(1, std::llround(P / speed));
    L.clickLen = std::min<int64_t>(kEngineSampleRate * 40 / 1000, L.beatOut * 6 / 10);
    // A beat counts as "at the entry" within half a sample (the grid is whole frames).
    const double phi = std::max(0.0, double(entry) - g);
    L.entryOnBeat = phi < 0.5;
    L.anchor = std::llround(g);
    // The beat at the entry is the music's own. A beat less than kSkipMs of the SONG before the entry is
    // skipped too (the same start counts the same at every speed); above 125 % speed the threshold grows to
    // one click of output, so a click is never cut off by the music.
    const double skipSrc = std::max(double(kSkipMs) * kEngineSampleRate / 1000.0, double(L.clickLen) * speed);
    L.skipSource = skipSrc;
    const int64_t m0 = (L.entryOnBeat || phi < skipSrc) ? 1 : 0;
    for (int k = 0; k < L.n; ++k) {
        const int64_t m = m0 + int64_t(L.n - 1 - k);
        L.index[k] = ig - m;
        L.src[k] = g - double(m) * P;                  // the song's beat ig - m on the count's grid
        const int64_t idx = L.index[k];
        if (L.gridKnown && idx >= 0 && idx < gn && !m_barStarts.empty()) {
            // A detected beat: accented exactly when it is in the song's bar list.
            const int64_t b = G[size_t(idx)];
            L.accent[k] = std::binary_search(m_barStarts.begin(), m_barStarts.end(), b);
            int64_t ph = ((idx - barIdx0) % bpb + bpb) % bpb;
            const auto bl = std::upper_bound(m_barStarts.begin(), m_barStarts.end(), b);
            if (bl != m_barStarts.begin()) {
                const auto gi = std::lower_bound(G.begin(), G.end(), *(bl - 1));
                if (gi != G.end() && *gi == *(bl - 1)) ph = idx - int64_t(gi - G.begin());
            }
            L.beatOfBar[k] = L.accent[k] ? 1 : int(std::max<int64_t>(1, ph)) + 1;
        } else {
            const int64_t ph = ((idx - barIdx0) % bpb + bpb) % bpb;   // no analysis: the entry is a downbeat
            L.beatOfBar[k] = int(ph) + 1;
            L.accent[k] = ph == 0;
        }
    }
    L.frames = L.n > 0 ? std::llround((double(entry) - L.src[0]) / speed) : 0;
    for (int k = 0; k < L.n; ++k) L.at[k] = L.frames - std::llround((double(entry) - L.src[k]) / speed);
}

CountInLayout CountInGenerator::layoutFor(int64_t entry, double speed) const
{
    const int bpb = m_bpb.load();
    const int bars = m_bars.load();
    const int beats = bars > 0 ? bars * bpb : m_beatsN.load();
    CountInLayout L;
    std::lock_guard lock(m_barsMutex);
    layoutLocked(entry, speed, beats, bpb, true, L);
    return L;
}

const CountInLayout* CountInGenerator::shown() const noexcept
{
    const int c = m_cur.load();
    if (c >= 0) return &m_slots[c];
    const int p = m_pub.load();
    return p >= 0 ? &m_slots[p] : nullptr;
}

CountInLayout CountInGenerator::currentLayout() const
{
    const CountInLayout* l = shown();
    return l ? *l : CountInLayout{};
}

int CountInGenerator::clickAt(int64_t f) const noexcept
{
    const CountInLayout* l = shown();
    if (!l || l->n <= 0) return 0;
    int k = 0;
    while (k + 1 < l->n && l->at[k + 1] <= f) ++k;
    return k;
}

int CountInGenerator::clickBeatOfBar(int i) const noexcept
{
    const CountInLayout* l = shown();
    if (!l || i < 0 || i >= l->n) return 1;
    return l->beatOfBar[i];
}

bool CountInGenerator::clickAccent(int i) const noexcept
{
    const CountInLayout* l = shown();
    if (!l || i < 0 || i >= l->n) return false;
    return l->accent[i];
}

namespace {
int64_t Nearest(const std::vector<int64_t>& grid, int64_t pos)
{
    auto it = std::upper_bound(grid.begin(), grid.end(), pos);
    int64_t best = it == grid.begin() ? *it : *(it - 1);
    if (it != grid.end() && std::llabs(*it - pos) < std::llabs(best - pos)) best = *it;
    return std::max<int64_t>(0, best);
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
    const bool rt = t == Trigger::LoopPass;           // the audio thread: never wait for the grid

    int64_t start = pos;
    // Play / Seek plans are made on the UI thread: ask the loop for its start now
    // (the timer-fed m_loopStart can lag a loop that was just set).
    const int64_t loopStart = !rt && m_loopStartQuery ? m_loopStartQuery() : m_loopStart.load();
    // Round 9: the music starts exactly where it was asked to, on a beat or between beats; the clicks are
    // the song's own beats before it (see CountInLayout). Only "start on the nearest bar line" moves a
    // Play / seek start (to the closest downbeat); the loop's own start (A) is never moved.
    const int slot = rt ? 3 : [&] {
        const int c = m_cur.load(), p = m_pub.load();
        for (int s = 0; s < 3; ++s)
            if (s != c && s != p) return s;
        return 0;
    }();
    CountInLayout& L = m_slots[slot];
    {
        std::unique_lock lock(m_barsMutex, std::defer_lock);
        if (rt) (void)lock.try_lock();
        else lock.lock();
        if (lock.owns_lock()) {
            if (!rt && pos != loopStart && m_align.load() && !m_barStarts.empty()) start = Nearest(m_barStarts, pos);
            layoutLocked(start, speed, beats, bpb, true, L);
        } else if (!(m_pub.load() == 3 && L.entry == start && L.speed == std::max(0.05, speed) && L.n == beats)) {
            // (The grid is being replaced this instant: a whole-beat count with the entry as a downbeat.)
            layoutLocked(start, speed, beats, bpb, false, L);
        }
    }
    m_pub = slot;

    m_planBeatFrames = L.beatOut;
    m_planBeats = beats;
    m_planBpb = bpb;
    m_curBeat = -1;
    if (std::unique_lock lock(m_infoMutex, std::try_to_lock); lock.owns_lock()) {
        m_info.bpm = bpm();
        m_info.speed = speed;
        m_info.beats = beats;
        m_info.beatsPerBar = bpb;
        m_info.beatFrames = L.beatOut;           // the count tempo: the song's local tempo at the entry x speed
        m_info.frames = L.frames;
        m_info.requestedPos = pos;
        m_info.startPos = start;
        m_info.trigger = int(t);
        if (t == Trigger::Play) m_startInfo = m_info;
    }
    return {L.frames, start};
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
    // A count-in starts at offset 0: it plays the latest plan from then on.
    if (offset == 0) m_cur = m_pub.load();
    std::memset(dst, 0, frames * kChannels * sizeof(float));
    const int c = m_cur.load();
    if (c < 0) { m_curBeat = -1; return; }
    const CountInLayout& L = m_slots[c];
    const float gain = m_gain.load();
    const int64_t end = offset + int64_t(frames);
    for (int k = 0; k < L.n; ++k) {
        const int64_t a = std::max(offset, L.at[k]), b = std::min(end, L.at[k] + L.clickLen);
        for (int64_t p = a; p < b; ++p) {
            const float s = ClickSample(p - L.at[k], L.accent[k], gain, L.beatOut);
            dst[size_t(p - offset) * kChannels] = s;
            dst[size_t(p - offset) * kChannels + 1] = s;
        }
    }
    m_curBeat = end >= L.frames ? -1 : clickAt(end > 0 ? end - 1 : 0);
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
    const auto gen = CountIn::Get().generator();
    const CountInPlanInfo p = gen->lastPlan();
    const char* trig = p.trigger == int(ICountIn::Trigger::Play) ? "play" : p.trigger == int(ICountIn::Trigger::Seek) ? "seek" : "loop-pass";
    char b[640];
    std::snprintf(b, sizeof(b),
                  "{\"enabled\": %s, \"trigger\": \"%s\", \"sampleRate\": %d, \"songBpm\": %.6f, \"speed\": %.6f, "
                  "\"countBpm\": %.6f, \"beats\": %d, \"beatsPerBar\": %d, \"beatFrames\": %lld, \"beatSeconds\": %.9f, "
                  "\"frames\": %lld, \"musicStartOutputFrame\": %lld, \"requestedSourceFrame\": %lld, \"musicStartSourceFrame\": %lld, "
                  "\"volume\": %d, \"layout\": ",
                  CountIn::Get().settings().enabled ? "true" : "false", trig, kEngineSampleRate, p.bpm, p.speed,
                  p.bpm * p.speed, p.beats, p.beatsPerBar, static_cast<long long>(p.beatFrames),
                  double(p.beatFrames) / kEngineSampleRate, static_cast<long long>(p.frames), static_cast<long long>(p.frames),
                  static_cast<long long>(p.requestedPos), static_cast<long long>(p.startPos), CountIn::Get().settings().volume);
    return std::string(b) + CountInLayoutJson(gen->layoutFor(p.startPos, p.speed), 0) + "}";
}

std::string CountInLayoutJson(const CountInLayout& l, int64_t outBase, const std::vector<int64_t>* beatGrid)
{
    std::ostringstream j;
    j.precision(10);
    const double sr = kEngineSampleRate;
    j << "{\"entrySourceFrame\": " << l.entry << ", \"speed\": " << l.speed << ", \"periodSourceFrames\": " << l.period
      << ", \"beatOutputFrames\": " << l.beatOut << ", \"clickFrames\": " << l.clickLen << ", \"beatsPerBar\": " << l.beatsPerBar
      << ", \"anchorSourceFrame\": " << l.anchor << ", \"entryOnBeat\": " << (l.entryOnBeat ? "true" : "false")
      << ", \"gridKnown\": " << (l.gridKnown ? "true" : "false") << ", \"periodBeats\": " << l.periodBeats
      << ", \"skipSourceFrames\": " << l.skipSource << ", \"countInOutputFrame\": " << outBase
      << ", \"countInFrames\": " << l.frames << ", \"musicOutputFrame\": " << outBase + l.frames << ", \"clicks\": [";
    for (int k = 0; k < l.n; ++k) {
        // Where the grid puts this click in the output: the music's first frame minus the source distance / speed.
        const double implied = double(l.frames) - (double(l.entry) - l.src[k]) / l.speed;
        j << (k ? ", " : "") << "{\"outputFrame\": " << outBase + l.at[k] << ", \"sourceFrame\": " << l.src[k]
          << ", \"gridIndex\": " << l.index[k] << ", \"beatOfBar\": " << l.beatOfBar[k]
          << ", \"barLine\": " << (l.beatOfBar[k] == 1 ? "true" : "false") << ", \"accent\": " << (l.accent[k] ? "true" : "false")
          << ", \"gridOffsetMs\": " << (double(l.at[k]) - implied) * 1000.0 / sr;
        if (beatGrid && l.index[k] >= 0 && l.index[k] < int64_t(beatGrid->size()))
            j << ", \"detectedBeatFrame\": " << (*beatGrid)[size_t(l.index[k])]
              << ", \"detectedBeatOffsetMs\": " << (l.src[k] - double((*beatGrid)[size_t(l.index[k])])) * 1000.0 / sr;
        j << "}";
    }
    j << "]}";
    return j.str();
}

namespace {
std::string g_reportPath;

std::string TriggerName(int t)
{
    return t == int(ICountIn::Trigger::Play) ? "play" : t == int(ICountIn::Trigger::Seek) ? "seek" : "loop-pass";
}

void WriteCountInReport()
{
    if (g_reportPath.empty()) return;
    auto& ci = CountIn::Get();
    const auto gen = ci.generator();
    const CountInSettings& s = ci.settings();
    const CountInPlanInfo p = gen->startPlan();
    std::vector<int64_t> beats, bars;
    int64_t bar0 = -1;
    gen->gridSnapshot(beats, bars, bar0);
    const auto events = AppContext::Get().engine().countInEvents();
    std::ostringstream j;
    j.precision(10);
    j << "{\n  \"sampleRate\": " << kEngineSampleRate << ",\n  \"settings\": {\"enabled\": " << (s.enabled ? "true" : "false")
      << ", \"length\": \"" << s.lengthLabel() << "\", \"bars\": " << s.bars << ", \"beats\": " << s.beats
      << ", \"volume\": " << s.volume << ", \"everyPass\": " << (s.everyPass ? "true" : "false")
      << ", \"alignToBar\": " << (s.alignToBar ? "true" : "false") << "},\n";
    j << "  \"song\": {\"bpm\": " << gen->bpm() << ", \"periodSourceFrames\": " << gen->beatFramesAt(1.0)
      << ", \"beatsPerBar\": " << std::max(1, gen->beatsPerBar()) << ", \"barGridIndex0\": " << bar0 << "},\n";
    j << "  \"startPlan\": {\"trigger\": \"" << TriggerName(p.trigger) << "\", \"requestedSourceFrame\": " << p.requestedPos
      << ", \"musicStartSourceFrame\": " << p.startPos << ", \"speed\": " << p.speed << ", \"frames\": " << p.frames << "},\n";
    j << "  \"events\": [\n";
    for (size_t k = 0; k < events.size(); ++k) {
        const auto& ev = events[k];
        const CountInLayout l = gen->layoutFor(ev.sourceFrame, ev.speed);
        j << "    {\"trigger\": \"" << TriggerName(ev.trigger) << "\", \"engineFrames\": " << ev.frames
          << ", \"framesMatch\": " << (l.frames == ev.frames ? "true" : "false") << ", \"layout\": " << CountInLayoutJson(l, ev.outputFrame, &beats)
          << "}" << (k + 1 < events.size() ? ",\n" : "\n");
    }
    j << "  ],\n  \"beatGrid\": [";
    for (size_t i = 0; i < beats.size(); ++i) j << (i ? ", " : "") << beats[i];
    j << "],\n  \"barLines\": [";
    for (size_t i = 0; i < bars.size(); ++i) j << (i ? ", " : "") << bars[i];
    j << "]\n}\n";
    std::ofstream f(wxString::FromUTF8(g_reportPath).fn_str(), std::ios::binary);
    f << j.str();
    Log("count-in: report (%zu count-in(s)) -> %s", events.size(), g_reportPath.c_str());
}
} // namespace

void SetCountInReportPath(std::string path) { g_reportPath = std::move(path); }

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
    if (start) WriteCountInReport();
    if (!CountIn::Get().settings().enabled) return;
    const auto gen = CountIn::Get().generator();
    const CountInPlanInfo p = start ? gen->startPlan() : gen->lastPlan();
    if (p.beats <= 0) return;
    auto describe = [](const CountInLayout& l, int64_t base) {
        std::string clicks, acc, bob;
        for (int i = 0; i < l.n; ++i) {
            clicks += (i ? "," : "") + std::to_string(base + l.at[i]);
            bob += (i ? "," : "") + std::to_string(l.beatOfBar[i]);
            if (l.accent[i]) acc += (acc.empty() ? "" : ",") + std::to_string(i + 1);
        }
        return std::array<std::string, 3>{clicks, acc.empty() ? std::string("none") : acc, bob};
    };
    const CountInLayout l = gen->layoutFor(p.startPos, p.speed);
    const auto d = describe(l, 0);
    Log("count-in: %s: %d clicks, beat %lld frames = %.6f s (%.3f BPM = song %.3f BPM x speed %.3f), %d/4, accented click(s) %s "
        "(beats of the bar %s); clicks at output frames %s; music at output frame %lld = source frame %lld (asked %lld, %s)",
        what, l.n, static_cast<long long>(l.beatOut), double(l.beatOut) / kEngineSampleRate,
        60.0 * kEngineSampleRate / double(l.beatOut), p.bpm, p.speed, p.beatsPerBar, d[1].c_str(), d[2].c_str(), d[0].c_str(),
        static_cast<long long>(l.frames), static_cast<long long>(p.startPos), static_cast<long long>(p.requestedPos),
        l.entryOnBeat ? "on a beat" : "between beats");
    if (!start) return;
    // Every count-in the render played (start, seeks while playing, loop passes), where it is in the output.
    const auto events = AppContext::Get().engine().countInEvents();
    for (size_t k = 0; k < events.size(); ++k) {
        const auto& ev = events[k];
        const CountInLayout e = gen->layoutFor(ev.sourceFrame, ev.speed);
        const auto de = describe(e, ev.outputFrame);
        Log("count-in: %s: count-in %zu (%s) at output frame %lld: %d clicks (%.3f BPM = song %.3f BPM x speed %.3f) at %s, "
            "accented click(s) %s (beats %s); music at output frame %lld = source frame %lld%s",
            what, k + 1, TriggerName(ev.trigger).c_str(), static_cast<long long>(ev.outputFrame), e.n,
            60.0 * kEngineSampleRate / double(e.beatOut), p.bpm, ev.speed, de[0].c_str(), de[1].c_str(), de[2].c_str(),
            static_cast<long long>(ev.outputFrame + ev.frames), static_cast<long long>(ev.sourceFrame),
            k > 0 && ev.speed != events[0].speed && ev.trigger == int(ICountIn::Trigger::LoopPass)
                ? " (speed from the song's loop trainer speed-up; --trainer off holds the speed)" : "");
    }
}

} // namespace rm
