#include "waveform/WaveformPanel.h"
#include "app/AppContext.h"

#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/event.h>
#include <wx/graphics.h>
#include <wx/image.h>
#include <wx/settings.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numeric>

namespace rm {
namespace wc = wavecolors;

namespace {

long long NowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

struct Ticks {
    double major = 1, minor = 0.2;
    int div = 5;
    int decimals = 0;
};

Ticks ChooseTicks(double secPerPx, double minMajorPx)
{
    struct S { double step; int div; };
    static const S steps[] = {
        {0.0001, 5}, {0.0002, 4}, {0.0005, 5}, {0.001, 5}, {0.002, 4}, {0.005, 5}, {0.01, 5}, {0.02, 4},
        {0.05, 5}, {0.1, 5}, {0.2, 4}, {0.5, 5}, {1, 5}, {2, 4}, {5, 5}, {10, 5}, {15, 3}, {30, 6},
        {60, 4}, {120, 4}, {300, 5}, {600, 6}};
    Ticks t;
    const S* pick = &steps[std::size(steps) - 1];
    for (const S& s : steps) if (s.step / secPerPx >= minMajorPx) { pick = &s; break; }
    t.major = pick->step;
    t.div = pick->div;
    t.minor = pick->step / pick->div;
    t.decimals = t.major < 1.0 ? int(std::ceil(-std::log10(t.major) - 1e-9)) : 0;
    return t;
}

wxString FormatTime(double t, int decimals)
{
    if (t < 0) t = 0;
    long long scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    const long long units = std::llround(t * double(scale));
    const long long perMin = 60 * scale;
    const long long m = units / perMin;
    const long long rem = units - m * perMin;
    const long long sec = rem / scale, frac = rem % scale;
    if (decimals == 0) return wxString::Format("%lld:%02lld", m, sec);
    return wxString::Format("%lld:%02lld.%0*lld", m, sec, decimals, frac);
}

wxColour Alpha(const wxColour& c, int a) { return wxColour(c.Red(), c.Green(), c.Blue(), (unsigned char)a); }

double Percentile(std::vector<double> v, double p)
{
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, size_t(p * double(v.size() - 1) + 0.5));
    return v[i];
}

enum { BTN_OUT = 1, BTN_IN, BTN_FIT, BTN_SEL, BTN_FOLLOW, BTN_STYLE };

} // namespace

WaveformPanel::WaveformPanel(wxWindow* parent)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS),
      m_anim(this)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(FromDIP(wxSize(360, 220)));
    Bind(wxEVT_PAINT, &WaveformPanel::OnPaint, this);
    Bind(wxEVT_SIZE, &WaveformPanel::OnSize, this);
    Bind(wxEVT_LEFT_DOWN, &WaveformPanel::OnMouseDown, this);
    Bind(wxEVT_LEFT_DCLICK, &WaveformPanel::OnDoubleClick, this);
    Bind(wxEVT_MOTION, &WaveformPanel::OnMouseMove, this);
    Bind(wxEVT_LEFT_UP, &WaveformPanel::OnMouseUp, this);
    Bind(wxEVT_MIDDLE_DOWN, &WaveformPanel::OnOtherDown, this);
    Bind(wxEVT_RIGHT_DOWN, &WaveformPanel::OnOtherDown, this);
    Bind(wxEVT_MIDDLE_UP, &WaveformPanel::OnOtherUp, this);
    Bind(wxEVT_RIGHT_UP, &WaveformPanel::OnOtherUp, this);
    Bind(wxEVT_LEAVE_WINDOW, &WaveformPanel::OnLeave, this);
    Bind(wxEVT_MOUSEWHEEL, &WaveformPanel::OnWheel, this);
    Bind(wxEVT_KEY_DOWN, &WaveformPanel::OnKey, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, &WaveformPanel::OnCaptureLost, this);
    Bind(wxEVT_TIMER, &WaveformPanel::OnAnimTimer, this, m_anim.GetId());
    if (EnableTouchEvents(wxTOUCH_ZOOM_GESTURE | wxTOUCH_PAN_GESTURES)) {
        Bind(wxEVT_GESTURE_ZOOM, &WaveformPanel::OnZoomGesture, this);
        Bind(wxEVT_GESTURE_PAN, &WaveformPanel::OnPanGesture, this);
    }
    SetToolTip("Wheel: zoom  |  Shift+wheel / right-drag: scroll  |  drag: select loop  |  "
               "Z: zoom to selection  |  F: fit  |  Alt+wheel: amplitude");
}

WaveformPanel::~WaveformPanel() { m_anim.Stop(); }

// ---------------------------------------------------------------- model / view

void WaveformPanel::setAudio(AudioDataPtr audio)
{
    m_audio = std::move(audio);
    m_peaks.build(m_audio);
    m_playhead = 0;
    m_loopOn = false;
    m_hasSel = false;
    m_vzoom = 1.0;
    m_waveKey = {};
    m_ovKey = {};
    zoomToFit();
}

void WaveformPanel::setPlayhead(int64_t frame)
{
    if (frame == m_playhead) return;
    const int64_t prev = m_playhead;
    m_playhead = frame;
    if (m_follow && m_audio && m_drag == Drag::None && AppContext::Get().engine().isPlaying()) {
        // Page-style follow (as in Audition): when the playhead runs off the
        // visible window, flip to the next page. Only when it was on screen
        // before, so a user who scrolled away is not dragged back.
        const double s = m_animating ? m_ts : m_vs, e = m_animating ? m_te : m_ve;
        const double span = e - s;
        const bool wasVisible = double(prev) >= s && double(prev) <= e;
        if (wasVisible && (double(frame) > e - span * 0.005 || double(frame) < s)) {
            const double ns = double(frame) > e - span * 0.005 ? double(frame) - span * 0.03 : double(frame) - span * 0.1;
            setViewExact(ns, ns + span, false);
        }
    }
    Refresh(false);
}

void WaveformPanel::setView(int64_t a, int64_t b) { setViewExact(double(a), double(b), false); }

void WaveformPanel::zoomToFit() { setViewExact(0, m_audio ? double(m_audio->frames()) : 0, false); }

void WaveformPanel::setLoopOverlay(int64_t a, int64_t b, bool enabled)
{
    m_loopA = a; m_loopB = b; m_loopOn = enabled && b > a;
    Refresh(false);
}

void WaveformPanel::setSelection(int64_t a, int64_t b)
{
    m_selA = std::min(a, b); m_selB = std::max(a, b);
    m_hasSel = m_selB > m_selA;
    Refresh(false);
}

void WaveformPanel::setStyle(WaveStyle s) { m_style = s; Refresh(false); }

void WaveformPanel::setVerticalZoom(double z) { m_vzoom = std::clamp(z, 1.0, 16.0); Refresh(false); }

double WaveformPanel::minSpanFrames() const
{
    // Deepest zoom: ~48 px per sample.
    return std::max(8.0, layout().waveW / 48.0);
}

void WaveformPanel::clampView(double& s, double& e) const
{
    const double len = m_audio ? double(m_audio->frames()) : 0;
    if (len <= 0) { s = e = 0; return; }
    double span = std::clamp(e - s, std::min(len, minSpanFrames()), len);
    if (!std::isfinite(span)) span = len;
    s = std::clamp(s, 0.0, len - span);
    e = s + span;
}

void WaveformPanel::applyView(double s, double e)
{
    m_vs = s; m_ve = e;
    Refresh(false);
}

void WaveformPanel::setViewExact(double s, double e, bool animate)
{
    clampView(s, e);
    m_ts = s; m_te = e;
    if (!animate || !IsShownOnScreen()) {
        m_animating = false;
        m_anim.Stop();
        applyView(s, e);
        return;
    }
    // (Re)start a fixed-length ease-out from wherever the view is now, so
    // repeated wheel notches chain smoothly without a long settling tail.
    m_as = m_vs; m_ae = m_ve;
    m_animT = 0;
    if (!m_animating) {
        m_animating = true;
        m_animLastUs = NowUs();
        m_anim.Start(8);
    }
}

void WaveformPanel::OnAnimTimer(wxTimerEvent&)
{
    const long long now = NowUs();
    const double dt = std::clamp((now - m_animLastUs) / 1e6, 0.001, 0.1);
    m_animLastUs = now;
    stepAnimation(dt);
}

void WaveformPanel::stepAnimation(double dt)
{
    if (!m_animating) return;
    constexpr double kDuration = 0.16;   // seconds
    m_animT += dt;
    const double u = std::min(1.0, m_animT / kDuration);
    const double k = 1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u);   // ease-out cubic
    double s = m_as + (m_ts - m_as) * k, e = m_ae + (m_te - m_ae) * k;
    if (u >= 1.0) {
        s = m_ts; e = m_te;
        m_animating = false;
        m_anim.Stop();
    }
    applyView(s, e);
}

void WaveformPanel::zoomBy(double factor, double anchor, bool animate)
{
    if (!m_audio || factor <= 0) return;
    const double s = m_animating ? m_ts : m_vs, e = m_animating ? m_te : m_ve;
    const double span = e - s;
    const double fx = span > 0 ? std::clamp((anchor - s) / span, 0.0, 1.0) : 0.5;
    double ns = span / factor;
    const double len = double(m_audio->frames());
    ns = std::clamp(ns, std::min(len, minSpanFrames()), len);
    const double st = anchor - fx * ns;
    setViewExact(st, st + ns, animate);
}

void WaveformPanel::panBy(double frac, bool animate)
{
    if (!m_audio) return;
    const double s = m_animating ? m_ts : m_vs, e = m_animating ? m_te : m_ve;
    const double d = (e - s) * frac;
    setViewExact(s + d, e + d, animate);
}

void WaveformPanel::zoomToSelection()
{
    int64_t a = 0, b = 0;
    if (m_hasSel) { a = m_selA; b = m_selB; }
    else if (m_loopB > m_loopA) { a = m_loopA; b = m_loopB; }
    else return;
    const double pad = double(b - a) * 0.04;
    setViewExact(double(a) - pad, double(b) + pad, true);
}

void WaveformPanel::centerOnPlayhead()
{
    const double span = (m_animating ? m_te - m_ts : m_ve - m_vs);
    setViewExact(double(m_playhead) - span / 2, double(m_playhead) + span / 2, true);
}

// ---------------------------------------------------------------- geometry

WaveformPanel::Layout WaveformPanel::layout() const
{
    Layout L;
    const wxSize sz = GetClientSize();
    const int ovH = FromDIP(48), rulerH = FromDIP(26), statusH = FromDIP(28), gutterW = FromDIP(38);
    L.waveW = std::max(1, sz.x - gutterW);
    L.overview = wxRect(0, 0, L.waveW, ovH);
    L.ruler = wxRect(0, ovH, L.waveW, rulerH);
    const int lanesH = std::max(10, sz.y - ovH - rulerH - statusH);
    L.lanes = wxRect(0, ovH + rulerH, L.waveW, lanesH);
    L.gutter = wxRect(L.waveW, 0, sz.x - L.waveW, ovH + rulerH + lanesH);
    L.status = wxRect(0, ovH + rulerH + lanesH, sz.x, std::max(0, sz.y - (ovH + rulerH + lanesH)));
    return L;
}

WaveformPanel::Hit WaveformPanel::hitTest(const wxPoint& p) const
{
    const Layout L = layout();
    if (L.overview.Contains(p)) return Hit::Overview;
    if (L.ruler.Contains(p)) return Hit::Ruler;
    if (L.lanes.Contains(p)) return Hit::Lanes;
    if (L.status.Contains(p)) return Hit::Status;
    return Hit::None;
}

wxRect WaveformPanel::waveArea() const { return layout().lanes; }

double WaveformPanel::fpp() const { return (m_ve - m_vs) / std::max(1, layout().waveW); }
double WaveformPanel::xToFrameD(double x) const { return m_vs + x * fpp(); }
double WaveformPanel::frameToXD(double f) const { const double k = fpp(); return k > 0 ? (f - m_vs) / k : 0; }

int64_t WaveformPanel::xToFrame(int x) const
{
    const double f = xToFrameD(double(x));
    const int64_t len = m_audio ? m_audio->frames() : 0;
    return std::clamp<int64_t>(int64_t(std::llround(f)), 0, len);
}

int WaveformPanel::frameToX(int64_t f) const
{
    const double x = frameToXD(double(f));
    return int(std::lround(std::clamp(x, -1e6, 1e6)));
}

double WaveformPanel::ovFrameToX(double f, const Layout& L) const
{
    const double len = m_audio ? double(m_audio->frames()) : 1;
    return L.overview.x + f / std::max(1.0, len) * L.overview.width;
}

double WaveformPanel::ovXToFrame(double x, const Layout& L) const
{
    const double len = m_audio ? double(m_audio->frames()) : 0;
    return std::clamp((x - L.overview.x) / std::max(1, L.overview.width) * len, 0.0, len);
}

// ---------------------------------------------------------------- rendering

bool WaveformPanel::ensureOverview(const Layout& L)
{
    const int h = L.overview.height - FromDIP(8);
    OvKey k{L.overview.width, h, int(m_style), m_audio.get()};
    if (m_ovBmp.IsOk() && k.w == m_ovKey.w && k.h == m_ovKey.h && k.style == m_ovKey.style && k.audio == m_ovKey.audio) return false;
    WaveRasterParams p;
    p.peaks = &m_peaks;
    p.width = k.w; p.height = std::max(4, h);
    p.viewStart = 0;
    p.framesPerPixel = double(m_audio->frames()) / std::max(1, k.w);
    p.style = m_style;
    p.lanes.push_back(WaveLane{0, p.height, -1});
    p.overview = true;
    const auto st = RasterizeWave(p, m_ovBmp);
    m_stats.overviewMs = st.summarizeMs + st.fillMs;
    // pre-dimmed copy: drawn under the whole strip, the visible window is then
    // blitted from the bright one (no per-frame alpha blending)
    wxImage img = m_ovBmp.ConvertToImage();
    unsigned char* d = img.GetData();
    const wxColour bg = wc::kBg;
    for (int i = 0, n = img.GetWidth() * img.GetHeight(); i < n; ++i, d += 3) {
        d[0] = (unsigned char)(bg.Red() + (d[0] - bg.Red()) * 0.42);
        d[1] = (unsigned char)(bg.Green() + (d[1] - bg.Green()) * 0.42);
        d[2] = (unsigned char)(bg.Blue() + (d[2] - bg.Blue()) * 0.42);
    }
    m_ovDim = wxBitmap(img, 24);
    m_ovKey = k;
    return true;
}

bool WaveformPanel::ensureWave(const Layout& L)
{
    const bool selIsLoop = m_hasSel && m_selA == m_loopA && m_selB == m_loopB;
    const bool showSel = (m_drag == Drag::Select && m_dragMoved) || (m_hasSel && !selIsLoop);
    WaveKey k{m_vs, m_ve, L.lanes.width, L.lanes.height, int(m_style), m_vzoom, m_audio.get(),
              m_loopA, m_loopB, m_loopB > m_loopA ? (m_loopOn ? 1 : 2) : 0, showSel ? m_selA : 0, showSel ? m_selB : 0};
    if (m_waveBmp.IsOk() && k.vs == m_waveKey.vs && k.ve == m_waveKey.ve && k.w == m_waveKey.w && k.h == m_waveKey.h &&
        k.style == m_waveKey.style && k.vz == m_waveKey.vz && k.audio == m_waveKey.audio && k.loopA == m_waveKey.loopA &&
        k.loopB == m_waveKey.loopB && k.loopMode == m_waveKey.loopMode && k.selA == m_waveKey.selA && k.selB == m_waveKey.selB) {
        m_stats.rasterized = false;
        m_stats.rasterMs = 0;
        return false;
    }
    WaveRasterParams p;
    p.peaks = &m_peaks;
    p.width = L.lanes.width; p.height = L.lanes.height;
    p.viewStart = m_vs;
    p.framesPerPixel = fpp();
    p.vzoom = m_vzoom;
    p.style = m_style;
    const int gap = FromDIP(3);
    const int nch = std::max(1, m_peaks.channels());
    if (nch >= 2) {
        const int h0 = (p.height - gap) / 2;
        p.lanes.push_back(WaveLane{0, h0, 0});
        p.lanes.push_back(WaveLane{h0 + gap, p.height - h0 - gap, 1});
    } else {
        p.lanes.push_back(WaveLane{0, p.height, 0});
    }
    // time grid (major/minor ruler ticks continue through the lanes)
    const int sr = m_audio->sampleRate;
    const Ticks t = ChooseTicks(fpp() / sr, FromDIP(96));
    p.gridColumns.assign(size_t(p.width), 0);
    const double t0 = m_vs / sr, t1 = m_ve / sr;
    const double minorPx = t.minor * sr / fpp();
    for (long long i = (long long)std::ceil(t0 / t.minor); double(i) * t.minor <= t1; ++i) {
        const bool major = i % t.div == 0;
        if (!major && minorPx < FromDIP(10)) continue;
        const int x = int(std::floor(frameToXD(double(i) * t.minor * sr)));
        if (x >= 0 && x < p.width) p.gridColumns[size_t(x)] = major ? 1 : 2;
    }
    // loop / selection tints (cheaper here than alpha-blending a full-height
    // rectangle through GDI+ on every frame)
    if (k.loopMode || k.selB > k.selA) {
        p.tint.assign(size_t(p.width), 0);
        auto mark = [&](int64_t a, int64_t b, uint8_t bit) {
            const int x0 = int(std::clamp(std::floor(frameToXD(double(a))), 0.0, double(p.width)));
            const int x1 = int(std::clamp(std::ceil(frameToXD(double(b))), 0.0, double(p.width)));
            for (int x = x0; x < x1; ++x) p.tint[size_t(x)] |= bit;
        };
        if (k.loopMode) {   // dim what is OUTSIDE the loop so the looped passage stays vivid
            mark(std::numeric_limits<int64_t>::min() / 4, k.loopA, k.loopMode == 1 ? 1 : 2);
            mark(k.loopB, std::numeric_limits<int64_t>::max() / 4, k.loopMode == 1 ? 1 : 2);
        }
        if (k.selB > k.selA) mark(k.selA, k.selB, 4);
    }
    const auto st = RasterizeWave(p, m_waveBmp);
    m_stats.rasterized = true;
    m_stats.rasterMs = st.summarizeMs + st.fillMs;
    m_stats.lineMode = st.lineMode;
    m_waveKey = k;
    return true;
}

void WaveformPanel::drawRuler(wxDC& dc, const Layout& L)
{
    const wxRect r = L.ruler;
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(wc::kRulerBg));
    dc.DrawRectangle(r);
    dc.SetPen(wxPen(wc::kGridMajor));
    dc.DrawLine(r.x, r.GetBottom(), r.GetRight() + 1, r.GetBottom());
    dc.DrawLine(r.x, r.y, r.GetRight() + 1, r.y);
    const int sr = m_audio->sampleRate;
    const Ticks t = ChooseTicks(fpp() / sr, FromDIP(96));
    const double minorPx = t.minor * sr / fpp();
    wxFont f = GetFont();
    f.SetPointSize(8);
    dc.SetFont(f);
    dc.SetTextForeground(wc::kText);
    const double t0 = m_vs / sr, t1 = m_ve / sr;
    const wxPen majorPen(wxColour(120, 128, 146)), minorPen(wxColour(70, 77, 92));
    const int bottom = r.GetBottom();
    const int textH = dc.GetCharHeight();
    for (long long i = (long long)std::floor(t0 / t.minor); double(i) * t.minor <= t1 + t.minor; ++i) {
        const double ts = double(i) * t.minor;
        const int x = int(std::floor(frameToXD(ts * sr)));
        if (x < -200 || x > r.GetRight() + 1) continue;
        if (i % t.div == 0) {
            dc.SetPen(majorPen);
            dc.DrawLine(x, bottom - FromDIP(9), x, bottom);
            dc.DrawText(FormatTime(ts, t.decimals), x + FromDIP(4), r.y + (r.height - textH) / 2 - FromDIP(2));
        } else if (minorPx >= FromDIP(6)) {
            dc.SetPen(minorPen);
            dc.DrawLine(x, bottom - FromDIP(4), x, bottom);
        }
    }
}

void WaveformPanel::drawGutter(wxDC& dc, const Layout& L)
{
    const wxRect g = L.gutter;
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(wc::kPanel));
    dc.DrawRectangle(g);
    dc.SetPen(wxPen(wc::kGridMajor));
    dc.DrawLine(g.x, g.y, g.x, g.GetBottom() + 1);
    wxFont f = GetFont();
    f.SetPointSize(7);
    dc.SetFont(f);
    dc.SetTextForeground(wc::kTextDim);
    // header in the ruler row
    {
        const wxString s = "dB";
        const wxSize ts = dc.GetTextExtent(s);
        dc.DrawText(s, g.x + (g.width - ts.x) / 2, L.ruler.y + (L.ruler.height - ts.y) / 2);
    }
    const int nch = std::max(1, m_peaks.channels());
    const int gap = FromDIP(3);
    const int h0 = nch >= 2 ? (L.lanes.height - gap) / 2 : L.lanes.height;
    struct LaneY { int top, h; };
    std::vector<LaneY> lanes{{L.lanes.y, h0}};
    if (nch >= 2) lanes.push_back({L.lanes.y + h0 + gap, L.lanes.height - h0 - gap});
    static const double dbs[] = {0, -3, -6, -9, -12, -18, -24, -30, -36, -48};
    const int th = dc.GetCharHeight();
    for (const auto& ln : lanes) {
        const double mid = ln.top + ln.h * 0.5, half = ln.h * 0.46;
        dc.SetPen(wxPen(wc::kCenter));
        std::vector<double> placed{mid};
        auto label = [&](double y, const wxString& s) {
            const wxSize ts = dc.GetTextExtent(s);
            dc.DrawLine(g.x, int(y), g.x + FromDIP(4), int(y));
            dc.DrawText(s, g.GetRight() - ts.x - FromDIP(4), int(y - th / 2.0));
        };
        label(mid, wxString::FromUTF8("-\xE2\x88\x9E"));
        for (double db : dbs) {
            const double a = std::pow(10.0, db / 20.0) * m_vzoom;
            if (a > 1.02) continue;
            const double yTop = mid - a * half;
            bool ok = yTop > ln.top + th * 0.5 - 1;
            for (double py : placed) if (std::abs(py - yTop) < th * (py == mid ? 2.2 : 1.5)) ok = false;
            if (!ok) continue;
            placed.push_back(yTop);
            const wxString s = db == 0 ? wxString("0") : wxString::Format("%g", db);
            label(yTop, s);
            label(2 * mid - yTop, s);
        }
    }
}

std::vector<WaveformPanel::Button> WaveformPanel::buttons(const Layout& L) const
{
    std::vector<Button> out;
    wxFont f = GetFont();
    f.SetPointSize(8);
    struct Def { int id; wxString label; bool active; };
    const Def defs[] = {
        {BTN_STYLE, m_style == WaveStyle::Spectral ? "Spectral" : "Classic", false},
        {BTN_FOLLOW, "Follow", m_follow},
        {BTN_SEL, "Zoom to loop", false},
        {BTN_FIT, "Fit", false},
        {BTN_OUT, wxString::FromUTF8("\xE2\x88\x92"), false},
        {BTN_IN, "+", false},
    };
    const int h = L.status.height - FromDIP(8);
    int x = L.status.GetRight() - FromDIP(6);
    for (int i = int(std::size(defs)) - 1; i >= 0; --i) {
        int tw = 0, th = 0;
        GetTextExtent(defs[i].label, &tw, &th, nullptr, nullptr, &f);
        const int w = std::max(FromDIP(26), tw + FromDIP(16));
        x -= w;
        out.push_back(Button{wxRect(x, L.status.y + FromDIP(4), w, h), defs[i].id, defs[i].label, defs[i].active});
        x -= FromDIP(4);
    }
    return out;
}

void WaveformPanel::onButton(int id)
{
    const double center = 0.5 * ((m_animating ? m_ts : m_vs) + (m_animating ? m_te : m_ve));
    const bool phVisible = double(m_playhead) >= m_vs && double(m_playhead) <= m_ve;
    const double anchor = phVisible ? double(m_playhead) : center;
    switch (id) {
    case BTN_IN: zoomBy(2.0, anchor, true); break;
    case BTN_OUT: zoomBy(0.5, anchor, true); break;
    case BTN_FIT: setViewExact(0, m_audio ? double(m_audio->frames()) : 0, true); break;
    case BTN_SEL: zoomToSelection(); break;
    case BTN_FOLLOW: m_follow = !m_follow; break;
    case BTN_STYLE: setStyle(m_style == WaveStyle::Spectral ? WaveStyle::Classic : WaveStyle::Spectral); break;
    }
    Refresh(false);
}

void WaveformPanel::drawStatus(wxDC& dc, const Layout& L)
{
    const wxRect r = L.status;
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(wc::kPanel));
    dc.DrawRectangle(r);
    dc.SetPen(wxPen(wc::kGridMajor));
    dc.DrawLine(r.x, r.y, r.GetRight() + 1, r.y);
    wxFont f = GetFont();
    f.SetPointSize(8);
    dc.SetFont(f);
    const int sr = m_audio->sampleRate;
    const double span = (m_ve - m_vs) / sr;
    const int dec = span < 0.1 ? 4 : 3;
    const double zoom = double(m_audio->frames()) / std::max(1e-9, m_ve - m_vs);
    const double k = fpp();
    wxString density;
    if (k >= 1.0) density = wxString::Format("%s samples / px", k >= 100 ? wxString::Format("%.0f", k) : wxString::Format("%.1f", k));
    else density = wxString::Format("%.1f px / sample", 1.0 / k);
    int x = r.x + FromDIP(10);
    const int ty = r.y + (r.height - dc.GetCharHeight()) / 2;
    auto put = [&](const wxString& s, const wxColour& c, int gapAfter) {
        dc.SetTextForeground(c);
        dc.DrawText(s, x, ty);
        x += dc.GetTextExtent(s).x + gapAfter;
    };
    put("View", wc::kTextDim, FromDIP(6));
    put(FormatTime(m_vs / sr, dec) + wxString::FromUTF8("  \xE2\x80\x93  ") + FormatTime(m_ve / sr, dec), wc::kText, FromDIP(8));
    put(wxString::Format("(%s s)", span >= 10 ? wxString::Format("%.1f", span) : wxString::Format("%.3f", span)), wc::kTextDim, FromDIP(22));
    put("Zoom", wc::kTextDim, FromDIP(6));
    put(zoom >= 10 ? wxString::Format("%.0fx", zoom) : wxString::Format("%.1fx", zoom), wc::kText, FromDIP(8));
    put(density, wc::kTextDim, FromDIP(22));
    if (m_hoverX >= 0 && (m_hoverHit == Hit::Lanes || m_hoverHit == Hit::Ruler)) {
        put("Cursor", wc::kTextDim, FromDIP(6));
        put(FormatTime(xToFrameD(m_hoverX) / sr, dec), wc::kText, FromDIP(22));
    }
    if (m_vzoom > 1.0001) {
        put("Amplitude", wc::kTextDim, FromDIP(6));
        put(wxString::Format("x%.1f", m_vzoom), wc::kText, FromDIP(22));
    }
}

// Static overlays: everything that depends on the view, loop and selection but
// not on the playhead / pointer. Drawn once into the cached base layer.
void WaveformPanel::drawOverlays(wxDC& dc, const Layout& L)
{
    // Plain GDI (a GDI+ context costs ~1 ms per frame to create); nothing here
    // needs alpha: loop / selection shading is baked into the lane raster.
    const double len = double(m_audio->frames());
    const int top = L.ruler.y, laneTop = L.lanes.y, bottom = L.lanes.GetBottom() + 1;
    const int W = L.waveW;
    auto clampX = [&](double x) { return int(std::lround(std::clamp(x, -4.0, W + 4.0))); };
    const wxColour loopCol = m_loopOn ? wc::kLoop : wxColour(128, 104, 64);

    // ---- overview: loop bar + visible-window frame
    {
        const wxRect o = L.overview;
        const int ox0 = int(std::floor(ovFrameToX(m_vs, L)));
        const int ox1 = std::max(int(std::ceil(ovFrameToX(m_ve, L))), ox0 + 2);
        const int oy = o.y + FromDIP(4), oh = o.height - FromDIP(8);
        if (m_loopB > m_loopA) {
            const int a = int(ovFrameToX(double(m_loopA), L)), b = int(std::ceil(ovFrameToX(double(m_loopB), L)));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(loopCol));
            dc.DrawRectangle(a, o.GetBottom() - FromDIP(3), std::max(2, b - a), FromDIP(3));
        }
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.SetPen(wxPen(wxColour(226, 234, 250), 1));
        dc.DrawRoundedRectangle(ox0, oy, ox1 - ox0, oh, FromDIP(3));
        if (ox1 - ox0 > FromDIP(14)) {
            dc.SetPen(wxPen(wxColour(170, 180, 200), 1));
            const int gy0 = oy + oh * 35 / 100, gy1 = oy + oh * 65 / 100;
            dc.DrawLine(ox0 + FromDIP(3), gy0, ox0 + FromDIP(3), gy1);
            dc.DrawLine(ox1 - FromDIP(4), gy0, ox1 - FromDIP(4), gy1);
        }
        dc.SetPen(wxPen(wc::kGridMajor, 1));
        dc.DrawLine(0, o.GetBottom(), W, o.GetBottom());
    }

    // ---- loop region: bar + handles on the ruler, edge lines through the lanes
    if (m_loopB > m_loopA) {
        const int a = clampX(frameToXD(double(m_loopA))), b = clampX(frameToXD(double(m_loopB)));
        if (b > 0 && a < W) {
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(loopCol));
            dc.DrawRectangle(a, L.ruler.GetBottom() - FromDIP(4) + 1, std::max(1, b - a), FromDIP(4));
            dc.SetPen(wxPen(loopCol, 1));
            dc.DrawLine(a, top, a, bottom);
            dc.DrawLine(b - 1, top, b - 1, bottom);
            const int hs = FromDIP(8), ry = L.ruler.y + 1;
            const wxPoint pa[] = {wxPoint(a, ry), wxPoint(a + hs, ry), wxPoint(a, ry + hs)};
            const wxPoint pb[] = {wxPoint(b - 1, ry), wxPoint(b - 1 - hs, ry), wxPoint(b - 1, ry + hs)};
            dc.DrawPolygon(3, pa);
            dc.DrawPolygon(3, pb);
        }
    }

    // ---- selection edges (current drag, or last selection when it is not the loop)
    const bool selIsLoop = m_hasSel && m_selA == m_loopA && m_selB == m_loopB;
    if ((m_drag == Drag::Select && m_dragMoved) || (m_hasSel && !selIsLoop)) {
        const int a = clampX(frameToXD(double(m_selA))), b = clampX(frameToXD(double(m_selB)));
        dc.SetPen(wxPen(wxColour(170, 196, 235), 1));
        dc.DrawLine(a, laneTop, a, bottom);
        dc.DrawLine(b - 1, laneTop, b - 1, bottom);
    }

    const int nch = std::max(1, m_peaks.channels());
    const int gap = FromDIP(3);
    const int h0 = nch >= 2 ? (L.lanes.height - gap) / 2 : L.lanes.height;

    // ---- sample dots at deep zoom (anti-aliased: the only GDI+ use)
    const double k = fpp();
    if (k > 0 && 1.0 / k >= FromDIP(7)) {
        std::unique_ptr<wxGraphicsContext> gc;
        if (auto* mdc = wxDynamicCast(&dc, wxMemoryDC)) gc.reset(wxGraphicsContext::Create(*mdc));
        if (gc) {
            gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
            const float* smp = m_audio->samples.data();
            const int ch = m_audio->channels;
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(wxColour(235, 250, 255, 235)));
            const double rad = std::min(3.2, 0.9 + 0.08 / k);
            for (int c = 0; c < nch; ++c) {
                const double lt = L.lanes.y + (c == 0 ? 0 : h0 + gap);
                const double lh = c == 0 ? h0 : L.lanes.height - h0 - gap;
                const double mid = lt + lh * 0.5, half = lh * 0.46;
                for (int64_t i = std::max<int64_t>(0, int64_t(std::floor(m_vs))); i <= int64_t(std::ceil(m_ve)) && i < int64_t(len); ++i) {
                    const double x = frameToXD(double(i));
                    const double v = std::clamp(double(smp[i * ch + std::min(c, ch - 1)]) * m_vzoom, -1.06, 1.06);
                    gc->DrawEllipse(x - rad, mid - v * half - rad, 2 * rad, 2 * rad);
                }
            }
        }
    }

    // ---- channel badges
    wxFont bf = GetFont().Bold();
    bf.SetPointSize(8);
    dc.SetFont(bf);
    dc.SetTextForeground(wc::kText);
    dc.SetPen(wxPen(wxColour(44, 49, 60)));
    dc.SetBrush(wxBrush(wxColour(12, 14, 18)));
    for (int c = 0; c < nch; ++c) {
        const int lt = L.lanes.y + (c == 0 ? 0 : h0 + gap);
        const wxRect r(FromDIP(8), lt + FromDIP(7), FromDIP(22), FromDIP(18));
        dc.DrawRoundedRectangle(r, FromDIP(4));
        const wxString t = nch == 1 ? "M" : (c == 0 ? "L" : "R");
        const wxSize ts = dc.GetTextExtent(t);
        dc.DrawText(t, r.x + (r.width - ts.x) / 2, r.y + (r.height - ts.y) / 2);
    }
}

// Per-frame layer, plain GDI only (cheap): status strip, hover line, playhead.
void WaveformPanel::drawDynamic(wxDC& dc, const Layout& L)
{
    drawStatus(dc, L);
    {
        wxFont f = GetFont();
        f.SetPointSize(8);
        dc.SetFont(f);
        const wxPoint mouse = ScreenToClient(wxGetMousePosition());
        for (const Button& b : buttons(L)) {
            const bool hover = m_hoverHit == Hit::Status && b.r.Contains(mouse);
            dc.SetPen(wxPen(b.active ? wxColour(64, 170, 220) : wxColour(70, 78, 94)));
            dc.SetBrush(wxBrush(b.active ? wxColour(28, 72, 96) : (hover ? wxColour(52, 58, 72) : wxColour(36, 40, 50))));
            dc.DrawRoundedRectangle(b.r, FromDIP(4));
            dc.SetTextForeground(b.active ? wxColour(220, 242, 255) : wc::kText);
            const wxSize ts = dc.GetTextExtent(b.label);
            dc.DrawText(b.label, b.r.x + (b.r.width - ts.x) / 2, b.r.y + (b.r.height - ts.y) / 2);
        }
    }
    const int W = L.waveW;
    const int top = L.ruler.y, laneTop = L.lanes.y, bottom = L.lanes.GetBottom() + 1;
    if (m_hoverX >= 0 && m_hoverX < W && (m_hoverHit == Hit::Lanes || m_hoverHit == Hit::Ruler) && m_drag == Drag::None) {
        dc.SetPen(wxPen(wxColour(150, 158, 176), 1, wxPENSTYLE_DOT));
        dc.DrawLine(m_hoverX, top, m_hoverX, bottom);
    }
    // playhead: overview tick, lane line with a dark outline, cap on the ruler
    dc.SetPen(wxPen(wc::kPlayhead, 1));
    const int opx = int(std::lround(ovFrameToX(double(m_playhead), L)));
    dc.DrawLine(opx, L.overview.y + FromDIP(4), opx, L.overview.GetBottom() - FromDIP(3));
    const double pxd = frameToXD(double(m_playhead));
    if (pxd >= -3 && pxd <= W + 3) {
        const int px = int(std::lround(pxd));
        const int lw = std::max(2, FromDIP(2));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(wxColour(8, 9, 12)));
        dc.DrawRectangle(px - lw / 2 - 1, laneTop, lw + 2, bottom - laneTop);
        dc.SetBrush(wxBrush(wc::kPlayhead));
        dc.DrawRectangle(px - lw / 2, top + FromDIP(4), lw, bottom - top - FromDIP(4));
        const int hs = FromDIP(6);
        const wxPoint cap[] = {wxPoint(px - hs, top + 1), wxPoint(px + hs, top + 1), wxPoint(px, top + 1 + hs + hs / 3)};
        dc.SetPen(wxPen(wc::kPlayhead));
        dc.DrawPolygon(3, cap);
    }
}

void WaveformPanel::render(wxDC& dc)
{
    const auto t0 = std::chrono::steady_clock::now();
    const wxSize sz = GetClientSize();
    const Layout L = layout();
    m_stats.overviewMs = 0;
    if (!m_audio || m_audio->frames() <= 0) {
        dc.SetBackground(wxBrush(wc::kBg));
        dc.Clear();
        dc.SetTextForeground(wc::kTextDim);
        dc.SetFont(GetFont().Scaled(1.25f));
        const wxString msg = "Open an audio file (File > Open, or drag & drop it here)";
        const wxSize ts = dc.GetTextExtent(msg);
        dc.DrawText(msg, (sz.x - ts.x) / 2, (sz.y - ts.y) / 2);
        m_stats = {};
        return;
    }
    const bool ovNew = ensureOverview(L);
    const bool waveNew = ensureWave(L);
    const auto t1 = std::chrono::steady_clock::now();
    const bool baseNew = ovNew || waveNew || !m_base.IsOk() || m_base.GetSize() != sz;
    if (baseNew) {
        if (!m_base.IsOk() || m_base.GetSize() != sz) m_base.Create(sz.x, sz.y);
        wxMemoryDC bdc(m_base);
        bdc.SetBackground(wxBrush(wc::kBg));
        bdc.Clear();
        const int oy = L.overview.y + FromDIP(4);
        bdc.DrawBitmap(m_ovDim, L.overview.x, oy);
        const int x0 = std::max(0, int(std::floor(ovFrameToX(m_vs, L) - L.overview.x)));
        const int x1 = std::min(m_ovBmp.GetWidth(), std::max(x0 + 2, int(std::ceil(ovFrameToX(m_ve, L) - L.overview.x))));
        {
            wxMemoryDC src(m_ovBmp);
            bdc.Blit(L.overview.x + x0, oy, x1 - x0, m_ovBmp.GetHeight(), &src, x0, 0);
        }
        bdc.DrawBitmap(m_waveBmp, L.lanes.x, L.lanes.y);
        const auto t2 = std::chrono::steady_clock::now();
        m_stats.blitMs = std::chrono::duration<double, std::milli>(t2 - t1).count();
        drawRuler(bdc, L);
        drawGutter(bdc, L);
        const auto t3 = std::chrono::steady_clock::now();
        m_stats.textMs = std::chrono::duration<double, std::milli>(t3 - t2).count();
        drawOverlays(bdc, L);
        m_stats.overlayMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t3).count();
    } else {
        m_stats.blitMs = m_stats.textMs = m_stats.overlayMs = 0;
    }
    {
        wxMemoryDC src(m_base);
        dc.Blit(0, 0, sz.x, sz.y, &src, 0, 0);
    }
    drawDynamic(dc, L);
    m_stats.composeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

void WaveformPanel::OnPaint(wxPaintEvent&)
{
    const wxSize sz = GetClientSize();
    if (sz.x <= 0 || sz.y <= 0) { wxPaintDC pdc(this); return; }
    // screen-compatible (DDB) back buffer: the final blit needs no conversion
    if (!m_back.IsOk() || m_back.GetWidth() != sz.x || m_back.GetHeight() != sz.y) m_back.Create(sz.x, sz.y);
    wxMemoryDC mdc(m_back);
    render(mdc);
    wxPaintDC pdc(this);
    pdc.Blit(0, 0, sz.x, sz.y, &mdc, 0, 0);
}

void WaveformPanel::OnSize(wxSizeEvent& e) { Refresh(false); e.Skip(); }

// ---------------------------------------------------------------- input

void WaveformPanel::OnMouseDown(wxMouseEvent& e)
{
    if (!m_audio) return;
    SetFocus();
    const Layout L = layout();
    const wxPoint p = e.GetPosition();
    const Hit h = hitTest(p);
    m_dragX0 = p.x;
    m_dragVs0 = m_vs; m_dragVe0 = m_ve;
    m_dragMoved = false;
    m_dragFrame0 = xToFrameD(p.x);
    switch (h) {
    case Hit::Status:
        for (const Button& b : buttons(L)) if (b.r.Contains(p)) { onButton(b.id); return; }
        return;
    case Hit::Overview: {
        const double x0 = ovFrameToX(m_vs, L), x1 = ovFrameToX(m_ve, L);
        const int grip = FromDIP(5);
        if (std::abs(p.x - x0) <= grip && x1 - x0 > 2 * grip) m_drag = Drag::OvLeft;
        else if (std::abs(p.x - x1) <= grip && x1 - x0 > 2 * grip) m_drag = Drag::OvRight;
        else if (p.x >= x0 && p.x <= x1) m_drag = Drag::OvMove;
        else {
            // jump: centre the window on the click, then keep dragging it
            const double f = ovXToFrame(p.x, L), span = m_ve - m_vs;
            setViewExact(f - span / 2, f + span / 2, false);
            m_dragVs0 = m_vs; m_dragVe0 = m_ve;
            m_drag = Drag::OvMove;
        }
        break;
    }
    case Hit::Ruler: m_drag = Drag::RulerPan; break;
    case Hit::Lanes:
        m_drag = Drag::Select;
        m_selA = m_selB = xToFrame(p.x);
        break;
    default: return;
    }
    m_animating = false;
    m_anim.Stop();
    m_ts = m_vs; m_te = m_ve;
    if (!HasCapture()) CaptureMouse();
    Refresh(false);
}

void WaveformPanel::OnOtherDown(wxMouseEvent& e)
{
    if (!m_audio) return;
    SetFocus();
    const Hit h = hitTest(e.GetPosition());
    if (h != Hit::Lanes && h != Hit::Ruler && h != Hit::Overview) return;
    m_dragX0 = e.GetX();
    m_dragVs0 = m_vs; m_dragVe0 = m_ve;
    m_dragMoved = false;
    m_drag = h == Hit::Overview ? Drag::OvMove : Drag::Pan;
    m_animating = false;
    m_anim.Stop();
    if (!HasCapture()) CaptureMouse();
    SetCursor(wxCursor(wxCURSOR_HAND));
}

void WaveformPanel::OnOtherUp(wxMouseEvent&)
{
    if (m_drag == Drag::Pan || m_drag == Drag::OvMove) endDrag();
}

void WaveformPanel::OnMouseMove(wxMouseEvent& e)
{
    const wxPoint p = e.GetPosition();
    const Layout L = layout();
    m_hoverX = p.x;
    m_hoverHit = hitTest(p);
    if (m_drag == Drag::None) {
        wxStockCursor cur = wxCURSOR_ARROW;
        if (m_hoverHit == Hit::Lanes) cur = wxCURSOR_IBEAM;
        else if (m_hoverHit == Hit::Ruler) cur = wxCURSOR_HAND;
        else if (m_hoverHit == Hit::Overview && m_audio) {
            const double x0 = ovFrameToX(m_vs, L), x1 = ovFrameToX(m_ve, L);
            const int grip = FromDIP(5);
            cur = (std::abs(p.x - x0) <= grip || std::abs(p.x - x1) <= grip) && x1 - x0 > 2 * grip ? wxCURSOR_SIZEWE : wxCURSOR_HAND;
        }
        SetCursor(wxCursor(cur));
        Refresh(false);
        return;
    }
    if (std::abs(p.x - m_dragX0) >= FromDIP(3)) m_dragMoved = true;
    const double len = double(m_audio->frames());
    const double span0 = m_dragVe0 - m_dragVs0;
    switch (m_drag) {
    case Drag::Select: {
        const double f = std::clamp(xToFrameD(p.x), 0.0, len);
        m_selA = int64_t(std::llround(std::min(m_dragFrame0, f)));
        m_selB = int64_t(std::llround(std::max(m_dragFrame0, f)));
        // auto-scroll when dragging past the edges
        if (p.x > L.waveW) panBy(std::min(0.05, (p.x - L.waveW) / double(L.waveW)), false);
        else if (p.x < 0) panBy(std::max(-0.05, p.x / double(L.waveW)), false);
        break;
    }
    case Drag::Pan:
    case Drag::RulerPan: {
        const double d = -(p.x - m_dragX0) * span0 / std::max(1, L.waveW);
        if (m_dragMoved) setViewExact(m_dragVs0 + d, m_dragVe0 + d, false);
        break;
    }
    case Drag::OvMove: {
        const double d = (p.x - m_dragX0) * len / std::max(1, L.overview.width);
        setViewExact(m_dragVs0 + d, m_dragVe0 + d, false);
        break;
    }
    case Drag::OvLeft: {
        const double f = std::min(ovXToFrame(p.x, L), m_dragVe0 - minSpanFrames());
        setViewExact(f, m_dragVe0, false);
        break;
    }
    case Drag::OvRight: {
        const double f = std::max(ovXToFrame(p.x, L), m_dragVs0 + minSpanFrames());
        setViewExact(m_dragVs0, f, false);
        break;
    }
    default: break;
    }
    Refresh(false);
}

void WaveformPanel::OnMouseUp(wxMouseEvent& e)
{
    if (m_drag == Drag::None) return;
    const Drag d = m_drag;
    const bool moved = m_dragMoved;
    endDrag();
    if (d == Drag::Select) {
        if (!moved || m_selB <= m_selA) {
            m_hasSel = false;
            if (onSeek) onSeek(xToFrame(e.GetX()));
        } else {
            m_hasSel = true;
            if (onRangeSelected) onRangeSelected(m_selA, m_selB);
        }
    } else if (d == Drag::RulerPan && !moved) {
        if (onSeek) onSeek(xToFrame(e.GetX()));
    }
    Refresh(false);
}

void WaveformPanel::endDrag()
{
    m_drag = Drag::None;
    if (HasCapture()) ReleaseMouse();
    SetCursor(wxNullCursor);
}

void WaveformPanel::OnDoubleClick(wxMouseEvent& e)
{
    if (!m_audio) return;
    const Hit h = hitTest(e.GetPosition());
    if (h == Hit::Overview) { setViewExact(0, double(m_audio->frames()), true); return; }
    if (h == Hit::Status) { OnMouseDown(e); return; }
    if (h != Hit::Lanes) return;
    const int64_t f = xToFrame(e.GetX());
    if (m_loopB > m_loopA && f >= m_loopA && f <= m_loopB) {
        const double pad = double(m_loopB - m_loopA) * 0.04;
        setViewExact(double(m_loopA) - pad, double(m_loopB) + pad, true);
    } else {
        zoomBy(2.0, double(f), true);
    }
}

void WaveformPanel::OnLeave(wxMouseEvent&)
{
    if (m_drag != Drag::None) return;
    m_hoverX = -1;
    m_hoverHit = Hit::None;
    Refresh(false);
}

void WaveformPanel::OnWheel(wxMouseEvent& e)
{
    if (!m_audio) return;
    const double notches = double(e.GetWheelRotation()) / std::max(1, e.GetWheelDelta());
    if (e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL) { panBy(notches * 0.08, false); return; }
    if (e.ShiftDown()) { panBy(-notches * 0.12, true); return; }
    if (e.AltDown()) { setVerticalZoom(m_vzoom * std::pow(1.25, notches)); return; }
    const Hit h = hitTest(e.GetPosition());
    double anchor;
    if (h == Hit::Lanes || h == Hit::Ruler) {
        // anchor on the frame under the pointer in the *target* view, so fast
        // wheel spins keep zooming into the same spot
        const double s = m_animating ? m_ts : m_vs, en = m_animating ? m_te : m_ve;
        anchor = s + double(e.GetX()) / std::max(1, layout().waveW) * (en - s);
    } else if (h == Hit::Overview) {
        anchor = ovXToFrame(e.GetX(), layout());
    } else {
        anchor = 0.5 * (m_ts + m_te);
    }
    zoomBy(std::pow(1.35, notches), anchor, true);
}

void WaveformPanel::OnZoomGesture(wxZoomGestureEvent& e)
{
    if (!m_audio) return;
    if (e.IsGestureStart()) {
        m_gestureSpan0 = m_ve - m_vs;
        m_gestureFx = std::clamp(double(e.GetPosition().x) / std::max(1, layout().waveW), 0.0, 1.0);
        m_gestureAnchor = m_vs + m_gestureFx * m_gestureSpan0;
    }
    const double z = std::max(1e-3, e.GetZoomFactor());
    const double span = m_gestureSpan0 / z;
    const double s = m_gestureAnchor - m_gestureFx * span;
    setViewExact(s, s + span, false);
}

void WaveformPanel::OnPanGesture(wxPanGestureEvent& e)
{
    if (!m_audio) return;
    const double d = -double(e.GetDelta().x) * fpp();
    setViewExact(m_vs + d, m_ve + d, false);
}

void WaveformPanel::OnKey(wxKeyEvent& e)
{
    if (!m_audio) { e.Skip(); return; }
    const int k = e.GetKeyCode();
    const double center = 0.5 * ((m_animating ? m_ts : m_vs) + (m_animating ? m_te : m_ve));
    const bool phVisible = double(m_playhead) >= m_vs && double(m_playhead) <= m_ve;
    const double anchor = phVisible ? double(m_playhead) : center;
    const double len = double(m_audio->frames());
    const double span = m_animating ? m_te - m_ts : m_ve - m_vs;
    switch (k) {
    case '=': case '+': case WXK_NUMPAD_ADD: case WXK_UP: zoomBy(1.6, anchor, true); break;
    case '-': case WXK_NUMPAD_SUBTRACT: case WXK_DOWN: zoomBy(1 / 1.6, anchor, true); break;
    case WXK_LEFT: panBy(e.ShiftDown() ? -0.9 : -0.15, true); break;
    case WXK_RIGHT: panBy(e.ShiftDown() ? 0.9 : 0.15, true); break;
    case WXK_HOME: setViewExact(0, span, true); break;
    case WXK_END: setViewExact(len - span, len, true); break;
    case '0': case 'F': setViewExact(0, len, true); break;
    case 'Z': zoomToSelection(); break;
    case 'C': centerOnPlayhead(); break;
    case 'P': m_follow = !m_follow; Refresh(false); break;
    default: e.Skip(); return;
    }
}

void WaveformPanel::OnCaptureLost(wxMouseCaptureLostEvent&)
{
    m_drag = Drag::None;
    Refresh(false);
}

// ---------------------------------------------------------------- self-test

std::vector<std::string> WaveformPanel::runSelfTest(bool& allPassed)
{
    std::vector<std::string> out;
    allPassed = true;
    if (!m_audio) { out.push_back("wave-selftest: FAIL no audio loaded"); allPassed = false; return out; }
    const Layout L = layout();
    const double len = double(m_audio->frames());
    const int sr = m_audio->sampleRate;
    const bool saveFollow = m_follow;
    m_follow = false;
    auto settle = [&] { m_anim.Stop(); for (int i = 0; m_animating && i < 400; ++i) { stepAnimation(0.008); Update(); } };
    auto check = [&](const char* name, bool ok, const wxString& detail) {
        char b[512];
        std::snprintf(b, sizeof b, "wave-selftest: %s %-28s %s", ok ? "PASS" : "FAIL", name, detail.utf8_str().data());
        out.push_back(b);
        if (!ok) allPassed = false;
    };
    auto mouse = [&](wxEventType t, int x, int y, bool leftDown) {
        wxMouseEvent ev(t);
        ev.SetEventObject(this);
        ev.m_x = x; ev.m_y = y;
        ev.m_leftDown = leftDown;
        GetEventHandler()->ProcessEvent(ev);
    };
    auto key = [&](int code) {
        wxKeyEvent ev(wxEVT_KEY_DOWN);
        ev.SetEventObject(this);
        ev.m_keyCode = code;
        GetEventHandler()->ProcessEvent(ev);
        settle();
    };
    const int laneY = L.lanes.y + L.lanes.height / 4;

    // 1. wheel zoom anchored at the pointer
    setViewExact(0, len, false);
    {
        const int x = L.waveW / 3;
        const double before = xToFrameD(x);
        wxMouseEvent ev(wxEVT_MOUSEWHEEL);
        ev.SetEventObject(this);
        ev.m_x = x; ev.m_y = laneY;
        ev.m_wheelRotation = 360; ev.m_wheelDelta = 120; ev.m_wheelAxis = wxMOUSE_WHEEL_VERTICAL;
        GetEventHandler()->ProcessEvent(ev);
        const bool animated = m_animating;
        settle();
        const double want = len / std::pow(1.35, 3);
        const double drift = std::abs(xToFrameD(x) - before) / fpp();
        check("wheel_zoom_anchored", animated && std::abs((m_ve - m_vs) / want - 1) < 1e-3 && drift < 1.0,
              wxString::Format("span %.3f s (want %.3f), anchor drift %.2f px, animated=%d", (m_ve - m_vs) / sr, want / sr, drift, animated));
    }
    // 2. drag-select in the lanes -> onRangeSelected (loop piece enables the loop)
    int64_t gotA = -1, gotB = -1;
    const auto savedRange = onRangeSelected;
    onRangeSelected = [&](int64_t a, int64_t b) { gotA = a; gotB = b; if (savedRange) savedRange(a, b); };
    {
        const int x0 = L.waveW / 5, x1 = L.waveW * 3 / 5;
        const int64_t wantA = xToFrame(x0), wantB = xToFrame(x1);
        mouse(wxEVT_LEFT_DOWN, x0, laneY, true);
        for (int x = x0; x <= x1; x += 40) mouse(wxEVT_MOTION, x, laneY, true);
        mouse(wxEVT_MOTION, x1, laneY, true);
        mouse(wxEVT_LEFT_UP, x1, laneY, false);
        const bool ok = gotA >= 0 && std::abs(gotA - wantA) <= int64_t(fpp()) + 1 && std::abs(gotB - wantB) <= int64_t(fpp()) + 1;
        check("drag_select_range", ok, wxString::Format("got %.3f..%.3f s, want %.3f..%.3f s; loop overlay %s",
              gotA / double(sr), gotB / double(sr), wantA / double(sr), wantB / double(sr), m_loopOn ? "on" : "off"));
    }
    onRangeSelected = savedRange;
    // 3. Z: zoom to selection (4% padding each side)
    {
        const int64_t a = m_selA, b = m_selB;
        key('Z');
        const double pad = double(b - a) * 0.04;
        const bool ok = std::abs(m_vs - (double(a) - pad)) < 2 * fpp() + 1 && std::abs(m_ve - (double(b) + pad)) < 2 * fpp() + 1;
        check("key_Z_zoom_to_selection", ok, wxString::Format("view %.3f..%.3f s, selection %.3f..%.3f s", m_vs / sr, m_ve / sr, a / double(sr), b / double(sr)));
    }
    // 4. click in the lanes (no drag) -> onSeek at that frame
    int64_t seekTo = -1;
    const auto savedSeek = onSeek;
    onSeek = [&](int64_t f) { seekTo = f; if (savedSeek) savedSeek(f); };
    {
        const int x = L.waveW / 2;
        const int64_t want = xToFrame(x);
        mouse(wxEVT_LEFT_DOWN, x, laneY, true);
        mouse(wxEVT_LEFT_UP, x, laneY, false);
        check("click_seek", seekTo == want, wxString::Format("seek %.4f s (want %.4f s)", seekTo / double(sr), want / double(sr)));
    }
    onSeek = savedSeek;
    // 5. overview: drag the visible window by 100 px
    {
        const double s0 = m_vs, span = m_ve - m_vs;
        const int cx = int(ovFrameToX(m_vs + span / 2, L)), oy = L.overview.y + L.overview.height / 2;
        mouse(wxEVT_LEFT_DOWN, cx, oy, true);
        mouse(wxEVT_MOTION, cx + 50, oy, true);
        mouse(wxEVT_MOTION, cx + 100, oy, true);
        mouse(wxEVT_LEFT_UP, cx + 100, oy, false);
        const double want = std::clamp(s0 + 100.0 * len / L.overview.width, 0.0, len - span);
        check("overview_drag_pan", std::abs(m_vs - want) < 2.0 * len / L.overview.width && std::abs((m_ve - m_vs) - span) < 1,
              wxString::Format("start %.3f s (want %.3f s)", m_vs / sr, want / sr));
    }
    // 6. right-drag pans the lanes by exactly the dragged distance
    {
        const double s0 = m_vs, k = fpp();
        wxMouseEvent d(wxEVT_RIGHT_DOWN); d.SetEventObject(this); d.m_x = 800; d.m_y = laneY; GetEventHandler()->ProcessEvent(d);
        wxMouseEvent m(wxEVT_MOTION); m.SetEventObject(this); m.m_x = 600; m.m_y = laneY; m.m_rightDown = true; GetEventHandler()->ProcessEvent(m);
        wxMouseEvent u(wxEVT_RIGHT_UP); u.SetEventObject(this); u.m_x = 600; u.m_y = laneY; GetEventHandler()->ProcessEvent(u);
        check("right_drag_pan", std::abs((m_vs - s0) - 200 * k) < 1.0 + k, wxString::Format("moved %.1f px (want 200)", (m_vs - s0) / k));
    }
    // 7. keys: + / - / F
    {
        const double span0 = m_ve - m_vs;
        key('=');
        const double spanIn = m_ve - m_vs;
        key('-');
        const double spanOut = m_ve - m_vs;
        key('F');
        check("keys_zoom_in_out_fit", std::abs(spanIn / span0 - 1 / 1.6) < 1e-3 && std::abs(spanOut / span0 - 1) < 1e-3 && m_vs == 0 && m_ve == len,
              wxString::Format("in x%.3f, out x%.3f, fit %.1f s", span0 / spanIn, spanOut / span0, (m_ve - m_vs) / sr));
    }
    // 8. deepest zoom is sample level
    {
        zoomBy(1e9, len / 2, false);
        check("max_zoom_sample_level", 1.0 / fpp() >= 20, wxString::Format("%.1f px per sample, span %.3f ms", 1.0 / fpp(), (m_ve - m_vs) * 1000.0 / sr));
        setViewExact(0, len, false);
    }
    m_follow = saveFollow;
    Update();
    return out;
}

// ---------------------------------------------------------------- benchmark

std::vector<std::string> WaveformPanel::runBenchmark(const std::string& csvPath)
{
    std::vector<std::string> out;
    if (!m_audio) { out.push_back("wave-bench: no audio loaded"); return out; }
    const double len = double(m_audio->frames());
    const int sr = m_audio->sampleRate;
    const double saveS = m_vs, saveE = m_ve;
    const int64_t savePh = m_playhead;
    const bool saveFollow = m_follow;
    m_follow = false;
    FILE* csv = csvPath.empty() ? nullptr : std::fopen(csvPath.c_str(), "w");
    if (csv) std::fprintf(csv, "phase,step,view_start_s,view_span_s,frame_ms,raster_ms,compose_ms,rasterized,line_mode,blit_ms,text_ms,overlay_ms\n");

    struct Phase { std::string name; std::vector<double> frame, raster; };
    std::vector<Phase> phases;
    std::vector<std::string> notes;
    const Layout L0 = layout();
    auto step = [&](Phase& ph, double s, double e, int i) {
        const auto t0 = std::chrono::steady_clock::now();
        setViewExact(s, e, false);
        Refresh(false);
        Update();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ph.frame.push_back(ms);
        ph.raster.push_back(m_stats.rasterMs);
        if (csv)
            std::fprintf(csv, "%s,%d,%.6f,%.6f,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%.3f\n", ph.name.c_str(), i, m_vs / sr, (m_ve - m_vs) / sr, ms,
                         m_stats.rasterMs, m_stats.composeMs, m_stats.rasterized ? 1 : 0, m_stats.lineMode ? 1 : 0,
                         m_stats.blitMs, m_stats.textMs, m_stats.overlayMs);
    };
    const double anchor = len * 0.55;
    const double minSpan = minSpanFrames();
    {
        Phase ph{"cold_full_song"};
        m_waveKey = {}; m_ovKey = {};
        step(ph, 0, len, 0);
        phases.push_back(ph);
    }
    const int N = 120;
    {
        Phase ph{"zoom_in_sweep_full_to_sample"};
        for (int i = 0; i <= N; ++i) {
            const double span = len * std::pow(minSpan / len, double(i) / N);
            step(ph, anchor - span * 0.5, anchor + span * 0.5, i);
        }
        phases.push_back(ph);
    }
    {
        Phase ph{"zoom_out_sweep_sample_to_full"};
        for (int i = 0; i <= N; ++i) {
            const double span = minSpan * std::pow(len / minSpan, double(i) / N);
            step(ph, anchor - span * 0.5, anchor + span * 0.5, i);
        }
        phases.push_back(ph);
    }
    auto pan = [&](const char* name, double span, int n, double frac) {
        Phase ph{name};
        double s = std::max(0.0, anchor - span * 5);
        for (int i = 0; i < n; ++i) { step(ph, s, s + span, i); s += span * frac; }
        phases.push_back(ph);
    };
    pan("pan_10s_view", 10.0 * sr, 120, 0.02);
    pan("pan_0.5s_view", 0.5 * sr, 120, 0.02);
    pan("pan_sample_level_view", std::max(minSpan * 2, 128.0), 120, 0.05);
    // Smooth wheel zoom exactly as a user triggers it: real wxEVT_MOUSEWHEEL
    // events through OnWheel (anchored at the pointer), then the easing
    // animation stepped at 8 ms until it settles; every step is a real paint.
    auto wheelPhase = [&](const char* name, int notchesPerBurst, int bursts) {
        Phase ph{name};
        int frames = 0;
        for (int b = 0; b < bursts; ++b) {
            wxMouseEvent ev(wxEVT_MOUSEWHEEL);
            ev.SetEventObject(this);
            ev.m_x = L0.waveW * 2 / 3;
            ev.m_y = L0.lanes.y + L0.lanes.height / 3;
            ev.m_wheelRotation = 120 * notchesPerBurst;
            ev.m_wheelDelta = 120;
            ev.m_wheelAxis = wxMOUSE_WHEEL_VERTICAL;
            GetEventHandler()->ProcessEvent(ev);
            m_anim.Stop();   // stepped manually below with a fixed 8 ms dt
            for (int guard = 0; m_animating && guard < 400; ++guard) {
                const auto t0 = std::chrono::steady_clock::now();
                stepAnimation(0.008);
                Update();
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                ph.frame.push_back(ms);
                ph.raster.push_back(m_stats.rasterMs);
                if (csv)
                    std::fprintf(csv, "%s,%d,%.6f,%.6f,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%.3f\n", ph.name.c_str(), frames, m_vs / sr,
                                 (m_ve - m_vs) / sr, ms, m_stats.rasterMs, m_stats.composeMs, m_stats.rasterized ? 1 : 0,
                                 m_stats.lineMode ? 1 : 0, m_stats.blitMs, m_stats.textMs, m_stats.overlayMs);
                ++frames;
            }
        }
        char b2[256];
        std::snprintf(b2, sizeof b2, "wave-bench: %s: %d wheel bursts of %d notches -> %d animation frames (%.1f per burst, %.0f ms per burst at 8 ms/frame), final view %.4f s",
                      name, bursts, std::abs(notchesPerBurst), frames, double(frames) / bursts, 8.0 * frames / bursts, (m_ve - m_vs) / sr);
        notes.push_back(b2);
        phases.push_back(ph);
    };
    setViewExact(0, len, false);
    Update();
    wheelPhase("wheel_zoom_in_animated", 3, 12);
    wheelPhase("wheel_zoom_out_animated", -3, 12);
    {
        Phase ph{"playhead_only_20s_view"};
        const double s = anchor - 10.0 * sr;
        setViewExact(s, s + 20.0 * sr, false);
        Update();
        for (int i = 0; i < 120; ++i) {
            const auto t0 = std::chrono::steady_clock::now();
            setPlayhead(int64_t(s + i * sr / 30.0));
            Update();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            ph.frame.push_back(ms);
            ph.raster.push_back(m_stats.rasterMs);
            if (csv)
                std::fprintf(csv, "%s,%d,%.6f,%.6f,%.3f,%.3f,%.3f,%d,%d,%.3f,%.3f,%.3f\n", ph.name.c_str(), i, m_vs / sr, (m_ve - m_vs) / sr, ms,
                             m_stats.rasterMs, m_stats.composeMs, m_stats.rasterized ? 1 : 0, m_stats.lineMode ? 1 : 0,
                         m_stats.blitMs, m_stats.textMs, m_stats.overlayMs);
        }
        phases.push_back(ph);
    }
    if (csv) std::fclose(csv);

    const Layout L = layout();
    char buf[512];
    std::snprintf(buf, sizeof buf, "wave-bench: song %.2f s, %lld frames, lanes %dx%d px, peaks built in %.1f ms",
                  len / sr, (long long)len, L.lanes.width, L.lanes.height, m_peaks.buildMs());
    out.push_back(buf);
    std::vector<double> all;
    for (const Phase& ph : phases) {
        const double mean = std::accumulate(ph.frame.begin(), ph.frame.end(), 0.0) / std::max<size_t>(1, ph.frame.size());
        const double rmean = std::accumulate(ph.raster.begin(), ph.raster.end(), 0.0) / std::max<size_t>(1, ph.raster.size());
        std::snprintf(buf, sizeof buf,
                      "wave-bench: %-32s n=%3zu  frame ms: mean %6.2f  p50 %6.2f  p95 %6.2f  max %6.2f  | raster mean %5.2f ms",
                      ph.name.c_str(), ph.frame.size(), mean, Percentile(ph.frame, 0.5), Percentile(ph.frame, 0.95),
                      Percentile(ph.frame, 1.0), rmean);
        out.push_back(buf);
        if (ph.name != "cold_full_song") all.insert(all.end(), ph.frame.begin(), ph.frame.end());
    }
    for (const auto& n : notes) out.push_back(n);
    const double p95 = Percentile(all, 0.95), mx = Percentile(all, 1.0);
    std::snprintf(buf, sizeof buf, "wave-bench: ALL interactive frames n=%zu  p95 %.2f ms  max %.2f ms  (%s 16.7 ms / 60 fps budget)",
                  all.size(), p95, mx, mx <= 16.7 ? "all within" : (p95 <= 16.7 ? "p95 within" : "OVER"));
    out.push_back(buf);

    m_follow = saveFollow;
    m_playhead = savePh;
    setViewExact(saveS, saveE, false);
    Update();
    return out;
}

} // namespace rm
