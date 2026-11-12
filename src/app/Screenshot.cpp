#include "app/Screenshot.h"
#include "app/Log.h"
#include "ui/Theme.h"

#include <wx/bitmap.h>
#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/image.h>
#include <wx/window.h>

#include <wx/toplevel.h>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#include <dwmapi.h>
#pragma comment(lib, "dwmapi.lib")
#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002
#endif
#endif

#include <functional>

namespace rm {
namespace {

// True if every pixel has the same color (typical failed-capture result).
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

#ifdef __WXMSW__
// PrintWindow of any HWND into an image (null image when it fails or comes back uniform).
wxImage CaptureHwnd(HWND h, int w, int ht, UINT flags)
{
    if (w <= 0 || ht <= 0) return wxImage();
    wxBitmap bmp(w, ht, 24);
    bool ok;
    {
        wxMemoryDC mdc(bmp);
        mdc.SetBackground(*wxBLACK_BRUSH);
        mdc.Clear();
        ok = ::PrintWindow(h, static_cast<HDC>(mdc.GetHDC()), flags) != 0;
        mdc.SelectObject(wxNullBitmap);
    }
    if (!ok) return wxImage();
    wxImage img = bmp.ConvertToImage();
    return IsUniform(img) ? wxImage() : img;
}
#endif

} // namespace

namespace {
bool g_frameShot = false;
}

bool SaveFrameScreenshot(wxWindow* frame, const wxString& path)
{
    g_frameShot = true;
    const bool ok = SaveWindowScreenshot(frame, path, true, true);
    g_frameShot = false;
    return ok;
}

void SetVisibleFrameSize(wxWindow* frame, int w, int h)
{
#ifdef __WXMSW__
    const HWND hwnd = static_cast<HWND>(frame->GetHWND());
    RECT wr, vis;
    for (int pass = 0; pass < 2; ++pass) {   // the invisible borders are known once the window exists
        ::GetWindowRect(hwnd, &wr);
        vis = wr;
        ::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof vis);
        const int bl = vis.left - wr.left, bt = vis.top - wr.top, br = wr.right - vis.right, bb = wr.bottom - vis.bottom;
        ::SetWindowPos(hwnd, nullptr, -bl, -bt, w + bl + br, h + bt + bb, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    ::GetWindowRect(hwnd, &wr);
    ::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof vis);
    Log("window: visible frame %ldx%ld at %ld,%ld (client %dx%d)", vis.right - vis.left, vis.bottom - vis.top, vis.left, vis.top,
        frame->GetClientSize().x, frame->GetClientSize().y);
#else
    frame->SetSize(w, h);
    frame->Move(0, 0);
#endif
}

bool SaveWindowScreenshot(wxWindow* win, const wxString& path, bool withMenuBar, bool withDialogs)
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
    int overlays = 0;
    bool menuOpen = false;
#ifdef __WXMSW__
    if (used) {
        wxPoint origin = win->ClientToScreen(wxPoint(0, 0));
        if (g_frameShot) {
            // The whole window: its DWM surface cropped to the visible frame.
            RECT wr, vis;
            ::GetWindowRect(hwnd, &wr);
            vis = wr;
            ::DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof vis);
            wxImage full;
            for (int attempt = 0; attempt < 4 && !full.IsOk(); ++attempt) {   // the first DWM capture can come back blank
                full = CaptureHwnd(hwnd, wr.right - wr.left, wr.bottom - wr.top, PW_RENDERFULLCONTENT);
                if (!full.IsOk()) ::Sleep(60);
            }
            if (full.IsOk()) {
                full = full.GetSubImage(wxRect(vis.left - wr.left, vis.top - wr.top, vis.right - vis.left, vis.bottom - vis.top));
            } else {
                // No DWM surface for PrintWindow: copy the frame from the screen, but only when nothing else covers it.
                bool onTop = true;
                const int vw = vis.right - vis.left, vh = vis.bottom - vis.top;
                for (int i = 0; i < 25 && onTop; ++i) {
                    POINT pt{vis.left + 3 + (vw - 6) * (i % 5) / 4, vis.top + 3 + (vh - 6) * (i / 5) / 4};
                    HWND at = ::GetAncestor(::WindowFromPoint(pt), GA_ROOT);
                    wchar_t cls[16] = {};
                    if (at) ::GetClassNameW(at, cls, 16);
                    onTop = at == hwnd || (at && wcscmp(cls, L"#32768") == 0 && ::GetWindowThreadProcessId(at, nullptr) == ::GetCurrentThreadId());
                }
                if (onTop) {
                    wxBitmap bmp(vw, vh, 24);
                    {
                        wxMemoryDC mdc(bmp);
                        HDC screen = ::GetDC(nullptr);
                        ::BitBlt(static_cast<HDC>(mdc.GetHDC()), 0, 0, vw, vh, screen, vis.left, vis.top, SRCCOPY);
                        ::ReleaseDC(nullptr, screen);
                        mdc.SelectObject(wxNullBitmap);
                    }
                    full = bmp.ConvertToImage();
                    if (IsUniform(full)) full = wxImage();
                } else {
                    Log("screenshot: another window covers this one; no screen copy of the frame");
                }
                if (!full.IsOk()) {
                    // WM_PRINT of the whole window (the OS draws the caption itself)
                    full = CaptureHwnd(hwnd, wr.right - wr.left, wr.bottom - wr.top, 0);
                    if (full.IsOk()) {
                        full = full.GetSubImage(wxRect(vis.left - wr.left, vis.top - wr.top, vis.right - vis.left, vis.bottom - vis.top));
                        Log("screenshot: frame from WM_PRINT");
                    }
                }
            }
            if (full.IsOk()) {
                // the client area from the reliable WM_PRINT capture, over the composed frame
                full.Paste(img, origin.x - vis.left, origin.y - vis.top);
                img = full;
                origin = wxPoint(vis.left, vis.top);
                used = "PrintWindow(frame)";
                withMenuBar = false;
            } else {
                Log("screenshot: whole-window capture failed, client area with the menu bar instead");
            }
        }
        if (withMenuBar) {
            MENUBARINFO mbi{};
            mbi.cbSize = sizeof mbi;
            RECT wr;
            const BOOL gm = ::GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi);
            Log("screenshot: menu bar %s (top %ld, client top %d)", gm ? "found" : "not found", long(mbi.rcBar.top), origin.y);
            if (gm && ::GetWindowRect(hwnd, &wr) && mbi.rcBar.top < origin.y) {
                const int extra = origin.y - mbi.rcBar.top;
                wxImage full = CaptureHwnd(hwnd, wr.right - wr.left, wr.bottom - wr.top, PW_RENDERFULLCONTENT);
                if (!full.IsOk()) full = CaptureHwnd(hwnd, wr.right - wr.left, wr.bottom - wr.top, 0);
                Log("screenshot: window capture %s", full.IsOk() ? "ok" : "failed");
                if (full.IsOk()) {
                    wxImage combined(sz.x, sz.y + extra);
                    combined.Paste(full, -(origin.x - wr.left), -(mbi.rcBar.top - wr.top));
                    combined.Paste(img, 0, extra);
                    img = combined;
                    origin.y -= extra;
                }
            }
        }
        // Dialogs over the window (modeless ones shown for screenshots, or modal ones).
        wxWindow* const top = wxGetTopLevelParent(win);
        auto ownedByTop = [top](wxWindow* w) {
            for (wxWindow* p = w->GetParent(); p; p = p->GetParent())
                if (wxGetTopLevelParent(p) == top) return true;
            return false;
        };
        for (wxWindow* tlw : wxTopLevelWindows) {
            if (!withDialogs) break;   // the caller composites its dialog itself (--stems-export-shot)
            // (integration) Only windows owned by the one captured: a capture of a dialog itself (stems'
            // --stems-export-shot) must not get its owner frame pasted over it.
            if (tlw == top || !tlw->IsShown() || !ownedByTop(tlw)) continue;
            const HWND h = static_cast<HWND>(tlw->GetHWND());
            RECT r, vis;
            if (!::GetWindowRect(h, &r)) continue;
            vis = r;
            ::DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &vis, sizeof vis);
            wxImage w = CaptureHwnd(h, r.right - r.left, r.bottom - r.top, PW_RENDERFULLCONTENT);
            if (w.IsOk()) {
                w = w.GetSubImage(wxRect(vis.left - r.left, vis.top - r.top, vis.right - vis.left, vis.bottom - vis.top));
            } else {
                // No DWM surface (no composited desktop): the client area through WM_PRINT plus the dark
                // caption StyleTopLevel() gives the window (WM_PRINT would draw a classic light frame).
                POINT co{0, 0};
                RECT cr;
                ::ClientToScreen(h, &co);
                ::GetClientRect(h, &cr);
                wxImage client = CaptureHwnd(h, cr.right, cr.bottom, PW_CLIENTONLY);
                if (!client.IsOk()) { Log("screenshot: could not capture the \"%s\" window", tlw->GetLabel().utf8_str().data()); continue; }
                const int vw = vis.right - vis.left, vh = vis.bottom - vis.top, capH = co.y - vis.top;
                wxBitmap bmp(vw, vh, 24);
                {
                    wxMemoryDC dc(bmp);
                    dc.SetBackground(wxBrush(ui::C(ui::pal::line)));
                    dc.Clear();
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(ui::C(ui::pal::bg1)));
                    dc.DrawRectangle(1, 1, vw - 2, std::max(0, capH - 1));
                    dc.SetFont(ui::Font(ui::Type::Body));
                    dc.SetTextForeground(ui::C(ui::pal::text2));
                    const wxSize te = dc.GetTextExtent(tlw->GetLabel());
                    dc.DrawText(tlw->GetLabel(), tlw->FromDIP(12), (capH - te.y) / 2);
                    dc.SetPen(wxPen(ui::C(ui::pal::text2), 1));
                    const int xs = vw - tlw->FromDIP(28), ys = capH / 2, d = tlw->FromDIP(5);
                    dc.DrawLine(xs - d, ys - d, xs + d + 1, ys + d + 1);
                    dc.DrawLine(xs - d, ys + d, xs + d + 1, ys - d - 1);
                    dc.DrawBitmap(wxBitmap(client), co.x - vis.left, co.y - vis.top);
                }
                w = bmp.ConvertToImage();
            }
            img.Paste(w, vis.left - origin.x, vis.top - origin.y);
            ++overlays;
        }
        // An open popup / drop-down menu of this thread.
        struct Ctx { std::vector<HWND> menus; } ctx;
        ::EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            wchar_t cls[16] = {};
            ::GetClassNameW(h, cls, 16);
            if (wcscmp(cls, L"#32768") == 0 && ::IsWindowVisible(h) && ::GetWindowThreadProcessId(h, nullptr) == ::GetCurrentThreadId())
                reinterpret_cast<Ctx*>(lp)->menus.push_back(h);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
        for (auto it = ctx.menus.rbegin(); it != ctx.menus.rend(); ++it) {
            RECT r;
            if (!::GetWindowRect(*it, &r)) continue;
            wxImage m = CaptureHwnd(*it, r.right - r.left, r.bottom - r.top, 0);
            if (!m.IsOk()) m = CaptureHwnd(*it, r.right - r.left, r.bottom - r.top, PW_RENDERFULLCONTENT);
            if (!m.IsOk()) continue;
            img.Paste(m, r.left - origin.x, r.top - origin.y);
            ++overlays;
            menuOpen = true;
        }
    }
#endif
    if (!wxImage::FindHandler(wxBITMAP_TYPE_PNG)) wxImage::AddHandler(new wxPNGHandler);
    const bool ok = img.SaveFile(path, wxBITMAP_TYPE_PNG);
    Log("screenshot: %s %dx%d via %s%s -> %s", ok ? "saved" : "FAILED to save", img.GetWidth(), img.GetHeight(),
        used ? used : "none (blank)", overlays ? wxString::Format(" + %d dialog/menu overlay(s)", overlays).utf8_str().data() : "",
        path.utf8_str().data());
#ifdef __WXMSW__
    if (menuOpen) ::EndMenu();
#endif
    return ok && used;
}

} // namespace rm
