// Isolate piece CLI flags (headless tests and measurements). Owned by: isolate piece.
//
//   --isolate <spec>          switch Isolate on: "f=700-5000,amount=-40" (keys: f=LO-HI, low=, high=,
//                             amount=<dB 0..-60>|mute, edge=<octaves>, pan=LO..HI, stem=on|off, off)
//   --isolate-preset <id>     lead | rhythm | bass | vocals (sets the handles; on)
//   --isolate-pan <LO..HI>    stereo window, -1 = left .. 1 = right (e.g. -0.2..0.4), or "off"
//   --isolate-stem on|off     "Use the guitar stem" (needs the song's stems: add --stems-wait)
//   --isolate-off             keep the settings, but Isolate switched off (bypass)
//   --isolate-panel open|closed   show the panel (default: open whenever Isolate is on)
//   --isolate-sweep <list>    handle automation on the song timeline for renders:
//                             "0=700-5000,2=200-1500@-1..0.3,..." (seconds=LO-HI[@PANLO..PANHI])
//   --isolate-apply <list>    measurement: the mask computed from the loaded song applied to other
//                             files on the same timeline, written as float WAV: "in.wav=out.wav,..."
//   --isolate-batch <file>    many settings in one run, one per line: "<spec> | in=out ; in=out"
//   --isolate-fit [auto|A:B]  "Fit to the solo" (waits for it): the loop / selection / playhead, or seconds A:B
//   --isolate-fit-background  with --isolate-fit: do not wait (the fit runs on its worker, e.g. during --rt-bench)
//   --isolate-finder on|off   off: the fit never runs the guitar listener (spectrum-only guess without a stem)
//   --isolate-pieces <n>      the guitar listener's 2 s pieces per fit (1..6, default 6)
//   --isolate-prefetch on|off listen ahead in the background while a loop / selection is set (default off
//                             in scripted runs, on in the app)
//   --isolate-line            "Note range": handles from the lowest to the highest note the loop plays often
//   --isolate-click-fit <s>   click Fit to the solo s seconds into the run (as a user would; logs how long
//                             after the click the handles were set)
//   --isolate-snap on|off     snap handles to notes (default on in scripted runs)
//   --isolate-keys <list>     keys to the spectrum's handler: "low,right,right,high,shift+left,up,tab"
//   --isolate-report <json>   settings + state as JSON
//   --isolate-selftest        numeric + UI checks, PASS/FAIL, exit 3 on failure
// Round 7 (the solo map):
//   --isolate-view map|spectrum   the panel's left view (default map)
//   --isolate-region <LO-HI@PL..PR>   the kept region: band LO-HI Hz and stereo position PL..PR (-1..1)
//   --isolate-map                 build the map for the loop / selection / playhead window now and wait
//   --isolate-map-shot <png>      the map alone as a PNG (--isolate-map-shot-size WxH, default 1600x900)
//   --isolate-map-background      start building the map and go on (--rt-bench while it builds)
//   --isolate-map-stem <wav>      dev: the map's guitar highlight from this file (a split song's guitar stem)
//   --isolate-map-contrast on|off measure the contrast against the rest of the song outside the loop (default on;
//                                 since iteration 3 it no longer weighs the highlight, it feeds "Louder here")
//   --isolate-map-louder on|off   "Louder here": hatch the cells louder in the loop than in the rest of the song
//   --isolate-map-dump <json>     the map's cells (energy, highlight, ...) and timing as JSON
//   --isolate-map-drag <list>     drags on the map: "HZ@PAN>HZ@PAN[:steps][!],..." (through the mouse handlers)
//   --isolate-map-keys <list>     keys to the map: "tab,left,right,up,down,shift+up,ctrl+shift+right"
//   --isolate-removed on|off      "Hear what's removed"
//   --isolate-listen-spot <HZ@PAN>   hold the right button on the map at this spot (screenshots)
//   --isolate-spot <N>            click the map's numbered spot N (1 = the best guess): it becomes the region
//                                 (iteration 2; the dump lists the spots and their estimated gain)
//   --isolate-drag-test <kind>    latency: region | stereo drags on the map, Hear removed toggled (removed), the spot
//                                 listening spot following the pointer (spot), during playback (render-ahead thread
//                                 paced like a device), each move timed until the audio thread picks it up;
//                                 --isolate-drag-wav <wav> writes what the paced callbacks played
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "isolate/GuitarShare.h"
#include "isolate/IsolateMapView.h"
#include "isolate/IsolatePanel.h"
#include "isolate/SoloMap.h"
#include "loop/LoopControls.h"
#include "rt/RtThread.h"
#include "waveform/WaveformPanel.h"
#include "ui/Widgets.h"

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/utils.h>
#include <wx/textctrl.h>
#include <wx/tooltip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>
#include <thread>

namespace rm {
namespace {

using namespace isolate;

std::string Trim(std::string s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
    size_t i = 0;
    while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) ++i;
    return s.substr(i);
}

std::vector<std::string> Split(const std::string& s, const char* seps)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (std::strchr(seps, c)) { out.push_back(Trim(cur)); cur.clear(); }
        else cur += c;
    }
    out.push_back(Trim(cur));
    std::vector<std::string> r;
    for (auto& x : out) if (!x.empty()) r.push_back(x);
    return r;
}

bool ParseNum(const std::string& s, double& v)
{
    std::string t = Trim(s);
    if (t.size() > 2 && (t.substr(t.size() - 2) == "dB" || t.substr(t.size() - 2) == "db")) t.resize(t.size() - 2);
    char* e = nullptr;
    v = std::strtod(t.c_str(), &e);
    return !t.empty() && e && *e == '\0' && std::isfinite(v);
}

bool ParseBand(const std::string& s, double& lo, double& hi)
{
    const auto d = s.find('-');
    if (d == std::string::npos) return false;
    return ParseHz(s.substr(0, d), lo) && ParseHz(s.substr(d + 1), hi) && lo <= hi;   // equal: one note (raised-cosine bump)
}

bool ParsePanRange(const std::string& s, double& lo, double& hi)
{
    const auto d = s.find("..");
    if (d == std::string::npos) return false;
    if (!ParseNum(s.substr(0, d), lo) || !ParseNum(s.substr(d + 2), hi)) return false;
    return lo >= -1.0 && hi <= 1.0 && lo < hi;
}

// "60", "C4", "F#3", "Bb2" -> MIDI note number
bool ParseNote(const std::string& s, int& midi)
{
    if (s.empty()) return false;
    if (std::isdigit(static_cast<unsigned char>(s[0]))) {
        double x = 0;
        if (!ParseNum(s, x) || x < 0 || x > 127) return false;
        midi = int(std::lround(x));
        return true;
    }
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};   // A B C D E F G
    const char c = char(std::toupper(static_cast<unsigned char>(s[0])));
    if (c < 'A' || c > 'G') return false;
    int n = base[c - 'A'];
    size_t i = 1;
    if (i < s.size() && (s[i] == '#' || s[i] == 'b')) { n += s[i] == '#' ? 1 : -1; ++i; }
    double oct = 0;
    if (i >= s.size() || !ParseNum(s.substr(i), oct)) return false;
    midi = n + 12 * (int(oct) + 1);
    return midi >= 0 && midi <= 127;
}

// "f=700-5000,amount=-40,pan=-0.2..0.4,edge=0.17,stem=on,off". shareA / shareB (--isolate-batch only):
// "harmshare=A:B" = Keep harmonics weighted by the learned guitar share of seconds A:B of the loaded song,
// what the panel uses after Fit to the solo from the mix alone over A:B.
bool ParseSpec(const std::string& spec, Params& p, std::string& err, double* shareA = nullptr, double* shareB = nullptr)
{
    p.on = true;
    for (const auto& item : Split(spec, ",")) {
        const auto eq = item.find('=');
        const std::string k = Trim(item.substr(0, eq)), v = eq == std::string::npos ? "" : Trim(item.substr(eq + 1));
        double x = 0;
        if (k == "f" || k == "band") {
            if (!ParseBand(v, p.lowHz, p.highHz)) { err = "bad band '" + v + "' (want LO-HI in Hz, e.g. 700-5000 or 0.7k-5k)"; return false; }
        } else if (k == "low" || k == "lo") {
            if (!ParseHz(v, p.lowHz)) { err = "bad low '" + v + "'"; return false; }
        } else if (k == "high" || k == "hi") {
            if (!ParseHz(v, p.highHz)) { err = "bad high '" + v + "'"; return false; }
        } else if (k == "amount" || k == "rest") {
            if (v == "mute" || v == "off") { p.mute = true; continue; }
            if (!ParseNum(v, x) || x > 0 || x < kMinAmountDb) { err = "bad amount '" + v + "' (0 to -60 dB, or mute)"; return false; }
            p.amountDb = x;
            p.mute = false;
        } else if (k == "edge") {
            if (!ParseNum(v, x) || x < 0.02 || x > 2) { err = "bad edge '" + v + "' (octaves, 0.02..2)"; return false; }
            p.edgeOct = x;
        } else if (k == "pan") {
            if (v == "off") { p.panOn = false; continue; }
            if (!ParsePanRange(v, p.panLo, p.panHi)) { err = "bad pan '" + v + "' (want LO..HI within -1..1)"; return false; }
            p.panOn = true;
        } else if (k == "stem") {
            p.useStem = v == "on" || v == "1" || v == "true";   // the stem itself inside the box (round 6)
            p.stemMask = v == "mask";                            // round 10: the stem's share of each bin (the guided state)
        } else if (k == "fuller" || k == "tone") {
            p.fuller = v.empty() || v == "on" || v == "1" || v == "true" || v == "fuller";
        } else if (k == "removed") {
            p.removed = v.empty() || v == "on" || v == "1" || v == "true";
        } else if (k == "harm" || k == "harmonics") {
            p.harmonics = v.empty() || v == "on" || v == "1" || v == "true";
        } else if (k == "harmdb") {
            if (!ParseNum(v, x) || x > 0 || x < kMinAmountDb) { err = "bad harmdb '" + v + "' (0 to -60 dB)"; return false; }
            p.harmDb = x;
        } else if (k == "notes") {
            // MIDI note numbers or names joined by '+': "50+57+64" or "D3+A3+E4"
            p.harmNotes.clear();
            for (const auto& n : Split(v, "+")) {
                int m = 0;
                if (!ParseNote(Trim(n), m)) { err = "bad note '" + n + "' (MIDI number or name like F#4)"; return false; }
                p.harmNotes.push_back(m);
            }
        } else if (k == "harmshare") {
            const auto colon = v.find(':');
            double a = 0, b = 0;
            if (!shareA || colon == std::string::npos || !ParseNum(v.substr(0, colon), a) || !ParseNum(v.substr(colon + 1), b) || b <= a) {
                err = shareA ? "bad harmshare '" + v + "' (seconds A:B)" : "harmshare=A:B is for --isolate-batch";
                return false;
            }
            *shareA = a;
            *shareB = b;
        } else if (k == "preset") {
            const Preset* pr = FindPreset(v);
            if (!pr) { err = "unknown preset '" + v + "'"; return false; }
            p.lowHz = pr->lowHz;
            p.highHz = pr->highHz;
        } else if (k == "off") {
            p.on = false;
        } else if (k == "on") {
            p.on = true;
        } else {
            err = "unknown key '" + k + "'";
            return false;
        }
    }
    if (p.lowHz > p.highHz) { err = "low must not be above high"; return false; }
    return true;
}

std::string ParamsJson(const Params& p)
{
    char b[512];
    std::snprintf(b, sizeof b,
                  "{\"on\": %s, \"lowHz\": %.3f, \"highHz\": %.3f, \"amountDb\": %.2f, \"mute\": %s, \"panOn\": %s, \"panLo\": %.3f, "
                  "\"panHi\": %.3f, \"useStem\": %s, \"edgeOct\": %.4f, \"fuller\": %s}",
                  p.on ? "true" : "false", p.lowHz, p.highHz, p.amountDb, p.mute ? "true" : "false", p.panOn ? "true" : "false",
                  p.panLo, p.panHi, p.useStem ? "true" : "false", p.edgeOct, p.fuller ? "true" : "false");
    std::string s = b;
    s.pop_back();
    s += ", \"harmonics\": " + std::string(p.harmonics ? "true" : "false") + ", \"harmDb\": " + std::to_string(int(std::lround(p.harmDb))) +
         ", \"harmNotes\": [";
    for (size_t i = 0; i < p.harmNotes.size(); ++i) s += (i ? ", " : "") + std::to_string(p.harmNotes[i]);
    return s + "], \"stemMask\": " + (p.stemMask ? "true" : "false") + "}";   // round 11: no nullPan (removed)
}

bool ApplyFiles(const Params& p, const AudioDataPtr& mix, const std::string& list, std::string& err,
                std::shared_ptr<const HarmShareGrid> harmShare = nullptr, AudioDataPtr stem = nullptr, int64_t stemOffset = 0)
{
    if (p.stemMask && !stem) { err = "stem=mask needs the song's guitar stem (add --stems-wait)"; return false; }
    for (const auto& pair : Split(list, ",;")) {
        const auto eq = pair.find('=');
        if (eq == std::string::npos) { err = "bad pair '" + pair + "' (want in.wav=out.wav)"; return false; }
        const std::string in = Trim(pair.substr(0, eq)), out = Trim(pair.substr(eq + 1));
        DecodeResult r = DecodeAudioFile(in);
        if (!r.audio) { err = "cannot read " + in + ": " + r.error; return false; }
        std::vector<float> y = ApplyMaskOffline(p, mix, r.audio, harmShare, stem, stemOffset);
        // Same timeline as the song: an input longer than the song is cut, a shorter one padded.
        if (!WriteWavFile(out, y.data(), int64_t(y.size() / kChannels), kEngineSampleRate, kChannels, true)) {
            err = "cannot write " + out;
            return false;
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Self-test
// ---------------------------------------------------------------------------
struct Tester {
    int fails = 0, passes = 0;
    void check(bool ok, const char* what, const std::string& detail = {})
    {
        Log("isolate-selftest: %s %s%s%s", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : "  ", detail.c_str());
        (ok ? passes : fails)++;
    }
};

AudioDataPtr MakeAudio(int64_t frames, const std::function<void(int64_t, float&, float&)>& f)
{
    auto a = std::make_shared<AudioData>();
    a->samples.resize(size_t(frames) * 2);
    for (int64_t i = 0; i < frames; ++i) f(i, a->samples[size_t(2 * i)], a->samples[size_t(2 * i + 1)]);
    return a;
}

std::vector<float> RunFilter(IsolateFilter& f, const AudioDataPtr& a, size_t block = 441)
{
    BufferSource src(a);
    std::vector<float> out(a->samples.size());
    for (int64_t pos = 0; pos < a->frames();) {
        const size_t n = size_t(std::min<int64_t>(int64_t(block), a->frames() - pos));
        const size_t got = f.read(src, pos, out.data() + pos * 2, n);
        if (!got) break;
        pos += int64_t(got);
    }
    return out;
}

// Level (dB re amplitude 1) of a sine of frequency hz in channel ch over [a, b).
double ToneDb(const std::vector<float>& y, int ch, double hz, int64_t a, int64_t b)
{
    double re = 0, im = 0;
    for (int64_t i = a; i < b; ++i) {
        const double w = 2.0 * 3.14159265358979 * hz * double(i) / kEngineSampleRate;
        re += y[size_t(2 * i + ch)] * std::cos(w);
        im += y[size_t(2 * i + ch)] * std::sin(w);
    }
    const double amp = 2.0 * std::sqrt(re * re + im * im) / double(b - a);
    return 20.0 * std::log10(std::max(1e-12, amp));
}

void SelfTest(CliContext& c)
{
    Tester t;
    const double sr = kEngineSampleRate;
    const double kPi = 3.14159265358979;
    char buf[256];

    // 1. Off = bit-identical to the source (the loaded song when there is one).
    {
        AudioDataPtr a = c.app.track();
        if (!a) a = MakeAudio(int64_t(sr * 3), [&](int64_t i, float& l, float& r) { l = float(std::sin(i * 0.01)); r = float(std::cos(i * 0.013)); });
        IsolateFilter f;
        BufferSource src(a);
        std::mt19937 rng(7);
        bool same = true;
        std::vector<float> x(8192 * 2), y(8192 * 2);
        for (int i = 0; i < 200 && same; ++i) {
            const int64_t pos = int64_t(rng() % uint32_t(std::max<int64_t>(1, a->frames())));
            const size_t n = 1 + rng() % 8192;
            const size_t g1 = src.read(pos, x.data(), n), g2 = f.read(src, pos, y.data(), n);
            same = g1 == g2 && std::memcmp(x.data(), y.data(), g1 * 2 * sizeof(float)) == 0;
        }
        t.check(same && !f.engaged(), "off: output is the source, bit for bit (200 random reads)");
    }
    // 2. On at 0 dB (nothing turned down): perfect reconstruction, sequential and random access.
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 3), [&](int64_t i, float& l, float& r) {
            l = float(0.5 * std::sin(2 * kPi * 330 * i / sr) + 0.2 * std::sin(2 * kPi * 4100 * i / sr));
            r = float(0.4 * std::sin(2 * kPi * 97 * i / sr + 1) + 0.3 * std::sin(2 * kPi * 9000 * i / sr));
        });
        IsolateFilter f;
        Params p;
        p.on = true;
        p.amountDb = 0;
        f.setParams(p);
        f.snap();
        std::vector<float> y = RunFilter(f, a);
        double err = 0;
        for (size_t i = 0; i < y.size(); ++i) err = std::max(err, double(std::abs(y[i] - a->samples[i])));
        // random access (loop jumps): the same samples as a sequential pass
        BufferSource src(a);
        std::mt19937 rng(3);
        double err2 = 0;
        std::vector<float> z(4096 * 2);
        for (int i = 0; i < 100; ++i) {
            const int64_t pos = int64_t(rng() % uint32_t(a->frames() - 4096));
            const size_t n = 1 + rng() % 4096;
            f.read(src, pos, z.data(), n);
            for (size_t j = 0; j < n * 2; ++j) err2 = std::max(err2, double(std::abs(z[j] - y[size_t(pos * 2) + j])));
        }
        std::snprintf(buf, sizeof buf, "max error %.2e sequential, %.2e random access", err, err2);
        t.check(err < 2e-5 && err2 < 1e-6, "on at 0 dB: perfect reconstruction, deterministic random access", buf);
    }
    // 3. Band: tones inside kept at unity, tones outside down by the amount (and muted).
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) {
            l = r = float(0.25 * (std::sin(2 * kPi * 100 * i / sr) + std::sin(2 * kPi * 1000 * i / sr) + std::sin(2 * kPi * 8000 * i / sr)));
        });
        for (double amount : {-40.0, -20.0}) {
            IsolateFilter f;
            Params p;
            p.on = true;
            p.lowHz = 500;
            p.highHz = 2000;
            p.amountDb = amount;
            f.setParams(p);
            f.snap();
            auto y = RunFilter(f, a);
            const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
            const double ref = 20 * std::log10(0.25);
            const double in = ToneDb(y, 0, 1000, s0, s1) - ref, lo = ToneDb(y, 0, 100, s0, s1) - ref, hi = ToneDb(y, 1, 8000, s0, s1) - ref;
            std::snprintf(buf, sizeof buf, "band 500-2000 Hz, rest %.0f dB: 1 kHz %+.2f dB, 100 Hz %+.1f dB, 8 kHz %+.1f dB", amount, in, lo, hi);
            t.check(std::abs(in) < 0.3 && std::abs(lo - amount) < 1.5 && std::abs(hi - amount) < 1.5, "band keeps inside, turns outside down", buf);
        }
        IsolateFilter f;
        Params p;
        p.on = true;
        p.lowHz = 500;
        p.highHz = 2000;
        p.mute = true;
        f.setParams(p);
        f.snap();
        auto y = RunFilter(f, a);
        const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
        const double ref = 20 * std::log10(0.25);
        const double lo = ToneDb(y, 0, 100, s0, s1) - ref, hi = ToneDb(y, 0, 8000, s0, s1) - ref, in = ToneDb(y, 0, 1000, s0, s1) - ref;
        std::snprintf(buf, sizeof buf, "1 kHz %+.2f dB, 100 Hz %+.1f dB, 8 kHz %+.1f dB", in, lo, hi);
        t.check(std::abs(in) < 0.3 && lo < -80 && hi < -80, "mute silences outside the band", buf);
    }
    // 3b. Switched on the way the UI does it (no snap) while playing, then a seek BACK to before the
    //     switch-on point, and a loop jump back: the earlier passage must be isolated too, not held dry
    //     until playback reaches the switch-on point again (beta report).
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 4), [&](int64_t i, float& l, float& r) {
            l = r = float(0.25 * (std::sin(2 * kPi * 1000 * i / sr) + std::sin(2 * kPi * 8000 * i / sr)));
        });
        const double ref = 20 * std::log10(0.25);
        auto read = [&](IsolateFilter& f, BufferSource& src, std::vector<float>& y, int64_t from, int64_t to) {
            for (int64_t pos = from; pos < to;) {
                const size_t n = size_t(std::min<int64_t>(441, to - pos));
                pos += int64_t(f.read(src, pos, y.data() + pos * 2, n));
            }
        };
        for (const char* how : {"seek back", "loop jump back"}) {
            IsolateFilter f;
            Params p;
            p.on = false;
            p.lowHz = 500;
            p.highHz = 2000;
            p.amountDb = -40;
            f.setParams(p);
            BufferSource src(a);
            std::vector<float> y(a->samples.size());
            const int64_t onAt = int64_t(sr * 3);                  // the solo has passed: switch on at 3.0 s
            read(f, src, y, 0, onAt);
            p.on = true;
            f.setParams(p);                                        // no snap(): like the panel's switch
            read(f, src, y, onAt, onAt + int64_t(sr * 0.25));
            const int64_t back = std::strcmp(how, "seek back") == 0 ? int64_t(sr * 0.5) : int64_t(sr * 1.0);
            read(f, src, y, back, back + int64_t(sr * 0.75));      // played again from before the switch-on point
            const int64_t m0 = back + int64_t(sr * 0.25), m1 = back + int64_t(sr * 0.75);   // after the glide
            const double in = ToneDb(y, 0, 1000, m0, m1) - ref, out = ToneDb(y, 0, 8000, m0, m1) - ref;
            std::snprintf(buf, sizeof buf, "%s to %.1f s after switching on at 3.0 s: 1 kHz %+.2f dB, 8 kHz %+.1f dB",
                          how, double(back) / sr, in, out);
            t.check(std::abs(in) < 0.5 && out < -30.0, "isolates audio before the switch-on point after going back", buf);
        }
    }
    // 4. Stereo window: a right-panned tone kept, a left-panned tone in the same band turned down.
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) {
            l = float(0.3 * std::sin(2 * kPi * 1000 * i / sr));
            r = float(0.3 * std::sin(2 * kPi * 1500 * i / sr));
        });
        IsolateFilter f;
        Params p;
        p.on = true;
        p.lowHz = 500;
        p.highHz = 3000;
        p.amountDb = -40;
        p.panOn = true;
        p.panLo = 0.3;
        p.panHi = 1.0;
        f.setParams(p);
        f.snap();
        auto y = RunFilter(f, a);
        const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
        const double ref = 20 * std::log10(0.3);
        const double right = ToneDb(y, 1, 1500, s0, s1) - ref, left = ToneDb(y, 0, 1000, s0, s1) - ref;
        std::snprintf(buf, sizeof buf, "window R 30%%..R 100%%: right tone %+.2f dB, left tone %+.1f dB", right, left);
        t.check(std::abs(right) < 0.5 && left < -35, "stereo window keeps its side only", buf);
    }
    // 4b. Round 10: "Guitar from its stem" (stemMask): every bin keeps the stem's share of it. Two guitars (700 Hz on the left,
    //     2 kHz on the right) over a 300 Hz part in the middle; the stem is the two guitars. The whole band keeps both guitars
    //     and turns the other part down; a box over the left side (by the STEM's stereo position) keeps just the left guitar.
    {
        auto g1 = [&](int64_t i) { return 0.3 * std::sin(2 * kPi * 700 * i / sr); };
        auto g2 = [&](int64_t i) { return 0.3 * std::sin(2 * kPi * 2000 * i / sr); };
        auto o = [&](int64_t i) { return 0.3 * std::sin(2 * kPi * 300 * i / sr); };
        AudioDataPtr mix = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) { l = float(g1(i) + o(i)); r = float(g2(i) + o(i)); });
        AudioDataPtr stem = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) { l = float(g1(i)); r = float(g2(i)); });
        const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
        const double ref = 20 * std::log10(0.3);
        IsolateFilter f;
        Params p;
        p.on = true;
        p.lowHz = kMinHz;
        p.highHz = kMaxHz;
        p.amountDb = -40;
        p.stemMask = true;
        f.setGuitarStem(stem, 0);
        f.setParams(p);
        f.snap();
        auto y = RunFilter(f, mix);
        const double a1 = ToneDb(y, 0, 700, s0, s1) - ref, a2 = ToneDb(y, 1, 2000, s0, s1) - ref, ao = ToneDb(y, 0, 300, s0, s1) - ref;
        IsolateFilter f2;
        p.panOn = true;
        p.panLo = -1.0;
        p.panHi = -0.4;
        f2.setGuitarStem(stem, 0);
        f2.setParams(p);
        f2.snap();
        auto y2 = RunFilter(f2, mix);
        const double b1 = ToneDb(y2, 0, 700, s0, s1) - ref, b2 = ToneDb(y2, 1, 2000, s0, s1) - ref, bo = ToneDb(y2, 0, 300, s0, s1) - ref;
        // the same through ApplyMaskOffline (what --isolate-apply measures with): the mix pushed through itself
        auto y3 = ApplyMaskOffline(p, mix, mix, nullptr, stem, 0);
        double d3 = 0;
        for (size_t i = size_t(s0) * 2; i < size_t(s1) * 2 && i < y3.size(); ++i) d3 = std::max(d3, double(std::abs(y3[i] - y2[i])));
        std::snprintf(buf, sizeof buf, "whole band: guitars %+.2f / %+.2f dB, other part %+.1f dB; box L 100%%..L 40%%: left guitar %+.2f, right guitar %+.1f, "
                      "other %+.1f dB; offline apply differs by %.2g", a1, a2, ao, b1, b2, bo, d3);
        t.check(std::abs(a1) < 0.5 && std::abs(a2) < 0.5 && ao < -30 && std::abs(b1) < 0.5 && b2 < -30 && bo < -30 && d3 < 1e-5,
                "guitar from its stem: keeps the stem's part, the box narrows it by the stem's stereo position", buf);
    }
    // 5. No clicks: a 440 Hz sine while the handles jump, the rest level changes and Isolate toggles
    //    on/off every 0.25 s (441-frame reads, as the render thread does). A step or click shows up in
    //    the second difference; a smooth gain change does not.
    {
        const double amp = 0.5, hz = 440;
        AudioDataPtr a = MakeAudio(int64_t(sr * 6), [&](int64_t i, float& l, float& r) { l = r = float(amp * std::sin(2 * kPi * hz * i / sr)); });
        IsolateFilter f;
        BufferSource src(a);
        std::vector<float> y(a->samples.size());
        Params p;
        int step = 0;
        for (int64_t pos = 0; pos < a->frames(); pos += 441) {
            if (pos % int64_t(sr / 4) < 441) {
                ++step;
                p.on = step % 5 != 4;
                const bool inBand = step % 2 == 0;
                p.lowHz = inBand ? 200 : 1000;
                p.highHz = inBand ? 1000 : 4000;
                p.amountDb = step % 3 == 0 ? -60 : -30;
                p.mute = step % 7 == 6;
                f.setParams(p);
            }
            const size_t n = size_t(std::min<int64_t>(441, a->frames() - pos));
            f.read(src, pos, y.data() + pos * 2, n);
        }
        double d2max = 0;
        for (int64_t i = 2; i < a->frames(); ++i)
            for (int ch = 0; ch < 2; ++ch)
                d2max = std::max(d2max, double(std::abs(y[size_t(2 * i + ch)] - 2 * y[size_t(2 * (i - 1) + ch)] + y[size_t(2 * (i - 2) + ch)])));
        const double sineD2 = amp * std::pow(2 * kPi * hz / sr, 2);
        std::snprintf(buf, sizeof buf, "max 2nd difference %.5f (pure sine %.5f; a click would be > %.4f)", d2max, sineD2, 2 * sineD2);
        t.check(d2max < 1.5 * sineD2, "no clicks or zipper noise while the handles move and Isolate toggles", buf);
    }

    // 6. Fit to the solo, from a known guitar part (the "guitar stem" path, no network): a lead playing
    //    A4 / C5 / E5 (harmonic tones, 8 partials) over a band (bass 55-110 Hz, a pad 200-500 Hz, noise
    //    from 3 kHz up). The fit must put the handles where the guitar outweighs the rest, its estimate
    //    must match the mask measured on the parts, and it must list the notes it heard.
    {
        const int64_t n = int64_t(sr * 8);
        std::mt19937 rng(11);
        std::normal_distribution<double> nd(0.0, 1.0);
        std::vector<float> hiss(static_cast<size_t>(n));
        double hp = 0, prev = 0;
        for (int64_t i = 0; i < n; ++i) { const double x = nd(rng); hp = 0.6 * (hp + x - prev); prev = x; hiss[size_t(i)] = float(0.05 * hp); }
        const double notesHz[3] = {440.0, 523.25, 659.26};
        auto lead = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            const double f0 = notesHz[(i / int64_t(sr / 2)) % 3];
            double v = 0;
            for (int k = 1; k <= 8; ++k) v += std::sin(2 * kPi * f0 * k * i / sr) / k;
            l = r = float(0.12 * v);
        });
        auto rest = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            double v = 0.3 * std::sin(2 * kPi * 55 * i / sr) + 0.2 * std::sin(2 * kPi * 110 * i / sr);
            for (double f : {220.0, 277.0, 330.0, 415.0}) v += 0.08 * std::sin(2 * kPi * f * i / sr + f);
            l = float(v + hiss[size_t(i)]);
            r = float(v - hiss[size_t(i)]);
        });
        auto mix = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            l = lead->samples[size_t(2 * i)] + rest->samples[size_t(2 * i)];
            r = lead->samples[size_t(2 * i + 1)] + rest->samples[size_t(2 * i + 1)];
        });
        FitRequest rq;
        rq.mix = mix;
        rq.a = 0;
        rq.b = n;
        rq.guitar = lead;
        rq.params = Params{};
        std::atomic<double> prog{0};
        std::atomic<bool> cancel{false};
        const FitResult r = RunFit(rq, prog, cancel, [](const std::string&) {});
        // measured: the fitted mask applied to the two parts
        Params q;
        q.lowHz = r.lowHz;
        q.highHz = r.highHz;
        auto gOut = ApplyMaskOffline(q, mix, lead), rOut = ApplyMaskOffline(q, mix, rest);
        auto energy = [&](const std::vector<float>& v, const AudioDataPtr& a) {
            double e = 0;
            const float* x = a ? a->samples.data() : v.data();
            for (int64_t i = int64_t(sr); i < n - int64_t(sr); ++i) e += double(x[2 * i]) * x[2 * i] + double(x[2 * i + 1]) * x[2 * i + 1];
            return e;
        };
        const double grrIn = 10 * std::log10(energy({}, lead) / energy({}, rest));
        const double grrOut = 10 * std::log10(energy(gOut, nullptr) / energy(rOut, nullptr));
        std::vector<int> in, over;
        NotesInBand(r.notes, 400, 700, in, over);
        std::string ns;
        for (const auto& x : r.notes) ns += NoteLabel(x.midi) + " ";
        std::snprintf(buf, sizeof buf, "band %.0f-%.0f Hz (%s), estimated %+.1f dB, measured %+.1f dB; notes heard: %s", r.lowHz, r.highHz,
                      r.source.c_str(), r.estGainDb, grrOut - grrIn, ns.c_str());
        bool notesOk = std::find(in.begin(), in.end(), 69) != in.end() && std::find(in.begin(), in.end(), 72) != in.end() &&
                       std::find(in.begin(), in.end(), 76) != in.end();
        for (const auto& x : r.notes) notesOk &= x.midi == 69 || x.midi == 72 || x.midi == 76;
        t.check(r.ok && r.source == "guitar stem" && grrOut - grrIn > 15.0 && std::abs((grrOut - grrIn) - r.estGainDb) < 1.5 && r.lowHz > 300 &&
                    r.highHz < 4000,
                "Fit to the solo: handles where the guitar outweighs the rest, estimate = measured", buf);
        t.check(notesOk, "Fit lists the loop's notes (A4 C5 E5, no octave errors)", buf);
        // handles are on the note grid
        const double cl = std::abs(MidiOf(r.lowHz) - std::round(MidiOf(r.lowHz))), ch = std::abs(MidiOf(r.highHz) - std::round(MidiOf(r.highHz)));
        t.check(cl < 1e-6 && ch < 1e-6, "Fit puts both handles on notes");
    }
    // 7. Fuller tone: a tone half an octave below the band comes up from the rest level (-40 dB) to the
    //    skirt (-24 dB, plus the rest: -22.8 dB);
    //    inside the band nothing changes.
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) {
            l = r = float(0.25 * (std::sin(2 * kPi * 707 * i / sr) + std::sin(2 * kPi * 1400 * i / sr)));
        });
        double below[2], inside[2];
        for (int fu = 0; fu < 2; ++fu) {
            IsolateFilter f;
            Params p;
            p.on = true;
            p.lowHz = 1000;
            p.highHz = 2000;
            p.amountDb = -40;
            p.fuller = fu != 0;
            f.setParams(p);
            f.snap();
            auto y = RunFilter(f, a);
            const double ref = 20 * std::log10(0.25);
            below[fu] = ToneDb(y, 0, 707, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
            inside[fu] = ToneDb(y, 0, 1400, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
        }
        std::snprintf(buf, sizeof buf, "707 Hz (half an octave below 1-2 kHz): %+.1f dB -> %+.1f dB; 1.4 kHz %+.2f -> %+.2f dB", below[0], below[1], inside[0], inside[1]);
        t.check(below[0] < -38 && below[1] > -24.5 && below[1] < -21.5 && std::abs(inside[1]) < 0.3 && std::abs(inside[0]) < 0.3,
                "Fuller tone keeps the octave either side of the band at -24 dB", buf);
    }

    // 7b. Keep harmonics: kept note A3 (220 Hz), band 400-500 Hz holds its 2nd harmonic. Its 3rd
    //     harmonic (660 Hz, outside the band) comes up from -40 dB to about -18 dB; a 600 Hz tone that is
    //     no harmonic of it stays at -40 dB; inside the band nothing changes.
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) {
            l = r = float(0.2 * (std::sin(2 * kPi * 660 * i / sr) + std::sin(2 * kPi * 600 * i / sr) + std::sin(2 * kPi * 440 * i / sr)));
        });
        double h3[2], other[2], in[2];
        for (int on = 0; on < 2; ++on) {
            IsolateFilter f;
            Params p;
            p.on = true;
            p.lowHz = 400;
            p.highHz = 500;
            p.amountDb = -40;
            p.harmonics = on != 0;
            p.harmNotes = KeptNotes({{57, 0.5}}, p.lowHz, p.highHz);
            f.setParams(p);
            f.snap();
            auto y = RunFilter(f, a);
            const double ref = 20 * std::log10(0.2);
            h3[on] = ToneDb(y, 0, 660, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
            other[on] = ToneDb(y, 0, 600, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
            in[on] = ToneDb(y, 0, 440, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
        }
        std::snprintf(buf, sizeof buf, "660 Hz (3rd harmonic of A3): %+.1f -> %+.1f dB; 600 Hz: %+.1f -> %+.1f dB; 440 Hz in the band %+.2f -> %+.2f dB",
                      h3[0], h3[1], other[0], other[1], in[0], in[1]);
        t.check(h3[0] < -35 && h3[1] > -20 && h3[1] < -15 && other[1] < -35 && std::abs(in[1]) < 0.3,
                "Keep harmonics keeps the kept notes' other harmonics at -18 dB, nothing else", buf);
        // 7b'. Following the guitar (a fit from the mix alone hands its share per cell to the filter): the
        //      same 660 Hz partial comes up only while the grid says guitar there (share 1 in the first
        //      second, 0 in the second), and the switch between the two glides (no step).
        {
            auto g = std::make_shared<HarmShareGrid>();
            g->start = 0;
            g->frames = int(2 * sr / g->hop);
            g->bins = 600;
            g->share.assign(size_t(g->frames) * g->bins, 0.f);
            for (int fr = 0; fr < g->frames; ++fr)
                if ((fr * g->hop + g->window / 2) < sr) std::fill_n(g->share.begin() + std::ptrdiff_t(size_t(fr) * g->bins), g->bins, 1.f);
            g->mean.assign(size_t(g->bins), 0.5f);
            IsolateFilter f;
            Params p;
            p.on = true;
            p.lowHz = 400;
            p.highHz = 500;
            p.amountDb = -40;
            p.harmonics = true;
            p.harmNotes = KeptNotes({{57, 0.5}}, p.lowHz, p.highHz);
            f.setParams(p);
            f.setHarmShare(g);
            f.snap();
            auto y = RunFilter(f, a);
            const double ref = 20 * std::log10(0.2);
            const double on1 = ToneDb(y, 0, 660, int64_t(sr * 0.2), int64_t(sr * 0.8)) - ref;
            const double off1 = ToneDb(y, 0, 660, int64_t(sr * 1.2), int64_t(sr * 1.8)) - ref;
            const double in1 = ToneDb(y, 0, 440, int64_t(sr * 1.2), int64_t(sr * 1.8)) - ref;
            std::snprintf(buf, sizeof buf, "660 Hz while the share says guitar %+.1f dB, while it says not %+.1f dB; 440 Hz in the band %+.2f dB",
                          on1, off1, in1);
            t.check(on1 > -20 && on1 < -15 && off1 < -35 && std::abs(in1) < 0.3 && f.hasHarmShare(),
                    "Keep harmonics follows the guitar: a kept partial only where and while the fit's share says guitar", buf);
        }
    }
    // 7c. Note range and the spectrum-only first guess.
    {
        double lo = 0, hi = 0;
        const bool ok = LeadLineRange({{64, 0.3}, {69, 0.2}, {76, 0.1}, {40, 0.02}}, lo, hi);
        std::snprintf(buf, sizeof buf, "notes E4 A4 E5 (+ a rare E2): %.1f-%.1f Hz", lo, hi);
        t.check(ok && std::abs(lo - NoteHz(64)) < 0.01 && std::abs(hi - NoteHz(76)) < 0.01, "Note range spans the loop's common notes", buf);
        // a panned part (A4 harmonics, hard left) over a centered one (bass + pad): the guess keeps the panned part
        const int64_t n = int64_t(sr * 6);
        auto mix = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            double g = 0;
            for (int k = 1; k <= 6; ++k) g += std::sin(2 * kPi * 440 * k * i / sr) / k;
            const double c = 0.3 * std::sin(2 * kPi * 82.4 * i / sr) + 0.15 * std::sin(2 * kPi * 196 * i / sr) + 0.1 * std::sin(2 * kPi * 330 * i / sr);
            l = float(0.1 * g + c);
            r = float(c);
        });
        const FitResult r = FitFromStereoProxy(*mix, 0, n, Params{});
        std::snprintf(buf, sizeof buf, "band %.0f-%.0f Hz", r.lowHz, r.highHz);
        t.check(r.ok && r.lowHz > 350 && r.highHz < 4000, "Spectrum-only guess finds the panned part (A4 and its partials to 2.6 kHz)", buf);
        // a double-tracked part (two takes of D5 + partials, one per side, slightly detuned) over a louder
        // centered voice + bass: equal level on both sides, only the coherence tells them apart
        auto dbl = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            double g1 = 0, g2 = 0;
            for (int k = 1; k <= 5; ++k) {
                g1 += std::sin(2 * kPi * 587.3 * k * i / sr) / k;
                g2 += std::sin(2 * kPi * 589.1 * k * i / sr + 1.3 * k) / k;
            }
            const double c = 0.3 * std::sin(2 * kPi * 82.4 * i / sr) + 0.2 * std::sin(2 * kPi * 220 * i / sr) + 0.1 * std::sin(2 * kPi * 3700 * i / sr);
            l = float(0.08 * g1 + c);
            r = float(0.08 * g2 + c);
        });
        const FitResult r2 = FitFromStereoProxy(*dbl, 0, n, Params{});
        std::snprintf(buf, sizeof buf, "band %.0f-%.0f Hz", r2.lowHz, r2.highHz);
        t.check(r2.ok && r2.lowHz > 400 && r2.highHz < 3600,
                "Spectrum-only guess finds a double-tracked part by its stereo coherence (the D5 takes' partials, not the centered parts)", buf);
    }

    // 7d. The learned guitar share (Fit to the solo without a model): the compiled-in trees give the
    // values the training script's model gives (share_export.py), and a 13 s loop is analyzed quickly.
    {
        const double worst = ShareTreesSelfCheck();
        std::snprintf(buf, sizeof buf, "largest difference to the training script's model %.6f on 4 cells", worst);
        t.check(worst < 1e-4, "Learned guitar share: the compiled-in trees match the trained model", buf);
        const int64_t n = int64_t(sr * 13);
        std::mt19937 rng(7);
        std::normal_distribution<float> nd(0.f, 0.05f);
        auto mix = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            double g = 0;
            for (int k = 1; k <= 6; ++k) g += std::sin(2 * kPi * 196 * k * i / sr) / k;
            l = float(0.1 * g) + nd(rng);
            r = float(0.08 * g) + nd(rng);
        });
        ShareMap m;
        const auto t0 = std::chrono::steady_clock::now();
        const bool ok = EstimateGuitarShare(*mix, 0, n, m);
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        bool inRange = ok && !m.share.empty();
        for (float v : m.share) inRange = inRange && v >= 0.f && v <= 1.f;
        std::snprintf(buf, sizeof buf, "13 s: %d frames in %.2f s", m.frames, sec);
        t.check(inRange && m.frames == int((n - kShareN) / kShareHop + 1) && sec < 2.0, "Learned guitar share of a 13 s loop: shares 0..1, under 2 s", buf);
    }


    // 9. Round 7: the solo map, the region (band x stereo window), Hear what's removed, the pickup timing.
    {
        // a part panned 70 % left (A4 and its partials) over a centered 200 Hz tone: the map puts it in the left
        // rows at its frequencies, and with its stem the highlight says guitar there and not at 200 Hz
        const int64_t n = SecondsToFrames(6.0);
        auto part = [](int64_t i) {
            double v = 0;
            for (int k = 1; k <= 4; ++k) v += 0.12 / k * std::sin(2 * 3.14159265358979 * 440.0 * k * double(i) / kEngineSampleRate);
            return v;
        };
        const double gl = std::cos(0.15 * 3.14159265358979), gr = std::sin(0.15 * 3.14159265358979);   // ~70 % left
        AudioDataPtr gtr = MakeAudio(n, [&](int64_t i, float& l, float& r) { l = float(part(i) * gl); r = float(part(i) * gr); });
        AudioDataPtr mix = MakeAudio(n, [&](int64_t i, float& l, float& r) {
            const double o = 0.3 * std::sin(2 * 3.14159265358979 * 200.0 * double(i) / kEngineSampleRate);
            l = float(part(i) * gl + o);
            r = float(part(i) * gr + o);
        });
        MapRequest q;
        q.mix = mix;
        q.a = 0;
        q.b = n;
        q.guitar = gtr;
        SoloMap m;
        const bool ok = BuildSoloMap(q, m);
        auto at = [&](const std::vector<float>& v, double hz, double pan) {
            const int c = std::clamp(int(std::floor(m.colOf(hz))), 0, m.cols - 1), r = std::clamp(int(std::floor(SoloMap::rowOf(pan, m.rows))), 0, m.rows - 1);
            return v.empty() ? -1.f : v[size_t(m.cell(r, c))];
        };
        // the row holding most of the 440 Hz column's energy, as a stereo position
        int best = 0;
        const int c440 = int(std::floor(m.colOf(440.0)));
        for (int r = 0; r < m.rows; ++r)
            if (ok && m.energy[size_t(m.cell(r, c440))] > m.energy[size_t(m.cell(best, c440))]) best = r;
        const double pan440 = SoloMap::rowPan(best + 0.5, m.rows), expect = (gr - gl) / (gr + gl);
        std::snprintf(buf, sizeof buf, "440 Hz sits at %s (the part is at %s), highlight there %.2f, at 200 Hz center %.2f; %d frames, %.3f s",
                      FormatPan(pan440).c_str(), FormatPan(expect).c_str(), at(m.highlight, 440.0, pan440), at(m.highlight, 200.0, 0.0), m.frames, m.seconds);
        t.check(ok && m.done && std::abs(pan440 - expect) < 0.1 && at(m.highlight, 440.0, pan440) > 0.9 && at(m.highlight, 200.0, 0.0) < 0.1,
                "solo map: a part panned left sits in the left rows at its notes; with its stem it is highlighted, the rest not", buf);
        // iteration 2: spot 1 is on the part (one of its partials, its side), the spots do not overlap, and the region
        // estimate of the whole map is 0 dB (nothing removed)
        {
            // iteration 6: 1 to kMapSpots spots (fewer when nothing else keeps the tone and isolates), and they stand
            // apart: kSpotGapSemis in frequency or kSpotGapPan in stereo position between any two
            bool apart = !m.spots.empty() && m.spots.size() <= size_t(kMapSpots);
            const double gq = std::exp2(kSpotGapSemis / 12.0) * 0.999;
            for (size_t i = 0; i < m.spots.size(); ++i)
                for (size_t j = i + 1; j < m.spots.size(); ++j) {
                    const MapSpot &x = m.spots[i], &y = m.spots[j];
                    const bool f = x.lowHz >= y.highHz * gq || y.lowHz >= x.highHz * gq;
                    const bool pp = x.panLo >= y.panHi + kSpotGapPan - 1e-6 || y.panLo >= x.panHi + kSpotGapPan - 1e-6;
                    apart = apart && (f || pp) && (j == 0 || y.selGainDb >= kSpotMinGainDb - 1e-6) && y.selKeepDb >= std::max(kSpotMinKeepDb, kSpotMinKeep23Db) - 1e-6;
                }
            bool onPart = false;
            if (!m.spots.empty()) {
                const MapSpot& s1 = m.spots[0];
                for (int k = 1; k <= 4; ++k) onPart = onPart || (s1.lowHz <= 440.0 * k && 440.0 * k <= s1.highHz);
                onPart = onPart && s1.panLo <= expect && expect <= s1.panHi && s1.gainDb > 10.0;
            }
            double whole = 99, keepWhole = 99;
            const bool est = EstimateRegionGain(m, 20.0, 20000.0, -1.0, 1.0, whole, &keepWhole);
            std::snprintf(buf, sizeof buf, "spot 1 %s - %s %s .. %s est %+.1f dB; %zu spots, apart %d; whole map %+.3f dB (kept %.3f dB); search %.3f s",
                          m.spots.empty() ? "-" : FormatHz(m.spots[0].lowHz).c_str(), m.spots.empty() ? "-" : FormatHz(m.spots[0].highHz).c_str(),
                          m.spots.empty() ? "-" : FormatPan(m.spots[0].panLo).c_str(), m.spots.empty() ? "-" : FormatPan(m.spots[0].panHi).c_str(),
                          m.spots.empty() ? 0.0 : m.spots[0].gainDb, m.spots.size(), int(apart), whole, keepWhole, m.spotSeconds);
            t.check(onPart && apart && est && std::abs(whole) < 1e-6 && std::abs(keepWhole) < 1e-3 && m.spotSeconds < 0.25,
                    "solo map spots: spot 1 sits on the part (its notes, its side), the spots stand apart and keep the tone, the whole map estimates 0 dB", buf);
        }
        // without a stem: the built-in learned share (no model), values 0..1, ready under 1 s for 6 s
        q.guitar = nullptr;
        SoloMap m2;
        const bool ok2 = BuildSoloMap(q, m2);
        bool inRange = ok2 && m2.highlight.size() == size_t(m2.cols) * m2.rows && m2.readyHighlight.size() == m2.highlight.size();
        for (float v : m2.highlight) inRange = inRange && v >= 0.f && v <= 1.f;
        std::snprintf(buf, sizeof buf, "source %s, energy %.3f s, first highlight %.3f s, finished %.3f s", m2.source.c_str(), m2.firstSeconds, m2.readySeconds, m2.seconds);
        t.check(inRange && m2.source == "learned share" && m2.readySeconds < 1.0, "solo map without a model: the built-in guitar share, shown progressively", buf);
        // iteration 3: the displayed highlight is the share stretched per loop (the median visible cell half amber),
        // in the share's order; with the stem it is the share itself
        {
            std::vector<std::pair<float, float>> v;
            for (size_t i = 0; i < m2.energy.size(); ++i)
                if (10.0 * std::log10(std::max(1e-30, double(m2.energy[i]))) >= m2.maxDb - kMapVisibleDb) v.emplace_back(m2.guitarFrac[i], m2.highlight[i]);
            std::sort(v.begin(), v.end());
            bool order = !v.empty();
            for (size_t i = 1; i < v.size(); ++i) order = order && (v[i].first > v[i - 1].first ? v[i].second > v[i - 1].second : v[i].second == v[i - 1].second);
            const auto med = v.empty() ? std::pair<float, float>{0.f, 0.f} : v[(v.size() - 1) / 2 + ((v.size() - 1) % 2 ? 1 : 0)];
            const bool midOk = med.first < 0.12f || med.first > 0.8f || std::abs(med.second - 0.375f) < 0.01f;
            bool stemSame = m.highlight == m.guitarFrac;
            std::snprintf(buf, sizeof buf, "%zu visible cells, median share %.3f -> %.3f; order kept %d; with the stem as is %d",
                          v.size(), med.first, med.second, int(order), int(stemSame));
            t.check(order && midOk && stemSame, "solo map: the no-model highlight stretched per loop (median half amber), the share's order kept", buf);
        }
    }
    {
        // the whole stereo width = no stereo window, bit for bit; a narrower region keeps its side only
        const int64_t n = SecondsToFrames(1.5);
        std::mt19937 rng(7);
        std::normal_distribution<float> nd(0.f, 0.1f);
        AudioDataPtr a = MakeAudio(n, [&](int64_t, float& l, float& r) { l = nd(rng); r = nd(rng); });
        Params p;
        p.on = true;
        p.lowHz = 400;
        p.highHz = 2500;
        IsolateFilter f1, f2;
        f1.setParams(p);
        f1.snap();
        Params pw = p;
        pw.panOn = true;
        pw.panLo = -1.0;
        pw.panHi = 1.0;
        f2.setParams(pw);
        f2.snap();
        const std::vector<float> y1 = RunFilter(f1, a), y2 = RunFilter(f2, a);
        const bool same = y1.size() == y2.size() && std::memcmp(y1.data(), y2.data(), y1.size() * sizeof(float)) == 0;
        t.check(same, "region of the whole stereo width renders exactly like the band alone (bit for bit)");
    }
    {
        // Hear what's removed: the region turned down by the rest level, everything outside it at full level
        const int64_t n = SecondsToFrames(2.0);
        AudioDataPtr a = MakeAudio(n, [](int64_t i, float& l, float& r) {
            const double t0 = double(i) / kEngineSampleRate;
            l = r = float(0.2 * std::sin(2 * 3.14159265358979 * 1000.0 * t0) + 0.2 * std::sin(2 * 3.14159265358979 * 8000.0 * t0));
        });
        Params p;
        p.on = true;
        p.lowHz = 500;
        p.highHz = 2000;
        p.removed = true;
        IsolateFilter f;
        f.setParams(p);
        f.snap();
        const std::vector<float> y = RunFilter(f, a);
        const double in = ToneDb(y, 0, 1000, n / 4, 3 * n / 4) - ToneDb(a->samples, 0, 1000, n / 4, 3 * n / 4);
        const double out = ToneDb(y, 0, 8000, n / 4, 3 * n / 4) - ToneDb(a->samples, 0, 8000, n / 4, 3 * n / 4);
        const uint64_t seq = f.paramSeq();
        std::snprintf(buf, sizeof buf, "1 kHz (in the region) %.1f dB, 8 kHz (outside) %.2f dB", in, out);
        t.check(std::abs(in + 40.0) < 1.5 && std::abs(out) < 0.3, "Hear what's removed: the region down by the rest level, the rest at full level", buf);
        std::snprintf(buf, sizeof buf, "set %llu, picked up %llu, %.3f ms", (unsigned long long)seq, (unsigned long long)f.pickedSeq(), f.pickupMs());
        t.check(seq > 0 && f.pickedSeq() == seq, "the audio thread notes the newest setParams() it picked up", buf);
    }

    // 8. UI: drive the panel's real handlers.
    PracticePanel* pp = c.frame.practice();
    IsolatePanel* ip = pp ? pp->isolate() : nullptr;
    if (ip && c.app.track()) {
        const Params saved = ip->params();
        const bool wasShown = pp->isolateShown();
        pp->showIsolate(true);
        c.frame.Layout();
        pp->Layout();
        t.check(pp->isolateShown() && ip->isOn() && ip->filter().params().on, "Isolate solo opens the panel and switches it on");
        // Round 10 iteration 2: with the song's stems cached, opening Isolate plays the whole guitar from its stem; the
        // checks after this one are the mix-only guidance's, so they run as on a song without stems (setIgnoreStems)
        {   // the song's stems are identified (and loaded when cached) shortly after loading: wait for that first
            const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
            while ((ip->stemsPending() || !c.app.track()) && std::chrono::steady_clock::now() < until) {
                wxTheApp->Yield(true);
                wxMilliSleep(5);
                ip->refreshStems();
            }
            ip->tick();
            wxTheApp->Yield(true);
        }
        const bool hadStems = ip->stemAvailable();
        if (hadStems) {
            const Params& sp = ip->filter().params();
            std::snprintf(buf, sizeof buf, "stemMask %d, on %d, %.1f - %.1f Hz, stereo window %d, guiding %d", int(sp.stemMask), int(sp.on), sp.lowHz, sp.highHz,
                          int(sp.panOn), int(ip->guiding()));
            t.check(ip->stemState() && sp.stemMask && sp.on && sp.lowHz <= kMinHz + 0.5 && sp.highHz >= kMaxHz - 1.0 && !sp.panOn,
                    "with the song's stems: opening Isolate plays the whole guitar from its stem", buf);
            // Round 11 ("iso-trim"): the stem view has no numbered spots and nothing on screen names a guitar part; a drag
            // that starts on the full-width box's top edge never leaves a sliver (straight down: the edge stops where the box
            // still keeps kBorderMinKeepDb of the separated guitar; diagonal: a new box from there); Step back: the whole guitar.
            if (ip->stemState()) {
                ip->setView(IsolatePanel::View::Map);
                pp->Layout();
                wxTheApp->Yield(true);
                const SoloMap sm = ip->buildMapNow();
                ip->tick();
                ip->mapView()->Refresh(false);
                ip->mapView()->Update();
                wxTheApp->Yield(true);
                std::vector<wxString> shown = ip->mapView()->paintedTexts();
                for (const wxString& l : ip->guideLines()) shown.push_back(l);
                std::string flagged;
                for (const wxString& s : shown) {
                    const wxString l = s.Lower();
                    for (const char* w : {"two guitars", "lead", "rhythm", "likely", "loudest part", "main part"})
                        if (l.Contains(w)) flagged += std::string(flagged.empty() ? "" : "; ") + s.utf8_string();
                }
                std::snprintf(buf, sizeof buf, "stem view %d, %zu spots, %zu texts; flagged: %s", int(sm.stemView), sm.spots.size(), shown.size(),
                              flagged.empty() ? "none" : flagged.substr(0, 200).c_str());
                t.check(sm.stemView && sm.spots.empty() && flagged.empty() && !shown.empty(),
                        "with the stems: no numbered spots, no words about which guitar or part", buf);
                // Round 11 iteration 2: every drag that starts in the L or R row (or on that edge) of the full-width box moves that
                // stereo edge only, straight or diagonal, and stops before the box keeps less than kBorderMinKeepDb of the
                // separated guitar; the share the readout gives is measured through the box's own mask (stemBoxKept).
                auto whole = [](const Params& q) { return q.stemMask && q.lowHz <= kMinHz + 0.5 && q.highHz >= kMaxHz - 1.0 && !q.panOn; };
                struct BD { const char* name; double h0, p0, h1, p1; };
                const BD drags[] = {{"top edge straight down", 1000.0, -1.0, 1000.0, 0.98}, {"top edge diagonal", 300.0, -1.0, 3000.0, 0.5},
                                    {"L row to 1 kHz at -0.2", 600.0, -0.96, 1000.0, -0.2}, {"bottom edge diagonal", 200.0, 1.0, 3000.0, -0.3},
                                    {"R row to the L row", 250.0, 0.96, 4000.0, -0.96}};
                bool allOk = true;
                std::string what;
                for (const BD& d : drags) {
                    ip->simulateMapDrag(d.h0, d.p0, d.h1, d.p1, 12, true);
                    ip->filter().snap();
                    const Params q = ip->params();
                    double kept = -200.0;
                    const bool m = ip->stemBoxKept(kept, true);
                    const bool top = d.p0 < 0;
                    const bool edgeOnly = q.lowHz <= kMinHz + 0.5 && q.highHz >= kMaxHz - 1.0 && (top ? (!q.panOn || q.panHi >= 0.999) : (!q.panOn || q.panLo <= -0.999));
                    ip->sendMapKey(WXK_BACK, false, false);
                    const bool back = whole(ip->params());
                    const bool ok = m && kept >= -12.0 && edgeOnly && back;
                    allOk = allOk && ok;
                    char one[200];
                    std::snprintf(one, sizeof one, "%s%s: stereo %.2f..%.2f keeps %.1f dB, edge only %d, back whole %d", what.empty() ? "" : "; ", d.name,
                                  q.panOn ? q.panLo : -1.0, q.panOn ? q.panHi : 1.0, kept, int(edgeOnly), int(back));
                    what += one;
                }
                t.check(allOk, "with the stems: a drag from the full-width box's L / R row or edge moves that stereo edge only and keeps the guitar; "
                               "Step back returns to the whole guitar", what.substr(0, 900));
                // a box that starts at the border is drawn from its other corner: from inside the map to the L row
                ip->simulateMapDrag(1400.0, -0.1, 200.0, -1.0, 12, true);
                ip->filter().snap();
                const Params d3 = ip->params();
                double k3 = -200.0;
                const bool m3 = ip->stemBoxKept(k3, true);
                ip->mapView()->Refresh(false);
                ip->mapView()->Update();
                bool shownPct = false;
                for (const wxString& s3 : ip->mapView()->paintedTexts())
                    if (s3.Contains("of the separated guitar") && s3.Contains("%")) shownPct = true;
                ip->sendMapKey(WXK_BACK, false, false);
                std::snprintf(buf, sizeof buf, "%.0f - %.0f Hz, stereo %.2f..%.2f, measured keeps %.1f dB (%d), readout shows the share %d; back whole %d",
                              d3.lowHz, d3.highHz, d3.panOn ? d3.panLo : -1.0, d3.panOn ? d3.panHi : 1.0, k3, int(m3), int(shownPct), int(whole(ip->params())));
                t.check(d3.panOn && d3.panLo <= -0.999 && std::abs(d3.panHi + 0.1) < 0.03 && std::abs(d3.lowHz - 200.0) < 5.0 && std::abs(d3.highHz - 1400.0) < 20.0 &&
                            m3 && whole(ip->params()),
                        "with the stems: a box drawn towards the L row from inside the map is that box, its share measured; Step back: the whole guitar", buf);
            }
        }
        ip->setIgnoreStems(true);   // also when the stems are not cached: one that arrives late changes nothing below
        if (hadStems) t.check(!ip->stemAvailable() && !ip->filter().params().stemMask, "the rest of the UI checks run as without stems (the mix-only guidance)");
        // Integration (r5): with the panel open, the waveform keeps real lanes above the level strip at
        // 1280x720 (compact panel) and 1600x900, and the panel sits below the waveform panel (never over it).
        if (WaveformPanel* wave = pp->waveform()) {
            auto pump = [](int ms) {
                const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
                while (std::chrono::steady_clock::now() < until) {
                    wxTheApp->Yield(true);
                    wxMilliSleep(2);
                }
            };
            const wxSize was = c.frame.GetClientSize();
            for (const wxSize want : {wxSize(1280, 720), wxSize(1600, 900)}) {
                c.frame.SetClientSize(want);
                c.frame.Layout();
                pump(150);
                const wxRect wa = wave->waveArea();
                const wxRect wr = wave->GetRect(), ir = ip->GetRect();
                const bool small = want.y < 800;
                const int minLanes = wave->FromDIP(80);
                std::snprintf(buf, sizeof buf, "%dx%d: waveform area %dx%d (want >= %d px high), waveform panel y %d..%d, Isolate y %d..%d, compact %d, level slot %dx%d",
                              want.x, want.y, wa.width, wa.height, minLanes, wr.y, wr.GetBottom(), ir.y, ir.GetBottom(), int(ip->compact()),
                              wave->statusSlotRect().width, wave->statusSlotRect().height);
                t.check(wa.height >= minLanes && ir.y > wr.GetBottom() && ip->compact() == small && !wave->statusSlotRect().IsEmpty(),
                        "Isolate panel and Level control share the Practice column without covering the waveform", buf);
            }
            c.frame.SetClientSize(was);
            c.frame.Layout();
            pump(100);
        }
        // the spectrum's handles (the spectrum view: the map is the default view since round 7)
        ip->setView(IsolatePanel::View::Spectrum);
        pp->Layout();
        wxTheApp->Yield(true);
        ip->applyPreset("lead");
        const Params lp = ip->params();
        ip->simulateSpectrumDrag(lp.lowHz, 400.0);
        std::snprintf(buf, sizeof buf, "low handle dragged to %.0f Hz (want ~400), filter %.0f Hz", ip->params().lowHz, ip->filter().params().lowHz);
        t.check(std::abs(std::log2(ip->params().lowHz / 400.0)) < 0.05 && std::abs(ip->filter().params().lowHz - ip->params().lowHz) < 1e-6,
                "drag the Low handle", buf);
        const Params b0 = ip->params();
        const double mid = std::sqrt(b0.lowHz * b0.highHz);
        ip->simulateSpectrumDrag(mid, mid * 2.0);
        std::snprintf(buf, sizeof buf, "%.0f-%.0f Hz -> %.0f-%.0f Hz", b0.lowHz, b0.highHz, ip->params().lowHz, ip->params().highHz);
        t.check(std::abs(std::log2(ip->params().lowHz / (b0.lowHz * 2))) < 0.05 && std::abs(std::log2(ip->params().highHz / (b0.highHz * 2))) < 0.05,
                "drag the band moves both handles (an octave up)", buf);
        ip->highField()->SetValue("2.5k");
        ip->commitFields();
        std::snprintf(buf, sizeof buf, "typed 2.5k -> %.1f Hz", ip->params().highHz);
        t.check(std::abs(ip->params().highHz - 2500.0) < 1e-6, "type an exact High frequency", buf);
        ip->lowField()->SetValue("640 Hz");
        ip->commitFields();
        std::snprintf(buf, sizeof buf, "typed 640 Hz -> %.1f Hz", ip->params().lowHz);
        t.check(std::abs(ip->params().lowHz - 640.0) < 1e-6, "type an exact Low frequency", buf);
        auto click = [](wxWindow* w) {
            wxCommandEvent ev(wxEVT_BUTTON, w->GetId());
            ev.SetEventObject(w);
            w->ProcessWindowEvent(ev);
        };
        click(ip->presetChip(2));
        std::snprintf(buf, sizeof buf, "Bass chip -> %.0f-%.0f Hz", ip->params().lowHz, ip->params().highHz);
        t.check(ip->matchingPreset() == "bass", "preset chip sets the handles", buf);
        click(ip->muteChip());
        const bool muted = ip->params().mute && ip->filter().params().mute;
        click(ip->muteChip());
        t.check(muted && !ip->params().mute, "Mute toggles");
        ip->simulatePanDrag(-1.0, -0.2);
        std::snprintf(buf, sizeof buf, "pan window %s .. %s, on=%d", FormatPan(ip->params().panLo).c_str(), FormatPan(ip->params().panHi).c_str(),
                      int(ip->params().panOn));
        t.check(ip->params().panOn && std::abs(ip->params().panLo + 0.2) < 0.05 && ip->filter().params().panOn,
                "drag the stereo window (switches it on)", buf);
        ip->setOn(false);
        const bool offOk = !ip->filter().params().on;
        ip->setOn(true);
        t.check(offOk && ip->filter().params().on, "On switch: A/B against the untouched song");
        // Snap + arrow keys (the spectrum's key handler), fine steps, the band, the readouts.
        {
            const bool snapWas = ip->snap();
            ip->setSnap(true);
            Params p = ip->params();
            p.lowHz = 1000;
            p.highHz = 2000;
            ip->setParams(p, false);
            ip->selectHandle(1);
            ip->sendSpectrumKey(WXK_RIGHT, false, false);      // 2000 Hz (between B6 and C7) -> C7
            const double h1 = ip->params().highHz;
            ip->sendSpectrumKey(WXK_RIGHT, false, false);      // -> C#7
            const double h2 = ip->params().highHz;
            ip->sendSpectrumKey(WXK_LEFT, true, false);        // -5 cents
            const double h3 = ip->params().highHz;
            ip->sendSpectrumKey(WXK_LEFT, true, true);         // -1 cent
            const double h4 = ip->params().highHz;
            ip->sendSpectrumKey(WXK_RIGHT, false, false);      // snapped: back to C#7
            const double h5 = ip->params().highHz;
            ip->selectHandle(0);
            ip->sendSpectrumKey(WXK_LEFT, false, false);       // 1000 Hz (between B5 and C6) -> B5
            const double l1 = ip->params().lowHz;
            ip->sendSpectrumKey(WXK_UP, false, false);         // the band up a semitone: C6 .. D7
            const Params b = ip->params();
            std::snprintf(buf, sizeof buf, "high %.1f (C7 2093.0) -> %.1f (C#7 2217.5) -> %.2f (-5c) -> %.2f (-6c) -> %.1f; low %.1f (B5 987.8); band up %.1f-%.1f; %s",
                          h1, h2, h3, h4, h5, l1, b.lowHz, b.highHz, ip->bandSummary().c_str());
            const auto close = [](double a, double b) { return std::abs(1200 * std::log2(a / b)) < 0.01; };
            t.check(close(h1, NoteHz(96)) && close(h2, NoteHz(97)) && close(h3, NoteHz(96.95)) && close(h4, NoteHz(96.94)) && close(h5, NoteHz(97)) &&
                        close(l1, NoteHz(83)) && close(b.lowHz, NoteHz(84)) && close(b.highHz, NoteHz(98)) &&
                        ip->bandSummary() == "Band C6 to D7, 14 semitones" && ip->filter().params().highHz == b.highHz,
                    "Snap to notes: arrow keys move the selected handle a semitone (Shift 5 cents, Ctrl+Shift 1 cent), Up/Down the band", buf);
            // a drag with Snap lands on a note
            ip->simulateSpectrumDrag(b.highHz, 3000.0);
            std::snprintf(buf, sizeof buf, "high dragged to 3000 Hz -> %.1f Hz (%s)", ip->params().highHz, NoteName(ip->params().highHz).c_str());
            t.check(std::abs(MidiOf(ip->params().highHz) - std::round(MidiOf(ip->params().highHz))) < 1e-6, "Snap: a dragged handle lands on a note", buf);
            ip->setSnap(snapWas);
        }

        // Round 7: the solo map. A region drawn on the map, moved, its stereo edge nudged by keys, a spot listened to on its own.
        {
            const bool snapWas = ip->snap();
            ip->setSnap(true);
            ip->setView(IsolatePanel::View::Map);
            pp->Layout();
            wxTheApp->Yield(true);
            Params p = ip->params();
            p.lowHz = 250;
            p.highHz = 3150;
            p.panOn = false;
            ip->setParams(p, false);
            ip->simulateMapDrag(500.0, -0.8, 2000.0, -0.2, 6);    // inside a full-width band: draws a new region
            const Params r1 = ip->params();
            std::snprintf(buf, sizeof buf, "drawn %s - %s, %s .. %s, filter %s - %s %s .. %s", FormatHz(r1.lowHz).c_str(), FormatHz(r1.highHz).c_str(),
                          FormatPan(r1.panLo).c_str(), FormatPan(r1.panHi).c_str(), FormatHz(ip->filter().params().lowHz).c_str(),
                          FormatHz(ip->filter().params().highHz).c_str(), FormatPan(ip->filter().params().panLo).c_str(), FormatPan(ip->filter().params().panHi).c_str());
            const auto onNote = [](double hz) { return std::abs(MidiOf(hz) - std::round(MidiOf(hz))) < 1e-6; };
            t.check(r1.panOn && std::abs(std::log2(r1.lowHz / 500.0)) < 0.05 && std::abs(std::log2(r1.highHz / 2000.0)) < 0.05 && onNote(r1.lowHz) &&
                        onNote(r1.highHz) && std::abs(r1.panLo + 0.8) < 0.05 && std::abs(r1.panHi + 0.2) < 0.05 && ip->filter().params().panOn &&
                        ip->filter().params().lowHz == r1.lowHz && ip->filter().params().panHi == r1.panHi && ip->mapView()->lastDrag() == MapView::Drag::New,
                    "solo map: a region drawn on the map sets the band (snapped to notes) and the stereo window", buf);
            const double mhz = std::sqrt(r1.lowHz * r1.highHz), pm = 0.5 * (r1.panLo + r1.panHi);
            ip->simulateMapDrag(mhz, pm, mhz * 2.0, pm + 0.4, 4);   // inside a narrower region: moves it
            const Params r2 = ip->params();
            std::snprintf(buf, sizeof buf, "%s - %s %s .. %s", FormatHz(r2.lowHz).c_str(), FormatHz(r2.highHz).c_str(), FormatPan(r2.panLo).c_str(), FormatPan(r2.panHi).c_str());
            t.check(ip->mapView()->lastDrag() == MapView::Drag::Move && std::abs(std::log2(r2.lowHz / (r1.lowHz * 2))) < 0.02 &&
                        std::abs(std::log2(r2.highHz / (r1.highHz * 2))) < 0.02 && std::abs(r2.panLo - (r1.panLo + 0.4)) < 0.04 &&
                        std::abs((r2.panHi - r2.panLo) - (r1.panHi - r1.panLo)) < 1e-9,
                    "solo map: dragging inside the region moves it (band an octave up, stereo window 0.4 to the right)", buf);
            ip->selectEdge(3);
            ip->sendMapKey(WXK_DOWN, false, false);   // R-side edge 0.04 toward R
            const double e1 = ip->params().panHi;
            ip->sendMapKey(WXK_UP, true, false);      // Shift: 0.01 back
            const double e2 = ip->params().panHi;
            ip->sendMapKey(WXK_TAB, false, false);    // Tab: from the R-side edge to the Low edge
            const int selAfter = ip->selectedEdge();
            ip->sendMapKey(WXK_RIGHT, false, false);  // the Low edge a semitone up
            const double lo3 = ip->params().lowHz;
            std::snprintf(buf, sizeof buf, "R-side edge %.3f -> %.3f -> %.3f; Tab -> edge %d; low %.1f -> %.1f", r2.panHi, e1, e2, selAfter, r2.lowHz, lo3);
            t.check(std::abs(e1 - (r2.panHi + 0.04)) < 1.5e-3 && std::abs(e2 - (e1 - 0.01)) < 1e-6 && selAfter == 0 &&
                        std::abs(MidiOf(lo3) - (std::round(MidiOf(r2.lowHz)) + 1)) < 1e-6,
                    "solo map keys: Up/Down a stereo edge (0.04, Shift 0.01), Tab the next edge, Left/Right a semitone", buf);
            const Params before = ip->params();
            ip->mapView()->simulatePress(1000.0, 0.3, false, true);   // right button held: hear just that spot
            const Params ap = ip->filter().params();
            const bool aud = ip->spotListening() && ap.mute && ap.panOn && std::abs(ap.panLo - (ip->spotPan() - 0.12)) < 1e-9 && std::abs(ap.panHi - (ip->spotPan() + 0.12)) < 1e-9 && std::abs(ip->spotPan() - 0.3) < 0.02 &&
                             std::abs(12 * std::log2(ap.highHz / ap.lowHz) - 2.0) < 1e-6 && ip->params().lowHz == before.lowHz;
            ip->mapView()->simulateMove(1500.0, 0.3);
            const double moved = std::sqrt(ip->filter().params().lowHz * ip->filter().params().highHz);
            ip->mapView()->simulateRelease();
            AppContext::Get().engine().pause();
            const Params back = ip->filter().params();
            std::snprintf(buf, sizeof buf, "spot %s - %s %s .. %s muted around (%d), follows to %.0f Hz; after release %s - %s %s .. %s mute %d (was %s - %s %s .. %s mute %d)",
                          FormatHz(ap.lowHz).c_str(), FormatHz(ap.highHz).c_str(), FormatPan(ap.panLo).c_str(), FormatPan(ap.panHi).c_str(), int(aud), moved,
                          FormatHz(back.lowHz).c_str(), FormatHz(back.highHz).c_str(), FormatPan(back.panLo).c_str(), FormatPan(back.panHi).c_str(), int(back.mute),
                          FormatHz(before.lowHz).c_str(), FormatHz(before.highHz).c_str(), FormatPan(before.panLo).c_str(), FormatPan(before.panHi).c_str(), int(before.mute));
            t.check(aud && std::abs(std::log2(moved / 1500.0)) < 0.03 && !ip->spotListening() && back.lowHz == before.lowHz && back.panLo == before.panLo &&
                        back.mute == before.mute,
                    "solo map: holding the right button plays just that spot (following the pointer); releasing restores the region", buf);
            ip->setRemoved(true);
            const bool rem = ip->filter().params().removed;
            ip->setRemoved(false);
            t.check(rem && !ip->filter().params().removed && !ip->removed(), "Hear what's removed toggles (the filter follows)");
            // iteration 2: the numbered spots of the loaded song's map: key 1 and a click on the 2 make that spot the region
            {
                ip->setFitRangeOverride(SecondsToFrames(60.0), SecondsToFrames(73.0));
                const SoloMap sm = ip->buildMapNow();
                ip->setFitRangeOverride(-1, -1);
                bool ok1 = false, ok2 = false;
                // iteration 6: one to three spots (with the song's stems loaded this range can have just one): the click goes
                // to the last spot, on a fresh map (the guidance back) when that is spot 1 itself
                const size_t last = sm.spots.empty() ? 0 : sm.spots.size() - 1;
                if (!sm.spots.empty()) {
                    ip->sendMapKey('1', false, false);
                    const Params k1 = ip->params();
                    ok1 = k1.lowHz == sm.spots[0].lowHz && k1.highHz == sm.spots[0].highHz && k1.panOn == !(sm.spots[0].panLo <= -1 && sm.spots[0].panHi >= 1) &&
                          (!k1.panOn || (k1.panLo == sm.spots[0].panLo && k1.panHi == sm.spots[0].panHi)) && ip->filter().params().lowHz == k1.lowHz;
                    if (last == 0) {
                        Params d;
                        d.on = true;
                        ip->setParams(d, false);
                        ip->setGuiding(true);
                    }
                    // the numbers where the window has them now (the app repaints after key 1; iteration 7: the numbers then
                    // move clear of the new box's handles, so a click on the old place could hit a handle)
                    const wxSize cs6 = ip->mapView()->GetClientSize();
                    ip->mapView()->paintAt(wxSize(std::max(1, cs6.x), std::max(1, cs6.y)));
                    ok2 = ip->mapView()->simulateSpotClick(int(last));
                    const Params k2 = ip->params();
                    ok2 = ok2 && k2.lowHz == sm.spots[last].lowHz && k2.highHz == sm.spots[last].highHz && !ip->guiding();
                }
                std::snprintf(buf, sizeof buf, "%zu spots on 60-73 s; key 1 -> spot 1 %d, click on %zu -> spot %zu %d", sm.spots.size(), int(ok1), last + 1, last + 1, int(ok2));
                t.check(ok1 && ok2, "solo map: key 1 and a click on a spot's number make that spot the region", buf);
                // iteration 3: a drag that starts on a number draws a new region (the number does not take it)
                bool ok3 = false;
                if (!sm.spots.empty()) {
                    // a band clear of spot 1 (since iteration 6 a box drawn over a spot hides that spot's number)
                    if (sm.spots[0].lowHz > 400.0) ip->setRegion(60.0, 200.0, -1.0, 1.0);
                    else ip->setRegion(std::max(2500.0, sm.spots[0].highHz * 1.5), 9000.0, -1.0, 1.0);
                    const wxSize cs7 = ip->mapView()->GetClientSize();   // repainted, as the app does after the change
                    ip->mapView()->paintAt(wxSize(std::max(1, cs7.x), std::max(1, cs7.y)));
                    const bool ran = ip->mapView()->simulateSpotDrag(0, ip->mapView()->FromDIP(160), ip->mapView()->FromDIP(70));
                    const Params k3 = ip->params();
                    const bool isSpot = k3.lowHz == sm.spots[0].lowHz && k3.highHz == sm.spots[0].highHz;
                    ok3 = ran && ip->mapView()->lastDrag() == MapView::Drag::New && !isSpot && k3.panOn;
                    std::snprintf(buf, sizeof buf, "drag from the 1: last gesture %d, region %s - %s %s .. %s, is spot 1 %d", int(ip->mapView()->lastDrag()),
                                  FormatHz(k3.lowHz).c_str(), FormatHz(k3.highHz).c_str(), FormatPan(k3.panLo).c_str(), FormatPan(k3.panHi).c_str(), int(isSpot));
                }
                t.check(ok3, "solo map: a drag that starts on a spot's number draws a new region", buf);
                // iteration 4: with no region drawn, spot 1 is lit: brighter inside than the map outside the spots
                {
                    ip->setRegion(kMinHz, kMaxHz, -1.0, 1.0);
                    double li = 0, lo4 = 0;
                    const bool ran = ip->mapView()->measureSpotLight(wxSize(1600, 900), li, lo4);
                    std::snprintf(buf, sizeof buf, "mean brightness inside spot 1 %.1f, outside the spots %.1f", li, lo4);
                    t.check(ran && li > 1.5 * lo4, "solo map: spot 1 is lit (brighter than the rest of the map) while no region is drawn", buf);
                }
                ip->setLouder(true);
                const bool lOn = ip->louder() && ip->louderChip()->checked();
                ip->setLouder(false);
                t.check(lOn && !ip->louder() && !ip->filter().params().removed, "Louder here toggles (the picture only)");
                // iteration 5: every spot keeps the guitar's tone (its estimated keep at least kSpotMinKeepDb, spots 2 and 3
                // may fall back when nothing apart from spot 1 keeps that much)
                {
                    const bool keep1 = !sm.spots.empty() && sm.spots[0].selKeepDb >= kSpotMinKeepDb - 1e-6;   // iteration 7: by the estimate it was chosen with
                    std::snprintf(buf, sizeof buf, "spot 1 keeps %.1f dB (want >= %.1f), estimated %+.1f dB; spots 2 / 3 keep %.1f / %.1f dB",
                                  sm.spots.empty() ? -99.0 : sm.spots[0].selKeepDb, kSpotMinKeepDb, sm.spots.empty() ? 0.0 : sm.spots[0].gainDb,
                                  sm.spots.size() > 1 ? sm.spots[1].keepDb : -99.0, sm.spots.size() > 2 ? sm.spots[2].keepDb : -99.0);
                    t.check(keep1, "solo map: spot 1 keeps the guitar's tone (not one tight cell)", buf);
                }
                // iteration 5: a fresh load shows the guidance (lit spots, spot 1's caption clear of the others) although the
                // handles hold the default band; a drag shows the live readout and ends the guidance
                {
                    Params d;
                    d.on = true;
                    ip->setParams(d, false);
                    ip->setGuiding(true);
                    double li = 0, lo5 = 0;
                    const bool ran = ip->mapView()->measureSpotLight(wxSize(1600, 900), li, lo5);
                    ip->mapView()->paintAt(wxSize(1600, 900));
                    const bool cap = !ip->mapView()->captionRect().IsEmpty() && ip->mapView()->captionClear();
                    std::snprintf(buf, sizeof buf, "default band %s - %s, guiding %d, spot 1 %.1f vs %.1f outside, caption shown and clear %d",
                                  FormatHz(ip->params().lowHz).c_str(), FormatHz(ip->params().highHz).c_str(), int(ip->guiding()), li, lo5, int(cap));
                    t.check(ran && ip->guiding() && li > 1.5 * lo5 && cap, "solo map: a fresh load shows the lit spots and 'start here', not the default band", buf);
                    MapView* mv = ip->mapView();
                    // iteration 6: at the map sizes the panel uses (1600x900: about 760x350; Bigger map: about 1180x600; small
                    // windows) no number covers another spot or number, the caption covers none, and no two boxes touch
                    {
                        std::string sizes;
                        bool clear = true;
                        for (const wxSize sz : {wxSize(760, 350), wxSize(560, 260), wxSize(1180, 600), wxSize(1600, 900)}) {
                            mv->paintAt(sz);
                            const auto& bs = mv->badgeRects();
                            const auto& boxes = mv->spotRects();
                            bool ok = mv->captionClear() && !mv->captionRect().IsEmpty();
                            for (size_t i = 0; i < boxes.size(); ++i)
                                for (size_t j = 0; j < boxes.size(); ++j) {
                                    if (i == j || boxes[i].IsEmpty() || boxes[j].IsEmpty()) continue;
                                    if (i < bs.size() && !bs[i].IsEmpty()) ok = ok && !bs[i].Intersects(boxes[j]) && !(j < bs.size() && bs[i].Intersects(bs[j]));
                                    ok = ok && !(i < j && wxRect(boxes[i]).Inflate(1, 1).Intersects(boxes[j]));
                                }
                            sizes += " " + std::to_string(sz.x) + "x" + std::to_string(sz.y) + (ok ? " clear" : " CROWDED");
                            clear = clear && ok;
                        }
                        std::snprintf(buf, sizeof buf, "%zu spots; map sizes:%s", sm.spots.size(), sizes.c_str());
                        t.check(clear, "solo map: numbers, caption and boxes never cover each other at the panel's map sizes", buf);
                    }
                    mv->simulatePress(800.0, -0.3);
                    for (int k = 1; k <= 6; ++k) mv->simulateMove(800.0 * std::pow(2.0, k / 6.0), -0.3 + 0.08 * k);
                    mv->paintAt(wxSize(1600, 900));
                    const wxRect ro = mv->readoutRect(), pl5 = mv->plotAt();
                    bool overSpot = false;   // iteration 7: the callout covers no spot's box
                    for (const wxRect& box : mv->spotRects()) overSpot = overSpot || (!box.IsEmpty() && box.Intersects(ro));
                    const bool during = !ro.IsEmpty() && pl5.Contains(ro) && !overSpot;
                    // iteration 8: while the box is drawn with an edge selected (the press selects one; the map has the
                    // focus) the fine-adjust hint shows, above the plot: clear of the readout, the box, the spots, their
                    // numbers and the caption, at every map size the panel uses (normal and Bigger at 1600x900, small)
                    {
                        std::string sizes;
                        bool clear = true;
                        mv->setShowFocus(true);
                        for (const wxSize sz : {wxSize(760, 350), wxSize(560, 260), wxSize(1180, 600), wxSize(1600, 900)}) {
                            mv->paintAt(sz);
                            const wxRect hr = mv->hintRect(), rr = mv->readoutRect(), bx = mv->boxRect(), pl8 = mv->plotAt();
                            std::string why;
                            auto bad = [&](bool b, const char* w) { if (b) why += std::string(why.empty() ? " (" : ", ") + w; };
                            bad(hr.IsEmpty() || rr.IsEmpty() || bx.IsEmpty(), "not shown");
                            bad(hr.Intersects(pl8) || hr.x < 0 || hr.GetRight() >= sz.x || hr.y < 0, "hint off its row");
                            bad(hr.Intersects(rr), "hint over readout");
                            bad(hr.Intersects(bx), "hint over box");
                            bad(rr.Intersects(bx), "readout over box");
                            for (const wxRect& r8 : mv->spotRects()) { bad(!r8.IsEmpty() && r8.Intersects(hr), "hint over a spot"); bad(!r8.IsEmpty() && r8.Intersects(rr), "readout over a spot"); }
                            for (const wxRect& r8 : mv->badgeRects()) bad(!r8.IsEmpty() && (r8.Intersects(hr) || r8.Intersects(rr)), "over a number");
                            bad(!mv->captionRect().IsEmpty() && (mv->captionRect().Intersects(hr) || mv->captionRect().Intersects(rr)), "over the caption");
                            const bool ok = why.empty();
                            sizes += " " + std::to_string(sz.x) + "x" + std::to_string(sz.y) + (ok ? " clear" : " CROWDED" + why + ")");
                            clear = clear && ok;
                        }
                        mv->setShowFocus(false);
                        std::snprintf(buf, sizeof buf, "edge %d selected; map sizes:%s", ip->selectedEdge(), sizes.c_str());
                        t.check(clear && ip->selectedEdge() >= 0, "solo map: while a box is drawn with an edge selected, the key hint, the readout, the box and the spots never share space", buf);
                    }
                    mv->simulateRelease();
                    mv->paintAt(wxSize(1600, 900));
                    const bool after = mv->readoutRect().IsEmpty() && !ip->guiding() && ip->params().panOn;
                    std::snprintf(buf, sizeof buf, "readout during the drag %dx%d at %d,%d inside the plot and clear of the spots %d (over a spot %d); gone after %d; guiding after %d",
                                  ro.width, ro.height, ro.x, ro.y, int(during), int(overSpot), int(mv->readoutRect().IsEmpty()), int(ip->guiding()));
                    t.check(during && after, "solo map: the live readout shows while a box is drawn, the guidance ends with it", buf);
                    // Round 9 ("iso-guided"): the guidance card while the map guides (in place of the presets and the Hz rows,
                    // the map's width kept), "Use box 1" makes spot 1 the region; widening it so far that it lets the band
                    // back in is warned about at once (in the readout during the drag, in a callout after it) and Step back
                    // (the callout's button, or Backspace) gives box 1 back exactly; Keep wider accepts the wider box.
                    if (!sm.spots.empty()) {
                        Params d9;
                        d9.on = true;
                        ip->setParams(d9, false);
                        ip->setFitRangeOverride(SecondsToFrames(60.0), SecondsToFrames(73.0));   // the same map as above, finished
                        ip->buildMapNow();
                        ip->setGuiding(true);
                        pp->Layout();
                        {   // Iteration 4: box 1 ready to hear on a fresh load (on, the map still guides, the card says so);
                            // not after the player switched Isolate off while it guides; box 1's edge can be dragged (that
                            // widens box 1: the guidance ends and the warning's anchor is box 1)
                            const MapSpot& s1 = sm.spots[0];
                            ip->maybeGuideBox();
                            const Params a = ip->params();
                            const bool autoOn = ip->guiding() && ip->guideBoxOn() && a.on && a.lowHz == s1.lowHz && a.highHz == s1.highHz &&
                                                (a.panOn ? a.panLo : -1.0) == s1.panLo && (a.panOn ? a.panHi : 1.0) == s1.panHi;
                            ip->guideCard()->Refresh(false);
                            ip->guideCard()->Update();
                            const std::vector<wxString> gl = ip->guideLines();
                            // round 10: the card's first line is the stems line, then "Box 1 is on: ..."; its one button is the separation
                            // round 12: then the status, said once ("a guess from the mix"); box 1 and its range are the map's readout
                            const bool autoCard = gl.size() >= 2 && gl[0].Contains("stems") && gl[1].Contains("guess from the mix");
                            ip->setGuiding(true);
                            {
                                wxCommandEvent ev(wxEVT_CHECKBOX, ip->onSwitch()->GetId());
                                ev.SetInt(0);
                                ev.SetEventObject(ip->onSwitch());
                                ip->onSwitch()->ProcessWindowEvent(ev);
                            }
                            ip->maybeGuideBox();
                            const bool blocked = ip->guiding() && !ip->guideBoxOn() && !ip->params().on;
                            ip->setGuiding(true);
                            Params on9 = ip->params();
                            on9.on = true;
                            ip->setParams(on9, false);
                            ip->maybeGuideBox();
                            const double pan = 0.5 * (s1.panLo + s1.panHi);
                            // round 12 iteration 3: while the map still guides, a drag from box 1's edge draws the player's own box
                            // from the press point (iteration 2 resized box 1 when the drag went along the edge)
                            mv->simulatePress(s1.highHz, pan);
                            for (int k = 1; k <= 8; ++k) mv->simulateMove(s1.highHz * std::exp2(3.0 * k / 8.0 / 12.0), pan);
                            mv->simulateRelease();
                            const Params n9 = ip->params();
                            const bool newBox = !ip->guiding() && n9.lowHz > s1.highHz * 0.97 && n9.highHz > s1.highHz * 1.1;
                            // once box 1 is the player's (picked by its number) its edges move: that widens box 1, anchored on it
                            ip->setGuiding(true);
                            ip->maybeGuideBox();
                            ip->applySpot(0);
                            mv->simulatePress(s1.highHz, pan);
                            for (int k = 1; k <= 8; ++k) mv->simulateMove(s1.highHz * std::exp2(3.0 * k / 8.0 / 12.0), pan);
                            mv->simulateRelease();
                            const Params w9 = ip->params();
                            const bool edgeDrag = !ip->guiding() && w9.lowHz == s1.lowHz && w9.highHz > s1.highHz * 1.1 && ip->stepRef().valid &&
                                                  ip->stepRef().lowHz == s1.lowHz && ip->stepRef().highHz == s1.highHz;
                            std::snprintf(buf, sizeof buf, "box 1 on and the map guiding %d, card 'Keep box 1' / 'Box 1 is on' %d; switched off while guiding stays off %d; "
                                          "a drag from box 1's high edge while guiding drew %s - %s (a new box %d); after picking box 1, its high edge dragged 3 "
                                          "semitones: %s - %s, guidance over, anchor box 1 %d",
                                          int(autoOn), int(autoCard), int(blocked), FormatHz(n9.lowHz).c_str(), FormatHz(n9.highHz).c_str(), int(newBox),
                                          FormatHz(w9.lowHz).c_str(), FormatHz(w9.highHz).c_str(), int(edgeDrag));
                            t.check(autoOn && autoCard && blocked && newBox && edgeDrag,
                                    "fresh load: box 1 is on, ready to hear, while the map guides; a drag from its edge draws a new box, once picked its edges can be dragged", buf);
                            ip->setGuiding(true);
                            pp->Layout();
                        }
                        const int mapW0 = mv->GetSize().x, panelH0 = ip->GetSize().y;
                        const bool cardShown = ip->guideCard() && ip->guideCard()->IsShown() && !ip->lowField()->IsShownOnScreen();
                        bool presetLit = false;
                        for (int i = 0; ip->presetChip(i); ++i) presetLit = presetLit || ip->presetChip(i)->checked();
                        const bool clicked = ip->useGuideBox();   // round 10: no button for it on the card, the same call
                        pp->Layout();
                        const Params u = ip->params();
                        const MapSpot& s1 = sm.spots[0];
                        const bool isSpot1 = u.lowHz == s1.lowHz && u.highHz == s1.highHz && (u.panOn ? u.panLo : -1.0) == s1.panLo && (u.panOn ? u.panHi : 1.0) == s1.panHi;
                        // round 12: the status card stays (it is always shown); the Hz rows are in Refine (closed)
                        const bool rowsBack = ip->guideCard()->IsShownOnScreen() && !ip->guiding() && (ip->refineOpen() || !ip->lowField()->IsShownOnScreen());
                        const int mapW1 = mv->GetSize().x, panelH1 = ip->GetSize().y;
                        std::snprintf(buf, sizeof buf, "card shown %d (Hz row hidden), a preset lit %d; Use box 1 clicked %d -> spot 1 %d, rows back %d; map width %d -> %d, panel height %d -> %d",
                                      int(cardShown), int(presetLit), int(clicked), int(isSpot1), int(rowsBack), mapW0, mapW1, panelH0, panelH1);
                        t.check(cardShown && !presetLit && clicked && isSpot1 && rowsBack && std::abs(mapW1 - mapW0) <= 2 && std::abs(panelH1 - panelH0) <= 2,
                                "guidance card: shown on a fresh load, Use box 1 makes spot 1 the region, the panel keeps its size", buf);
                        // widen a box's high edge (a drag on the map) until the estimate says it lets the band back in. Round 12
                        // iteration 2: box 1 without the stems is the box whose calibrated range vouches for the most (SoloMap.cpp
                        // VouchedBox), often wide and full-width with a modest estimate (92 - 698 Hz, +3.8 dB on the test song),
                        // which no wider box undercuts by the warning's 3 dB. The warning's anchor is any box picked or drawn
                        // (round 9), so it is checked on the most isolating box by the estimate: a numbered spot, or a band of
                        // 3 semitones (the whole stereo width, keeping at least -12 dB of the guitar) made the anchor as a box
                        // drawn there is
                        MapSpot sw = sm.spots[0];
                        int wi = 0;
                        for (size_t i = 1; i < sm.spots.size(); ++i)
                            if (sm.spots[i].gainDb > sw.gainDb) { sw = sm.spots[i]; wi = int(i); }
                        for (double lo9 = 110.0; lo9 < 3000.0; lo9 *= std::exp2(1.0 / 12.0)) {
                            double g9 = 0, k9 = 0;
                            const double hi9 = lo9 * std::exp2(3.0 / 12.0);
                            if (EstimateRegionGain(sm, lo9, hi9, -1.0, 1.0, g9, &k9) && k9 >= -12.0 && g9 > sw.gainDb + 1.0) {
                                sw = MapSpot{};
                                sw.lowHz = lo9;
                                sw.highHz = hi9;
                                sw.panLo = -1.0;
                                sw.panHi = 1.0;
                                sw.gainDb = g9;
                                sw.keepDb = k9;
                                wi = -1;
                            }
                        }
                        auto pick9 = [&] {
                            if (wi >= 0) { ip->applySpot(wi); return; }
                            ip->setRegion(sw.lowHz, sw.highHz, sw.panLo, sw.panHi, true);
                            ip->keepWider();   // the anchor, as a box drawn there becomes it
                            const Params q9 = ip->params();
                            sw.lowHz = q9.lowHz;
                            sw.highHz = q9.highHz;
                        };
                        int warnedAt = 0;
                        bool liveWarn = false, calloutAfter = false, stepped = false, clearWarn = true;
                        double g1 = 0, k1 = 0;
                        for (int st : {6, 12, 24, 36}) {
                            pick9();
                            const double pan = 0.5 * (sw.panLo + sw.panHi);
                            mv->simulatePress(sw.highHz, pan);
                            for (int k = 1; k <= 8; ++k) mv->simulateMove(sw.highHz * std::exp2(st * k / 8.0 / 12.0), pan);
                            liveWarn = ip->widenWarning(&g1, &k1);
                            if (liveWarn) {
                                mv->paintAt(wxSize(1600, 900));
                                liveWarn = !mv->readoutRect().IsEmpty();   // the readout shows it during the drag
                            }
                            mv->simulateRelease();
                            if (!ip->widenWarning()) continue;
                            warnedAt = st;
                            std::string sizes;
                            for (const wxSize sz : {wxSize(760, 350), wxSize(560, 260), wxSize(1180, 600), wxSize(1600, 900)}) {
                                mv->paintAt(sz);
                                const wxRect w = mv->warnRect();
                                // inside the plot, or (no free place there) the map's title row above the edge tags
                                const bool where = mv->plotAt().Contains(w) || (w.y >= 0 && w.GetBottom() < mv->plotAt().y - mv->FromDIP(18) && w.x >= 0 && w.GetRight() < sz.x);
                                bool ok = !w.IsEmpty() && !mv->stepButtonRect().IsEmpty() && w.Contains(mv->stepButtonRect()) && w.Contains(mv->keepButtonRect()) && where &&
                                          !w.Intersects(mv->boxRect()) && (mv->captionRect().IsEmpty() || !w.Intersects(mv->captionRect()));
                                for (const wxRect& r9 : mv->spotRects()) ok = ok && (r9.IsEmpty() || !r9.Intersects(w));
                                for (const wxRect& r9 : mv->badgeRects()) ok = ok && (r9.IsEmpty() || !r9.Intersects(w));
                                sizes += " " + std::to_string(sz.x) + "x" + std::to_string(sz.y) + (ok ? " clear" : " CROWDED");
                                clearWarn = clearWarn && ok;
                            }
                            Log("isolate-selftest: widening warning callout at the map sizes:%s", sizes.c_str());
                            mv->paintAt(mv->GetClientSize());
                            calloutAfter = !mv->warnRect().IsEmpty() && mv->readoutRect().IsEmpty();
                            stepped = mv->simulateWarnClick(true);
                            break;
                        }
                        const Params b9 = ip->params();
                        const bool back9 = b9.lowHz == sw.lowHz && b9.highHz == sw.highHz && !ip->widenWarning();
                        std::snprintf(buf, sizeof buf, "box %d (0: a band drawn): warned at +%d semitones (estimate %+.1f dB, keeps %.1f, the box %+.1f), in the readout during the drag %d, callout after %d and clear at the map sizes %d; Step back -> the box %d",
                                      wi + 1, warnedAt, g1, k1, sw.gainDb, int(liveWarn), int(calloutAfter), int(clearWarn), int(stepped && back9));
                        t.check(warnedAt > 0 && liveWarn && calloutAfter && clearWarn && stepped && back9,
                                "widening a picked box until it lets the band back in: warned during the drag and after it; Step back gives the box back", buf);
                        // Backspace steps back too; Keep wider accepts the wider box (no warning, it becomes the reference)
                        bool keyBack = false, kept = false;
                        if (warnedAt > 0) {
                            const double pan = 0.5 * (sw.panLo + sw.panHi);
                            mv->simulatePress(sw.highHz, pan);
                            for (int k = 1; k <= 8; ++k) mv->simulateMove(sw.highHz * std::exp2(warnedAt * k / 8.0 / 12.0), pan);
                            mv->simulateRelease();
                            const bool w1 = ip->widenWarning();
                            ip->sendMapKey(WXK_BACK, false, false);
                            keyBack = w1 && ip->params().highHz == sw.highHz && !ip->widenWarning();
                            mv->simulatePress(sw.highHz, pan);
                            for (int k = 1; k <= 8; ++k) mv->simulateMove(sw.highHz * std::exp2(warnedAt * k / 8.0 / 12.0), pan);
                            mv->simulateRelease();
                            const double wideHi = ip->params().highHz;
                            const bool w2 = ip->widenWarning() && mv->simulateWarnClick(false);
                            kept = w2 && !ip->widenWarning() && ip->params().highHz == wideHi && ip->stepRef().highHz == wideHi;
                        }
                        std::snprintf(buf, sizeof buf, "Backspace back to the box %d; Keep wider kept the wider box as the reference %d", int(keyBack), int(kept));
                        t.check(keyBack && kept, "widening warning: Backspace steps back, Keep wider accepts the wider box", buf);
                        // Iteration 2: a semitone at a time (the high edge's arrow key) is warned like one drag (the anchor stays
                        // box 1; iteration 1's reference crept along with each step), Backspace then gives box 1 back; a box
                        // drawn away from box 1 is a new box (no warning, it becomes the anchor)
                        bool stepWarn = false, stepBack1 = false, newBoxQuiet = false;
                        int presses = 0;
                        if (warnedAt > 0) {
                            pick9();
                            ip->selectEdge(1);
                            while (presses < warnedAt + 2 && !ip->widenWarning()) {
                                ip->sendMapKey(WXK_RIGHT, false, false);
                                ++presses;
                            }
                            stepWarn = ip->widenWarning() && ip->stepRef().spot == wi;
                            ip->sendMapKey(WXK_BACK, false, false);
                            const Params q9 = ip->params();
                            stepBack1 = q9.lowHz == sw.lowHz && q9.highHz == sw.highHz && !ip->widenWarning();
                            // a new box a fifth above the box's high edge (outside it), drawn on the map
                            const double h0 = sw.highHz * std::exp2(7.0 / 12.0);
                            mv->simulatePress(h0, -0.4, false);
                            for (int k = 1; k <= 8; ++k) mv->simulateMove(h0 * std::exp2(k / 8.0), -0.4 + 0.8 * k / 8.0);
                            mv->simulateRelease();
                            newBoxQuiet = !ip->widenWarning() && ip->stepRef().valid && std::abs(ip->stepRef().lowHz - ip->params().lowHz) < 1e-6;
                        }
                        std::snprintf(buf, sizeof buf, "a semitone at a time: warned after %d presses (one drag: +%d) %d, the anchor kept; Backspace -> the box %d; a box drawn elsewhere not warned, the new anchor %d",
                                      presses, warnedAt, int(stepWarn), int(stepBack1), int(newBoxQuiet));
                        t.check(stepWarn && stepBack1 && newBoxQuiet, "widening warning: a semitone at a time warned too, Backspace gives the box back; a box drawn elsewhere is a new box", buf);
                        ip->setFitRangeOverride(-1, -1);
                    }
                }
                // iteration 5: Bigger map: the map takes the waveform's place, and gives it back
                {
                    const int h0 = ip->mapView()->GetSize().y, w0 = ip->mapView()->GetSize().x;
                    ip->setBigMap(true);
                    wxTheApp->Yield(true);
                    const int h1 = ip->mapView()->GetSize().y, w1 = ip->mapView()->GetSize().x;
                    const bool hid = !pp->waveform()->IsShown();
                    ip->setBigMap(false);
                    wxTheApp->Yield(true);
                    const int h2 = ip->mapView()->GetSize().y, w2 = ip->mapView()->GetSize().x;
                    // iteration 6: wider too (the controls collapse to one row under the map)
                    std::snprintf(buf, sizeof buf, "map %dx%d -> %dx%d (waveform hidden %d) -> %dx%d (waveform shown %d)", w0, h0, w1, h1, int(hid), w2, h2,
                                  int(pp->waveform()->IsShown()));
                    t.check(hid && h1 > h0 + 100 && w1 > w0 + 200 && pp->waveform()->IsShown() && h2 < h1 - 100 && std::abs(h2 - h0) <= 30 && std::abs(w2 - w0) <= 4,
                             "Bigger map: the map takes the waveform's room and the panel's width, and gives them back", buf);   // (stems loading meanwhile can re-lay out the tool row)
                }
            }
            // the map draws Fit / preset regions: a preset sets a full-width region
            ip->applyPreset("rhythm");
            t.check(!ip->params().panOn && ip->matchingPreset() == "rhythm", "a preset on the map: the whole stereo width, the preset's band");
            ip->setSnap(snapWas);
            // round 12 ("iso-refine"): the Refine group holds every control but the card, Step back and the separation control;
            // its button opens and closes it; nothing is lost
            {
                const bool was = ip->refineOpen();
                auto press = [&] {
                    ui::Button* b = ip->refineButton();
                    wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
                    ev.SetEventObject(b);
                    b->ProcessWindowEvent(ev);
                    pp->Layout();
                    wxTheApp->Yield(true);
                };
                if (was) press();
                int closedRefineShown = 0, closedVisible = 0, openRefine = 0, openHidden = 0;
                for (const auto& [w, place] : ip->controlPlaces()) {
                    closedRefineShown += place == "refine";
                    closedVisible += place == "visible";
                }
                press();
                std::string hiddenNames;
                for (const auto& [w, place] : ip->controlPlaces()) {
                    openRefine += place == "refine";
                    // the stem switch needs the stems (this part runs without them)
                    if (place == "hidden" && w != ip->stemSwitch() && w->GetParent() != ip->guideCard()) { ++openHidden; hiddenNames += " " + std::string(w->GetLabel().utf8_string()); }
                }
                const bool opened = ip->refineOpen() && ip->lowField()->IsShownOnScreen() && ip->fullerSwitch()->IsShownOnScreen();
                press();
                const bool closedAgain = !ip->refineOpen() && !ip->lowField()->IsShownOnScreen();
                if (was) press();
                std::snprintf(buf, sizeof buf, "closed: %d inside Refine shown, %d outside it; open %d (%d hidden:%s); closed again %d", closedRefineShown,
                              closedVisible, openRefine, openHidden, hiddenNames.c_str(), int(closedAgain));
                t.check(closedRefineShown == 0 && closedVisible <= 4 && opened && openRefine >= 20 && openHidden == 0 && closedAgain,
                        "Refine: collapsed, everything but the card is inside it, its button opens and closes it", buf);
            }
            {   // the no-stem range: shown for the settings it was made for, never "-0", none with Fuller tone
                double lo = 0, hi = 0;
                {
                    const Params q = ip->params();
                    lo = q.lowHz;
                    hi = q.highHz;
                }
                const GainGuess g = ip->noStemGuess();
                const wxString tx = ip->guessText(g, 0);
                Params f = ip->params();
                f.fuller = true;
                ip->setParams(f, false);
                const bool off = !ip->guessSettingsOk() && ip->guessText(ip->noStemGuess(), 0).StartsWith("No range");
                f.fuller = false;
                ip->setParams(f, false);
                const bool sane = g.ok && g.loDb <= g.estDb + 30 && g.hiDb >= g.loDb && (g.useful ? tx.Contains(" dB") : tx.Contains("guess")) &&
                                  !tx.Contains("-0 ") && !tx.Contains("+0 ");
                std::snprintf(buf, sizeof buf, "box %.0f-%.0f Hz: '%s' (estimate %+.1f, range %+.1f .. %+.1f); with Fuller tone no range %d", lo, hi,
                              tx.utf8_string().c_str(), g.estDb, g.loDb, g.hiDb, int(off));
                t.check(sane && off, "no-stem readout: a calibrated range of the gain (or no number), only for the settings it was made for", buf);
            }
            {   // the separation's time left, as the control writes it
                const bool fmt = IsolatePanel::FormatTimeLeft(360) == "about 6 min left" && IsolatePanel::FormatTimeLeft(100) == "about 1 min 40 s left" &&
                                 IsolatePanel::FormatTimeLeft(120) == "about 2 min left" && IsolatePanel::FormatTimeLeft(31) == "about 30 s left" &&
                                 IsolatePanel::FormatTimeLeft(4) == "almost done";
                t.check(fmt, "separation progress: the time left reads 'about 6 min left', 'about 1 min 40 s left', 'about 30 s left'");
            }
        }
        ip->setIgnoreStems(false);
        pp->showIsolate(false);
        t.check(!pp->isolateShown() && !ip->filter().params().on, "closing the panel switches Isolate off");
        ip->setParams(saved, false);
        if (wasShown) pp->showIsolate(true);
    } else {
        Log("isolate-selftest: (UI checks skipped: no song loaded)");
    }

    Log("isolate-selftest: %d passed, %d failed -> %s", t.passes, t.fails, t.fails ? "FAIL" : "PASS");
    if (t.fails) c.exitCode = 3;
}

// ---------------------------------------------------------------------------
// --isolate-drag-test (round 7): map drags during playback, each move timed from the input event to the
// audio thread picking the new region up (the filter notes the setParams() sequence number it took at
// the next hop it computed). The render-ahead thread runs as with a device, its consumer paced like a
// device's 10 ms callbacks (the device itself is closed for the test), so it works without speakers.
// ---------------------------------------------------------------------------
// Iteration 5: also "removed" (Hear removed toggled on and off at every 30 ms step, a region drawn: a stress test,
// each toggle glides) and "spot" (the right button held on the map: the spot listening follows the pointer, released and pressed
// again now and then); every map change is painted at once (the live readout of a drag included), as the UI does.
enum class LiveKind { Region, Stereo, Removed, Spot, Stem };
bool DragLatencyTest(CliContext& c, IsolatePanel* ip, LiveKind kind)
{
    const bool stereo = kind == LiveKind::Stereo;
    using Clock = std::chrono::steady_clock;
    auto& eng = c.app.engine();
    if (eng.length() <= 0) { c.fail("--isolate-drag-test: load a song"); return false; }
    IsolateFilter& f = ip->filter();
    const bool hadDevice = eng.hasDevice();
    if (hadDevice) eng.closeDevice();
    const bool hadAhead = eng.renderAheadRunning();
    eng.startRenderAhead();
    eng.pause();
    const int sr = eng.sampleRate();
    constexpr uint32_t kBlock = 441;
    constexpr int kMoves = 150, kMoveMs = 30;   // 4.5 s of dragging, a pointer event every 30 ms
    const int calls = 3000;   // at most 30 s of callbacks (the test stops them when the drag is done)
    const std::string wav = c.str("isolate-drag-wav").value_or("");
    std::vector<float> cap(wav.empty() ? 0 : size_t(calls) * kBlock * kChannels);
    const int64_t start = eng.position();
    // the region before the drag, then the press inside it
    if (stereo) ip->setRegion(400.0, 2500.0, -0.9, -0.3, false);
    else if (kind == LiveKind::Removed) ip->setRegion(400.0, 2500.0, -0.5, 0.5, false);
    else ip->setRegion(250.0, 750.0, -0.5, 0.5, false);
    if (kind == LiveKind::Stem) {   // round 10: the guitar from its stem while the box is dragged, switched off and on again
        if (!ip->stemAvailable()) { c.fail("--isolate-drag-test stem: the song's stems are not loaded (separate it first)"); return false; }
        Params q = ip->params();
        q.stemMask = true;
        ip->setParams(q, false);
    }
    f.snap();
    std::atomic<bool> stop{false};
    std::atomic<int> done{0};
    eng.seek(start);
    std::thread audio([&] {
        rt::AudioThreadScope prio;
        eng.play();
        const auto t0 = Clock::now();
        std::vector<float> out(size_t(kBlock) * kChannels);
        for (int i = 0; i < calls && !stop.load(); ++i) {
            std::this_thread::sleep_until(t0 + std::chrono::microseconds(int64_t(i) * 10000));
            eng.renderBlock(out.data(), kBlock);
            if (!cap.empty()) std::copy(out.begin(), out.end(), cap.begin() + std::ptrdiff_t(size_t(i) * kBlock * kChannels));
            done = i + 1;
        }
        eng.pause();
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(500));   // playing, the FIFO primed
    MapView* mv = ip->mapView();
    const double hz0 = stereo ? 1000.0 : std::sqrt(250.0 * 750.0), pan0 = stereo ? -0.6 : 0.0;   // inside the region: a move
    if (kind == LiveKind::Region || kind == LiveKind::Stereo || kind == LiveKind::Stem) mv->simulatePress(hz0, pan0, true);   // Shift: free, so every move changes the region
    if (kind == LiveKind::Spot) mv->simulatePress(300.0, -0.2, false, true);                        // the right button held
    double paintMax = 0;
    std::vector<double> lat;
    std::string sweep;
    int missed = 0;
    for (int i = 1; i <= kMoves; ++i) {
        const double u = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * i / kMoves);   // there and back
        const double hz = stereo ? hz0 : hz0 * std::pow(3000.0 / 500.0, u), pan = stereo ? pan0 + 1.2 * u : pan0;
        const auto tIn = Clock::now();
        const int64_t tInNs = std::chrono::duration_cast<std::chrono::nanoseconds>(tIn.time_since_epoch()).count();
        if (kind == LiveKind::Stem && i % 15 == 0) {   // the stem switch, off and on (each a glided change)
            Params q = ip->params();
            q.stemMask = !q.stemMask;
            ip->setParams(q, false);
        } else if (kind == LiveKind::Region || kind == LiveKind::Stereo || kind == LiveKind::Stem) {
            mv->simulateMove(hz, pan, true);
        } else if (kind == LiveKind::Removed) {
            ip->setRemoved(i % 2 == 1);   // on, off, on, ... (each a glided change)
        } else {   // the spot listening: the pointer moves across the map; every 25th step it is released and pressed again
            const double sh = 300.0 * std::pow(2000.0 / 300.0, u), sp = -0.2 + 0.6 * u;
            if (i % 25 == 0) { mv->simulateRelease(); mv->simulatePress(sh, sp, false, true); }
            else mv->simulateMove(sh, sp);
        }
        const double handlerMs = std::chrono::duration<double, std::milli>(Clock::now() - tIn).count();
        {   // paint now, as the UI would (the readout next to the box while dragging)
            const auto tp = Clock::now();
            mv->Refresh(false);
            mv->Update();
            paintMax = std::max(paintMax, std::chrono::duration<double, std::milli>(Clock::now() - tp).count());
        }
        if (handlerMs > 20) Log("isolate-drag-test: move %d: the UI handler took %.1f ms", i, handlerMs);
        const uint64_t seq = f.paramSeq();
        bool got = false;
        const auto tWait = Clock::now();
        while (Clock::now() - tWait < std::chrono::milliseconds(500)) {
            if (f.pickedSeq() >= seq) { got = true; break; }
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        if (!got) {
            ++missed;
            Log("isolate-drag-test: move %d not picked up within 500 ms (set %llu, picked %llu, FIFO %lld frames, %d callbacks)", i, (unsigned long long)seq,
                (unsigned long long)f.pickedSeq(), (long long)eng.aheadFrames(), done.load());
            continue;
        }
        lat.push_back(double(f.lastSetNs() - tInNs) * 1e-6 + f.pickupMs());
        const Params q = ip->params();
        char b[96];
        std::snprintf(b, sizeof b, "%s%.4f=%.2f-%.2f@%.3f..%.3f", sweep.empty() ? "" : ",", FramesToSeconds(f.pickupFrame()), q.lowHz, q.highHz,
                      q.panOn ? q.panLo : -1.0, q.panOn ? q.panHi : 1.0);
        sweep += b;
        // the next pointer event 30 ms after this one (sleep, then spin: the system timer is coarse)
        const auto next = tIn + std::chrono::milliseconds(kMoveMs);
        if (next - Clock::now() > std::chrono::milliseconds(3)) std::this_thread::sleep_until(next - std::chrono::milliseconds(2));
        while (Clock::now() < next) std::this_thread::yield();
    }
    if (kind == LiveKind::Removed) ip->setRemoved(false);
    else mv->simulateRelease();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    stop = true;
    audio.join();
    eng.pause();
    if (!hadAhead) eng.stopRenderAhead();
    if (hadDevice) eng.openDevice();
    if (!wav.empty()) {
        const bool ok = WriteWavFile(wav, cap.data(), int64_t(done.load()) * kBlock, sr, kChannels, true);
        Log("isolate-drag-test: what the paced callbacks played (from %.3f s) %s %s", FramesToSeconds(start), ok ? "written to" : "NOT written to", wav.c_str());
    }
    std::vector<double> sorted = lat;
    std::sort(sorted.begin(), sorted.end());
    double mean = 0;
    for (double v : lat) mean += v;
    mean = lat.empty() ? 0 : mean / double(lat.size());
    const double p95 = sorted.empty() ? 0 : sorted[std::min(sorted.size() - 1, size_t(0.95 * double(sorted.size())))];
    const double mx = sorted.empty() ? 0 : sorted.back();
    const int over = int(std::count_if(lat.begin(), lat.end(), [](double v) { return v >= 50.0; }));
    const bool pass = missed == 0 && over == 0 && !lat.empty();
    static const char* kName[] = {"region", "stereo-range", "Hear removed toggle", "spot listening", "stem-state box and stem switch"};
    Log("isolate-drag-test: %s drag, %zu moves picked up by the audio thread (%d missed): input to audio thread mean %.2f ms, p95 %.2f ms, "
        "max %.2f ms, %d at or over 50 ms; render-ahead FIFO %.0f ms after that; map painted after each move, max %.1f ms; RESULT %s",
        kName[int(kind)], lat.size(), missed, mean, p95, mx, over, eng.renderAheadMs(), paintMax, pass ? "PASS" : "FAIL");
    Log("isolate-drag-test: sweep %s", sweep.c_str());
    if (!pass) { c.fail("--isolate-drag-test: a move took 50 ms or more to reach the audio thread, or never did"); return false; }
    return true;
}

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("isolate", "Isolate solo on: \"f=700-5000,amount=-40\" (keys f, low, high, amount|mute, edge, pan, stem, off)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-preset", "Isolate preset: lead | rhythm | bass | vocals (sets the handles, switches on)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-pan", "Isolate stereo window LO..HI (-1 = left .. 1 = right), e.g. -0.2..0.4, or off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-stem", "Isolate: use the guitar stem inside the band (on|off; needs stems)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-off", "Isolate settings applied but switched off");
    p.AddLongOption("isolate-panel", "show the Isolate panel: open | closed", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-sweep", "Isolate handle automation for renders: \"sec=LO-HI[@PANLO..PANHI],...\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-apply", "apply the mask computed from the loaded song to other files: \"in.wav=out.wav,...\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-batch", "file with one \"<spec> | in=out ; in=out\" per line (measurements)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-fit", "Fit to the solo (waits): auto (loop / selection / playhead) or seconds A:B", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-fit-background", "with --isolate-fit: start the fit and go on (e.g. --rt-bench while it runs)");
    p.AddLongOption("isolate-finder", "Fit to the solo may run the guitar listener: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-pieces", "guitar listener: 2 s pieces per fit (1..6)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-prefetch", "listen ahead while a loop / selection is set: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-click-fit", "click Fit to the solo after this many seconds of the run (with --exit-after)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-line", "Note range: handles from the lowest to the highest note the loop plays often (after a fit)");
    p.AddLongSwitch("isolate-played", "Played notes: the fit's best band that holds the loop's notes (after a fit)");
    p.AddLongOption("isolate-snap", "Isolate: snap handles to notes: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-keys", "keys to the Isolate spectrum: \"low,right,right,high,shift+left,ctrl+shift+right,up,down,tab\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-report", "write the Isolate settings and state as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-selftest", "Isolate numeric + UI self-test (exit 3 on failure)");
    p.AddLongOption("isolate-view", "Isolate panel view: map | spectrum", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-region", "Isolate region \"LO-HI@PL..PR\" (Hz, stereo position -1..1)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-map", "build the solo map for the loop / selection / playhead window and wait");
    p.AddLongOption("isolate-map-shot", "write the solo map alone as a PNG (WxH with --isolate-map-shot-size, default 1600x900)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-shot-size", "size of --isolate-map-shot, e.g. 1600x900", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-map-background", "start building the solo map and go on (e.g. --rt-bench while it builds)");
    p.AddLongOption("isolate-map-stem", "dev: the solo map's guitar highlight from this WAV (a split song's guitar stem)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-contrast", "solo map: measure the contrast against the rest of the song outside the loop: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-louder", "solo map: Louder here (hatch what is louder in the loop than in the rest of the song): on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-big", "solo map: Bigger map (the map takes the waveform's place): on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-readout", "solo map: show the live readout as during a drag (screenshots): on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-dump", "write the solo map's cells and timing as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-drag", "drags on the solo map: \"HZ@PAN>HZ@PAN[:steps][!],...\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-keys", "keys to the solo map: \"tab,left,right,up,down,shift+up\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-removed", "Hear what's removed: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-listen-spot", "hear just the spot HZ@PAN of the map (as the right button held there)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-spot", "click the solo map's numbered spot N (1 = the best guess): it becomes the region", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-separate", "round 10: click the separation control shown now (starts the song's separation, or shows the Stems tab without the model)");
    p.AddLongOption("isolate-refine", "round 12: the Refine group: open | closed (set as a click would, kept in the settings) | click (press its button)",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-cancel-after", "round 12: press the status card's Cancel this many seconds after the separation started (with --exit-after)",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-card-step-back", "round 12: click the status card's Step back (exit 3 when it is not shown)");
    p.AddLongOption("isolate-click", "round 12: click panel controls by their report name through their handlers, in order: \"Fuller tone,Mute it,...\"",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-live-report", "round 10: rewrite a JSON file with the panel's live state every 200 ms (real-input checks)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-guide-use", "round 9: press the guidance card's Use box 1 / Keep box 1 (spot 1 becomes the region, the guidance ends)");
    p.AddLongOption("isolate-guide-auto", "round 9 iteration 4: on (default) = box 1 is put on as soon as the map has it on a fresh load; off = wait for Use box 1",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-widen", "round 9: drag the region's high edge up by S semitones on the map (negative: down): S[:steps]", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-step-back", "round 9: click the widening warning's Step back (Backspace when the callout is not shown)");
    p.AddLongSwitch("isolate-keep-wider", "round 9: click the widening warning's Keep wider");
    p.AddLongOption("isolate-drag-test", "latency of map changes during playback: region | stereo | removed | spot", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-drag-wav", "with --isolate-drag-test: write what the paced callbacks played (float WAV)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-share-dump", "dev: write the learned guitar share (and its features) of seconds A:B as raw float32: \"A:B=file\"",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-box-features", "round 12, dev: for every \"LO HI PL PH\" line of a file, the no-stem range and its features (JSON): \"in=out\"",
                    wxCMD_LINE_VAL_STRING);
}

// Iteration 5: where the map sits in the main window's client area (what --screenshot captures), for measurements
// on screenshots (eval/map_pixels.py): the map window, its plot, the spots' numbers, spot 1's caption, the readout.
std::string JsonStr(const wxString& w);
std::string MapLayoutJson(CliContext& c, IsolatePanel* ip)
{
    MapView* v = ip->mapView();
    c.frame.Layout();
    v->Refresh(false);
    v->Update();   // paint now: the badges, caption and readout rectangles are where the last paint put them
    auto toWin = [&](wxRect r) {
        if (r.IsEmpty()) return std::string("null");
        const wxPoint a = c.frame.ScreenToClient(v->ClientToScreen(r.GetTopLeft()));
        char b[96];
        std::snprintf(b, sizeof b, "[%d, %d, %d, %d]", a.x, a.y, r.width, r.height);
        return std::string(b);
    };
    std::string badges = "[";
    for (size_t i = 0; i < v->badgeRects().size(); ++i) badges += (i ? ", " : "") + toWin(v->badgeRects()[i]);
    badges += "]";
    std::string boxes = "[";   // iteration 6: the spots' boxes as painted (null = not drawn)
    for (size_t i = 0; i < v->spotRects().size(); ++i) boxes += (i ? ", " : "") + toWin(v->spotRects()[i]);
    boxes += "]";
    return "{\"shown\": " + std::string(v->IsShownOnScreen() ? "true" : "false") + ", \"view\": " + toWin(wxRect(wxPoint(0, 0), v->GetClientSize())) +
           ", \"plot\": " + toWin(v->plot()) + ", \"badges\": " + badges + ", \"spotBoxes\": " + boxes + ", \"caption\": " + toWin(v->captionRect()) +
           ", \"readout\": " + toWin(v->readoutRect()) + ", \"hint\": " + toWin(v->hintRect()) + ", \"box\": " + toWin(v->boxRect()) +
           ", \"warn\": " + toWin(v->warnRect()) + ", \"stepButton\": " + toWin(v->stepButtonRect()) + ", \"keepButton\": " + toWin(v->keepButtonRect()) +
           ", \"edgeSelected\": " + std::to_string(ip->selectedEdge()) + ", \"focus\": " + std::string(v->HasFocus() ? "true" : "false") +
           ", \"clippedTexts\": " + [&] {
               std::string o = "[";
               for (size_t i = 0; i < v->clippedTexts().size(); ++i) o += (i ? ", " : "") + JsonStr(v->clippedTexts()[i]);
               return o + "]";
           }() + "}";
}

// Iteration 5: what the live readout says for the current region (the map's estimate), null without a map.
std::string RegionEstimateJson(IsolatePanel* ip)
{
    const auto m = ip->soloMap();
    const Params& q = ip->params();
    double g = 0, k = 0;
    if (!m || !EstimateRegionGain(*m, q.lowHz, q.highHz, q.panOn ? q.panLo : -1.0, q.panOn ? q.panHi : 1.0, g, &k)) return "null";
    char b[160];
    std::snprintf(b, sizeof b, "{\"gainDb\": %.3f, \"keepDb\": %.3f, \"source\": \"%s\"}", g, k, m->source.c_str());
    return b;
}

// Round 9: the guidance card (shown, where, its button, the lines it says) and the widening warning (the box before,
// whether the region lets the band back in, the region's estimate).
std::string JsonStr(const wxString& w)
{
    std::string o = "\"";
    for (char ch : w.utf8_string()) {
        if (ch == '"' || ch == '\\') o += '\\';
        o += ch;
    }
    return o + "\"";
}
std::string WinRect(CliContext& c, wxWindow* w)
{
    if (!w || !w->IsShownOnScreen()) return "null";
    const wxPoint a = c.frame.ScreenToClient(w->GetScreenPosition());
    char b[96];
    std::snprintf(b, sizeof b, "[%d, %d, %d, %d]", a.x, a.y, w->GetSize().x, w->GetSize().y);
    return b;
}
std::string GuideJson(CliContext& c, IsolatePanel* ip)
{
    wxWindow* card = ip->guideCard();
    if (card && card->IsShownOnScreen()) { card->Refresh(false); card->Update(); }   // paint now: the lines are what the last paint drew
    std::string lines = "[";
    const std::vector<wxString> shown = ip->guideLines();
    for (size_t i = 0; i < shown.size(); ++i) lines += (i ? ", " : "") + JsonStr(shown[i]);
    lines += "]";
    IsolatePanel::GuideInfo g;
    std::string info = "null";
    if (ip->guideInfo(g)) {
        char b[400];
        std::snprintf(b, sizeof b, "{\"lowHz\": %.4f, \"highHz\": %.4f, \"panLo\": %.4f, \"panHi\": %.4f, \"gainDb\": %.3f, \"keepDb\": %.3f, "
                      "\"widerGainDb\": %.3f, \"widerKeepDb\": %.3f, \"hasWider\": %s}",
                      g.spot.lowHz, g.spot.highHz, g.spot.panLo, g.spot.panHi, g.spot.gainDb, g.spot.keepDb, g.widerGainDb, g.widerKeepDb, g.hasWider ? "true" : "false");
        info = b;
    }
    ui::Button* use = ip->guideUseButton();
    return "{\"cardShown\": " + std::string(card && card->IsShownOnScreen() ? "true" : "false") + ", \"card\": " + WinRect(c, card) +
           ", \"useButton\": " + WinRect(c, use) + ", \"useEnabled\": " + std::string(use && use->IsEnabled() ? "true" : "false") +
           ", \"useLabel\": " + JsonStr(use ? use->GetLabel() : wxString()) + ", \"boxOn\": " + std::string(ip->guideBoxOn() && ip->isOn() ? "true" : "false") +
           ", \"autoApplied\": " + std::string(ip->guideAutoApplied() ? "true" : "false") + ", \"auto\": " + std::string(ip->guideAuto() ? "true" : "false") +
           ", \"lines\": " + lines + ", \"box1\": " + info + "}";
}
// Round 10: the stem state (the guitar from its stem, the map's stem view, its parts) and the separation control.
std::string StemJson(CliContext& c, IsolatePanel* ip)
{
    const auto m = ip->soloMap();
    ui::Button* b = ip->separateButton();
    std::string where = "null";
    {
        const auto all = ip->separateButtons();
        const char* names[3] = {"card", "stemRow", "chip"};
        for (size_t i = 0; i < all.size(); ++i)
            if (all[i] && all[i] == b) where = std::string("\"") + names[i] + "\"";
    }
    int shown = 0;
    for (ui::Button* x : ip->separateButtons()) shown += x && x->IsShownOnScreen() ? 1 : 0;
    const IsolatePanel::SepAction a = ip->separationAction();
    // round 11: the stem view's numbered spots (round 10's parts), with the share of the stem each holds; none since round 11
    std::string parts = "[";
    if (m && m->stemView)
        for (size_t i = 0; i < m->spots.size(); ++i) {
            char q[200];
            std::snprintf(q, sizeof q, "%s{\"lowHz\": %.4f, \"highHz\": %.4f, \"panLo\": %.4f, \"panHi\": %.4f, \"keepDb\": %.3f}", i ? ", " : "",
                          m->spots[i].lowHz, m->spots[i].highHz, m->spots[i].panLo, m->spots[i].panHi, m->spots[i].keepDb);
            parts += q;
        }
    parts += "]";
    // round 11 iteration 2: the share of the separated guitar the box keeps, measured as the readout shows it (null outside the
    // stem state); boxKeptPct is the number on screen
    std::string kept = "null";
    if (double kd = 0; ip->stemBoxKept(kd, true)) {
        char q[96];
        std::snprintf(q, sizeof q, "{\"db\": %.4f, \"pct\": %ld}", kd, std::lround(100.0 * std::pow(10.0, std::min(0.0, kd) / 10.0)));
        kept = q;
    }
    return "{\"ready\": " + std::string(ip->stemAvailable() ? "true" : "false") + ", \"state\": " + (ip->stemState() ? "true" : "false") +
           ", \"boxKept\": " + kept +
           ", \"mapStemView\": " + (m && m->stemView ? "true" : "false") + ", \"mapSource\": " + JsonStr(m ? wxString::FromUTF8(m->source) : wxString()) +
           ", \"parts\": " + parts +
           ", \"pending\": " + (ip->stemsPending() ? "true" : "false") + ", \"separating\": " + (ip->separating() ? "true" : "false") +
           ", \"progress\": " + std::to_string(ip->separationProgress()) + ", \"switched\": " + (ip->stemSwitched() ? "true" : "false") +
           ", \"separateAction\": \"" + (a == IsolatePanel::SepAction::Start ? "start" : a == IsolatePanel::SepAction::GetModel ? "getModel" : "none") + "\"" +
           ", \"separateButton\": " + WinRect(c, b) + ", \"separateWhere\": " + where + ", \"separateShownCount\": " + std::to_string(shown) +
           ", \"separateLabel\": " + JsonStr(b ? b->GetLabel() : wxString()) + ", \"separateEnabled\": " + (b && b->IsEnabled() ? "true" : "false") +
           ", \"line\": " + JsonStr(ip->separationLine(0)) + "}";
}

// Round 12 ("iso-refine"): the Refine group (open, and where every control of the panel is: "visible" outside Refine, "refine"
// inside it, "hidden"), the no-stem readout's range for the current region, the separation's progress control.
std::string RefineJson(CliContext& c, IsolatePanel* ip)
{
    std::string places = "[";
    int visible = 0;
    bool first = true;
    for (const auto& [w, place] : ip->controlPlaces()) {
        const wxString label = wxString::FromUTF8(ip->controlName(w));
        places += std::string(first ? "" : ", ") + "{\"label\": " + JsonStr(label) + ", \"shownLabel\": " + JsonStr(w->GetLabel()) + ", \"place\": \"" + place +
                  "\", \"rect\": " + WinRect(c, w) + "}";
        first = false;
        if (place == "visible") ++visible;
    }
    places += "]";
    return "{\"open\": " + std::string(ip->refineOpen() ? "true" : "false") + ", \"button\": " + WinRect(c, ip->refineButton()) +
           ", \"visibleControls\": " + std::to_string(visible) + ", \"controls\": " + places + "}";
}
std::string RangeJson(IsolatePanel* ip)
{
    const GainGuess g = ip->noStemGuess();
    char b[512];
    std::snprintf(b, sizeof b, "{\"shown\": %s, \"ok\": %s, \"useful\": %s, \"settingsOk\": %s, \"box1\": %s, \"estDb\": %.4f, "
                  "\"loDb\": %.4f, \"hiDb\": %.4f, \"shownLo\": %d, \"shownHi\": %d, \"widthDb\": %.1f, \"text\": ",
                  g.ok && g.useful && ip->guessSettingsOk() ? "true" : "false", g.ok ? "true" : "false", g.useful ? "true" : "false",
                  ip->guessSettingsOk() ? "true" : "false", g.box1 ? "true" : "false", g.estDb, g.loDb, g.hiDb,
                  g.shownLo, g.shownHi, g.widthDb);
    return std::string(b) + JsonStr(ip->guessText(g, 0)) + "}";
}
std::string ProgressJson(CliContext& c, IsolatePanel* ip)
{
    wxWindow* pc = ip->separationProgressControl();
    char b[256];
    std::snprintf(b, sizeof b, "{\"separating\": %s, \"progress\": %.4f, \"etaSec\": %.2f, ", ip->separating() ? "true" : "false",
                  ip->separationProgress(), ip->separationEtaSeconds());
    return std::string(b) + "\"label\": " + JsonStr(ip->separationLabel(0)) + ", \"control\": " + WinRect(c, pc) +
           ", \"cancelButton\": " + WinRect(c, ip->cancelSeparationButton()) + ", \"stepBackButton\": " + WinRect(c, ip->stepBackButton()) + "}";
}

// Round 10: every text the Isolate panel shows now (the map's painted texts, the card's lines, the labels of the shown controls)
// and every tool tip of a shown control, for the audit that nothing claims the guitar's tone is kept from the mix-only estimate.
std::string TextsJson(IsolatePanel* ip)
{
    if (ip->mapView()->IsShownOnScreen()) { ip->mapView()->Refresh(false); ip->mapView()->Update(); }
    if (ip->guideCard() && ip->guideCard()->IsShownOnScreen()) { ip->guideCard()->Refresh(false); ip->guideCard()->Update(); }
    auto arr = [](const std::vector<wxString>& v) {
        std::string o = "[";
        for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + JsonStr(v[i]);
        return o + "]";
    };
    std::vector<wxString> labels, tips;
    std::function<void(wxWindow*)> walk = [&](wxWindow* w) {
        for (wxWindow* k : w->GetChildren()) {
            if (!k->IsShownOnScreen()) continue;
            const wxString l = k->GetLabel();
            if (!l.empty()) labels.push_back(l);
            if (wxToolTip* t = k->GetToolTip()) if (!t->GetTip().empty()) tips.push_back(t->GetTip());
            walk(k);
        }
    };
    walk(ip);
    if (wxToolTip* t = ip->mapView()->GetToolTip()) tips.push_back(t->GetTip());
    return "{\"map\": " + arr(ip->mapView()->IsShownOnScreen() ? ip->mapView()->paintedTexts() : std::vector<wxString>{}) +
           ", \"card\": " + arr(ip->guideLines()) + ", \"labels\": " + arr(labels) + ", \"tooltips\": " + arr(tips) + "}";
}

std::string StepBackJson(IsolatePanel* ip)
{
    const IsolatePanel::StepRef& r = ip->stepRef();
    if (!r.valid) return "{\"ref\": null, \"warning\": false}";
    double g = 0, k = 0, s = 0, t = 0, sh = 0;
    const bool warn = ip->widenWarning(&g, &k, &s, &t, &sh);
    const IsolatePanel::StepRef now = ip->boxNow();
    // iteration 2: ref is the anchor (with its spot number, -1 = none, and its plain-share gain); score / threshold: the
    // warning's; nowPlainDb: the region's plain-share gain. Iteration 3: shareScore (how much more of the mix than of the
    // guitar the region takes, dB) and its threshold
    char b[1024];
    std::snprintf(b, sizeof b, "{\"ref\": {\"lowHz\": %.4f, \"highHz\": %.4f, \"panLo\": %.4f, \"panHi\": %.4f, \"gainDb\": %.3f, \"keepDb\": %.3f, "
                  "\"spot\": %d, \"plainDb\": %s}, \"warning\": %s, \"nowGainDb\": %.3f, \"nowKeepDb\": %.3f, \"nowPlainDb\": %s, \"score\": %.3f, \"threshold\": %.3f, "
                  "\"shareScore\": %.3f, \"shareThreshold\": %.3f}",
                  r.lowHz, r.highHz, r.panLo, r.panHi, r.gainDb, r.keepDb, r.spot, r.hasPlain ? std::to_string(r.plainDb).c_str() : "null",
                  warn ? "true" : "false", g, k, now.hasPlain ? std::to_string(now.plainDb).c_str() : "null", s, t, sh, IsolatePanel::kWarnShareDb);
    return b;
}
// Round 9: every control of the Isolate panel that is on screen: one cut off by its parent or the panel ("clipped"), one
// of the app's own controls smaller than it needs ("squeezed": its label would be cut), two siblings over each other
// ("overlaps").
std::string PanelFitJson(CliContext& c, IsolatePanel* ip)
{
    c.frame.Layout();
    std::vector<std::string> clipped, squeezed, overlaps;
    const wxRect panel(ip->GetScreenPosition(), ip->GetClientSize());
    auto name = [](wxWindow* w) {
        std::string n = w->GetClassInfo() ? std::string(wxString(w->GetClassInfo()->GetClassName()).utf8_string()) : std::string("window");
        const wxString l = w->GetLabel();
        if (!l.empty()) n += " '" + std::string(l.utf8_string()) + "'";
        return n;
    };
    int controls = 0;
    std::function<void(wxWindow*)> walk = [&](wxWindow* parent) {
        std::vector<wxWindow*> kids;
        for (wxWindow* w : parent->GetChildren())
            if (w->IsShownOnScreen() && !w->IsTopLevel()) kids.push_back(w);
        const wxRect pr(parent->GetScreenPosition(), parent->GetClientSize());
        for (size_t i = 0; i < kids.size(); ++i) {
            wxWindow* w = kids[i];
            ++controls;
            const wxRect r(w->GetScreenPosition(), w->GetSize());
            if (!pr.Contains(r) || !panel.Contains(r)) clipped.push_back(name(w));
            if (dynamic_cast<ui::Control*>(w) && (w->GetSize().x < w->GetBestSize().x - 1 || w->GetSize().y < w->GetBestSize().y - 1)) squeezed.push_back(name(w));
            for (size_t j = i + 1; j < kids.size(); ++j) {
                const wxRect q(kids[j]->GetScreenPosition(), kids[j]->GetSize());
                if (r.Intersects(q)) overlaps.push_back(name(w) + " / " + name(kids[j]));
            }
            walk(w);
        }
    };
    walk(ip);
    if (ip->IsShownOnScreen() && ip->GetParent()) {   // round 12: the panel itself inside the Practice tab (an open Refine group grows it)
        const wxRect par(ip->GetParent()->GetScreenPosition(), ip->GetParent()->GetClientSize());
        if (!par.Contains(wxRect(ip->GetScreenPosition(), ip->GetSize()))) clipped.push_back("the Isolate panel itself");
    }
    auto arr = [](const std::vector<std::string>& v) {
        std::string o = "[";
        for (size_t i = 0; i < v.size(); ++i) o += (i ? ", " : "") + JsonStr(wxString::FromUTF8(v[i]));
        return o + "]";
    };
    return "{\"controls\": " + std::to_string(controls) + ", \"clipped\": " + arr(clipped) + ", \"squeezed\": " + arr(squeezed) +
           ", \"overlaps\": " + arr(overlaps) + ", \"panel\": " + WinRect(c, ip) + "}";
}

void Apply(CliContext& c)
{
    PracticePanel* pp = c.frame.practice();
    IsolatePanel* ip = pp ? pp->isolate() : nullptr;
    if (!ip) return;
    const bool automated = c.has("screenshot") || c.has("render-wav") || c.has("exit-after");
    const bool any = c.has("isolate") || c.has("isolate-preset") || c.has("isolate-pan") || c.has("isolate-stem") || c.has("isolate-sweep") ||
                     c.has("isolate-apply") || c.has("isolate-batch") || c.has("isolate-off") || c.has("isolate-fit") || c.has("isolate-keys") ||
                     c.has("isolate-region") || c.has("isolate-map") || c.has("isolate-map-drag") || c.has("isolate-drag-test") || c.has("isolate-spot");
    if (automated) ip->useDefaults();   // scripted runs never use or overwrite the user's saved settings
    {   // Round 10: what a player gets on opening Isolate depends on whether the song's stems exist, and they are found and
        // loaded in the background after the song (a hash, a cache lookup, a load): an isolate run waits for that (at most
        // 30 s), so it starts from the same state a player sees a moment after loading the song.
        bool isoFlag = c.has("screenshot");
        for (const char* f : {"isolate", "isolate-panel", "isolate-preset", "isolate-stem", "isolate-region", "isolate-map", "isolate-map-dump", "isolate-spot",
                              "isolate-report", "isolate-selftest", "isolate-apply", "isolate-batch", "isolate-live-report", "isolate-separate", "isolate-guide-use",
                              "isolate-map-drag", "isolate-map-shot", "isolate-map-big", "isolate-fit", "isolate-map-keys", "isolate-map-widen",
                              "isolate-box-features", "isolate-refine", "isolate-card-step-back"})
            isoFlag = isoFlag || c.has(f);
        const auto t0 = std::chrono::steady_clock::now();
        while (isoFlag && ip->stemsPending() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(30)) {
            wxTheApp->Yield(true);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        if (isoFlag && c.app.track())
            Log("isolate: stems %s after %.2f s", ip->stemsPending() ? "still loading" : "settled",
                std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
    ip->refreshStems();
    if (auto s = c.str("isolate-live-report")) {
        // round 10: the live state for checks driven by real mouse input (rewritten every 200 ms while the app runs)
        ip->setLiveReport(*s);
        ip->liveReportExtra = [pp, &frame = c.frame]() {
            LoopControls* lc = pp->loopControls();
            const wxRect wr = frame.GetScreenRect();
            const wxPoint co = frame.ClientToScreen(wxPoint(0, 0));
            char b[400];
            auto& eng = AppContext::Get().engine();
            std::snprintf(b, sizeof b, "\"loop\": {\"has\": %s, \"a\": %lld, \"b\": %lld, \"on\": %s}, \"window\": [%d, %d, %d, %d], \"client\": [%d, %d], "
                          "\"track\": \"%s\", \"playing\": %s, \"posSec\": %.3f",
                          lc && lc->hasRegion() ? "true" : "false", lc ? (long long)lc->loopA() : -1LL, lc ? (long long)lc->loopB() : -1LL,
                          lc && lc->enabled() ? "true" : "false", wr.x, wr.y, wr.width, wr.height, co.x, co.y,
                          AppContext::Get().trackPath().empty() ? "" : "loaded", eng.isPlaying() ? "true" : "false",
                          FramesToSeconds(eng.position()));
            return std::string(b);
        };
    }
    if (auto s = c.str("isolate-guide-auto")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-guide-auto: on | off"); return; }
        ip->setGuideAuto(*s == "on");
    }

    Params p = ip->params();
    std::string err;
    if (auto s = c.str("isolate-preset")) {
        const Preset* pr = FindPreset(*s);
        if (!pr) { c.fail("--isolate-preset: unknown preset '" + *s + "' (lead, rhythm, bass, vocals)"); return; }
        p.lowHz = pr->lowHz;
        p.highHz = pr->highHz;
        p.on = true;
    }
    if (auto s = c.str("isolate")) {
        if (!ParseSpec(*s, p, err)) { c.fail("--isolate: " + err); return; }
    }
    if (auto s = c.str("isolate-pan")) {
        if (*s == "off") p.panOn = false;
        else if (!ParsePanRange(*s, p.panLo, p.panHi)) { c.fail("--isolate-pan: want LO..HI within -1..1, e.g. -0.2..0.4"); return; }
        else { p.panOn = true; p.on = true; }
    }
    if (auto s = c.str("isolate-stem")) {
        if (*s != "on" && *s != "off" && *s != "mask") { c.fail("--isolate-stem: on | off | mask"); return; }
        p.useStem = *s == "on";
        p.stemMask = *s == "mask";
        if ((p.useStem || p.stemMask) && !ip->stemAvailable()) { c.fail("--isolate-stem: this song has no guitar stem loaded (separate it, add --stems-wait)"); return; }
        if (p.useStem || p.stemMask) p.on = true;
    }
    if (auto s = c.str("isolate-region")) {
        const auto at = s->find('@');
        double pl = -1, ph = 1;
        if (!ParseBand(at == std::string::npos ? *s : s->substr(0, at), p.lowHz, p.highHz) ||
            (at != std::string::npos && !ParsePanRange(s->substr(at + 1), pl, ph))) {
            c.fail("--isolate-region: want LO-HI@PL..PR, e.g. 1500-2600@-0.2..0.4 (write --isolate-region=... when it starts with a minus)");
            return;
        }
        p.panOn = !(pl <= -1.0 && ph >= 1.0);
        p.panLo = p.panOn ? pl : -1.0;
        p.panHi = p.panOn ? ph : 1.0;
        p.on = true;
    }
    if (c.has("isolate-sweep")) p.on = true;
    if (c.has("isolate-off")) p.on = false;
    if (any) {
        ip->setParams(p, false);
        if (auto s = c.str("isolate-sweep")) {
            std::vector<SweepPoint> pts;
            for (const auto& item : Split(*s, ",")) {
                const auto eq = item.find('=');
                SweepPoint sp;
                double t = 0;
                if (eq == std::string::npos || !ParseNum(item.substr(0, eq), t) || t < 0) { c.fail("--isolate-sweep: bad entry '" + item + "'"); return; }
                std::string rest = item.substr(eq + 1);
                const auto at = rest.find('@');
                sp.panLo = p.panLo;
                sp.panHi = p.panHi;
                if (at != std::string::npos) {
                    if (!ParsePanRange(rest.substr(at + 1), sp.panLo, sp.panHi)) { c.fail("--isolate-sweep: bad pan in '" + item + "'"); return; }
                    rest = rest.substr(0, at);
                }
                if (!ParseBand(rest, sp.lowHz, sp.highHz)) { c.fail("--isolate-sweep: bad band in '" + item + "'"); return; }
                sp.at = SecondsToFrames(t);
                pts.push_back(sp);
            }
            ip->filter().setSweep(pts);
            Log("isolate: sweep with %zu points", pts.size());
        }
        ip->filter().snap();   // a render starts fully engaged (playback glides in instead)
        const Params q = ip->params();
        Log("isolate: %s, band %s - %s (%s - %s), rest %s, stereo window %s, guitar stem %s, edges %.3f oct, added latency 0 ms",
            q.on ? "ON" : "off", FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(), NoteName(q.lowHz).c_str(), NoteName(q.highHz).c_str(),
            q.mute ? "muted" : (std::to_string(int(std::lround(q.amountDb))) + " dB").c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "off", q.useStem ? "on" : "off", q.edgeOct);
    }
    const std::string panel = c.str("isolate-panel").value_or(ip->params().on ? "open" : "");
    // --isolate-panel closed and --isolate-off hold whatever else runs (a fit, the Lead preset's fit).
    const bool keepOff = panel == "closed" || c.has("isolate-off");
    ip->setFitKeepsOff(keepOff);
    if (panel == "open") {
        const Params keep = ip->params();
        pp->showIsolate(true);
        ip->setParams(keep, false);   // opening switches it on; --isolate-off keeps it off
        ip->filter().snap();
    } else if (panel == "closed") {
        // Closing the panel switches Isolate off, exactly like its close button / the I key.
        pp->showIsolate(false);
        Params keep = ip->params();
        keep.on = false;
        ip->setParams(keep, false);
    } else if (!panel.empty()) {
        c.fail("--isolate-panel: open | closed");
        return;
    }

    if (auto s = c.str("isolate-snap")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-snap: on | off"); return; }
        ip->setSnap(*s == "on");
    }
    if (auto s = c.str("isolate-finder")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-finder: on | off"); return; }
        ip->setFinderAllowed(*s == "on");
    }
    if (auto s = c.str("isolate-prefetch")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-prefetch: on | off"); return; }
        ip->setPrefetchAllowed(*s == "on");
        if (*s == "on" && ip->listenAheadNow()) Log("isolate-prefetch: started");
    }
    if (c.has("isolate-pieces")) {
        const double n = c.number("isolate-pieces").value_or(0);
        if (n < 1 || n > kMaxListen) { c.fail("--isolate-pieces: 1..6"); return; }
        ip->setMaxPieces(int(n));
    }
    // Lead guitar solo with a loop / selection fits to it, as the preset chip does.
    bool fit = c.has("isolate-fit");
    if (auto s = c.str("isolate-preset"); s && FindPreset(*s) == &Presets()[0] && ip->hasLoopOrSelection()) fit = true;
    if (auto s = c.str("isolate"); s && s->find("preset=lead") != std::string::npos && ip->hasLoopOrSelection()) fit = true;
    if (fit) {
        const std::string v = c.str("isolate-fit").value_or("auto");
        if (v != "auto") {
            double a = 0, b = 0;
            const auto colon = v.find(':');
            if (colon == std::string::npos || !ParseNum(v.substr(0, colon), a) || !ParseNum(v.substr(colon + 1), b) || b <= a || a < 0) {
                c.fail("--isolate-fit: auto or seconds A:B (e.g. 1:24)");
                return;
            }
            ip->setFitRangeOverride(SecondsToFrames(a), SecondsToFrames(b));
        }
        if (!pp->isolateShown() && panel != "closed") {
            const Params keep = ip->params();
            pp->showIsolate(true);
            ip->setParams(keep, false);
        }
        if (c.has("isolate-fit-background")) {
            ip->fitToSolo(false);
            Log("isolate-fit: started in the background (%s)", ip->fitting() ? "running" : "done at once");
        } else {
            ip->fitToSolo(true);
            const FitResult& r = ip->lastFit();
            if (!r.ok) { c.fail("--isolate-fit: " + (r.detail.empty() ? std::string("no result") : r.detail)); return; }
            ip->filter().snap();
            std::string notes;
            for (const auto& n : r.notes) notes += (notes.empty() ? "" : " ") + NoteLabel(n.midi);
            Log("isolate-fit: %s - %s (%s), %s; source %s%s%s, range %.2f-%.2f s (analyzed %.2f-%.2f s, %d pieces), estimated guitar-to-rest %+.1f dB, "
                "guitar kept %.1f dB, first result %.1f s, done %.1f s; loop notes: %s; %s",
                FormatHz(r.lowHz).c_str(), FormatHz(r.highHz).c_str(), NoteName(r.lowHz).c_str(), NoteName(r.highHz).c_str(), r.source.c_str(),
                r.detail.empty() ? "" : " - ", r.detail.c_str(), FramesToSeconds(r.a), FramesToSeconds(r.b), FramesToSeconds(r.wa),
                FramesToSeconds(r.wb), r.pieces, r.estGainDb, r.estKeepDb, r.firstSeconds, r.seconds, notes.c_str(), ip->bandSummary().c_str());
        }
    }
    if (auto s = c.str("isolate-share-dump")) {
        // dev parity check against src/isolate/eval/share_train.py: int32 frames, bins, features, then
        // features (frames x bins x features) and share (frames x bins), float32
        const auto eq = s->find('='), colon = s->find(':');
        double a = 0, b = 0;
        if (eq == std::string::npos || colon == std::string::npos || colon > eq || !ParseNum(s->substr(0, colon), a) ||
            !ParseNum(s->substr(colon + 1, eq - colon - 1), b) || b <= a || !c.app.track()) {
            c.fail("--isolate-share-dump: A:B=file (seconds), with a song loaded");
            return;
        }
        ShareMap m;
        const auto t0 = std::chrono::steady_clock::now();
        if (!EstimateGuitarShare(*c.app.track(), SecondsToFrames(a), SecondsToFrames(b), m, nullptr, true)) { c.fail("--isolate-share-dump: range too short"); return; }
        const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (FILE* f = std::fopen(s->substr(eq + 1).c_str(), "wb")) {
            const int32_t hdr[3] = {m.frames, kShareBins, kShareFeatures};
            std::fwrite(hdr, sizeof hdr, 1, f);
            std::fwrite(m.features.data(), sizeof(float), m.features.size(), f);
            std::fwrite(m.share.data(), sizeof(float), m.share.size(), f);
            std::fclose(f);
        }
        Log("isolate-share-dump: %d frames x %d bins in %.2f s", m.frames, kShareBins, sec);
    }
    if (c.has("isolate-click-fit")) {
        const double sec = c.number("isolate-click-fit").value_or(-1);
        if (sec < 0) { c.fail("--isolate-click-fit: seconds"); return; }
        ip->scheduleFitClick(int(sec * 1000));
    }
    if (c.has("isolate-line")) {
        if (!ip->leadLineRange()) { c.fail("--isolate-line: no loop notes (fit first: --isolate-fit)"); return; }
        ip->filter().snap();
        Log("isolate-line: %s - %s, %s", FormatHz(ip->params().lowHz).c_str(), FormatHz(ip->params().highHz).c_str(), ip->bandSummary().c_str());
    }
    if (c.has("isolate-played")) {
        if (!ip->playedNotes()) { c.fail("--isolate-played: no band on the loop's notes (fit first: --isolate-fit)"); return; }
        ip->filter().snap();
        Log("isolate-played: %s - %s, %s", FormatHz(ip->params().lowHz).c_str(), FormatHz(ip->params().highHz).c_str(), ip->bandSummary().c_str());
    }
    // A fit (or the Lead preset's fit) must not undo --isolate-panel closed / --isolate-off.
    if (keepOff) {
        if (panel == "closed" && pp->isolateShown()) pp->showIsolate(false);
        if (ip->params().on) {
            Params q = ip->params();
            q.on = false;
            ip->setParams(q, false);
        }
    }
    if (auto s = c.str("isolate-keys")) {
        for (const auto& key : Split(*s, ",")) {
            std::string k = key;
            bool shift = false, ctrl = false;
            for (;;) {
                if (k.rfind("shift+", 0) == 0) { shift = true; k = k.substr(6); }
                else if (k.rfind("ctrl+", 0) == 0) { ctrl = true; k = k.substr(5); }
                else break;
            }
            if (k == "low" || k == "high") { ip->selectHandle(k == "high" ? 1 : 0); continue; }
            const int code = k == "left" ? WXK_LEFT : k == "right" ? WXK_RIGHT : k == "up" ? WXK_UP : k == "down" ? WXK_DOWN : k == "tab" ? WXK_TAB
                           : (k.size() == 1 && k[0] >= '1' && k[0] <= '0' + kMapSpots) ? int(k[0]) : 0;
            if (!code) { c.fail("--isolate-keys: unknown key '" + key + "' (low, high, left, right, up, down, tab, shift+, ctrl+)"); return; }
            if (!ip->sendSpectrumKey(code, shift, ctrl)) { c.fail("--isolate-keys: '" + key + "' is not a spectrum key"); return; }
        }
        ip->focusSpectrum();
        ip->filter().snap();
        Log("isolate-keys: %s - %s, %s", FormatHz(ip->params().lowHz).c_str(), FormatHz(ip->params().highHz).c_str(), ip->bandSummary().c_str());
    }

    if (auto s = c.str("isolate-view")) {
        if (*s != "map" && *s != "spectrum") { c.fail("--isolate-view: map | spectrum"); return; }
        ip->setView(*s == "map" ? IsolatePanel::View::Map : IsolatePanel::View::Spectrum);
    }
    if (auto s = c.str("isolate-map-contrast")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-map-contrast: on | off"); return; }
        ip->setMapContrast(*s == "on");
    }
    if (auto s = c.str("isolate-map-louder")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-map-louder: on | off"); return; }
        ip->setLouder(*s == "on");
    }
    if (auto s = c.str("isolate-map-big")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-map-big: on | off"); return; }
        if (!pp->isolateShown()) { const Params keep = ip->params(); pp->showIsolate(true); ip->setParams(keep, false); ip->filter().snap(); }
        if (!c.has("isolate-view")) ip->setView(IsolatePanel::View::Map);
        ip->setBigMap(*s == "on");
    }
    if (auto s = c.str("isolate-map-readout")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-map-readout: on | off"); return; }
        ip->mapView()->setForceReadout(*s == "on");
    }
    if (auto s = c.str("isolate-map-stem")) {
        DecodeResult r = DecodeAudioFile(*s);
        if (!r.audio) { c.fail("--isolate-map-stem: cannot read " + *s + ": " + r.error); return; }
        ip->setMapStemOverride(r.audio, 0);
    }
    if (c.has("isolate-map") || c.has("isolate-map-dump") || c.has("isolate-map-drag") || c.has("isolate-drag-test") || c.has("isolate-listen-spot") ||
        c.has("isolate-map-shot") || c.has("isolate-spot") || c.has("isolate-guide-use") || c.has("isolate-map-widen") ||
        c.has("isolate-map-keys")) {   // iteration 4: the map's keys act on the finished map (box 1 on from the guidance)
        if (!pp->isolateShown()) { const Params keep = ip->params(); pp->showIsolate(true); ip->setParams(keep, false); ip->filter().snap(); }
        if (!c.has("isolate-view")) ip->setView(IsolatePanel::View::Map);
        pp->Layout();
        wxTheApp->Yield(true);
        const SoloMap m = ip->buildMapNow();
        if (m.frames <= 0) { c.fail("--isolate-map: no map (load a song; the range must be longer than 50 ms)"); return; }
        Log("isolate-map: %.2f-%.2f s, %d x %d cells, %d frames, highlight from the %s; energy map %.3f s, guitar highlight %.3f s, finished %.3f s",
            FramesToSeconds(m.a), FramesToSeconds(m.b), m.cols, m.rows, m.frames, m.source.c_str(), m.firstSeconds, m.readySeconds, m.seconds);
        for (size_t i = 0; i < m.spots.size(); ++i)
            Log("isolate-map: spot %zu: %s - %s, stereo %s to %s, estimated %+.1f dB (guitar kept %.1f dB)", i + 1, FormatHz(m.spots[i].lowHz).c_str(),
                FormatHz(m.spots[i].highHz).c_str(), FormatPan(m.spots[i].panLo).c_str(), FormatPan(m.spots[i].panHi).c_str(), m.spots[i].gainDb, m.spots[i].keepDb);
        if (auto out = c.str("isolate-map-dump")) {
            std::ofstream o(std::filesystem::u8path(*out));
            auto arr = [&](const char* name, const std::vector<float>& v) {
                o << ",\n  \"" << name << "\": [";
                for (size_t i = 0; i < v.size(); ++i) { char b[32]; std::snprintf(b, sizeof b, "%s%.6g", i ? "," : "", v[i]); o << b; }
                o << "]";
            };
            char hdr[640];
            std::snprintf(hdr, sizeof hdr,
                          "{\n  \"rangeSec\": [%.4f, %.4f], \"start\": %lld, \"frames\": %d, \"hop\": %d, \"window\": %d, \"cols\": %d, \"rows\": %d, "
                          "\"loHz\": %.4f, \"hiHz\": %.4f, \"visibleDb\": %.1f, \"source\": \"%s\", \"firstSeconds\": %.4f, \"readySeconds\": %.4f, \"seconds\": %.4f, \"maxDb\": %.3f, "
                          "\"spotSeconds\": %.4f",
                          FramesToSeconds(m.a), FramesToSeconds(m.b), (long long)m.start, m.frames, m.hop, m.window, m.cols, m.rows, m.loHz, m.hiHz,
                          kMapVisibleDb, m.source.c_str(), m.firstSeconds, m.readySeconds, m.seconds, m.maxDb, m.spotSeconds);
            o << hdr;
            o << ",\n  \"spots\": [";
            for (size_t i = 0; i < m.spots.size(); ++i) {
                char b[256];
                std::snprintf(b, sizeof b, "%s{\"lowHz\": %.4f, \"highHz\": %.4f, \"panLo\": %.4f, \"panHi\": %.4f, \"gainDb\": %.3f, \"keepDb\": %.3f}", i ? ", " : "",
                              m.spots[i].lowHz, m.spots[i].highHz, m.spots[i].panLo, m.spots[i].panHi, m.spots[i].gainDb, m.spots[i].keepDb);
                o << b;
            }
            o << "]";
            arr("energy", m.energy);
            arr("highlight", m.highlight);
            arr("guitarFrac", m.guitarFrac);
            arr("contrast", m.contrast);
            arr("readyHighlight", m.readyHighlight);
            {   // the spot estimate (iteration 5: for the readout calibration and the spot study in eval/)
                auto arrD = [&](const char* name, const std::vector<double>& v) {
                    o << ",\n  \"" << name << "\": [";
                    for (size_t i = 0; i < v.size(); ++i) { char b[32]; std::snprintf(b, sizeof b, "%s%.6g", i ? "," : "", v[i]); o << b; }
                    o << "]";
                };
                o << ",\n  \"spotQ\": " << kSpotQ << ", \"spotBins\": " << kShareBins;
                arrD("spotG", m.spotG);
                arrD("spotR", m.spotR);
                arrD("readG", m.readG);    // round 9: the readout's estimate and the unsharpened guitar (the widening warning's study)
                arrD("readR", m.readR);
                arrD("plainG", m.plainG);
            }
            o << "\n}\n";
            Log("isolate-map-dump: %s", out->c_str());
        }
    }
    if (auto s = c.str("isolate-box-features")) {
        // round 12 (eval/range_study.py): the no-stem range of each box on this map and the features it is computed from
        const auto eq = s->find('=');
        if (eq == std::string::npos) { c.fail("--isolate-box-features: in=out"); return; }
        if (!pp->isolateShown()) { const Params keep = ip->params(); pp->showIsolate(true); ip->setParams(keep, false); ip->filter().snap(); }
        auto m = ip->soloMap();
        if (!m || !m->done) { ip->buildMapNow(); m = ip->soloMap(); }
        if (!m || !m->done) { c.fail("--isolate-box-features: no map"); return; }
        std::ifstream in(std::filesystem::u8path(s->substr(0, eq)));
        if (!in) { c.fail("--isolate-box-features: cannot read " + s->substr(0, eq)); return; }
        std::ofstream o(std::filesystem::u8path(s->substr(eq + 1)));
        o << "{\"source\": \"" << m->source << "\", \"stemView\": " << (m->stemView ? "true" : "false") << ", \"boxes\": [";
        std::string line;
        int n = 0;
        while (std::getline(in, line)) {
            double lo = 0, hi = 0, pl = -1, ph = 1;
            if (std::sscanf(line.c_str(), "%lf %lf %lf %lf", &lo, &hi, &pl, &ph) != 4) continue;
            double f[kGuessFeatures] = {};
            const bool okf = BoxGuessFeatures(*m, lo, hi, pl, ph, f);
            const GainGuess g = NoStemGainGuess(*m, lo, hi, pl, ph);
            char b[256];
            std::snprintf(b, sizeof b, "%s\n {\"box\": [%.4f, %.4f, %.4f, %.4f], \"ok\": %s, \"f\": [", n ? "," : "", lo, hi, pl, ph, okf ? "true" : "false");
            o << b;
            for (int i = 0; i < kGuessFeatures; ++i) { std::snprintf(b, sizeof b, "%s%.6f", i ? ", " : "", f[i]); o << b; }
            std::snprintf(b, sizeof b, "], \"guess\": {\"ok\": %s, \"useful\": %s, \"box1\": %s, \"estDb\": %.4f, \"loDb\": %.4f, \"hiDb\": %.4f, "
                          "\"shownLo\": %d, \"shownHi\": %d}}",
                          g.ok ? "true" : "false", g.useful ? "true" : "false", g.box1 ? "true" : "false", g.estDb, g.loDb,
                          g.hiDb, g.shownLo, g.shownHi);
            o << b;
            ++n;
        }
        o << "\n]}\n";
        Log("isolate-box-features: %d boxes", n);
    }
    if (c.has("isolate-map-background")) {
        if (!pp->isolateShown()) { const Params keep = ip->params(); pp->showIsolate(true); ip->setParams(keep, false); ip->filter().snap(); }
        ip->setView(IsolatePanel::View::Map);
        ip->requestMap(true);
        Log("isolate-map: building in the background");
    }
    if (auto s = c.str("isolate-spot")) {
        double n = 0;
        if (!ParseNum(*s, n) || n < 1 || n > kMapSpots) { c.fail("--isolate-spot: 1.." + std::to_string(kMapSpots)); return; }
        if (!ip->mapView()->simulateSpotClick(int(n) - 1)) { c.fail("--isolate-spot: the map has no spot " + *s); return; }
        ip->filter().snap();
        const Params q = ip->params();
        Log("isolate-spot: spot %d -> region %s - %s, stereo %s", int(n), FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width");
    }
    if (c.has("isolate-guide-use")) {   // round 9: Use box 1 / Keep box 1; round 10: the card has no button for it, the same call
        pp->Layout();
        wxTheApp->Yield(true);
        if (!ip->guiding() || !ip->guideCard() || !ip->guideCard()->IsShownOnScreen() || !ip->useGuideBox()) {
            c.fail("--isolate-guide-use: the guidance is not shown (no spots, or a box is already chosen)");
            return;
        }
        ip->filter().snap();
        const Params q = ip->params();
        Log("isolate-guide-use: region %s - %s, stereo %s", FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width");
    }
    if (auto s = c.str("isolate-refine")) {   // round 12: the Refine group
        if (*s != "open" && *s != "closed" && *s != "click") { c.fail("--isolate-refine: open | closed | click"); return; }
        if (!pp->isolateShown()) { const Params keep = ip->params(); pp->showIsolate(true); ip->setParams(keep, false); ip->filter().snap(); }
        if (*s == "click") {
            ui::Button* b = ip->refineButton();
            wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
            ev.SetEventObject(b);
            b->ProcessWindowEvent(ev);
        } else if ((*s == "open") != ip->refineOpen()) {
            ip->setRefineOpen(*s == "open");
        }
        pp->Layout();
        wxTheApp->Yield(true);
        Log("isolate-refine: %s", ip->refineOpen() ? "open" : "closed");
    }
    if (c.has("isolate-separate")) {   // round 10: a click on the separation control shown now
        pp->Layout();
        wxTheApp->Yield(true);
        ui::Button* b = ip->separateButton();
        if (!b || !b->IsEnabled()) { c.fail("--isolate-separate: no separation control is shown (the stems exist, or no song)"); return; }
        wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
        ev.SetEventObject(b);
        b->ProcessWindowEvent(ev);
        Log("isolate-separate: clicked '%s'", b->GetLabel().utf8_string().c_str());
    }
    if (c.has("isolate-cancel-after")) {   // round 12: the card's Cancel, through its button's handler, N s after the separation started
        const double sec = c.number("isolate-cancel-after").value_or(-1);
        if (sec < 0) { c.fail("--isolate-cancel-after: seconds"); return; }
        auto* t = new wxTimer();
        t->Bind(wxEVT_TIMER, [ip, t](wxTimerEvent&) {
            ui::Button* b = ip->cancelSeparationButton();
            if (b && b->IsShownOnScreen()) {
                wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
                ev.SetEventObject(b);
                b->ProcessWindowEvent(ev);
                Log("isolate-cancel-after: clicked Cancel");
            } else {
                Log("isolate-cancel-after: no Cancel shown (not separating)");
            }
            t->Stop();
        });
        t->StartOnce(int(sec * 1000));
    }
    if (auto s = c.str("isolate-map-drag")) {
        for (const auto& item : Split(*s, ",")) {
            std::string it = Trim(item);
            bool shift = false;
            if (!it.empty() && it.back() == '!') { shift = true; it.pop_back(); }   // "!": Shift held (no snap)
            int steps = 8;
            const auto colon = it.rfind(':');
            if (colon != std::string::npos) {
                double n = 0;
                if (!ParseNum(it.substr(colon + 1), n) || n < 1) { c.fail("--isolate-map-drag: bad steps in '" + item + "'"); return; }
                steps = int(n);
                it = it.substr(0, colon);
            }
            const auto gt = it.find('>');
            double h0 = 0, p0 = 0, h1 = 0, p1 = 0;
            auto pt = [&](const std::string& t, double& hz, double& pan) {
                const auto at = t.find('@');
                return at != std::string::npos && ParseHz(Trim(t.substr(0, at)), hz) && ParseNum(Trim(t.substr(at + 1)), pan);
            };
            if (gt == std::string::npos || !pt(it.substr(0, gt), h0, p0) || !pt(it.substr(gt + 1), h1, p1)) {
                c.fail("--isolate-map-drag: want HZ@PAN>HZ@PAN[:steps][!], got '" + item + "'");
                return;
            }
            ip->simulateMapDrag(h0, p0, h1, p1, steps, shift);
        }
        ip->filter().snap();
        const Params q = ip->params();
        Log("isolate-map-drag: region %s - %s, stereo %s (last gesture %d)", FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width", int(ip->mapView()->lastDrag()));
    }
    if (auto s = c.str("isolate-map-widen")) {
        // round 9: the high edge dragged S semitones through the map's own handlers (Snap as set), pressed at the box's middle
        double st = 0, steps = 12;
        const auto colon = s->find(':');
        if (!ParseNum(s->substr(0, colon), st) || st == 0 || (colon != std::string::npos && (!ParseNum(s->substr(colon + 1), steps) || steps < 1))) {
            c.fail("--isolate-map-widen: S[:steps], S semitones (not 0)");
            return;
        }
        // iteration 4: box 1 on from the guidance is a box (its edge is dragged; that ends the guidance)
        if (ip->guiding() && !ip->guideBoxOn()) { c.fail("--isolate-map-widen: no box drawn yet (add --isolate-spot 1 or --isolate-guide-use)"); return; }
        const Params q0 = ip->params();
        const double pan = q0.panOn ? 0.5 * (q0.panLo + q0.panHi) : 0.0;
        ip->simulateMapDrag(q0.highHz, pan, q0.highHz * std::exp2(st / 12.0), pan, int(steps));
        ip->filter().snap();
        const Params q = ip->params();
        double g = 0, k = 0;
        const bool warn = ip->widenWarning(&g, &k);
        Log("isolate-map-widen: high edge %s -> %s (gesture %d); region %s - %s, stereo %s; estimate %+.1f dB, keeps %.1f dB; widening warning %s",
            FormatHz(q0.highHz).c_str(), FormatHz(q.highHz).c_str(), int(ip->mapView()->lastDrag()), FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width", g, k, warn ? "SHOWN" : "not shown");
    }
    if (auto s = c.str("isolate-map-keys")) {
        for (const auto& key : Split(*s, ",")) {
            std::string k = Trim(key);
            bool shift = false, ctrl = false;
            for (;;) {
                if (k.rfind("shift+", 0) == 0) { shift = true; k = k.substr(6); }
                else if (k.rfind("ctrl+", 0) == 0) { ctrl = true; k = k.substr(5); }
                else break;
            }
            if (k == "low" || k == "high" || k == "left-edge" || k == "right-edge") {
                ip->selectEdge(k == "low" ? 0 : k == "high" ? 1 : k == "left-edge" ? 2 : 3);
                continue;
            }
            const int code = k == "left" ? WXK_LEFT : k == "right" ? WXK_RIGHT : k == "up" ? WXK_UP : k == "down" ? WXK_DOWN : k == "tab" ? WXK_TAB
                           : k == "backspace" ? WXK_BACK : (k.size() == 1 && k[0] >= '1' && k[0] <= '0' + kMapSpots) ? int(k[0]) : 0;
            if (!code || !ip->sendMapKey(code, shift, ctrl)) { c.fail("--isolate-map-keys: unknown key '" + key + "'"); return; }
        }
        ip->focusMap();
        ip->mapView()->setShowFocus(true);   // iteration 8: screenshots show the fine-adjust hint as the user sees it (focus)
        ip->filter().snap();
        const Params q = ip->params();
        Log("isolate-map-keys: region %s - %s, stereo %s, edge %d selected", FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width", ip->selectedEdge());
    }
    // iteration 2: after the map's keys (a widening by arrow keys, then Step back)
    if (c.has("isolate-step-back") || c.has("isolate-keep-wider")) {
        const bool back = c.has("isolate-step-back");
        if (!ip->stepRef().valid && !ip->stemState()) { c.fail("--isolate-step-back / --isolate-keep-wider: no box to step back to"); return; }
        const bool clicked = ip->mapView()->simulateWarnClick(back);
        if (!clicked) {   // no callout (no warning): Backspace / accept, the same functions
            if (back) ip->sendMapKey(WXK_BACK, false, false);
            else ip->keepWider();
        }
        ip->filter().snap();
        const Params q = ip->params();
        Log("isolate-%s: %s; region %s - %s, stereo %s", back ? "step-back" : "keep-wider", clicked ? "clicked the callout's button" : "no callout shown (key / call)",
            FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(), q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width");
    }
    if (auto s = c.str("isolate-click")) {   // round 12: any control by its report name (RefineJson), through its own handler
        for (const auto& item : Split(*s, ",")) {
            const std::string want = Trim(item);
            wxWindow* hit = nullptr;
            for (const auto& [w, place] : ip->controlPlaces())
                if (ip->controlName(w) == want) hit = w;
            if (!hit) { c.fail("--isolate-click: no control named '" + want + "'"); return; }
            if (auto* sw = dynamic_cast<ui::Switch*>(hit)) {
                wxCommandEvent ev(wxEVT_CHECKBOX, sw->GetId());
                const bool now = sw == ip->onSwitch() ? ip->isOn() : sw->GetValue();   // the On switch: the state it stands for
                ev.SetInt(now ? 0 : 1);
                ev.SetEventObject(sw);
                sw->SetValue(!now);
                sw->ProcessWindowEvent(ev);
            } else if (auto* sl = dynamic_cast<ui::Slider*>(hit)) {
                wxCommandEvent ev(wxEVT_SLIDER, sl->GetId());
                ev.SetInt(sl->GetValue() == -40 ? -20 : -40);
                ev.SetEventObject(sl);
                sl->ProcessWindowEvent(ev);
            } else if (auto* sg = dynamic_cast<ui::Segmented*>(hit)) {
                wxCommandEvent ev(wxEVT_RADIOBUTTON, sg->GetId());
                ev.SetInt(sg->GetSelection() == 0 ? 1 : 0);
                ev.SetEventObject(sg);
                sg->ProcessWindowEvent(ev);
            } else {
                wxCommandEvent ev(wxEVT_BUTTON, hit->GetId());
                ev.SetEventObject(hit);
                hit->ProcessWindowEvent(ev);
            }
            wxTheApp->Yield(true);
            const Params q = ip->params();
            Log("isolate-click: '%s' -> on %d, band %s - %s, pan %s, rest %.0f%s, fuller %d, harmonics %d, removed %d, stemMask %d, louder %d, bigMap %d, "
                "view %s, snap %d, refine %d", want.c_str(), int(q.on), FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
                q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full", q.amountDb, q.mute ? " (muted)" : "", int(q.fuller),
                int(q.harmonics), int(q.removed), int(q.stemMask), int(ip->louder()), int(ip->bigMap()),
                ip->view() == IsolatePanel::View::Map ? "map" : "spectrum", int(ip->snap()), int(ip->refineOpen()));
        }
        ip->filter().snap();
    }
    if (c.has("isolate-card-step-back")) {   // round 12: the status card's Step back, through its button's handler
        pp->Layout();
        wxTheApp->Yield(true);
        if (ip->guideCard()) { ip->guideCard()->Refresh(false); ip->guideCard()->Update(); }
        ui::Button* b = ip->stepBackButton();
        if (!b || !b->IsShownOnScreen()) { c.fail("--isolate-card-step-back: the card shows no Step back"); return; }
        wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
        ev.SetEventObject(b);
        b->ProcessWindowEvent(ev);
        ip->filter().snap();
        const Params q = ip->params();
        Log("isolate-card-step-back: region %s - %s, stereo %s", FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width");
    }
    if (auto s = c.str("isolate-removed")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-removed: on | off"); return; }
        ip->setRemoved(*s == "on");
        ip->filter().snap();
    }
    if (auto s = c.str("isolate-listen-spot")) {
        const auto at = s->find('@');
        double hz = 0, pan = 0;
        if (at == std::string::npos || !ParseHz(s->substr(0, at), hz) || !ParseNum(s->substr(at + 1), pan)) { c.fail("--isolate-listen-spot: HZ@PAN"); return; }
        ip->mapView()->simulatePress(hz, pan, false, true);
        if (!c.has("play")) AppContext::Get().engine().pause();   // scripted: no sound unless --play
        ip->filter().snap();
        Log("isolate-listen-spot: hearing %s %s", FormatHz(hz).c_str(), FormatPan(pan).c_str());
    }
    if (auto s = c.str("isolate-map-shot")) {
        int w = 1600, h = 900;
        if (auto z = c.str("isolate-map-shot-size")) {
            if (std::sscanf(z->c_str(), "%dx%d", &w, &h) != 2 || w < 200 || h < 120) { c.fail("--isolate-map-shot-size: WxH, e.g. 1600x900"); return; }
        }
        if (!ip->soloMap()) ip->buildMapNow();
        { double kd = 0; ip->stemBoxKept(kd, true); }   // round 11 iteration 2: the readout's measured share, as the app shows it a moment later
        if (c.has("isolate-map-keys")) ip->mapView()->setShowFocus(true);   // the fine-adjust hint as the user sees it
        if (!ip->mapView()->saveImage(wxString::FromUTF8(*s), wxSize(w, h))) { c.fail("--isolate-map-shot: cannot write " + *s); return; }
        Log("isolate-map-shot: %dx%d -> %s", w, h, s->c_str());
    }
    if (auto s = c.str("isolate-drag-test")) {
        const LiveKind k = *s == "stereo" ? LiveKind::Stereo : *s == "removed" ? LiveKind::Removed : *s == "spot" ? LiveKind::Spot : *s == "stem" ? LiveKind::Stem : LiveKind::Region;
        if (*s != "region" && *s != "stereo" && *s != "removed" && *s != "spot" && *s != "stem") { c.fail("--isolate-drag-test: region | stereo | removed | spot | stem"); return; }
        if (!DragLatencyTest(c, ip, k)) return;
    }

    if (auto s = c.str("isolate-apply")) {
        if (!c.app.track()) { c.fail("--isolate-apply needs --load"); return; }
        if (!ApplyFiles(ip->params(), c.app.track(), *s, err, nullptr, ip->filter().guitarStem(), ip->filter().guitarStemOffset())) { c.fail("--isolate-apply: " + err); return; }
        Log("isolate-apply: done");
    }
    if (auto s = c.str("isolate-batch")) {
        if (!c.app.track()) { c.fail("--isolate-batch needs --load"); return; }
        std::ifstream f(std::filesystem::u8path(*s));
        if (!f) { c.fail("--isolate-batch: cannot read " + *s); return; }
        std::string line;
        int n = 0;
        std::map<std::pair<int64_t, int64_t>, std::shared_ptr<const HarmShareGrid>> grids;   // per harmshare range
        while (std::getline(f, line)) {
            line = Trim(line);
            if (line.empty() || line[0] == '#') continue;
            const auto bar = line.find('|');
            if (bar == std::string::npos) { c.fail("--isolate-batch: line without '|': " + line); return; }
            Params q;
            double sa = -1, sb = -1;
            if (!ParseSpec(Trim(line.substr(0, bar)), q, err, &sa, &sb)) { c.fail("--isolate-batch: " + err + " in: " + line); return; }
            std::shared_ptr<const HarmShareGrid> grid;
            if (sb > sa) {
                const auto key = std::make_pair(SecondsToFrames(sa), SecondsToFrames(sb));
                if (!grids.count(key)) {
                    ShareMap m;
                    if (!EstimateGuitarShare(*c.app.track(), key.first, key.second, m)) { c.fail("--isolate-batch: harmshare range too short"); return; }
                    grids[key] = MakeHarmShareGrid(m);
                }
                grid = grids[key];
            }
            if (!ApplyFiles(q, c.app.track(), line.substr(bar + 1), err, grid, ip->filter().guitarStem(), ip->filter().guitarStemOffset())) { c.fail("--isolate-batch: " + err); return; }
            ++n;
        }
        Log("isolate-batch: %d settings applied", n);
    }
    // Iteration 5: a screenshot of the open panel in Map view waits for the finished map (its spots), like the
    // waveform's spectral views wait for their analysis; nothing else changes (no region, no setting).
    if (c.has("screenshot") && pp->isolateShown() && ip->view() == IsolatePanel::View::Map) {
        const auto have = ip->soloMap();
        if (!have || !have->done) {
            const SoloMap m = ip->buildMapNow();
            Log("isolate-map: built for the screenshot (%s, %zu spots, finished %.3f s)", m.source.c_str(), m.spots.size(), m.seconds);
        }
        { double kd = 0; ip->stemBoxKept(kd, true); }   // round 11 iteration 2: the readout's measured share
        pp->Layout();
        wxTheApp->Yield(true);
    }
    if (c.has("isolate-selftest")) SelfTest(c);
    if (auto s = c.str("isolate-report")) {
        { double kd = 0; ip->stemBoxKept(kd, true); }   // round 11 iteration 2: the readout's measured share
        std::ofstream o(std::filesystem::u8path(*s));
        o << "{\n  \"params\": " << ParamsJson(ip->params()) << ",\n  \"panelOpen\": " << (pp->isolateShown() ? "true" : "false")
          << ",\n  \"guitarStemAvailable\": " << (ip->stemAvailable() ? "true" : "false") << ",\n  \"matchingPreset\": \"" << ip->matchingPreset()
          << "\",\n  \"addedLatencyMs\": 0,\n  \"stftWindow\": " << IsolateFilter::kN << ",\n  \"stftHop\": " << IsolateFilter::kHop
          << ",\n  \"harmFollowsGuitar\": " << (ip->filter().hasHarmShare() ? "true" : "false")
          << ",\n  \"view\": \"" << (ip->view() == IsolatePanel::View::Map ? "map" : "spectrum") << "\""
          << ",\n  \"removed\": " << (ip->removed() ? "true" : "false") << ",\n  \"spotListening\": " << (ip->spotListening() ? "true" : "false")
          << ",\n  \"mapStage\": " << ip->mapView()->shownStage()
          << ",\n  \"guiding\": " << (ip->guiding() ? "true" : "false") << ",\n  \"bigMap\": " << (ip->bigMap() ? "true" : "false")
          << ",\n  \"layout\": " << MapLayoutJson(c, ip)
          << ",\n  \"guide\": " << GuideJson(c, ip) << ",\n  \"stepBack\": " << StepBackJson(ip) << ",\n  \"panelFit\": " << PanelFitJson(c, ip)
          << ",\n  \"regionEstimate\": " << RegionEstimateJson(ip) << ",\n  \"stem\": " << StemJson(c, ip) << ",\n  \"texts\": " << TextsJson(ip)
          << ",\n  \"refine\": " << RefineJson(c, ip) << ",\n  \"noStemRange\": " << RangeJson(ip) << ",\n  \"separation\": " << ProgressJson(c, ip)
          << ",\n  \"snap\": " << (ip->snap() ? "true" : "false") << ",\n  \"band\": \"" << ip->bandSummary() << "\",\n  \"notesInBand\": \""
          << ip->notesSummary() << "\"";
        const FitResult& r = ip->lastFit();
        if (r.ok) {
            char fb[512];
            std::snprintf(fb, sizeof fb,
                          ",\n  \"fit\": {\"lowHz\": %.4f, \"highHz\": %.4f, \"source\": \"%s\", \"rangeSec\": [%.3f, %.3f], \"analyzedSec\": [%.3f, %.3f], "
                          "\"estGainDb\": %.2f, \"estKeepDb\": %.2f, \"seconds\": %.2f, \"firstSeconds\": %.2f, \"pieces\": %d, "
                          "\"playedLowHz\": %.4f, \"playedHighHz\": %.4f, \"notes\": [",
                          r.lowHz, r.highHz, r.source.c_str(), FramesToSeconds(r.a), FramesToSeconds(r.b), FramesToSeconds(r.wa), FramesToSeconds(r.wb),
                          r.estGainDb, r.estKeepDb, r.seconds, r.firstSeconds, r.pieces, r.playedLowHz, r.playedHighHz);
            o << fb;
            for (size_t i = 0; i < r.notes.size(); ++i)
                o << (i ? ", " : "") << "{\"note\": \"" << NoteLabel(r.notes[i].midi) << "\", \"share\": " << r.notes[i].share << "}";
            o << "]}";
        }
        o << "\n}\n";
        Log("isolate-report: %s", s->c_str());
    }
}

} // namespace

const CliModule kIsolateCli{"isolate", &Register, &Apply};

} // namespace rm
