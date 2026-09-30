#pragma once
// Render a window's client area (including native child controls) to a PNG.
// Owned by: app shell. On Windows uses PrintWindow(PW_RENDERFULLCONTENT), which
// works even when the window is covered by other windows.
class wxWindow;
class wxString;

namespace rm {
bool SaveWindowScreenshot(wxWindow* win, const wxString& pngPath);
}
