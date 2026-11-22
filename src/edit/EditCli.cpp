// Edit piece CLI: script waveform edits headless, save / export, report, self-test, and
// put the edit UI in a state for screenshots. Owned by: edit piece.
//
//   --edit "<cmd>; <cmd>; ..."   run edit commands in order (the same code paths as the UI):
//        select A B | select-all | deselect | seek T
//        cut [A B] | copy [A B] | paste [AT] | paste-new | delete [A B] | crop [A B] | silence [A B]
//        amplify DB [DBR] [in A B] | normalize DB [per-channel] [in A B]
//        fade-in [A B] [linear|log|cosine] | fade-out [A B] [curve]
//        undo [N] | redo [N] | history N (0 = Open) | clear-history
//        loop-selection | select-loop | link on|off | save [backup]
//        wait S (let the app run S seconds) | idle (until background analysis is done)
//      Times: seconds (12.5), m:ss.fff, 120ms, or exact samples (#551250 / 551250smp).
//      Without a range, cut/copy/delete/crop use the selection; level commands use the
//      selection or the whole file; paste goes to the playhead and replaces the selection.
//   --save-as <path>      write the edited audio and make it the document (Save As)
//   --export <path>       write a copy (the document keeps its file); --export-selection: only the selection
//   --format <f>          wav16 | wav24 | wav32f | flac16 | flac24 | mp3[@kbps] (default: from the extension)
//   --sample-rate <hz>    output sample rate (8000..192000, default 44100 or the file's own rate for Save)
//   --dither              TPDF dither when writing 16/24-bit
//   --edit-report <json>  document state: length, history, selection, loop, sections, stems stale flag, peaks
//   --edit-selftest       numeric checks of every operation + undo on the loaded song (PASS/FAIL, exit 3)
//   --edit-keytest        (with --edit-selftest) the shortcuts typed as key messages through the message loop
//   --edit-show <what>    UI state for screenshots: menu | amplify[:dB[/rightdB]] | normalize | fade | history | save-as | export | level[:dB]
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "edit/EditController.h"
#include "edit/Editor.h"
#include "stems/StemsPanel.h"
#include "waveform/WaveformPanel.h"

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/utils.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/textctrl.h>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>

namespace rm {
namespace {

using namespace edit;

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("edit", "edit script: \"cut 10 12.5; amplify 3; normalize -1; fade-in 0 2\" (see EditCli.cpp)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("save-as", "write the edited audio to this file and make it the document", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("export", "write a copy of the edited audio to this file", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("export-selection", "--export writes only the selection");
    p.AddLongOption("format", "wav16 | wav24 | wav32f | flac16 | flac24 | mp3[@kbps]", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("sample-rate", "output sample rate in Hz", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("dither", "TPDF dither when writing 16/24-bit");
    p.AddLongOption("edit-report", "write the edit document state as JSON", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("edit-selftest", "numeric self-test of every edit operation and undo");
    p.AddLongSwitch("edit-keytest", "with --edit-selftest: drive the shortcuts with real key messages (Windows)");
    p.AddLongOption("edit-show", "edit UI for screenshots: menu | amplify[:dB[/rightdB]] | normalize | fade | history | save-as | export | level[:dB]", wxCMD_LINE_VAL_STRING);
}

std::vector<std::string> Split(const std::string& s, char sep)
{
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == sep) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    out.push_back(cur);
    return out;
}

std::vector<std::string> Words(const std::string& s)
{
    std::istringstream is(s);
    std::vector<std::string> w;
    std::string x;
    while (is >> x) w.push_back(x);
    return w;
}

bool ParseTime(const std::string& s, int64_t& frames)
{
    double f = 0;
    if (!WaveformPanel::ParseClock(wxString::FromUTF8(s), kEngineSampleRate, f)) return false;
    frames = int64_t(std::llround(f));
    return frames >= 0;
}

bool ParseNum(const std::string& s, double& v)
{
    char* e = nullptr;
    v = std::strtod(s.c_str(), &e);
    return e != s.c_str() && *e == 0;
}

std::string JsonStr(const std::string& s)
{
    std::string o = "\"";
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += c;
    }
    return o + "\"";
}

std::string SectionsJson(LoopControls* lc)
{
    std::string o = "[";
    for (size_t i = 0; i < lc->sections().size(); ++i) {
        const auto& s = lc->sections()[i];
        char b[160];
        std::snprintf(b, sizeof b, "%s{\"name\":%s,\"a\":%lld,\"b\":%lld}", i ? "," : "", JsonStr(s.name).c_str(),
                      static_cast<long long>(s.a), static_cast<long long>(s.b));
        o += b;
    }
    return o + "]";
}

// One script command. Returns false with an error message.
bool RunCommand(Editor& ed, const std::vector<std::string>& w, std::string& err)
{
    const std::string& c = w[0];
    auto range = [&](size_t i, int64_t& a, int64_t& b) -> int {   // 1 = parsed, 0 = absent, -1 = bad
        if (w.size() <= i) return 0;
        if (w.size() < i + 2 || !ParseTime(w[i], a) || !ParseTime(w[i + 1], b)) { err = c + ": expected two times, A B"; return -1; }
        if (b <= a) { err = c + ": the range end must be after its start"; return -1; }
        return 1;
    };
    auto withRange = [&](size_t i, const std::function<bool(int64_t, int64_t)>& fn, bool needSel) -> bool {
        int64_t a = 0, b = 0;
        const int r = range(i, a, b);
        if (r < 0) return false;
        if (r == 0) {
            if (needSel && !ed.hasSelection()) { err = c + ": no selection (give A B or select first)"; return false; }
            ed.targetRange(a, b);
        }
        if (!fn(a, b)) { err = c + ": " + ed.lastError(); return false; }
        return true;
    };
    // "in A B" suffix for level commands
    auto inRange = [&](size_t from, int64_t& a, int64_t& b) -> int {
        for (size_t i = from; i < w.size(); ++i)
            if (w[i] == "in") {
                if (w.size() < i + 3 || !ParseTime(w[i + 1], a) || !ParseTime(w[i + 2], b) || b <= a) { err = c + ": 'in' expects A B"; return -1; }
                return 1;
            }
        ed.targetRange(a, b);
        return 0;
    };

    if (c == "select") {
        int64_t a, b;
        if (range(1, a, b) != 1) { if (err.empty()) err = "select: expected A B"; return false; }
        ed.setSelection(a, b);
        return true;
    }
    if (c == "select-all") { ed.selectAll(); return true; }
    if (c == "deselect") { ed.setSelection(0, 0); return true; }
    if (c == "seek") {
        int64_t t;
        if (w.size() < 2 || !ParseTime(w[1], t)) { err = "seek: expected a time"; return false; }
        AppContext::Get().engine().seek(t);
        return true;
    }
    if (c == "cut") return withRange(1, [&](int64_t a, int64_t b) { return ed.cutRange(a, b); }, true);
    if (c == "copy") return withRange(1, [&](int64_t a, int64_t b) { return ed.copyRange(a, b); }, true);
    if (c == "delete") return withRange(1, [&](int64_t a, int64_t b) { return ed.deleteRange(a, b); }, true);
    if (c == "crop" || c == "trim") return withRange(1, [&](int64_t a, int64_t b) { return ed.cropRange(a, b); }, true);
    if (c == "silence") return withRange(1, [&](int64_t a, int64_t b) { return ed.silenceRange(a, b); }, false);
    if (c == "paste") {
        bool ok;
        if (w.size() >= 2) {
            int64_t at;
            if (!ParseTime(w[1], at)) { err = "paste: expected a time"; return false; }
            ok = ed.pasteAt(at, 0, 0);
        } else {
            ok = ed.paste();
        }
        if (!ok) err = "paste: " + ed.lastError();
        return ok;
    }
    if (c == "paste-new") { if (!ed.pasteToNew()) { err = "paste-new: " + ed.lastError(); return false; } return true; }
    if (c == "amplify") {
        double l, r;
        if (w.size() < 2 || !ParseNum(w[1], l)) { err = "amplify: expected a gain in dB"; return false; }
        r = l;
        if (w.size() >= 3 && w[2] != "in" && !ParseNum(w[2], r)) { err = "amplify: bad right-channel gain"; return false; }
        int64_t a, b;
        if (inRange(2, a, b) < 0) return false;
        if (!ed.amplifyRange(a, b, l, r)) { err = "amplify: " + ed.lastError(); return false; }
        return true;
    }
    if (c == "normalize") {
        double db;
        if (w.size() < 2 || !ParseNum(w[1], db)) { err = "normalize: expected a peak level in dBFS"; return false; }
        const bool per = std::find(w.begin(), w.end(), "per-channel") != w.end();
        int64_t a, b;
        if (inRange(2, a, b) < 0) return false;
        if (!ed.normalizeRange(a, b, db, per)) { err = "normalize: " + ed.lastError(); return false; }
        return true;
    }
    if (c == "fade-in" || c == "fade-out") {
        FadeCurve curve = FadeCurve::Linear;
        std::vector<std::string> rest(w.begin(), w.end());
        if (rest.size() == 2 || rest.size() == 4) {
            if (!ParseFadeCurve(rest.back(), curve)) { err = c + ": unknown curve " + rest.back() + " (linear, log, cosine)"; return false; }
            rest.pop_back();
        }
        int64_t a = 0, b = 0;
        if (rest.size() == 3) {
            if (!ParseTime(rest[1], a) || !ParseTime(rest[2], b) || b <= a) { err = c + ": expected A B"; return false; }
        } else {
            ed.targetRange(a, b);
        }
        if (!ed.fadeRange(a, b, c == "fade-in", curve)) { err = c + ": " + ed.lastError(); return false; }
        return true;
    }
    if (c == "undo" || c == "redo") {
        int n = 1;
        if (w.size() >= 2) n = std::max(1, std::atoi(w[1].c_str()));
        for (int i = 0; i < n; ++i)
            if (!(c == "undo" ? ed.undo() : ed.redo())) { err = c + ": " + ed.lastError(); return false; }
        return true;
    }
    if (c == "history") {
        if (w.size() < 2 || !ed.goTo(std::atoi(w[1].c_str()))) { err = "history: " + ed.lastError(); return false; }
        return true;
    }
    if (c == "clear-history") { ed.clearHistory(); return true; }
    if (c == "wait" || c == "idle") {
        // Let the app run between edits as it does for a user: `wait S` pumps events for S seconds,
        // `idle` until background work (spectrum, beat analysis, stems lookup) is done (max 30 s).
        double sec = c == "wait" ? 1.0 : 30.0;
        if (c == "wait" && (w.size() < 2 || !ParseNum(w[1], sec))) { err = "wait: expected seconds"; return false; }
        const auto t0 = std::chrono::steady_clock::now();
        auto busy = [&] {
            const Spectrogram& sp = ed.waveform()->spectrogram();
            return !sp.ready() || sp.refining() || !ed.loops()->analysisReady() ||
                   (ed.stems() && ed.stems()->phase() == StemsPanel::Phase::Hashing);
        };
        for (;;) {
            const double el = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            if (el >= sec || (c == "idle" && el > 0.05 && !busy())) break;
            wxTheApp->Yield(true);
            wxMilliSleep(5);
        }
        Log("edit: %s %.2f s", c.c_str(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
        return true;
    }
    if (c == "loop-selection") { if (!ed.loopSelection()) { err = "loop-selection: " + ed.lastError(); return false; } return true; }
    if (c == "select-loop") { if (!ed.selectLoop()) { err = "select-loop: " + ed.lastError(); return false; } return true; }
    if (c == "link") {
        if (w.size() < 2 || (w[1] != "on" && w[1] != "off")) { err = "link: on|off"; return false; }
        ed.setLinkedToLoop(w[1] == "on");
        return true;
    }
    if (c == "save") {
        bool needs = false;
        if (!ed.save(w.size() > 1 && w[1] == "backup", &needs)) { err = "save: " + ed.lastError(); return false; }
        return true;
    }
    err = "unknown edit command '" + c + "'";
    return false;
}

// ---------------------------------------------------------------- self-test

struct SelfTest {
    std::vector<std::string> lines;
    bool ok = true;
    void check(const char* name, bool pass, const std::string& detail)
    {
        if (!pass) ok = false;
        lines.push_back(std::string("edit-selftest: ") + (pass ? "PASS " : "FAIL ") + name + "  " + detail);
    }
};

bool SameSamples(const float* a, const float* b, int64_t frames) { return std::memcmp(a, b, size_t(frames) * kChannels * sizeof(float)) == 0; }

void RunSelfTest(Editor& ed, LoopControls* lc, SelfTest& T)
{
    char d[256];
    const AudioDataPtr orig = ed.audio();
    const int64_t L = orig->frames();
    const float* o = orig->samples.data();
    const int sr = orig->sampleRate;
    const int baseIndex = ed.historyIndex();
    ed.setSelection(0, 0);

    // 1. cut exactly [a, b)
    const int64_t a = 10 * sr + 17, b = int64_t(12.5 * sr) + 3;
    ed.cutRange(a, b);
    {
        const AudioDataPtr x = ed.audio();
        const bool len = x->frames() == L - (b - a);
        const bool before = SameSamples(x->samples.data(), o, a);
        const bool after = SameSamples(x->samples.data() + a * kChannels, o + b * kChannels, L - b);
        std::snprintf(d, sizeof d, "length %lld = %lld - %lld; before cut identical: %s; after cut identical at offset -%lld: %s",
                      static_cast<long long>(x->frames()), static_cast<long long>(L), static_cast<long long>(b - a),
                      before ? "yes" : "no", static_cast<long long>(b - a), after ? "yes" : "no");
        T.check("cut_exact", len && before && after, d);
        T.check("cut_clipboard", ed.clipboardFrames() == b - a, std::to_string(ed.clipboardFrames()) + " frames on the clipboard");
    }
    ed.undo();
    T.check("undo_cut_bit_identical", ed.audio()->frames() == L && SameSamples(ed.audio()->samples.data(), o, L), "memcmp of the whole song");

    // 2. copy + paste inserts identical samples at p
    const int64_t ca = 30 * sr, cb = 31 * sr + 500, p = 5 * sr + 11;
    ed.copyRange(ca, cb);
    ed.pasteAt(p, 0, 0);
    {
        const AudioDataPtr x = ed.audio();
        const int64_t n = cb - ca;
        const bool len = x->frames() == L + n;
        const bool head = SameSamples(x->samples.data(), o, p);
        const bool mid = SameSamples(x->samples.data() + p * kChannels, o + ca * kChannels, n);
        const bool tail = SameSamples(x->samples.data() + (p + n) * kChannels, o + p * kChannels, L - p);
        std::snprintf(d, sizeof d, "length %lld = %lld + %lld; head %s, pasted == copied %s, tail shifted +%lld %s",
                      static_cast<long long>(x->frames()), static_cast<long long>(L), static_cast<long long>(n), head ? "ok" : "BAD",
                      mid ? "ok" : "BAD", static_cast<long long>(n), tail ? "ok" : "BAD");
        T.check("copy_paste_identical", len && head && mid && tail, d);
        T.check("paste_selects_pasted", ed.hasSelection() && ed.selA() == p && ed.selB() == p + n, "selection = pasted span");
    }
    // paste replacing a selection
    ed.setSelection(40 * sr, 42 * sr);
    ed.paste();
    T.check("paste_replaces_selection", ed.audio()->frames() == L + 2 * (cb - ca) - 2 * sr,
            std::to_string(ed.audio()->frames()) + " frames after replacing 2 s with " + std::to_string(cb - ca));
    ed.undo();
    ed.undo();
    T.check("undo_paste_bit_identical", ed.audio()->frames() == L && SameSamples(ed.audio()->samples.data(), o, L), "memcmp");

    // 3. delete and crop lengths/content
    ed.deleteRange(a, b);
    T.check("delete_length", ed.audio()->frames() == L - (b - a) &&
            SameSamples(ed.audio()->samples.data() + a * kChannels, o + b * kChannels, L - b), "same as cut, no clipboard change");
    ed.undo();
    ed.cropRange(a, b);
    T.check("crop_length_content", ed.audio()->frames() == b - a && SameSamples(ed.audio()->samples.data(), o + a * kChannels, b - a),
            std::to_string(ed.audio()->frames()) + " frames kept");
    ed.undo();

    // 4. amplify: +6.0206 dB doubles; clipping only in integer files (float keeps overs)
    {
        const int64_t s = 60 * sr, e = 61 * sr;
        ed.amplifyRange(s, e, 20.0 * std::log10(2.0), 20.0 * std::log10(2.0));
        const float* x = ed.audio()->samples.data();
        double maxErr = 0;
        for (int64_t i = s * kChannels; i < e * kChannels; ++i) maxErr = std::max(maxErr, std::fabs(double(x[i]) - 2.0 * o[i]));
        const bool outside = SameSamples(x, o, s) && SameSamples(x + e * kChannels, o + e * kChannels, L - e);
        std::snprintf(d, sizeof d, "max |y - 2x| = %.3g, outside the range untouched: %s", maxErr, outside ? "yes" : "no");
        T.check("amplify_doubles", maxErr < 1e-6 && outside, d);
        ed.undo();
        ed.amplifyRange(s, e, 6.0, 6.0);
        x = ed.audio()->samples.data();
        double worst = 0;
        for (int64_t i = s * kChannels; i < e * kChannels; ++i)
            if (std::fabs(o[i]) > 1e-3) worst = std::max(worst, std::fabs(double(x[i]) / o[i] - std::pow(10.0, 0.3)));
        std::snprintf(d, sizeof d, "+6.00 dB = x%.5f, worst ratio error %.2g", std::pow(10.0, 0.3), worst);
        T.check("amplify_6db_ratio", worst < 1e-5, d);
        ed.undo();
    }

    // 5. normalize hits the requested peak (linked and per channel)
    {
        const int64_t s = 90 * sr, e = 95 * sr;
        ed.normalizeRange(s, e, -1.0, false);
        float pl, pr;
        MeasurePeak(ed.audio()->samples.data() + s * kChannels, e - s, pl, pr);
        const double want = std::pow(10.0, -1.0 / 20.0);
        std::snprintf(d, sizeof d, "peak %.7f (want %.7f = -1.0 dBFS), L %.4f R %.4f", std::max(pl, pr), want, pl, pr);
        T.check("normalize_peak", std::fabs(std::max(pl, pr) - want) < 2e-7, d);
        ed.undo();
        ed.normalizeRange(s, e, -3.0, true);
        MeasurePeak(ed.audio()->samples.data() + s * kChannels, e - s, pl, pr);
        const double w3 = std::pow(10.0, -3.0 / 20.0);
        std::snprintf(d, sizeof d, "L %.7f R %.7f (want %.7f each)", pl, pr, w3);
        T.check("normalize_per_channel", std::fabs(pl - w3) < 2e-7 && std::fabs(pr - w3) < 2e-7, d);
        ed.undo();
    }

    // 6. fades: sample-exact gain law, monotonic, 0 at the start (in) / end (out)
    for (int in = 1; in >= 0; --in) {
        for (FadeCurve curve : {FadeCurve::Linear, FadeCurve::Logarithmic, FadeCurve::Cosine}) {
            const int64_t s = 120 * sr, e = 122 * sr, n = e - s;
            ed.fadeRange(s, e, in == 1, curve);
            const float* x = ed.audio()->samples.data();
            bool exact = true, mono = true;
            double prevG = in ? -1 : 2;
            for (int64_t i = 0; i < n; ++i) {
                const double g = in ? FadeInGain(i, n, curve) : FadeInGain(n - 1 - i, n, curve);
                for (int ch = 0; ch < kChannels; ++ch) {
                    const size_t k = size_t((s + i) * kChannels + ch);
                    if (x[k] != float(double(o[k]) * g)) exact = false;
                }
                if (in ? g < prevG : g > prevG) mono = false;
                prevG = g;
            }
            const size_t first = size_t(s * kChannels), last = size_t((e - 1) * kChannels);
            const bool ends = in ? (x[first] == 0.f && x[first + 1] == 0.f && x[last] == o[last])
                                 : (x[last] == 0.f && x[last + 1] == 0.f && x[first] == o[first]);
            const bool outside = SameSamples(x, o, s) && SameSamples(x + e * kChannels, o + e * kChannels, L - e);
            std::snprintf(d, sizeof d, "%s %s: exact %s, monotonic %s, endpoints %s, outside untouched %s", in ? "in" : "out",
                          FadeCurveName(curve), exact ? "yes" : "no", mono ? "yes" : "no", ends ? "yes" : "no", outside ? "yes" : "no");
            T.check(in ? "fade_in" : "fade_out", exact && mono && ends && outside, d);
            ed.undo();
        }
    }

    // 7. markers follow the audio: sections after a cut move left by the cut length; undo restores them
    {
        const auto before = lc->sections();
        const int64_t ka = 20 * sr, kb = 23 * sr;
        ed.cutRange(ka, kb);
        const auto after = lc->sections();
        bool shifted = true;
        size_t j = 0;
        for (const auto& s : before) {
            if (s.b <= ka) { if (j >= after.size() || after[j].a != s.a || after[j].b != s.b) shifted = false; ++j; }
            else if (s.a >= kb) { if (j >= after.size() || after[j].a != s.a - (kb - ka) || after[j].b != s.b - (kb - ka)) shifted = false; ++j; }
            else ++j;   // spans the cut: shrinks (checked below)
        }
        std::snprintf(d, sizeof d, "%zu sections before, %zu after; later ones moved by -%lld frames", before.size(), after.size(),
                      static_cast<long long>(kb - ka));
        T.check("sections_follow_cut", shifted && after.size() <= before.size(), d);
        ed.undo();
        bool same = lc->sections().size() == before.size();
        for (size_t i = 0; same && i < before.size(); ++i) same = lc->sections()[i].a == before[i].a && lc->sections()[i].b == before[i].b;
        T.check("undo_restores_sections", same, "sections identical after undo");
        ed.pasteAt(10 * sr, 0, 0);   // clipboard = the 3 s just cut
        bool right = true;
        for (size_t i = 0; i < before.size() && i < lc->sections().size(); ++i)
            if (before[i].a >= 10 * sr && lc->sections()[i].a != before[i].a + (kb - ka)) right = false;
        T.check("sections_follow_paste", right, "sections after the paste point moved right by the pasted length");
        ed.undo();
    }

    // 8. redo returns the same audio; back at the start everything is bit-identical
    ed.amplifyRange(0, L, -3, -3);
    std::vector<float> amp(ed.audio()->samples.begin(), ed.audio()->samples.end());
    ed.undo();
    ed.redo();
    T.check("redo_identical", ed.audio()->samples == amp, "redo reproduces the edited samples");
    ed.goTo(baseIndex);
    T.check("history_back_to_open", ed.historyIndex() == baseIndex && ed.audio()->frames() == L &&
            SameSamples(ed.audio()->samples.data(), o, L), "History row 'Open': bit-identical original");
    T.check("not_modified_at_open", !ed.modified(), "modified flag clears when back at the saved state");
}

// The real gestures and menus: synthetic mouse events on the waveform, menu commands on the frame.
void RunUiSelfTest(MainFrame& frame, Editor& ed, LoopControls* lc, SelfTest& T)
{
    char d[256];
    WaveformPanel* wave = frame.practice()->waveform();
    const int sr = kEngineSampleRate;
    const bool savedLink = ed.linkedToLoop();
    const int64_t loopA0 = lc->loopA(), loopB0 = lc->loopB();
    const bool loopOn0 = lc->enabled();
    const int baseIndex = ed.historyIndex();
    wave->zoomToFit();
    wave->Update();
    const wxRect area = wave->waveArea();
    const int y = area.y + area.height / 4;
    auto mouse = [&](wxEventType t, int x, bool shift = false, bool ctrl = false) {
        wxMouseEvent e(t);
        e.SetPosition(wxPoint(x, y));
        e.SetEventObject(wave);
        e.m_leftDown = t != wxEVT_LEFT_UP;
        e.m_shiftDown = shift;
        e.m_controlDown = ctrl;
        wave->GetEventHandler()->ProcessEvent(e);
    };
    auto drag = [&](int x0, int x1, bool shift = false, bool ctrl = false) {
        mouse(wxEVT_LEFT_DOWN, x0, shift, ctrl);
        for (int k = 1; k <= 6; ++k) mouse(wxEVT_MOTION, x0 + (x1 - x0) * k / 6, shift, ctrl);
        mouse(wxEVT_LEFT_UP, x1, shift, ctrl);
    };
    auto xAt = [&](double sec) { return wave->frameToX(SecondsToFrames(sec, sr)); };

    // 1. unlinked (default): with the loop off a drag selects for editing and leaves the loop alone;
    //    with the loop on, Ctrl+drag does (round 9 loop-feel: a plain drag then moves the loop, exactly)
    ed.setLinkedToLoop(false);
    lc->setRegion(100 * sr, 110 * sr, false);
    int64_t la = lc->loopA(), lb = lc->loopB();
    drag(xAt(20), xAt(25));
    std::snprintf(d, sizeof d, "loop off: selection %.3f..%.3f s, loop still %.3f..%.3f s (%s)", FramesToSeconds(ed.selA()),
                  FramesToSeconds(ed.selB()), FramesToSeconds(lc->loopA()), FramesToSeconds(lc->loopB()), lc->enabled() ? "on" : "off");
    T.check("drag_selects_independently_of_loop_off", ed.hasSelection() && lc->loopA() == la && lc->loopB() == lb && !lc->enabled(), d);
    lc->setRegion(100 * sr, 110 * sr, true);
    la = lc->loopA(); lb = lc->loopB();
    drag(xAt(40), xAt(50), false, true);
    std::snprintf(d, sizeof d, "loop on, Ctrl+drag: selection %.3f..%.3f s, loop still %.3f..%.3f s", FramesToSeconds(ed.selA()),
                  FramesToSeconds(ed.selB()), FramesToSeconds(lc->loopA()), FramesToSeconds(lc->loopB()));
    T.check("ctrl_drag_selects_independently_of_loop", ed.hasSelection() && lc->loopA() == la && lc->loopB() == lb && lc->enabled(), d);
    drag(xAt(30), xAt(60));
    const int64_t fa = wave->xToFrame(xAt(30)), fb = wave->xToFrame(xAt(60));
    std::snprintf(d, sizeof d, "loop on, drag: selection %.3f..%.3f s, loop %.3f..%.3f s", FramesToSeconds(ed.selA()), FramesToSeconds(ed.selB()),
                  FramesToSeconds(lc->loopA()), FramesToSeconds(lc->loopB()));
    T.check("drag_with_loop_on_moves_loop_exactly", ed.hasSelection() && std::llabs(ed.selA() - fa) <= 2 && std::llabs(ed.selB() - fb) <= 2 &&
            lc->loopA() == ed.selA() && lc->loopB() == ed.selB() && lc->enabled(), d);
    // 2. Shift+click extends the selection to the pointer
    mouse(wxEVT_LEFT_DOWN, xAt(80), true);
    mouse(wxEVT_LEFT_UP, xAt(80), true);
    std::snprintf(d, sizeof d, "selection %.3f..%.3f s after Shift+click at 80 s", FramesToSeconds(ed.selA()), FramesToSeconds(ed.selB()));
    T.check("shift_click_extends", std::llabs(ed.selA() - fa) <= 2 && std::llabs(ed.selB() - wave->xToFrame(xAt(80))) <= 2, d);
    // 3. selection -> loop and loop -> selection
    ed.loopSelection();
    T.check("loop_the_selection", lc->loopA() == ed.selA() && lc->loopB() == ed.selB() && lc->enabled(), "loop = selection, on");
    lc->setRegion(120 * sr, 130 * sr, true);
    ed.selectLoop();
    T.check("select_the_loop", ed.selA() == 120 * sr && ed.selB() == 130 * sr, "selection = loop");
    // 4. linked: the drag also sets the loop (pre-edit behavior)
    ed.setLinkedToLoop(true);
    drag(xAt(140), xAt(150));
    std::snprintf(d, sizeof d, "loop %.3f..%.3f s after a linked drag over 140..150 s", FramesToSeconds(lc->loopA()), FramesToSeconds(lc->loopB()));
    T.check("linked_drag_sets_loop", lc->loopA() > 135 * sr && lc->loopB() < 155 * sr && lc->loopB() > lc->loopA(), d);
    ed.setLinkedToLoop(false);

    // 5. menus: Edit > Cut / Undo / Paste through the frame's menu commands
    wxMenuBar* mb = frame.GetMenuBar();
    auto menu = [&](const char* m, const char* item) {
        const int id = mb->FindMenuItem(m, item);
        if (id == wxNOT_FOUND) return false;
        wxCommandEvent e(wxEVT_MENU, id);
        e.SetEventObject(&frame);
        frame.GetEventHandler()->ProcessEvent(e);
        return true;
    };
    const int64_t L = ed.length();
    ed.setSelection(10 * sr, 12 * sr);
    const bool cutOk = menu("Edit", "Cut") && ed.length() == L - 2 * sr;
    const std::string undoName = ed.undoLabel();
    const bool undoOk = menu("Edit", "Undo Cut") && ed.length() == L;
    ed.setSelection(0, 0);
    AppContext::Get().engine().seek(5 * sr);
    const bool pasteOk = menu("Edit", "Paste") && ed.length() == L + 2 * sr;
    std::snprintf(d, sizeof d, "Edit>Cut %s, menu reads \"%s\", Edit>Undo %s, Edit>Paste at the playhead %s", cutOk ? "ok" : "FAIL",
                  undoName.c_str(), undoOk ? "ok" : "FAIL", pasteOk ? "ok" : "FAIL");
    T.check("edit_menu_commands", cutOk && undoOk && pasteOk && undoName == "Undo Cut", d);
    const bool selAll = menu("Edit", "Select All") && ed.hasSelection() && ed.selA() == 0 && ed.selB() == ed.length();
    T.check("select_all_menu", selAll, "Edit>Select All selects the whole song");
    ed.goTo(baseIndex);
    ed.setSelection(0, 0);
    lc->setRegion(loopA0, loopB0, loopOn0);
    lc->commit();
    ed.setLinkedToLoop(savedLink);
}

// The Level control in the status strip under the waveform: where it is (never over the waveform,
// labels not cut) at 1280x720 and 1600x900, a knob drag and a typed value through its own event
// handlers (numeric check of the gain on the samples, one undo step, bit-identical undo), and that it
// shows the Amplify dialog's preview value (and its clip warning).
void RunLevelSelfTest(MainFrame& frame, Editor& ed, SelfTest& T)
{
    char d[512];
    EditController* ui = frame.editUi();
    LevelControl* lv = ui ? ui->level() : nullptr;
    WaveformPanel* wave = frame.practice()->waveform();
    const int sr = kEngineSampleRate;
    const int baseIndex = ed.historyIndex();
    if (!lv) { T.check("level_control_exists", false, "no Level control"); return; }
    auto pump = [](int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until) {
            wxTheApp->Yield(true);
            wxMilliSleep(2);
        }
    };

    // 1. placement and labels at the two window sizes (selection and no selection, value with a sign)
    const wxSize savedClient = frame.GetClientSize();
    for (const wxSize want : {wxSize(1280, 720), wxSize(1600, 900)}) {
        frame.SetClientSize(want);
        frame.Layout();
        pump(120);
        lv->place();
        for (int pass = 0; pass < 2; ++pass) {
            if (pass == 0) ed.setSelection(0, 0);
            else ed.setSelection(20 * sr, 35 * sr);
            lv->place();
            const wxRect r = lv->GetRect(), area = wave->waveArea(), slot = wave->statusSlotRect();
            const wxSize cs = wave->GetClientSize();
            const bool placed = lv->IsShown() && !slot.IsEmpty() && r == slot && r.y > area.GetBottom() && !r.Intersects(area) &&
                                r.GetBottom() < cs.y && r.GetRight() < cs.x;
            std::snprintf(d, sizeof d, "%dx%d %s: control %d,%d %dx%d, waveform area %d,%d %dx%d, panel %dx%d", want.x, want.y,
                          pass ? "selection" : "no selection", r.x, r.y, r.width, r.height, area.x, area.y, area.width, area.height, cs.x, cs.y);
            T.check(pass ? "level_in_strip_under_waveform_sel" : "level_in_strip_under_waveform", placed, d);
            wxString why;
            const bool fit = lv->labelsFit(&why);
            T.check("level_labels_fit", fit, std::string(wxString::Format("%dx%d: ", want.x, want.y).utf8_string()) + why.utf8_string());
        }
        // the strip keeps all of its own content whole beside the Level control: Split view, pointer
        // over the spectrum (the fullest readouts: zoom samples/px, cursor sample #, note, Spectrum range)
        // and the "Zoom to" button with its text
        {
            const WaveView savedMode = wave->viewMode();
            wave->setViewMode(WaveView::Split);
            wave->setViewExact(10.0 * sr, 50.0 * sr, false);
            pump(60);
            wave->setHover(27.3 * sr, 440.0);
            wave->Refresh(false);
            wave->Update();
            pump(60);
            const int dropped = wave->statusReadoutsDropped();
            bool zoomTo = false;
            for (int i = 0; i < 32; ++i)
                if (wave->statusButtonLabel(i).StartsWith("Zoom to")) zoomTo = true;
            std::snprintf(d, sizeof d, "%dx%d split, pointer at 27.3 s / 440 Hz: strip %s, readout tokens left out %d, \"Zoom to\" label %s", want.x,
                          want.y, wave->statusTwoTier() ? "two-tier (readouts on their own row)" : "one-tier", dropped, zoomTo ? "whole" : "MISSING");
            T.check("strip_content_complete_beside_level", dropped == 0 && zoomTo, d);
            wave->setViewMode(savedMode);
            pump(30);
        }
        // nothing of the edit piece floats over the waveform
        bool over = false;
        for (wxWindow* c : wave->GetChildren())
            if (c->IsShown() && c != lv && c->GetRect().Intersects(wave->waveArea()) && !wxDynamicCast(c, wxTextCtrl)) over = true;
        T.check("nothing_over_waveform", !over, "no shown child window of the waveform panel covers the waveform area");
    }
    frame.SetClientSize(savedClient);
    frame.Layout();
    pump(60);
    lv->place();

    // 2. knob drag on a selection: preview while held, applied on release, gain exact on the samples
    ed.setSelection(20 * sr, 35 * sr);
    const AudioDataPtr before = ed.audio();
    const int64_t len = before->frames();
    const wxRect k = lv->knobRect();
    auto ev = [&](wxEventType t, int x, int y) {
        wxMouseEvent e(t);
        e.SetPosition(wxPoint(x, y));
        e.SetEventObject(lv);
        e.m_leftDown = t != wxEVT_LEFT_UP;
        lv->GetEventHandler()->ProcessEvent(e);
    };
    const int kx = k.x + k.width / 2, ky = k.y + k.height / 2;
    ev(wxEVT_LEFT_DOWN, kx, ky);
    for (int i = 1; i <= 6; ++i) ev(wxEVT_MOTION, kx, ky - 10 * i);
    const double wantDb = std::round(60 * 0.1 / lv->GetContentScaleFactor() * 10) / 10;
    const bool previewing = ed.previewing();
    const double shown = lv->value();
    const float drawn = wave->peaks().displayGain(0, 25 * sr);
    ev(wxEVT_LEFT_UP, kx, ky - 60);
    const AudioDataPtr after = ed.audio();
    const double g = DbToGain(wantDb);
    double maxErr = 0;
    for (int64_t f = 20 * sr; f < 35 * sr; ++f)
        for (int c = 0; c < kChannels; ++c) {
            const double x0 = before->samples[size_t(f * kChannels + c)], x1 = after->samples[size_t(f * kChannels + c)];
            maxErr = std::max(maxErr, std::fabs(x1 - x0 * g));
        }
    const bool outside = after->frames() == len && SameSamples(before->samples.data(), after->samples.data(), 20 * sr) &&
                         SameSamples(before->samples.data() + 35 * sr * kChannels, after->samples.data() + 35 * sr * kChannels, len - 35 * sr);
    const std::string top = ed.state(ed.historyIndex()).name;
    const bool oneStep = ed.historyIndex() == baseIndex + 1;
    std::snprintf(d, sizeof d, "drag up 60 px: preview %s, control shows %+.1f dB, waveform drawn x%.4f (want %+.1f dB = x%.4f); release: \"%s\", "
                  "one undo step %s, max |y - x*g| in the selection %.2e, outside untouched %s, control back to %+.1f",
                  previewing ? "on" : "OFF", shown, drawn, wantDb, g, top.c_str(), oneStep ? "yes" : "NO", maxErr, outside ? "yes" : "NO", lv->value());
    const bool dragOk = previewing && std::fabs(shown - wantDb) < 1e-9 && std::fabs(drawn - g) < 1e-3 &&
                        top == "Amplify " + std::string(wxString::Format("%+.1f dB", wantDb).utf8_string()) && oneStep && maxErr <= 1e-6 && outside &&
                        std::fabs(lv->value()) < 1e-9 && !ed.previewing();
    T.check("level_knob_drag_applies_gain", dragOk, d);
    ed.undo();
    const bool undoExact = ed.audio()->frames() == len && SameSamples(ed.audio()->samples.data(), before->samples.data(), len);
    T.check("level_knob_undo", undoExact && ed.historyIndex() == baseIndex, "Undo restores the song bit for bit");

    // 3. typed value on the whole song: previews while typing, Enter applies
    ed.setSelection(0, 0);
    lv->beginType();
    wxTextCtrl* field = lv->typeField();
    bool typedOk = false;
    if (field) {
        field->SetValue("-6 dB");   // wxEVT_TEXT: live preview
        const bool pv = ed.previewing();
        const double sv = lv->value();
        int64_t pa = -1, pb = -1;
        ed.previewRange(pa, pb);
        wxCommandEvent enter(wxEVT_TEXT_ENTER, field->GetId());
        enter.SetEventObject(field);
        field->GetEventHandler()->ProcessEvent(enter);
        const AudioDataPtr t = ed.audio();
        const double gt = DbToGain(-6.0);
        double err = 0;
        for (int64_t f = 0; f < len; f += 7)
            for (int c = 0; c < kChannels; ++c)
                err = std::max(err, std::fabs(double(t->samples[size_t(f * kChannels + c)]) - double(before->samples[size_t(f * kChannels + c)]) * gt));
        const std::string nm = ed.state(ed.historyIndex()).name;
        std::snprintf(d, sizeof d, "typed \"-6 dB\": preview %s over %lld..%lld (whole song %lld), control %+.1f; Enter: \"%s\", max error %.2e",
                      pv ? "on" : "OFF", static_cast<long long>(pa), static_cast<long long>(pb), static_cast<long long>(len), sv, nm.c_str(), err);
        typedOk = pv && pa == 0 && pb == len && std::fabs(sv + 6.0) < 1e-9 && nm == "Amplify -6.0 dB" && err <= 1e-6 && ed.historyIndex() == baseIndex + 1;
        T.check("level_typed_value_applies", typedOk, d);
        ed.undo();
        T.check("level_typed_undo", ed.historyIndex() == baseIndex && SameSamples(ed.audio()->samples.data(), before->samples.data(), len),
                "Undo restores the song bit for bit");
    } else {
        T.check("level_typed_value_applies", false, "no type field");
    }

    // 4. the Amplify dialog's preview shows in the control (no contradiction), also its clip warning
    ed.setSelection(20 * sr, 35 * sr);
    ui->amplifyDialog(-6.0, true);
    pump(30);
    const double mirrored = lv->value();
    const wxString mirroredText = lv->valueText();
    ui->finishModeless(false);
    pump(30);
    const bool back = std::fabs(lv->value()) < 1e-9 && !ed.previewing() && ed.historyIndex() == baseIndex;
    std::snprintf(d, sizeof d, "Amplify dialog previewing -6 dB: control shows \"%s\"; after Cancel: %+.1f dB, preview %s, history unchanged %s",
                  mirroredText.utf8_string().c_str(), lv->value(), ed.previewing() ? "ON" : "off", ed.historyIndex() == baseIndex ? "yes" : "NO");
    T.check("level_mirrors_amplify_dialog", std::fabs(mirrored + 6.0) < 1e-9 && mirroredText == "-6.0 dB" && back, d);
    ed.setSelection(0, 0);
    float pl = 0, pr = 0;
    MeasurePeak(before->samples.data(), len, pl, pr);
    const double hot = std::ceil(-GainToDb(std::max(pl, pr))) + 3.0;   // 3 dB over full scale
    ui->amplifyDialog(hot, true);
    pump(30);
    const bool clipShown = lv->clipping() && std::fabs(lv->value() - std::round(hot * 10) / 10) < 1e-9;
    wxString why;
    const bool fitClip = lv->labelsFit(&why);
    ui->finishModeless(false);
    pump(30);
    std::snprintf(d, sizeof d, "Amplify dialog %+.1f dB on the whole song (peak %.3f): control warns \"over 0 dBFS\" %s, labels fit %s",
                  hot, double(std::max(pl, pr)), clipShown ? "yes" : "NO", fitClip ? "yes" : "NO");
    T.check("level_clip_warning", clipShown && fitClip && !lv->clipping(), d);

    // 5. unlinked previews (the Amplify dialog with Link off) at both window sizes: the two-value
    // text fits inside the value field (also the widest, -40.0/+40.0 dB, and while the clip warning
    // shows), and the scope label keeps saying what the level acts on while it clips
    for (const wxSize want : {wxSize(1280, 720), wxSize(1600, 900)}) {
        frame.SetClientSize(want);
        frame.Layout();
        pump(120);
        lv->place();
        struct Case {
            double l, r;
            bool sel;
        };
        for (const Case c : {Case{-12.5, 10.5, true}, Case{-40.0, 40.0, true}, Case{40.0, -40.0, false}, Case{-12.5, 10.5, false}}) {
            if (c.sel) ed.setSelection(20 * sr, 35 * sr);
            else ed.setSelection(0, 0);
            ed.beginPreview();
            ed.setPreviewGain(c.l, c.r);
            lv->Refresh(false);
            lv->Update();
            pump(30);
            wxString why2;
            const bool fit = lv->labelsFit(&why2);
            const wxString scope = lv->scopeText();
            const bool clipNow = lv->clipping();
            const bool mirroredLR = std::fabs(lv->value() - c.l) < 1e-9 && std::fabs(lv->valueR() - c.r) < 1e-9;
            const bool scopeOk = scope == (c.sel ? "selection" : "whole song");
            ed.endPreview(false);
            pump(20);
            std::snprintf(d, sizeof d, "%dx%d unlinked L %+.1f / R %+.1f (%s): mirrored %s, scope \"%s\", clip warning %s; %s", want.x, want.y, c.l,
                          c.r, c.sel ? "selection" : "whole song", mirroredLR ? "yes" : "NO", scope.utf8_string().c_str(), clipNow ? "on" : "off",
                          why2.utf8_string().c_str());
            T.check("level_unlinked_labels_fit", fit && mirroredLR && scopeOk && ed.historyIndex() == baseIndex, d);
        }
        // the real Amplify dialog with Link off (L -12.5, R +10.5 on a selection)
        ed.setSelection(20 * sr, 35 * sr);
        const double rDb = 10.5;
        ui->amplifyDialog(-12.5, true, &rDb);
        pump(30);
        lv->Refresh(false);
        lv->Update();
        wxString why3;
        const bool fitDlg = lv->labelsFit(&why3);
        const wxString shownLR = lv->valueText(), shownScope = lv->scopeText();
        const bool dlgMirror = std::fabs(lv->value() + 12.5) < 1e-9 && std::fabs(lv->valueR() - 10.5) < 1e-9 && shownLR == "-12.5/+10.5 dB" &&
                               shownScope == "selection";
        ui->finishModeless(false);
        pump(30);
        std::snprintf(d, sizeof d, "%dx%d Amplify dialog, Link off, L -12.5 / R +10.5 dB: control \"%s\" / \"%s\"; %s", want.x, want.y,
                      shownLR.utf8_string().c_str(), shownScope.utf8_string().c_str(), why3.utf8_string().c_str());
        T.check("level_mirrors_unlinked_amplify_dialog", fitDlg && dlgMirror && !ed.previewing() && ed.historyIndex() == baseIndex, d);
    }
    frame.SetClientSize(savedClient);
    frame.Layout();
    pump(60);
    lv->place();
    ed.goTo(baseIndex);
    ed.setSelection(0, 0);
}

// Real keystrokes through the app's own message loop: WM_KEYDOWN / WM_KEYUP are posted to the
// waveform window and the modifier state is set for this thread only (SetKeyboardState), so the
// keys go through the same accelerator translation as typing does - and reach no other window.
void RunKeyTest(MainFrame& frame, Editor& ed, LoopControls* lc, SelfTest& T)
{
#ifdef __WXMSW__
    WaveformPanel* wave = frame.practice()->waveform();
    frame.Raise();
    wave->SetFocus();
    HWND target = HWND(wave->GetHWND());
    const int sr = kEngineSampleRate;
    const int baseIndex = ed.historyIndex();
    auto pump = [](int ms) {
        const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
        while (std::chrono::steady_clock::now() < until) {
            wxTheApp->Yield(true);
            wxMilliSleep(2);
        }
    };
    auto press = [&](UINT vk, bool ctrl, bool shift) {
        BYTE saved[256], ks[256];
        GetKeyboardState(saved);
        std::memcpy(ks, saved, sizeof ks);
        if (ctrl) ks[VK_CONTROL] = ks[VK_LCONTROL] = 0x80;
        if (shift) ks[VK_SHIFT] = ks[VK_LSHIFT] = 0x80;
        SetKeyboardState(ks);
        const LPARAM scan = LPARAM(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC)) << 16;
        PostMessageW(target, WM_KEYDOWN, vk, 1 | scan);
        pump(60);
        PostMessageW(target, WM_KEYUP, vk, 1 | scan | (LPARAM(1) << 30) | (LPARAM(1) << 31));
        pump(30);
        SetKeyboardState(saved);
    };
    char d[256];
    const int64_t L = ed.length();
    // Ctrl+C
    ed.setSelection(20 * sr, 25 * sr);
    press('C', true, false);
    T.check("key_ctrl_c_copy", ed.clipboardFrames() == 5 * sr, "Ctrl+C copies the 5 s selection to the clipboard");
    // Ctrl+X
    press('X', true, false);
    std::snprintf(d, sizeof d, "Ctrl+X: %lld -> %lld frames", static_cast<long long>(L), static_cast<long long>(ed.length()));
    T.check("key_ctrl_x_cut", ed.length() == L - 5 * sr, d);
    // Ctrl+Z / Ctrl+Y / Ctrl+Shift+Z
    press('Z', true, false);
    const bool undoOk = ed.length() == L;
    press('Y', true, false);
    const bool redoY = ed.length() == L - 5 * sr;
    press('Z', true, false);
    const bool undo2 = ed.length() == L;
    press('Z', true, true);
    const bool redoZ = ed.length() == L - 5 * sr;
    std::snprintf(d, sizeof d, "Ctrl+Z undo %s, Ctrl+Y redo %s, Ctrl+Z %s, Ctrl+Shift+Z redo %s", undoOk ? "ok" : "FAIL",
                  redoY ? "ok" : "FAIL", undo2 ? "ok" : "FAIL", redoZ ? "ok" : "FAIL");
    T.check("key_undo_redo", undoOk && redoY && undo2 && redoZ, d);
    // Ctrl+V at the playhead (no selection)
    ed.setSelection(0, 0);
    AppContext::Get().engine().seek(40 * sr);
    const int64_t before = ed.length();
    press('V', true, false);
    T.check("key_ctrl_v_paste", ed.length() == before + 5 * sr && ed.selA() == 40 * sr,
            "Ctrl+V inserts the 5 s clipboard at the playhead (40 s) and selects it");
    // Ctrl+A
    ed.setSelection(0, 0);
    press('A', true, false);
    T.check("key_ctrl_a_select_all", ed.hasSelection() && ed.selA() == 0 && ed.selB() == ed.length(), "Ctrl+A selects the whole song");
    // Del
    ed.setSelection(10 * sr, 11 * sr);
    const int64_t b2 = ed.length();
    press(VK_DELETE, false, false);
    T.check("key_del_delete", ed.length() == b2 - sr, "Del removes the 1 s selection");
    // Ctrl+L: the selection becomes the loop
    ed.setSelection(5 * sr, 6 * sr);
    press('L', true, false);
    T.check("key_ctrl_l_loop", lc->loopA() == 5 * sr && lc->loopB() == 6 * sr && lc->enabled(), "Ctrl+L loops the selection");
    // Ctrl+T: crop
    ed.setSelection(30 * sr, 60 * sr);
    press('T', true, false);
    T.check("key_ctrl_t_crop", ed.length() == 30 * sr, "Ctrl+T keeps only the 30 s selection");
    // The level knob, dragged with real mouse messages: up 45 px = +4.5 dB, previewed on the waveform
    // while held, applied as Amplify on release.
    ed.goTo(baseIndex);
    if (LevelControl* hud = frame.editUi() ? frame.editUi()->level() : nullptr) {
        ed.setSelection(20 * sr, 35 * sr);
        hud->place();
        pump(30);
        HWND h = HWND(hud->GetHWND());
        const wxRect k = hud->knobRect();
        const int x = k.x + k.width / 2, y0 = k.y + k.height / 2;
        const float x0 = ed.audio()->samples[size_t(25 * sr) * 2];
        PostMessageW(h, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y0));
        pump(40);
        for (int i = 1; i <= 9; ++i) { PostMessageW(h, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(x, y0 - 5 * i)); pump(15); }
        const bool previewing = ed.previewing();
        const float shownGain = wave->peaks().displayGain(0, 25 * sr);
        PostMessageW(h, WM_LBUTTONUP, 0, MAKELPARAM(x, y0 - 45));
        pump(80);
        const std::string top = ed.state(ed.historyIndex()).name;
        const float after = ed.audio()->samples[size_t(25 * sr) * 2];
        const double want = DbToGain(4.5);
        const bool sampleOk = std::fabs(double(after) - double(x0) * want) <= 1e-6 + 1e-6 * std::fabs(x0);
        std::snprintf(d, sizeof d, "drag: preview %s, waveform drawn x%.4f (want x%.4f), on release \"%s\", sample x%.4f",
                      previewing ? "on" : "OFF", shownGain, want, top.c_str(), x0 != 0 ? after / x0 : 0.f);
        T.check("hud_knob_mouse_drag", previewing && std::fabs(shownGain - want) < 1e-3 && top == "Amplify +4.5 dB" && sampleOk, d);
    }
    ed.goTo(baseIndex);
    ed.setSelection(0, 0);
#else
    (void)frame; (void)ed; (void)lc;
    T.check("key_test", true, "keystroke test runs on Windows only");
#endif
}

} // namespace

const CliModule kEditCli = {
    "edit",
    Register,
    [](CliContext& c) {
        Editor* ed = c.frame.editor();
        EditController* ui = c.frame.editUi();
        if (!ed || !ui) return;
        const bool any = c.has("edit") || c.has("save-as") || c.has("export") || c.has("edit-report") || c.has("edit-selftest") ||
                         c.has("edit-show");
        if (!any) return;
        if (!c.app.track()) { c.fail("edit flags need --load"); return; }
        LoopControls* lc = c.frame.practice()->loopControls();
        lc->waitForAnalysis();
        const std::string sectionsBefore = SectionsJson(lc);
        const int64_t lengthBefore = ed->length();

        if (c.has("edit-selftest")) {
            SelfTest T;
            RunSelfTest(*ed, lc, T);
            RunUiSelfTest(c.frame, *ed, lc, T);
            RunLevelSelfTest(c.frame, *ed, T);
            if (c.has("edit-keytest")) RunKeyTest(c.frame, *ed, lc, T);
            for (const auto& l : T.lines) Log("%s", l.c_str());
            Log("edit-selftest: %s", T.ok ? "ALL PASS" : "FAILURES");
            if (!T.ok) { c.exitCode = 3; return; }
        }

        if (auto script = c.str("edit")) {
            for (std::string cmd : Split(*script, ';')) {
                const auto w = Words(cmd);
                if (w.empty()) continue;
                std::string err;
                if (!RunCommand(*ed, w, err)) { c.fail("--edit: " + err); return; }
            }
        }

        // formats
        auto formatFor = [&](const std::string& path, ExportFormat& f) -> bool {
            f = ExportFormat{};
            if (auto fs = c.str("format")) {
                if (!ParseFormatName(*fs, f)) { c.fail("--format: unknown format " + *fs + " (wav16, wav24, wav32f, flac16, flac24, mp3)"); return false; }
            } else if (!FormatFromExtension(path, f)) {
                c.fail("cannot tell the format from " + path + ": add --format");
                return false;
            }
            if (auto sr = c.number("sample-rate")) f.sampleRate = int(*sr);
            if (c.exitCode) return false;
            const auto& rates = SupportedSampleRates();
            if (std::find(rates.begin(), rates.end(), f.sampleRate) == rates.end()) { c.fail("--sample-rate: unsupported rate"); return false; }
            f.dither = c.has("dither");
            return true;
        };
        for (const char* flag : {"export", "save-as"}) {
            auto path = c.str(flag);
            if (!path) continue;
            ExportFormat f;
            if (!formatFor(*path, f)) return;
            const bool doc = std::strcmp(flag, "save-as") == 0;
            if (!ed->saveAs(*path, f, doc, !doc && c.has("export-selection"))) {
                Log("error: --%s: %s", flag, ed->lastError().c_str());
                c.exitCode = 5;
                return;
            }
        }

        if (auto rep = c.str("edit-report")) {
            const AudioDataPtr x = ed->audio();
            float pl = 0, pr = 0;
            MeasurePeak(x->samples.data(), x->frames(), pl, pr);
            std::string j = "{\n";
            char b[512];
            std::snprintf(b, sizeof b, "  \"path\": %s,\n  \"modified\": %s,\n  \"sampleRate\": %d,\n  \"frames\": %lld,\n  \"framesBefore\": %lld,\n"
                                       "  \"seconds\": %.6f,\n  \"peakL\": %.9g,\n  \"peakR\": %.9g,\n",
                          JsonStr(ed->path()).c_str(), ed->modified() ? "true" : "false", ed->sampleRate(),
                          static_cast<long long>(x->frames()), static_cast<long long>(lengthBefore), x->durationSeconds(), pl, pr);
            j += b;
            std::snprintf(b, sizeof b, "  \"selection\": {\"active\": %s, \"a\": %lld, \"b\": %lld},\n  \"clipboardFrames\": %lld,\n"
                                       "  \"loop\": {\"a\": %lld, \"b\": %lld, \"on\": %s},\n  \"linkedToLoop\": %s,\n",
                          ed->hasSelection() ? "true" : "false", static_cast<long long>(ed->selA()), static_cast<long long>(ed->selB()),
                          static_cast<long long>(ed->clipboardFrames()), static_cast<long long>(lc->loopA()),
                          static_cast<long long>(lc->loopB()), lc->enabled() ? "true" : "false", ed->linkedToLoop() ? "true" : "false");
            j += b;
            j += "  \"sectionsBefore\": " + sectionsBefore + ",\n  \"sections\": " + SectionsJson(lc) + ",\n";
            StemsPanel* st = c.frame.stems();
            static const char* phases[] = {"no-track", "hashing", "not-separated", "separating", "loading", "ready", "failed"};
            std::snprintf(b, sizeof b, "  \"stems\": {\"stale\": %s, \"phase\": \"%s\"},\n", st->stemsStale() ? "true" : "false",
                          phases[int(st->phase())]);
            j += b;
            std::snprintf(b, sizeof b, "  \"lastApplyMs\": %.2f,\n  \"peakPieces\": %zu,\n", ed->lastApplyMs(), ed->waveform()->peaks().pieceCount());
            j += b;
            j += "  \"historyIndex\": " + std::to_string(ed->historyIndex()) + ",\n  \"history\": [";
            for (int i = 0; i < ed->historyCount(); ++i) {
                const auto& s = ed->state(i);
                j += (i ? ", " : "") + std::string("{\"name\": ") + JsonStr(s.name) + ", \"frames\": " + std::to_string(s.timeline.length()) +
                     ", \"segments\": " + std::to_string(s.timeline.segments().size()) + "}";
            }
            j += "]";
            if (ed->lastWrite().ok)
                j += ",\n  \"lastWrite\": {\"frames\": " + std::to_string(ed->lastWrite().framesWritten) + ", \"clippedSamples\": " +
                     std::to_string(ed->lastWrite().clippedSamples) + "}";
            j += "\n}\n";
            FILE* f = nullptr;
#ifdef _WIN32
            f = _wfopen(wxString::FromUTF8(*rep).wc_str(), L"wb");
#else
            f = std::fopen(rep->c_str(), "wb");
#endif
            if (!f) { c.fail("--edit-report: cannot write " + *rep); return; }
            std::fwrite(j.data(), 1, j.size(), f);
            std::fclose(f);
            Log("edit-report: %s", rep->c_str());
        }

        if (auto show = c.str("edit-show")) {
            if (!ui->showForScreenshot(*show)) c.fail("--edit-show: unknown state " + *show);
        }
    },
};

} // namespace rm
