#pragma once
// Command-line automation (headless evaluation). Owned by: app shell.
//
// Shell flags (handled in App.cpp):
//   [file]                  positional: same as --load
//   --load <file>           decode + show a file
//   --window <W>x<H>        main window client size in pixels
//   --tab practice|stems    select a tab
//   --seek <sec>            move the playhead
//   --play                  start playback (interactive runs)
//   --render-wav <out.wav>  render through the real playback path (after all
//                           module flags) and write a 16-bit WAV
//   --render-seconds <sec>  output length for --render-wav (default: to end)
//   --screenshot <png>      after layout, save the main window client area, exit
//   --screenshot-delay <ms> settle time before the screenshot (default 400)
//   --exit-after <sec>      quit after N seconds (interactive smoke tests)
//   --no-audio              don't open an audio device
//   --log <file>            also write log lines to a file
//   --settings-migration-selftest  check the settings merge from the pre-rename name (scratch keys), exit
//
// Module flags: each module owns a CliModule (declared below, defined in the
// module's own *Cli.cpp) that registers and applies its own options. The
// shell applies them after --load in this order: stretch, countin, loop, waveform, stems, isolate, edit, rt.
#include <optional>
#include <string>
#include <utility>

class wxCmdLineParser;
class wxString;

namespace rm {

class MainFrame;
class AppContext;

struct CliContext {
    const wxCmdLineParser& parser;
    MainFrame& frame;
    AppContext& app;
    int exitCode = 0;                     // set non-zero (via fail) to abort the run

    bool has(const char* name) const;
    std::optional<std::string> str(const char* name) const;     // UTF-8
    std::optional<double> number(const char* name) const;
    void fail(const std::string& msg);    // logs "error: msg" and sets exitCode = 3
};

struct CliModule {
    const char* name;
    void (*registerOptions)(wxCmdLineParser& parser);
    void (*apply)(CliContext& ctx);       // called after --load succeeded (or with no --load)
};

extern const CliModule kStretchCli;       // src/stretch/StretchCli.cpp
extern const CliModule kCountInCli;       // src/countin/CountInCli.cpp
extern const CliModule kLoopCli;          // src/loop/LoopCli.cpp
extern const CliModule kWaveformCli;      // src/waveform/WaveformCli.cpp
extern const CliModule kStemsCli;         // src/stems/StemsCli.cpp
extern const CliModule kIsolateCli;       // src/isolate/IsolateCli.cpp (after stems: "Use the guitar stem" needs them)
extern const CliModule kEditCli;          // src/edit/EditCli.cpp (after stems: edits follow --sections, --stems-wait ...)
extern const CliModule kLibraryCli;       // src/library/LibraryCli.cpp (round 8: several songs, after the per-song flags)
extern const CliModule kRtCli;            // src/rt/RtCli.cpp (applied last: benchmarks whatever the other flags set up)

// Helpers for module parsers.
// "A:B" (seconds, decimals allowed) -> {A, B}; nullopt if malformed or B <= A.
std::optional<std::pair<double, double>> ParseSecondsRange(const std::string& s);
// "WxH" -> {W, H}
std::optional<std::pair<int, int>> ParseSize(const std::string& s);

} // namespace rm
