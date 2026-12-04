#pragma once
// RiffRider visual system: one dark palette, type scale and spacing used by
// every module's custom-drawn UI, plus the per-OS "native dark" setup.
// Owned by: polish piece.
//
// The palette is constexpr RGB (no static-init order issues), so module-local
// color constants in other translation units can be defined from it:
//     const wxColour kBg = ui::C(ui::pal::bg1);
#include <wx/colour.h>
#include <wx/font.h>
#include <wx/gdicmn.h>

class wxApp;
class wxDC;
class wxGraphicsContext;
class wxTopLevelWindow;
class wxWindow;

namespace rm::ui {

struct Rgb {
    unsigned char r, g, b;
};

namespace pal {
// Surfaces, darkest to lightest.
inline constexpr Rgb bg0{11, 12, 15};       // window ground, behind everything
inline constexpr Rgb bg1{18, 20, 25};       // panels (top bar, transport, side panel)
inline constexpr Rgb bg2{26, 29, 35};       // cards, list rows, channel strips
inline constexpr Rgb bg3{36, 40, 48};       // controls at rest
inline constexpr Rgb bg4{48, 53, 63};       // controls hovered
inline constexpr Rgb line{38, 42, 51};      // hairlines / separators
inline constexpr Rgb lineStrong{58, 63, 75};
// Text.
inline constexpr Rgb text{236, 238, 243};
inline constexpr Rgb text2{162, 168, 181};
inline constexpr Rgb text3{104, 110, 124};
// Semantic.
inline constexpr Rgb accent{40, 206, 204};      // primary action, active state (teal-cyan)
inline constexpr Rgb accentHi{94, 230, 226};
inline constexpr Rgb onAccent{6, 22, 24};       // text/icons on accent fill
inline constexpr Rgb loop{255, 184, 64};        // A-B loop (amber, everywhere)
inline constexpr Rgb playhead{255, 92, 88};
inline constexpr Rgb danger{239, 83, 80};
inline constexpr Rgb solo{255, 202, 40};
} // namespace pal

inline wxColour C(Rgb c, int alpha = 255)
{
    return wxColour(c.r, c.g, c.b, static_cast<unsigned char>(alpha));
}
wxColour Mix(const wxColour& a, const wxColour& b, double t);   // t=0 -> a, 1 -> b

// Type scale (points). The UI face is Segoe UI Variable / Segoe UI on Windows,
// the system font on macOS (SF Pro) and GTK.
enum class Type { Caption, Small, Body, BodyStrong, Title, Display, Clock };
wxFont Font(Type t);
wxFont FontPt(double pt, wxFontWeight w = wxFONTWEIGHT_NORMAL);

// Spacing scale in DIPs (use with FromDIP).
namespace sp {
inline constexpr int xs = 4, s = 8, m = 12, l = 16, xl = 24;
}

// App-wide: dark appearance on every OS (wx 3.3 SetAppearance + MSW dark mode
// with our palette for native controls/menus). Call once before creating windows.
void InitAppearance(wxApp& app);
// Per top-level window: dark caption tinted to the palette (Windows 11), no-op elsewhere.
void StyleTopLevel(wxTopLevelWindow* w);
// Give a container (and its native children: static texts, check boxes...) the
// palette's background/foreground.
void StylePanel(wxWindow* w, Rgb bg = pal::bg1);

// How long a tool tip stays up (InitAppearance sets it for every tip in the app).
inline constexpr int kTipShowMs = 3000;
// Set a window's tool tip only when the text differs: on Windows, setting it again (even to the same text) blanks the
// shown tip and draws it anew, which blinks. An empty text removes the tip.
void SetTip(wxWindow* w, const wxString& tip);

// Graphics context for custom painting: Direct2D/DirectWrite on Windows (crisp,
// properly kerned text), the platform default elsewhere. Caller owns the result.
wxGraphicsContext* CreateGc(wxDC& dc);
// Size of `text` as CreateGc() contexts draw it (use for layout of custom-drawn text).
wxSize TextExtent(const wxFont& font, const wxString& text);

// Drawing helpers on a wxGraphicsContext.
void FillRoundRect(wxGraphicsContext* gc, const wxRect& r, double radius, const wxColour& fill,
                   const wxColour& border = wxNullColour, double borderWidth = 1.0);
// Text centered in r (single line).
void DrawTextCentered(wxGraphicsContext* gc, const wxString& s, const wxRect& r);

} // namespace rm::ui
