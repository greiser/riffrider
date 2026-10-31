#pragma once
// Per-song loop state persisted in the user cache:
//   <cacheDir>/loops/<songkey>.ini
// The song key is a content hash (size + first/last 256 KiB), so sections
// survive renaming or moving the file. Owned by: loop/region piece.
#include <cstdint>
#include <string>
#include <vector>

namespace rm {

struct Section {
    std::string name;
    int64_t a = 0, b = 0;   // frames
    // Made by the automatic detection and not touched since. Re-detecting replaces only these; a
    // section you saved, typed, renamed, split or resized is yours and is never replaced or cut.
    // Sections stored before this flag existed load as yours.
    bool detected = false;
};

struct SongLoopState {
    std::vector<Section> sections;
    bool analyzed = false;      // auto-detection ran once (don't re-add deleted sections)
    int downbeat = -1;          // user "bar 1 here" override (beat index mod beatsPerBar), -1 = auto
    int beatsPerBar = 0;        // user time signature override (2..7 beats per bar), 0 = detected
    int64_t loopA = 0, loopB = 0;
    bool loopOn = false;
    bool zeroCross = false;     // snap typed/dragged loop and section edges to zero crossings
    // trainer
    int countInBeats = 0;
    bool countInEveryPass = false;
    bool speedUp = false;
    int speedStart = 70, speedStep = 5, speedEvery = 2, speedTarget = 100;   // percent / passes
};

std::string SongKey(const std::string& pathUtf8);                 // "" if unreadable
std::string SongStatePath(const std::string& pathUtf8);           // "" if no key
bool LoadSongLoopState(const std::string& pathUtf8, SongLoopState& out);
bool SaveSongLoopState(const std::string& pathUtf8, const SongLoopState& st);

} // namespace rm
