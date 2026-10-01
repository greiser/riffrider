#pragma once
// CPU rasterizer for waveform lanes. Owned by: waveform piece.
//
// Every pixel column gets two vertical spans with sub-pixel (float) ends:
//   outer: peak min..max       (or, at sample level, centre..signal fill)
//   inner: RMS -r..+r          (or, at sample level, the signal line itself)
// Rows are then filled left-to-right with fractional coverage at span ends,
// which gives anti-aliased edges at a cost of a few ms for a full-HD view and
// keeps memory access row-major. Colour per column comes from the band
// energies (spectral style) or a fixed palette (classic style).
#include "waveform/WaveformPeaks.h"

#include <wx/bitmap.h>

#include <cstdint>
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
    WaveStyle style = WaveStyle::Spectral;
    std::vector<WaveLane> lanes;
    std::vector<uint8_t> gridColumns;   // width entries: 1 = major grid line, 2 = minor
    std::vector<uint8_t> tint;          // width entries (lanes only): bit0 outside active loop (dim), bit1 outside inactive loop (light dim), bit2 selection
    bool overview = false;        // dimmer palette, no dB lines
};

struct WaveRasterStats {
    double summarizeMs = 0, fillMs = 0;
    bool lineMode = false;
};

// Renders into `out` (recreated when its size differs). Returns timing.
WaveRasterStats RasterizeWave(const WaveRasterParams& p, wxBitmap& out);

// Palette shared with the panel (overlays, text).
namespace wavecolors {
extern const wxColour kBg, kLaneBg, kPanel, kRulerBg, kText, kTextDim, kGridMajor, kCenter, kPlayhead, kLoop, kAccent;
}

} // namespace rm
