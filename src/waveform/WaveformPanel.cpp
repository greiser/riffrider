#include "waveform/WaveformPanel.h"

#include <wx/dcbuffer.h>
#include <wx/dcgraph.h>
#include <wx/settings.h>

#include <algorithm>
#include <cmath>

namespace rm {
namespace {
const wxColour kBg(24, 26, 31);
const wxColour kRulerBg(34, 37, 44);
const wxColour kRulerFg(150, 156, 170);
const wxColour kGrid(44, 48, 57);
const wxColour kWave(79, 195, 247);
const wxColour kCenter(60, 66, 78);
const wxColour kPlayhead(255, 82, 82);

wxString FormatTime(double s, bool fine)
{
    const int m = int(s / 60);
    const double sec = s - m * 60;
    return fine ? wxString::Format("%d:%04.1f", m, sec) : wxString::Format("%d:%02d", m, int(sec + 1e-6));
}
} // namespace

WaveformPanel::WaveformPanel(wxWindow* parent)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(FromDIP(wxSize(300, 140)));
    Bind(wxEVT_PAINT, &WaveformPanel::OnPaint, this);
    Bind(wxEVT_SIZE, &WaveformPanel::OnSize, this);
    Bind(wxEVT_LEFT_DOWN, &WaveformPanel::OnMouseDown, this);
    Bind(wxEVT_MOTION, &WaveformPanel::OnMouseMove, this);
    Bind(wxEVT_LEFT_UP, &WaveformPanel::OnMouseUp, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, &WaveformPanel::OnCaptureLost, this);
}

void WaveformPanel::setAudio(AudioDataPtr audio)
{
    m_audio = std::move(audio);
    m_peaks.build(m_audio);
    m_playhead = 0;
    m_loopOn = false;
    zoomToFit();
}

void WaveformPanel::setPlayhead(int64_t frame)
{
    if (frame == m_playhead) return;
    m_playhead = frame;
    Refresh(false);
}

void WaveformPanel::setView(int64_t a, int64_t b)
{
    const int64_t len = m_audio ? m_audio->frames() : 0;
    if (len <= 0) { m_viewStart = m_viewEnd = 0; Refresh(false); return; }
    a = std::clamp<int64_t>(a, 0, len - 1);
    b = std::clamp<int64_t>(b, a + 1, len);
    m_viewStart = a;
    m_viewEnd = b;
    Refresh(false);
}

void WaveformPanel::zoomToFit() { setView(0, m_audio ? m_audio->frames() : 0); }

void WaveformPanel::setLoopOverlay(int64_t a, int64_t b, bool enabled)
{
    m_loopA = a; m_loopB = b; m_loopOn = enabled && b > a;
    Refresh(false);
}

int64_t WaveformPanel::xToFrame(int x) const
{
    const int w = std::max(1, GetClientSize().x);
    return m_viewStart + int64_t(double(x) / w * double(m_viewEnd - m_viewStart));
}

int WaveformPanel::frameToX(int64_t f) const
{
    const int w = GetClientSize().x;
    const double span = double(std::max<int64_t>(1, m_viewEnd - m_viewStart));
    return int(std::lround(double(f - m_viewStart) / span * w));
}

void WaveformPanel::OnSize(wxSizeEvent& e) { Refresh(false); e.Skip(); }

void WaveformPanel::OnPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const wxSize sz = GetClientSize();
    dc.SetBackground(wxBrush(kBg));
    dc.Clear();
    const int rulerH = FromDIP(22);
    const wxRect ruler(0, 0, sz.x, rulerH);
    const wxRect wave(0, rulerH, sz.x, sz.y - rulerH);

    if (!m_audio) {
        dc.SetTextForeground(kRulerFg);
        dc.SetFont(GetFont().Scaled(1.2f));
        const wxString msg = "Open an audio file (File > Open, or drag & drop)";
        const wxSize ts = dc.GetTextExtent(msg);
        dc.DrawText(msg, (sz.x - ts.x) / 2, (sz.y - ts.y) / 2);
        return;
    }
    drawRuler(dc, ruler);
    drawWave(dc, wave);

    // Overlays with alpha need a graphics context.
    wxGCDC gdc(dc);
    auto band = [&](int64_t a, int64_t b, const wxColour& fill, const wxColour& edge) {
        const int x0 = frameToX(a), x1 = frameToX(b);
        if (x1 < 0 || x0 > sz.x) return;
        gdc.SetPen(*wxTRANSPARENT_PEN);
        gdc.SetBrush(wxBrush(fill));
        gdc.DrawRectangle(x0, rulerH, std::max(1, x1 - x0), sz.y - rulerH);
        gdc.SetPen(wxPen(edge, FromDIP(1)));
        gdc.DrawLine(x0, 0, x0, sz.y);
        gdc.DrawLine(x1, 0, x1, sz.y);
    };
    if (m_loopOn) band(m_loopA, m_loopB, wxColour(255, 200, 60, 48), wxColour(255, 200, 60, 200));
    if (m_dragging && m_dragB > m_dragA) band(m_dragA, m_dragB, wxColour(255, 255, 255, 36), wxColour(255, 255, 255, 120));

    const int px = frameToX(m_playhead);
    if (px >= 0 && px <= sz.x) {
        gdc.SetPen(wxPen(kPlayhead, FromDIP(2)));
        gdc.DrawLine(px, 0, px, sz.y);
    }
}

void WaveformPanel::drawRuler(wxDC& dc, const wxRect& r)
{
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(kRulerBg));
    dc.DrawRectangle(r);
    const int sr = m_audio->sampleRate;
    const double secPerPx = double(m_viewEnd - m_viewStart) / sr / std::max(1, r.width);
    static const double steps[] = {0.01, 0.02, 0.05, 0.1, 0.25, 0.5, 1, 2, 5, 10, 15, 30, 60, 120, 300, 600};
    double step = steps[std::size(steps) - 1];
    for (double s : steps) if (s / secPerPx >= FromDIP(70)) { step = s; break; }
    const bool fine = step < 1.0;
    dc.SetFont(GetFont().Scaled(0.85f));
    dc.SetTextForeground(kRulerFg);
    const double t0 = double(m_viewStart) / sr, t1 = double(m_viewEnd) / sr;
    for (double t = std::ceil(t0 / step) * step; t <= t1; t += step) {
        const int x = frameToX(int64_t(std::llround(t * sr)));
        dc.SetPen(wxPen(kRulerFg));
        dc.DrawLine(x, r.GetBottom() - FromDIP(6), x, r.GetBottom());
        dc.DrawText(FormatTime(t, fine), x + FromDIP(3), r.y + FromDIP(3));
        dc.SetPen(wxPen(kGrid));
        dc.DrawLine(x, r.GetBottom() + 1, x, GetClientSize().y);
    }
}

void WaveformPanel::drawWave(wxDC& dc, const wxRect& r)
{
    const int mid = r.y + r.height / 2;
    const double half = r.height * 0.46;
    dc.SetPen(wxPen(kCenter));
    dc.DrawLine(r.x, mid, r.GetRight(), mid);
    dc.SetPen(wxPen(kWave));
    const double fpp = double(m_viewEnd - m_viewStart) / std::max(1, r.width);
    for (int x = 0; x < r.width; ++x) {
        const int64_t f0 = m_viewStart + int64_t(x * fpp);
        const int64_t f1 = std::max(f0 + 1, m_viewStart + int64_t((x + 1) * fpp));
        float mn, mx;
        m_peaks.range(f0, f1, mn, mx);
        const int y0 = mid - int(std::lround(mx * half));
        const int y1 = mid - int(std::lround(mn * half));
        dc.DrawLine(r.x + x, y0, r.x + x, y1 + 1);
    }
}

void WaveformPanel::OnMouseDown(wxMouseEvent& e)
{
    if (!m_audio) return;
    SetFocus();
    m_dragging = true;
    m_dragX0 = e.GetX();
    m_dragA = m_dragB = xToFrame(e.GetX());
    if (!HasCapture()) CaptureMouse();
}

void WaveformPanel::OnMouseMove(wxMouseEvent& e)
{
    if (!m_dragging) return;
    const int64_t f0 = xToFrame(m_dragX0), f1 = xToFrame(e.GetX());
    m_dragA = std::min(f0, f1);
    m_dragB = std::max(f0, f1);
    Refresh(false);
}

void WaveformPanel::OnMouseUp(wxMouseEvent& e)
{
    if (!m_dragging) return;
    m_dragging = false;
    if (HasCapture()) ReleaseMouse();
    if (std::abs(e.GetX() - m_dragX0) < FromDIP(4)) {
        if (onSeek) onSeek(xToFrame(e.GetX()));
    } else if (onRangeSelected) {
        onRangeSelected(m_dragA, m_dragB);
    }
    Refresh(false);
}

void WaveformPanel::OnCaptureLost(wxMouseCaptureLostEvent&) { m_dragging = false; Refresh(false); }

} // namespace rm
