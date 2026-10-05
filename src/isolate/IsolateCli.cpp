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
//   --isolate-report <json>   settings + state as JSON
//   --isolate-selftest        numeric + UI checks, PASS/FAIL, exit 3 on failure
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "audio/AudioDecoder.h"
#include "isolate/IsolatePanel.h"
#include "waveform/WaveformPanel.h"
#include "ui/Widgets.h"

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/utils.h>
#include <wx/textctrl.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <sstream>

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
    return ParseHz(s.substr(0, d), lo) && ParseHz(s.substr(d + 1), hi) && lo < hi;
}

bool ParsePanRange(const std::string& s, double& lo, double& hi)
{
    const auto d = s.find("..");
    if (d == std::string::npos) return false;
    if (!ParseNum(s.substr(0, d), lo) || !ParseNum(s.substr(d + 2), hi)) return false;
    return lo >= -1.0 && hi <= 1.0 && lo < hi;
}

// "f=700-5000,amount=-40,pan=-0.2..0.4,edge=0.17,stem=on,off"
bool ParseSpec(const std::string& spec, Params& p, std::string& err)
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
            p.useStem = v == "on" || v == "1" || v == "true";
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
    if (p.lowHz >= p.highHz) { err = "low must be below high"; return false; }
    return true;
}

std::string ParamsJson(const Params& p)
{
    char b[512];
    std::snprintf(b, sizeof b,
                  "{\"on\": %s, \"lowHz\": %.3f, \"highHz\": %.3f, \"amountDb\": %.2f, \"mute\": %s, \"panOn\": %s, \"panLo\": %.3f, "
                  "\"panHi\": %.3f, \"useStem\": %s, \"edgeOct\": %.4f}",
                  p.on ? "true" : "false", p.lowHz, p.highHz, p.amountDb, p.mute ? "true" : "false", p.panOn ? "true" : "false",
                  p.panLo, p.panHi, p.useStem ? "true" : "false", p.edgeOct);
    return b;
}

bool ApplyFiles(const Params& p, const AudioDataPtr& mix, const std::string& list, std::string& err)
{
    for (const auto& pair : Split(list, ",;")) {
        const auto eq = pair.find('=');
        if (eq == std::string::npos) { err = "bad pair '" + pair + "' (want in.wav=out.wav)"; return false; }
        const std::string in = Trim(pair.substr(0, eq)), out = Trim(pair.substr(eq + 1));
        DecodeResult r = DecodeAudioFile(in);
        if (!r.audio) { err = "cannot read " + in + ": " + r.error; return false; }
        std::vector<float> y = ApplyMaskOffline(p, mix, r.audio);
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

    // 6. UI: drive the panel's real handlers.
    PracticePanel* pp = c.frame.practice();
    IsolatePanel* ip = pp ? pp->isolate() : nullptr;
    if (ip && c.app.track()) {
        const Params saved = ip->params();
        const bool wasShown = pp->isolateShown();
        pp->showIsolate(true);
        c.frame.Layout();
        pp->Layout();
        t.check(pp->isolateShown() && ip->isOn() && ip->filter().params().on, "Isolate solo opens the panel and switches it on");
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
    p.AddLongOption("isolate-report", "write the Isolate settings and state as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("isolate-selftest", "Isolate numeric + UI self-test (exit 3 on failure)");
}

void Apply(CliContext& c)
{
    PracticePanel* pp = c.frame.practice();
    IsolatePanel* ip = pp ? pp->isolate() : nullptr;
    if (!ip) return;
    const bool automated = c.has("screenshot") || c.has("render-wav") || c.has("exit-after");
    const bool any = c.has("isolate") || c.has("isolate-preset") || c.has("isolate-pan") || c.has("isolate-stem") || c.has("isolate-sweep") ||
                     c.has("isolate-apply") || c.has("isolate-batch") || c.has("isolate-off");
    if (automated) ip->useDefaults();   // scripted runs never use or overwrite the user's saved settings
    ip->refreshStems();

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
        p.useStem = *s == "on";
        if (p.useStem && !ip->stemAvailable()) { c.fail("--isolate-stem on: this song has no guitar stem loaded (separate it, add --stems-wait)"); return; }
        if (p.useStem) p.on = true;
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
    if (panel == "open") {
        const Params keep = ip->params();
        pp->showIsolate(true);
        ip->setParams(keep, false);   // opening switches it on; --isolate-off keeps it off
        ip->filter().snap();
    } else if (panel == "closed") {
        const Params keep = ip->params();
        pp->showIsolate(false);
        ip->setParams(keep, false);
    } else if (!panel.empty()) {
        c.fail("--isolate-panel: open | closed");
        return;
    }

    if (auto s = c.str("isolate-apply")) {
        if (!c.app.track()) { c.fail("--isolate-apply needs --load"); return; }
        if (!ApplyFiles(ip->params(), c.app.track(), *s, err)) { c.fail("--isolate-apply: " + err); return; }
        Log("isolate-apply: done");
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
            if (!ApplyFiles(q, c.app.track(), line.substr(bar + 1), err)) { c.fail("--isolate-batch: " + err); return; }
            ++n;
        }
        Log("isolate-batch: %d settings applied", n);
    }
    if (c.has("isolate-selftest")) SelfTest(c);
    if (auto s = c.str("isolate-report")) {
        std::ofstream o(std::filesystem::u8path(*s));
        o << "{\n  \"params\": " << ParamsJson(ip->params()) << ",\n  \"panelOpen\": " << (pp->isolateShown() ? "true" : "false")
          << ",\n  \"guitarStemAvailable\": " << (ip->stemAvailable() ? "true" : "false") << ",\n  \"matchingPreset\": \"" << ip->matchingPreset()
          << "\",\n  \"addedLatencyMs\": 0,\n  \"stftWindow\": " << IsolateFilter::kN << ",\n  \"stftHop\": " << IsolateFilter::kHop << "\n}\n";
        Log("isolate-report: %s", s->c_str());
    }
}

} // namespace

const CliModule kIsolateCli{"isolate", &Register, &Apply};

} // namespace rm
