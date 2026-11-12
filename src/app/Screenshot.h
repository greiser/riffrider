#pragma once
// Render a window's client area (including native child controls) to a PNG.
// Owned by: app shell. On Windows uses PrintWindow(PW_RENDERFULLCONTENT), which
// works even when the window is covered by other windows.
//
// Dialogs shown over the window (other visible top-level windows of the app) and
// an open popup menu are composited on top at their screen positions, so a
// screenshot shows what the user sees. withMenuBar = the image also covers the
// menu bar strip above the client area (height grows by the menu bar).
class wxWindow;
class wxString;

namespace rm {
// withDialogs = false: the window alone, no dialogs composited over it.
bool SaveWindowScreenshot(wxWindow* win, const wxString& pngPath, bool withMenuBar = false, bool withDialogs = true);
// Round 8: the whole window as it looks on screen (title bar, menu bar, client; the visible frame
// bounds, no invisible resize borders), with open menus and dialogs composited (Windows; elsewhere
// the client area with the menu bar).
bool SaveFrameScreenshot(wxWindow* frame, const wxString& pngPath);
// Size and place the window so its VISIBLE frame is w x h at the screen's top-left (Windows).
void SetVisibleFrameSize(wxWindow* frame, int w, int h);
}
