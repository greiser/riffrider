#pragma once
// Round 13 ("focus-any"): the Focus map. A neutral picture of where the loop's sound energy is, by frequency (across, log,
// 20 Hz - 20 kHz) and stereo position (down: left at the top). Nothing on it is a guess: every cell is the measured energy
// of the audio the box listens through (the mix, or the separated part the player chose), over the loop (else the
// selection, else the whole song). Owned by: isolate piece.
//
// Built on one worker thread (EnergyMapBuilder); a newer request cancels the one running.
#include "audio/AudioTypes.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace rm::isolate {

inline constexpr double kMapLoHz = 20.0, kMapHiHz = 20000.0;   // the map spans the whole audible range
inline constexpr int kMapCols = 240;                            // 24 per octave (a quarter tone)
inline constexpr int kMapRows = 41;                             // stereo positions, L (row 0) .. R (row 40)

struct EnergyMap {
    int cols = kMapCols, rows = kMapRows;
    std::vector<float> db;       // rows x cols (row-major), power in dB relative to the loudest cell (0 dB)
    std::vector<float> colDb;    // per column (all rows), dB relative to the loudest column
    int64_t a = 0, b = 0;        // the source frames it covers
    std::string source;          // "mix" or the part's name
    std::string range;           // "loop", "selection", "song"
    bool done = false;
    double seconds = 0;          // build time
    const void* audio = nullptr; // the audio it was built from (identity only)
    // cell geometry
    static double ColHz(double col);              // frequency at a (fractional) column position (0 = kMapLoHz, cols = kMapHiHz)
    static double ColOf(double hz);               // inverse
    static double RowPan(double row);             // stereo position at a (fractional) row edge (0 = -1, rows = +1)
    static double RowOf(double pan);
    float at(int row, int col) const { return db[size_t(row) * size_t(cols) + size_t(col)]; }
    // the cell value (dB) at hz / pan, nearest cell
    float atHzPan(double hz, double pan) const;
};

struct EnergyRequest {
    AudioDataPtr audio;          // what to measure (the mix, or a part's stem)
    std::vector<AudioDataPtr> more;   // round 15 iteration 2: further parts, summed with `audio` as they are read
    int64_t offset = 0;          // audio frame = song frame - offset
    int64_t a = 0, b = 0;        // song frames
    std::string source, range;
    bool same(const EnergyRequest& o) const { return audio == o.audio && more == o.more && offset == o.offset && a == o.a && b == o.b && source == o.source; }
};

// Builds the map synchronously (cancel: stop early, returns false).
bool BuildEnergyMap(const EnergyRequest& r, EnergyMap& out, const std::atomic<bool>* cancel = nullptr);

class EnergyMapBuilder {
public:
    EnergyMapBuilder() = default;
    ~EnergyMapBuilder();
    EnergyMapBuilder(const EnergyMapBuilder&) = delete;
    EnergyMapBuilder& operator=(const EnergyMapBuilder&) = delete;
    void request(const EnergyRequest& r);              // no-op when it is the request already built or running
    std::shared_ptr<const EnergyMap> latest() const;   // the newest finished map (null = none yet)
    uint64_t serial() const { return m_serial.load(); }
    bool busy() const;
    std::shared_ptr<const EnergyMap> buildNow(const EnergyRequest& r);   // blocking (automation)
private:
    void run();
    mutable std::mutex m_mutex;
    std::condition_variable m_cv;
    std::thread m_thread;
    bool m_quit = false, m_have = false, m_running = false;
    EnergyRequest m_want, m_run, m_last;
    bool m_haveLast = false;
    std::shared_ptr<const EnergyMap> m_latest;
    std::atomic<bool> m_cancel{false};
    std::atomic<uint64_t> m_serial{0};
};

} // namespace rm::isolate
