// CLI flags owned by the stems piece (see ARCHITECTURE.md). Applied after
// --load (and after the stretch / loop / waveform flags), before --tab/--seek.
//
//   --stems-separate            separate the loaded song (or load its cached stems)
//   --stems-force               re-separate even if cached
//   --stems-model <name>        htdemucs_ft (default) | htdemucs_6s | any demucs model
//   --stems-shifts <n>          random-shift passes (1 = demucs default)
//   --stems-jobs <n>            torch threads for the helper (0 = default)
//   --stems-wait                block until hashing / separation / loading finished
//   --stems-timeout <sec>       give up waiting after this long (exit 6)
//   --stems-cancel-after <sec>  start, then cancel after N seconds (tests cancel)
//   --stems-delete              delete this song's cached stems first
//   --stems-export <dir>        copy the cached stems (bit-exact float WAVs + mix.wav + stems.json)
//   --stems-preset <id>         full | no-vocals | no-drums | no-bass | no-other | no-guitar |
//                               no-piano | vocals-only | rhythm
//   --stem-gains a=x,b=y        stem volume factors 0..1.5 (1 = unity)
//   --stem-pans a=x,b=y         stem pan -1 (L) .. 1 (R)
//   --stem-mute a,b  --stem-solo a,b
//   --stems-compare             A/B: play the original mix through the mixer
// Mixer flags (and --stems-export) wait for the stems implicitly.
// Exit code 6: separation / stem loading failed or timed out.
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "stems/StemsPanel.h"

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>

#include <chrono>
#include <cstdlib>
#include <functional>

namespace rm {
namespace {

constexpr int kExitStemsFailed = 6;

void Register(wxCmdLineParser& p)
{
    p.AddLongSwitch("stems-separate", "separate the loaded song into stems (uses the cache when possible)");
    p.AddLongSwitch("stems-force", "re-separate even when cached stems exist");
    p.AddLongOption("stems-model", "demucs model: htdemucs_ft (default) | htdemucs_6s", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-shifts", "random-shift passes (1 = demucs default)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-jobs", "torch threads for separation (0 = default)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-wait", "wait until separation / loading has finished");
    p.AddLongOption("stems-timeout", "seconds to wait for stems before failing (exit 6)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-cancel-after", "cancel the separation after N seconds", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-delete", "delete this song's cached stems first");
    p.AddLongOption("stems-export", "copy the stems (float WAV) + mix.wav + stems.json to this directory", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-preset", "quick mix: full|no-vocals|no-drums|no-bass|no-other|no-guitar|no-piano|vocals-only|rhythm",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-gains", "stem volumes, e.g. vocals=0,drums=0.5 (0..1.5)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-pans", "stem pans, e.g. guitar=-1 (-1..1)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-mute", "mute stems, e.g. vocals,drums", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-solo", "solo stems, e.g. bass", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-compare", "play the original mix (A/B compare) through the stem mixer");
}

// Pump the event loop (process output, worker-thread results, repaint) while cond holds.
bool WaitWhile(const std::function<bool()>& cond, double timeoutSec)
{
    const auto t0 = std::chrono::steady_clock::now();
    while (cond()) {
        wxTheApp->Yield(true);
        wxMilliSleep(15);
        const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        if (timeoutSec > 0 && dt > timeoutSec) return false;
    }
    return true;
}

int StemIndex(const StemMixer& m, const std::string& name)
{
    for (int i = 0; i < m.stemCount(); ++i) if (m.name(i) == name) return i;
    return -1;
}

void Apply(CliContext& ctx)
{
    static const char* mixerFlags[] = {"stems-preset", "stem-gains", "stem-pans", "stem-mute", "stem-solo", "stems-compare"};
    bool wantMixer = false;
    for (const char* f : mixerFlags) wantMixer |= ctx.has(f);
    const bool wantExport = ctx.has("stems-export");
    const bool separate = ctx.has("stems-separate") || ctx.has("stems-force");
    const bool any = wantMixer || wantExport || separate || ctx.has("stems-wait") || ctx.has("stems-delete") ||
                     ctx.has("stems-model") || ctx.has("stems-shifts") || ctx.has("stems-cancel-after");
    if (!any) return;

    StemsPanel* panel = ctx.frame.stems();
    if (!panel) { ctx.fail("stems panel missing"); return; }
    if (!ctx.app.track()) { ctx.fail("stems flags need --load"); return; }

    if (auto m = ctx.str("stems-model")) panel->setModel(*m);
    if (auto s = ctx.number("stems-shifts")) {
        if (*s < 0 || *s > 20) { ctx.fail("--stems-shifts must be 0..20"); return; }
        panel->setShifts(int(*s));
    }
    if (auto j = ctx.number("stems-jobs")) panel->setJobs(int(*j));
    if (ctx.exitCode) return;
    double timeout = 0;
    if (auto t = ctx.number("stems-timeout")) timeout = *t;
    if (ctx.exitCode) return;

    auto failStems = [&](const std::string& msg) {
        Log("error: stems: %s", msg.c_str());
        ctx.exitCode = kExitStemsFailed;
    };

    // Identify the song first (hash + cache lookup, and loading if cached).
    if (!WaitWhile([&] { return panel->phase() == StemsPanel::Phase::Hashing; }, timeout)) {
        failStems("timed out hashing the song");
        return;
    }
    if (ctx.has("stems-delete")) {
        WaitWhile([&] { return panel->phase() == StemsPanel::Phase::Loading; }, timeout);
        panel->deleteCachedStems();
    }
    if (separate && !panel->startSeparation(ctx.has("stems-force"))) {
        failStems(panel->lastError());
        return;
    }
    if (auto c = ctx.number("stems-cancel-after")) {
        const auto t0 = std::chrono::steady_clock::now();
        WaitWhile([&] {
            return panel->phase() == StemsPanel::Phase::Separating &&
                   std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() < *c;
        }, 0);
        panel->cancelSeparation();
        WaitWhile([&] { return panel->phase() == StemsPanel::Phase::Separating; }, 30);
        Log("stems: cancel requested after %.1f s, phase now %d", *c, int(panel->phase()));
        return;
    }
    const bool wait = ctx.has("stems-wait") || wantMixer || wantExport;
    if (!wait) return;
    if (!WaitWhile([&] { return panel->busy(); }, timeout)) {
        panel->cancelSeparation();
        failStems("timed out waiting for stems");
        return;
    }
    if (panel->phase() != StemsPanel::Phase::Ready || !panel->mixer() || !panel->stemSet()) {
        failStems(panel->lastError().empty() ? std::string("no stems for this song (add --stems-separate)")
                                             : panel->lastError());
        return;
    }
    StemMixer& mixer = *panel->mixer();
    const StemSet& set = *panel->stemSet();
    Log("stems: ready %s model=%s shifts=%d stems=%d frames=%lld offset=%lld separated_in=%.1fs recon=%.2fdB",
        set.dir.c_str(), set.model.c_str(), set.shifts, mixer.stemCount(), static_cast<long long>(set.frames),
        static_cast<long long>(mixer.stemOffset()), set.seconds, set.reconstructionDb);

    // Mixer settings.
    if (auto p = ctx.str("stems-preset")) {
        if (!StemMixerView::ApplyPreset(mixer, *p)) { ctx.fail("unknown --stems-preset for these stems: " + *p); return; }
    }
    auto forEachName = [&](const char* flag, const std::function<bool(int, const std::string&)>& fn) {
        auto v = ctx.str(flag);
        if (!v) return true;
        wxStringTokenizer tok(wxString::FromUTF8(*v), ",");
        while (tok.HasMoreTokens()) {
            const std::string item = tok.GetNextToken().Trim().Trim(false).utf8_string();
            const std::string name = item.substr(0, item.find('='));
            const int i = StemIndex(mixer, name);
            if (i < 0) { ctx.fail(std::string("--") + flag + ": unknown stem '" + name + "'"); return false; }
            const std::string val = item.find('=') == std::string::npos ? std::string() : item.substr(item.find('=') + 1);
            if (!fn(i, val)) { ctx.fail(std::string("--") + flag + ": bad value in '" + item + "'"); return false; }
        }
        return true;
    };
    auto parse = [](const std::string& s, double lo, double hi, double& out) {
        char* end = nullptr;
        out = std::strtod(s.c_str(), &end);
        return !s.empty() && end && !*end && out >= lo && out <= hi;
    };
    if (!forEachName("stem-gains", [&](int i, const std::string& v) {
            double g; if (!parse(v, 0, StemMixer::kMaxVolume, g)) return false; mixer.setVolume(i, float(g)); return true; }))
        return;
    if (!forEachName("stem-pans", [&](int i, const std::string& v) {
            double g; if (!parse(v, -1, 1, g)) return false; mixer.setPan(i, float(g)); return true; }))
        return;
    if (!forEachName("stem-mute", [&](int i, const std::string&) { mixer.setMute(i, true); return true; })) return;
    if (!forEachName("stem-solo", [&](int i, const std::string&) { mixer.setSolo(i, true); return true; })) return;
    if (ctx.has("stems-compare")) mixer.setCompareOriginal(true);
    panel->mixChangedExternally();
    if (wantMixer) {
        std::string desc;
        for (int i = 0; i < mixer.stemCount(); ++i)
            desc += wxString::Format("%s%s=%.2f%s%s%s", i ? " " : "", mixer.name(i).c_str(), mixer.volume(i),
                                     mixer.pan(i) != 0.f ? wxString::Format("@pan%.2f", mixer.pan(i)) : wxString(),
                                     mixer.mute(i) ? "[M]" : "", mixer.solo(i) ? "[S]" : "").utf8_string();
        Log("stems: mix %s -> %s", desc.c_str(), mixer.playingOriginal() ? "original (bit-exact)" : "stems mix");
    }

    if (wantExport) {
        const wxString dir = wxString::FromUTF8(*ctx.str("stems-export"));
        if (!wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL) && !wxDirExists(dir)) {
            failStems("cannot create " + dir.utf8_string());
            return;
        }
        std::vector<std::string> files = set.sources;
        files.push_back("mix");
        int n = 0;
        for (const auto& f : files) {
            const wxString src = wxString::FromUTF8(set.dir) + wxFILE_SEP_PATH + wxString::FromUTF8(f) + ".wav";
            if (wxCopyFile(src, dir + wxFILE_SEP_PATH + wxString::FromUTF8(f) + ".wav", true)) ++n;
        }
        wxCopyFile(wxString::FromUTF8(set.dir) + wxFILE_SEP_PATH + "stems.json", dir + wxFILE_SEP_PATH + "stems.json", true);
        Log("stems-export: copied %d files to %s", n, dir.utf8_str().data());
        if (n != int(files.size())) { failStems("export incomplete"); return; }
    }
}

} // namespace

const CliModule kStemsCli{"stems", Register, Apply};

} // namespace rm
