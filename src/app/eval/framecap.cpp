// framecap: dev-only frame capture for the startup check (src/app/eval/startup_check.py). Not part of the app.
//
// Launches a program (or watches a running one) and records every frame the desktop shows (DXGI desktop
// duplication: one frame per screen update, up to the display's refresh rate), scaled down by an integer factor,
// together with the program's top-level windows at that moment (visible, cloaked, screen rect, class, title).
//
//   framecap --out <dir> [--scale 2] [--seconds 20] [--tail-ms 0] [--stop-file <path>] -- <exe> [args...]
//
// <dir>/frames.bin   raw frames, each H x W x 3 bytes (BGR), W = screen width / scale, H = screen height / scale
// <dir>/index.jsonl  one line per frame: {"i":n,"t":ms since launch,"present":ms,"wins":[...]}
// <dir>/meta.json    sizes, launch time, exit code and time
//
// Times are milliseconds after CreateProcess returned (QueryPerformanceCounter, the clock DXGI stamps frames with).
// Build: src/app/eval/build-framecap.ps1 (cl, no dependencies beyond the Windows SDK).
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <dwmapi.h>

#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "gdi32.lib")

namespace {

LARGE_INTEGER g_freq, g_t0;

double MsOf(LONGLONG qpc) { return double(qpc - g_t0.QuadPart) * 1000.0 / double(g_freq.QuadPart); }
double NowMs()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return MsOf(t.QuadPart);
}

std::string Utf8(const std::wstring& w)
{
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr);
    return s;
}

std::string Json(const std::string& s)
{
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += char(c); }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += char(c);
    }
    return o + "\"";
}

struct WinCtx { DWORD pid; std::string out; bool seenOurs = false; std::string above; };

BOOL CALLBACK EnumProc(HWND h, LPARAM lp)
{
    auto* ctx = reinterpret_cast<WinCtx*>(lp);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!IsWindowVisible(h)) return TRUE;
    if (pid != ctx->pid) {
        // another program's window above ours (z-order: EnumWindows goes from the top): it may cover the frames
        DWORD cl = 0;
        DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cl, sizeof cl);
        if (!ctx->seenOurs && !cl && pid != GetCurrentProcessId() && !IsIconic(h)) {
            RECT r{};
            if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) GetWindowRect(h, &r);
            wchar_t cls[128] = {};
            GetClassNameW(h, cls, 127);
            char b[160];
            std::snprintf(b, sizeof b, "{\"pid\":%lu,\"x\":%ld,\"y\":%ld,\"w\":%ld,\"h\":%ld,\"cls\":", pid, r.left, r.top, r.right - r.left,
                          r.bottom - r.top);
            if (r.right - r.left > 0 && r.bottom - r.top > 0) {
                if (!ctx->above.empty()) ctx->above += ",";
                ctx->above += b + Json(Utf8(cls)) + "}";
            }
        }
        return TRUE;
    }
    ctx->seenOurs = true;
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r))) GetWindowRect(h, &r);
    DWORD cloaked = 0;
    DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    wchar_t cls[128] = {}, title[256] = {};
    GetClassNameW(h, cls, 127);
    GetWindowTextW(h, title, 255);
    char b[256];
    std::snprintf(b, sizeof b, "{\"hwnd\":%llu,\"x\":%ld,\"y\":%ld,\"w\":%ld,\"h\":%ld,\"cloaked\":%lu,\"iconic\":%d,\"cls\":",
                  (unsigned long long)(uintptr_t)h, r.left, r.top, r.right - r.left, r.bottom - r.top, cloaked, IsIconic(h) ? 1 : 0);
    if (!ctx->out.empty()) ctx->out += ",";
    ctx->out += b + Json(Utf8(cls)) + ",\"title\":" + Json(Utf8(title)) + "}";
    return TRUE;
}

std::string Windows(DWORD pid)
{
    WinCtx ctx{pid, {}};
    if (pid) EnumWindows(EnumProc, reinterpret_cast<LPARAM>(&ctx));
    return "[" + ctx.out + "],\"above\":[" + ctx.above + "]";
}

std::wstring Quote(const std::wstring& a)
{
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring o = L"\"";
    for (wchar_t c : a) { if (c == L'"') o += L'\\'; o += c; }
    return o + L"\"";
}

} // namespace

int wmain(int argc, wchar_t** argv)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    std::wstring outDir, stopFile;
    int scale = 2;
    double seconds = 20, tailMs = 0;
    DWORD attachPid = 0;
    bool useBackdrop = true;
    int i = 1;
    for (; i < argc; ++i) {
        const std::wstring a = argv[i];
        if (a == L"--") { ++i; break; }
        if (a == L"--no-backdrop") useBackdrop = false;
        else if (a == L"--out" && i + 1 < argc) outDir = argv[++i];
        else if (a == L"--scale" && i + 1 < argc) scale = _wtoi(argv[++i]);
        else if (a == L"--seconds" && i + 1 < argc) seconds = _wtof(argv[++i]);
        else if (a == L"--tail-ms" && i + 1 < argc) tailMs = _wtof(argv[++i]);
        else if (a == L"--stop-file" && i + 1 < argc) stopFile = argv[++i];
        else if (a == L"--pid" && i + 1 < argc) attachPid = DWORD(_wtoi(argv[++i]));
        else { std::fwprintf(stderr, L"framecap: unknown option %s\n", a.c_str()); return 1; }
    }
    if (outDir.empty() || scale < 1 || (i >= argc && !attachPid)) {
        std::fprintf(stderr, "usage: framecap --out <dir> [--scale 2] [--seconds 20] [--tail-ms 0] [--stop-file f] -- <exe> [args]\n");
        return 1;
    }
    CreateDirectoryW(outDir.c_str(), nullptr);
    QueryPerformanceFrequency(&g_freq);

    // Desktop duplication of the primary output.
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    D3D_FEATURE_LEVEL fl;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx))) {
        std::fprintf(stderr, "framecap: D3D11CreateDevice failed\n");
        return 2;
    }
    IDXGIDevice* dxgiDev = nullptr;
    dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDev));
    IDXGIAdapter* adapter = nullptr;
    dxgiDev->GetAdapter(&adapter);
    IDXGIOutput* output = nullptr;
    if (FAILED(adapter->EnumOutputs(0, &output))) { std::fprintf(stderr, "framecap: no output\n"); return 2; }
    IDXGIOutput1* output1 = nullptr;
    output->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void**>(&output1));
    IDXGIOutputDuplication* dup = nullptr;
    if (FAILED(output1->DuplicateOutput(dev, &dup))) { std::fprintf(stderr, "framecap: DuplicateOutput failed\n"); return 2; }
    DXGI_OUTDUPL_DESC dd;
    dup->GetDesc(&dd);
    const int SW = int(dd.ModeDesc.Width), SH = int(dd.ModeDesc.Height);
    const int W = SW / scale, H = SH / scale;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = UINT(SW);
    td.Height = UINT(SH);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* staging = nullptr;
    dev->CreateTexture2D(&td, nullptr, &staging);

    FILE* fb = _wfopen((outDir + L"\\frames.bin").c_str(), L"wb");
    FILE* fi = _wfopen((outDir + L"\\index.jsonl").c_str(), L"wb");
    if (!fb || !fi) { std::fprintf(stderr, "framecap: cannot write to the output folder\n"); return 2; }
    setvbuf(fb, nullptr, _IOFBF, 8 << 20);
    std::vector<uint8_t> pix(size_t(W) * H * 3);
    std::vector<uint32_t> acc(size_t(W) * 3);

    // The pointer goes to the screen's bottom-right corner for the run (no hover effects in the frames), and back.
    POINT cursorBefore{};
    GetCursorPos(&cursorBefore);
    if (useBackdrop) SetCursorPos(SW - 1, SH - 1);

    // Backdrop: a plain full-screen window in the foreground before the launch, so the launched program (started by
    // the foreground process) comes to the front over it, and the frames show nothing of the desktop behind.
    HWND backdrop = nullptr;
    bool foreground = false;
    if (useBackdrop) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.hbrBackground = CreateSolidBrush(RGB(64, 72, 88));
        wc.lpszClassName = L"FramecapBackdrop";
        wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
        RegisterClassW(&wc);
        backdrop = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"framecap", WS_POPUP, 0, 0, SW, SH, nullptr, nullptr,
                                   wc.hInstance, nullptr);
        ShowWindow(backdrop, SW_SHOW);
        // the foreground lock: the process that sent the last input may take the foreground; else share the
        // foreground thread's input state for a moment
        for (int attempt = 0; attempt < 5 && GetForegroundWindow() != backdrop; ++attempt) {
            INPUT in[2]{};
            in[0].type = in[1].type = INPUT_KEYBOARD;
            in[0].ki.wVk = in[1].ki.wVk = VK_MENU;
            in[1].ki.dwFlags = KEYEVENTF_KEYUP;
            SendInput(2, in, sizeof(INPUT));
            SetForegroundWindow(backdrop);
            if (GetForegroundWindow() != backdrop) {
                const DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), nullptr), me = GetCurrentThreadId();
                if (fg && fg != me && AttachThreadInput(me, fg, TRUE)) {
                    BringWindowToTop(backdrop);
                    SetForegroundWindow(backdrop);
                    AttachThreadInput(me, fg, FALSE);
                }
            }
            for (int k = 0; k < 10; ++k) {
                MSG msg;
                while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
                Sleep(10);
            }
        }
        for (int k = 0; k < 30; ++k) {   // ~300 ms more: painted and composed
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
            Sleep(10);
        }
        foreground = GetForegroundWindow() == backdrop;
        std::printf("framecap: backdrop %s\n", foreground ? "in the foreground" : "NOT in the foreground");
        // drain the duplication queue: the first frame recorded is the backdrop
        for (int k = 0; k < 5; ++k) {
            DXGI_OUTDUPL_FRAME_INFO info{};
            IDXGIResource* res = nullptr;
            if (SUCCEEDED(dup->AcquireNextFrame(20, &info, &res))) { res->Release(); dup->ReleaseFrame(); }
        }
    }

    // Launch (inside the loop, once the frame before it is recorded: frame 0 is the screen before the launch).
    DWORD pid = attachPid;
    HANDLE proc = nullptr;
    bool launched = false;
    FILETIME wallAtLaunch{};
    double createdMs = -1;
    auto launch = [&]() -> bool {
        launched = true;
        if (attachPid) {
            QueryPerformanceCounter(&g_t0);
            proc = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, attachPid);
            return true;
        }
        std::wstring cmd;
        for (int k = i; k < argc; ++k) { if (!cmd.empty()) cmd += L' '; cmd += Quote(argv[k]); }
        STARTUPINFOW si{};
        si.cb = sizeof si;
        std::vector<wchar_t> buf(cmd.begin(), cmd.end());
        buf.push_back(0);
        PROCESS_INFORMATION pi{};
        LARGE_INTEGER before;
        QueryPerformanceCounter(&before);
        GetSystemTimePreciseAsFileTime(&wallAtLaunch);
        if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            std::fprintf(stderr, "framecap: CreateProcess failed (%lu)\n", GetLastError());
            return false;
        }
        g_t0 = before;   // t = 0: the moment the launch was asked for
        FILETIME cr{}, ex{}, kt{}, ut{};
        if (GetProcessTimes(pi.hProcess, &cr, &ex, &kt, &ut)) {
            ULARGE_INTEGER a, b;
            a.LowPart = cr.dwLowDateTime; a.HighPart = cr.dwHighDateTime;
            b.LowPart = wallAtLaunch.dwLowDateTime; b.HighPart = wallAtLaunch.dwHighDateTime;
            createdMs = (double(a.QuadPart) - double(b.QuadPart)) / 10000.0;
        }
        pid = pi.dwProcessId;
        proc = pi.hProcess;
        CloseHandle(pi.hThread);
        return true;
    };
    QueryPerformanceCounter(&g_t0);   // before the launch: times since the loop started (frame 0 gets a negative time)
    if (backdrop) { InvalidateRect(backdrop, nullptr, TRUE); UpdateWindow(backdrop); }

    int n = 0;
    double exitMs = -1;
    DWORD exitCode = 0;
    for (;;) {
        if (backdrop) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        if (!launched && (n >= 1 || NowMs() > 1000.0) && !launch()) return 3;
        const double now = NowMs();
        if (now > seconds * 1000.0) break;
        if (exitMs < 0 && proc && WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) {
            exitMs = now;
            GetExitCodeProcess(proc, &exitCode);
        }
        if (exitMs >= 0 && now > exitMs + tailMs) break;
        if (!stopFile.empty() && GetFileAttributesW(stopFile.c_str()) != INVALID_FILE_ATTRIBUTES) break;
        DXGI_OUTDUPL_FRAME_INFO info{};
        IDXGIResource* res = nullptr;
        const HRESULT hr = dup->AcquireNextFrame(8, &info, &res);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) {
            // access lost (mode change, secure desktop): start over
            dup->Release();
            dup = nullptr;
            Sleep(10);
            if (FAILED(output1->DuplicateOutput(dev, &dup))) break;
            continue;
        }
        const double tAcq = NowMs();
        if (info.LastPresentTime.QuadPart != 0 || n == 0) {
            ID3D11Texture2D* tex = nullptr;
            res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&tex));
            ctx->CopyResource(staging, tex);
            tex->Release();
            D3D11_MAPPED_SUBRESOURCE m{};
            if (SUCCEEDED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &m))) {
                // box filter scale x scale -> BGR
                const uint32_t area = uint32_t(scale * scale);
                for (int y = 0; y < H; ++y) {
                    std::fill(acc.begin(), acc.end(), 0u);
                    for (int dy = 0; dy < scale; ++dy) {
                        const uint8_t* row = static_cast<const uint8_t*>(m.pData) + size_t(y * scale + dy) * m.RowPitch;
                        for (int x = 0; x < W; ++x) {
                            const uint8_t* p = row + size_t(x) * scale * 4;
                            uint32_t* a = &acc[size_t(x) * 3];
                            for (int dx = 0; dx < scale; ++dx, p += 4) { a[0] += p[0]; a[1] += p[1]; a[2] += p[2]; }
                        }
                    }
                    uint8_t* o = &pix[size_t(y) * W * 3];
                    for (size_t k = 0; k < acc.size(); ++k) o[k] = uint8_t((acc[k] + area / 2) / area);
                }
                ctx->Unmap(staging, 0);
                fwrite(pix.data(), 1, pix.size(), fb);
                const double tPresent = info.LastPresentTime.QuadPart ? MsOf(info.LastPresentTime.QuadPart) : tAcq;
                char b[160];
                std::snprintf(b, sizeof b, "{\"i\":%d,\"t\":%.2f,\"present\":%.2f,\"acc\":%u,\"wins\":", n, tAcq, tPresent,
                              info.AccumulatedFrames);
                const std::string line = std::string(b) + Windows(exitMs < 0 && launched ? pid : 0) + "}\n";
                fwrite(line.data(), 1, line.size(), fi);
                ++n;
            }
        }
        res->Release();
        dup->ReleaseFrame();
    }
    fclose(fb);
    fclose(fi);
    if (exitMs < 0 && proc && WaitForSingleObject(proc, 0) == WAIT_OBJECT_0) { exitMs = NowMs(); GetExitCodeProcess(proc, &exitCode); }
    FILE* fm = _wfopen((outDir + L"\\meta.json").c_str(), L"wb");
    if (fm) {
        std::fprintf(fm, "{\"screenW\":%d,\"screenH\":%d,\"scale\":%d,\"w\":%d,\"h\":%d,\"frames\":%d,\"pid\":%lu,\"exitMs\":%.2f,\"exitCode\":%lu,\"createdMs\":%.2f,\"foreground\":%s,\"t0Qpc\":%lld,\"qpcFreq\":%lld}\n",
                     SW, SH, scale, W, H, n, pid, exitMs, exitCode, createdMs, foreground ? "true" : "false", (long long)g_t0.QuadPart, (long long)g_freq.QuadPart);
        fclose(fm);
    }
    std::printf("framecap: %d frames %dx%d, exit %lu at %.0f ms\n", n, W, H, exitCode, exitMs);
    if (proc) CloseHandle(proc);
    if (backdrop) DestroyWindow(backdrop);
    if (useBackdrop) SetCursorPos(cursorBefore.x, cursorBefore.y);
    return 0;
}
