// See Overlay.h. Windows: one UI thread of its own hosts the splash and the curtain (plain Win32 + GDI, no wx: wx
// windows belong to the main thread). Elsewhere: a wx splash frame on the main thread, no curtain.
#include "app/Overlay.h"
#include "ui/Theme.h"

#include <wx/window.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>

#ifdef __WXMSW__
#include <windows.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "shcore.lib")
#else
#include <wx/display.h>
#include <wx/frame.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/gauge.h>
#endif

namespace rm::overlay {

#ifdef __WXMSW__

namespace {

double FileTimeMs(const FILETIME& f)
{
    ULARGE_INTEGER u;
    u.LowPart = f.dwLowDateTime;
    u.HighPart = f.dwHighDateTime;
    return double(u.QuadPart) / 10000.0;
}

double ProcessStartMs()
{
    static const double start = [] {
        FILETIME c{}, e{}, k{}, u{};
        GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
        return FileTimeMs(c);
    }();
    return start;
}

COLORREF Ref(ui::Rgb c) { return RGB(c.r, c.g, c.b); }

enum : UINT {
    kSplashCreate = WM_APP + 1,
    kSplashUpdate,
    kSplashClose,
    kCurtainCover,
    kCurtainCard,
    kCurtainLift,
    kQuit,
};
constexpr UINT_PTR kAnimTimer = 1, kCardTimer = 2;

struct CoverReq {
    HWND owner;
    RECT screen;
    HBITMAP bmp;
};
struct CardReq {
    RECT screen;   // the area to center the card in (screen pixels)
    std::wstring text;
    int delayMs;
};

struct Colors {
    COLORREF bg, border, text, text2, track, fill;
};

struct State {
    std::mutex m;
    std::thread th;
    HANDLE ready = nullptr;
    HWND ctl = nullptr, splash = nullptr, curtain = nullptr;
    // splash (status written by the main thread under m)
    std::wstring status;
    double progress = -1, shownProgress = 0;
    std::atomic<double> splashShownMs{-1};
    RECT splashRect{};
    UINT dpi = 96;
    HICON icon = nullptr;
    HFONT fTitle = nullptr, fTag = nullptr, fStatus = nullptr, fCard = nullptr;
    bool animations = true, highContrast = false;
    ULONGLONG animStart = 0;
    // curtain
    HBITMAP bmp = nullptr;
    SIZE bmpSize{};
    RECT card{};                 // curtain client coordinates; empty = none
    RECT cardArea{};
    std::wstring cardText;
    bool cardShown = false;
    ULONGLONG coverTick = 0;
    int cardDelay = 300;
    std::atomic<bool> covered{false};
    CurtainStats stats;
};

State& S()
{
    static State* s = new State;   // never destroyed (the thread may outlive static destruction order)
    return *s;
}

Colors Palette()
{
    if (S().highContrast)
        return {GetSysColor(COLOR_WINDOW), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOWTEXT), GetSysColor(COLOR_WINDOWTEXT),
                GetSysColor(COLOR_BTNFACE), GetSysColor(COLOR_HIGHLIGHT)};
    return {Ref(ui::pal::bg1), Ref(ui::pal::lineStrong), Ref(ui::pal::text), Ref(ui::pal::text2), Ref(ui::pal::bg3), Ref(ui::pal::accent)};
}

int Dip(int v) { return MulDiv(v, int(S().dpi), 96); }

HFONT MakeFont(double pt, int weight)
{
    return CreateFontW(-int(std::lround(pt * S().dpi / 72.0)), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

void FillRect(HDC dc, const RECT& r, COLORREF c)
{
    SetDCBrushColor(dc, c);
    ::FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void RoundBar(HDC dc, int x, int y, int w, int h, COLORREF c)
{
    if (w <= 0) return;
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, c);
    SetDCPenColor(dc, c);
    RoundRect(dc, x, y, x + w, y + h, h, h);
}

// The progress bar: indeterminate = a segment gliding across; determinate = filled to the fraction (eased).
void DrawBar(HDC dc, const RECT& r, double progress, const Colors& c)
{
    const int x = r.left, y = r.top, w = r.right - r.left, h = r.bottom - r.top;
    RoundBar(dc, x, y, w, h, c.track);
    if (progress >= 0) {
        RoundBar(dc, x, y, std::max(h, int(w * std::clamp(progress, 0.0, 1.0))), h, c.fill);
        return;
    }
    if (!S().animations) {   // Windows animations off: a still segment
        RoundBar(dc, x, y, w / 3, h, c.fill);
        return;
    }
    const double t = double((GetTickCount64() - S().animStart) % 1600) / 1600.0;
    const double e = 0.5 - 0.5 * std::cos(t * 3.14159265358979);   // ease in-out
    const int seg = w * 3 / 10;
    const int sx = x - seg + int((w + seg) * e);
    const int a = std::max(x, sx), b = std::min(x + w, sx + seg);
    if (b > a) RoundBar(dc, a, y, b - a, h, c.fill);
}

void PaintSplash(HWND h, HDC target)
{
    State& s = S();
    RECT rc;
    GetClientRect(h, &rc);
    const int W = rc.right, H = rc.bottom;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bm = CreateCompatibleBitmap(target, W, H);
    HGDIOBJ old = SelectObject(dc, bm);
    const Colors c = Palette();
    FillRect(dc, rc, c.bg);
    SetBkMode(dc, TRANSPARENT);
    const int pad = Dip(28), iconSz = Dip(56);
    if (s.icon) DrawIconEx(dc, pad, Dip(34), s.icon, iconSz, iconSz, 0, nullptr, DI_NORMAL);
    const int tx = pad + iconSz + Dip(18);
    SelectObject(dc, s.fTitle);
    SetTextColor(dc, c.text);
    RECT tr{tx, Dip(34), W - pad, Dip(34) + Dip(36)};
    DrawTextW(dc, L"RiffRider", -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, s.fTag);
    SetTextColor(dc, c.text2);
    RECT gr{tx, Dip(34) + Dip(36), W - pad, Dip(34) + Dip(58)};
    DrawTextW(dc, L"Learn songs by ear", -1, &gr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
    std::wstring status;
    double progress;
    {
        std::lock_guard<std::mutex> lk(s.m);
        status = s.status;
        progress = s.progress;
    }
    // determinate progress glides to its value (never jumps back)
    if (progress >= 0) {
        s.shownProgress = std::max(s.shownProgress, std::min(progress, s.shownProgress + 0.04));
        progress = s.shownProgress;
    }
    SelectObject(dc, s.fStatus);
    SetTextColor(dc, c.text2);
    RECT sr{pad, H - Dip(64), W - pad, H - Dip(40)};
    DrawTextW(dc, status.c_str(), -1, &sr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    const RECT bar{pad, H - Dip(32), W - pad, H - Dip(32) + Dip(4)};
    DrawBar(dc, bar, progress, c);
    // hairline border (Windows 11 adds its own rounded border too)
    SelectObject(dc, GetStockObject(NULL_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCPenColor(dc, c.border);
    Rectangle(dc, 0, 0, W, H);
    BitBlt(target, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
}

void PaintCurtain(HWND h, HDC target)
{
    State& s = S();
    RECT rc;
    GetClientRect(h, &rc);
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bm = CreateCompatibleBitmap(target, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(dc, bm);
    if (s.bmp) {
        HDC src = CreateCompatibleDC(target);
        HGDIOBJ o2 = SelectObject(src, s.bmp);
        BitBlt(dc, 0, 0, rc.right, rc.bottom, src, 0, 0, SRCCOPY);
        SelectObject(src, o2);
        DeleteDC(src);
    }
    if (s.cardShown && s.card.right > s.card.left) {
        const Colors c = Palette();
        const RECT& r = s.card;
        SelectObject(dc, GetStockObject(DC_BRUSH));
        SelectObject(dc, GetStockObject(DC_PEN));
        SetDCBrushColor(dc, S().highContrast ? c.bg : Ref(ui::pal::bg2));
        SetDCPenColor(dc, c.border);
        RoundRect(dc, r.left, r.top, r.right, r.bottom, Dip(14), Dip(14));
        SetBkMode(dc, TRANSPARENT);
        SelectObject(dc, s.fCard);
        SetTextColor(dc, c.text);
        RECT tr{r.left + Dip(16), r.top + Dip(12), r.right - Dip(16), r.top + Dip(34)};
        DrawTextW(dc, s.cardText.c_str(), -1, &tr, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        const RECT bar{r.left + Dip(16), r.bottom - Dip(18), r.right - Dip(16), r.bottom - Dip(18) + Dip(4)};
        DrawBar(dc, bar, -1, c);
    }
    BitBlt(target, 0, 0, rc.right, rc.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, old);
    DeleteObject(bm);
    DeleteDC(dc);
}

void SetCloak(HWND h, BOOL on)
{
    const BOOL noAnim = TRUE;   // no compositor show / hide animation: the window is there, complete, or not
    DwmSetWindowAttribute(h, DWMWA_TRANSITIONS_FORCEDISABLED, &noAnim, sizeof noAnim);
    DwmSetWindowAttribute(h, DWMWA_CLOAK, &on, sizeof on);
}

// Shows a window with its first frame already painted (never a blank frame from the compositor).
void ShowPainted(HWND h, HWND after, const RECT& r)
{
    SetCloak(h, TRUE);
    SetWindowPos(h, after, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ERASE | RDW_FRAME);
    // The GDI paint reaches the window's surface and the compositor takes it in (still cloaked) before the window is
    // uncloaked: without this its first composed frame could be the border and shadow around a surface not filled yet.
    GdiFlush();
    DwmFlush();
    SetCloak(h, FALSE);
}

LRESULT CALLBACK SplashProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        PaintSplash(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_TIMER:
        if (wp == kAnimTimer) {
            InvalidateRect(h, nullptr, FALSE);
            if (S().splashShownMs.load() < 0) S().splashShownMs = FileTimeMs([] { FILETIME f; GetSystemTimePreciseAsFileTime(&f); return f; }()) - ProcessStartMs();
        }
        return 0;
    case WM_NCHITTEST: return HTCAPTION;   // a drag moves it, as on most splash screens
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

LRESULT CALLBACK CurtainProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    State& s = S();
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        PaintCurtain(h, dc);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATEANDEAT;
    case WM_SETCURSOR: SetCursor(LoadCursor(nullptr, IDC_WAIT)); return TRUE;
    case WM_TIMER:
        if (wp == kCardTimer && s.covered.load()) {
            if (!s.cardShown && s.card.right > s.card.left && GetTickCount64() - s.coverTick >= ULONGLONG(s.cardDelay)) {
                s.cardShown = true;
                ++s.stats.cards;
            }
            if (s.cardShown) InvalidateRect(h, &s.card, FALSE);
        }
        return 0;
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void CreateSplash()
{
    State& s = S();
    HINSTANCE inst = GetModuleHandleW(nullptr);
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = 96;
    s.dpi = dx;
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    HIGHCONTRASTW hc{sizeof hc};
    s.highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    s.animations = anim != FALSE;
    s.fTitle = MakeFont(22, FW_SEMIBOLD);
    s.fTag = MakeFont(10, FW_NORMAL);
    s.fStatus = MakeFont(9.5, FW_NORMAL);
    s.fCard = MakeFont(9.5, FW_SEMIBOLD);
    s.icon = static_cast<HICON>(LoadImageW(inst, L"riffrider", IMAGE_ICON, Dip(56), Dip(56), LR_DEFAULTCOLOR));
    WNDCLASSW wc{};
    wc.lpfnWndProc = SplashProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_APPSTARTING);
    wc.lpszClassName = L"RiffRiderSplash";
    RegisterClassW(&wc);
    const int w = Dip(420), h = Dip(200);
    const RECT& wa = mi.rcWork;
    const int x = wa.left + (wa.right - wa.left - w) / 2, y = wa.top + (wa.bottom - wa.top - h) / 2;
    s.splash = CreateWindowExW(WS_EX_TOOLWINDOW, L"RiffRiderSplash", L"RiffRider", WS_POPUP, x, y, w, h, nullptr, nullptr, inst, nullptr);
    if (!s.splash) return;
    const DWORD corner = 2;   // DWMWCP_ROUND (Windows 11)
    DwmSetWindowAttribute(s.splash, 33, &corner, sizeof corner);
    const COLORREF border = Palette().border;
    DwmSetWindowAttribute(s.splash, 34, &border, sizeof border);
    s.splashRect = RECT{x, y, x + w, y + h};
    s.animStart = GetTickCount64();
    ShowPainted(s.splash, HWND_TOP, s.splashRect);
    FILETIME f;
    GetSystemTimePreciseAsFileTime(&f);
    s.splashShownMs = FileTimeMs(f) - ProcessStartMs();
    SetTimer(s.splash, kAnimTimer, 16, nullptr);
}

void EnsureCurtainWindow(HWND owner)
{
    State& s = S();
    if (s.curtain && GetWindow(s.curtain, GW_OWNER) == owner) return;
    if (s.curtain) DestroyWindow(s.curtain);
    static bool registered = false;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = CurtainProc;
        wc.hInstance = inst;
        wc.hCursor = LoadCursor(nullptr, IDC_WAIT);
        wc.lpszClassName = L"RiffRiderCurtain";
        RegisterClassW(&wc);
        registered = true;
    }
    s.curtain = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"RiffRiderCurtain", L"", WS_POPUP, 0, 0, 10, 10, owner, nullptr,
                                inst, nullptr);
}

LRESULT CALLBACK CtlProc(HWND h, UINT msg, WPARAM wp, LPARAM lp)
{
    State& s = S();
    switch (msg) {
    case kSplashCreate: CreateSplash(); return 0;
    case kSplashUpdate:
        if (s.splash) InvalidateRect(s.splash, nullptr, FALSE);
        return 0;
    case kSplashClose:
        if (s.splash) { KillTimer(s.splash, kAnimTimer); DestroyWindow(s.splash); s.splash = nullptr; }
        return 0;
    case kCurtainCover: {
        auto* rq = reinterpret_cast<CoverReq*>(lp);
        if (!s.fCard) {   // first use without a splash: fonts at the owner's DPI
            s.dpi = GetDpiForWindow(rq->owner);
            s.fCard = MakeFont(9.5, FW_SEMIBOLD);
            HIGHCONTRASTW hc{sizeof hc};
            s.highContrast = SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof hc, &hc, 0) && (hc.dwFlags & HCF_HIGHCONTRASTON);
            BOOL anim = TRUE;
            SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
            s.animations = anim != FALSE;
            s.animStart = GetTickCount64();
        } else {
            s.dpi = GetDpiForWindow(rq->owner);
        }
        EnsureCurtainWindow(rq->owner);
        if (s.bmp) DeleteObject(s.bmp);
        s.bmp = rq->bmp;
        s.bmpSize = SIZE{rq->screen.right - rq->screen.left, rq->screen.bottom - rq->screen.top};
        s.card = RECT{};
        s.cardShown = false;
        s.coverTick = GetTickCount64();
        ShowPainted(s.curtain, HWND_TOP, rq->screen);
        DwmFlush();   // the curtain is on screen before the window under it changes
        s.covered = true;
        SetTimer(s.curtain, kCardTimer, 16, nullptr);
        return 1;
    }
    case kCurtainCard: {
        auto* rq = reinterpret_cast<CardReq*>(lp);
        if (!s.curtain || !s.covered.load()) return 0;
        RECT cr;
        GetWindowRect(s.curtain, &cr);
        const int w = std::min(Dip(340), int(rq->screen.right - rq->screen.left) - Dip(16)), hh = Dip(64);
        const int cx = (rq->screen.left + rq->screen.right) / 2 - cr.left, cy = (rq->screen.top + rq->screen.bottom) / 2 - cr.top;
        s.card = RECT{cx - w / 2, cy - hh / 2, cx + w / 2, cy + hh / 2};
        s.cardText = rq->text;
        s.cardDelay = rq->delayMs;
        return 0;
    }
    case kCurtainLift:
        if (s.curtain) {
            KillTimer(s.curtain, kCardTimer);
            SetWindowPos(s.curtain, nullptr, 0, 0, 0, 0, SWP_HIDEWINDOW | SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER);
        }
        if (s.bmp) { DeleteObject(s.bmp); s.bmp = nullptr; }
        if (s.covered.load()) {
            const double up = double(GetTickCount64() - s.coverTick);
            s.stats.lastUpMs = up;
            s.stats.maxUpMs = std::max(s.stats.maxUpMs, up);
        }
        s.covered = false;
        s.cardShown = false;
        return 0;
    case kQuit:
        if (s.splash) DestroyWindow(s.splash);
        if (s.curtain) DestroyWindow(s.curtain);
        s.splash = s.curtain = nullptr;
        DestroyWindow(h);
        PostQuitMessage(0);
        return 0;
    default: break;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

void ThreadMain()
{
    State& s = S();
    BoostThread(true);   // the splash animates and the curtain goes up on time on a busy machine (light work)
    WNDCLASSW wc{};
    wc.lpfnWndProc = CtlProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"RiffRiderOverlayCtl";
    RegisterClassW(&wc);
    s.ctl = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    SetEvent(s.ready);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

bool EnsureThread()
{
    State& s = S();
    if (s.ctl) return true;
    s.ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    s.th = std::thread(ThreadMain);
    WaitForSingleObject(s.ready, 5000);
    return s.ctl != nullptr;
}

LRESULT Send(UINT msg, LPARAM lp = 0)
{
    DWORD_PTR r = 0;
    if (!S().ctl) return 0;
    SendMessageTimeoutW(S().ctl, msg, 0, lp, SMTO_NORMAL, 2000, &r);
    return LRESULT(r);
}

} // namespace

void BoostThread(bool on) { SetThreadPriority(GetCurrentThread(), on ? THREAD_PRIORITY_ABOVE_NORMAL : THREAD_PRIORITY_NORMAL); }

double MsSinceLaunch()
{
    FILETIME f;
    GetSystemTimePreciseAsFileTime(&f);
    return FileTimeMs(f) - ProcessStartMs();
}

bool StartSplash(const wxString& status)
{
    ProcessStartMs();
    {
        std::lock_guard<std::mutex> lk(S().m);
        S().status = status.ToStdWstring();
        S().progress = -1;
    }
    if (!EnsureThread()) return false;
    Send(kSplashCreate);
    return S().splash != nullptr;
}

void SplashStatus(const wxString& status, double progress)
{
    {
        std::lock_guard<std::mutex> lk(S().m);
        S().status = status.ToStdWstring();
        S().progress = progress;
    }
    if (S().ctl) PostMessageW(S().ctl, kSplashUpdate, 0, 0);
}

void CloseSplash() { if (S().splash) Send(kSplashClose); }
bool SplashOpen() { return S().splash != nullptr; }
double SplashShownMs() { return S().splashShownMs.load(); }
wxRect SplashScreenRect()
{
    const RECT& r = S().splashRect;
    return wxRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

wxRect MainDisplayWorkArea()
{
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(mon, &mi);
    const RECT& r = mi.rcWork;
    return wxRect(r.left, r.top, r.right - r.left, r.bottom - r.top);
}

bool Cover(wxWindow* frame)
{
    if (!frame) return false;
    HWND h = static_cast<HWND>(frame->GetHWND());
    DWORD cloaked = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    if (!IsWindowVisible(h) || IsIconic(h) || cloaked) return false;
    if (S().covered.load()) return true;   // already up (a switch during a switch): keep the picture from before
    if (!EnsureThread()) return false;
    const auto t0 = std::chrono::steady_clock::now();
    RECT cr;
    GetClientRect(h, &cr);
    POINT o{0, 0};
    ClientToScreen(h, &o);
    const int w = cr.right, hgt = cr.bottom;
    if (w <= 0 || hgt <= 0) return false;
    HDC wdc = GetDC(h);
    HDC mdc = CreateCompatibleDC(wdc);
    HBITMAP bmp = CreateCompatibleBitmap(wdc, w, hgt);
    HGDIOBJ old = SelectObject(mdc, bmp);
    // the window's own surface (what the compositor shows for it, also where another window covers it); a few ms
    // (PrintWindow with PW_RENDERFULLCONTENT takes ~300 ms here)
    BitBlt(mdc, 0, 0, w, hgt, wdc, 0, 0, SRCCOPY);
    SelectObject(mdc, old);
    DeleteDC(mdc);
    ReleaseDC(h, wdc);
    S().stats.lastCaptureMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    CoverReq rq{h, RECT{o.x, o.y, o.x + w, o.y + hgt}, bmp};
    if (!Send(kCurtainCover, reinterpret_cast<LPARAM>(&rq))) { DeleteObject(bmp); return false; }
    ++S().stats.covers;
    return true;
}

void CoverLoading(wxWindow* frame, const wxRect& area, const wxString& text, int delayMs)
{
    if (!frame || !S().covered.load()) return;
    HWND h = static_cast<HWND>(frame->GetHWND());
    POINT o{area.x, area.y};
    ClientToScreen(h, &o);
    CardReq rq{RECT{o.x, o.y, o.x + area.width, o.y + area.height}, text.ToStdWstring(), delayMs};
    Send(kCurtainCard, reinterpret_cast<LPARAM>(&rq));
}

void Lift(wxWindow* frame)
{
    if (!S().covered.load()) return;
    if (frame) {
        HWND h = static_cast<HWND>(frame->GetHWND());
        RedrawWindow(h, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);   // every pending paint, now
        GdiFlush();
        DwmFlush();   // ... and composed
    }
    Send(kCurtainLift);
}

bool Covered() { return S().covered.load(); }
CurtainStats Stats() { return S().stats; }

void PaintNow(wxWindow* w)
{
    if (w) RedrawWindow(static_cast<HWND>(w->GetHWND()), nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
}

void Shutdown()
{
    State& s = S();
    if (!s.ctl) return;
    PostMessageW(s.ctl, kQuit, 0, 0);
    if (s.th.joinable()) s.th.join();
    s.ctl = nullptr;
}

#else   // ---------------------------------------------------------------- macOS / GTK

namespace {
const auto g_start = std::chrono::steady_clock::now();
wxFrame* g_splash = nullptr;
wxStaticText* g_status = nullptr;
wxGauge* g_gauge = nullptr;
double g_shown = -1;
} // namespace

double MsSinceLaunch() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - g_start).count(); }
void BoostThread(bool) {}

bool StartSplash(const wxString& status)
{
    g_splash = new wxFrame(nullptr, wxID_ANY, "RiffRider", wxDefaultPosition, wxDefaultSize, wxFRAME_NO_TASKBAR | wxBORDER_SIMPLE);
    g_splash->SetBackgroundColour(ui::C(ui::pal::bg1));
    auto* title = new wxStaticText(g_splash, wxID_ANY, "RiffRider");
    title->SetFont(ui::FontPt(22, wxFONTWEIGHT_SEMIBOLD));
    title->SetForegroundColour(ui::C(ui::pal::text));
    g_status = new wxStaticText(g_splash, wxID_ANY, status);
    g_status->SetForegroundColour(ui::C(ui::pal::text2));
    g_gauge = new wxGauge(g_splash, wxID_ANY, 100);
    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(title, 0, wxALL, g_splash->FromDIP(28));
    s->Add(g_status, 0, wxLEFT | wxRIGHT, g_splash->FromDIP(28));
    s->Add(g_gauge, 0, wxEXPAND | wxALL, g_splash->FromDIP(28));
    g_splash->SetSizer(s);
    g_splash->SetClientSize(g_splash->FromDIP(wxSize(420, 200)));
    g_splash->Center();
    g_splash->Show();
    g_splash->Update();
    g_shown = MsSinceLaunch();
    return true;
}

void SplashStatus(const wxString& status, double progress)
{
    if (!g_splash) return;
    g_status->SetLabel(status);
    if (progress >= 0) g_gauge->SetValue(int(progress * 100));
    else g_gauge->Pulse();
    g_splash->Update();
}

void CloseSplash()
{
    if (g_splash) g_splash->Destroy();
    g_splash = nullptr;
}
bool SplashOpen() { return g_splash != nullptr; }
double SplashShownMs() { return g_shown; }
wxRect SplashScreenRect() { return g_splash ? g_splash->GetScreenRect() : wxRect(); }
wxRect MainDisplayWorkArea() { return wxDisplay(0u).GetClientArea(); }
bool Cover(wxWindow*) { return false; }
void CoverLoading(wxWindow*, const wxRect&, const wxString&, int) {}
void Lift(wxWindow*) {}
bool Covered() { return false; }
CurtainStats Stats() { return {}; }
void PaintNow(wxWindow* w) { if (w) w->Update(); }
void Shutdown() { CloseSplash(); }

#endif

} // namespace rm::overlay
