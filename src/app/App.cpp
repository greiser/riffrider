// Application entry: command-line parsing, headless automation sequence.
// Owned by: app shell. See Cli.h for the flag reference.
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Env.h"
#include "app/FileOps.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "countin/CountIn.h"
#include "countin/CountInControls.h"
#include "loop/LoopControls.h"
#include "stems/StemsPanel.h"
#include "waveform/WaveformPanel.h"
#include "app/Screenshot.h"
#include "audio/AudioDecoder.h"
#include "ui/Theme.h"

#include <wx/app.h>
#include <wx/cmdline.h>
#include <wx/image.h>
#include <wx/log.h>
#include <wx/msgout.h>
#include <wx/timer.h>

#include <algorithm>
#include <memory>

namespace rm {

static const CliModule* const kModules[] = {&kStretchCli, &kCountInCli, &kLoopCli, &kWaveformCli, &kStemsCli, &kIsolateCli, &kEditCli, &kLibraryCli, &kRtCli};

class RiffRiderApp : public wxApp {
public:
    bool OnInit() override;
    int OnRun() override
    {
        const int rc = wxApp::OnRun();
        return m_exitCode ? m_exitCode : rc;
    }
    int OnExit() override
    {
        AppContext::Get().engine().closeDevice();
        return wxApp::OnExit();
    }

private:
    void registerOptions(wxCmdLineParser& p);
    void runAutomation();
    void finish(int code);

    std::unique_ptr<wxCmdLineParser> m_cli;
    MainFrame* m_frame = nullptr;
    wxTimer m_shotTimer, m_exitTimer;
    int m_exitCode = 0;
};

void RiffRiderApp::registerOptions(wxCmdLineParser& p)
{
    p.SetSwitchChars("-");
    p.AddSwitch("h", "help", "show this help", wxCMD_LINE_OPTION_HELP);
    p.AddLongOption("load", "audio file to open", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("window", "client size WxH in pixels (e.g. 1280x720)", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("tab", "select tab: practice | stems", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("seek", "playhead position in seconds", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("play", "start playback after loading");
    p.AddLongOption("render-wav", "render through the playback path to a WAV file", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("render-seconds", "length of --render-wav output in seconds (default: to end)", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("render-float", "write --render-wav as 32-bit float WAV (no 16-bit quantization or clamping)");
    p.AddLongOption("screenshot", "save the main window client area to PNG, then exit", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("screenshot-delay", "ms to wait for layout/paint before the screenshot (default 400)", wxCMD_LINE_VAL_NUMBER);
    p.AddLongSwitch("screenshot-menubar", "the screenshot also covers the menu bar strip above the client area");
    p.AddLongSwitch("screenshot-frame", "the screenshot is the whole window (title bar, menu bar, client) as on screen");
    p.AddLongOption("window-frame", "size of the whole visible window WxH (title bar included), at the top-left of the screen", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("exit-after", "quit after N seconds", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("no-audio", "do not open an audio output device");
    p.AddLongSwitch("audio", "open the audio output device in a scripted run (--exit-after) without starting playback (real-input checks)");
    p.AddLongOption("log", "also write log lines to this file", wxCMD_LINE_VAL_STRING);
    p.AddLongOption("settings", "private settings file for this run (also RIFFRIDER_SETTINGS); the user's own settings are never read or written", wxCMD_LINE_VAL_STRING);
    p.AddLongSwitch("zoom-loop", "zoom the Practice waveform and the stem lanes to the loop (what Z does)");
    p.AddLongSwitch("settings-migration-selftest", "check the settings merge from the pre-rename name on scratch registry keys, then exit");
    p.AddLongSwitch("file-ops-selftest", "check that deleting/replacing files never logs an error (a message box), then exit");
    for (auto* m : kModules) m->registerOptions(p);
    p.AddParam("file", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
}

bool RiffRiderApp::OnInit()
{
    InitLogConsole();
    wxInitAllImageHandlers();
    SetAppName("RiffRider");
    SetVendorName("RiffRider");

    // Usage text / parse errors go to stderr, never to a message box.
    delete wxMessageOutput::Set(new wxMessageOutputStderr);
    m_cli = std::make_unique<wxCmdLineParser>(argc, argv);
    registerOptions(*m_cli);
    const int prc = m_cli->Parse(true);
    if (prc != 0) { SetErrorExitCode(prc < 0 ? 0 : 1); return false; }

    wxString v;
    if (m_cli->Found("log", &v)) SetLogFile(v.utf8_string());
    if (m_cli->Found("settings-migration-selftest")) { SetErrorExitCode(SettingsMigrationSelfTest() ? 0 : 1); return false; }
    if (m_cli->Found("file-ops-selftest")) { SetErrorExitCode(FileOpsSelfTest() ? 0 : 1); return false; }

    // Any scripted run (it exits on its own) must never block on a modal dialog.
    bool scripted = false;   // also catches a mangled command line, e.g. all options quoted as one argument
    for (int i = 1; i < argc; ++i) if (wxString(argv[i]).Contains("--exit-after")) scripted = true;
    const bool automated = scripted || m_cli->Found("screenshot") || m_cli->Found("render-wav") || m_cli->Found("exit-after");
    // Where settings live (round 8): --settings <file> or RIFFRIDER_SETTINGS = a private settings file
    // (scripted runs, tests); otherwise a scripted run gets an empty in-memory store that is never
    // written, and only an interactive start uses the user's own settings (registry / settings file).
    wxString settingsFile = AppEnv("SETTINGS");
    if (m_cli->Found("settings", &v)) settingsFile = v;
    const bool privateSettings = UsePrivateSettings(settingsFile, automated);
    // First interactive run after the rename: merge the settings from the app's old name into the new ones
    // (scripted runs leave that to the user's first real start, so they never snapshot settings early; a
    // value a scripted run already wrote under the new name does not block the merge, see app/Env.h).
    if (!automated && !privateSettings) MigrateLegacySettings();
    // Resolve the per-user data folder now (moves the pre-rename one on the first run, see app/Env.h),
    // so the move happens once at startup, never in the middle of loading a song.
    Log("cache: %s", AppContext::Get().cacheDir().c_str());
    if (automated) {
        // Never block a headless run on a modal dialog: wx log messages and
        // failed asserts go to stderr instead of message boxes.
        delete wxLog::SetActiveTarget(new wxLogStderr);
        wxSetAssertHandler([](const wxString& file, int line, const wxString& func, const wxString& cond, const wxString& msg) {
            Log("wx assert %s:%d %s: %s %s", file.utf8_str().data(), line, func.utf8_str().data(),
                cond.utf8_str().data(), msg.utf8_str().data());
        });
    }
    // Automated / timed runs never use (or overwrite) the user's saved count-in choice.
    if (automated || m_cli->Found("exit-after")) CountIn::Get().useDefaultsForAutomation();
    ui::InitAppearance(*this);   // dark, palette-matched native controls on every OS
    m_frame = new MainFrame();
    m_frame->setQuiet(automated);
    if (m_cli->Found("window", &v)) {
        auto sz = ParseSize(v.utf8_string());
        if (!sz) { Log("error: --window expects WxH, got %s", v.utf8_str().data()); SetErrorExitCode(3); return false; }
        m_frame->SetClientSize(wxSize(sz->first, sz->second));
    }
    const bool wantDevice = !m_cli->Found("no-audio") && (!automated || m_cli->Found("play") || m_cli->Found("audio"));
    if (wantDevice) AppContext::Get().engine().openDevice();

    if (automated) m_frame->Move(0, 0);
    else m_frame->Center();
    m_frame->Show();
    SetTopWindow(m_frame);
    if (m_cli->Found("window-frame", &v)) {
        auto sz = ParseSize(v.utf8_string());
        if (!sz) { Log("error: --window-frame expects WxH, got %s", v.utf8_str().data()); SetErrorExitCode(3); return false; }
        SetVisibleFrameSize(m_frame, sz->first, sz->second);
    }

    m_shotTimer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        wxString png;
        m_cli->Found("screenshot", &png);
        const bool ok = m_cli->Found("screenshot-frame") ? SaveFrameScreenshot(m_frame, png)
                                                          : SaveWindowScreenshot(m_frame, png, m_cli->Found("screenshot-menubar"));
        finish(ok ? m_exitCode : 4);
    });
    m_exitTimer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { finish(m_exitCode); });
    CallAfter([this] { runAutomation(); });
    return true;
}

void RiffRiderApp::finish(int code)
{
    m_exitCode = code;
    const auto& e = AppContext::Get().engine();
    Log("exit %d (playhead %.3f s, %s)", code, e.positionSeconds(), e.isPlaying() ? "playing" : "stopped");
    if (m_frame) m_frame->Close(true);
}

void RiffRiderApp::runAutomation()
{
    auto& app = AppContext::Get();
    auto& engine = app.engine();
    wxCmdLineParser& p = *m_cli;
    wxString v;

    wxString file;
    if (p.Found("load", &file) || (p.GetParamCount() > 0 && !(file = p.GetParam(0)).empty())) {
        if (!m_frame->loadFile(file)) { finish(2); return; }
    }

    CliContext ctx{p, *m_frame, app};
    for (auto* m : kModules) {
        m->apply(ctx);
        if (ctx.exitCode) { finish(ctx.exitCode); return; }
    }

    if (p.Found("zoom-loop")) {
        LoopControls* lc = m_frame->practice()->loopControls();
        if (!lc->hasRegion()) { Log("error: --zoom-loop needs a loop (--loop, --loop-type, --loop-bars ...)"); finish(3); return; }
        const int64_t a = lc->loopA(), b = lc->loopB(), pad = std::max<int64_t>(1, (b - a) / 25);   // 4 %, as Z
        m_frame->practice()->waveform()->setView(std::max<int64_t>(0, a - pad), b + pad);
        m_frame->stems()->setZoomToLoop(true);
        Log("zoom-loop: %.3f..%.3f s (+%.0f ms either side)", FramesToSeconds(a, engine.sampleRate()),
            FramesToSeconds(b, engine.sampleRate()), FramesToSeconds(pad, engine.sampleRate()) * 1000.0);
    }
    if (p.Found("tab", &v) && !m_frame->selectTab(v)) { Log("error: unknown tab '%s'", v.utf8_str().data()); finish(3); return; }
    if (auto s = ctx.number("seek")) {
        engine.seekSeconds(*s);
        // --count-in-preview (screenshots): show the count-in a start HERE gets (the count-in CLI ran before the seek).
        if (CountIn::Get().generator()->previewing()) {
            engine.countInFramesForStart();
            if (m_frame->countIn()) m_frame->countIn()->tick();
        }
    }
    if (ctx.exitCode) { finish(ctx.exitCode); return; }

    wxString wavPath;
    if (p.Found("render-wav", &wavPath)) {
        if (!app.track()) { Log("error: --render-wav needs --load"); finish(3); return; }
        const int sr = engine.sampleRate();
        const int64_t startPos = engine.position();
        int64_t frames;
        if (auto secs = ctx.number("render-seconds")) frames = SecondsToFrames(*secs, sr);
        else frames = int64_t(double(engine.length() - startPos) / std::max(0.05, engine.speed())) + sr / 2 +
                      engine.countInFramesForStart();
        if (ctx.exitCode) { finish(ctx.exitCode); return; }
        std::vector<float> out = engine.renderOffline(frames);
        LogCountInPlan("render-wav", true);   // the plan the render started with
        const int64_t got = int64_t(out.size() / kChannels);
        const bool ok = WriteWavFile(wavPath.utf8_string(), out.data(), got, sr, kChannels, p.Found("render-float"));
        Log("render-wav: %s %lld frames (%.2f s) from %.2f s, speed %.3f, stretcher %s -> %s",
            ok ? "wrote" : "FAILED", static_cast<long long>(got), double(got) / sr, FramesToSeconds(startPos, sr),
            engine.speed(), engine.timeStretch().name(), wavPath.utf8_str().data());
        engine.seek(startPos);
        if (!ok) { finish(5); return; }
    }

    if (p.Found("play")) engine.play();

    if (p.Found("screenshot")) {
        long delay = 400;
        p.Found("screenshot-delay", &delay);
        m_frame->Layout();
        m_frame->Raise();
        m_shotTimer.StartOnce(int(std::max(50L, delay)));
        return;
    }
    if (p.Found("render-wav")) { finish(0); return; }
    if (auto s = ctx.number("exit-after")) m_exitTimer.StartOnce(int(*s * 1000));
}

} // namespace rm

wxIMPLEMENT_APP(rm::RiffRiderApp);
