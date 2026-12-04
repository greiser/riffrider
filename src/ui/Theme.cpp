#include "ui/Theme.h"

#include <unordered_map>
#include <wx/app.h>
#include <wx/checkbox.h>
#include <wx/fontenum.h>
#include <wx/brush.h>
#include <wx/graphics.h>
#include <wx/pen.h>
#include <wx/settings.h>
#include <wx/stattext.h>
#include <wx/toplevel.h>
#include <wx/tooltip.h>
#include <wx/window.h>

#ifdef __WXMSW__
#include <wx/msw/darkmode.h>
#include <windows.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#endif

#include <wx/dcmemory.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace rm::ui {

wxColour Mix(const wxColour& a, const wxColour& b, double t)
{
    t = std::clamp(t, 0.0, 1.0);
    auto ch = [t](int x, int y) { return static_cast<unsigned char>(x + (y - x) * t + 0.5); };
    return wxColour(ch(a.Red(), b.Red()), ch(a.Green(), b.Green()), ch(a.Blue(), b.Blue()), ch(a.Alpha(), b.Alpha()));
}

namespace {

const wxString& UiFace()
{
    static const wxString face = [] {
#ifdef __WXMSW__
        for (const char* f : {"Segoe UI Variable Text", "Segoe UI"})
            if (wxFontEnumerator::IsValidFacename(f)) return wxString(f);
#endif
        return wxSystemSettings::GetFont(wxSYS_DEFAULT_GUI_FONT).GetFaceName();
    }();
    return face;
}

#ifdef __WXMSW__
// Native controls (spin boxes, choices, menus, scrollbars, tooltips) in our palette.
class DarkSettings : public wxDarkModeSettings {
public:
    wxColour GetColour(wxSystemColour index) override
    {
        switch (index) {
        case wxSYS_COLOUR_WINDOW:
        case wxSYS_COLOUR_LISTBOX:
        case wxSYS_COLOUR_BTNFACE:
        case wxSYS_COLOUR_MENU:
        case wxSYS_COLOUR_MENUBAR:
        case wxSYS_COLOUR_APPWORKSPACE:
        case wxSYS_COLOUR_INFOBK:
            return C(index == wxSYS_COLOUR_WINDOW || index == wxSYS_COLOUR_LISTBOX ? pal::bg2 : pal::bg1);
        case wxSYS_COLOUR_WINDOWTEXT:
        case wxSYS_COLOUR_BTNTEXT:
        case wxSYS_COLOUR_MENUTEXT:
        case wxSYS_COLOUR_LISTBOXTEXT:
        case wxSYS_COLOUR_INFOTEXT:
        case wxSYS_COLOUR_CAPTIONTEXT:
            return C(pal::text);
        case wxSYS_COLOUR_GRAYTEXT:
            return C(pal::text3);
        case wxSYS_COLOUR_HIGHLIGHT:
        case wxSYS_COLOUR_MENUHILIGHT:
        case wxSYS_COLOUR_LISTBOXHIGHLIGHT:
            return Mix(C(pal::bg2), C(pal::accent), 0.35);
        case wxSYS_COLOUR_HIGHLIGHTTEXT:
        case wxSYS_COLOUR_LISTBOXHIGHLIGHTTEXT:
            return C(pal::text);
        case wxSYS_COLOUR_BTNSHADOW:
        case wxSYS_COLOUR_3DDKSHADOW:
        case wxSYS_COLOUR_ACTIVEBORDER:
        case wxSYS_COLOUR_INACTIVEBORDER:
        case wxSYS_COLOUR_WINDOWFRAME:
            return C(pal::lineStrong);
        case wxSYS_COLOUR_BTNHIGHLIGHT:
        case wxSYS_COLOUR_3DLIGHT:
            return C(pal::bg4);
        case wxSYS_COLOUR_HOTLIGHT:
            return C(pal::accentHi);
        default:
            return wxDarkModeSettings::GetColour(index);
        }
    }
    wxColour GetMenuColour(wxMenuColour which) override
    {
        switch (which) {
        case wxMenuColour::StandardFg: return C(pal::text);
        case wxMenuColour::StandardBg: return C(pal::bg1);
        case wxMenuColour::DisabledFg: return C(pal::text3);
        case wxMenuColour::HotBg: return C(pal::bg3);
        }
        return wxDarkModeSettings::GetMenuColour(which);
    }
    wxPen GetBorderPen() override { return wxPen(C(pal::line)); }
};
#endif

} // namespace

wxFont FontPt(double pt, wxFontWeight w)
{
    wxFontInfo info(pt);
    info.FaceName(UiFace());
    wxFont f(info);
    f.SetNumericWeight(int(w));
    return f;
}

wxFont Font(Type t)
{
    switch (t) {
    case Type::Caption: return FontPt(7.5, wxFONTWEIGHT_SEMIBOLD);
    case Type::Small: return FontPt(8.5);
    case Type::Body: return FontPt(9.5);
    case Type::BodyStrong: return FontPt(9.5, wxFONTWEIGHT_SEMIBOLD);
    case Type::Title: return FontPt(11.5, wxFONTWEIGHT_SEMIBOLD);
    case Type::Display: return FontPt(17, wxFONTWEIGHT_SEMIBOLD);
    case Type::Clock: return FontPt(15, wxFONTWEIGHT_SEMIBOLD);
    }
    return FontPt(9.5);
}

void InitAppearance(wxApp& app)
{
#ifdef __WXMSW__
    app.MSWEnableDarkMode(wxApp::DarkMode_Always, new DarkSettings);
#else
    app.SetAppearance(wxApp::Appearance::Dark);
#endif
#if wxUSE_TOOLTIPS
    wxToolTip::Enable(true);              // (creates the app's one tip control on Windows, so the timing below sticks)
    wxToolTip::SetAutoPop(kTipShowMs);    // shorter than the system's 5 s
#endif
}

void SetTip(wxWindow* w, const wxString& tip)
{
    if (!w) return;
#if wxUSE_TOOLTIPS
    if (tip.empty()) {
        if (w->GetToolTip()) w->UnsetToolTip();
    } else if (!w->GetToolTip() || w->GetToolTipText() != tip) {
        w->SetToolTip(tip);
    }
#endif
}

void StyleTopLevel(wxTopLevelWindow* w)
{
    if (!w) return;
    w->SetBackgroundColour(C(pal::bg0));
#ifdef __WXMSW__
    // Windows 11: tint the caption to the top bar so the window reads as one surface.
    HWND hwnd = static_cast<HWND>(w->GetHWND());
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    const COLORREF cap = RGB(pal::bg1.r, pal::bg1.g, pal::bg1.b);
    DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &cap, sizeof(cap));
    const COLORREF txt = RGB(pal::text2.r, pal::text2.g, pal::text2.b);
    DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &txt, sizeof(txt));
    const COLORREF border = RGB(pal::line.r, pal::line.g, pal::line.b);
    DwmSetWindowAttribute(hwnd, 34 /* DWMWA_BORDER_COLOR */, &border, sizeof(border));
#endif
}

void StylePanel(wxWindow* w, Rgb bg)
{
    if (!w) return;
    w->SetBackgroundColour(C(bg));
    w->SetForegroundColour(C(pal::text));
    for (wxWindow* c : w->GetChildren()) {
        if (wxDynamicCast(c, wxStaticText) || wxDynamicCast(c, wxCheckBox)) {
            c->SetBackgroundColour(C(bg));
            if (c->GetForegroundColour() == wxSystemSettings::GetColour(wxSYS_COLOUR_WINDOWTEXT) ||
                c->GetForegroundColour() == wxSystemSettings::GetColour(wxSYS_COLOUR_BTNTEXT))
                c->SetForegroundColour(C(pal::text));
        }
    }
}

wxGraphicsContext* CreateGc(wxDC& dc)
{
#if defined(__WXMSW__) && wxUSE_GRAPHICS_DIRECT2D
    // wx asks for the Direct2D debug layer whenever an assert handler is set (also in release builds). Where the
    // Windows Graphics Tools are installed that layer then breaks into the debugger at exit over the contexts we keep
    // for the session (an APPCRASH 0x80000003 after a clean exit), and where they are not, the factory can fail to
    // be created. So the factory is created once here with the handler off: no debug layer.
    static wxGraphicsRenderer* d2d = [] {
        wxAssertHandler_t old = wxSetAssertHandler(nullptr);
        wxGraphicsRenderer* r = wxGraphicsRenderer::GetDirect2DRenderer();
        wxSetAssertHandler(old);
        return r;
    }();
    if (d2d) {
        if (wxGraphicsContext* gc = d2d->CreateContextFromUnknownDC(dc)) return gc;
    }
#endif
    return wxGraphicsContext::CreateFromUnknownDC(dc);
}

// UI thread only. Round 8 iteration 2: one measuring context for the whole session (creating a graphics context
// per call cost a few ms, and a paint measures many strings), and the measures of recent strings are kept.
wxSize TextExtent(const wxFont& font, const wxString& text)
{
    static wxBitmap bmp(8, 8);
    static wxMemoryDC mdc(bmp);
    static wxGraphicsContext* gc = CreateGc(mdc);   // kept to the end (never torn down after the toolkit)
    static std::unordered_map<std::wstring, wxSize> cache;
    if (!gc) {
        mdc.SetFont(font);
        return mdc.GetTextExtent(text);
    }
    std::wstring key = font.GetNativeFontInfoDesc().ToStdWstring();
    key += L'';
    key += text.ToStdWstring();
    if (auto it = cache.find(key); it != cache.end()) return it->second;
    gc->SetFont(font, *wxBLACK);
    double w = 0, h = 0;
    gc->GetTextExtent(text.empty() ? wxString("Ag") : text, &w, &h);
    const wxSize r(text.empty() ? 0 : int(std::ceil(w)), int(std::ceil(h)));
    if (cache.size() > 8192) cache.clear();
    cache.emplace(std::move(key), r);
    return r;
}

void FillRoundRect(wxGraphicsContext* gc, const wxRect& r, double radius, const wxColour& fill, const wxColour& border,
                   double borderWidth)
{
    gc->SetBrush(fill.IsOk() ? wxBrush(fill) : *wxTRANSPARENT_BRUSH);
    if (border.IsOk()) {
        gc->SetPen(wxPen(border, int(borderWidth + 0.5)));
        const double h = borderWidth / 2;
        gc->DrawRoundedRectangle(r.x + h, r.y + h, r.width - borderWidth, r.height - borderWidth, radius);
    } else {
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->DrawRoundedRectangle(r.x, r.y, r.width, r.height, radius);
    }
}

void DrawTextCentered(wxGraphicsContext* gc, const wxString& s, const wxRect& r)
{
    double w = 0, h = 0;
    gc->GetTextExtent(s, &w, &h);
    gc->DrawText(s, r.x + (r.width - w) / 2, r.y + (r.height - h) / 2);
}

} // namespace rm::ui
