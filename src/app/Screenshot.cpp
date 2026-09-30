#include "app/Screenshot.h"
#include "app/Log.h"

#include <wx/bitmap.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/image.h>
#include <wx/window.h>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
#endif

#include <functional>

namespace rm {
namespace {

// True if every pixel has the same colour (typical failed-capture result).
bool IsUniform(const wxImage& img)
{
    const unsigned char* d = img.GetData();
    const size_t n = size_t(img.GetWidth()) * img.GetHeight() * 3;
    for (size_t i = 3; i < n; ++i)
        if (d[i] != d[i % 3]) return false;
    return true;
}

wxImage Capture(wxWindow* win, const wxSize& sz, const std::function<bool(wxMemoryDC&)>& fn)
{
    wxBitmap bmp(sz.x, sz.y, 24);
    bool ok;
    {
        wxMemoryDC mdc(bmp);
        mdc.SetBackground(*wxBLACK_BRUSH);
        mdc.Clear();
        ok = fn(mdc);
        mdc.SelectObject(wxNullBitmap);
    }
    return ok ? bmp.ConvertToImage() : wxImage();
}

} // namespace

bool SaveWindowScreenshot(wxWindow* win, const wxString& path)
{
    if (!win) return false;
    win->Refresh();
    win->Update();
    const wxSize sz = win->GetClientSize();
    if (sz.x <= 0 || sz.y <= 0) { Log("screenshot: empty client area"); return false; }

    struct Method { const char* name; std::function<bool(wxMemoryDC&)> fn; };
    std::vector<Method> methods;
#ifdef __WXMSW__
    const HWND hwnd = static_cast<HWND>(win->GetHWND());
    // 1) WM_PRINT path: each window (wx and native controls) paints into our DC.
    //    Works without an active/visible desktop composition surface.
    methods.push_back({"PrintWindow(client)", [hwnd](wxMemoryDC& dc) {
        return ::PrintWindow(hwnd, static_cast<HDC>(dc.GetHDC()), PW_CLIENTONLY) != 0; }});
    // 2) DWM redirection surface (exact pixels as composed on screen).
    methods.push_back({"PrintWindow(full content)", [hwnd](wxMemoryDC& dc) {
        return ::PrintWindow(hwnd, static_cast<HDC>(dc.GetHDC()), PW_CLIENTONLY | PW_RENDERFULLCONTENT) != 0; }});
#endif
    // 3) Screen blit (needs the window visible and unobscured).
    methods.push_back({"screen blit", [win, sz](wxMemoryDC& dc) {
        wxClientDC cdc(win);
        return dc.Blit(0, 0, sz.x, sz.y, &cdc, 0, 0); }});

    wxImage img;
    const char* used = nullptr;
    for (auto& m : methods) {
        img = Capture(win, sz, m.fn);
        if (img.IsOk() && !IsUniform(img)) { used = m.name; break; }
        Log("screenshot: %s gave %s image, trying next method", m.name, img.IsOk() ? "a blank" : "no");
    }
    if (!img.IsOk()) { Log("screenshot: capture failed"); return false; }
    if (!wxImage::FindHandler(wxBITMAP_TYPE_PNG)) wxImage::AddHandler(new wxPNGHandler);
    const bool ok = img.SaveFile(path, wxBITMAP_TYPE_PNG);
    Log("screenshot: %s %dx%d via %s -> %s", ok ? "saved" : "FAILED to save", sz.x, sz.y,
        used ? used : "none (blank)", path.utf8_str().data());
    return ok && used;
}

} // namespace rm
