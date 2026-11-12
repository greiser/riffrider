#pragma once
// Vector icon set (24-unit grid, 2-unit round strokes, in the spirit of Lucide),
// drawn with wxGraphicsContext so it stays crisp at any DPI. Owned by: polish piece.
#include <wx/colour.h>
#include <wx/geometry.h>

class wxGraphicsContext;

namespace rm::ui {

enum class Icon {
    None,
    Play, Pause, Stop, SkipBack, SkipForward, Back, Forward,
    Loop, Folder, Plus, Minus, ChevronDown, Reset,
    Gauge, TuningFork, Magnet, Sliders, Wave, Note, Mic, Drum, Guitar, Piano, Sparkle,
    Keyboard, Trash, Wand, Flag, Bookmark, More, Upload, Check, Close, Metronome, Help, Headphones,
    PanelLeft, PanelRight,   // round 8: the song list / the right column (a window with a side pane)
};

// Draws `icon` fitted into the square box (x, y, size).
void DrawIcon(wxGraphicsContext* gc, Icon icon, double x, double y, double size, const wxColour& color);

} // namespace rm::ui
