#pragma once
// CPU rasterizer for waveform lanes. Owned by: waveform piece.
//
// Every pixel column gets two vertical spans with sub-pixel (float) ends:
//   outer: peak min..max       (or, at sample level, centre..signal fill)
//   inner: RMS -r..+r          (or, at sample level, the signal line itself)
// Rows are then filled left-to-right with fractional coverage at span ends,
// which gives anti-aliased edges at a cost of a few ms for a full-HD view and
// keeps memory access row-major. Colours are flat: one saturated peak colour
// on a near-black lane and a lighter RMS core (classic, the default); the
// spectral style ("Band tint") only blends ~30 % of a band-balance hue into it.
// From ~8 samples/px up every column is the same crisp, opaque per-pixel
// min/max band (each column also covers the next column's first sample, so
// the band is continuous) with an opaque RMS core (measured over >= 96 frames
// at deep zooms so it stays smooth). No translucent envelope: at ~1 s on screen
// (35-40 spp) pick attacks read as hard, solid edges. Below ~3 spp the core
// fades out and a brighter trace takes over; below 1.5 spp it is line mode.
// RunWaveRasterSelfTest() (part of --wave-selftest) checks exactly that.
#include "waveform/WaveformPeaks.h"

#include <wx/bitmap.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace rm {

enum class WaveStyle { Spectral, Classic };

struct WaveLane {
    int top = 0, height = 0;   // in bitmap pixels
    int channel = 0;           // 0 = L, 1 = R, -1 = both (mono fold of min/max)
};

struct WaveRasterParams {
    const WaveformPeaks* peaks = nullptr;
    int width = 0, height = 0;
    double viewStart = 0;         // frame at x = 0 (fractional)
    double framesPerPixel = 1;
    double vzoom = 1;             // vertical (amplitude) zoom
    WaveStyle style = WaveStyle::Classic;
    std::vector<WaveLane> lanes;
    std::vector<uint8_t> gridColumns;   // width entries: 1 = major grid line, 2 = minor
    std::vector<uint8_t> tint;          // width entries (lanes only): bit0 outside active loop (dim), bit1 outside inactive loop (light dim), bit2 selection
    bool overview = false;        // dimmer palette, no dB lines
    wxColour peak;                // peak colour; invalid = the default cyan (the Practice tab uses the guitar stem colour)
};

struct WaveRasterStats {
    double summarizeMs = 0, fillMs = 0;
    bool lineMode = false;
};

// Renders into `out` (recreated when its size differs). Returns timing.
WaveRasterStats RasterizeWave(const WaveRasterParams& p, wxBitmap& out);

// Raster self-test on synthetic plucked notes at ~1 s visible (37 samples/px):
// solid per-pixel min/max band, opaque RMS core, nothing painted outside the
// band, continuous from column to column, drawn up to the right edge.
// Appends PASS/FAIL lines; clears allPassed on failure.
std::vector<std::string> RunWaveRasterSelfTest(bool& allPassed);

// Runs fn(i) for i in [0, n) on the shared waveform worker pool + the caller
// and blocks until all are done. UI thread only (one job at a time).
void ParallelFor(int n, const std::function<void(int)>& fn);

class Spectrogram;

// Spectral display raster: log-frequency rows (fHi at the top), heat-map colours.
struct SpecRasterParams {
    const Spectrogram* spec = nullptr;
    const std::vector<uint8_t>* columns = nullptr;   // width * spec->bins() bytes (empty: not ready)
    int width = 0, height = 0;
    double fLo = 40, fHi = 12000;
    double loDb = -96, hiDb = -12;   // colour map range
    std::vector<uint8_t> gridColumns; // as WaveRasterParams
    std::vector<uint8_t> tint;        // as WaveRasterParams
    std::vector<double> guideFreqs;   // faint horizontal lines (e.g. the E strings)
};

WaveRasterStats RasterizeSpectrum(const SpecRasterParams& p, wxBitmap& out);

// Palette shared with the panel (overlays, text).
namespace wavecolors {
extern const wxColour kBg, kLaneBg, kPanel, kRulerBg, kText, kTextDim, kGridMajor, kCenter, kPlayhead, kLoop, kAccent;
}

} // namespace rm
