// CLI flags owned by the stems piece (see ARCHITECTURE.md). Applied after
// --load (and after the stretch / loop / waveform flags), before --tab/--seek.
//
//   --stems-separate            separate the loaded song (or load its cached stems)
//   --stems-force               re-separate even if cached
//   --stems-model <id>          bs_roformer_sw (default; guitar, vocals, drums, bass, piano, other)
//   --stems-shifts <n>          quality: 1 = standard, 2 = max (+ mirrored SW pass + viperx vocal blend)
//   --stems-jobs <n>            CPU threads for the CPU session (0 = physical cores - 1)
//   --stems-device <d>          auto (discrete GPU + CPU, else CPU) | gpu | cpu | both
//   --stems-batch <set dir>     separate every <set>/<track>/mixture.wav (no --load needed) into
//   --stems-batch-out <dir>     <dir>/<track>/<stem>.wav + <dir>/runtime.json (wall time per track);
//                               add --exit-after 0.1 to quit afterwards
//   --stems-wait                block until hashing / separation / loading finished
//   --stems-timeout <sec>       give up waiting after this long (exit 6)
//   --stems-cancel-after <sec>  start, then cancel after N seconds (tests cancel)
//   --stems-delete              delete this song's cached stems first
//   --stems-export <dir>        alone: copy the cached stems (bit-exact float WAVs + mix.wav + stems.json).
//                               With any --stems-export-* option: export through StemExport (what the Export
//                               dialog does) into <dir>:
//   --stems-export-stems <s>    all (default) | guitar-only | no-guitar | comma list (guitar,bass)
//   --stems-export-mode <m>     separate (one file per stem, default) | combined (one mixdown file)
//   --stems-export-mix <m>      flat (every stem at 100 %, default) | mixer (volume / pan, + mute / solo when combined)
//   --stems-export-range <r>    song (default) | loop (the current A-B loop, sample-exact)
//   --stems-export-speed        apply the current --speed / --pitch (offline render, same stretcher as playback)
//   --stems-export-format <f>   wav16 | wav24 (default) | wav32f | flac16 | flac24 | mp3 (needs ffmpeg)
//   --stems-export-name <base>  file name start (default: the song's file name)
//   --stems-export-avoid-clip   lower a file that would clip (integer formats / MP3) just enough (breaks "sum of stems")
//   --stems-export-ui           run the export through the Export dialog (progress bar, status) instead
//   --stems-export-shot <png>   screenshot: the Stems tab with the Export dialog open on top, at the
//                               window size (after the export when --stems-export-ui is given)
//   --stems-export-folder <dir> the folder the dialog shows (for screenshots; --stems-export <dir> also exports)
//   --stems-export-set-speed <on|off>  after the dialog opens, flip "Apply practice speed and pitch"
//                               (as a click would; the dialog must re-fit its content)
//   --stems-export-set-format <f>      after the dialog opens, pick this format (as a click would)
//   --stems-export-cancel-after <s>    with --stems-export-ui: press Cancel s seconds into the export,
//                               then check that no file (and no .part file) was left in the folder
//   --stems-export-show-folder  with --stems-export-ui: press "Show in folder" after the export
//   --stems-export-layout-check fail (exit 5) when any visible control of the dialog is cut off
//   --stems-export-report <f>   JSON: files written, frames, range, format, clipped samples
//   --stems-preset <id>         full | guitar-only | guitar-up (band at 25 %) | no-guitar (play along) | no-vocals | no-drums |
//                               no-bass | no-other | no-piano | vocals-only | rhythm
//   --stem-gains a=x,b=y        stem volume factors 0..1.5 (1 = unity)
//   --stem-pans a=x,b=y         stem pan -1 (L) .. 1 (R)
//   --stem-mute a,b  --stem-solo a,b
//   --stems-compare             A/B: play the original mix through the mixer
//   --stems-loop-text A,B       type an exact loop into the Stems tab's loop row (e.g. 0:58.250,1:04.125)
//   --stems-zoom-loop           zoom the stem lanes to the loop (what the Z key / "Zoom to loop" does)
//   --stems-selftest            drive the Stems tab's loop gestures + time fields with synthetic mouse
//                               events; logs PASS/FAIL per check, exit 3 on any failure
// Mixer flags (and --stems-export) wait for the stems implicitly.
// Exit code 6: separation / stem loading failed or timed out.
#include "app/AppContext.h"
#include "app/FileOps.h"
#include "app/Cli.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "audio/AudioDecoder.h"
#include "stems/SeparationJob.h"
#include "stems/StemsPanel.h"
#include "stems/StemExport.h"
#include "stems/StemExportDialog.h"
#include "app/Screenshot.h"
#include "ui/Theme.h"
#include <wx/image.h>
#include <wx/dcmemory.h>
#include <wx/dcscreen.h>
#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#include <dwmapi.h>
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
#pragma comment(lib, "dwmapi.lib")
#endif
#include "loop/LoopControls.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Recipe.h"
#include "stems/native/Separator.h"

#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/webrequest.h>

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/filename.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <thread>

namespace rm {
namespace {

constexpr int kExitStemsFailed = 6;

void Register(wxCmdLineParser& p)
{
    p.AddLongSwitch("stems-separate", "separate the loaded song into stems (uses the cache when possible)");
    p.AddLongSwitch("stems-force", "re-separate even when cached stems exist");
    p.AddLongOption("stems-model", "separation model: bs_roformer_sw (default)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-shifts", "quality: 1 = standard, 2 = max (extra pass + vocal model)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-jobs", "CPU threads for separation (0 = auto)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-device", "auto | gpu | cpu | both", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-batch", "separate every <dir>/<track>/mixture.wav (evaluation)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-batch-out", "output dir for --stems-batch", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-passes", "dev: explicit TTA passes for --stems-batch, e.g. 0,3", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-overlap", "dev: chunk overlap for --stems-batch (default 2)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-wait", "wait until separation / loading has finished");
    p.AddLongOption("stems-timeout", "seconds to wait for stems before failing (exit 6)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-cancel-after", "cancel the separation after N seconds", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-delete", "delete this song's cached stems first");
    p.AddLongOption("stems-export", "copy the stems (float WAV) + mix.wav + stems.json to this directory", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-stems", "stems to export: all | guitar-only | no-guitar | list (guitar,bass)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-mode", "separate (one file per stem) | combined (one file)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-mix", "flat (default) | mixer (use volume, pan, mute)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-range", "song (default) | loop", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-export-speed", "apply the current speed and pitch to the export");
    p.AddLongOption("stems-export-format", "wav16 | wav24 | wav32f | flac16 | flac24 | mp3", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-name", "start of the exported file names", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-export-avoid-clip", "lower a file that would clip (integer formats / MP3) just enough");
    p.AddLongSwitch("stems-export-ui", "run the export through the Export dialog");
    p.AddLongOption("stems-export-folder", "folder shown in the Export dialog (without exporting)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-set-speed", "after the dialog opens: on | off for 'Apply practice speed and pitch'", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-set-format", "after the dialog opens: pick this format", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-cancel-after", "with --stems-export-ui: press Cancel after N seconds", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-export-show-folder", "with --stems-export-ui: press 'Show in folder' after the export");
    p.AddLongSwitch("stems-export-layout-check", "fail when a control of the Export dialog is cut off");
    p.AddLongOption("stems-export-shot", "save a screenshot of the Stems tab with the Export dialog open", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-export-report", "write a JSON report of the export", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stems-preset", "quick mix: full|guitar-only|guitar-up|no-guitar|no-vocals|no-drums|no-bass|no-other|no-piano|vocals-only|rhythm",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-gains", "stem volumes, e.g. vocals=0,drums=0.5 (0..1.5)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-pans", "stem pans, e.g. guitar=-1 (-1..1)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-mute", "mute stems, e.g. vocals,drums", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("stem-solo", "solo stems, e.g. bass", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-compare", "play the original mix (A/B compare) through the stem mixer");
    p.AddLongOption("stems-loop-text", "type an exact loop into the Stems tab loop row: start,end (e.g. 0:58.25,1:04.125)",
                    wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("stems-zoom-loop", "zoom the stem lanes to the loop");
    p.AddLongSwitch("stems-selftest", "drive the Stems tab loop gestures and time fields, log PASS/FAIL (exit 3 on failure)");
}

// --stems-selftest: the real StemMixerView mouse handlers and StemsPanel loop row, driven synthetically.
bool LoopSelfTest(StemsPanel& panel)
{
    StemMixerView* v = panel.view();
    LoopControls* lc = panel.loops();
    if (!v || !lc || !panel.mixer()) { Log("stems-selftest: FAIL no mixer / loop controls"); return false; }
    v->Update();
    int failures = 0, checks = 0;
    auto check = [&](bool ok, const char* what, const wxString& detail = {}) {
        ++checks;
        if (!ok) ++failures;
        Log("stems-selftest: %s %s%s%s", ok ? "PASS" : "FAIL", what, detail.empty() ? "" : " - ", detail.utf8_string().c_str());
    };
    auto mouse = [&](wxEventType t, int x, int y, bool shift = false, bool alt = true) {
        wxMouseEvent e(t);
        e.SetEventObject(v);
        e.SetPosition(wxPoint(x, y));
        e.m_leftDown = t != wxEVT_LEFT_UP;
        e.SetShiftDown(shift);
        e.SetAltDown(alt);    // Alt = no beat snapping, so positions are exact
        v->GetEventHandler()->ProcessEvent(e);
    };
    auto drag = [&](int x0, int x1, int y, bool shift = false) {
        mouse(wxEVT_LEFT_DOWN, x0, y, shift);
        for (int k = 1; k <= 8; ++k) mouse(wxEVT_MOTION, x0 + (x1 - x0) * k / 8, y, shift);
        mouse(wxEVT_LEFT_UP, x1, y, shift);
    };
    const double fpp = double(panel.mixer()->length()) / std::max(1, v->laneRect(0).width);   // frames per pixel
    auto nearSec = [&](int64_t got, double sec) { return std::llabs(got - SecondsToFrames(sec)) <= int64_t(fpp * 1.5) + 1; };
    auto secs = [](int64_t f) { return wxString::Format("%.3f s", FramesToSeconds(f)); };
    const int ry = v->rulerRect().y + v->rulerRect().height / 2;
    const int ly = v->laneRect(0).y + v->laneRect(0).height / 2;
    auto X = [&](double sec) { return v->xForFrame(SecondsToFrames(sec)); };

    panel.setZoomToLoop(false);
    lc->clear();
    drag(X(30), X(36), ry);
    check(lc->enabled() && nearSec(lc->loopA(), 30) && nearSec(lc->loopB(), 36), "drag on the ruler creates a loop",
          secs(lc->loopA()) + " .. " + secs(lc->loopB()));
    drag(X(36), X(40), ly);
    check(nearSec(lc->loopA(), 30) && nearSec(lc->loopB(), 40), "drag the B edge on a stem lane", secs(lc->loopB()));
    drag(X(30), X(45), ry);
    check(nearSec(lc->loopA(), 40) && nearSec(lc->loopB(), 45), "drag A across B swaps the edges",
          secs(lc->loopA()) + " .. " + secs(lc->loopB()));
    const int64_t a0 = lc->loopA(), b0 = lc->loopB();
    mouse(wxEVT_LEFT_DOWN, X(100), ry);
    mouse(wxEVT_LEFT_UP, X(100), ry);
    check(nearSec(AppContext::Get().engine().position(), 100) && lc->loopA() == a0 && lc->loopB() == b0,
          "a click on the ruler seeks and keeps the loop", secs(AppContext::Get().engine().position()));
    mouse(wxEVT_LEFT_DOWN, X(150), ly);
    mouse(wxEVT_LEFT_UP, X(150), ly);
    check(nearSec(AppContext::Get().engine().position(), 150) && lc->loopA() == a0, "a click on a lane seeks");
    drag(X(120), X(125), ly, true);
    check(nearSec(lc->loopA(), 120) && nearSec(lc->loopB(), 125), "Shift+drag on a lane creates a loop",
          secs(lc->loopA()) + " .. " + secs(lc->loopB()));
    const bool typed = panel.setLoopFromText("1:02.5", "1:10.250");
    check(typed && lc->loopA() == SecondsToFrames(62.5) && lc->loopB() == SecondsToFrames(70.25) && lc->enabled(),
          "typed start / end set the exact loop", secs(lc->loopA()) + " .. " + secs(lc->loopB()));
    check(panel.setLoopFromText("75", "1:20") && lc->loopA() == SecondsToFrames(75) && lc->loopB() == SecondsToFrames(80),
          "plain seconds and m:ss parse");
    const int64_t a1 = lc->loopA(), b1 = lc->loopB();
    check(!panel.setLoopFromText("abc", "1:20") && !panel.setLoopFromText("1:30", "1:20") &&
              !panel.setLoopFromText("1:75", "2:00") && lc->loopA() == a1 && lc->loopB() == b1,
          "invalid times are rejected and keep the loop");
    panel.setZoomToLoop(true);
    v->Update();
    const wxRect l = v->laneRect(0);
    const int xa = v->xForFrame(lc->loopA()), xb = v->xForFrame(lc->loopB());
    check(xa > l.x && xb < l.GetRight() && (xb - xa) > l.width * 2 / 3, "zoom to loop fills the lanes with the loop",
          wxString::Format("A at x=%d, B at x=%d, lane %d..%d", xa, xb, l.x, l.GetRight()));
    // Edge drag while zoomed: 1 px is now ~5 ms, so a loop edge can be placed on a pick attack.
    const double zfpp = double(lc->loopB() - lc->loopA()) / std::max(1, xb - xa);
    drag(xb, xb - 40, ly);
    check(std::llabs((b1 - lc->loopB()) - int64_t(40 * zfpp)) <= int64_t(2 * zfpp) + 1,
          "zoomed edge drag moves B by the dragged distance", wxString::Format("%.1f ms per pixel", zfpp / 44.1));
    panel.setZoomToLoop(false);
    Log("stems-selftest: %d/%d checks passed", checks - failures, checks);
    return failures == 0;
}

void failStemsExport(CliContext& ctx, const std::string& msg)
{
    Log("error: stems-export: %s", msg.c_str());
    ctx.exitCode = kExitStemsFailed;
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

std::optional<sep::Device> ParseDevice(const std::string& d)
{
    if (d == "auto") return sep::Device::Auto;
    if (d == "gpu") return sep::Device::Gpu;
    if (d == "cpu") return sep::Device::Cpu;
    if (d == "both") return sep::Device::Both;
    return std::nullopt;
}

// Runs fn on a worker thread while pumping the UI event loop.
void RunPumping(const std::function<void()>& fn)
{
    std::atomic<bool> done{false};
    std::thread t([&] { fn(); done = true; });
    WaitWhile([&] { return !done.load(); }, 0);
    t.join();
}

// --stems-batch: the evaluation path. One model load, then every track of a stemseval set.
void RunBatch(CliContext& ctx, const std::string& setDir, const std::string& outDir)
{
    auto failStems = [&](const std::string& msg) {
        Log("error: stems-batch: %s", msg.c_str());
        ctx.exitCode = kExitStemsFailed;
    };
    const std::string modelId = ctx.str("stems-model").value_or("bs_roformer_sw");
    const sep::ModelSpec* spec = sep::FindModel(modelId);
    if (!spec) { ctx.fail("unknown --stems-model " + modelId); return; }
    sep::SeparatorOptions opt;
    if (auto d = ctx.str("stems-device")) {
        auto dev = ParseDevice(*d);
        if (!dev) { ctx.fail("--stems-device must be auto|gpu|cpu|both"); return; }
        opt.device = *dev;
    }
    if (auto j = ctx.number("stems-jobs")) opt.cpuThreads = int(*j);
    int shifts = 1;
    if (auto sh = ctx.number("stems-shifts")) shifts = int(*sh);
    opt.passes = SeparationJob::PassesFor(shifts);
    if (auto pl = ctx.str("stems-passes")) {   // dev: explicit TTA passes, e.g. "3" (bit 0 invert, bit 1 swap)
        opt.passes.clear();
        for (auto& t : wxSplit(wxString::FromUTF8(*pl), ',')) opt.passes.push_back(wxAtoi(t) & 3);
    }
    if (auto ov = ctx.number("stems-overlap")) opt.overlap = int(*ov);
    if (ctx.exitCode) return;

    const bool devPasses = ctx.has("stems-passes") || ctx.has("stems-overlap");
    for (const sep::ModelSpec* m : devPasses ? std::vector<const sep::ModelSpec*>{spec} : sep::RecipeModels(modelId, shifts)) {
        if (sep::ModelStore::Ready(*m)) continue;
        std::string ck = sep::ModelStore::FindLocalCheckpoint(*m);
        if (ck.empty()) {
            Log("stems-batch: downloading %s (%.0f MB)", m->url.c_str(), double(m->bytes) / 1e6);
            const wxString dir = wxString::FromUTF8(sep::ModelStore::Dir(*m));
            wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
            std::string err;
            RunPumping([&] {
                wxWebRequestSync r = wxWebSessionSync::GetDefault().CreateRequest(wxString::FromUTF8(m->url));
                r.SetStorage(wxWebRequestBase::Storage_File);
                auto res = r.Execute();
                if (res.state != wxWebRequestBase::State_Completed || r.GetResponse().GetStatus() != 200) {
                    err = "download failed: " + res.error.utf8_string();
                    return;
                }
                const wxString tmp = r.GetResponse().GetDataFile();
                if (const wxULongLong got = wxFileName::GetSize(tmp); got == wxInvalidSize || got.GetValue() != m->bytes) {
                    wxLogNull quiet;
                    wxRemoveFile(tmp);
                    err = "download failed: the server did not send the model (wrong size)";
                    return;
                }
                if (!wxRenameFile(tmp, wxString::FromUTF8(sep::ModelStore::DownloadPath(*m))) &&
                    !wxCopyFile(tmp, wxString::FromUTF8(sep::ModelStore::DownloadPath(*m))))
                    err = "cannot store the download";
            });
            if (!err.empty()) { failStems(err); return; }
            ck = sep::ModelStore::DownloadPath(*m);
        }
        std::string err;
        bool ok = false;
        std::atomic<bool> cancel{false};
        RunPumping([&] { ok = sep::ModelStore::Prepare(*m, ck, [](double, const std::string&) {}, cancel, err); });
        if (!ok) { failStems("model preparation failed: " + err); return; }
    }

    // Dev runs with explicit passes / overlap use one Separator; normal runs the app's recipe.
    sep::Separator separator;
    sep::RecipeRunner recipe;
    std::string err;
    bool ok = false;
    const auto tl = std::chrono::steady_clock::now();
    RunPumping([&] { ok = devPasses ? separator.load(*spec, opt, err) : recipe.load(modelId, shifts, opt, err); });
    const double loadSeconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - tl).count();
    if (!ok) { failStems(err); return; }
    const std::string devices = devPasses ? separator.devices() : recipe.devices();
    Log("stems-batch: %s (quality %d) on %s (%s), model load %.1f s", spec->id.c_str(), shifts, devices.c_str(),
        sep::Separator::RuntimeInfo().c_str(), loadSeconds);

    wxArrayString tracks;
    {
        wxDir d(wxString::FromUTF8(setDir));
        if (!d.IsOpened()) { ctx.fail("cannot open " + setDir); return; }
        wxString name;
        for (bool more = d.GetFirst(&name, wxEmptyString, wxDIR_DIRS); more; more = d.GetNext(&name)) tracks.push_back(name);
        tracks.Sort();
    }
    double wall = 0, audio = 0;
    int gpuChunks = 0, cpuChunks = 0;
    std::string perTrack;
    std::atomic<bool> cancel{false};
    for (const auto& tr : tracks) {
        const wxString mixPath = wxString::FromUTF8(setDir) + wxFILE_SEP_PATH + tr + wxFILE_SEP_PATH + "mixture.wav";
        if (!wxFileExists(mixPath)) continue;
        DecodeResult dec = DecodeAudioFile(mixPath.utf8_string());
        if (!dec.audio) { failStems("cannot decode " + mixPath.utf8_string() + ": " + dec.error); return; }
        sep::SeparationResult res;
        RunPumping([&] {
            ok = devPasses ? separator.separate(dec.audio->samples.data(), dec.audio->frames(), res, nullptr, cancel, err)
                           : recipe.run(dec.audio->samples.data(), dec.audio->frames(), res, nullptr, cancel, err);
        });
        if (!ok) { failStems(tr.utf8_string() + ": " + err); return; }
        const wxString od = wxString::FromUTF8(outDir) + wxFILE_SEP_PATH + tr;
        wxFileName::Mkdir(od, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
        for (size_t i = 0; i < res.stems.size(); ++i)
            if (!WriteWavFile((od + wxFILE_SEP_PATH + wxString::FromUTF8(res.stems[i]) + ".wav").utf8_string(),
                              res.audio[i].data(), dec.audio->frames(), dec.audio->sampleRate, 2, true)) {
                failStems("cannot write stems to " + od.utf8_string());
                return;
            }
        wall += res.seconds;
        audio += dec.audio->durationSeconds();
        gpuChunks += res.chunksGpu;
        cpuChunks += res.chunksCpu;
        Log("stems-batch: %s: %.1f s audio in %.1f s (%.2f x real time; chunks GPU %d / CPU %d)", tr.utf8_str().data(),
            dec.audio->durationSeconds(), res.seconds, res.seconds / dec.audio->durationSeconds(), res.chunksGpu, res.chunksCpu);
        perTrack += wxString::Format("%s    {\"track\": \"%s\", \"audio_s\": %.2f, \"wall_s\": %.2f}", perTrack.empty() ? "" : ",\n",
                                     tr, dec.audio->durationSeconds(), res.seconds).utf8_string();
    }
    if (audio <= 0) { failStems("no <track>/mixture.wav found under " + setDir); return; }
    const std::string json = wxString::Format(
        "{\n  \"model\": \"%s\",\n  \"engine\": \"riffrider native (%s)\",\n  \"devices\": \"%s\",\n"
        "  \"quality\": %d,\n  \"model_load_s\": %.2f,\n  \"wall_s\": %.2f,\n  \"audio_s\": %.2f,\n"
        "  \"x_realtime\": %.3f,\n  \"wall_s_per_audio_minute\": %.2f,\n  \"chunks_gpu\": %d,\n  \"chunks_cpu\": %d,\n"
        "  \"tracks\": [\n%s\n  ]\n}\n",
        spec->id, sep::Separator::RuntimeInfo(), devices, devPasses ? int(opt.passes.size()) : shifts, loadSeconds, wall, audio,
        wall / audio, 60.0 * wall / audio, gpuChunks, cpuChunks, perTrack).utf8_string();
    wxFFile jf(wxString::FromUTF8(outDir) + wxFILE_SEP_PATH + "runtime.json", "wb");
    jf.Write(json.data(), json.size());
    Log("stems-batch: done: %.1f s of audio in %.1f s = %.2f x real time = %.1f s per minute of audio (+ %.1f s model load)",
        audio, wall, wall / audio, 60.0 * wall / audio, loadSeconds);
}

#ifdef __WXMSW__
bool Uniform(const wxImage& img)
{
    const unsigned char* d = img.GetData();
    const size_t n = size_t(img.GetWidth()) * img.GetHeight() * 3;
    for (size_t i = 3; i < n; ++i)
        if (d[i] != d[i % 3]) return false;
    return true;
}

// The whole dialog window as the user sees it: native title bar and frame included, so a
// cut-off bottom row shows up exactly as on screen. The frame comes from PrintWindow / the screen;
// the client area is the reliable client capture pasted at its real offset inside the frame.
bool CaptureWholeWindow(wxWindow* win, const wxImage& client, wxImage& out)
{
    HWND hwnd = static_cast<HWND>(win->GetHWND());
    RECT wr{}, vis{};
    if (!::GetWindowRect(hwnd, &wr)) return false;
    if (FAILED(::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof vis))) vis = wr;
    const int w = wr.right - wr.left, h = wr.bottom - wr.top;
    if (w <= 0 || h <= 0) return false;
    const wxRect crop(vis.left - wr.left, vis.top - wr.top, vis.right - vis.left, vis.bottom - vis.top);
    if (crop.width <= 0 || crop.height <= 0 || !wxRect(0, 0, w, h).Contains(crop)) return false;
    POINT c0{0, 0};
    ::ClientToScreen(hwnd, &c0);
    const wxPoint at(c0.x - vis.left, c0.y - vis.top);
    // the title bar strip (above the client area) decides whether a capture worked
    auto frameOk = [&](const wxImage& img) {
        if (!img.IsOk() || at.y < 4) return false;
        return !Uniform(img.GetSubImage(wxRect(0, 0, img.GetWidth(), std::min(at.y, img.GetHeight()))));
    };
    wxImage img;
    // 1) the pixels on screen, used only when they really show this dialog (unobscured): their client
    //    area must match the client capture.
    {
        wxBitmap bmp(crop.width, crop.height, 24);
        {
            wxMemoryDC dc(bmp);
            wxScreenDC sdc;
            dc.Blit(0, 0, crop.width, crop.height, &sdc, vis.left, vis.top);
        }
        wxImage scr = bmp.ConvertToImage();
        if (client.IsOk() && frameOk(scr) && at.x + client.GetWidth() <= scr.GetWidth() && at.y + client.GetHeight() <= scr.GetHeight()) {
            const wxImage sc = scr.GetSubImage(wxRect(at, client.GetSize()));
            const unsigned char *p = sc.GetData(), *q = client.GetData();
            const size_t n = size_t(client.GetWidth()) * client.GetHeight() * 3;
            double diff = 0;
            for (size_t i = 0; i < n; ++i) diff += std::abs(int(p[i]) - int(q[i]));
            if (diff / double(n) < 2.0) img = scr;
        }
    }
    for (UINT flags : {UINT(PW_RENDERFULLCONTENT), UINT(0)}) {
        if (img.IsOk()) break;
        wxBitmap bmp(w, h, 24);
        bool ok;
        {
            wxMemoryDC dc(bmp);
            dc.SetBackground(*wxBLACK_BRUSH);
            dc.Clear();
            ok = ::PrintWindow(hwnd, static_cast<HDC>(dc.GetHDC()), flags) != 0;
        }
        if (ok) img = bmp.ConvertToImage().GetSubImage(crop);
        if (frameOk(img)) break;
        img = wxImage();
    }
    if (!img.IsOk()) return false;
    if (client.IsOk()) img.Paste(client, at.x, at.y);
    out = img;
    return true;
}
#endif

// Composite for the evidence: the main window dimmed, the dialog window on top (centered, with a
// hairline border and a soft shadow), at the main window's client size. On Windows the dialog is
// captured with its native title bar and frame, exactly as it is on screen.
bool SaveDialogShot(wxWindow* frame, wxDialog* dlg, const wxString& png)
{
    const wxString t1 = wxFileName::CreateTempFileName("rm_shot_frame") + ".png";
    const wxString t2 = wxFileName::CreateTempFileName("rm_shot_dlg") + ".png";
    bool ok = SaveWindowScreenshot(frame, t1, false, false) && SaveWindowScreenshot(dlg, t2);   // frame without the dialog: it is pasted below
    wxImage base, top;
    if (ok) ok = base.LoadFile(t1, wxBITMAP_TYPE_PNG) && top.LoadFile(t2, wxBITMAP_TYPE_PNG);
#ifdef __WXMSW__
    if (ok) {
        wxImage whole;
        if (CaptureWholeWindow(dlg, top, whole)) top = whole;
        else Log("stems-export-shot: native frame capture failed, showing the client area only");
    }
#endif
    RemoveFileIfExists(t1);
    RemoveFileIfExists(t2);
    if (!ok) return false;
    unsigned char* d = base.GetData();
    const size_t n = size_t(base.GetWidth()) * base.GetHeight() * 3;
    for (size_t i = 0; i < n; ++i) d[i] = static_cast<unsigned char>(d[i] * 0.45);
    const int x0 = std::max(0, (base.GetWidth() - top.GetWidth()) / 2), y0 = std::max(0, (base.GetHeight() - top.GetHeight()) / 2);
    for (int r = 14; r >= 1; --r)
        for (int y = y0 - r + 6; y < y0 + top.GetHeight() + r + 6; ++y)
            for (int x = x0 - r; x < x0 + top.GetWidth() + r; ++x) {
                if (x < 0 || y < 0 || x >= base.GetWidth() || y >= base.GetHeight()) continue;
                unsigned char* p = d + (size_t(y) * base.GetWidth() + x) * 3;
                for (int c = 0; c < 3; ++c) p[c] = static_cast<unsigned char>(p[c] * 0.93);
            }
    base.Paste(top, x0, y0);
    const wxColour line = ui::C(ui::pal::lineStrong);
    auto px = [&](int x, int y) {
        if (x >= 0 && y >= 0 && x < base.GetWidth() && y < base.GetHeight()) base.SetRGB(x, y, line.Red(), line.Green(), line.Blue());
    };
    for (int x = x0 - 1; x <= x0 + top.GetWidth(); ++x) { px(x, y0 - 1); px(x, y0 + top.GetHeight()); }
    for (int y = y0 - 1; y <= y0 + top.GetHeight(); ++y) { px(x0 - 1, y); px(x0 + top.GetWidth(), y); }
    return base.SaveFile(png, wxBITMAP_TYPE_PNG);
}

std::string JsonEscape(const std::string& s)
{
    std::string o;
    for (char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if (static_cast<unsigned char>(c) < 32) o += ' ';
        else o += c;
    }
    return o;
}

// --stems-export with --stems-export-* options: the same code path as the Export dialog.
void RunExportCli(CliContext& ctx, StemsPanel& panel, StemMixer& mixer)
{
    const StemMixSnapshot snap = StemMixSnapshot::From(mixer);
    StemExportDialog::Initial init;
    std::vector<std::string> names;
    const std::string sel = ctx.str("stems-export-stems").value_or("all");
    if (sel == "all") names = snap.names;
    else if (sel == "guitar-only") names = {"guitar"};
    else if (sel == "no-guitar") { for (auto& n : snap.names) if (n != "guitar") names.push_back(n); }
    else {
        for (auto& t : wxSplit(wxString::FromUTF8(sel), ',')) {
            const std::string n = wxString(t).Trim().Trim(false).utf8_string();
            if (std::find(snap.names.begin(), snap.names.end(), n) == snap.names.end()) {
                ctx.fail("--stems-export-stems: unknown stem '" + n + "'");
                return;
            }
            names.push_back(n);
        }
    }
    if (names.empty()) { ctx.fail("--stems-export-stems: no stems"); return; }
    init.stems = names;
    const std::string mode = ctx.str("stems-export-mode").value_or("separate");
    if (mode != "separate" && mode != "combined") { ctx.fail("--stems-export-mode must be separate|combined"); return; }
    init.combined = mode == "combined";
    const std::string mix = ctx.str("stems-export-mix").value_or("flat");
    if (mix != "flat" && mix != "mixer") { ctx.fail("--stems-export-mix must be flat|mixer"); return; }
    init.applyMix = mix == "mixer";
    const std::string range = ctx.str("stems-export-range").value_or("song");
    if (range != "song" && range != "loop") { ctx.fail("--stems-export-range must be song|loop"); return; }
    LoopControls* lc = panel.loops();
    if (range == "loop" && !(lc && lc->hasRegion())) { ctx.fail("--stems-export-range loop needs a loop (--loop A:B)"); return; }
    init.loop = range == "loop";
    init.applySpeed = ctx.has("stems-export-speed");
    init.avoidClip = ctx.has("stems-export-avoid-clip");
    ExportFormat fmt = ExportFormat::Wav24;
    if (auto f = ctx.str("stems-export-format"); f && !ParseExportFormat(*f, fmt)) {
        ctx.fail("--stems-export-format must be wav16|wav24|wav32f|flac16|flac24|mp3");
        return;
    }
    init.format = fmt;
    if (auto d = ctx.str("stems-export-folder")) init.outDir = *d;
    if (auto d = ctx.str("stems-export")) init.outDir = *d;
    if (auto nm = ctx.str("stems-export-name")) init.baseName = *nm;
    const bool run = ctx.has("stems-export");
    if (run && fmt == ExportFormat::Mp3 && FindFfmpeg().empty()) {
        failStemsExport(ctx, "MP3 export needs ffmpeg, which was not found");
        return;
    }

    // The dialog is the single place that turns choices into StemExportOptions (CLI = UI).
    ctx.frame.selectTab(1);
    panel.Layout();
    wxTheApp->Yield(true);
    auto* dlg = new StemExportDialog(&ctx.frame, panel, init);
    const bool interact = ctx.has("stems-export-set-speed") || ctx.has("stems-export-set-format");
    if (interact) {
        dlg->Show();
        wxTheApp->Yield(true);
        if (auto v = ctx.str("stems-export-set-speed")) {
            if (*v != "on" && *v != "off") { dlg->Destroy(); ctx.fail("--stems-export-set-speed must be on|off"); return; }
            dlg->setApplySpeed(*v == "on");
        }
        if (auto v = ctx.str("stems-export-set-format")) {
            ExportFormat f2;
            if (!ParseExportFormat(*v, f2)) { dlg->Destroy(); ctx.fail("--stems-export-set-format: unknown format"); return; }
            dlg->setFormat(f2);
        }
        wxTheApp->Yield(true);
    }
    const StemExportOptions o = dlg->options();
    StemExportResult res;
    bool haveResult = false;
    if (run && ctx.has("stems-export-ui")) {
        dlg->Show();
        wxTheApp->Yield(true);
        dlg->startExport();
        if (auto ca = ctx.number("stems-export-cancel-after")) {
            const auto t0 = std::chrono::steady_clock::now();
            const auto wait = std::chrono::milliseconds(int64_t(*ca * 1000));
            WaitWhile([&] { return dlg->exporting() && std::chrono::steady_clock::now() - t0 < wait; }, 0);
            const bool wasRunning = dlg->exporting();
            Log("stems-export: pressing Cancel (%s)", wasRunning ? "export running" : "export had already finished");
            dlg->requestClose();
        }
        WaitWhile([&] { return dlg->exporting(); }, 0);
        for (int i = 0; i < 10; ++i) { wxTheApp->Yield(true); wxMilliSleep(15); }
        res = dlg->lastResult();
        haveResult = true;
        if (ctx.has("stems-export-cancel-after")) {
            // Nothing from this export may remain: no finished file, no .part file.
            int left = 0;
            wxArrayString all;
            wxDir::GetAllFiles(wxString::FromUTF8(o.outDir), &all, wxEmptyString, wxDIR_FILES);
            const wxString base = wxString::FromUTF8(o.baseName);
            for (const wxString& f : all) {
                const wxString nm = wxFileName(f).GetFullName();
                if (nm.StartsWith(base)) { ++left; Log("stems-export: left behind after cancel: %s", nm.utf8_string().c_str()); }
            }
            Log("stems-export: cancel result: %s, %d file(s) left in the folder", res.canceled ? "canceled" : res.ok ? "finished first" : "failed",
                left);
            if (res.canceled && left > 0) { ctx.exitCode = 6; }
        }
        if (res.ok && ctx.has("stems-export-show-folder")) {
            dlg->showInFolder();
        }
    } else if (run) {
        std::atomic<double> prog{0};
        std::atomic<bool> cancel{false};
        RunPumping([&] { res = StemExportJob::Run(o, snap, &prog, &cancel); });
        haveResult = true;
    }
    if (auto shot = ctx.str("stems-export-shot")) {
        if (!dlg->IsShown()) dlg->Show();
        const auto t0 = std::chrono::steady_clock::now();
        WaitWhile([&] { return std::chrono::steady_clock::now() - t0 < std::chrono::milliseconds(500); }, 0);
        dlg->Raise();
        dlg->Update();
        if (!SaveDialogShot(&ctx.frame, dlg, wxString::FromUTF8(*shot))) {
            Log("error: stems-export-shot: capture failed");
            ctx.exitCode = 4;
        } else Log("stems-export-shot: saved %s", shot->c_str());
    }
    if (dlg->IsShown() || ctx.has("stems-export-layout-check")) {
        if (!dlg->IsShown()) { dlg->Show(); wxTheApp->Yield(true); }
        const std::string problems = dlg->layoutProblems();
        const wxSize cs = dlg->GetClientSize(), ws = dlg->GetSize();
        if (problems.empty()) Log("stems-export-layout: ok (dialog %dx%d, client %dx%d)", ws.x, ws.y, cs.x, cs.y);
        else Log("stems-export-layout: CUT OFF: %s", problems.c_str());
        if (!problems.empty() && ctx.has("stems-export-layout-check")) ctx.exitCode = 5;
    }
    dlg->Destroy();
    wxTheApp->Yield(true);
    if (!haveResult) return;
    if (res.canceled && ctx.has("stems-export-cancel-after")) return;   // expected; reported above
    if (!res.ok) { failStemsExport(ctx, res.error); return; }
    const int64_t a = o.end > o.start ? o.start : 0, b = o.end > o.start ? o.end : snap.length;
    const std::string spd = o.applySpeed ? wxString::Format(", speed %.3f pitch %+.2f", o.speed, o.pitch).utf8_string() : std::string();
    Log("stems-export: %d file(s), %lld frames each (range %lld..%lld, %s, %s, %s%s), %lld clipped, gain %.2f dB, %.2f s",
        int(res.files.size()), static_cast<long long>(res.framesPerFile), static_cast<long long>(a), static_cast<long long>(b),
        o.combined ? "combined" : "separate", o.applyMix ? "mixer" : "flat", FormatInfo(o.format).id, spd.c_str(),
        static_cast<long long>(res.clippedSamples), res.gainDb, res.seconds);
    for (const auto& f : res.files) Log("stems-export: wrote %s", f.c_str());
    if (auto rp = ctx.str("stems-export-report")) {
        std::string j = "{\n  \"files\": [";
        for (size_t i = 0; i < res.files.size(); ++i) j += (i ? ", " : "") + std::string("\"") + JsonEscape(res.files[i]) + "\"";
        j += wxString::Format("],\n  \"frames\": %lld,\n  \"range_start\": %lld,\n  \"range_end\": %lld,\n  \"sample_rate\": %d,\n"
                              "  \"mode\": \"%s\",\n  \"mix\": \"%s\",\n  \"format\": \"%s\",\n  \"speed\": %.6f,\n  \"pitch\": %.4f,\n"
                              "  \"speed_applied\": %s,\n  \"clipped\": %lld,\n  \"gain_db\": %.3f,\n  \"stem_offset\": %lld,\n  \"seconds\": %.3f,\n  \"stems\": [",
                              static_cast<long long>(res.framesPerFile), static_cast<long long>(a), static_cast<long long>(b),
                              snap.sampleRate, o.combined ? "combined" : "separate", o.applyMix ? "mixer" : "flat",
                              FormatInfo(o.format).id, o.speed, o.pitch, o.applySpeed ? "true" : "false",
                              static_cast<long long>(res.clippedSamples), res.gainDb, static_cast<long long>(snap.offset), res.seconds).utf8_string();
        for (size_t i = 0; i < o.stems.size(); ++i) j += (i ? ", " : "") + std::string("\"") + snap.names[size_t(o.stems[i])] + "\"";
        j += "]\n}\n";
        wxFFile jf(wxString::FromUTF8(*rp), "wb");
        if (!jf.IsOpened() || !jf.Write(j.data(), j.size())) { ctx.fail("cannot write --stems-export-report"); return; }
    }
}

void Apply(CliContext& ctx)
{
    if (auto b = ctx.str("stems-batch")) {
        auto out = ctx.str("stems-batch-out");
        if (!out) { ctx.fail("--stems-batch needs --stems-batch-out <dir>"); return; }
        RunBatch(ctx, *b, *out);
        return;
    }
    static const char* mixerFlags[] = {"stems-preset", "stem-gains", "stem-pans", "stem-mute", "stem-solo", "stems-compare",
                                       "stems-loop-text", "stems-zoom-loop", "stems-selftest"};
    bool wantMixer = false;
    for (const char* f : mixerFlags) wantMixer |= ctx.has(f);
    static const char* exportFlags[] = {"stems-export-stems", "stems-export-mode", "stems-export-mix", "stems-export-range",
                                        "stems-export-speed", "stems-export-format", "stems-export-name", "stems-export-ui", "stems-export-avoid-clip",
                                        "stems-export-report", "stems-export-set-speed", "stems-export-set-format",
                                        "stems-export-cancel-after", "stems-export-show-folder", "stems-export-layout-check",
                                        "stems-export-folder"};
    bool exportOpts = false;
    for (const char* f : exportFlags) exportOpts |= ctx.has(f);
    const bool wantShot = ctx.has("stems-export-shot");
    const bool wantExport = ctx.has("stems-export") || wantShot || exportOpts;
    const bool separate = ctx.has("stems-separate") || ctx.has("stems-force");
    const bool any = wantMixer || wantExport || separate || ctx.has("stems-wait") || ctx.has("stems-delete") ||
                     ctx.has("stems-model") || ctx.has("stems-shifts") || ctx.has("stems-cancel-after") ||
                     ctx.has("stems-device");
    if (!any) return;

    StemsPanel* panel = ctx.frame.stems();
    if (!panel) { ctx.fail("stems panel missing"); return; }
    if (!ctx.app.track()) { ctx.fail("stems flags need --load"); return; }

    if (auto m = ctx.str("stems-model")) {
        if (!sep::FindModel(*m)) { ctx.fail("unknown --stems-model " + *m + " (available: bs_roformer_sw)"); return; }
        panel->setModel(*m);
    }
    if (auto d = ctx.str("stems-device")) {
        auto dev = ParseDevice(*d);
        if (!dev) { ctx.fail("--stems-device must be auto|gpu|cpu|both"); return; }
        panel->setDevice(*dev);
    }
    if (auto s = ctx.number("stems-shifts")) {
        if (*s < 1 || *s > 4) { ctx.fail("--stems-shifts must be 1..4"); return; }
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
    if (auto lt = ctx.str("stems-loop-text")) {
        const wxString v = wxString::FromUTF8(*lt);
        if (!panel->setLoopFromText(v.BeforeFirst(','), v.AfterFirst(','))) {
            ctx.fail("--stems-loop-text: expected start,end like 0:58.25,1:04.125 (end after start, inside the song)");
            return;
        }
    }
    if (ctx.has("stems-zoom-loop")) panel->setZoomToLoop(true);
    if (ctx.has("stems-selftest")) {
        ctx.frame.selectTab(1);   // lay the Stems tab out (the self-test needs real lane geometry)
        panel->Layout();
        wxTheApp->Yield(true);
        if (!LoopSelfTest(*panel)) { ctx.fail("stems-selftest failed"); return; }
    }
    panel->mixChangedExternally();
    if (wantMixer) {
        std::string desc;
        for (int i = 0; i < mixer.stemCount(); ++i)
            desc += wxString::Format("%s%s=%.2f%s%s%s", i ? " " : "", mixer.name(i).c_str(), mixer.volume(i),
                                     mixer.pan(i) != 0.f ? wxString::Format("@pan%.2f", mixer.pan(i)) : wxString(),
                                     mixer.mute(i) ? "[M]" : "", mixer.solo(i) ? "[S]" : "").utf8_string();
        Log("stems: mix %s -> %s", desc.c_str(), mixer.playingOriginal() ? "original (bit-exact)" : "stems mix");
    }

    if (wantExport && (exportOpts || wantShot)) {
        RunExportCli(ctx, *panel, mixer);
        return;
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
