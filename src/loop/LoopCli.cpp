// CLI flags owned by the loop piece (see ARCHITECTURE.md, "CLI").
//   --loop <A:B>              enable an A-B loop in seconds and seek to A
//   --loop-bars <N:M>         loop bars N..M (1-based, inclusive) of the detected grid, seek to A
//   --loop-section <n|name>   loop saved section n (1-based) or by name, seek to A
//   --loop-off                keep the region but switch looping off
//   --loop-xfade <ms>         seam crossfade length (default 8, 0 = hard splice)
//   --sections <list>         replace the song's sections: "Intro@0:12.5,Verse 1@12.5:40"
//   --detect-sections         replace the song's sections with auto-detected ones
//   (--count-in / --count-in-every-pass moved to the count-in piece: src/countin/CountInCli.cpp)
//   --trainer <S:STEP:N:T>    auto speed-up: start S%, +STEP% every N passes, up to T% ("off" disables)
//   --loop-report <file>      write loop/grid/sections facts as JSON (frames + seconds)
//   --loop-live-report <file> rewrite the live state (loop, highlight, chip, pointer cursor / tip, hit zones) as JSON on every change
//   --loop-selftest           drive the loop UI with synthesized mouse/key events, log PASS/FAIL
//   --loop-type <list>        type into the Loop range fields (then Enter), e.g.
//                             "start.time=1:04.700,end.time=1:15.200" or "start.bars=33.2,length.bars=4"
//                             or "start.samples=2853270,end.samples=3316320"; seeks to A
//   --section-type <list>     type into the Sections list start/end editors: "3.start=1:04.700,3.end=b38"
//   --loop-zero-cross on|off  snap loop/section edges to zero crossings
//   --loop-nudge-step <s>     smp|1ms|10ms|beat|bar (step for Up/Down in the fields)
//   --loop-edit-open <spec>   leave an editor open with typed text (screenshots):
//                             "loop.end.time=1:15.2" or "section.3.end=1:15.2"
//   --loop-range-check <dir>  typed ranges (time, bars.beats.ticks, samples, section editor)
//                             -> render 4 passes -> start/end error in samples + seam clicks
//   --loop-analyze <wav>      analyze a --render-wav output of the current loop (writes <wav>.json)
//   --sections-batch <list>   dev: analyze many songs (no --load): each line "<audio><TAB><out.json>"; the JSON holds
//                             the beat grid and the auto sections (+ beat features with --sections-batch-features)
#include "app/AppContext.h"
#include "audio/AudioDecoder.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "loop/LoopControls.h"
#include "loop/LoopRangePanel.h"
#include "loop/LoopSidePanel.h"
#include "loop/SectionNet.h"
#include "app/Env.h"
#include "waveform/WaveformPanel.h"
#include "stretch/TimeStretch.h"

#include <wx/cmdline.h>
#include <wx/tokenzr.h>

#include <atomic>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <thread>

namespace rm {

int RunLoopSelfTest(LoopControls& L);   // LoopSelfTest.cpp
// LoopRangeCheck.cpp
int RunLoopRangeCheck(LoopControls& L, const std::string& dir);
bool TypeLoopField(LoopControls& L, const std::string& key, const std::string& value, std::string& err);
bool TypeSectionField(LoopControls& L, int section, const std::string& edge, const std::string& value, std::string& err);
std::string AnalyzeCurrentLoopWav(LoopControls& L, const std::string& wav, bool& ok);

namespace {

void Register(wxCmdLineParser& p)
{
    p.AddLongOption("loop", "enable A-B loop in seconds, A:B (seeks to A)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-bars", "loop bars N:M of the detected bar grid (1-based, inclusive)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-section", "loop saved section by 1-based index or name", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("loop-off", "keep the loop region but switch looping off");
    p.AddLongOption("loop-xfade", "loop seam crossfade in ms (default 8, 0 = hard splice)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("sections", "replace sections: \"Name@A:B,Name@A:B\" (seconds)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("detect-sections", "replace sections with auto-detected ones");
    p.AddLongSwitch("loop-save-section", "save the loop as a section of yours (the M key / \"Save as section\")");
    p.AddLongOption("trainer", "auto speed-up START:STEP:EVERY:TARGET (percent, passes), or off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-type", "type into the loop range fields: \"start.time=1:04.700,end.bars=38.1\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("section-type", "type into the sections list editors: \"3.start=1:04.700,3.end=1:15.2\"", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-zero-cross", "snap loop edges to zero crossings: on|off", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-nudge-step", "nudge step for the range fields: smp|1ms|10ms|beat|bar", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-edit-open", "leave a range editor open with text: loop.end.time=1:15.2 | section.3.end=1:15.2", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-range-check", "typed-range accuracy + seam check, outputs into <dir>", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-analyze", "analyze a rendered WAV of the current loop", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-report", "write loop/grid/sections facts to a JSON file", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("loop-live-report", "rewrite the live loop / highlight / pointer state as JSON to <file> whenever it changes", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("loop-selftest", "drive the loop UI with synthesized events and check the results");
    p.AddLongOption("sections-batch", "dev: analyze songs listed as '<audio>\t<out.json>' lines", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("sections-batch-features", "dev: include the beat features in the --sections-batch JSON");
}

bool WriteText(const std::string& path, const std::string& s)
{
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(wxString::FromUTF8(path).wc_str(), L"wb");
#else
    f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    const bool ok = std::fwrite(s.data(), 1, s.size(), f) == s.size();
    std::fclose(f);
    return ok;
}

std::string JsonEscape(const std::string& s);

// One song of --sections-batch: decode, analyze, write JSON. Thread-safe (no wx, no UI).
bool BatchOne(const std::string& in, const std::string& out, bool withFeatures, std::string& err)
{
    const DecodeResult d = DecodeAudioFile(in);
    if (!d.audio) { err = d.error; return false; }
    SongFeatures feats;
    const SongAnalysis an = AnalyzeSong(*d.audio, withFeatures ? &feats : nullptr);
    std::ostringstream j;
    j.precision(6);
    j << std::fixed;
    j << "{\"sampleRate\": " << kEngineSampleRate << ", \"trackFrames\": " << d.audio->frames() << ", \"bpm\": " << an.bpm
      << ", \"beatsPerBar\": " << an.beatsPerBar << ", \"downbeat\": " << an.downbeat << ", \"analysisSeconds\": " << an.seconds;
    j << ",\n \"beats\": [";
    for (size_t i = 0; i < an.beats.size(); ++i) j << (i ? "," : "") << an.beats[i];
    j << "],\n \"bars\": [";
    const auto bars = an.bars(d.audio->frames());
    for (size_t i = 0; i < bars.size(); ++i) j << (i ? "," : "") << bars[i];
    j << "],\n \"sections\": [";
    for (size_t i = 0; i < an.sections.size(); ++i)
        j << (i ? "," : "") << "{\"a\": " << an.sections[i].a << ", \"b\": " << an.sections[i].b << ", \"label\": \""
          << JsonEscape(an.sections[i].label) << "\"}";
    j << "]";
    if (withFeatures) {
        auto mat = [&](const char* name, const std::vector<std::vector<double>>& m) {
            j << ",\n \"" << name << "\": [";
            for (size_t i = 0; i < m.size(); ++i) {
                j << (i ? ",[" : "[");
                for (size_t k = 0; k < m[i].size(); ++k) j << (k ? "," : "") << m[i][k];
                j << "]";
            }
            j << "]";
        };
        mat("chroma", feats.chroma);
        mat("mfcc", feats.mfcc);
        mat("pitch", feats.pitch);
        mat("spread", feats.spread);
        mat("motion", feats.motion);
        auto vec = [&](const char* name, const std::vector<double>& v) {
            j << ",\n \"" << name << "\": [";
            for (size_t i = 0; i < v.size(); ++i) j << (i ? "," : "") << v[i];
            j << "]";
        };
        vec("lowOnset", feats.lowOnset);
        vec("onset", feats.onset);
        j.unsetf(std::ios::floatfield);
        j.precision(10);
        mat("boundaryFeatures", feats.debug.boundaryFeatures);
        mat("beatFeatures", feats.debug.beatFeatures);
        vec("pNear", feats.debug.pNear);
        vec("pExact", feats.debug.pExact);
        vec("pNoise", feats.debug.pNoise);
        vec("pVoice", feats.debug.pVoice);
        vec("pSolo", feats.debug.pSolo);
        {   // the section network (loop/SectionNet.*): its outputs per step; RIFFRIDER_SECTIONS_MEL=1 also writes
            // the mel-spectrogram it saw as raw 32-bit floats (frames x 80) to <out>.mel
            std::vector<float> mel;
            const bool wantMel = !AppEnvUtf8("SECTIONS_MEL").empty();
            const SectionNetOutput net = RunSectionNet(*d.audio, wantMel ? &mel : nullptr);
            auto fvec = [&](const char* name, const std::vector<float>& v) {
                j << ",\n \"" << name << "\": [";
                for (size_t i = 0; i < v.size(); ++i) j << (i ? "," : "") << v[i];
                j << "]";
            };
            j << ",\n \"netStep\": " << net.stepSeconds << ", \"netSeconds\": " << net.seconds;
            fvec("netBoundary", net.boundary);
            fvec("netBeat", net.beat);
            fvec("netDownbeat", net.downbeat);
            fvec("netClasses", net.classes);
            if (wantMel && !mel.empty()) WriteText(out + ".mel", std::string(reinterpret_cast<const char*>(mel.data()), mel.size() * sizeof(float)));
        }
        mat("cutFeatures", feats.debug.cutFeatures);
        {
            std::vector<double> cb(feats.debug.cutBeats.begin(), feats.debug.cutBeats.end());
            vec("cutBeats", cb);
            std::vector<double> kb(feats.debug.keptBeats.begin(), feats.debug.keptBeats.end());
            vec("keptBeats", kb);
            vec("keptProb", feats.debug.keptProb);
            std::vector<double> bc(feats.debug.beatCluster.begin(), feats.debug.beatCluster.end());
            vec("beatCluster", bc);
        }
    }
    j << "}\n";
    if (!WriteText(out, j.str())) { err = "cannot write " + out; return false; }
    return true;
}

int RunSectionsBatch(const std::string& listPath, bool withFeatures)
{
    std::vector<std::pair<std::string, std::string>> jobs;
    std::ifstream in(wxString::FromUTF8(listPath).fn_str());
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) jobs.push_back({line.substr(0, tab), line.substr(tab + 1)});
    }
    std::atomic<size_t> next{0};
    std::atomic<int> failed{0};
    const unsigned n = std::max(1u, std::min(6u, std::thread::hardware_concurrency() / 2));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < n; ++t)
        pool.emplace_back([&] {
            for (size_t i; (i = next++) < jobs.size();) {
                std::string err;
                if (!BatchOne(jobs[i].first, jobs[i].second, withFeatures, err)) { ++failed; std::fprintf(stderr, "sections-batch: %s: %s\n", jobs[i].first.c_str(), err.c_str()); }
            }
        });
    for (auto& t : pool) t.join();
    Log("sections-batch: %zu songs, %d failed", jobs.size(), failed.load());
    return failed.load() ? 3 : 0;
}

std::string JsonEscape(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (static_cast<unsigned char>(c) < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += c;
    }
    return o;
}

bool WriteReport(const std::string& path, LoopControls& L)
{
    std::ostringstream j;
    j.precision(6);
    j << std::fixed;
    const auto& an = L.analysis();
    j << "{\n  \"sampleRate\": " << kEngineSampleRate << ",\n";
    j << "  \"trackFrames\": " << L.length() << ",\n";
    j << "  \"loop\": {\"enabled\": " << (L.enabled() ? "true" : "false") << ", \"a\": " << L.loopA() << ", \"b\": " << L.loopB()
      << ", \"lengthFrames\": " << (L.loopB() - L.loopA()) << ", \"aSec\": " << FramesToSeconds(L.loopA())
      << ", \"bSec\": " << FramesToSeconds(L.loopB()) << ", \"crossfadeFrames\": " << L.controller()->crossfadeFrames() << "},\n";
    const TrainerSettings t = L.trainer();
    j << "  \"trainer\": {\"countInBeats\": " << t.countInBeats << ", \"countInEveryPass\": " << (t.countInEveryPass ? "true" : "false")
      << ", \"speedUp\": " << (t.speedUp ? "true" : "false") << ", \"start\": " << t.speedStart << ", \"step\": " << t.speedStep
      << ", \"every\": " << t.speedEvery << ", \"target\": " << t.speedTarget << ", \"beatFrames\": " << L.beatFrames() << "},\n";
    j << "  \"tempo\": {\"bpm\": " << an.bpm << ", \"beatsPerBar\": " << an.beatsPerBar << ", \"beats\": " << L.beats().size()
      << ", \"bars\": " << L.bars().size() << ", \"analysisSeconds\": " << an.seconds << "},\n";
    j << "  \"barStarts\": [";
    for (size_t i = 0; i < L.bars().size(); ++i) j << (i ? ", " : "") << L.bars()[i];
    j << "],\n  \"sections\": [\n";
    const auto& secs = L.sections();
    for (size_t i = 0; i < secs.size(); ++i) {
        j << "    {\"name\": \"" << JsonEscape(secs[i].name) << "\", \"label\": \"" << JsonEscape(L.sectionLabel(int(i)))
          << "\", \"bars\": \"" << L.barsText(secs[i].a, secs[i].b) << "\", \"a\": " << secs[i].a << ", \"b\": " << secs[i].b
          << ", \"aSec\": " << FramesToSeconds(secs[i].a) << ", \"bSec\": " << FramesToSeconds(secs[i].b)
          << ", \"detected\": " << (secs[i].detected ? "true" : "false") << "}"
          << (i + 1 < secs.size() ? ",\n" : "\n");
    }
    j << "  ]\n}\n";
    FILE* f = nullptr;
#ifdef _WIN32
    f = _wfopen(wxString::FromUTF8(path).wc_str(), L"wb");
#else
    f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) return false;
    const std::string s = j.str();
    const bool ok = std::fwrite(s.data(), 1, s.size(), f) == s.size();
    std::fclose(f);
    return ok;
}

void Apply(CliContext& c)
{
    if (auto b = c.str("sections-batch")) {
        if (RunSectionsBatch(*b, c.has("sections-batch-features")) != 0) c.fail("--sections-batch: some songs failed");
        return;
    }
    LoopControls* L = c.frame.practice()->loopControls();
    auto& engine = c.app.engine();
    if (auto lr = c.str("loop-live-report")) { L->setLiveReport(*lr); Log("loop-live-report: %s", lr->c_str()); }
    if (!c.app.track()) {
        for (const char* f : {"loop", "loop-bars", "loop-section", "loop-save-section", "sections", "detect-sections", "loop-type", "section-type", "loop-range-check", "loop-analyze", "loop-edit-open"})
            if (c.has(f)) { c.fail(std::string("--") + f + " needs --load"); return; }
        return;
    }
    L->waitForAnalysis();

    if (auto x = c.number("loop-xfade")) {
        if (*x < 0 || *x > 90) { c.fail("--loop-xfade expects 0..90 ms"); return; }
        L->setCrossfadeMs(*x);
    }
    if (c.exitCode) return;

    if (auto s = c.str("sections")) {
        while (!L->sections().empty()) L->removeSection(0);
        wxStringTokenizer tk(wxString::FromUTF8(*s), ",");
        while (tk.HasMoreTokens()) {
            const std::string item = tk.GetNextToken().Trim().Trim(false).utf8_string();
            const auto at = item.rfind('@');
            auto r = at == std::string::npos ? std::nullopt : ParseSecondsRange(item.substr(at + 1));
            if (!r) { c.fail("--sections item must be Name@A:B (seconds), got '" + item + "'"); return; }
            L->addSection(item.substr(0, at), SecondsToFrames(r->first), SecondsToFrames(r->second));
        }
    }
    if (c.has("detect-sections")) L->detectSections();

    if (auto l = c.str("loop")) {
        auto r = ParseSecondsRange(*l);
        if (!r) { c.fail("--loop expects A:B seconds with B > A, got " + *l); return; }
        const int64_t a = SecondsToFrames(r->first), b = SecondsToFrames(r->second);
        L->setRegion(a, b, true);
        engine.seek(a);
    }
    if (auto l = c.str("loop-bars")) {
        int n = 0, m = 0;
        if (std::sscanf(l->c_str(), "%d:%d", &n, &m) != 2 || n < 1 || m < n) { c.fail("--loop-bars expects N:M with 1 <= N <= M"); return; }
        const auto& bars = L->bars();
        if (bars.empty()) { c.fail("--loop-bars: no bar grid detected"); return; }
        if (size_t(m) >= bars.size()) { c.fail("--loop-bars: song has only " + std::to_string(bars.size() - 1) + " full bars"); return; }
        L->setRegion(bars[size_t(n - 1)], bars[size_t(m)], true);
        engine.seek(bars[size_t(n - 1)]);
    }
    if (auto s = c.str("loop-section")) {
        int idx = -1;
        char* end = nullptr;
        const long v = std::strtol(s->c_str(), &end, 10);
        if (end && !*end && v >= 1) idx = int(v - 1);
        else
            idx = L->sectionByLabel(*s);   // the label shown ("B2", "Verse 1") or the stored name
        if (idx < 0 || idx >= int(L->sections().size())) { c.fail("--loop-section: no section '" + *s + "'"); return; }
        L->loopSection(idx, true);
    }
    if (c.has("loop-save-section")) {   // the M key / "Save as section": the loop becomes a section of yours
        if (L->addLoopAsSection() < 0) { c.fail("--loop-save-section: no loop to save"); return; }
    }
    // ---- exact ranges -----------------------------------------------------------
    auto items = [](const std::string& s) {
        std::vector<std::pair<std::string, std::string>> out;
        wxStringTokenizer tk(wxString::FromUTF8(s), ",;");
        while (tk.HasMoreTokens()) {
            const std::string it = tk.GetNextToken().Trim().Trim(false).utf8_string();
            const auto eq = it.find('=');
            out.push_back(eq == std::string::npos ? std::make_pair(it, std::string()) : std::make_pair(it.substr(0, eq), it.substr(eq + 1)));
        }
        return out;
    };
    if (auto z = c.str("loop-zero-cross")) {
        if (*z != "on" && *z != "off") { c.fail("--loop-zero-cross expects on|off"); return; }
        L->setZeroCross(*z == "on");
    }
    if (auto st = c.str("loop-nudge-step")) {
        static const char* names[] = {"smp", "1ms", "10ms", "beat", "bar"};
        int k = -1;
        for (int i = 0; i < 5; ++i) if (*st == names[i]) k = i;
        if (k < 0) { c.fail("--loop-nudge-step expects smp|1ms|10ms|beat|bar"); return; }
        L->setNudgeStep(LoopControls::NudgeStep(k));
    }
    if (auto lt = c.str("loop-type")) {
        for (auto& [k, v] : items(*lt)) {
            std::string err;
            if (!TypeLoopField(*L, k, v, err)) { c.fail("--loop-type " + k + "=" + v + ": " + err); return; }
            Log("loop-type: %s=%s -> A=%lld B=%lld", k.c_str(), v.c_str(), (long long)L->loopA(), (long long)L->loopB());
        }
        engine.seek(L->loopA());
        L->waveform()->SetFocus();   // like pressing Enter then clicking the waveform
    }
    if (auto stp = c.str("section-type")) {
        for (auto& [k, v] : items(*stp)) {
            const auto dot = k.find('.');
            const int idx = dot == std::string::npos ? 0 : std::atoi(k.substr(0, dot).c_str());
            if (idx < 1 || idx > int(L->sections().size())) { c.fail("--section-type: no section " + k.substr(0, dot)); return; }
            std::string err;
            if (!TypeSectionField(*L, idx - 1, k.substr(dot + 1), v, err)) { c.fail("--section-type " + k + "=" + v + ": " + err); return; }
            const auto& s = L->sections()[size_t(L->lastEditedSection())];
            Log("section-type: %s=%s -> '%s' %lld..%lld", k.c_str(), v.c_str(), s.name.c_str(), (long long)s.a, (long long)s.b);
            if (!L->lastEditNote().empty()) Log("section-type: %s", L->lastEditNote().c_str());
        }
        L->waveform()->SetFocus();
    }

    if (c.has("loop-off")) L->setRegion(L->loopA(), L->loopB(), false);

    TrainerSettings t = L->trainer();
    bool trainerChanged = false;
    if (auto tr = c.str("trainer"); tr && *tr == "off") {
        t.speedUp = false;
        trainerChanged = true;
    } else if (tr) {
        int s0, st, ev, tg;
        if (std::sscanf(tr->c_str(), "%d:%d:%d:%d", &s0, &st, &ev, &tg) != 4 || s0 < int(kMinSpeed * 100) || tg > int(kMaxSpeed * 100) || ev < 1 || st == 0) {
            c.fail("--trainer expects START:STEP:EVERY:TARGET, e.g. 70:5:2:100");
            return;
        }
        t.speedUp = true;
        t.speedStart = s0; t.speedStep = st; t.speedEvery = ev; t.speedTarget = tg;
        trainerChanged = true;
    }
    if (trainerChanged) L->setTrainer(t);

    if (L->hasRegion())
        Log("loop: %s A=%lld B=%lld frames (%.6f..%.6f s, %lld frames), xfade %d frames, count-in %d beats, speed-up %s",
            L->enabled() ? "on" : "off", static_cast<long long>(L->loopA()), static_cast<long long>(L->loopB()),
            FramesToSeconds(L->loopA()), FramesToSeconds(L->loopB()), static_cast<long long>(L->loopB() - L->loopA()),
            L->controller()->crossfadeFrames(), t.countInBeats, t.speedUp ? "on" : "off");

    if (c.has("loop-selftest")) {
        const int fails = RunLoopSelfTest(*L);
        if (fails) { c.fail("loop self-test: " + std::to_string(fails) + " check(s) failed"); return; }
    }
    if (auto dir = c.str("loop-range-check")) {
        const int fails = RunLoopRangeCheck(*L, *dir);
        if (fails) { c.fail("loop range check: " + std::to_string(fails) + " check(s) failed"); return; }
    }
    if (auto wav = c.str("loop-analyze")) {
        bool ok = false;
        const std::string j = AnalyzeCurrentLoopWav(*L, *wav, ok);
        if (!ok) { c.fail("--loop-analyze: " + j); return; }
        if (FILE* f = std::fopen((*wav + ".json").c_str(), "wb")) { std::fwrite(j.data(), 1, j.size(), f); std::fclose(f); }
    }
    if (auto eo = c.str("loop-edit-open")) {
        // loop.<edge>.<unit>=text  |  section.<n>.<edge>=text
        const auto eq = eo->find('=');
        const std::string key = eo->substr(0, eq), val = eq == std::string::npos ? "" : eo->substr(eq + 1);
        wxArrayString parts = wxSplit(wxString::FromUTF8(key), '.');
        bool ok = false;
        if (parts.size() == 3 && parts[0] == "loop") {
            auto e = ParseRangeEdge(parts[1].utf8_string());
            auto u = ParseRangeUnit(parts[2].utf8_string());
            if (e && u) { L->rangePanel()->showTyping(*e, *u, wxString::FromUTF8(val)); ok = true; }
        } else if (parts.size() == 3 && parts[0] == "section") {
            long n = 0;
            auto e = ParseRangeEdge(parts[2].utf8_string());
            if (parts[1].ToLong(&n) && n >= 1 && n <= long(L->sections().size()) && e && *e != RangeEdge::Length) {
                L->sidePanelImpl()->showSectionTyping(int(n - 1), *e, wxString::FromUTF8(val));
                ok = true;
            }
        }
        if (!ok) { c.fail("--loop-edit-open expects loop.<start|end|length>.<time|bars|samples>=text or section.<n>.<start|end>=text"); return; }
    }
    if (auto rp = c.str("loop-report")) {
        if (!WriteReport(*rp, *L)) { c.fail("--loop-report: cannot write " + *rp); return; }
        Log("loop-report: wrote %s", rp->c_str());
    }
}

} // namespace

const CliModule kLoopCli{"loop", Register, Apply};

} // namespace rm
