// Isolate piece CLI flags ("Tune in" since round 13): headless tests, measurements and real-input hooks. Owned by: isolate piece.
//
//   --isolate <spec>          Tune in on with a box: "f=700-5000,amount=-40" (keys: f=LO-HI, low=, high= (Hz or notes),
//                             amount=<dB 0..-60>|mute, edge=<octaves>, pan=LO..HI, part=mix|guitar|bass|drums|vocals|piano|other,
//                             fuller, octaves (harm), harmdb=, removed, off)
//   --isolate-region <LO-HI@PL..PR>   the box: band LO-HI Hz and stereo position PL..PR (-1..1)
//   --isolate-pan <LO..HI|off>        the box's stereo range
//   --isolate-part <name>             listen through the mix or a separated part (needs the song's stems: add --stems-wait)
//   --isolate-off / --isolate-panel open|closed
//   --isolate-sweep / --isolate-apply / --isolate-batch   renders and measurements (see ARCHITECTURE.md)
//   --isolate-map / --isolate-map-dump <json> / --isolate-map-big on|off
//   --isolate-map-drag "HZ@PAN>HZ@PAN[:steps][!][^],..."   drags through the map's mouse handlers (! Shift, ^ Ctrl)
//   --isolate-map-click / --isolate-map-dclick <HZ@PAN> / --isolate-map-wheel "HZ@PAN:steps[:shift|ctrl|alt...],..."
//   --isolate-map-keys <list>         keys to the map: left, right, up, down, pageup, pagedown, plus, minus, home, backspace
//                                     with shift+ / ctrl+ / alt+
//   --isolate-hover <HZ@PAN>          a simulated pointer over the map (its readout, screenshots)
//   --isolate-type "low=A4,high=1.2k,left=L40,right=R20"   type into the box's fields and press Enter
//   --isolate-step-back / --isolate-whole / --isolate-removed on|off / --isolate-listen-spot <HZ@PAN> / --isolate-snap on|off
//   --isolate-refine open|closed|click / --isolate-click <names> / --isolate-separate / --isolate-cancel-after <s>
//   --isolate-live-report <file> / --isolate-report <json> / --isolate-selftest
//   --isolate-drag-test region|stereo|removed|spot|part|wheel|keys (+ --isolate-drag-wav <wav>)
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "isolate/FocusMapView.h"
#include "isolate/FocusStage.h"
#include "isolate/IsolatePanel.h"
#include "loop/LoopControls.h"
#include "rt/RtThread.h"
#include "waveform/WaveformPanel.h"
#include "ui/Widgets.h"

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/utils.h>
#include <wx/textctrl.h>
#include <wx/timer.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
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
    // "700-5000", "A4-A5" (a '-' that starts a cent offset or a negative octave stays with its note)
    for (size_t d = s.find('-'); d != std::string::npos; d = s.find('-', d + 1)) {
        double a = 0, b = 0;
        if (ParseHzOrNote(s.substr(0, d), a) && ParseHzOrNote(s.substr(d + 1), b) && a <= b) { lo = a; hi = b; return true; }
    }
    return false;
}

bool ParsePanRange(const std::string& s, double& lo, double& hi)
{
    const auto d = s.find("..");
    if (d == std::string::npos) return false;
    if (!ParsePan(s.substr(0, d), lo) || !ParsePan(s.substr(d + 2), hi)) return false;
    return lo >= -1.0 && hi <= 1.0 && lo < hi;
}

bool ParsePoint(const std::string& t, double& hz, double& pan)
{
    const auto at = t.find('@');
    return at != std::string::npos && ParseHzOrNote(Trim(t.substr(0, at)), hz) && ParsePan(Trim(t.substr(at + 1)), pan);
}

bool On(const std::string& v) { return v.empty() || v == "on" || v == "1" || v == "true"; }

// "f=700-5000,amount=-40,pan=-0.2..0.4,edge=0.17,part=bass,octaves,off"
bool ParseSpec(const std::string& spec, Params& p, std::string& err)
{
    p.on = true;
    for (const auto& item : Split(spec, ",")) {
        const auto eq = item.find('=');
        const std::string k = Trim(item.substr(0, eq)), v = eq == std::string::npos ? "" : Trim(item.substr(eq + 1));
        double x = 0;
        if (k == "f" || k == "band") {
            if (!ParseBand(v, p.lowHz, p.highHz)) { err = "bad band '" + v + "' (want LO-HI in Hz or notes, e.g. 700-5000, 0.7k-5k, A3-E5)"; return false; }
        } else if (k == "low" || k == "lo") {
            if (!ParseHzOrNote(v, p.lowHz)) { err = "bad low '" + v + "'"; return false; }
        } else if (k == "high" || k == "hi") {
            if (!ParseHzOrNote(v, p.highHz)) { err = "bad high '" + v + "'"; return false; }
        } else if (k == "amount" || k == "rest") {
            if (v == "mute" || v == "off") { p.mute = true; continue; }
            if (!ParseNum(v, x) || x > 0 || x < kMinAmountDb) { err = "bad amount '" + v + "' (0 to -60 dB, or mute)"; return false; }
            p.amountDb = x;
            p.mute = false;
        } else if (k == "edge") {
            if (!ParseNum(v, x) || x < 0.02 || x > 2) { err = "bad edge '" + v + "' (octaves, 0.02..2)"; return false; }
            p.edgeOct = x;
        } else if (k == "pan") {
            if (v == "off") { p.panOn = false; p.panLo = -1; p.panHi = 1; continue; }
            if (!ParsePanRange(v, p.panLo, p.panHi)) { err = "bad pan '" + v + "' (want LO..HI within -1..1, or L40..R20)"; return false; }
            p.panOn = !(p.panLo <= -1.0 && p.panHi >= 1.0);
        } else if (k == "part" || k == "source") {
            const int m = ParseParts(v);   // round 15: one or more, e.g. part=piano+other
            if (m < 0) { err = "unknown part '" + v + "' (mix, guitar, bass, drums, vocals, piano, other; several joined by +)"; return false; }
            p.parts = m;
            p.useStem = m != 0;
        } else if (k == "stem") {   // the round 6 spelling: the guitar's stem (on / off only; round 14: stem=mask, the
                                    // removed guitar-share mask, is refused instead of falling back to the mix)
            if (!On(v) && v != "off" && v != "0" && v != "false") { err = "bad stem '" + v + "' (on or off; stem=mask was removed)"; return false; }
            p.parts = On(v) ? PartBit(1) : 0;
            p.useStem = p.parts != 0;
        } else if (k == "fuller" || k == "tone") {
            p.fuller = On(v);
        } else if (k == "removed") {
            p.removed = On(v);
        } else if (k == "harm" || k == "harmonics" || k == "octaves") {
            p.harmonics = On(v);
        } else if (k == "harmdb") {
            if (!ParseNum(v, x) || x > 0 || x < kMinAmountDb) { err = "bad harmdb '" + v + "' (0 to -60 dB)"; return false; }
            p.harmDb = x;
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
    char b[640];
    std::snprintf(b, sizeof b,
                  "{\"on\": %s, \"lowHz\": %.4f, \"highHz\": %.4f, \"amountDb\": %.2f, \"mute\": %s, \"panOn\": %s, \"panLo\": %.4f, "
                  "\"panHi\": %.4f, \"part\": \"%s\", \"useStem\": %s, \"edgeOct\": %.4f, \"fuller\": %s, \"octaves\": %s, \"harmDb\": %.1f, "
                  "\"removed\": %s}",
                  p.on ? "true" : "false", p.lowHz, p.highHz, p.amountDb, p.mute ? "true" : "false", p.panOn ? "true" : "false", p.panLo,
                  p.panHi, PartsName(p.parts).c_str(), p.useStem ? "true" : "false", p.edgeOct, p.fuller ? "true" : "false",
                  p.harmonics ? "true" : "false", p.harmDb, p.removed ? "true" : "false");
    return b;
}

std::string JsStr(const wxString& w)
{
    std::string o = "\"";
    for (char ch : w.utf8_string()) {
        if (ch == '"' || ch == '\\') { o += '\\'; o += ch; }
        else if (static_cast<unsigned char>(ch) < 0x20) o += ' ';
        else o += ch;
    }
    return o + "\"";
}

// The part stem (or the sum of the parts) the panel has for p.parts (null = the mix).
AudioDataPtr PartStemFor(IsolatePanel* ip, const Params& p)
{
    if (!p.parts || !ip->partsAvailable(p.parts)) return nullptr;
    return ip->partsAudio(p.parts);   // one part's stem, or the sum the filter plays for several (built here for the measurement)
}

bool ApplyFiles(const Params& p, const AudioDataPtr& mix, const std::string& list, std::string& err, AudioDataPtr stem, int64_t stemOffset)
{
    if (p.parts && !stem) { err = "part=" + PartsName(p.parts) + " needs the song's stems (add --stems-wait)"; return false; }
    Params q = p;
    q.useStem = p.parts != 0;
    for (const auto& pair : Split(list, ",;")) {
        const auto eq = pair.find('=');
        if (eq == std::string::npos) { err = "bad pair '" + pair + "' (want in.wav=out.wav)"; return false; }
        const std::string in = Trim(pair.substr(0, eq)), out = Trim(pair.substr(eq + 1));
        DecodeResult r = DecodeAudioFile(in);
        if (!r.audio) { err = "cannot read " + in + ": " + r.error; return false; }
        std::vector<float> y = ApplyMaskOffline(q, mix, r.audio, stem, stemOffset);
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

bool Near(double a, double b, double rel) { return std::abs(a - b) <= rel * std::abs(b) + 1e-9; }

void NumericTests(CliContext& c, Tester& t)
{
    const double sr = kEngineSampleRate;
    const double kPi = 3.14159265358979;
    char buf[400];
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
    // 2. On at 0 dB: perfect reconstruction, sequential and random access.
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 3), [&](int64_t i, float& l, float& r) {
            l = float(0.5 * std::sin(2 * kPi * 330 * i / sr) + 0.2 * std::sin(2 * kPi * 4100 * i / sr));
            r = float(0.4 * std::sin(2 * kPi * 97 * i / sr + 1) + 0.3 * std::sin(2 * kPi * 9000 * i / sr));
        });
        IsolateFilter f;
        Params p;
        p.on = true;
        p.lowHz = 250;
        p.highHz = 3150;
        p.amountDb = 0;
        f.setParams(p);
        f.snap();
        std::vector<float> y = RunFilter(f, a);
        double err = 0;
        for (size_t i = 0; i < y.size(); ++i) err = std::max(err, double(std::abs(y[i] - a->samples[i])));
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
    // 3. Band: tones inside kept at unity, outside down by the rest level (and muted).
    {
        AudioDataPtr a = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) {
            l = r = float(0.25 * (std::sin(2 * kPi * 100 * i / sr) + std::sin(2 * kPi * 1000 * i / sr) + std::sin(2 * kPi * 8000 * i / sr)));
        });
        const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
        const double ref = 20 * std::log10(0.25);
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
            const double in = ToneDb(y, 0, 1000, s0, s1) - ref, lo = ToneDb(y, 0, 100, s0, s1) - ref, hi = ToneDb(y, 1, 8000, s0, s1) - ref;
            std::snprintf(buf, sizeof buf, "box 500-2000 Hz, rest %.0f dB: 1 kHz %+.2f dB, 100 Hz %+.1f dB, 8 kHz %+.1f dB", amount, in, lo, hi);
            t.check(std::abs(in) < 0.3 && std::abs(lo - amount) < 1.5 && std::abs(hi - amount) < 1.5, "the box keeps inside, turns the rest down", buf);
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
        const double lo = ToneDb(y, 0, 100, s0, s1) - ref, hi = ToneDb(y, 0, 8000, s0, s1) - ref, in = ToneDb(y, 0, 1000, s0, s1) - ref;
        std::snprintf(buf, sizeof buf, "1 kHz %+.2f dB, 100 Hz %+.1f dB, 8 kHz %+.1f dB", in, lo, hi);
        t.check(std::abs(in) < 0.3 && lo < -80 && hi < -80, "Mute silences outside the box", buf);
    }
    // 3b. Switched on while playing, then a seek back before the switch-on point: that audio is focused too.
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
        IsolateFilter f;
        Params p;
        p.on = false;
        p.lowHz = 500;
        p.highHz = 2000;
        f.setParams(p);
        BufferSource src(a);
        std::vector<float> y(a->samples.size());
        const int64_t onAt = int64_t(sr * 3);
        read(f, src, y, 0, onAt);
        p.on = true;
        f.setParams(p);
        read(f, src, y, onAt, onAt + int64_t(sr * 0.25));
        const int64_t back = int64_t(sr * 0.5);
        read(f, src, y, back, back + int64_t(sr * 0.75));
        const int64_t m0 = back + int64_t(sr * 0.25), m1 = back + int64_t(sr * 0.75);
        const double in = ToneDb(y, 0, 1000, m0, m1) - ref, out = ToneDb(y, 0, 8000, m0, m1) - ref;
        std::snprintf(buf, sizeof buf, "seek back to 0.5 s after switching on at 3.0 s: 1 kHz %+.2f dB, 8 kHz %+.1f dB", in, out);
        t.check(std::abs(in) < 0.5 && out < -30.0, "focuses audio before the switch-on point after going back", buf);
    }
    // 4. Stereo range: a right-panned tone kept, a left-panned tone in the same band turned down.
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
        p.panOn = true;
        p.panLo = 0.3;
        p.panHi = 1.0;
        f.setParams(p);
        f.snap();
        auto y = RunFilter(f, a);
        const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
        const double ref = 20 * std::log10(0.3);
        const double right = ToneDb(y, 1, 1500, s0, s1) - ref, left = ToneDb(y, 0, 1000, s0, s1) - ref;
        std::snprintf(buf, sizeof buf, "stereo R 30%%..R 100%%: right tone %+.2f dB, left tone %+.1f dB", right, left);
        t.check(std::abs(right) < 0.5 && left < -35, "the stereo range keeps its side only", buf);
    }
    // 4b. Listening through a part: the box plays the part (its own stereo position), the rest of the mix at the rest level;
    //     the measurement path (complex ratio part / mix per channel) splits the output exactly between sources that sum
    //     to the mix.
    {
        auto g1 = [&](int64_t i) { return 0.3 * std::sin(2 * kPi * 700 * i / sr); };
        auto g2 = [&](int64_t i) { return 0.3 * std::sin(2 * kPi * 2000 * i / sr); };
        auto o = [&](int64_t i) { return 0.3 * std::sin(2 * kPi * 300 * i / sr); };
        AudioDataPtr mix = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) { l = float(g1(i) + o(i)); r = float(g2(i) + o(i)); });
        AudioDataPtr stem = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) { l = float(g1(i)); r = float(g2(i)); });
        AudioDataPtr rest = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) { l = r = float(o(i)); });
        const int64_t s0 = int64_t(sr / 2), s1 = int64_t(sr * 3 / 2);
        const double ref = 20 * std::log10(0.3);
        IsolateFilter f;
        Params p;
        p.on = true;
        p.lowHz = kMinHz;
        p.highHz = kMaxHz;
        p.useStem = true;
        p.parts = PartBit(1);
        const double lvl = PartLevel(*stem, 0, *mix);   // the part's Rest level is under its own loudness
        f.setPartStem(stem, 0, lvl);
        f.setParams(p);
        f.snap();
        auto y = RunFilter(f, mix);
        const double a1 = ToneDb(y, 0, 700, s0, s1) - ref, a2 = ToneDb(y, 1, 2000, s0, s1) - ref, ao = ToneDb(y, 0, 300, s0, s1) - ref;
        double num = 0, d1 = 0, d2 = 0;
        for (int64_t i = s0 * 2; i < s1 * 2; ++i) { num += y[size_t(i)] * stem->samples[size_t(i)]; d1 += double(y[size_t(i)]) * y[size_t(i)]; d2 += double(stem->samples[size_t(i)]) * stem->samples[size_t(i)]; }
        const double corr = num / std::sqrt(d1 * d2);
        IsolateFilter f2;
        p.panOn = true;
        p.panLo = -1.0;
        p.panHi = -0.4;
        f2.setPartStem(stem, 0, lvl);
        f2.setParams(p);
        f2.snap();
        auto y2 = RunFilter(f2, mix);
        const double b1 = ToneDb(y2, 0, 700, s0, s1) - ref, b2 = ToneDb(y2, 1, 2000, s0, s1) - ref, bo = ToneDb(y2, 0, 300, s0, s1) - ref;
        auto ym = ApplyMaskOffline(p, mix, mix, stem, 0), ys = ApplyMaskOffline(p, mix, stem, stem, 0), yr = ApplyMaskOffline(p, mix, rest, stem, 0);
        double dm = 0, ds = 0;
        for (size_t i = size_t(s0) * 2; i < size_t(s1) * 2 && i < ym.size(); ++i) {
            dm = std::max(dm, double(std::abs(ym[i] - y2[i])));
            ds = std::max(ds, double(std::abs(ys[i] + yr[i] - ym[i])));
        }
        std::snprintf(buf, sizeof buf, "whole box through the part: part tones %+.2f / %+.2f dB, other %+.1f dB, correlation with the part %.4f; box L 100%%..L 40%%: "
                      "left %+.2f, right %+.1f, other %+.1f dB; offline apply differs by %.2g, parts sum to the whole within %.2g", a1, a2, ao, corr, b1, b2, bo, dm, ds);
        t.check(std::abs(a1) < 0.5 && std::abs(a2) < 0.5 && ao < -35 && corr > 0.999 && std::abs(b1) < 0.5 && b2 < -30 && bo < -30 && dm < 1e-4 && ds < 1e-4,
                "listening through a part: the box plays that part by its own stereo position, the measurement splits exactly", buf);
    }
    // 5. No clicks: a 440 Hz sine while the box jumps, the rest level changes and the filter toggles every 0.25 s.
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
                p.harmonics = step % 4 == 1;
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
        t.check(d2max < 1.5 * sineD2, "no clicks or zipper noise while the box moves and the filter toggles", buf);
    }
    // 5b. Round 13 iteration 2: the output stage (FocusStage, after the FIFO): off it leaves the stream bit for bit; on it plays
    //     what the source-domain filter computes for the same stream; a tuning step is fully heard kXfade frames into the
    //     next callback, with no click (440 Hz sine, the box toggled between the tone and an octave above every 0.1 s).
    {
        const double amp = 0.5, hz = 440;
        AudioDataPtr a = MakeAudio(int64_t(sr * 4), [&](int64_t i, float& l, float& r) {
            l = float(amp * std::sin(2 * kPi * hz * i / sr) + 0.2 * std::sin(2 * kPi * 3000 * i / sr));
            r = float(amp * std::sin(2 * kPi * hz * i / sr + 0.3));
        });
        struct Ahead final : IAheadReader {
            const AudioData* d = nullptr;
            int64_t end = 0;
            size_t peek(int64_t off, float* dst, size_t n) const noexcept override {
                const int64_t p0 = end + off;
                const int64_t m = std::clamp<int64_t>(d->frames() - p0, 0, int64_t(n));
                if (m > 0) std::memcpy(dst, d->samples.data() + p0 * 2, size_t(m) * 2 * sizeof(float));
                return size_t(m);
            }
        } ahead;
        ahead.d = a.get();
        auto runStage = [&](FocusStage& st, const std::function<void(int64_t)>& at) {
            std::vector<float> y(a->samples.size());
            for (int64_t pos = 0; pos < a->frames(); pos += 441) {
                at(pos);
                const size_t n = size_t(std::min<int64_t>(441, a->frames() - pos));
                std::memcpy(y.data() + pos * 2, a->samples.data() + pos * 2, n * 2 * sizeof(float));
                ahead.end = pos + int64_t(n);
                st.process(y.data() + pos * 2, n, ahead);
            }
            return y;
        };
        Params p;
        auto st0 = std::make_shared<FocusStage>();
        st0->filter().setParams(p);   // off
        const auto y0 = runStage(*st0, [](int64_t) {});
        const bool offExact = std::memcmp(y0.data(), a->samples.data(), y0.size() * sizeof(float)) == 0;
        p.on = true;
        p.lowHz = 300;
        p.highHz = 600;
        auto st1 = std::make_shared<FocusStage>();
        st1->filter().setParams(p);
        const auto y1 = runStage(*st1, [](int64_t) {});
        IsolateFilter src;
        src.setParams(p);
        src.snap();
        const auto yr = RunFilter(src, a);
        double dmax = 0;
        for (size_t i = size_t(FocusStage::kStartFade) * 2; i < y1.size(); ++i) dmax = std::max(dmax, double(std::abs(y1[i] - yr[i])));
        // tuning steps: the box jumps between the tone (300-600 Hz) and an octave up (600-1200 Hz) every 0.1 s
        auto st2 = std::make_shared<FocusStage>();
        st2->filter().setParams(p);
        int steps = 0;
        std::vector<int64_t> stepAt;
        const auto y2 = runStage(*st2, [&](int64_t pos) {
            if (pos > 0 && pos % int64_t(sr / 10) < 441) {
                Params q = p;
                if (++steps % 2) { q.lowHz = 600; q.highHz = 1200; }
                st2->filter().setParams(q);
                stepAt.push_back(pos);
            }
        });
        // after each step that moved the box off the tone: the tone is down 40 dB from kXfade frames into that callback on
        double worstLeft = -999;
        for (size_t k = 0; k < stepAt.size(); k += 2) {
            const int64_t b0 = stepAt[k] + FocusStage::kXfade + 64, b1 = std::min<int64_t>(stepAt[k] + int64_t(sr / 20), a->frames());
            worstLeft = std::max(worstLeft, ToneDb(y2, 1, hz, b0, b1) - 20 * std::log10(amp));
        }
        double d2max = 0;
        for (int64_t i = 2; i < a->frames(); ++i)
            d2max = std::max(d2max, double(std::abs(y2[size_t(2 * i + 1)] - 2 * y2[size_t(2 * (i - 1) + 1)] + y2[size_t(2 * (i - 2) + 1)])));
        const double sineD2 = amp * std::pow(2 * kPi * hz / sr, 2);
        std::snprintf(buf, sizeof buf, "off bit for bit %s; on: differs from the source-domain filter by %.2g; %zu steps: the tone %.1f dB "
                      "from %d frames into the callback after a step away from it; max 2nd difference %.5f (pure sine %.5f)",
                      offExact ? "yes" : "NO", dmax, stepAt.size(), worstLeft, FocusStage::kXfade + 64, d2max, sineD2);
        t.check(offExact && dmax < 1e-4 && worstLeft < -35 && d2max < 1.5 * sineD2,
                "the output stage: off untouched, on the same box, a step heard in the next callback without a click", buf);
    }
    // 6. Fuller tone and Keep octaves above.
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
            p.fuller = fu != 0;
            f.setParams(p);
            f.snap();
            auto y = RunFilter(f, a);
            const double ref = 20 * std::log10(0.25);
            below[fu] = ToneDb(y, 0, 707, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
            inside[fu] = ToneDb(y, 0, 1400, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
        }
        std::snprintf(buf, sizeof buf, "707 Hz: %+.1f dB -> %+.1f dB; 1.4 kHz %+.2f -> %+.2f dB", below[0], below[1], inside[0], inside[1]);
        t.check(below[0] < -38 && below[1] > -24.5 && below[1] < -21.5 && std::abs(inside[1]) < 0.3 && std::abs(inside[0]) < 0.3,
                "Fuller tone keeps the octave either side of the band at -24 dB", buf);
        // Keep octaves: band 200-300 Hz; 500 Hz (its octave up, 2 x 250) comes up to about -12 dB, 3 kHz (no octave of it) stays
        AudioDataPtr h = MakeAudio(int64_t(sr * 2), [&](int64_t i, float& l, float& r) {
            l = r = float(0.2 * (std::sin(2 * kPi * 250 * i / sr) + std::sin(2 * kPi * 500 * i / sr) + std::sin(2 * kPi * 3000 * i / sr)));
        });
        double oct[2], other[2], base[2];
        for (int on = 0; on < 2; ++on) {
            IsolateFilter f;
            Params p;
            p.on = true;
            p.lowHz = 200;
            p.highHz = 300;
            p.harmonics = on != 0;
            f.setParams(p);
            f.snap();
            auto y = RunFilter(f, h);
            const double ref = 20 * std::log10(0.2);
            base[on] = ToneDb(y, 0, 250, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
            oct[on] = ToneDb(y, 0, 500, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
            other[on] = ToneDb(y, 0, 3000, int64_t(sr / 2), int64_t(sr * 3 / 2)) - ref;
        }
        std::snprintf(buf, sizeof buf, "band 200-300 Hz: 500 Hz %+.1f -> %+.1f dB, 3 kHz %+.1f -> %+.1f dB, 250 Hz %+.2f -> %+.2f dB", oct[0], oct[1], other[0],
                      other[1], base[0], base[1]);
        t.check(oct[0] < -38 && oct[1] > -13 && oct[1] < -11 && other[1] < -38 && std::abs(base[1]) < 0.3,
                "Keep octaves above: the player's band an octave up at -12 dB, nothing else", buf);
    }
    // 7. The whole stereo width renders exactly like the band alone (bit for bit); Hear removed; the pickup timing.
    {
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
        t.check(same, "a box of the whole stereo width renders exactly like the band alone (bit for bit)");
    }
    {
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
        std::snprintf(buf, sizeof buf, "1 kHz (in the box) %.1f dB, 8 kHz (outside) %.2f dB", in, out);
        t.check(std::abs(in + 40.0) < 1.5 && std::abs(out) < 0.3, "Hear removed: the box down by the rest level, the rest at full level", buf);
        std::snprintf(buf, sizeof buf, "set %llu, picked up %llu, %.3f ms", (unsigned long long)seq, (unsigned long long)f.pickedSeq(), f.pickupMs());
        t.check(seq > 0 && f.pickedSeq() == seq, "the audio thread notes the newest setParams() it picked up", buf);
    }
    // 8. Parsing: notes, Hz, stereo positions
    {
        double a = 0, b = 0, c1 = 0, d = 0, e = 0, l = 0, r = 0, cc = 0;
        const bool ok = ParseHzOrNote("A4", a) && ParseHzOrNote("1.2k", b) && ParseHzOrNote("C#3", c1) && ParseHzOrNote("A4+20c", d) &&
                        ParseHzOrNote("Bb2", e) && ParsePan("L40", l) && ParsePan("R 20%", r) && ParsePan("C", cc);
        std::snprintf(buf, sizeof buf, "A4 %.2f, 1.2k %.1f, C#3 %.2f, A4+20c %.2f, Bb2 %.2f, L40 %.2f, R 20%% %.2f, C %.2f", a, b, c1, d, e, l, r, cc);
        t.check(ok && Near(a, 440, 1e-6) && Near(b, 1200, 1e-9) && Near(c1, 138.591, 1e-4) && Near(d, 445.11, 1e-4) && Near(e, 116.541, 1e-4) &&
                    std::abs(l + 0.4) < 1e-9 && std::abs(r - 0.2) < 1e-9 && cc == 0,
                "typed values: Hz, notes with cents, stereo positions", buf);
    }
}

void UiTests(CliContext& c, Tester& t)
{
    PracticePanel* pp = c.frame.practice();
    IsolatePanel* ip = pp ? pp->isolate() : nullptr;
    if (!ip || !c.app.track()) return;
    char buf[600];
    const bool wasShown = pp->isolateShown();
    const Params saved = ip->params();
    ip->setFresh(true);
    pp->showIsolate(true);
    c.frame.Layout();
    pp->Layout();
    wxTheApp->Yield(true);
    FocusMapView* mv = ip->mapView();
    // opening: the whole sound, nothing chosen, the filter idle (the untouched song)
    {
        const Box b = ip->box();
        t.check(pp->isolateShown() && ip->isOn() && b.whole() && !ip->engagedSettings() && !ip->filter().params().on && ip->parts() == 0,
                "Tune in opens passing the whole sound through the mix (no range chosen, the song untouched)");
    }
    const auto m = ip->buildMapNow();
    wxTheApp->Yield(true);
    std::snprintf(buf, sizeof buf, "%s over the %s, %.3f s", m ? m->source.c_str() : "-", m ? m->range.c_str() : "-", m ? m->seconds : 0.0);
    t.check(m && m->done && m->db.size() == size_t(kMapRows) * kMapCols, "the map measures the sound's energy by frequency x stereo position", buf);
    // draw a box
    ip->setSnap(false);
    const size_t h0 = ip->historySize();
    ip->simulateMapDrag(500.0, -0.5, 2000.0, 0.5, 8);
    Box b1 = ip->box();
    std::snprintf(buf, sizeof buf, "%.1f-%.1f Hz, %.3f..%.3f", b1.lowHz, b1.highHz, b1.panLo, b1.panHi);
    t.check(Near(b1.lowHz, 500, 0.03) && Near(b1.highHz, 2000, 0.03) && std::abs(b1.panLo + 0.5) < 0.04 && std::abs(b1.panHi - 0.5) < 0.04 &&
                ip->engagedSettings() && ip->filter().params().on && ip->historySize() == h0 + 1,
            "drag on the map draws the box (and Step back has the box before it)", buf);
    // a flat drag draws a band over the whole stereo width
    ip->simulateMapDrag(300.0, 0.0, 600.0, 0.0, 6);
    const Box bf = ip->box();
    t.check(Near(bf.lowHz, 300, 0.03) && Near(bf.highHz, 600, 0.03) && bf.panLo <= -1.0 && bf.panHi >= 1.0, "a flat drag draws a band over the whole stereo width");
    ip->stepBack();
    t.check(ip->box() == b1, "Step back returns the player's previous box");
    // move: a drag inside the box sweeps it (an octave up, a bit to the right)
    ip->simulateMapDrag(1000.0, 0.0, 2000.0, 0.2, 10);
    const Box b2 = ip->box();
    std::snprintf(buf, sizeof buf, "%.1f-%.1f Hz, %.3f..%.3f", b2.lowHz, b2.highHz, b2.panLo, b2.panHi);
    t.check(mv->lastDrag() == FocusMapView::Move && Near(b2.lowHz, b1.lowHz * 2, 0.03) && Near(b2.highHz, b1.highHz * 2, 0.03) &&
                std::abs(b2.panLo - (b1.panLo + 0.2)) < 0.04,
            "a drag inside the box moves it (its size kept)", buf);
    // resize the high edge
    ip->simulateMapDrag(b2.highHz, 0.0, 3000.0, 0.0, 6);
    t.check(mv->lastDrag() == FocusMapView::High && Near(ip->box().highHz, 3000, 0.03) && Near(ip->box().lowHz, b2.lowHz, 1e-6), "dragging an edge resizes the box");
    // wheel: a semitone, Shift 5 cents, Ctrl an octave, Alt wider; over the L / R axis the stereo position
    {
        ip->setBox({500, 1000, -0.5, 0.5});
        const Box a = ip->box();
        mv->simulateWheel(700, 0, 1);
        const double r1 = ip->box().centerHz() / a.centerHz();
        mv->simulateWheel(700, 0, 1, true);
        const double r2 = ip->box().centerHz() / a.centerHz();
        mv->simulateWheel(700, 0, 1, false, true);
        const double r3 = ip->box().centerHz() / a.centerHz();
        const double w0 = ip->box().widthSt();
        mv->simulateWheel(700, 0, 1, false, false, true);
        const double w1 = ip->box().widthSt();
        std::snprintf(buf, sizeof buf, "center x%.5f, x%.5f, x%.5f (want 2^(1/12), 2^(1.05/12), 2^(13.05/12)), width %.2f -> %.2f st", r1, r2, r3, w0, w1);
        t.check(Near(r1, std::exp2(1.0 / 12), 1e-6) && Near(r2, std::exp2(1.05 / 12), 1e-6) && Near(r3, std::exp2(13.05 / 12), 1e-6) && Near(w1, w0 + 1, 1e-6),
                "wheel tunes the box: a semitone, Shift 5 cents, Ctrl an octave, Alt+wheel wider", buf);
        const size_t before = ip->historySize();
        (void)before;
        ip->stepBack();   // the wheel burst is one step
        std::snprintf(buf, sizeof buf, "back to %.1f-%.1f Hz", ip->box().lowHz, ip->box().highHz);
        t.check(ip->box() == a, "a burst of wheel steps is one Step back", buf);
    }
    // keys on the map
    {
        ip->setBox({500, 1000, -0.5, 0.5});
        const Box a = ip->box();
        ip->focusMap();
        ip->sendMapKey(WXK_RIGHT, false, false, false);
        const double r1 = ip->box().centerHz() / a.centerHz();
        ip->sendMapKey(WXK_LEFT, false, false, true);   // Alt+Left: narrower
        const double w1 = ip->box().widthSt();
        ip->sendMapKey(WXK_UP, false, false, false);
        const double pc = ip->box().panCenter();
        ip->sendMapKey(WXK_PAGEDOWN, false, false, false);
        const double pw = ip->box().panWidth();
        ip->sendMapKey('+', false, false, false);
        const double w2 = ip->box().widthSt();
        std::snprintf(buf, sizeof buf, "right x%.5f, Alt+Left width %.2f st, Up stereo center %.3f, PageDown stereo width %.3f, + width %.2f st", r1, w1, pc, pw, w2);
        t.check(Near(r1, std::exp2(1.0 / 12), 1e-6) && Near(w1, a.widthSt() - 1, 1e-6) && std::abs(pc + 0.05) < 1e-6 && std::abs(pw - 0.95) < 1e-6 && Near(w2, w1 + 1, 1e-6),
                "keys tune the box: Left / Right, Alt+arrows narrower / wider, Up / Down and PageUp / PageDown the stereo range", buf);
    }
    // the narrowest box (one semitone) and the widest (20 Hz - 20 kHz) are reachable
    {
        ip->setBox({500, 1000, -1, 1});
        for (int i = 0; i < 20; ++i) ip->changeWidth(-1);
        const double wn = ip->box().widthSt();
        for (int i = 0; i < 12; ++i) ip->changeWidth(12);
        const Box w = ip->box();
        std::snprintf(buf, sizeof buf, "narrowest %.3f st, widest %.1f Hz - %.1f Hz", wn, w.lowHz, w.highHz);
        t.check(std::abs(wn - kMinWidthSt) < 1e-6 && w.lowHz <= kMinHz + 1e-6 && w.highHz >= kMaxHz - 1e-3, "one semitone and the whole range are reachable", buf);
    }
    // typed values: Hz and notes, stereo positions
    {
        const bool ok = ip->typeField("low", "A4") && ip->typeField("high", "1.2 kHz") && ip->typeField("left", "L40") && ip->typeField("right", "R20");
        const Box b = ip->box();
        std::snprintf(buf, sizeof buf, "%.3f - %.3f Hz, %.3f..%.3f", b.lowHz, b.highHz, b.panLo, b.panHi);
        t.check(ok && Near(b.lowHz, 440, 1e-9) && Near(b.highHz, 1200, 1e-9) && std::abs(b.panLo + 0.4) < 1e-9 && std::abs(b.panHi - 0.2) < 1e-9,
                "typed Low / High (a note, Hz) and Left / Right set the box exactly", buf);
        const bool bad = !ip->typeField("high", "loud");
        t.check(bad && Near(ip->box().highHz, 1200, 1e-9), "a value that is not a frequency is refused (the box stays)");
    }
    // readouts: the box and the pointer
    {
        ip->setBox({440, 880, -0.4, 0.2});
        mv->setHover(440.0, -0.4);
        mv->Refresh(false);
        mv->Update();
        const wxString br = mv->boxReadout(), hr = mv->hoverReadout();
        const bool boxOk = br.Contains("622 Hz") && br.Contains("D#5") && br.Contains("12 st") && br.Contains("440 Hz") && br.Contains("L 10%") && br.Contains("30% of the field");
        const bool hoverOk = hr.Contains("440 Hz") && hr.Contains("A4") && hr.Contains("L 40%");
        t.check(boxOk && hoverOk, "readouts: box center (Hz, note), width (semitones, Hz), stereo; pointer Hz, note, stereo",
                std::string(br.utf8_string()) + " | " + std::string(hr.utf8_string()));
    }
    // click outside the box: its center jumps there; double-click: the whole sound; Step back undoes it
    {
        ip->setBox({440, 880, -1, 1});
        mv->simulateClick(3000.0, 0.0);
        const double c1 = ip->box().centerHz();
        mv->simulateDoubleClick(3000.0, 0.0);
        const bool whole = ip->box().whole();
        ip->stepBack();
        std::snprintf(buf, sizeof buf, "center after the click %.1f Hz", c1);
        t.check(Near(c1, 3000, 0.03) && whole && !ip->box().whole(), "a click moves the box there, a double-click lets the whole sound through, Step back undoes it", buf);
    }
    // snap
    {
        ip->setSnap(true);
        ip->setBox({500, 1000, -1, 1});
        ip->simulateMapDrag(1000.0, 0.0, 1530.0, 0.0, 5);
        const double hi = ip->box().highHz;
        const double frac = std::abs(MidiOf(hi) - std::round(MidiOf(hi)));
        ip->setSnap(false);
        std::snprintf(buf, sizeof buf, "high edge %.3f Hz (%.4f semitones off a note)", hi, frac);
        t.check(frac < 1e-6, "Snap edges to notes: a dragged edge lands on a note", buf);
    }
    // Rest, Mute, Hear removed, the spot heard with the right button
    {
        Params p = ip->params();
        p.amountDb = -20;
        ip->setParams(p, false);
        const bool rest = std::abs(ip->filter().params().amountDb + 20) < 1e-9;
        wxCommandEvent ev(wxEVT_BUTTON, ip->muteChip()->GetId());
        ev.SetEventObject(ip->muteChip());
        ip->muteChip()->ProcessWindowEvent(ev);
        const bool muted = ip->filter().params().mute;
        ip->muteChip()->ProcessWindowEvent(ev);
        t.check(rest && muted && !ip->filter().params().mute, "Rest level and Mute reach the filter");
        ip->setRemoved(true);
        const bool rem = ip->filter().params().removed;
        ip->setRemoved(false);
        t.check(rem && !ip->filter().params().removed, "Hear removed toggles (the filter follows)");
        const Box before = ip->box();
        mv->simulatePress(1500.0, 0.3, false, true);
        const Params fp = ip->filter().params();
        const bool aud = ip->spotListening() && fp.mute && Near(std::sqrt(fp.lowHz * fp.highHz), 1500, 0.02);
        mv->simulateRelease();
        t.check(aud && !ip->spotListening() && ip->box() == before && Near(ip->filter().params().lowHz, before.lowHz, 1e-9),
                "holding the right button plays only the spot under the pointer; the box comes back on release");
    }
    // Refine: collapsed by default (fresh settings), the tuning controls always visible
    {
        const bool wasOpen = ip->refineOpen();
        ip->setRefineOpen(false);
        wxTheApp->Yield(true);
        int vis = 0, ref = 0;
        for (const auto& [w, place] : ip->controlPlaces()) { if (place == "visible") ++vis; if (place == "refine") ++ref; }
        const bool closedOk = ref == 0 && ip->lowField()->IsShownOnScreen() && ip->amountSlider()->IsShownOnScreen() && ip->stepBackButton()->IsShownOnScreen();
        ip->setRefineOpen(true);
        wxTheApp->Yield(true);
        int ref2 = 0;
        for (const auto& [w, place] : ip->controlPlaces()) if (place == "refine") ++ref2;
        ip->setRefineOpen(wasOpen);
        std::snprintf(buf, sizeof buf, "closed: %d visible, %d in Refine; open: %d in Refine", vis, ref, ref2);
        t.check(closedOk && ref2 == 6, "Refine hides only the extras; the tuning controls stay visible", buf);
    }
    // listen through a part: only with the stems, only by the player's choice
    if (ip->stemsReady()) {
        const auto parts = ip->availableParts();
        const int pick = parts.empty() ? 0 : parts.front();
        ip->wholeRange();
        const bool ok = pick > 0 && ip->setPart(pick);
        const auto mp = ip->buildMapNow();
        std::snprintf(buf, sizeof buf, "%zu parts; %s: filter on %d, part stem %d, map of %s", parts.size(), pick ? PartLabel(pick) : "-", ip->filter().params().on,
                      ip->filter().params().useStem, mp ? mp->source.c_str() : "-");
        t.check(ok && ip->filter().params().on && ip->filter().params().useStem && ip->filter().hasPartStem() && mp && mp->source == kParts[size_t(pick - 1)],
                "with the stems: choosing a part plays it and the map shows it", buf);
        // round 15: several parts together play their sum (a tick adds, a second tick takes it out)
        if (parts.size() >= 2) {
            const int a = parts[0], pb = parts[1];
            const auto t0 = std::chrono::steady_clock::now();
            const bool added = ip->togglePart(pb);
            const double tickMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            // round 15 iteration 2: the filter holds every part and sums the ticked ones itself (nothing built on a tick)
            IsolateFilter& fl = ip->filter();
            const bool holds = fl.partSlot(a) == ip->partsAudio(PartBit(a)).get() && fl.partSlot(pb) == ip->partsAudio(PartBit(pb)).get() &&
                               fl.params().parts == (PartBit(a) | PartBit(pb)) && fl.hasPartStem() && !fl.partStem();
            const AudioDataPtr sum = ip->partsAudio(PartBit(a) | PartBit(pb));
            const auto& sa = ip->partsAudio(PartBit(a));
            const auto& sb = ip->partsAudio(PartBit(pb));
            bool exact = holds && sum && sa && sb && sum->frames() == std::max(sa->frames(), sb->frames());
            if (exact) {
                const size_t n = std::min(sa->samples.size(), sb->samples.size());
                for (size_t j = 0; j < n && exact; j += 997) exact = std::fabs(sum->samples[j] - (sa->samples[j] + sb->samples[j])) < 1e-6f;
            }
            const auto mp2 = ip->buildMapNow();
            std::snprintf(buf, sizeof buf, "%s: %d parts, the filter holds both and sums them %d, the tick took %.1f ms, map of %s", PartsLabel(ip->parts()).c_str(),
                          PartCount(ip->parts()), exact, tickMs, mp2 ? mp2->source.c_str() : "-");
            t.check(added && ip->parts() == (PartBit(a) | PartBit(pb)) && exact && ip->filter().params().useStem && mp2 && tickMs < 30.0 &&
                        mp2->source == PartsName(PartBit(a) | PartBit(pb)),
                    "ticking a second part plays both together (their sum) and the map shows the sum", buf);
            ip->togglePart(pb);
            t.check(ip->parts() == PartBit(a) && ip->filter().params().parts == PartBit(a) && ip->filter().hasPartStem(), "unticking it leaves the first part");
            ip->togglePart(a);
            t.check(ip->parts() == 0 && !ip->filter().params().useStem, "unticking the last part is the mix again");
        }
        ip->setPart(0);
        t.check(ip->parts() == 0 && !ip->filter().params().useStem, "back to the mix");
    } else {
        t.check(ip->separateButton() != nullptr || ip->separating() || ip->separationQueued() || ip->separationAction() == IsolatePanel::SepAction::None,
                "without the stems: the one Separate stems control (no part choice)");
        t.check(!ip->setPart(1), "without the stems no part can be chosen");
    }
    // closing switches it off
    pp->showIsolate(false);
    t.check(!pp->isolateShown() && !ip->filter().params().on, "closing the panel switches it off (the song untouched)");
    if (wasShown) pp->showIsolate(true);
    ip->setParams(saved, false);
    ip->setFresh(true);
}

void SelfTest(CliContext& c)
{
    Tester t;
    NumericTests(c, t);
    UiTests(c, t);
    Log("isolate-selftest: %d passed, %d failed", t.passes, t.fails);
    if (t.fails) c.fail("isolate self-test failed");
}

// ---------------------------------------------------------------------------
// --isolate-drag-test: tuning during playback, each step timed from the input event to (1) the render thread picking it up
// (the filter notes the setParams() it took at the next hop) and (2) the paced callbacks starting to play audio computed with
// it (the first output frame of the hop that picked it up, by the engine's published playhead). The render-ahead thread runs
// as with a device, its consumer paced like a device's 10 ms callbacks (the device itself closed), so it works without
// speakers; a real device adds its own buffer (a few ms in shared mode) on top of (2).
// ---------------------------------------------------------------------------
enum class LiveKind { Region, Stereo, Removed, Spot, Part, Wheel, Keys };
bool DragLatencyTest(CliContext& c, IsolatePanel* ip, LiveKind kind)
{
    using Clock = std::chrono::steady_clock;
    auto& eng = c.app.engine();
    if (eng.length() <= 0) { c.fail("--isolate-drag-test: load a song"); return false; }
    // Round 13 iteration 2: with render-ahead running the box is the output stage's (FocusStage, after the FIFO): its
    // filter picks the step up in the callback that plays it.
    FocusStage* stage = ip->filter().liveStage().get();
    IsolateFilter& f = stage ? stage->filter() : ip->filter();
    const bool hadDevice = eng.hasDevice();
    if (hadDevice) eng.closeDevice();
    const bool hadAhead = eng.renderAheadRunning();
    eng.startRenderAhead();
    eng.pause();
    const int sr = eng.sampleRate();
    constexpr uint32_t kBlock = 441;
    constexpr int kMoves = 150, kMoveMs = 30;
    const int calls = 3000;
    const std::string wav = c.str("isolate-drag-wav").value_or("");
    std::vector<float> cap(wav.empty() ? 0 : size_t(calls) * kBlock * kChannels);
    const int64_t start = eng.position();
    const bool stereo = kind == LiveKind::Stereo;
    if (stereo) ip->setRegion(400.0, 2500.0, -0.9, -0.3, false);
    else if (kind == LiveKind::Removed) ip->setRegion(400.0, 2500.0, -0.5, 0.5, false);
    else ip->setRegion(250.0, 750.0, -0.5, 0.5, false);
    std::vector<int> parts;
    if (kind == LiveKind::Part) {
        const auto avail = ip->availableParts();
        if (avail.empty()) { c.fail("--isolate-drag-test part: the song's stems are not loaded (separate it first, add --stems-wait)"); return false; }
        // the sets switched through (round 15: also two parts together): the mix, each part, the first two ticked together
        parts.push_back(0);
        for (int i : avail) parts.push_back(PartBit(i));
        if (avail.size() >= 2) parts.push_back(PartBit(avail[0]) | PartBit(avail[1]));
    }
    f.snap();
    std::atomic<bool> stop{false};
    std::atomic<int> done{0};
    std::vector<int64_t> cbPos(size_t(calls), -1), cbNs(size_t(calls), 0);   // after each callback: the published playhead, when
    eng.seek(start);
    std::thread audio([&] {
        rt::AudioThreadScope prio;
        eng.play();
        const auto t0 = Clock::now();
        std::vector<float> out(size_t(kBlock) * kChannels);
        for (int i = 0; i < calls && !stop.load(); ++i) {
            std::this_thread::sleep_until(t0 + std::chrono::microseconds(int64_t(i) * 10000));
            eng.renderBlock(out.data(), kBlock);
            cbPos[size_t(i)] = eng.position();
            cbNs[size_t(i)] = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count();
            if (!cap.empty()) std::copy(out.begin(), out.end(), cap.begin() + std::ptrdiff_t(size_t(i) * kBlock * kChannels));
            done = i + 1;
        }
        eng.pause();
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    FocusMapView* mv = ip->mapView();
    const double hz0 = stereo ? 1000.0 : std::sqrt(250.0 * 750.0), pan0 = stereo ? -0.6 : 0.0;
    if (kind == LiveKind::Region || kind == LiveKind::Stereo || kind == LiveKind::Part) mv->simulatePress(hz0, pan0, true);
    if (kind == LiveKind::Spot) mv->simulatePress(300.0, -0.2, false, true);
    if (kind == LiveKind::Keys) ip->focusMap();
    double paintMax = 0, paintSum = 0;
    std::vector<double> lat, aud;
    std::vector<std::pair<int64_t, int64_t>> heardWant;   // per step: input time (ns), the first output frame computed with it
    std::string sweep;
    int missed = 0;
    uint64_t lastSeq = f.paramSeq();
    auto nextAt = Clock::now();
    for (int i = 1; i <= kMoves; ++i) {
        const double u = 0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * i / kMoves);
        const double hz = stereo ? hz0 : hz0 * std::pow(3000.0 / 500.0, u), pan = stereo ? pan0 + 1.2 * u : pan0;
        if (nextAt > Clock::now()) {   // a pointer event every 30 ms (sleep, then spin: the system timer is coarse)
            if (nextAt - Clock::now() > std::chrono::milliseconds(3)) std::this_thread::sleep_until(nextAt - std::chrono::milliseconds(2));
            while (Clock::now() < nextAt) std::this_thread::yield();
        }
        nextAt = Clock::now() + std::chrono::milliseconds(kMoveMs);
        const auto tIn = Clock::now();
        const int64_t tInNs = std::chrono::duration_cast<std::chrono::nanoseconds>(tIn.time_since_epoch()).count();
        if (kind == LiveKind::Part && i % 15 == 0) {
            ip->setParts(parts[size_t(i / 15) % parts.size()]);
        } else if (kind == LiveKind::Region || kind == LiveKind::Stereo || kind == LiveKind::Part) {
            mv->simulateMove(hz, pan, true);
        } else if (kind == LiveKind::Removed) {
            ip->setRemoved(i % 2 == 1);
        } else if (kind == LiveKind::Wheel) {
            mv->simulateWheel(1000.0, 0.0, i <= kMoves / 2 ? 1 : -1);
        } else if (kind == LiveKind::Keys) {
            ip->sendMapKey(i <= kMoves / 2 ? WXK_RIGHT : WXK_LEFT, false, false, false);
        } else {
            const double sh = 300.0 * std::pow(2000.0 / 300.0, u), sp = -0.2 + 0.6 * u;
            if (i % 25 == 0) { mv->simulateRelease(); mv->simulatePress(sh, sp, false, true); }
            else mv->simulateMove(sh, sp);
        }
        {
            const auto tp = Clock::now();
            mv->Refresh(false);
            mv->Update();
            const double pm = std::chrono::duration<double, std::milli>(Clock::now() - tp).count();
            paintMax = std::max(paintMax, pm);
            paintSum += pm;
        }
        const uint64_t seq = f.paramSeq();
        if (seq == lastSeq) continue;   // this step changed nothing (a press that has not moved yet, a box at its limit)
        lastSeq = seq;
        bool got = false;
        const auto tWait = Clock::now();
        while (Clock::now() - tWait < std::chrono::milliseconds(500)) {
            if (f.pickedSeq() >= seq) { got = true; break; }
            std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        if (!got) {
            ++missed;
            Log("isolate-drag-test: step %d not picked up within 500 ms", i);
            continue;
        }
        lat.push_back(double(f.lastSetNs() - tInNs) * 1e-6 + f.pickupMs());   // the setParams() of this step to its pickup
        if (stage && stage->heardSeq() >= seq) aud.push_back(double(stage->heardNs() - tInNs) * 1e-6);   // the callback playing it
        else heardWant.push_back({tInNs, f.pickupFrame() - IsolateFilter::kN / 2});
        const Params q = ip->params();
        char b[96];
        std::snprintf(b, sizeof b, "%s%.4f=%.2f-%.2f@%.3f..%.3f", sweep.empty() ? "" : ",", FramesToSeconds(f.pickupFrame()), q.lowHz, q.highHz,
                      q.panOn ? q.panLo : -1.0, q.panOn ? q.panHi : 1.0);
        sweep += b;
    }
    if (kind == LiveKind::Removed) ip->setRemoved(false);
    else if (kind != LiveKind::Wheel && kind != LiveKind::Keys) mv->simulateRelease();
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    stop = true;
    audio.join();
    eng.pause();
    if (!hadAhead) eng.stopRenderAhead();
    if (hadDevice) eng.openDevice();
    // input to the first callback that played a frame computed with it (the hop's window starts kN / 2 before its center)
    for (const auto& [tns, first] : heardWant) {
        for (int i = 0; i < done.load(); ++i)
            if (cbNs[size_t(i)] >= tns && cbPos[size_t(i)] >= first && cbPos[size_t(i)] < first + SecondsToFrames(1.0)) {
                aud.push_back(double(cbNs[size_t(i)] - tns) * 1e-6);
                break;
            }
    }
    if (!wav.empty()) {
        const bool ok = WriteWavFile(wav, cap.data(), int64_t(done.load()) * kBlock, sr, kChannels, true);
        Log("isolate-drag-test: what the paced callbacks played (from %.3f s) %s %s", FramesToSeconds(start), ok ? "written to" : "NOT written to", wav.c_str());
    }
    auto stats = [](std::vector<double> v, double& mean, double& p95, double& mx) {
        std::sort(v.begin(), v.end());
        mean = 0;
        for (double x : v) mean += x;
        mean = v.empty() ? 0 : mean / double(v.size());
        p95 = v.empty() ? 0 : v[std::min(v.size() - 1, size_t(0.95 * double(v.size())))];
        mx = v.empty() ? 0 : v.back();
    };
    double m1, p1, x1, m2, p2, x2;
    stats(lat, m1, p1, x1);
    stats(aud, m2, p2, x2);
    const int over = int(std::count_if(lat.begin(), lat.end(), [](double v) { return v > 30.0; }));
    const bool pass = missed == 0 && over == 0 && !lat.empty();
    static const char* kName[] = {"box drag", "stereo-range drag", "Hear removed toggle", "spot listening", "box drag with part switches", "wheel steps", "arrow keys"};
    Log("isolate-drag-test: %s, %zu steps picked up (%d missed): input to audio thread mean %.2f ms, p95 %.2f ms, max %.2f ms, %d over 30 ms; "
        "input to the paced callbacks playing it (%zu measured) mean %.1f ms, p95 %.1f ms, max %.1f ms (render-ahead FIFO %.0f ms; a device "
        "adds its buffer); map painted after each step, mean %.1f ms, max %.1f ms; RESULT %s",
        kName[int(kind)], lat.size(), missed, m1, p1, x1, over, aud.size(), m2, p2, x2, eng.renderAheadMs(), paintSum / kMoves, paintMax, pass ? "PASS" : "FAIL");
    Log("isolate-drag-test: sweep %s", sweep.c_str());
    if (!pass) { c.fail("--isolate-drag-test: a step took more than 30 ms to reach the audio thread, or never did"); return false; }
    return true;
}

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("isolate", "Tune in on with a box: \"f=700-5000,amount=-40\" (keys f, low, high, amount|mute, edge, pan, part, fuller, octaves, removed, off)",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-pan", "the box's stereo range LO..HI (-1 = left .. 1 = right, or L40..R20), or off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-part", "listen through: mix | guitar | bass | drums | vocals | piano | other (needs the song's stems)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-off", "Tune in settings applied but switched off");
    p.AddLongOption("isolate-panel", "show the Tune in panel: open | closed", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-sweep", "box automation for renders: \"sec=LO-HI[@PANLO..PANHI],...\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-apply", "apply the mask computed from the loaded song to other files: \"in.wav=out.wav,...\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-batch", "file with one \"<spec> | in=out ; in=out\" per line (measurements)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-snap", "Snap edges to notes: on | off (default off)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-report", "write the Tune in settings and state as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-selftest", "Tune in numeric + UI self-test (exit 3 on failure)");
    p.AddLongOption("isolate-region", "the box \"LO-HI@PL..PR\" (Hz or notes, stereo position -1..1)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-map", "build the map for the loop / selection / song now and wait");
    p.AddLongOption("isolate-map-dump", "write the map's cells (dB) as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-big", "Bigger map (the map takes the waveform's place): on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-drag", "drags on the map: \"HZ@PAN>HZ@PAN[:steps][!][^],...\" (! Shift, ^ Ctrl)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-click", "click the map at HZ@PAN", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-dclick", "double-click the map at HZ@PAN (the whole sound)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-wheel", "wheel on the map: \"HZ@PAN:steps[:shift][:ctrl][:alt],...\" (PAN = axis: over the L / R labels)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-map-keys", "keys to the map: \"right,alt+left,up,pagedown,plus,minus,home,backspace\" (shift+, ctrl+, alt+)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-hover", "a simulated pointer over the map at HZ@PAN (its readout; screenshots)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-type", "type into the box's fields and press Enter: \"low=A4,high=1.2k,left=L40,right=R20\"", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-step-back", "click Step back");
    p.AddLongSwitch("isolate-whole", "click Whole sound");
    p.AddLongOption("isolate-removed", "Hear removed: on | off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-listen-spot", "hold the right button on the map at HZ@PAN (only that spot plays)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-separate", "click the Separate stems control");
    p.AddLongOption("isolate-refine", "the Refine group: open | closed (kept in the settings) | click (press its button)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-cancel-after", "press Cancel this many seconds after the separation started (with --exit-after)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-click", "click panel controls by their report name through their handlers, in order: \"Mute,Hear removed,...\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-live-report", "rewrite a JSON file with the panel's live state while the app runs (real-input checks)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-drag-test", "latency of tuning during playback: region | stereo | removed | spot | part | wheel | keys", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("isolate-drag-wav", "with --isolate-drag-test: write what the paced callbacks played (float WAV)", wxCMD_LINE_VAL_STRING);
}

std::string ClientRect(CliContext& c, wxWindow* w)
{
    if (!w || !w->IsShownOnScreen()) return "null";
    const wxPoint o = c.frame.ScreenToClient(w->GetScreenPosition());
    const wxSize z = w->GetSize();
    char b[96];
    std::snprintf(b, sizeof b, "[%d, %d, %d, %d]", o.x, o.y, z.x, z.y);
    return b;
}

// Every shown control of the panel: clipped by its parent / the panel / the window, or overlapping a sibling.
std::string PanelFitJson(CliContext& c, IsolatePanel* ip)
{
    std::vector<std::pair<wxWindow*, std::string>> shown;
    for (const auto& [w, place] : ip->controlPlaces())
        if (place != "hidden") shown.push_back({w, ip->controlName(w)});
    const wxRect frameR(wxPoint(0, 0), c.frame.GetClientSize());
    const wxRect panelR(c.frame.ScreenToClient(ip->GetScreenPosition()), ip->GetSize());
    std::string clipped = "[", overlaps = "[";
    auto rectOf = [&](wxWindow* w) { return wxRect(c.frame.ScreenToClient(w->GetScreenPosition()), w->GetSize()); };
    for (const auto& [w, n] : shown) {
        const wxRect r = rectOf(w);
        const wxRect parent = w->GetParent() ? rectOf(w->GetParent()) : frameR;
        if (!parent.Contains(r) || !panelR.Contains(r) || !frameR.Contains(r)) clipped += std::string(clipped.size() > 1 ? ", " : "") + JsStr(wxString::FromUTF8(n));
    }
    for (size_t i = 0; i < shown.size(); ++i)
        for (size_t j = i + 1; j < shown.size(); ++j) {
            if (shown[i].first->GetParent() != shown[j].first->GetParent()) continue;
            if (rectOf(shown[i].first).Intersects(rectOf(shown[j].first)))
                overlaps += std::string(overlaps.size() > 1 ? ", " : "") + "[" + JsStr(wxString::FromUTF8(shown[i].second)) + ", " +
                            JsStr(wxString::FromUTF8(shown[j].second)) + "]";
        }
    if (!frameR.Contains(panelR)) clipped += std::string(clipped.size() > 1 ? ", " : "") + "\"the panel\"";
    return "{\"controls\": " + std::to_string(shown.size()) + ", \"clipped\": " + clipped + "], \"overlaps\": " + overlaps + "]}";
}

std::string ControlsJson(CliContext& c, IsolatePanel* ip)
{
    std::string s = "[";
    for (const auto& [w, place] : ip->controlPlaces()) {
        const wxString tip = w->GetToolTipText();
        s += std::string(s.size() > 1 ? ",\n    " : "\n    ") + "{\"name\": " + JsStr(wxString::FromUTF8(ip->controlName(w))) + ", \"place\": \"" + place +
             "\", \"rect\": " + ClientRect(c, w) + ", \"label\": " + JsStr(w->GetLabel()) + ", \"tooltip\": " + JsStr(tip) + "}";
    }
    return s + "]";
}

void Apply(CliContext& c)
{
    PracticePanel* pp = c.frame.practice();
    IsolatePanel* ip = pp ? pp->isolate() : nullptr;
    if (!ip) return;
    const bool automated = c.has("screenshot") || c.has("render-wav") || c.has("exit-after");
    if (automated) ip->useDefaults();   // scripted runs never use or overwrite the user's saved settings
    {   // the song's stems are found and loaded in the background after the song: an isolate run waits for that (at most 30 s)
        bool isoFlag = c.has("screenshot");
        for (const char* f : {"isolate", "isolate-panel", "isolate-part", "isolate-region", "isolate-map", "isolate-map-dump", "isolate-report",
                              "isolate-selftest", "isolate-apply", "isolate-batch", "isolate-live-report", "isolate-separate", "isolate-map-drag",
                              "isolate-map-big", "isolate-map-keys", "isolate-map-wheel", "isolate-refine", "isolate-type", "isolate-drag-test"})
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
        ip->setLiveReport(*s);
        ip->liveReportExtra = [pp, &frame = c.frame]() {
            LoopControls* lc = pp->loopControls();
            const wxRect wr = frame.GetScreenRect();
            const wxPoint co = frame.ClientToScreen(wxPoint(0, 0));
            char b[400];
            std::snprintf(b, sizeof b, "\"loop\": {\"has\": %s, \"a\": %lld, \"b\": %lld, \"on\": %s}, \"window\": [%d, %d, %d, %d], \"client\": [%d, %d], "
                          "\"track\": \"%s\"",
                          lc && lc->hasRegion() ? "true" : "false", lc ? (long long)lc->loopA() : -1LL, lc ? (long long)lc->loopB() : -1LL,
                          lc && lc->enabled() ? "true" : "false", wr.x, wr.y, wr.width, wr.height, co.x, co.y,
                          AppContext::Get().trackPath().empty() ? "" : "loaded");
            return std::string(b);
        };
    }

    Params p = ip->params();
    std::string err;
    bool any = false;
    if (auto s = c.str("isolate")) {
        if (!ParseSpec(*s, p, err)) { c.fail("--isolate: " + err); return; }
        any = true;
    }
    if (auto s = c.str("isolate-pan")) {
        if (*s == "off") { p.panOn = false; p.panLo = -1; p.panHi = 1; }
        else if (!ParsePanRange(*s, p.panLo, p.panHi)) { c.fail("--isolate-pan: want LO..HI within -1..1, e.g. -0.2..0.4 or L40..R20"); return; }
        else p.panOn = !(p.panLo <= -1.0 && p.panHi >= 1.0);
        p.on = true;
        any = true;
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
        any = true;
    }
    if (auto s = c.str("isolate-part")) {
        const int m = ParseParts(*s);
        if (m < 0) { c.fail("--isolate-part: mix | guitar | bass | drums | vocals | piano | other, several joined by + (piano+other)"); return; }
        if (m && !ip->partsAvailable(m)) { c.fail("--isolate-part: the song has no separated " + *s + " (separate it, add --stems-wait)"); return; }
        p.parts = m;
        p.on = true;
        any = true;
    }
    if (p.parts && !ip->partsAvailable(p.parts)) {
        c.fail("part=" + PartsName(p.parts) + (ip->stemsReady() ? ": the song's stems have no such part (available: " + PartsName([&] { int m = 0; for (int i : ip->availableParts()) m |= PartBit(i); return m; }()) + ")"
                                                                : std::string(": the song's stems are not loaded (add --stems-wait)")));
        return;
    }
    if (c.has("isolate-sweep")) { p.on = true; any = true; }
    if (c.has("isolate-off")) { p.on = false; any = true; }
    if (any) {
        ip->setParams(p, false);
        if (!(ip->box().whole())) ip->setFresh(false);
        if (auto s = c.str("isolate-sweep")) {
            std::vector<SweepPoint> pts;
            for (const auto& item : Split(*s, ",")) {
                const auto eq = item.find('=');
                SweepPoint sp;
                double tt = 0;
                if (eq == std::string::npos || !ParseNum(item.substr(0, eq), tt) || tt < 0) { c.fail("--isolate-sweep: bad entry '" + item + "'"); return; }
                std::string rest = item.substr(eq + 1);
                const auto at = rest.find('@');
                sp.panLo = p.panLo;
                sp.panHi = p.panHi;
                if (at != std::string::npos) {
                    if (!ParsePanRange(rest.substr(at + 1), sp.panLo, sp.panHi)) { c.fail("--isolate-sweep: bad pan in '" + item + "'"); return; }
                    rest = rest.substr(0, at);
                }
                if (!ParseBand(rest, sp.lowHz, sp.highHz)) { c.fail("--isolate-sweep: bad band in '" + item + "'"); return; }
                sp.at = SecondsToFrames(tt);
                pts.push_back(sp);
            }
            ip->filter().setSweep(pts);
            Log("isolate: sweep with %zu points", pts.size());
        }
        ip->filter().snap();   // a render starts fully engaged (playback glides in instead)
        const Params q = ip->params();
        Log("isolate: %s, box %s - %s (%s - %s), stereo %s, through %s, rest %s, engaged %s, added latency 0 ms",
            q.on ? "ON" : "off", FormatHz(q.lowHz).c_str(), FormatHz(q.highHz).c_str(), NoteName(q.lowHz).c_str(), NoteName(q.highHz).c_str(),
            q.panOn ? (FormatPan(q.panLo) + " to " + FormatPan(q.panHi)).c_str() : "full width", PartsLabel(q.parts).c_str(),
            q.mute ? "muted" : (std::to_string(int(std::lround(q.amountDb))) + " dB").c_str(), ip->engagedSettings() ? "yes" : "no");
    }
    const std::string panel = c.str("isolate-panel").value_or(ip->params().on ? "open" : "");
    if (panel == "open") {
        Params keep = ip->params();
        keep.on = !c.has("isolate-off");   // opening switches it on; --isolate-off keeps it off
        const bool fresh = ip->fresh();
        pp->showIsolate(true);
        ip->setParams(keep, false);
        if (!fresh) ip->setFresh(false);
        ip->filter().snap();
    } else if (panel == "closed") {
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
    const bool mapFlags = c.has("isolate-map") || c.has("isolate-map-dump") || c.has("isolate-map-drag") || c.has("isolate-drag-test") ||
                          c.has("isolate-listen-spot") || c.has("isolate-map-keys") || c.has("isolate-map-wheel") || c.has("isolate-map-click") ||
                          c.has("isolate-map-dclick") || c.has("isolate-hover");
    if (mapFlags && !pp->isolateShown()) {
        const Params keep = ip->params();
        pp->showIsolate(true);
        ip->setParams(keep, false);
    }
    if (auto s = c.str("isolate-map-big")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-map-big: on | off"); return; }
        if (!pp->isolateShown()) pp->showIsolate(true);
        ip->setBigMap(*s == "on");
    }
    if (auto s = c.str("isolate-refine")) {
        if (*s == "open" || *s == "closed") ip->setRefineOpen(*s == "open");
        else if (*s == "click") {
            ui::Button* b = ip->refineButton();
            wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
            ev.SetEventObject(b);
            b->ProcessWindowEvent(ev);
        } else { c.fail("--isolate-refine: open | closed | click"); return; }
    }
    if (pp->isolateShown()) {
        c.frame.Layout();
        pp->Layout();
        wxTheApp->Yield(true);
    }
    if (mapFlags) {
        const auto m = ip->buildMapNow();
        if (m) Log("isolate-map: %s over the %s (%.2f-%.2f s), built in %.3f s", m->source.c_str(), m->range.c_str(), FramesToSeconds(m->a),
                   FramesToSeconds(m->b), m->seconds);
        if (auto out = c.str("isolate-map-dump"); out && m) {
            std::ofstream o(std::filesystem::u8path(*out));
            o << "{\"cols\": " << m->cols << ", \"rows\": " << m->rows << ", \"loHz\": " << kMapLoHz << ", \"hiHz\": " << kMapHiHz << ", \"source\": \""
              << m->source << "\", \"range\": \"" << m->range << "\", \"a\": " << m->a << ", \"b\": " << m->b << ", \"seconds\": " << m->seconds << ", \"db\": [";
            for (size_t i = 0; i < m->db.size(); ++i) o << (i ? "," : "") << std::round(m->db[i] * 100) / 100;
            o << "]}\n";
        }
    }
    FocusMapView* mv = ip->mapView();
    if (auto s = c.str("isolate-map-drag")) {
        for (const auto& item : Split(*s, ",")) {
            std::string it = Trim(item);
            bool shift = false, ctrl = false;
            while (!it.empty() && (it.back() == '!' || it.back() == '^')) { (it.back() == '!' ? shift : ctrl) = true; it.pop_back(); }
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
            if (gt == std::string::npos || !ParsePoint(it.substr(0, gt), h0, p0) || !ParsePoint(it.substr(gt + 1), h1, p1)) {
                c.fail("--isolate-map-drag: want HZ@PAN>HZ@PAN[:steps][!][^], got '" + item + "'");
                return;
            }
            ip->simulateMapDrag(h0, p0, h1, p1, steps, shift, ctrl);
        }
        ip->filter().snap();
        const Box b = ip->box();
        Log("isolate-map-drag: box %s - %s, stereo %s .. %s (last gesture %d)", FormatHz(b.lowHz).c_str(), FormatHz(b.highHz).c_str(),
            FormatPan(b.panLo).c_str(), FormatPan(b.panHi).c_str(), mv->lastDrag());
    }
    if (auto s = c.str("isolate-map-click")) {
        double hz = 0, pan = 0;
        if (!ParsePoint(*s, hz, pan)) { c.fail("--isolate-map-click: HZ@PAN"); return; }
        mv->simulateClick(hz, pan);
    }
    if (auto s = c.str("isolate-map-dclick")) {
        double hz = 0, pan = 0;
        if (!ParsePoint(*s, hz, pan)) { c.fail("--isolate-map-dclick: HZ@PAN"); return; }
        mv->simulateDoubleClick(hz, pan);
    }
    if (auto s = c.str("isolate-map-wheel")) {
        for (const auto& item : Split(*s, ",")) {
            const auto parts = Split(item, ":");
            double hz = 0, pan = 0, n = 0;
            const bool axis = parts.size() >= 2 && parts[0].find("axis") != std::string::npos;
            if (parts.size() < 2 || (!axis && !ParsePoint(parts[0], hz, pan)) || !ParseNum(parts[1], n)) {
                c.fail("--isolate-map-wheel: \"HZ@PAN:steps[:shift][:ctrl][:alt]\" or \"axis@PAN:steps...\", got '" + item + "'");
                return;
            }
            bool sh = false, ct = false, al = false;
            for (size_t i = 2; i < parts.size(); ++i) { sh |= parts[i] == "shift"; ct |= parts[i] == "ctrl"; al |= parts[i] == "alt"; }
            if (axis) ip->mapWheel(int(n), sh, ct, al, true);
            else mv->simulateWheel(hz, pan, int(n), sh, ct, al);
        }
    }
    if (auto s = c.str("isolate-map-keys")) {
        ip->focusMap();
        for (const auto& key : Split(*s, ",")) {
            std::string k = key;
            bool shift = false, ctrl = false, alt = false;
            for (;;) {
                if (k.rfind("shift+", 0) == 0) { shift = true; k = k.substr(6); }
                else if (k.rfind("ctrl+", 0) == 0) { ctrl = true; k = k.substr(5); }
                else if (k.rfind("alt+", 0) == 0) { alt = true; k = k.substr(4); }
                else break;
            }
            const int code = k == "left" ? WXK_LEFT : k == "right" ? WXK_RIGHT : k == "up" ? WXK_UP : k == "down" ? WXK_DOWN : k == "pageup" ? WXK_PAGEUP
                           : k == "pagedown" ? WXK_PAGEDOWN : k == "plus" ? '+' : k == "minus" ? '-' : k == "home" ? WXK_HOME
                           : k == "backspace" ? WXK_BACK : 0;
            if (!code) { c.fail("--isolate-map-keys: unknown key '" + key + "'"); return; }
            if (!ip->sendMapKey(code, shift, ctrl, alt)) { c.fail("--isolate-map-keys: '" + key + "' is not a map key"); return; }
        }
        ip->filter().snap();
    }
    if (auto s = c.str("isolate-type")) {
        for (const auto& item : Split(*s, ",")) {
            const auto eq = item.find('=');
            if (eq == std::string::npos || !ip->typeField(Trim(item.substr(0, eq)), Trim(item.substr(eq + 1)))) {
                c.fail("--isolate-type: low= / high= (Hz or a note), left= / right= (L40, C, R20, -0.4); refused: '" + item + "'");
                return;
            }
        }
        ip->filter().snap();
    }
    if (c.has("isolate-step-back") && !ip->stepBack()) { c.fail("--isolate-step-back: nothing to step back to"); return; }
    if (c.has("isolate-whole")) ip->wholeRange();
    if (auto s = c.str("isolate-click")) {
        for (const auto& name : Split(*s, ",")) {
            wxWindow* w = ip->controlByName(name);
            if (!w || !w->IsShownOnScreen()) { c.fail("--isolate-click: no shown control named '" + name + "'"); return; }
            if (auto* b = dynamic_cast<ui::Button*>(w)) {
                wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
                ev.SetEventObject(b);
                b->ProcessWindowEvent(ev);
            } else if (auto* sw = dynamic_cast<ui::Switch*>(w)) {
                sw->SetValue(!sw->GetValue());
                wxCommandEvent ev(wxEVT_CHECKBOX, sw->GetId());
                ev.SetEventObject(sw);
                ev.SetInt(sw->GetValue() ? 1 : 0);
                sw->ProcessWindowEvent(ev);
            } else {
                c.fail("--isolate-click: '" + name + "' is not a button or a switch");
                return;
            }
            Log("isolate-click: %s", name.c_str());
        }
    }
    if (c.has("isolate-separate")) {
        pp->Layout();
        wxTheApp->Yield(true);
        ui::Button* b = ip->separateButton();
        if (!b) { c.fail("--isolate-separate: no Separate stems control is shown (the stems exist, or no song)"); return; }
        wxCommandEvent ev(wxEVT_BUTTON, b->GetId());
        ev.SetEventObject(b);
        b->ProcessWindowEvent(ev);
        Log("isolate-separate: clicked '%s'", b->GetLabel().utf8_string().c_str());
    }
    if (c.has("isolate-cancel-after")) {
        const double sec = c.number("isolate-cancel-after").value_or(-1);
        if (sec < 0) { c.fail("--isolate-cancel-after: seconds"); return; }
        auto* t = new wxTimer();
        t->Bind(wxEVT_TIMER, [ip, t](wxTimerEvent&) {
            ui::Button* b = ip->cancelSeparationButton();
            if (b) {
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
    if (auto s = c.str("isolate-removed")) {
        if (*s != "on" && *s != "off") { c.fail("--isolate-removed: on | off"); return; }
        ip->setRemoved(*s == "on");
        ip->filter().snap();
    }
    if (auto s = c.str("isolate-listen-spot")) {
        double hz = 0, pan = 0;
        if (!ParsePoint(*s, hz, pan)) { c.fail("--isolate-listen-spot: HZ@PAN"); return; }
        mv->simulatePress(hz, pan, false, true);
    }
    if (auto s = c.str("isolate-hover")) {
        double hz = 0, pan = 0;
        if (!ParsePoint(*s, hz, pan)) { c.fail("--isolate-hover: HZ@PAN"); return; }
        mv->setHover(hz, pan);
    }
    if (auto s = c.str("isolate-drag-test")) {
        const LiveKind k = *s == "stereo" ? LiveKind::Stereo : *s == "removed" ? LiveKind::Removed : *s == "spot" ? LiveKind::Spot : *s == "part" ? LiveKind::Part
                         : *s == "wheel" ? LiveKind::Wheel : *s == "keys" ? LiveKind::Keys : LiveKind::Region;
        if (*s != "region" && k == LiveKind::Region) { c.fail("--isolate-drag-test: region | stereo | removed | spot | part | wheel | keys"); return; }
        if (!DragLatencyTest(c, ip, k)) return;
    }
    if (auto s = c.str("isolate-apply")) {
        if (!c.app.track()) { c.fail("--isolate-apply needs --load"); return; }
        const Params q = ip->params();
        if (!ApplyFiles(q, c.app.track(), *s, err, PartStemFor(ip, q), ip->filter().partStemOffset())) { c.fail("--isolate-apply: " + err); return; }
        Log("isolate-apply: done (%s)", PartsLabel(q.parts).c_str());
    }
    if (auto s = c.str("isolate-batch")) {
        if (!c.app.track()) { c.fail("--isolate-batch needs --load"); return; }
        std::ifstream f(std::filesystem::u8path(*s));
        if (!f) { c.fail("--isolate-batch: cannot read " + *s); return; }
        std::string line;
        int n = 0;
        while (std::getline(f, line)) {
            line = Trim(line);
            if (line.empty() || line[0] == '#') continue;
            const auto bar = line.find('|');
            if (bar == std::string::npos) { c.fail("--isolate-batch: line without '|': " + line); return; }
            Params q;
            if (!ParseSpec(Trim(line.substr(0, bar)), q, err)) { c.fail("--isolate-batch: " + err + " in: " + line); return; }
            if (!ApplyFiles(q, c.app.track(), line.substr(bar + 1), err, PartStemFor(ip, q), ip->filter().partStemOffset())) { c.fail("--isolate-batch: " + err); return; }
            ++n;
        }
        Log("isolate-batch: %d settings applied", n);
    }
    // a screenshot of the open panel waits for the map (nothing else changes)
    if (c.has("screenshot") && pp->isolateShown()) {
        if (!ip->energyMap()) ip->buildMapNow();
        ip->analyzeNow();
        pp->Layout();
        wxTheApp->Yield(true);
    }
    if (c.has("isolate-live-report")) { wxTheApp->Yield(true); ip->writeLiveReportNow(); }   // the state now (a screenshot run exits before the timer)
    if (c.has("isolate-selftest")) SelfTest(c);
    if (auto s = c.str("isolate-report")) {
        if (pp->isolateShown() && !ip->energyMap()) ip->buildMapNow();
        if (pp->isolateShown()) { ip->mapView()->Refresh(false); ip->mapView()->Update(); }
        const auto m = ip->energyMap();
        std::ofstream o(std::filesystem::u8path(*s));
        o << "{\n  \"params\": " << ParamsJson(ip->params()) << ",\n  \"filterParams\": " << ParamsJson(ip->filter().params())
          << ",\n  \"panelOpen\": " << (pp->isolateShown() ? "true" : "false") << ",\n  \"engaged\": " << (ip->engagedSettings() ? "true" : "false")
          << ",\n  \"fresh\": " << (ip->fresh() ? "true" : "false") << ",\n  \"addedLatencyMs\": 0,\n  \"stftWindow\": " << IsolateFilter::kN
          << ",\n  \"stftHop\": " << IsolateFilter::kHop << ",\n  \"map\": {\"done\": " << (m && m->done ? "true" : "false") << ", \"source\": \""
          << (m ? m->source : "") << "\", \"range\": \"" << (m ? m->range : "") << "\", \"aSec\": " << (m ? FramesToSeconds(m->a) : 0)
          << ", \"bSec\": " << (m ? FramesToSeconds(m->b) : 0) << ", \"seconds\": " << (m ? m->seconds : 0) << ", \"plot\": " << ClientRect(c, ip->mapView())
          << ", \"plotInMap\": [" << ip->mapView()->plot().x << ", " << ip->mapView()->plot().y << ", " << ip->mapView()->plot().width << ", "
          << ip->mapView()->plot().height << "], \"boxRect\": " << (ip->mapView()->boxRect().IsEmpty() ? std::string("null")
                                                                     : "[" + std::to_string(ip->mapView()->boxRect().x) + ", " + std::to_string(ip->mapView()->boxRect().y) +
                                                                           ", " + std::to_string(ip->mapView()->boxRect().width) + ", " +
                                                                           std::to_string(ip->mapView()->boxRect().height) + "]")
          << "}"
          << ",\n  \"readouts\": {\"box\": " << JsStr(ip->mapView()->boxReadout()) << ", \"pointer\": " << JsStr(ip->mapView()->hoverReadout())
          << ", \"pointerShown\": " << (ip->mapView()->hoverShown() ? "true" : "false") << ", \"pointerHz\": " << ip->mapView()->hoverHz()
          << ", \"pointerPan\": " << ip->mapView()->hoverPan() << "}"
          << ",\n  \"status\": " << JsStr(ip->statusText()) << ",\n  \"refineOpen\": " << (ip->refineOpen() ? "true" : "false")
          << ",\n  \"bigMap\": " << (ip->bigMap() ? "true" : "false") << ",\n  \"compact\": " << (ip->compact() ? "true" : "false")
          << ",\n  \"snap\": " << (ip->snap() ? "true" : "false") << ",\n  \"history\": " << ip->historySize()
          << ",\n  \"panelFit\": " << PanelFitJson(c, ip) << ",\n  \"controls\": " << ControlsJson(c, ip)
          << ",\n  \"live\": " << ip->liveStateJson() << "\n}\n";
        Log("isolate-report: %s", s->c_str());
    }
}

} // namespace

const CliModule kIsolateCli{"isolate", &Register, &Apply};

} // namespace rm
