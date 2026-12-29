// Application entry: command-line parsing, headless automation sequence.
// Owned by: app shell. See Cli.h for the flag reference.
#include "app/AppContext.h"
#include "app/Cli.h"
#include "app/Env.h"
#include "app/FileOps.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/Overlay.h"
#include "app/PracticePanel.h"
#include "app/Startup.h"
#include "countin/CountIn.h"
#include "countin/CountInControls.h"
#include "library/SongLibrary.h"
#include "loop/LoopControls.h"
#include "stems/StemsPanel.h"
#include "waveform/WaveformPanel.h"
#include "app/Screenshot.h"
#include "audio/AudioDecoder.h"
#include "ui/Theme.h"

#include <wx/app.h>
#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#endif
#include <typeinfo>
#include <wx/cmdline.h>
#include <wx/filename.h>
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
    // Dev (RIFFRIDER_PROFILE_STARTUP=1): every event handler that takes over 15 ms, every gap over 40 ms between events\n    // (a CallAfter or a blocking call) and each module's flags are logged with their time.
    void CallEventHandler(wxEvtHandler* handler, wxEventFunctor& functor, wxEvent& event) const override
    {
        static const bool profile = !AppEnv("PROFILE_STARTUP").empty();
        if (!profile) return wxApp::CallEventHandler(handler, functor, event);
        const double t0 = overlay::MsSinceLaunch();
        wxApp::CallEventHandler(handler, functor, event);
        const double dt = overlay::MsSinceLaunch() - t0;
        if (dt > 15) {
            wxObject* o = event.GetEventObject();
            Log("profile: %.0f ms in event type %d on %s (from %.0f ms)", dt, int(event.GetEventType()),
                o ? typeid(*o).name() : handler->GetClassInfo() ? static_cast<const char*>(wxString(handler->GetClassInfo()->GetClassName()).utf8_str()) : "?", t0);
        }
    }
    int FilterEvent(wxEvent& event) override
    {
        static const bool profile = !AppEnv("PROFILE_STARTUP").empty();
        if (profile) {
            static double last = 0;
            const double now = overlay::MsSinceLaunch();
            if (last > 0 && now - last > 40) Log("profile: %.0f ms without an event before type %d (at %.0f ms)", now - last, int(event.GetEventType()), now);
            last = now;
        }
        return wxApp::FilterEvent(event);
    }
    int OnRun() override
    {
        const int rc = wxApp::OnRun();
        return m_exitCode ? m_exitCode : rc;
    }
    int OnExit() override
    {
        AppContext::Get().engine().closeDevice();
        overlay::Shutdown();
        return wxApp::OnExit();
    }

private:
    void registerOptions(wxCmdLineParser& p);
    // fromStartup: the song is already open (the startup sequence opened it) and the screenshot / exit timers
    // start once the window is on screen (afterShown). False: the run ended (an exit code is set).
    bool runAutomation(bool fromStartup = false);
    void afterShown();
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
    p.AddLongOption("mute", "mute an output channel: left | right | both (what Mute L / Mute R do)", wxCMD_LINE_VAL_STRING);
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
    p.AddLongSwitch("startup", "start as an interactive launch does: splash, the song open last time reopened, the window shown only "
                               "when its layout is final (for scripted runs; --exit-after then counts from the window on screen)");
    p.AddLongSwitch("no-splash", "start without the splash window (the main window still appears only when its layout is final)");
    p.AddLongOption("startup-report", "JSON: startup times, what was waited for / deferred, in-place indicator areas, layout changes "
                                      "after the window was shown, song list rows (screen rects), switch statistics; rewritten every 250 ms",
                    wxCMD_LINE_VAL_STRING);
    for (auto* m : kModules) m->registerOptions(p);
    p.AddParam("file", wxCMD_LINE_VAL_STRING, wxCMD_LINE_PARAM_OPTIONAL);
}

bool RiffRiderApp::OnInit()
{
#ifdef _WIN32
    // DLLs named without a path (ONNX Runtime is loaded on first use, and it loads DirectML) come from the app's
    // folder or the system folder only: never from the current folder or PATH, where a file beside a song
    // could take their place. Before anything else can load a library.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);
#endif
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
    // Round 13: an interactive start (or a scripted one with --startup) shows the splash at once and the main window
    // only when its layout is final (app/Startup.h). Other scripted runs are as before.
    const bool startupRun = !automated || m_cli->Found("startup");
    if (startupRun) overlay::BoostThread(true);   // until the window is on screen (Startup.cpp lowers it again)
    if (startupRun && !m_cli->Found("no-splash")) overlay::StartSplash("Starting RiffRider" + wxString::FromUTF8("\xE2\x80\xA6"));
    if (startupRun) CaptureStartupLog(true);   // no message box before the window is up: errors become a notice
    static const bool profile = !AppEnv("PROFILE_STARTUP").empty();   // dev: where the start spends its time
    auto mark = [](const char* what) { if (profile) Log("profile: %s at %.0f ms", what, overlay::MsSinceLaunch()); };
    mark("splash started");
    // Where settings live (round 8): --settings <file> or RIFFRIDER_SETTINGS = a private settings file
    // (scripted runs, tests); otherwise a scripted run gets an empty in-memory store that is never
    // written, and only an interactive start uses the user's own settings (registry / settings file).
    wxString settingsFile = AppEnv("SETTINGS");
    if (m_cli->Found("settings", &v)) settingsFile = v;
    const bool privateSettings = UsePrivateSettings(settingsFile, automated);
    std::vector<wxString> settingsNotices = startupRun ? StartupLogMessages() : std::vector<wxString>{};
    if (startupRun && privateSettings) {   // round 13: a damaged settings file (the store reads what it can, silently)
        const wxString problem = CheckSettingsFile(SettingsLocation());
        if (!problem.empty()) settingsNotices.insert(settingsNotices.begin(), problem);
    }
    // Round 13: the song to reopen (or the one on the command line) decodes while the window is being built.
    std::shared_ptr<PreDecode> pre;
    if (startupRun) {
        wxString f;
        std::string song;
        if (m_cli->Found("load", &f) || (m_cli->GetParamCount() > 0 && !(f = m_cli->GetParam(0)).empty())) {
            wxFileName fn(f);
            fn.MakeAbsolute();
            fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
            song = fn.GetFullPath().utf8_string();
        } else {
            song = SongLibrary::StartupSongFromSettings();
        }
        pre = StartPreDecode(song);
    }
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
        if (startupRun) CaptureStartupLog(false);   // (its capture ends here: stderr from now on)
        delete wxLog::SetActiveTarget(new wxLogStderr);
        wxSetAssertHandler([](const wxString& file, int line, const wxString& func, const wxString& cond, const wxString& msg) {
            Log("wx assert %s:%d %s: %s %s", file.utf8_str().data(), line, func.utf8_str().data(),
                cond.utf8_str().data(), msg.utf8_str().data());
        });
    }
    // Automated / timed runs never use (or overwrite) the user's saved count-in choice.
    if (automated || m_cli->Found("exit-after")) CountIn::Get().useDefaultsForAutomation();
    mark("settings read, song decoding");
    ui::InitAppearance(*this);   // dark, palette-matched native controls on every OS
    mark("appearance");
    m_frame = new MainFrame();
    mark("main window built");
    m_frame->setQuiet(automated);
    // Round 13: the song-switch curtain belongs to an interactive start (and --startup runs, which start as one); other
    // scripted runs switch songs as before, with no curtain.
    if (!startupRun && m_frame->library()) m_frame->library()->setCurtain(false);
    wxSize clientSize(-1, -1);
    if (m_cli->Found("window", &v)) {
        auto sz = ParseSize(v.utf8_string());
        if (!sz) { Log("error: --window expects WxH, got %s", v.utf8_str().data()); SetErrorExitCode(3); overlay::CloseSplash(); return false; }
        clientSize = wxSize(sz->first, sz->second);
        if (!startupRun) m_frame->SetClientSize(clientSize);
    }
    // The modules' flags (and --seek, --tab, --play ...) of a --startup run run before the window is shown, as in any
    // scripted run; a start with none of them skips that step (the loop module would wait for the beat analysis there).
    static const char* const kStartupFlags[] = {"settings", "startup", "no-splash", "startup-report", "log", "exit-after",
                                                 "window", "window-frame", "no-audio", "audio", "load"};
    bool moduleFlags = false;
    for (int i = 1; i < argc; ++i) {
        const wxString a(argv[i]);
        if (!a.StartsWith("--")) continue;
        const wxString name = a.Mid(2).BeforeFirst('=');
        if (std::none_of(std::begin(kStartupFlags), std::end(kStartupFlags), [&](const char* k) { return name == k; })) moduleFlags = true;
    }
    const bool wantDevice = !m_cli->Found("no-audio") && (!automated || m_cli->Found("play") || m_cli->Found("audio"));
    // Round 13: a start (interactive, or --startup without module flags) opens the audio device once the window is on
    // screen (~100-400 ms of the start that nothing on screen needs; nothing can play before the window is there).
    const bool deviceLater = startupRun && !moduleFlags;
    if (wantDevice && !deviceLater) AppContext::Get().engine().openDevice();
    mark("audio device");

    m_shotTimer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        wxString png;
        m_cli->Found("screenshot", &png);
        const bool ok = m_cli->Found("screenshot-frame") ? SaveFrameScreenshot(m_frame, png)
                                                          : SaveWindowScreenshot(m_frame, png, m_cli->Found("screenshot-menubar"));
        finish(ok ? m_exitCode : 4);
    });
    m_exitTimer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { finish(m_exitCode); });

    if (startupRun) {
        StartupOptions o;
        o.splash = !m_cli->Found("no-splash");
        o.scripted = automated;
        o.clientSize = clientSize;
        if (m_cli->Found("window-frame", &v)) {
            auto sz = ParseSize(v.utf8_string());
            if (!sz) { Log("error: --window-frame expects WxH, got %s", v.utf8_str().data()); SetErrorExitCode(3); overlay::CloseSplash(); return false; }
            o.frameSize = wxSize(sz->first, sz->second);
        }
        wxString file;
        if (m_cli->Found("load", &file) || (m_cli->GetParamCount() > 0 && !(file = m_cli->GetParam(0)).empty())) o.file = file;
        m_cli->Found("startup-report", &o.reportPath);
        o.notices = settingsNotices;
        o.pre = pre;
        if (moduleFlags) o.afterSong = [this] { return runAutomation(true); };
        o.onShown = [this, openLater = wantDevice && deviceLater] {
            if (openLater) CallAfter([] { AppContext::Get().engine().openDevice(); });
            afterShown();
        };
        SetTopWindow(m_frame);
        BeginStartup(m_frame, std::move(o));
        return true;
    }

    if (automated) m_frame->Move(0, 0);
    else m_frame->Center();
    m_frame->Show();
    SetTopWindow(m_frame);
    if (m_cli->Found("window-frame", &v)) {
        auto sz = ParseSize(v.utf8_string());
        if (!sz) { Log("error: --window-frame expects WxH, got %s", v.utf8_str().data()); SetErrorExitCode(3); return false; }
        SetVisibleFrameSize(m_frame, sz->first, sz->second);
    }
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

bool RiffRiderApp::runAutomation(bool fromStartup)
{
    auto& app = AppContext::Get();
    auto& engine = app.engine();
    wxCmdLineParser& p = *m_cli;
    wxString v;

    wxString file;
    if (!fromStartup && (p.Found("load", &file) || (p.GetParamCount() > 0 && !(file = p.GetParam(0)).empty()))) {
        if (!m_frame->loadFile(file)) { finish(2); return false; }
    }

    CliContext ctx{p, *m_frame, app};
    static const bool profile = !AppEnv("PROFILE_STARTUP").empty();
    for (size_t k = 0; k < std::size(kModules); ++k) {
        const CliModule* m = kModules[k];
        const double t0 = overlay::MsSinceLaunch();
        m->apply(ctx);
        if (profile) Log("profile: module flags %zu: %.0f ms", k, overlay::MsSinceLaunch() - t0);
        if (ctx.exitCode) { finish(ctx.exitCode); return false; }
    }

    if (p.Found("zoom-loop")) {
        LoopControls* lc = m_frame->practice()->loopControls();
        if (!lc->hasRegion()) { Log("error: --zoom-loop needs a loop (--loop, --loop-type, --loop-bars ...)"); finish(3); return false; }
        const int64_t a = lc->loopA(), b = lc->loopB(), pad = std::max<int64_t>(1, (b - a) / 25);   // 4 %, as Z
        m_frame->practice()->waveform()->setView(std::max<int64_t>(0, a - pad), b + pad);
        m_frame->stems()->setZoomToLoop(true);
        Log("zoom-loop: %.3f..%.3f s (+%.0f ms either side)", FramesToSeconds(a, engine.sampleRate()),
            FramesToSeconds(b, engine.sampleRate()), FramesToSeconds(pad, engine.sampleRate()) * 1000.0);
    }
    if (p.Found("tab", &v) && !m_frame->selectTab(v)) { Log("error: unknown tab '%s'", v.utf8_str().data()); finish(3); return false; }
    if (auto s = ctx.number("seek")) {
        engine.seekSeconds(*s);
        // --count-in-preview (screenshots): show the count-in a start HERE gets (the count-in CLI ran before the seek).
        if (CountIn::Get().generator()->previewing()) {
            engine.countInFramesForStart();
            if (m_frame->countIn()) m_frame->countIn()->tick();
        }
    }
    if (p.Found("mute", &v)) {
        if (v != "left" && v != "right" && v != "both") { Log("error: --mute takes left, right or both"); finish(3); return false; }
        engine.setChannelMute(v != "right", v != "left");
        if (m_frame->practice() && m_frame->practice()->waveform()) m_frame->practice()->waveform()->syncChannelMute();
        Log("mute: %s", v.utf8_str().data());
    }
    if (ctx.exitCode) { finish(ctx.exitCode); return false; }

    wxString wavPath;
    if (p.Found("render-wav", &wavPath)) {
        if (!app.track()) { Log("error: --render-wav needs --load"); finish(3); return false; }
        const int sr = engine.sampleRate();
        const int64_t startPos = engine.position();
        int64_t frames;
        if (auto secs = ctx.number("render-seconds")) frames = SecondsToFrames(*secs, sr);
        else frames = int64_t(double(engine.length() - startPos) / std::max(0.05, engine.speed())) + sr / 2 +
                      engine.countInFramesForStart();
        if (ctx.exitCode) { finish(ctx.exitCode); return false; }
        std::vector<float> out = engine.renderOffline(frames);
        LogCountInPlan("render-wav", true);   // the plan the render started with
        const int64_t got = int64_t(out.size() / kChannels);
        const bool ok = WriteWavFile(wavPath.utf8_string(), out.data(), got, sr, kChannels, p.Found("render-float"));
        Log("render-wav: %s %lld frames (%.2f s) from %.2f s, speed %.3f, stretcher %s -> %s",
            ok ? "wrote" : "FAILED", static_cast<long long>(got), double(got) / sr, FramesToSeconds(startPos, sr),
            engine.speed(), engine.timeStretch().name(), wavPath.utf8_str().data());
        engine.seek(startPos);
        if (!ok) { finish(5); return false; }
    }

    if (p.Found("play")) engine.play();
    if (p.Found("render-wav")) { finish(0); return false; }
    if (!fromStartup) afterShown();
    return true;
}

// The window is on screen (at once for a scripted run, when the startup sequence shows it otherwise): the screenshot
// or the exit timer.
void RiffRiderApp::afterShown()
{
    wxCmdLineParser& p = *m_cli;
    if (p.Found("screenshot")) {
        long delay = 400;
        p.Found("screenshot-delay", &delay);
        m_frame->Layout();
        m_frame->Raise();
        m_shotTimer.StartOnce(int(std::max(50L, delay)));
        return;
    }
    wxString v;
    double s = 0;
    if (p.Found("exit-after", &v) && v.ToCDouble(&s)) m_exitTimer.StartOnce(std::max(1, int(s * 1000)));
}

} // namespace rm

wxIMPLEMENT_APP(rm::RiffRiderApp);
