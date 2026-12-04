#include "waveform/WaveformPanel.h"
#include "app/AppContext.h"
#include "ui/Theme.h"

#include <wx/dcclient.h>
#include <wx/dcmemory.h>
#include <wx/event.h>
#include <wx/graphics.h>
#include <wx/image.h>
#include <wx/menu.h>
#include <wx/settings.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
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

double Percentile(std::vector<double> v, double p)
{
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, size_t(p * double(v.size() - 1) + 0.5));
    return v[i];
}

wxString GroupDigits(long long v)
{
    wxString s = wxString::Format("%lld", v < 0 ? -v : v), o;
    int n = 0;
    for (int i = int(s.length()) - 1; i >= 0; --i) {
        o.Prepend(s[size_t(i)]);
        if (++n % 3 == 0 && i > 0) o.Prepend(wxString::FromUTF8("\xE2\x80\x89"));   // thin space
    }
    return v < 0 ? "-" + o : o;
}

enum {
    BTN_OUT = 1, BTN_IN, BTN_FIT, BTN_SEL, BTN_FOLLOW, BTN_STYLE, BTN_AMP_IN, BTN_AMP_OUT,
    BTN_VIEW_WAVE, BTN_VIEW_SPLIT, BTN_VIEW_SPEC, BTN_ZOOM_MENU, BTN_MUTE_L, BTN_MUTE_R
};
enum { G_NONE = 0, G_ZOOM_IN, G_ZOOM_OUT, G_AMP_IN, G_AMP_OUT, G_CLOCK };

const char* const kNoteNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
double MidiToHz(double m) { return 440.0 * std::exp2((m - 69.0) / 12.0); }
double HzToMidi(double f) { return 69.0 + 12.0 * std::log2(f / 440.0); }
wxString NoteName(int midi) { return wxString::Format("%s%d", kNoteNames[((midi % 12) + 12) % 12], midi / 12 - 1); }
// Guitar standard tuning, open strings 6..1: E2 A2 D3 G3 B3 E4.
const int kOpenStrings[6] = {40, 45, 50, 55, 59, 64};
bool IsOpenString(int m) { return std::find(std::begin(kOpenStrings), std::end(kOpenStrings), m) != std::end(kOpenStrings); }

const wxColour kField(86, 176, 255);         // Selection/View values (audio-editor-style blue)
const wxColour kSelBand(120, 170, 240);
const wxString kCent = wxString::FromUTF8("¢");

constexpr int kMenuZoomBase = wxID_HIGHEST + 700;
struct ZoomPreset { const char* label; double seconds; };
const ZoomPreset kZoomPresets[] = {
    {"30 seconds", 30}, {"10 seconds", 10}, {"5 seconds", 5}, {"2 seconds", 2}, {"1 second", 1},
    {"500 ms", 0.5}, {"200 ms  (single notes)", 0.2}, {"50 ms  (cycles)", 0.05}, {"10 ms", 0.01}, {"5 ms  (sample points)", 0.005}};

} // namespace

// ---------------------------------------------------------------- time text

wxString WaveformPanel::FormatClock(double t, int decimals)
{
    const bool neg = t < 0;
    if (neg) t = -t;
    long long scale = 1;
    for (int i = 0; i < decimals; ++i) scale *= 10;
    const long long units = std::llround(t * double(scale));
    const long long perMin = 60 * scale;
    long long m = units / perMin;
    const long long rem = units - m * perMin;
    const long long sec = rem / scale, frac = rem % scale;
    wxString s;
    if (m >= 60) { s = wxString::Format("%lld:%02lld:%02lld", m / 60, m % 60, sec); }
    else s = wxString::Format("%lld:%02lld", m, sec);
    if (decimals > 0) s += wxString::Format(".%0*lld", decimals, frac);
    return neg ? "-" + s : s;
}

bool WaveformPanel::ParseClock(const wxString& text, int sr, double& frames)
{
    wxString s = text;
    s.Trim(true).Trim(false);
    s.MakeLower();
    s.Replace(",", ".");
    s.Replace(wxString::FromUTF8("\xE2\x80\x89"), "");
    s.Replace(" ", "");
    if (s.empty()) return false;
    auto num = [](const wxString& v, double& out) { return !v.empty() && v.ToCDouble(&out) && std::isfinite(out); };
    double v = 0;
    if (s.StartsWith("#")) { if (!num(s.Mid(1), v)) return false; frames = v; return v >= 0; }
    for (const char* suf : {"samples", "sample", "smp", "spl"})
        if (s.EndsWith(suf)) { if (!num(s.Left(s.length() - strlen(suf)), v)) return false; frames = v; return v >= 0; }
    if (s.EndsWith("ms")) { if (!num(s.Left(s.length() - 2), v)) return false; frames = v / 1000.0 * sr; return v >= 0; }
    if (s.EndsWith("s")) s.RemoveLast();
    double total = 0;
    wxArrayString parts = wxSplit(s, ':', '\0');
    if (parts.empty() || parts.size() > 3) return false;
    for (const wxString& p : parts) {
        double x = 0;
        if (!num(p, x) || x < 0) return false;
        total = total * 60.0 + x;
    }
    frames = total * sr;
    return true;
}

// ---------------------------------------------------------------- construction

WaveformPanel::WaveformPanel(wxWindow* parent)
    : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS),
      m_anim(this), m_specTimer(this), m_toastTimer(this)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(FromDIP(wxSize(360, 260)));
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
    Bind(wxEVT_TIMER, &WaveformPanel::OnSpecTimer, this, m_specTimer.GetId());
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { m_toast.clear(); Refresh(false); }, m_toastTimer.GetId());
    if (EnableTouchEvents(wxTOUCH_ZOOM_GESTURE | wxTOUCH_PAN_GESTURES)) {
        Bind(wxEVT_GESTURE_ZOOM, &WaveformPanel::OnZoomGesture, this);
        Bind(wxEVT_GESTURE_PAN, &WaveformPanel::OnPanGesture, this);
    }
}

WaveformPanel::~WaveformPanel()
{
    m_anim.Stop();
    m_specTimer.Stop();
    m_toastTimer.Stop();
}

// ---------------------------------------------------------------- model / view

void WaveformPanel::setAudio(AudioDataPtr audio)
{
    cancelEdit();
    m_audio = std::move(audio);
    m_peaks.build(m_audio);
    m_spec.start(m_audio);
    m_specCols.clear();
    m_colKey = {};
    m_specKey = {};
    m_playhead = 0;
    m_loopOn = false;
    m_hasSel = false;
    m_vzoom = 1.0;
    m_waveKey = {};
    m_ovKey = {};
    m_baseDirty = true;
    if (m_audio) m_specTimer.Start(60);
    zoomToFit();
}

void WaveformPanel::replaceAudio(AudioDataPtr audio, const std::vector<AudioPiece>* pieces, const std::vector<AudioKeep>* keep)
{
    if (!audio || !m_audio) { setAudio(std::move(audio)); return; }
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
    cancelEdit();
    const double vs = m_animating ? m_ts : m_vs, ve = m_animating ? m_te : m_ve;
    m_animating = false;
    m_anim.Stop();
    m_audio = std::move(audio);
    // Peaks: only buffers never seen before get a pyramid (a level effect's output); cut / paste /
    // undo just re-arrange the cached ones.
    if (pieces) m_peaks.buildPieces(m_audio, *pieces);
    else m_peaks.build(m_audio);
    const auto t1 = clk::now();
    // Spectrum: unchanged runs keep their analysis, changed cells are analyzed now.
    if (keep) m_spec.applyEdit(m_audio, *keep);
    else m_spec.start(m_audio);
    m_specCols.clear();
    m_colKey = {};
    m_specKey = {};
    if (!m_spec.ready() || m_spec.refining()) m_specTimer.Start(60);
    const int64_t len = m_audio->frames();
    m_selA = std::min(m_selA, len);
    m_selB = std::min(m_selB, len);
    m_hasSel = m_hasSel && m_selB > m_selA;
    m_playhead = std::min(m_playhead, len);
    m_waveKey = {};
    m_ovKey = {};
    m_baseDirty = true;
    const double span = ve - vs;
    if (span >= double(len)) setViewExact(0, double(len), false);
    else setViewExact(std::min(vs, double(len) - span), std::min(vs, double(len) - span) + span, false);
    Refresh(false);
    m_lastReplaceMs[0] = std::chrono::duration<double, std::milli>(t1 - t0).count();
    m_lastReplaceMs[1] = std::chrono::duration<double, std::milli>(clk::now() - t1).count();
}

void WaveformPanel::setDisplayGain(int64_t a, int64_t b, double gainL, double gainR)
{
    m_peaks.setDisplayGain(a, b, float(gainL), float(gainR));
    m_waveKey = {};
    m_ovKey = {};
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::clearSelection()
{
    if (!m_hasSel) return;
    m_hasSel = false;
    m_selA = m_selB = 0;
    ++m_selSerial;
    m_baseDirty = true;
    Refresh(false);
    if (onSelectionChanged) onSelectionChanged(0, 0);
}

void WaveformPanel::OnSpecTimer(wxTimerEvent&)
{
    // An exact spectrum pass after an edit (applyEdit) is swapped in here, on the UI thread.
    if (m_spec.adoptPending()) { m_specCols.clear(); m_colKey = {}; m_specKey = {}; }
    if (!m_audio || (m_spec.ready() && !m_spec.refining())) m_specTimer.Stop();
    if (m_viewMode != WaveView::Wave) { m_baseDirty = true; Refresh(false); }
}

void WaveformPanel::setPlayhead(int64_t frame)
{
    if (frame == m_playhead) return;
    const int64_t prev = m_playhead;
    m_playhead = frame;
    if (m_follow && m_audio && m_drag == Drag::None && AppContext::Get().engine().isPlaying()) {
        // Page-style follow (as in desktop audio editors): when the playhead runs off the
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
    // A loop that is off is not drawn at all (no tint, edges, handles or navigator bar):
    // the waveform looks as if there were no loop. The loop piece still keeps it.
    m_loopOn = enabled && b > a;
    m_loopA = m_loopOn ? a : 0;
    m_loopB = m_loopOn ? b : 0;
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::setSelection(int64_t a, int64_t b)
{
    m_selA = std::min(a, b); m_selB = std::max(a, b);
    m_hasSel = m_selB > m_selA;
    ++m_selSerial;
    m_baseDirty = true;
    Refresh(false);
    if (onSelectionChanged) onSelectionChanged(m_hasSel ? m_selA : 0, m_hasSel ? m_selB : 0);
}

void WaveformPanel::setStyle(WaveStyle s) { m_style = s; m_baseDirty = true; Refresh(false); }

void WaveformPanel::setPeakColor(const wxColour& c)
{
    m_peakColor = c;
    m_waveKey = {};
    m_ovKey = {};
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::setViewMode(WaveView v)
{
    if (v == m_viewMode) return;
    m_viewMode = v;
    m_baseDirty = true;
    if (v != WaveView::Wave && m_audio && !m_spec.ready()) m_specTimer.Start(60);
    Refresh(false);
}

void WaveformPanel::setFreqRange(double lo, double hi)
{
    const double fmin = Spectrogram::kFMin, fmax = Spectrogram::kFMax;
    double llo = std::log(std::max(1.0, lo)), lhi = std::log(std::max(2.0, hi));
    if (lhi < llo) std::swap(llo, lhi);
    const double minSpan = std::log(2.0), maxSpan = std::log(fmax / fmin);
    double span = std::clamp(lhi - llo, minSpan, maxSpan);
    const double c = 0.5 * (llo + lhi);
    llo = c - span / 2;
    llo = std::clamp(llo, std::log(fmin), std::log(fmax) - span);
    m_fLo = std::exp(llo);
    m_fHi = std::exp(llo + span);
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::zoomFreq(double factor, double anchorHz)
{
    const double la = std::log(std::clamp(anchorHz, m_fLo, m_fHi));
    const double lf = std::log(m_fLo), hf = std::log(m_fHi);
    double nlo = la - (la - lf) / factor, nhi = la + (hf - la) / factor;
    // keep the anchor fixed when the span limit kicks in
    const double minSpan = std::log(2.0), maxSpan = std::log(Spectrogram::kFMax / Spectrogram::kFMin);
    const double span = std::clamp(nhi - nlo, minSpan, maxSpan);
    const double fa = (la - lf) / std::max(1e-9, hf - lf);
    nlo = la - fa * span;
    nlo = std::clamp(nlo, std::log(Spectrogram::kFMin), std::log(Spectrogram::kFMax) - span);
    m_fLo = std::exp(nlo);
    m_fHi = std::exp(nlo + span);
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::setVerticalZoom(double z) { m_vzoom = std::clamp(z, 1.0, 64.0); m_baseDirty = true; Refresh(false); }

void WaveformPanel::setHover(double frame, double hz)
{
    const Layout L = layout();
    m_hoverX = int(std::lround(frameToXD(frame)));
    if (hz > 0 && L.spec.height > 0) {
        m_hoverY = int(std::lround(specFreqToY(hz, L)));
        m_hoverHit = Hit::Spec;
    } else {
        m_hoverY = L.lanes.height > 0 ? L.lanes.y + L.lanes.height / 4 : L.main.y + 4;
        m_hoverHit = L.lanes.height > 0 ? Hit::Lanes : Hit::Spec;
    }
    Refresh(false);
}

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
    // ease-out cubic, interpolated in log-span so deep zooms feel uniform
    const double k = 1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u);
    const double sa = m_ae - m_as, st = m_te - m_ts;
    double s, e;
    if (sa > 0 && st > 0 && std::abs(std::log(st / sa)) > 1e-6) {
        const double span = sa * std::pow(st / sa, k);
        // keep the fixed point (the zoom anchor) where it is on screen
        const double denom = sa - st;
        const double fx = std::abs(denom) > 1e-9 ? (m_ts * sa - m_as * st) / denom : 0;   // frame that stays put
        const double rel = sa > 0 ? (fx - m_as) / sa : 0;
        if (std::isfinite(fx) && rel >= -0.01 && rel <= 1.01) { s = fx - rel * span; e = s + span; }
        else { s = m_as + (m_ts - m_as) * k; e = s + span; }
    } else {
        s = m_as + (m_ts - m_as) * k; e = m_ae + (m_te - m_ae) * k;
    }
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

void WaveformPanel::zoomAround(double frame, double seconds, bool animate)
{
    if (!m_audio) return;
    const double span = seconds * m_audio->sampleRate;
    setViewExact(frame - span / 2, frame + span / 2, animate);
}

void WaveformPanel::zoomToSpan(double seconds, bool animate)
{
    if (!m_audio) return;
    const double s = m_animating ? m_ts : m_vs, e = m_animating ? m_te : m_ve;
    const bool phVisible = double(m_playhead) >= s && double(m_playhead) <= e;
    const double anchor = phVisible ? double(m_playhead) : 0.5 * (s + e);
    const double fx = e > s ? (anchor - s) / (e - s) : 0.5;
    const double span = seconds * m_audio->sampleRate;
    setViewExact(anchor - fx * span, anchor - fx * span + span, animate);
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

namespace {
constexpr int kTableRightDip = 348;   // right edge of the Selection/View table (col 264 - 4 + field 88)
constexpr int kTierDip = 58;          // the table's tier (and the one-tier strip)
constexpr int kStackedH = 112;        // stacked strip: table tier + readouts / buttons tier
}

WaveformPanel::Layout WaveformPanel::layout() const
{
    Layout L;
    const wxSize sz = GetClientSize();
    const int ovH = FromDIP(46), rulerH = FromDIP(34), gutterW = FromDIP(50);
    const int statusH = m_statusHidden ? 0 : stackedFor(sz.x) ? FromDIP(kStackedH) : twoTierFor(sz.x) ? FromDIP(76) : FromDIP(58);
    L.waveW = std::max(1, sz.x - gutterW);
    L.overview = wxRect(0, 0, L.waveW, ovH);
    L.ruler = wxRect(0, ovH, L.waveW, rulerH);
    const int top = ovH + rulerH;
    const int mainH = std::max(10, sz.y - top - statusH);
    L.main = wxRect(0, top, L.waveW, mainH);
    switch (m_viewMode) {
    case WaveView::Wave:
        L.lanes = L.main;
        L.spec = wxRect(0, top + mainH, L.waveW, 0);
        break;
    case WaveView::Spectrum:
        L.lanes = wxRect(0, top, L.waveW, 0);
        L.spec = L.main;
        break;
    case WaveView::Split: {
        const int divH = FromDIP(7);
        const int minH = std::min(FromDIP(40), std::max(4, (mainH - divH) / 2));
        const int wh = std::clamp(int(std::lround(mainH * m_splitFrac)), minH, std::max(minH, mainH - divH - minH));
        L.lanes = wxRect(0, top, L.waveW, wh);
        L.divider = wxRect(0, top + wh, sz.x, divH);
        L.spec = wxRect(0, top + wh + divH, L.waveW, std::max(0, mainH - wh - divH));
        break;
    }
    }
    L.gutter = wxRect(L.waveW, 0, sz.x - L.waveW, top + mainH);
    L.status = wxRect(0, top + mainH, sz.x, std::max(0, sz.y - (top + mainH)));
    return L;
}

WaveformPanel::Hit WaveformPanel::hitTest(const wxPoint& p) const
{
    const Layout L = layout();
    if (L.overview.Contains(p)) return Hit::Overview;
    if (L.ruler.Contains(p)) return Hit::Ruler;
    if (L.divider.height > 0 && p.y >= L.divider.y - FromDIP(2) && p.y < L.divider.GetBottom() + FromDIP(3)) return Hit::Divider;
    if (L.lanes.height > 0 && L.lanes.Contains(p)) return Hit::Lanes;
    if (L.spec.height > 0 && L.spec.Contains(p)) return Hit::Spec;
    if (L.gutter.Contains(p)) return Hit::Gutter;
    if (L.status.Contains(p)) return Hit::Status;
    return Hit::None;
}

wxRect WaveformPanel::waveArea() const { return layout().main; }

wxRect WaveformPanel::rulerArea() const { return layout().ruler; }

wxColour WaveformPanel::StatusBackground() { return wc::kPanel; }

void WaveformPanel::setStatusSlot(int width)
{
    m_slotW = std::max(0, width);
    m_btnCacheKey = -1;
    m_baseDirty = true;
    Refresh(false);
}

wxRect WaveformPanel::statusSlotRect() const { return statusGeom(layout()).slot; }

void WaveformPanel::setStatusHidden(bool hidden)
{
    if (hidden == m_statusHidden) return;
    if (m_edit && m_edit->IsShown()) cancelEdit();
    m_statusHidden = hidden;
    m_btnCacheKey = -1;
    m_baseDirty = true;
    // The same size, a new layout: whoever places a window in the status slot (the Level control) re-places it.
    wxSizeEvent ev(GetSize(), GetId());
    ev.SetEventObject(this);
    GetEventHandler()->ProcessEvent(ev);
    Refresh(false);
}

// Selection/View table | reserved slot (edit piece's Level control) | readouts | buttons.
// When the readouts would not fit whole between the slot and the buttons (a 1280 px window), the
// strip is two-tier: table | slot | buttons on top, all readouts on one row of their own below.
// Nothing is shortened or dropped to make room.

bool WaveformPanel::statusTwoTier() const { return statusGeom(layout()).twoTier; }
bool WaveformPanel::statusStacked() const { return statusGeom(layout()).stacked; }

bool WaveformPanel::stackedFor(int width) const
{
    twoTierFor(width);   // fills both thresholds
    return m_stackMinW > 0 && width < m_stackMinW;
}

bool WaveformPanel::twoTierFor(int width) const
{
    const int key = FromDIP(1000) ^ (m_slotW << 12);
    if (key != m_oneTierKey) {
        // widest readouts the one-tier strip must hold whole (cursor row over the spectrum)
        wxFont f = GetFont();
        f.SetPointSize(8);
        auto tw = [&](const wxString& s) { int w = 0, h = 0; GetTextExtent(s, &w, &h, nullptr, nullptr, &f); return w; };
        const int row0 = tw("Zoom") + FromDIP(6) + tw("999x") + FromDIP(8) + tw("99999 samples/px");
        const int row1 = tw("Cursor") + FromDIP(6) + tw("3:52.12345") + FromDIP(8) + tw("#10 240 000") + FromDIP(10) +
                         tw(NoteName(70) + " +50" + kCent) + FromDIP(6) + tw("10.00 kHz");
        const int row2 = tw("Amplitude") + FromDIP(6) + tw("x10.0") + FromDIP(12) + tw("Spectrum") + FromDIP(6) +
                         tw(wxString::FromUTF8("50 Hz \xE2\x80\x93 10.0 kHz"));
        const int readW = std::max({row0, row1, row2});
        // button rows' span: lay them out against a wide dummy strip
        Layout d;
        d.status = wxRect(0, 0, FromDIP(4000), FromDIP(kTierDip));
        int bx = d.status.GetRight();
        for (const Button& b : buttons(d)) bx = std::min(bx, b.r.x);
        const int btnSpan = d.status.GetRight() - bx;
        m_oneTierMinW = m_slotW > 0 ? FromDIP(kTableRightDip) + FromDIP(12) + m_slotW + FromDIP(14) + readW + FromDIP(8) + btnSpan : 0;
        // table | slot | buttons on one tier (the readouts may go to a row below)
        m_stackMinW = FromDIP(kTableRightDip) + FromDIP(12) + (m_slotW > 0 ? m_slotW + FromDIP(12) : FromDIP(8)) + btnSpan;
        m_oneTierKey = key;
        m_btnCacheKey = -1;
    }
    if (m_slotW <= 0) return false;
    return width < m_oneTierMinW && width >= m_stackMinW;
}

WaveformPanel::StatusGeom WaveformPanel::statusGeom(const Layout& L) const
{
    StatusGeom g;
    g.col[0] = FromDIP(76);
    g.col[1] = FromDIP(170);
    g.col[2] = FromDIP(264);
    g.fieldW = FromDIP(88);
    const int tableRight = FromDIP(kTableRightDip);
    g.readX = tableRight + FromDIP(20);
    if (L.status.height >= FromDIP(kStackedH - 2)) {
        // stacked (layout() gave the strip its two tiers): the slot shares the top tier with the table only
        g.stacked = true;
        g.tierY = L.status.y + FromDIP(kTierDip);
        g.readX = FromDIP(10);
        const int x = tableRight + FromDIP(12);
        if (m_slotW > 0 && x + m_slotW + FromDIP(8) <= L.status.GetRight())
            g.slot = wxRect(x, L.status.y + 1, m_slotW, FromDIP(kTierDip) - 1);
        return g;
    }
    if (m_slotW > 0 && L.status.height >= FromDIP(40)) {
        g.twoTier = twoTierFor(L.status.width) && L.status.height >= FromDIP(70);
        const int topH = g.twoTier ? FromDIP(58) : L.status.height;
        const int x = tableRight + FromDIP(12);
        int bx = L.status.GetRight();
        for (const Button& b : buttons(L)) bx = std::min(bx, b.r.x);
        if (x + m_slotW + FromDIP(12) <= bx) {
            g.slot = wxRect(x, L.status.y + 1, m_slotW, topH - 1);
            g.readX = g.slot.GetRight() + 1 + FromDIP(14);
        }
        if (g.twoTier) {
            g.readX = FromDIP(10);
            g.readRowY = L.status.y + FromDIP(58);
        }
    }
    return g;
}

wxString WaveformPanel::statusButtonLabel(int index) const
{
    const auto b = buttons(layout());
    return index >= 0 && index < int(b.size()) ? b[size_t(index)].label : wxString();
}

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

// The navigator box and its two handles. Wide box: the handles sit inside its
// ends; narrow box (deep zoom): they sit outside, so they stay grabbable.
void WaveformPanel::ovBox(const Layout& L, int& x0, int& x1, wxRect& lh, wxRect& rh) const
{
    x0 = int(std::floor(ovFrameToX(m_vs, L)));
    x1 = std::max(int(std::ceil(ovFrameToX(m_ve, L))), x0 + 2);
    const int hw = FromDIP(7);
    const int oy = L.overview.y + FromDIP(4), oh = L.overview.height - FromDIP(8);
    if (x1 - x0 >= 3 * hw) { lh = wxRect(x0, oy, hw, oh); rh = wxRect(x1 - hw, oy, hw, oh); }
    else { lh = wxRect(x0 - hw, oy, hw, oh); rh = wxRect(x1, oy, hw, oh); }
}

double WaveformPanel::specYToFreq(double y, const Layout& L) const
{
    const double t = L.spec.height > 0 ? (y - L.spec.y) / L.spec.height : 0;
    return std::exp(std::log(m_fHi) + (std::log(m_fLo) - std::log(m_fHi)) * t);
}

double WaveformPanel::specFreqToY(double f, const Layout& L) const
{
    return L.spec.y + (std::log(m_fHi) - std::log(f)) / (std::log(m_fHi) - std::log(m_fLo)) * L.spec.height;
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
    p.peak = m_peakColor;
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
        d[0] = (unsigned char)(bg.Red() + (d[0] - bg.Red()) * 0.40);
        d[1] = (unsigned char)(bg.Green() + (d[1] - bg.Green()) * 0.40);
        d[2] = (unsigned char)(bg.Blue() + (d[2] - bg.Blue()) * 0.40);
    }
    m_ovDim = wxBitmap(img, 24);
    m_ovKey = k;
    return true;
}

void WaveformPanel::shownRanges(int64_t& la, int64_t& lb, int& loopMode, int64_t& sa, int64_t& sb) const
{
    // Round 9 loop-feel: one range per meaning. A select drag that will become the loop on release
    // is drawn as the loop itself (the old loop is not drawn meanwhile), so the screen never shows
    // the new part and the loop as two ranges of the same thing. A highlight equal to the loop is
    // drawn only as the loop.
    if (m_drag == Drag::Select && m_dragMoved && m_dragSetsLoop && m_selB > m_selA) {
        la = m_selA; lb = m_selB; loopMode = 1; sa = sb = 0;
        return;
    }
    la = m_loopA; lb = m_loopB;
    loopMode = m_loopB > m_loopA ? (m_loopOn ? 1 : 2) : 0;
    const bool selIsLoop = m_hasSel && m_selA == m_loopA && m_selB == m_loopB;
    const bool showSel = (m_drag == Drag::Select && m_dragMoved) || (m_hasSel && !selIsLoop);
    sa = showSel ? m_selA : 0;
    sb = showSel ? m_selB : 0;
}

WaveformPanel::WaveKey WaveformPanel::overlayKey(int w, int h) const
{
    int64_t la, lb, sa, sb;
    int mode;
    shownRanges(la, lb, mode, sa, sb);
    return WaveKey{m_vs, m_ve, w, h, int(m_style), m_vzoom, m_audio.get(), la, lb, mode, sa, sb};
}

void WaveformPanel::buildGridAndTint(int width, std::vector<uint8_t>& grid, std::vector<uint8_t>* tint) const
{
    const int sr = m_audio->sampleRate;
    const double k = fpp();
    const Ticks t = ChooseTicks(k / sr, FromDIP(k < 1.0 ? 150 : 96));
    grid.assign(size_t(width), 0);
    const double t0 = m_vs / sr, t1 = m_ve / sr;
    const double minorPx = t.minor * sr / k;
    for (long long i = (long long)std::ceil(t0 / t.minor); double(i) * t.minor <= t1; ++i) {
        const bool major = i % t.div == 0;
        if (!major && minorPx < FromDIP(10)) continue;
        const int x = int(std::floor(frameToXD(double(i) * t.minor * sr)));
        if (x >= 0 && x < width) grid[size_t(x)] = major ? 1 : 2;
    }
    if (!tint) return;
    const WaveKey kk = overlayKey(width, 0);
    tint->clear();
    if (!kk.loopMode && kk.selB <= kk.selA) return;
    tint->assign(size_t(width), 0);
    auto mark = [&](int64_t a, int64_t b, uint8_t bit) {
        const int x0 = int(std::clamp(std::floor(frameToXD(double(a))), 0.0, double(width)));
        const int x1 = int(std::clamp(std::ceil(frameToXD(double(b))), 0.0, double(width)));
        for (int x = x0; x < x1; ++x) (*tint)[size_t(x)] |= bit;
    };
    if (kk.loopMode) {   // dim what is OUTSIDE the loop so the looped passage stays vivid
        mark(std::numeric_limits<int64_t>::min() / 4, kk.loopA, kk.loopMode == 1 ? 1 : 2);
        mark(kk.loopB, std::numeric_limits<int64_t>::max() / 4, kk.loopMode == 1 ? 1 : 2);
    }
    if (kk.selB > kk.selA) mark(kk.selA, kk.selB, 4);
}

bool WaveformPanel::ensureWave(const Layout& L)
{
    m_stats.rasterized = false;
    m_stats.rasterMs = 0;
    if (L.lanes.height < 8) return false;
    const WaveKey k = overlayKey(L.lanes.width, L.lanes.height);
    if (m_waveBmp.IsOk() && k == m_waveKey) return false;
    WaveRasterParams p;
    p.peaks = &m_peaks;
    p.width = L.lanes.width; p.height = L.lanes.height;
    p.viewStart = m_vs;
    p.framesPerPixel = fpp();
    p.vzoom = m_vzoom;
    p.style = m_style;
    p.peak = m_peakColor;
    const int gap = FromDIP(3);
    const int nch = std::max(1, m_peaks.channels());
    if (nch >= 2) {
        const int h0 = (p.height - gap) / 2;
        p.lanes.push_back(WaveLane{0, h0, 0});
        p.lanes.push_back(WaveLane{h0 + gap, p.height - h0 - gap, 1});
    } else {
        p.lanes.push_back(WaveLane{0, p.height, 0});
    }
    buildGridAndTint(p.width, p.gridColumns, &p.tint);
    const auto st = RasterizeWave(p, m_waveBmp);
    m_stats.rasterized = true;
    m_stats.rasterMs = st.summarizeMs + st.fillMs;
    m_stats.lineMode = st.lineMode;
    m_waveKey = k;
    return true;
}

bool WaveformPanel::ensureSpec(const Layout& L)
{
    m_stats.specMs = 0;
    if (L.spec.height < 8) return false;
    const int gen = m_spec.ready() ? m_spec.generation() : -1;
    SpecKey k{overlayKey(L.spec.width, L.spec.height), m_fLo, m_fHi, gen};
    k.wave.vz = 0;      // amplitude zoom does not affect the spectrum
    k.wave.style = 0;
    if (m_specBmp.IsOk() && k == m_specKey) return false;
    const auto t0 = std::chrono::steady_clock::now();
    const ColKey ck{m_vs, fpp(), L.spec.width, gen};
    if (!(ck == m_colKey)) {
        const auto cs = m_spec.columns(m_vs, fpp(), L.spec.width, m_specCols);
        m_stats.specDetail = cs.detail;
        m_colKey = ck;
    }
    SpecRasterParams p;
    p.spec = &m_spec;
    p.columns = &m_specCols;
    p.width = L.spec.width; p.height = L.spec.height;
    p.fLo = m_fLo; p.fHi = m_fHi;
    p.loDb = m_spec.displayLoDb(); p.hiDb = m_spec.displayHiDb();
    buildGridAndTint(p.width, p.gridColumns, &p.tint);
    for (int m : kOpenStrings) p.guideFreqs.push_back(MidiToHz(m));
    RasterizeSpectrum(p, m_specBmp);
    m_stats.specMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_specKey = k;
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
    const double k = fpp();
    const bool sampleLevel = k < 1.0;
    const Ticks t = ChooseTicks(k / sr, FromDIP(sampleLevel ? 150 : 96));
    const double minorPx = t.minor * sr / k;
    wxFont f = GetFont();
    f.SetPointSize(8);
    dc.SetFont(f);
    wxFont fs = f;
    fs.SetPointSize(7);
    const double t0 = m_vs / sr, t1 = m_ve / sr;
    const wxPen majorPen(wxColour(130, 138, 156)), minorPen(wxColour(74, 81, 96)), samplePen(wxColour(96, 120, 150));
    const int bottom = r.GetBottom();
    const int textY = r.y + FromDIP(2);
    // individual samples as ticks once they are a few pixels apart
    if (1.0 / k >= FromDIP(5)) {
        dc.SetPen(samplePen);
        for (int64_t i = std::max<int64_t>(0, int64_t(std::floor(m_vs))); double(i) <= m_ve; ++i) {
            const int x = int(std::lround(frameToXD(double(i))));
            dc.DrawLine(x, bottom - FromDIP(3), x, bottom);
        }
    }
    for (long long i = (long long)std::floor(t0 / t.minor); double(i) * t.minor <= t1 + t.minor; ++i) {
        const double ts = double(i) * t.minor;
        const int x = int(std::floor(frameToXD(ts * sr)));
        if (x < -300 || x > r.GetRight() + 1) continue;
        if (i % t.div == 0) {
            dc.SetPen(majorPen);
            dc.DrawLine(x, bottom - (sampleLevel ? FromDIP(7) : FromDIP(11)), x, bottom);
            dc.SetFont(f);
            dc.SetTextForeground(wc::kText);
            const wxString label = FormatClock(ts, t.decimals);
            // A label the loop's start/end line or its handle would cross is left out (never drawn cut).
            if (m_loopB > m_loopA) {
                const int lx0 = x + FromDIP(2), lx1 = x + FromDIP(6) + dc.GetTextExtent(label).x;
                const int xa = int(std::lround(frameToXD(double(m_loopA)))), xb = int(std::lround(frameToXD(double(m_loopB))));
                const int hs = FromDIP(10);
                if ((lx1 > xa - FromDIP(2) && lx0 < xa + hs) || (lx1 > xb - hs && lx0 < xb + FromDIP(2))) continue;
                int g0 = xa, g1 = xb;
                loopMoveGripX(xa, xb, g0, g1);
                if (m_loopOn && lx1 > g0 && lx0 < g1) continue;   // nor under the move grip
            }
            dc.DrawText(label, x + FromDIP(4), textY);
            if (sampleLevel) {
                dc.SetFont(fs);
                dc.SetTextForeground(wxColour(110, 150, 196));
                dc.DrawText("#" + GroupDigits(std::llround(ts * sr)), x + FromDIP(4), textY + FromDIP(14));
            }
        } else if (minorPx >= FromDIP(6)) {
            dc.SetPen(minorPen);
            dc.DrawLine(x, bottom - FromDIP(5), x, bottom);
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
        const wxString s = L.lanes.height > 0 ? "dB" : "Note";
        const wxSize ts = dc.GetTextExtent(s);
        dc.DrawText(s, g.x + (g.width - ts.x) / 2, L.ruler.y + (L.ruler.height - ts.y) / 2);
    }
    if (L.lanes.height >= 8) {
        const int nch = std::max(1, m_peaks.channels());
        const int gap = FromDIP(3);
        const int h0 = nch >= 2 ? (L.lanes.height - gap) / 2 : L.lanes.height;
        struct LaneY { int top, h; };
        std::vector<LaneY> lanes{{L.lanes.y, h0}};
        if (nch >= 2) lanes.push_back({L.lanes.y + h0 + gap, L.lanes.height - h0 - gap});
        static const double dbs[] = {0, -3, -6, -9, -12, -18, -24, -30, -36, -42, -48, -54, -60};
        const int th = dc.GetCharHeight();
        for (const auto& ln : lanes) {
            const double mid = ln.top + ln.h * 0.5, half = ln.h * 0.46;
            dc.SetPen(wxPen(wc::kCenter));
            std::vector<double> placed{mid};
            auto label = [&](double y, const wxString& s) {
                const wxSize ts = dc.GetTextExtent(s);
                dc.DrawLine(g.x, int(y), g.x + FromDIP(4), int(y));
                dc.DrawText(s, g.GetRight() - ts.x - FromDIP(5), int(y - th / 2.0));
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
    if (L.spec.height >= 8) drawSpecGutter(dc, L);
}

// Piano-key strip + note / Hz labels for the spectral display. The guitar's
// open strings (E2 A2 D3 G3 B3 E4) are highlighted on the keys and labeled first.
void WaveformPanel::drawSpecGutter(wxDC& dc, const Layout& L)
{
    const wxRect g = L.gutter;
    const wxRect s = L.spec;
    const int kx = g.x + FromDIP(2), kw = FromDIP(10);
    dc.SetClippingRegion(wxRect(g.x + 1, s.y, g.width - 1, s.height));
    const int m0 = int(std::floor(HzToMidi(m_fLo))) - 1, m1 = int(std::ceil(HzToMidi(m_fHi))) + 1;
    const double semiPx = s.height / (12.0 * std::log2(m_fHi / m_fLo));
    const wxColour accent = wc::kAccent;
    if (semiPx >= 1.6) {
        // a real keyboard: white keys meet under the black ones
        auto isBlack = [](int m) { const int pc = ((m % 12) + 12) % 12; return pc == 1 || pc == 3 || pc == 6 || pc == 8 || pc == 10; };
        auto yOf = [&](double midi) { return specFreqToY(MidiToHz(midi), L); };
        for (int m = m0; m <= m1; ++m) {
            if (isBlack(m)) continue;
            const double lo = isBlack(m - 1) ? m - 1.0 : m - 0.5, hi = isBlack(m + 1) ? m + 1.0 : m + 0.5;
            const int y0 = int(std::lround(yOf(hi))), y1 = std::max(y0 + 1, int(std::lround(yOf(lo))));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(IsOpenString(m) ? wxColour(96, 198, 250) : (m % 12 == 0 ? wxColour(214, 218, 228) : wxColour(186, 192, 204))));
            dc.DrawRectangle(kx, y0, kw, y1 - y0);
            if (semiPx >= 3) {
                dc.SetPen(wxPen(wxColour(96, 102, 116)));
                dc.DrawLine(kx, y1, kx + kw, y1);
            }
        }
        for (int m = m0; m <= m1; ++m) {
            if (!isBlack(m)) continue;
            const int y0 = int(std::lround(yOf(m + 0.42))), y1 = std::max(y0 + 1, int(std::lround(yOf(m - 0.42))));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(wxColour(22, 24, 30)));
            dc.DrawRectangle(kx, y0, kw * 6 / 10, y1 - y0);
        }
    } else {
        for (int m = m0; m <= m1; ++m) {
            if (m % 12 != 0 && !IsOpenString(m)) continue;
            const int y = int(std::lround(specFreqToY(MidiToHz(m), L)));
            dc.SetPen(wxPen(IsOpenString(m) ? accent : wxColour(150, 156, 170)));
            dc.DrawLine(kx, y, kx + kw, y);
        }
    }
    // labels: open strings first, then octave Es, then Hz marks
    wxFont f = GetFont();
    f.SetPointSize(7);
    dc.SetFont(f);
    const int th = dc.GetCharHeight();
    std::vector<double> placed;
    auto place = [&](double hz, const wxString& text, const wxColour& col) {
        if (hz <= m_fLo || hz >= m_fHi) return;
        const double y = specFreqToY(hz, L);
        if (y < s.y + th * 0.5 || y > s.GetBottom() - th * 0.5) return;
        for (double py : placed) if (std::abs(py - y) < th * 1.05) return;
        placed.push_back(y);
        dc.SetTextForeground(col);
        dc.SetPen(wxPen(col));
        dc.DrawLine(kx + kw, int(y), kx + kw + FromDIP(3), int(y));
        dc.DrawText(text, kx + kw + FromDIP(5), int(y - th / 2.0));
    };
    const wxColour strCol(120, 210, 255), noteCol(200, 206, 220), hzCol(128, 136, 152);
    for (int m : {40, 64, 45, 50, 55, 59}) place(MidiToHz(m), NoteName(m), strCol);
    for (int m : {52, 76, 88, 100, 28}) place(MidiToHz(m), NoteName(m), noteCol);
    for (double hz : {100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0, 16000.0, 20.0, 50.0})
        place(hz, hz >= 1000 ? wxString::Format("%gk", hz / 1000) : wxString::Format("%g", hz), hzCol);
    dc.DestroyClippingRegion();
}

std::vector<WaveformPanel::Button> WaveformPanel::buttons(const Layout& L) const
{
    const PlaybackEngine& eng = AppContext::Get().engine();
    const bool muteL = eng.leftMuted(), muteR = eng.rightMuted();
    const int cacheKey = int(m_viewMode) | (int(m_style) << 2) | (m_follow ? 16 : 0) | (muteL ? 32 : 0) | (muteR ? 64 : 0);
    if (cacheKey == m_btnCacheKey && L.status == m_btnCacheRect) return m_btnCache;
    std::vector<Button> out;
    wxFont f = GetFont();
    f.SetPointSize(8);
    struct Def { int id; wxString label; bool active; int glyph; const char* tip; int gapBefore; };
    const Def row1[] = {
        {BTN_MUTE_L, "Mute L", muteL, G_NONE, "Mute the left channel: hear only the right (Shift+L)", 0},
        {BTN_MUTE_R, "Mute R", muteR, G_NONE, "Mute the right channel: hear only the left (Shift+R)", 0},
        {BTN_VIEW_WAVE, "Waveform", m_viewMode == WaveView::Wave, G_NONE, "Waveform only (S cycles the views)", 10},
        {BTN_VIEW_SPLIT, "Split", m_viewMode == WaveView::Split, G_NONE, "Waveform above, spectrum below (drag the divider)", 0},
        {BTN_VIEW_SPEC, "Spectrum", m_viewMode == WaveView::Spectrum, G_NONE, "Spectral display: see the notes (Alt+wheel zooms frequency)", 0},
        {BTN_STYLE, "Band tint", m_style == WaveStyle::Spectral, G_NONE, "Lightly tint the waveform by its bass / mid / treble balance (off: solid single color)", 10},
        {BTN_FOLLOW, "Follow", m_follow, G_NONE, "Page the view to follow the playhead (P)", 4},
    };
    const Def row2[] = {
        {BTN_AMP_OUT, "", false, G_AMP_OUT, "Zoom out amplitude (Shift+Down, Alt+wheel)", 0},
        {BTN_AMP_IN, "", false, G_AMP_IN, "Zoom in amplitude (Shift+Up, Alt+wheel)", 0},
        {BTN_OUT, "", false, G_ZOOM_OUT, "Zoom out time (-, wheel)", 10},
        {BTN_IN, "", false, G_ZOOM_IN, "Zoom in time (+, wheel)", 0},
        {BTN_FIT, "Full", false, G_NONE, "Zoom out full: the whole song (F)", 4},
        {BTN_SEL, "Selection", false, G_NONE, "Zoom to the selection / loop (Z)", 4},
        {BTN_ZOOM_MENU, wxString::FromUTF8("Zoom to \xE2\x96\xBE"), false, G_CLOCK, "Zoom to a time span (5 ms .. 30 s), or to the loop start / end", 4},
    };
    const int h = FromDIP(21);
    auto rowOut = [&](const Def* defs, int n, int y) {
        int x = L.status.GetRight() - FromDIP(8);
        for (int i = n - 1; i >= 0; --i) {
            int tw = 0, th = 0;
            if (!defs[i].label.empty()) GetTextExtent(defs[i].label, &tw, &th, nullptr, nullptr, &f);
            int w = defs[i].label.empty() ? FromDIP(26) : tw + FromDIP(defs[i].glyph ? 30 : 16);
            w = std::max(w, FromDIP(26));
            x -= w;
            out.push_back(Button{wxRect(x, y, w, h), defs[i].id, defs[i].label, defs[i].active, defs[i].glyph, defs[i].tip});
            // segmented group: no gap between the three view buttons
            const bool seg = defs[i].id == BTN_VIEW_SPEC || defs[i].id == BTN_VIEW_SPLIT;
            x -= seg ? 0 : FromDIP(4) + FromDIP(defs[i].gapBefore);
        }
    };
    // a stacked strip (see statusGeom) keeps its buttons on the lower tier
    const int by = L.status.height >= FromDIP(kStackedH - 2) ? L.status.y + FromDIP(kTierDip) : L.status.y;
    rowOut(row1, int(std::size(row1)), by + FromDIP(6));
    rowOut(row2, int(std::size(row2)), by + FromDIP(31));
    m_btnCache = out;
    m_btnCacheRect = L.status;
    m_btnCacheKey = cacheKey;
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
    case BTN_AMP_IN:
        if (m_viewMode == WaveView::Spectrum) zoomFreq(1.25, std::sqrt(m_fLo * m_fHi));
        else setVerticalZoom(m_vzoom * 1.5);
        break;
    case BTN_AMP_OUT:
        if (m_viewMode == WaveView::Spectrum) zoomFreq(0.8, std::sqrt(m_fLo * m_fHi));
        else setVerticalZoom(m_vzoom / 1.5);
        break;
    case BTN_FIT: setViewExact(0, m_audio ? double(m_audio->frames()) : 0, true); break;
    case BTN_SEL: zoomToSelection(); break;
    case BTN_FOLLOW: m_follow = !m_follow; break;
    case BTN_STYLE: setStyle(m_style == WaveStyle::Spectral ? WaveStyle::Classic : WaveStyle::Spectral); break;
    case BTN_VIEW_WAVE: setViewMode(WaveView::Wave); break;
    case BTN_VIEW_SPLIT: setViewMode(WaveView::Split); break;
    case BTN_VIEW_SPEC: setViewMode(WaveView::Spectrum); break;
    case BTN_ZOOM_MENU: {
        for (const Button& b : buttons(layout()))
            if (b.id == BTN_ZOOM_MENU) showZoomMenu(wxPoint(b.r.x, b.r.y));
        break;
    }
    case BTN_MUTE_L: toggleChannelMute(0); return;
    case BTN_MUTE_R: toggleChannelMute(1); return;
    }
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::showZoomMenu(const wxPoint& at)
{
    wxMenu menu;
    int id = kMenuZoomBase;
    for (const ZoomPreset& p : kZoomPresets) menu.Append(id++, p.label);
    menu.AppendSeparator();
    const bool hasLoop = m_loopB > m_loopA;
    menu.Append(kMenuZoomBase + 50, "Loop start (100 ms around it)")->Enable(hasLoop);
    menu.Append(kMenuZoomBase + 51, "Loop end (100 ms around it)")->Enable(hasLoop);
    menu.Append(kMenuZoomBase + 52, "Playhead (100 ms around it)");
    menu.AppendSeparator();
    menu.Append(kMenuZoomBase + 53, "Selection / loop\tZ")->Enable(m_hasSel || hasLoop);
    menu.Append(kMenuZoomBase + 54, "Whole song\tF");
    menu.Bind(wxEVT_MENU, [this](wxCommandEvent& e) {
        const int i = e.GetId() - kMenuZoomBase;
        if (i >= 0 && i < int(std::size(kZoomPresets))) zoomToSpan(kZoomPresets[i].seconds, true);
        else if (i == 50) zoomAround(double(m_loopA), 0.1, true);
        else if (i == 51) zoomAround(double(m_loopB), 0.1, true);
        else if (i == 52) zoomAround(double(m_playhead), 0.1, true);
        else if (i == 53) zoomToSelection();
        else if (i == 54) setViewExact(0, m_audio ? double(m_audio->frames()) : 0, true);
    });
    PopupMenu(&menu, at.x, at.y - FromDIP(4) - menu.GetMenuItemCount() * 0);
}

// Buttons are drawn into a cached bitmap with anti-aliased glyphs; the hover
// outline is added per frame in drawDynamic.
void WaveformPanel::drawButtons(wxDC& dc, const Layout& L)
{
    const auto bs = buttons(L);
    const wxSize sz(L.status.width, L.status.height);
    const PlaybackEngine& eng = AppContext::Get().engine();
    const int key = int(m_viewMode) | (int(m_style) << 2) | (m_follow ? 16 : 0) | (eng.leftMuted() ? 32 : 0) | (eng.rightMuted() ? 64 : 0);
    if (!m_btnBmp.IsOk() || m_btnSize != sz || m_btnKey != key) {
        m_btnBmp.Create(std::max(1, sz.x), std::max(1, sz.y), 24);
        wxMemoryDC md(m_btnBmp);
        md.SetBackground(wxBrush(wc::kPanel));
        md.Clear();
        std::unique_ptr<wxGraphicsContext> gc(wxGraphicsContext::Create(md));
        if (gc) {
            gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
            wxFont f = GetFont();
            f.SetPointSize(8);
            for (const Button& b0 : bs) {
                wxRect r = b0.r;
                r.y -= L.status.y;
                const bool act = b0.active;
                gc->SetPen(wxPen(act ? wxColour(64, 170, 220) : wxColour(66, 74, 90)));
                gc->SetBrush(wxBrush(act ? wxColour(26, 70, 96) : wxColour(36, 40, 50)));
                gc->DrawRoundedRectangle(r.x + 0.5, r.y + 0.5, r.width - 1, r.height - 1, FromDIP(4));
                const wxColour fg = act ? wxColour(220, 242, 255) : wc::kText;
                double gx = r.x + r.width / 2.0, gy = r.y + r.height / 2.0;
                if (b0.glyph && !b0.label.empty()) gx = r.x + FromDIP(13);
                const double u = FromDIP(1);
                wxGraphicsPath p = gc->CreatePath();
                switch (b0.glyph) {
                case G_ZOOM_IN: case G_ZOOM_OUT: {
                    const double cx = gx - 1.5 * u, cy = gy - 1.5 * u, rad = 4.6 * u;
                    p.AddCircle(cx, cy, rad);
                    p.MoveToPoint(cx + rad * 0.72, cy + rad * 0.72);
                    p.AddLineToPoint(cx + rad * 1.55, cy + rad * 1.55);
                    p.MoveToPoint(cx - 2.4 * u, cy); p.AddLineToPoint(cx + 2.4 * u, cy);
                    if (b0.glyph == G_ZOOM_IN) { p.MoveToPoint(cx, cy - 2.4 * u); p.AddLineToPoint(cx, cy + 2.4 * u); }
                    // small horizontal arrows under the lens: time axis
                    break;
                }
                case G_AMP_IN: case G_AMP_OUT: {
                    // vertical double arrow (amplitude) + / -
                    const double ax = gx - 3.5 * u;
                    p.MoveToPoint(ax, gy - 6 * u); p.AddLineToPoint(ax, gy + 6 * u);
                    p.MoveToPoint(ax - 2.5 * u, gy - 3.5 * u); p.AddLineToPoint(ax, gy - 6 * u); p.AddLineToPoint(ax + 2.5 * u, gy - 3.5 * u);
                    p.MoveToPoint(ax - 2.5 * u, gy + 3.5 * u); p.AddLineToPoint(ax, gy + 6 * u); p.AddLineToPoint(ax + 2.5 * u, gy + 3.5 * u);
                    const double sx = gx + 3.5 * u;
                    p.MoveToPoint(sx - 2.6 * u, gy); p.AddLineToPoint(sx + 2.6 * u, gy);
                    if (b0.glyph == G_AMP_IN) { p.MoveToPoint(sx, gy - 2.6 * u); p.AddLineToPoint(sx, gy + 2.6 * u); }
                    break;
                }
                case G_CLOCK: {
                    p.AddCircle(gx, gy, 5 * u);
                    p.MoveToPoint(gx, gy - 3 * u); p.AddLineToPoint(gx, gy); p.AddLineToPoint(gx + 2.4 * u, gy + 1.4 * u);
                    break;
                }
                default: break;
                }
                if (b0.glyph) {
                    gc->SetPen(wxPen(fg, std::max(1, FromDIP(1)) * 1.4));
                    gc->SetBrush(*wxTRANSPARENT_BRUSH);
                    gc->StrokePath(p);
                }
                if (!b0.label.empty()) {
                    gc->SetFont(f, fg);
                    double tw = 0, th = 0;
                    gc->GetTextExtent(b0.label, &tw, &th);
                    const double tx = b0.glyph ? r.x + FromDIP(24) : r.x + (r.width - tw) / 2;
                    gc->DrawText(b0.label, tx, r.y + (r.height - th) / 2);
                }
            }
        }
        m_btnSize = sz;
        m_btnKey = key;
    }
    if (bs.empty()) return;
    int x0 = sz.x;
    for (const Button& b : bs) x0 = std::min(x0, b.r.x);
    x0 = std::max(0, x0 - FromDIP(2));
    // two-tier strip: the buttons own the top tier only (the readouts row lies below them);
    // stacked: they own the lower tier only (the table and the slot are above them)
    const StatusGeom g = statusGeom(L);
    const int y0 = g.stacked ? FromDIP(kTierDip) : 0;
    const int h = g.twoTier ? std::min(sz.y, FromDIP(kTierDip)) : sz.y - y0;
    wxMemoryDC src(m_btnBmp);
    dc.Blit(x0, L.status.y + y0, sz.x - x0, h, &src, x0, y0);
}

// ---- Selection / View table (an audio editor's Selection/View panel, inline)

void WaveformPanel::selectionShown(int64_t& a, int64_t& b, bool& isLoop, bool& isPoint) const
{
    isLoop = isPoint = false;
    // The loop range has exactly one editable home (the LOOP RANGE card), so this table never
    // shows the loop: it shows the edit selection, or with none the playhead as a zero-length
    // point (as an audio editor's Selection/View panel does).
    if (m_hasSel) { a = m_selA; b = m_selB; return; }
    a = b = m_playhead;
    isPoint = true;
}

int WaveformPanel::fieldDecimals() const
{
    const double span = m_audio ? (m_ve - m_vs) / m_audio->sampleRate : 1;
    return span < 0.5 ? 5 : 3;
}

wxString WaveformPanel::fieldText(Field f) const
{
    if (!m_audio) return "";
    const double sr = m_audio->sampleRate;
    const int dec = fieldDecimals();
    int64_t a, b; bool isLoop, isPoint;
    selectionShown(a, b, isLoop, isPoint);
    switch (f) {
    case Field::SelStart: return FormatClock(a / sr, dec);
    case Field::SelEnd: return FormatClock(b / sr, dec);
    case Field::SelDur: return FormatClock((b - a) / sr, dec);
    case Field::ViewStart: return FormatClock(m_vs / sr, dec);
    case Field::ViewEnd: return FormatClock(m_ve / sr, dec);
    case Field::ViewDur: return FormatClock((m_ve - m_vs) / sr, dec);
    default: return "";
    }
}

std::vector<WaveformPanel::FieldRect> WaveformPanel::fieldRects(const Layout& L) const
{
    std::vector<FieldRect> out;
    const StatusGeom g = statusGeom(L);
    const int* colX = g.col;
    const int rowY[2] = {L.status.y + FromDIP(21), L.status.y + FromDIP(38)};
    const int w = g.fieldW, h = FromDIP(16);
    for (int r = 0; r < 2; ++r)
        for (int c = 0; c < 3; ++c)
            out.push_back({Field(r * 3 + c), wxRect(colX[c] - FromDIP(4), rowY[r] - FromDIP(1), w, h)});
    return out;
}

void WaveformPanel::beginEdit(Field f)
{
    if (!m_audio || f == Field::None) return;
    const Layout L = layout();
    wxRect r;
    for (const auto& fr : fieldRects(L)) if (fr.f == f) r = fr.r;
    if (!m_edit) {
        m_edit = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER | wxBORDER_SIMPLE);
        m_edit->SetBackgroundColour(wxColour(10, 12, 16));
        m_edit->SetForegroundColour(wxColour(230, 240, 255));
        wxFont fnt = GetFont();
        fnt.SetPointSize(8);
        m_edit->SetFont(fnt);
        m_edit->SetToolTip("Exact time: m:ss.fff, seconds (83.25), 120ms or #samples.  Enter applies, Esc cancels, Tab next");
        m_edit->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { commitEdit(); SetFocus(); });
        m_edit->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE) { cancelEdit(); SetFocus(); return; }
            if (e.GetKeyCode() == WXK_TAB) {
                const Field cur = m_editField;
                commitEdit();
                int n = (int(cur) + (e.ShiftDown() ? 5 : 1)) % 6;
                CallAfter([this, n] { beginEdit(Field(n)); });
                return;
            }
            e.Skip();
        });
        m_edit->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            e.Skip();
            if (m_editField != Field::None) CallAfter([this] { if (m_edit && m_edit->IsShown() && !m_edit->HasFocus()) commitEdit(); });
        });
    }
    m_editField = f;
    m_edit->SetSize(r.x, r.y - FromDIP(1), r.width, r.height + FromDIP(3));
    m_edit->ChangeValue(fieldText(f));
    m_edit->Show();
    m_edit->SetFocus();
    m_edit->SelectAll();
}

void WaveformPanel::cancelEdit()
{
    m_editField = Field::None;
    if (m_edit && m_edit->IsShown()) m_edit->Hide();
    Refresh(false);
}

void WaveformPanel::commitEdit()
{
    if (!m_edit || m_editField == Field::None) return;
    const Field f = m_editField;
    m_editField = Field::None;
    double frames = 0;
    if (m_audio && ParseClock(m_edit->GetValue(), m_audio->sampleRate, frames)) applyField(f, frames);
    else wxBell();
    m_edit->Hide();
    Refresh(false);
}

bool WaveformPanel::applyField(Field f, double frames)
{
    if (!m_audio) return false;
    const double len = double(m_audio->frames());
    frames = std::clamp(frames, 0.0, len);
    if (f == Field::ViewStart || f == Field::ViewEnd || f == Field::ViewDur) {
        double s = m_vs, e = m_ve;
        if (f == Field::ViewStart) { const double span = e - s; s = frames; e = s + span; }
        else if (f == Field::ViewEnd) { if (frames <= s) return false; e = frames; }
        else { if (frames <= 0) return false; e = s + frames; }
        setViewExact(s, e, true);
        return true;
    }
    int64_t a, b; bool isLoop, isPoint;
    selectionShown(a, b, isLoop, isPoint);
    const int64_t v = int64_t(std::llround(frames));
    if (f == Field::SelStart) {
        const int64_t dur = b - a;
        a = v;
        if (b <= a) b = std::min<int64_t>(int64_t(len), a + std::max<int64_t>(dur, 1));
    } else if (f == Field::SelEnd) {
        if (v <= a) return false;
        b = v;
    } else if (f == Field::SelDur) {
        if (v <= 0) return false;
        b = std::min<int64_t>(int64_t(len), a + v);
    }
    if (b <= a) return false;
    setSelection(a, b);
    if (m_linkLoop) {
        if (onRangeTyped) onRangeTyped(a, b);
        else if (onRangeSelected) onRangeSelected(a, b);
    }
    if (double(a) < m_vs || double(b) > m_ve) zoomToSelection();
    return true;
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
    wxFont fh = f;
    fh.SetPointSize(7);
    const int sr = m_audio->sampleRate;

    // -- Selection / View table
    const auto fields = fieldRects(L);
    const wxPoint mouse = m_hoverHit == Hit::Status ? wxPoint(m_hoverX, m_hoverY) : wxPoint(-1, -1);
    dc.SetFont(fh);
    dc.SetTextForeground(wc::kTextDim);
    const char* heads[3] = {"Start", "End", "Duration"};
    for (int c = 0; c < 3; ++c) dc.DrawText(heads[c], fields[size_t(c)].r.x + FromDIP(4), r.y + FromDIP(5));
    int64_t a, b; bool isLoop, isPoint;
    selectionShown(a, b, isLoop, isPoint);
    dc.SetFont(f);
    const int ch = dc.GetCharHeight();
    dc.SetTextForeground(wc::kText);
    dc.DrawText("Selection", FromDIP(10), fields[0].r.y + (fields[0].r.height - ch) / 2);
    dc.SetTextForeground(wc::kText);
    dc.DrawText("View", FromDIP(10), fields[3].r.y + (fields[3].r.height - ch) / 2);
    for (const auto& fr : fields) {
        if (m_edit && m_edit->IsShown() && fr.f == m_editField) continue;
        const bool hover = fr.r.Contains(mouse);
        if (hover) {
            dc.SetPen(wxPen(wxColour(70, 110, 150)));
            dc.SetBrush(wxBrush(wxColour(20, 30, 42)));
            dc.DrawRoundedRectangle(fr.r, FromDIP(3));
        }
        const bool dim = isPoint && int(fr.f) <= int(Field::SelDur);
        dc.SetTextForeground(dim ? wxColour(70, 110, 150) : kField);
        // No edit selection: show placeholders (still click-to-type), never a time that could be
        // mistaken for the loop range.
        const wxString txt = dim && !hover ? wxString::FromUTF8("\xE2\x80\x94") : fieldText(fr.f);
        dc.DrawText(txt, fr.r.x + FromDIP(4), fr.r.y + (fr.r.height - ch) / 2);
    }

    // -- readouts
    const StatusGeom g = statusGeom(L);
    if (!g.slot.IsEmpty()) {
        // thin rules around the slot (the edit piece's Level control sits in it)
        dc.SetPen(wxPen(wc::kGridMajor));
        const int y0 = r.y + FromDIP(7), y1 = g.slot.GetBottom() - FromDIP(5);
        dc.DrawLine(g.slot.x - FromDIP(6), y0, g.slot.x - FromDIP(6), y1);
        dc.DrawLine(g.slot.GetRight() + FromDIP(7), y0, g.slot.GetRight() + FromDIP(7), y1);
    }
    const int ix = g.readX;
    // two-tier: the three readout groups follow each other on the bottom row
    const int groupGap = FromDIP(22);
    int row[3] = {r.y + FromDIP(5), r.y + FromDIP(21), r.y + FromDIP(38)};
    if (g.twoTier) {
        row[0] = row[1] = row[2] = g.readRowY + 1 + (r.GetBottom() - g.readRowY - ch) / 2;
        dc.SetPen(wxPen(wc::kGridMajor));
        dc.DrawLine(FromDIP(10), g.readRowY, r.GetRight() - FromDIP(8), g.readRowY);
    } else if (g.stacked) {
        for (int i = 0; i < 3; ++i) row[i] += g.tierY - r.y;
        dc.SetPen(wxPen(wc::kGridMajor));
        dc.DrawLine(FromDIP(10), g.tierY, r.GetRight() - FromDIP(8), g.tierY);
    }
    int bx = r.GetRight();
    if (g.twoTier) bx = r.GetRight() + 1;
    else for (const Button& bt : buttons(L)) bx = std::min(bx, bt.r.x);
    m_statusDropped = 0;
    if (bx - ix > FromDIP(80)) {
        const int right = bx - FromDIP(8);
        dc.SetClippingRegion(wxRect(ix, r.y, right - ix, r.height));
        const double zoom = double(m_audio->frames()) / std::max(1e-9, m_ve - m_vs);
        const double k = fpp();
        int x = ix;
        // A token that does not fit whole is left out with the rest of its row (never cut mid-word);
        // m_statusDropped counts them (the strip is sized so that it stays 0).
        bool rowFull = false;
        auto put = [&](int y, const wxString& s, const wxColour& c, int gapAfter) {
            if (x == ix) rowFull = false;
            const int w = dc.GetTextExtent(s).x;
            if (rowFull || x + w > right) { rowFull = true; ++m_statusDropped; return; }
            dc.SetTextForeground(c);
            dc.DrawText(s, x, y);
            x += w + gapAfter;
        };
        dc.SetFont(f);
        // two-tier: the Zoom and Cursor groups keep a fixed width, so Amplitude / Spectrum stay put as
        // the pointer moves (when the row has room for that)
        int reserve[2] = {0, 0}, group = 0, groupX = ix;
        if (g.twoTier) {
            auto tw = [&](const wxString& s) { return dc.GetTextExtent(s).x; };
            reserve[0] = tw("Zoom") + FromDIP(6) + tw("99.9x") + FromDIP(8) + tw("9999 samples/px");
            reserve[1] = tw("Cursor") + FromDIP(6) + tw("3:52.12345") + FromDIP(8) + tw("#10 240 000") + FromDIP(10) +
                         tw(NoteName(70) + " +50" + kCent) + FromDIP(6) + tw("10.00 kHz");
            const int rest = tw("Amplitude") + FromDIP(6) + tw("x10.0") + FromDIP(12) + tw("Spectrum") + FromDIP(6) +
                             tw(wxString::FromUTF8("50 Hz \xE2\x80\x93 10.0 kHz"));
            if (ix + reserve[0] + reserve[1] + 2 * groupGap + rest > right) reserve[0] = reserve[1] = 0;
        }
        auto nextGroup = [&]() {
            if (!g.twoTier) { x = ix; return; }
            x = std::max(x, groupX + reserve[std::min(group, 1)]) + groupGap;
            groupX = x;
            ++group;
        };
        put(row[0], "Zoom", wc::kTextDim, FromDIP(6));
        put(row[0], zoom >= 10 ? wxString::Format("%.0fx", zoom) : wxString::Format("%.1fx", zoom), wc::kText, FromDIP(8));
        put(row[0], k >= 1.0 ? wxString::Format("%s samples/px", k >= 100 ? wxString::Format("%.0f", k) : wxString::Format("%.1f", k))
                             : wxString::Format("%.1f px/sample", 1.0 / k), wc::kTextDim, 0);
        nextGroup();
        const bool overMain = m_hoverX >= 0 && m_hoverX < L.waveW &&
                              (m_hoverHit == Hit::Lanes || m_hoverHit == Hit::Ruler || m_hoverHit == Hit::Spec);
        if (overMain) {
            const double fr = std::clamp(xToFrameD(m_hoverX), 0.0, double(m_audio->frames()));
            put(row[1], "Cursor", wc::kTextDim, FromDIP(6));
            put(row[1], FormatClock(fr / sr, k < 1 ? 5 : 3), wc::kText, FromDIP(8));
            put(row[1], "#" + GroupDigits(std::llround(fr)), wc::kTextDim, FromDIP(10));
            if (m_hoverHit == Hit::Spec && L.spec.height > 0) {
                const double hz = specYToFreq(m_hoverY, L);
                const double mid = HzToMidi(hz);
                const int m = int(std::lround(mid));
                const int cents = int(std::lround((mid - m) * 100));
                put(row[1], NoteName(m) + wxString::Format(" %+d", cents) + kCent, wxColour(120, 210, 255), FromDIP(6));
                put(row[1], hz >= 1000 ? wxString::Format("%.2f kHz", hz / 1000) : wxString::Format("%.1f Hz", hz), wc::kTextDim, 0);
            }
        } else {
            put(row[1], "Cursor", wc::kTextDim, FromDIP(6));
            put(row[1], wxString::FromUTF8("\xE2\x80\x94"), wc::kTextDim, 0);
        }
        nextGroup();
        if (L.lanes.height > 0) {
            put(row[2], "Amplitude", wc::kTextDim, FromDIP(6));
            put(row[2], wxString::Format("x%.1f", m_vzoom), wc::kText, FromDIP(12));
        }
        if (L.spec.height > 0) {
            put(row[2], "Spectrum", wc::kTextDim, FromDIP(6));
            auto hz = [](double v) { return v >= 1000 ? wxString::Format("%.1f kHz", v / 1000) : wxString::Format("%.0f Hz", v); };
            put(row[2], hz(m_fLo) + wxString::FromUTF8(" \xE2\x80\x93 ") + hz(m_fHi), wc::kText, 0);
        }
        dc.DestroyClippingRegion();
    }
}

// Static overlays: everything that depends on the view, loop and selection but
// not on the playhead / pointer. Drawn once into the cached base layer.
void WaveformPanel::drawOverlays(wxDC& dc, const Layout& L)
{
    // Plain GDI (a GDI+ context costs ~1 ms per frame to create); nothing here
    // needs alpha: loop / selection shading is baked into the rasters.
    const int top = L.ruler.y, mainTop = L.main.y, bottom = L.main.GetBottom() + 1;
    const int W = L.waveW;
    auto clampX = [&](double x) { return int(std::lround(std::clamp(x, -4.0, W + 4.0))); };
    int64_t shLA, shLB, shSA, shSB;
    int shMode;
    shownRanges(shLA, shLB, shMode, shSA, shSB);
    const wxColour loopCol = shMode == 1 ? wc::kLoop : wxColour(128, 104, 64);

    // ---- navigator: loop bar, visible-range box with two handles
    {
        const wxRect o = L.overview;
        int ox0, ox1;
        wxRect lh, rh;
        ovBox(L, ox0, ox1, lh, rh);
        const int oy = o.y + FromDIP(4), oh = o.height - FromDIP(8);
        if (shLB > shLA) {
            const int a = int(ovFrameToX(double(shLA), L)), b = int(std::ceil(ovFrameToX(double(shLB), L)));
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(loopCol));
            dc.DrawRectangle(a, o.GetBottom() - FromDIP(3), std::max(2, b - a), FromDIP(3));
        }
        dc.SetBrush(*wxTRANSPARENT_BRUSH);
        dc.SetPen(wxPen(wxColour(200, 210, 228), 1));
        dc.DrawRectangle(ox0, oy, ox1 - ox0, oh);
        for (const wxRect& h : {lh, rh}) {
            dc.SetPen(wxPen(wxColour(200, 210, 228)));
            dc.SetBrush(wxBrush(wxColour(84, 94, 114)));
            dc.DrawRoundedRectangle(h, FromDIP(2));
            dc.SetPen(wxPen(wxColour(220, 228, 244)));
            const int cx = h.x + h.width / 2;
            dc.DrawLine(cx - 1, h.y + h.height * 3 / 10, cx - 1, h.y + h.height * 7 / 10);
            dc.DrawLine(cx + 1, h.y + h.height * 3 / 10, cx + 1, h.y + h.height * 7 / 10);
        }
        dc.SetPen(wxPen(wc::kGridMajor, 1));
        dc.DrawLine(0, o.GetBottom(), W, o.GetBottom());
    }

    // ---- divider (Split)
    if (L.divider.height > 0) {
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(wc::kPanel));
        dc.DrawRectangle(L.divider);
        dc.SetPen(wxPen(wc::kGridMajor));
        dc.DrawLine(0, L.divider.y, L.divider.GetRight() + 1, L.divider.y);
        dc.DrawLine(0, L.divider.GetBottom(), L.divider.GetRight() + 1, L.divider.GetBottom());
        dc.SetPen(wxPen(wxColour(110, 118, 136)));
        const int cy = L.divider.y + L.divider.height / 2, cx = W / 2;
        for (int i = -2; i <= 2; ++i) dc.DrawRectangle(cx + i * FromDIP(5), cy, 2, 1);
    }

    // ---- loop region: bar + handles on the ruler, edge lines through the main area
    if (shLB > shLA) {
        const int a = clampX(frameToXD(double(shLA))), b = clampX(frameToXD(double(shLB)));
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
            // Round 9 loop-feel i2: the move grip on the ruler. A narrow loop gets a pill at least
            // kLoopMoveMinDip wide (that is what a drag on the ruler grabs to move it); every loop shows
            // grip lines in the middle of its ruler bar.
            if (shMode == 1) {
                int g0 = a, g1 = b;
                loopMoveGripX(a, b, g0, g1);
                const int gh = FromDIP(10), gy = L.ruler.GetBottom() - FromDIP(4) - gh + 1;
                if (g1 - g0 > b - a) {
                    dc.SetPen(wxPen(loopCol, 1));
                    dc.SetBrush(wxBrush(wxColour(70, 52, 20)));
                    dc.DrawRoundedRectangle(g0, gy, g1 - g0, gh + FromDIP(4), FromDIP(4));
                    dc.SetPen(*wxTRANSPARENT_PEN);
                    dc.SetBrush(wxBrush(loopCol));
                    dc.DrawRectangle(a, L.ruler.GetBottom() - FromDIP(4) + 1, std::max(1, b - a), FromDIP(4));
                }
                if (g1 - g0 >= FromDIP(14)) {
                    dc.SetPen(wxPen(g1 - g0 > b - a ? wxColour(255, 214, 140) : loopCol, 1));
                    const int cx = (g0 + g1) / 2;
                    for (int i = -1; i <= 1; ++i) dc.DrawLine(cx + i * FromDIP(3), gy + FromDIP(2), cx + i * FromDIP(3), gy + gh - FromDIP(1));
                }
            }
        }
    }

    // ---- selection: band on the ruler + edges (current drag, or last selection when it is not the loop)
    if (shSB > shSA) {
        const int a = clampX(frameToXD(double(shSA))), b = clampX(frameToXD(double(shSB)));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(kSelBand));
        dc.DrawRectangle(a, L.ruler.GetBottom() - FromDIP(8) + 1, std::max(1, b - a), FromDIP(3));
        dc.SetPen(wxPen(wxColour(170, 196, 235), 1));
        dc.DrawLine(a, mainTop, a, bottom);
        dc.DrawLine(b - 1, mainTop, b - 1, bottom);
    }

    const int nch = std::max(1, m_peaks.channels());
    const int gap = FromDIP(3);
    const int h0 = nch >= 2 ? (L.lanes.height - gap) / 2 : L.lanes.height;

    // ---- sample points at deep zoom (anti-aliased: GDI+)
    const double k = fpp();
    if (L.lanes.height >= 8 && k > 0 && 1.0 / k >= FromDIP(4)) {
        std::unique_ptr<wxGraphicsContext> gc;
        if (auto* mdc = wxDynamicCast(&dc, wxMemoryDC)) gc.reset(wxGraphicsContext::Create(*mdc));
        if (gc) {
            gc->Clip(L.lanes.x, L.lanes.y, L.lanes.width, L.lanes.height);
            gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
            const float* smp = m_audio->samples.data();
            const int ch = m_audio->channels;
            const double len = double(m_audio->frames());
            const double pxs = 1.0 / k;
            const double rad = std::clamp(0.9 + pxs * 0.12, 1.9, 3.6);
            const bool stems = pxs >= FromDIP(14);
            for (int c = 0; c < nch; ++c) {
                const double lt = L.lanes.y + (c == 0 ? 0 : h0 + gap);
                const double lh = c == 0 ? h0 : L.lanes.height - h0 - gap;
                const double mid = lt + lh * 0.5, half = lh * 0.46;
                const int64_t i0 = std::max<int64_t>(0, int64_t(std::floor(m_vs))), i1 = std::min<int64_t>(int64_t(len) - 1, int64_t(std::ceil(m_ve)));
                if (stems) {
                    gc->SetPen(wxPen(wxColour(120, 200, 235, 110), 1));
                    for (int64_t i = i0; i <= i1; ++i) {
                        const double x = frameToXD(double(i));
                        const double v = std::clamp(double(smp[i * ch + std::min(c, ch - 1)]) * m_peaks.displayGain(c, i) * m_vzoom, -1.06, 1.06);
                        gc->StrokeLine(x, mid, x, mid - v * half);
                    }
                }
                gc->SetPen(wxPen(wxColour(10, 20, 28), 1));
                gc->SetBrush(wxBrush(wxColour(235, 250, 255)));
                for (int64_t i = i0; i <= i1; ++i) {
                    const double x = frameToXD(double(i));
                    const double v = std::clamp(double(smp[i * ch + std::min(c, ch - 1)]) * m_peaks.displayGain(c, i) * m_vzoom, -1.06, 1.06);
                    gc->DrawRectangle(x - rad, mid - v * half - rad, 2 * rad, 2 * rad);
                }
            }
        }
    }

    // ---- lane badges
    wxFont bf = GetFont().Bold();
    bf.SetPointSize(8);
    dc.SetFont(bf);
    dc.SetTextForeground(wc::kText);
    dc.SetPen(wxPen(wxColour(44, 49, 60)));
    dc.SetBrush(wxBrush(wxColour(12, 14, 18)));
    if (L.lanes.height >= 30) {
        for (int c = 0; c < nch; ++c) {
            const int lt = L.lanes.y + (c == 0 ? 0 : h0 + gap);
            const wxRect r(FromDIP(8), lt + FromDIP(6), FromDIP(22), FromDIP(18));
            dc.DrawRoundedRectangle(r, FromDIP(4));
            const wxString t = nch == 1 ? "M" : (c == 0 ? "L" : "R");
            const wxSize ts = dc.GetTextExtent(t);
            dc.DrawText(t, r.x + (r.width - ts.x) / 2, r.y + (r.height - ts.y) / 2);
        }
    }
    if (L.spec.height >= 30) {
        wxFont sf = GetFont();
        sf.SetPointSize(7);
        dc.SetFont(sf);
        const wxString t = "SPECTRUM";
        const wxSize ts = dc.GetTextExtent(t);
        const wxRect r(FromDIP(8), L.spec.y + FromDIP(6), ts.x + FromDIP(12), FromDIP(18));
        dc.SetPen(wxPen(wxColour(60, 50, 70)));
        dc.SetBrush(wxBrush(wxColour(14, 10, 20)));
        dc.DrawRoundedRectangle(r, FromDIP(4));
        dc.SetTextForeground(wxColour(230, 200, 160));
        dc.DrawText(t, r.x + FromDIP(6), r.y + (r.height - ts.y) / 2);
        if (!m_spec.ready()) {
            wxFont mf = GetFont();
            mf.SetPointSize(10);
            dc.SetFont(mf);
            dc.SetTextForeground(wc::kTextDim);
            const wxString msg = wxString::FromUTF8("Analyzing the spectrum…  ") + wxString::Format("%d %%", int(m_spec.progress() * 100));
            const wxSize ms = dc.GetTextExtent(msg);
            dc.DrawText(msg, L.spec.x + (L.spec.width - ms.x) / 2, L.spec.y + (L.spec.height - ms.y) / 2);
        }
    }
}

// Per-frame layer, plain GDI only (cheap): status strip, hover, playhead.
void WaveformPanel::drawDynamic(wxDC& dc, const Layout& L)
{
    if (L.status.height > 0) {
        drawStatus(dc, L);
        drawButtons(dc, L);
    }
    if (m_hoverHit == Hit::Status && L.status.height > 0) {
        for (const Button& b : buttons(L))
            if (b.r.Contains(wxPoint(m_hoverX, m_hoverY))) {
                dc.SetPen(wxPen(wxColour(140, 180, 220)));
                dc.SetBrush(*wxTRANSPARENT_BRUSH);
                dc.DrawRoundedRectangle(b.r, FromDIP(4));
            }
    }
    const int W = L.waveW;
    const int top = L.ruler.y, mainTop = L.main.y, bottom = L.main.GetBottom() + 1;
    const bool overMain = m_hoverHit == Hit::Lanes || m_hoverHit == Hit::Ruler || m_hoverHit == Hit::Spec;
    if (m_hoverX >= 0 && m_hoverX < W && overMain && m_drag == Drag::None) {
        dc.SetPen(wxPen(wxColour(150, 158, 176), 1, wxPENSTYLE_DOT));
        dc.DrawLine(m_hoverX, top, m_hoverX, bottom);
        if (m_hoverHit == Hit::Spec && L.spec.height > 0 && m_hoverY >= L.spec.y && m_hoverY < L.spec.GetBottom()) {
            // frequency crosshair + note bubble: what pitch is this partial?
            dc.DrawLine(0, m_hoverY, W, m_hoverY);
            const double hz = specYToFreq(m_hoverY, L);
            const double mid = HzToMidi(hz);
            const int m = int(std::lround(mid));
            const int cents = int(std::lround((mid - m) * 100));
            const wxString s = NoteName(m) + wxString::Format(" %+d", cents) + kCent + "  " +
                               (hz >= 1000 ? wxString::Format("%.2f kHz", hz / 1000) : wxString::Format("%.1f Hz", hz));
            wxFont f = GetFont();
            f.SetPointSize(8);
            dc.SetFont(f);
            const wxSize ts = dc.GetTextExtent(s);
            int bx = m_hoverX + FromDIP(10), by = m_hoverY - ts.y - FromDIP(10);
            if (bx + ts.x + FromDIP(12) > W) bx = m_hoverX - ts.x - FromDIP(22);
            if (by < L.spec.y + 2) by = m_hoverY + FromDIP(8);
            dc.SetPen(wxPen(wxColour(90, 160, 210)));
            dc.SetBrush(wxBrush(wxColour(10, 14, 22)));
            dc.DrawRoundedRectangle(bx, by, ts.x + FromDIP(12), ts.y + FromDIP(6), FromDIP(4));
            dc.SetTextForeground(wxColour(200, 232, 255));
            dc.DrawText(s, bx + FromDIP(6), by + FromDIP(3));
        }
    }
    // playhead: navigator tick, line with a dark outline, cap on the ruler
    dc.SetPen(wxPen(wc::kPlayhead, 1));
    const int opx = int(std::lround(ovFrameToX(double(m_playhead), L)));
    dc.DrawLine(opx, L.overview.y + FromDIP(4), opx, L.overview.GetBottom() - FromDIP(3));
    const double pxd = frameToXD(double(m_playhead));
    if (pxd >= -3 && pxd <= W + 3) {
        const int px = int(std::lround(pxd));
        const int lw = std::max(2, FromDIP(2));
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(wxColour(8, 9, 12)));
        dc.DrawRectangle(px - lw / 2 - 1, mainTop, lw + 2, bottom - mainTop);
        dc.SetBrush(wxBrush(wc::kPlayhead));
        dc.DrawRectangle(px - lw / 2, top + FromDIP(4), lw, bottom - top - FromDIP(4));
        const int hs = FromDIP(6);
        const wxPoint cap[] = {wxPoint(px - hs, top + 1), wxPoint(px + hs, top + 1), wxPoint(px, top + 1 + hs + hs / 3)};
        dc.SetPen(wxPen(wc::kPlayhead));
        dc.DrawPolygon(3, cap);
    }

    // ---- round 9 loop-feel: what a drag does, the "Loop this" chip, a short message
    wxFont lf = GetFont().Bold();
    lf.SetPointSize(9);
    dc.SetFont(lf);
    auto pill = [&](const wxRect& r, const wxColour& fill, const wxColour& edge, const wxColour& text, const wxString& s, bool play) {
        dc.SetPen(wxPen(edge, 1));
        dc.SetBrush(wxBrush(fill));
        dc.DrawRoundedRectangle(r, FromDIP(5));
        const wxSize ts = dc.GetTextExtent(s);
        int tx = r.x + FromDIP(9);
        if (play) {
            const int s3 = FromDIP(5), cy = r.y + r.height / 2;
            dc.SetPen(*wxTRANSPARENT_PEN);
            dc.SetBrush(wxBrush(text));
            const wxPoint tri[] = {wxPoint(tx, cy - s3), wxPoint(tx, cy + s3), wxPoint(tx + s3 + FromDIP(3), cy)};
            dc.DrawPolygon(3, tri);
            tx += s3 + FromDIP(9);
        }
        dc.SetTextForeground(text);
        dc.DrawText(s, tx, r.y + (r.height - ts.y) / 2);
    };
    if (selectDragActive() && m_selB > m_selA) {
        wxString s;
        if (m_dragSetsLoop) s = m_loopOn ? "New loop (Ctrl: highlight only)" : "New loop";
        else if (m_loopOn) s = "Highlight only: the loop stays";
        if (!s.empty()) {
            const wxSize ts = dc.GetTextExtent(s);
            const int w = ts.x + FromDIP(18), h = ts.y + FromDIP(8);
            const int x0 = std::max(0, int(frameToXD(double(m_selA)))), x1 = std::min(W, int(frameToXD(double(m_selB))));
            const int x = std::clamp((x0 + x1) / 2 - w / 2, FromDIP(4), std::max(FromDIP(4), W - w - FromDIP(4)));
            const wxRect r(x, mainTop + FromDIP(8), w, h);
            if (m_dragSetsLoop) pill(r, wxColour(60, 44, 14), wc::kLoop, wxColour(255, 214, 140), s, false);
            else pill(r, wxColour(22, 34, 54), wxColour(120, 170, 240), wxColour(200, 222, 255), s, false);
        }
    }
    if (const wxRect cr = loopChipRect(); !cr.IsEmpty()) {
        pill(cr, m_chipHover ? wxColour(255, 184, 64) : wxColour(46, 36, 16), wc::kLoop,
             m_chipHover ? wxColour(20, 16, 8) : wxColour(255, 214, 140), "Loop this", true);
    }
    if (!m_toast.empty()) {
        const wxSize ts = dc.GetTextExtent(m_toast);
        const int w = ts.x + FromDIP(20), h = ts.y + FromDIP(10);
        const wxRect r(std::max(FromDIP(4), (W - w) / 2), std::max(mainTop + FromDIP(40), bottom - h - FromDIP(10)), w, h);
        pill(r, wxColour(14, 16, 22), wxColour(255, 184, 64), wxColour(236, 240, 248), m_toast, false);
    }
}

void WaveformPanel::loopMoveGripX(int xa, int xb, int& x0, int& x1) const
{
    const int minW = FromDIP(kLoopMoveMinDip);
    if (xb - xa >= minW) { x0 = xa; x1 = xb; return; }
    const int c = (xa + xb) / 2;
    x0 = c - minW / 2;
    x1 = x0 + minW;
}

wxRect WaveformPanel::loopChipRect() const
{
    if (!m_audio || !onLoopHighlight || !m_hasSel || m_selB <= m_selA) return {};
    if (m_drag == Drag::Select && m_dragMoved) return {};
    if (m_loopOn && m_selA == m_loopA && m_selB == m_loopB) return {};   // the highlight is the loop
    const Layout L = layout();
    if (L.main.height < FromDIP(48)) return {};
    const int W = L.waveW;
    const int x0 = std::max(0, int(std::floor(frameToXD(double(m_selA))))), x1 = std::min(W, int(std::ceil(frameToXD(double(m_selB)))));
    if (x1 <= x0) return {};
    wxFont lf = GetFont().Bold();
    lf.SetPointSize(9);
    int tw = 0, th = 0;
    GetTextExtent("Loop this", &tw, &th, nullptr, nullptr, &lf);
    const int w = tw + FromDIP(32), h = std::max(FromDIP(24), th + FromDIP(10));
    const int x = std::clamp((x0 + x1) / 2 - w / 2, FromDIP(4), std::max(FromDIP(4), W - w - FromDIP(4)));
    return wxRect(x, L.main.y + FromDIP(8), w, h);
}

void WaveformPanel::toggleChannelMute(int channel)
{
    PlaybackEngine& eng = AppContext::Get().engine();
    bool l = eng.leftMuted(), r = eng.rightMuted();
    (channel == 0 ? l : r) = !(channel == 0 ? l : r);
    eng.setChannelMute(l, r);
    syncChannelMute();
    showToast(l && r ? wxString("Both channels muted: nothing is heard (Shift+L / Shift+R)")
              : l    ? wxString("Left channel muted: you hear only the right (Shift+L brings it back)")
              : r    ? wxString("Right channel muted: you hear only the left (Shift+R brings it back)")
                     : wxString("Both channels on"),
              2500);
}

void WaveformPanel::syncChannelMute()
{
    m_btnCacheKey = -1;
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::showToast(const wxString& text, int ms)
{
    m_toast = text;
    m_toastTimer.StartOnce(std::max(200, ms));
    Refresh(false);
}

wxString WaveformPanel::toastText() const { return m_toast; }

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
    const bool specNew = ensureSpec(L);
    const auto t1 = std::chrono::steady_clock::now();
    const bool baseNew = m_baseDirty || ovNew || waveNew || specNew || !m_base.IsOk() || m_base.GetSize() != sz;
    if (baseNew) {
        m_baseDirty = false;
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
        if (L.lanes.height >= 8 && m_waveBmp.IsOk()) bdc.DrawBitmap(m_waveBmp, L.lanes.x, L.lanes.y);
        if (L.spec.height >= 8 && m_specBmp.IsOk()) bdc.DrawBitmap(m_specBmp, L.spec.x, L.spec.y);
        drawMuteShade(bdc, L);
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

// A muted channel's lane (Mute L / Mute R) is dimmed and labeled, so the waveform shows what is not heard. Same lane
// split as the waveform's (two lanes for stereo, gap 3 DIP); a mono song shows one lane, dimmed only when both are muted.
void WaveformPanel::drawMuteShade(wxDC& dc, const Layout& L)
{
    const PlaybackEngine& eng = AppContext::Get().engine();
    const bool muted[2] = {eng.leftMuted(), eng.rightMuted()};
    if ((!muted[0] && !muted[1]) || L.lanes.height < 8) return;
    const int nch = std::max(1, m_peaks.channels());
    const int gap = FromDIP(3);
    const int h0 = nch >= 2 ? (L.lanes.height - gap) / 2 : L.lanes.height;
    std::vector<std::pair<wxRect, wxString>> shade;
    if (nch >= 2) {
        if (muted[0]) shade.push_back({wxRect(L.lanes.x, L.lanes.y, L.lanes.width, h0), "muted"});
        if (muted[1]) shade.push_back({wxRect(L.lanes.x, L.lanes.y + h0 + gap, L.lanes.width, L.lanes.height - h0 - gap), "muted"});
    } else if (muted[0] && muted[1]) {
        shade.push_back({L.lanes, "muted"});
    }
    if (shade.empty()) return;
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;
    wxFont f = GetFont();
    f.SetPointSize(9);
    for (const auto& [r, label] : shade) {
        const wxColour bg = wc::kBg;
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(wxColour(bg.Red(), bg.Green(), bg.Blue(), 170)));
        gc->DrawRectangle(r.x, r.y, r.width, r.height);
        gc->SetFont(f, wc::kText);
        double tw = 0, th = 0;
        gc->GetTextExtent(label, &tw, &th);
        // after the lane's L / R / M badge (drawn over the lane at x 8 DIP, 22 x 18 DIP), on its middle
        gc->DrawText(label, r.x + FromDIP(36), r.y + FromDIP(6) + (FromDIP(18) - th) / 2);
    }
}

void WaveformPanel::OnPaint(wxPaintEvent&)
{
    const wxSize sz = GetClientSize();
    if (sz.x <= 0 || sz.y <= 0) { wxPaintDC pdc(this); return; }
    // screen-compatible (DDB) back buffer: the final blit needs no conversion
    if (!m_back.IsOk() || m_back.GetWidth() != sz.x || m_back.GetHeight() != sz.y) m_back.Create(sz.x, sz.y);
    wxMemoryDC mdc(m_back);
    render(mdc);
    if (onPaintOverlay) onPaintOverlay(mdc, waveArea());
    wxPaintDC pdc(this);
    pdc.Blit(0, 0, sz.x, sz.y, &mdc, 0, 0);
}

void WaveformPanel::OnSize(wxSizeEvent& e)
{
    if (m_edit && m_edit->IsShown()) cancelEdit();
    m_baseDirty = true;
    Refresh(false);
    e.Skip();
}

// ---------------------------------------------------------------- input

void WaveformPanel::OnMouseDown(wxMouseEvent& e)
{
    if (!m_audio) return;
    if (!(m_edit && m_edit->IsShown())) SetFocus();
    const Layout L = layout();
    const wxPoint p = e.GetPosition();
    const Hit h = hitTest(p);
    m_dragX0 = p.x;
    m_dragY0 = p.y;
    m_dragVs0 = m_vs; m_dragVe0 = m_ve;
    m_dragMoved = false;
    m_dragFrame0 = xToFrameD(p.x);
    if (const wxRect cr = loopChipRect(); !cr.IsEmpty() && cr.Contains(p)) {
        // the "Loop this" chip acts on release over it, like a button
        m_chipDown = true;
        if (!HasCapture()) CaptureMouse();
        return;
    }
    switch (h) {
    case Hit::Status:
        for (const auto& fr : fieldRects(L)) if (fr.r.Contains(p)) { beginEdit(fr.f); return; }
        for (const Button& b : buttons(L)) if (b.r.Contains(p)) { onButton(b.id); return; }
        return;
    case Hit::Overview: {
        int x0, x1;
        wxRect lh, rh;
        ovBox(L, x0, x1, lh, rh);
        const int slop = FromDIP(2);
        if (lh.Inflate(slop, 0).Contains(p)) m_drag = Drag::OvLeft;
        else if (rh.Inflate(slop, 0).Contains(p)) m_drag = Drag::OvRight;
        else if (p.x >= x0 && p.x <= x1) m_drag = Drag::OvMove;
        else {
            // jump: center the window on the click, then keep dragging it
            const double f = ovXToFrame(p.x, L), span = m_ve - m_vs;
            setViewExact(f - span / 2, f + span / 2, false);
            m_dragVs0 = m_vs; m_dragVe0 = m_ve;
            m_drag = Drag::OvMove;
        }
        break;
    }
    case Hit::Ruler: m_drag = Drag::RulerPan; break;
    case Hit::Divider: m_drag = Drag::Divider; m_dragSplit0 = m_splitFrac; break;
    case Hit::Lanes:
    case Hit::Spec:
        m_drag = Drag::Select;
        m_dragSetsLoop = dragSetsLoop(e.ControlDown());
        if (e.ShiftDown()) {
            // Shift+click / Shift+drag extends the selection (from the playhead when there is none),
            // keeping the edge farther from the pointer as the anchor, as in desktop audio editors.
            const int64_t f = std::clamp<int64_t>(xToFrame(p.x), 0, m_audio->frames());
            const int64_t a0 = m_hasSel ? m_selA : m_playhead, b0 = m_hasSel ? m_selB : m_playhead;
            const int64_t anchor = std::llabs(f - a0) > std::llabs(f - b0) ? a0 : b0;
            m_dragFrame0 = double(anchor);
            m_selA = std::min(anchor, f);
            m_selB = std::max(anchor, f);
            m_dragMoved = true;
        } else {
            m_selA = m_selB = xToFrame(p.x);
        }
        break;
    default: return;
    }
    m_animating = false;
    m_anim.Stop();
    m_ts = m_vs; m_te = m_ve;
    if (!HasCapture()) CaptureMouse();
    m_baseDirty = true;
    Refresh(false);
}

void WaveformPanel::OnOtherDown(wxMouseEvent& e)
{
    if (!m_audio) return;
    SetFocus();
    const Hit h = hitTest(e.GetPosition());
    if (h != Hit::Lanes && h != Hit::Spec && h != Hit::Ruler && h != Hit::Overview) return;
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
    const Hit prevHit = m_hoverHit;
    m_hoverX = p.x;
    m_hoverY = p.y;
    m_hoverHit = hitTest(p);
    if (m_chipDown) return;
    if (m_drag == Drag::None) {
        (void)prevHit;
        updateHover(p, false);
        return;
    }
    if (std::abs(p.x - m_dragX0) >= FromDIP(3)) m_dragMoved = true;
    onDragMotion(e, p, L);
}

void WaveformPanel::refreshHoverTip()
{
    if (m_drag != Drag::None || m_chipDown || !IsShownOnScreen()) return;
    const wxPoint p = ScreenToClient(wxGetMousePosition());
    if (!wxRect(GetClientSize()).Contains(p)) return;
    if (wxFindWindowAtPoint(wxGetMousePosition()) != this) return;   // a popup or another window is on top
    m_hoverX = p.x;
    m_hoverY = p.y;
    m_hoverHit = hitTest(p);
    updateHover(p, true);
}

void WaveformPanel::updateHover(const wxPoint& p, bool fromTimer)
{
    const Layout L = layout();
    {
        wxStockCursor cur = wxCURSOR_ARROW;
        wxString tip;
        int hb = -1;
        const wxRect chip = loopChipRect();
        const bool onChip = !chip.IsEmpty() && chip.Contains(p);
        const bool chipHoverChanged = onChip != m_chipHover;
        if (chipHoverChanged) { m_chipHover = onChip; }
        const int loopHit = (m_audio && loopHitAt && !onChip) ? loopHitAt(p) : LoopHitNone;
        if (onChip) {
            cur = wxCURSOR_HAND; hb = 300;
            tip = chipTipText ? chipTipText() : wxString("Loop exactly this highlight and play it.");
        } else if (loopHit == LoopHitStart || loopHit == LoopHitEnd) {
            cur = wxCURSOR_SIZEWE;
        } else if (loopHit == LoopHitMove) {
            cur = wxCURSOR_SIZING;
        }
        else if (m_hoverHit == Hit::Lanes || m_hoverHit == Hit::Spec) cur = wxCURSOR_IBEAM;
        else if (m_hoverHit == Hit::Ruler) cur = wxCURSOR_HAND;
        else if (m_hoverHit == Hit::Divider) cur = wxCURSOR_SIZENS;
        else if (m_hoverHit == Hit::Overview && m_audio) {
            int x0, x1;
            wxRect lh, rh;
            ovBox(L, x0, x1, lh, rh);
            cur = (lh.Inflate(FromDIP(2), 0).Contains(p) || rh.Inflate(FromDIP(2), 0).Contains(p)) ? wxCURSOR_SIZEWE : wxCURSOR_HAND;
        } else if (m_hoverHit == Hit::Status && m_audio) {
            for (const auto& fr : fieldRects(L))
                if (fr.r.Contains(p)) { cur = wxCURSOR_IBEAM; hb = 100 + int(fr.f); tip = "Click to type an exact time (m:ss.fff, seconds, 120ms or #samples)"; }
            for (const Button& b : buttons(L)) if (b.r.Contains(p)) { cur = wxCURSOR_HAND; hb = b.id; tip = b.tip; }
        }
        // No tool tip over the waveform itself, only over its buttons, time fields and the "Loop this" chip. The text
        // of a tip can change while the pointer rests (what L does now); it is set only when it differs and taken
        // away only on leaving those controls, so the tip on screen does not blink.
        if (hb != m_hoverButton || tip != m_tipNow) {
            m_hoverButton = hb;
            ui::SetTip(this, tip);
        }
        m_tipNow = tip;
        m_cursorName = cur == wxCURSOR_SIZEWE ? "resize" : cur == wxCURSOR_SIZING ? "move" : cur == wxCURSOR_IBEAM ? "ibeam"
                     : cur == wxCURSOR_HAND ? "hand" : cur == wxCURSOR_SIZENS ? "resize-vertical" : "arrow";
        if (!fromTimer || int(cur) != m_cursorNow) SetCursor(wxCursor(cur));
        m_cursorNow = int(cur);
        if (!fromTimer || chipHoverChanged) Refresh(false);
    }
}

void WaveformPanel::onDragMotion(wxMouseEvent& e, const wxPoint& p, const Layout& L)
{
    const double len = double(m_audio->frames());
    switch (m_drag) {
    case Drag::Select: {
        m_dragSetsLoop = dragSetsLoop(e.ControlDown());   // Ctrl can be pressed or let go during the drag
        const double f = std::clamp(xToFrameD(p.x), 0.0, len);
        m_selA = int64_t(std::llround(std::min(m_dragFrame0, f)));
        m_selB = int64_t(std::llround(std::max(m_dragFrame0, f)));
        // auto-scroll when dragging past the edges
        if (p.x > L.waveW) panBy(std::min(0.05, (p.x - L.waveW) / double(L.waveW)), false);
        else if (p.x < 0) panBy(std::max(-0.05, p.x / double(L.waveW)), false);
        m_baseDirty = true;
        break;
    }
    case Drag::Pan:
    case Drag::RulerPan: {
        const double span0 = m_dragVe0 - m_dragVs0;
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
        const double f = std::min(ovXToFrame(p.x - (m_dragX0 - ovFrameToX(m_dragVs0, L)), L), m_dragVe0 - minSpanFrames());
        setViewExact(f, m_dragVe0, false);
        break;
    }
    case Drag::OvRight: {
        const double f = std::max(ovXToFrame(p.x - (m_dragX0 - ovFrameToX(m_dragVe0, L)), L), m_dragVs0 + minSpanFrames());
        setViewExact(m_dragVs0, f, false);
        break;
    }
    case Drag::Divider: {
        const double h = std::max(1, L.main.height);
        m_splitFrac = std::clamp(m_dragSplit0 + (p.y - m_dragY0) / h, 0.12, 0.85);
        m_baseDirty = true;
        break;
    }
    default: break;
    }
    Refresh(false);
}

void WaveformPanel::OnMouseUp(wxMouseEvent& e)
{
    if (m_chipDown) {
        m_chipDown = false;
        if (HasCapture()) ReleaseMouse();
        const wxRect cr = loopChipRect();
        if (!cr.IsEmpty() && cr.Contains(e.GetPosition()) && onLoopHighlight) onLoopHighlight();
        m_chipHover = false;
        m_baseDirty = true;
        Refresh(false);
        return;
    }
    if (m_drag == Drag::None) return;
    const Drag d = m_drag;
    const bool moved = m_dragMoved;
    endDrag();
    if (d == Drag::Select) {
        ++m_selSerial;
        if (!moved || m_selB <= m_selA) {
            const bool had = m_hasSel;
            m_hasSel = false;
            if (onSeek) onSeek(xToFrame(e.GetX()));
            if (had && onSelectionChanged) onSelectionChanged(0, 0);
        } else {
            m_hasSel = true;
            if (onSelectionChanged) onSelectionChanged(m_selA, m_selB);
            // Link on, or the loop is on (round 9: the loop follows the highlight): the drag becomes
            // the loop, exactly. Ctrl held: a highlight only.
            if (dragSetsLoop(e.ControlDown()) && onRangeSelected) {
                const bool follows = m_loopOn && !m_linkLoop;
                onRangeSelected(m_selA, m_selB);
                if (follows && m_loopOn)
                    showToast(wxString::FromUTF8("The loop moved to your highlight  \xC2\xB7  Ctrl+drag highlights without moving it"));
            } else {
                if (m_loopOn && !m_linkLoop)   // round 9 loop-feel i3: say how this highlight and the loop relate
                    showToast(wxString::FromUTF8("Highlight only: the loop stays, also through L off / on  \xC2\xB7  Loop this loops the highlight"), 3500);
                if (!AppContext::Get().engine().isPlaying() && onSeek)
                    onSeek(m_selA);   // the cursor goes to the selection start (as in audio editors), so Space plays it
            }
        }
    } else if (d == Drag::RulerPan && !moved) {
        if (onSeek) onSeek(xToFrame(e.GetX()));
    }
    m_baseDirty = true;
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
    if (h == Hit::Divider) { m_splitFrac = 0.42; m_baseDirty = true; Refresh(false); return; }
    if (h != Hit::Lanes && h != Hit::Spec) return;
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
    m_chipHover = false;
    m_hoverX = m_hoverY = -1;
    m_hoverHit = Hit::None;
    Refresh(false);
}

void WaveformPanel::OnWheel(wxMouseEvent& e)
{
    if (!m_audio) return;
    const double notches = double(e.GetWheelRotation()) / std::max(1, e.GetWheelDelta());
    const Layout L = layout();
    const Hit h = hitTest(e.GetPosition());
    if (e.GetWheelAxis() == wxMOUSE_WHEEL_HORIZONTAL) { panBy(notches * 0.08, false); return; }
    if (e.ShiftDown()) { panBy(-notches * 0.12, true); return; }
    const bool overSpecGutter = h == Hit::Gutter && L.spec.height > 0 && e.GetY() >= L.spec.y && e.GetY() < L.spec.GetBottom();
    const bool overWaveGutter = h == Hit::Gutter && L.lanes.height > 0 && e.GetY() >= L.lanes.y && e.GetY() < L.lanes.GetBottom();
    if ((e.AltDown() && h == Hit::Spec) || overSpecGutter) { zoomFreq(std::pow(1.2, notches), specYToFreq(e.GetY(), L)); return; }
    if (e.AltDown() || overWaveGutter) { setVerticalZoom(m_vzoom * std::pow(1.25, notches)); return; }
    double anchor;
    if (h == Hit::Lanes || h == Hit::Spec || h == Hit::Ruler || h == Hit::Divider) {
        // anchor on the frame under the pointer in the *target* view, so fast
        // wheel spins keep zooming into the same spot
        const double s = m_animating ? m_ts : m_vs, en = m_animating ? m_te : m_ve;
        anchor = s + double(e.GetX()) / std::max(1, L.waveW) * (en - s);
    } else if (h == Hit::Overview) {
        anchor = ovXToFrame(e.GetX(), L);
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
    if (e.ControlDown() || e.AltDown()) { e.Skip(); return; }
    if (e.ShiftDown() && (k == WXK_UP || k == WXK_DOWN)) {
        onButton(k == WXK_UP ? BTN_AMP_IN : BTN_AMP_OUT);
        return;
    }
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
    case 'P': m_follow = !m_follow; m_baseDirty = true; Refresh(false); break;
    case 'S':
        setViewMode(m_viewMode == WaveView::Wave ? WaveView::Split : m_viewMode == WaveView::Split ? WaveView::Spectrum : WaveView::Wave);
        break;
    default: e.Skip(); return;
    }
}

void WaveformPanel::OnCaptureLost(wxMouseCaptureLostEvent&)
{
    m_drag = Drag::None;
    m_chipDown = false;
    m_baseDirty = true;
    Refresh(false);
}

// ---------------------------------------------------------------- self-test

std::vector<std::string> WaveformPanel::runSelfTest(bool& allPassed)
{
    std::vector<std::string> out;
    allPassed = true;
    if (!m_audio) { out.push_back("wave-selftest: FAIL no audio loaded"); allPassed = false; return out; }
    const WaveView saveMode = m_viewMode;
    setViewMode(WaveView::Wave);
    Update();
    const Layout L = layout();
    const double len = double(m_audio->frames());
    const int sr = m_audio->sampleRate;
    const bool saveFollow = m_follow;
    const bool saveLink = m_linkLoop;
    m_linkLoop = true;   // these checks cover the drag / typed selection -> loop callbacks (linked mode)
    m_follow = false;
    auto settle = [&] { m_anim.Stop(); for (int i = 0; m_animating && i < 400; ++i) { stepAnimation(0.008); Update(); } };
    auto check = [&](const char* name, bool ok, const wxString& detail) {
        char b[512];
        std::snprintf(b, sizeof b, "wave-selftest: %s %-30s %s", ok ? "PASS" : "FAIL", name, detail.utf8_str().data());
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
    auto wheel = [&](int x, int y, int notches, bool alt) {
        wxMouseEvent ev(wxEVT_MOUSEWHEEL);
        ev.SetEventObject(this);
        ev.m_x = x; ev.m_y = y;
        ev.m_wheelRotation = 120 * notches; ev.m_wheelDelta = 120; ev.m_wheelAxis = wxMOUSE_WHEEL_VERTICAL;
        ev.m_altDown = alt;
        GetEventHandler()->ProcessEvent(ev);
    };
    auto key = [&](int code, bool shift = false) {
        wxKeyEvent ev(wxEVT_KEY_DOWN);
        ev.SetEventObject(this);
        ev.m_keyCode = code;
        ev.m_shiftDown = shift;
        GetEventHandler()->ProcessEvent(ev);
        settle();
    };
    const int laneY = L.lanes.y + L.lanes.height / 4;

    // 1. wheel zoom anchored at the pointer
    setViewExact(0, len, false);
    {
        const int x = L.waveW / 3;
        const double before = xToFrameD(x);
        wheel(x, laneY, 3, false);
        const bool animated = m_animating;
        // the anchor must also stay put on every intermediate animation frame
        double worst = 0;
        m_anim.Stop();
        for (int i = 0; m_animating && i < 400; ++i) { stepAnimation(0.008); worst = std::max(worst, std::abs(xToFrameD(x) - before) / fpp()); }
        Update();
        const double want = len / std::pow(1.35, 3);
        const double drift = std::abs(xToFrameD(x) - before) / fpp();
        check("wheel_zoom_anchored", animated && std::abs((m_ve - m_vs) / want - 1) < 1e-3 && drift < 1.0 && worst < 1.5,
              wxString::Format("span %.3f s (want %.3f), anchor drift %.2f px (worst frame %.2f px), animated=%d",
                               (m_ve - m_vs) / sr, want / sr, drift, worst, animated));
    }
    // 2. drag-select in the lanes -> onRangeSelected (loop piece enables the loop)
    int64_t gotA = -1, gotB = -1;
    const auto savedRange = onRangeSelected;
    onRangeSelected = [&](int64_t a, int64_t b) { gotA = a; gotB = b; };   // not forwarded: the test must not change the stored loop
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
    onSeek = [&](int64_t f) { seekTo = f; };
    {
        const int x = L.waveW / 2;
        const int64_t want = xToFrame(x);
        mouse(wxEVT_LEFT_DOWN, x, laneY, true);
        mouse(wxEVT_LEFT_UP, x, laneY, false);
        check("click_seek", seekTo == want, wxString::Format("seek %.4f s (want %.4f s)", seekTo / double(sr), want / double(sr)));
    }
    onSeek = savedSeek;
    // 5. navigator: drag the visible box by 100 px
    {
        const double s0 = m_vs, span = m_ve - m_vs;
        const int cx = int(ovFrameToX(m_vs + span / 2, L)), oy = L.overview.y + L.overview.height / 2;
        mouse(wxEVT_LEFT_DOWN, cx, oy, true);
        mouse(wxEVT_MOTION, cx + 50, oy, true);
        mouse(wxEVT_MOTION, cx + 100, oy, true);
        mouse(wxEVT_LEFT_UP, cx + 100, oy, false);
        const double want = std::clamp(s0 + 100.0 * len / L.overview.width, 0.0, len - span);
        check("navigator_drag_pan", std::abs(m_vs - want) < 2.0 * len / L.overview.width && std::abs((m_ve - m_vs) - span) < 1,
              wxString::Format("start %.3f s (want %.3f s)", m_vs / sr, want / sr));
    }
    // 6. navigator handles: drag the right handle out by 80 px, then the left one in by 40 px
    {
        setViewExact(len * 0.30, len * 0.40, false);
        Update();
        int x0, x1; wxRect lh, rh;
        ovBox(L, x0, x1, lh, rh);
        const double s0 = m_vs, e0 = m_ve;
        const int oy = L.overview.y + L.overview.height / 2;
        const int rx = rh.x + rh.width / 2;
        mouse(wxEVT_LEFT_DOWN, rx, oy, true);
        mouse(wxEVT_MOTION, rx + 40, oy, true);
        mouse(wxEVT_MOTION, rx + 80, oy, true);
        mouse(wxEVT_LEFT_UP, rx + 80, oy, false);
        const double wantE = e0 + 80.0 * len / L.overview.width;
        const bool okR = std::abs(m_vs - s0) < 1 && std::abs(m_ve - wantE) < 2.0 * len / L.overview.width;
        ovBox(L, x0, x1, lh, rh);
        const int lx = lh.x + lh.width / 2;
        mouse(wxEVT_LEFT_DOWN, lx, oy, true);
        mouse(wxEVT_MOTION, lx + 40, oy, true);
        mouse(wxEVT_LEFT_UP, lx + 40, oy, false);
        const double wantS = s0 + 40.0 * len / L.overview.width;
        const bool okL = std::abs(m_vs - wantS) < 2.0 * len / L.overview.width && std::abs(m_ve - wantE) < 2.0 * len / L.overview.width;
        check("navigator_handles_zoom", okR && okL, wxString::Format("view %.3f..%.3f s (want %.3f..%.3f s)", m_vs / sr, m_ve / sr, wantS / sr, wantE / sr));
    }
    // 7. right-drag pans the lanes by exactly the dragged distance
    {
        const double s0 = m_vs, k = fpp();
        wxMouseEvent d(wxEVT_RIGHT_DOWN); d.SetEventObject(this); d.m_x = 800; d.m_y = laneY; GetEventHandler()->ProcessEvent(d);
        wxMouseEvent m(wxEVT_MOTION); m.SetEventObject(this); m.m_x = 600; m.m_y = laneY; m.m_rightDown = true; GetEventHandler()->ProcessEvent(m);
        wxMouseEvent u(wxEVT_RIGHT_UP); u.SetEventObject(this); u.m_x = 600; u.m_y = laneY; GetEventHandler()->ProcessEvent(u);
        check("right_drag_pan", std::abs((m_vs - s0) - 200 * k) < 1.0 + k, wxString::Format("moved %.1f px (want 200)", (m_vs - s0) / k));
    }
    // 8. keys: + / - / F, Shift+Up/Down amplitude
    {
        const double span0 = m_ve - m_vs;
        key('=');
        const double spanIn = m_ve - m_vs;
        key('-');
        const double spanOut = m_ve - m_vs;
        key('F');
        const double vz0 = m_vzoom;
        key(WXK_UP, true);
        const double vzIn = m_vzoom;
        key(WXK_DOWN, true);
        check("keys_zoom_in_out_full_amp", std::abs(spanIn / span0 - 1 / 1.6) < 1e-3 && std::abs(spanOut / span0 - 1) < 1e-3 && m_vs == 0 && m_ve == len &&
                                               std::abs(vzIn / vz0 - 1.5) < 1e-6 && std::abs(m_vzoom - vz0) < 1e-6,
              wxString::Format("in x%.3f, out x%.3f, full %.1f s, amplitude x%.2f then x%.2f", span0 / spanIn, spanOut / span0, (m_ve - m_vs) / sr, vzIn, m_vzoom));
    }
    // 9. deepest zoom is sample level
    {
        zoomBy(1e9, len / 2, false);
        check("max_zoom_sample_level", 1.0 / fpp() >= 20, wxString::Format("%.1f px per sample, span %.3f ms", 1.0 / fpp(), (m_ve - m_vs) * 1000.0 / sr));
        setViewExact(0, len, false);
    }
    // 10. time text parsing
    {
        double a = 0, b = 0, c = 0, d = 0, e = 0;
        const bool ok = ParseClock("1:23.456", sr, a) && ParseClock("83.456s", sr, b) && ParseClock("250ms", sr, c) &&
                        ParseClock("#44100", sr, d) && ParseClock("0:01:00.5", sr, e) && !ParseClock("abc", sr, a) &&
                        std::abs(a - 83.456 * sr) < 0.01 && std::abs(b - a) < 0.01 && std::abs(c - 0.25 * sr) < 0.01 && d == 44100 && std::abs(e - 60.5 * sr) < 0.01 &&
                        FormatClock(83.456, 3) == "1:23.456" && FormatClock(3725.5, 1) == "1:02:05.5";
        check("time_text_parse_format", ok, "1:23.456 | 83.456s | 250ms | #44100 | 0:01:00.5");
    }
    // 11. typed Selection Start/End: exact frames reach the callback (loop)
    {
        int64_t ta = -1, tb = -1;
        const auto savedTyped = onRangeTyped;
        onRangeTyped = [&](int64_t a, int64_t b) { ta = a; tb = b; };
        beginEdit(Field::SelStart);
        m_edit->ChangeValue("0:42.123");
        commitEdit();
        beginEdit(Field::SelEnd);
        m_edit->ChangeValue("0:44.5");
        commitEdit();
        settle();
        const int64_t wa = int64_t(std::llround(42.123 * sr)), wb = int64_t(std::llround(44.5 * sr));
        const bool shown = fieldText(Field::SelStart) == FormatClock(42.123, fieldDecimals()) && fieldText(Field::SelDur) == FormatClock(2.377, fieldDecimals());
        check("typed_selection_exact", ta == wa && tb == wb && m_selA == wa && m_selB == wb && shown,
              wxString::Format("selection %lld..%lld frames (want %lld..%lld), duration field %s", (long long)ta, (long long)tb,
                               (long long)wa, (long long)wb, fieldText(Field::SelDur)));
        onRangeTyped = savedTyped;
        m_hasSel = false;
    }
    // 11b. the Selection table never mirrors the loop (the loop has one home: the LOOP RANGE card)
    {
        const int64_t la = m_loopA, lb = m_loopB;
        const bool lon = m_loopOn;
        setLoopOverlay(int64_t(10 * sr), int64_t(20 * sr), true);
        m_hasSel = false;
        int64_t a = 0, b = 0; bool isLoop = true, isPoint = false;
        selectionShown(a, b, isLoop, isPoint);
        check("selection_table_not_loop", !isLoop && isPoint && a == m_playhead && b == m_playhead,
              wxString::Format("no edit selection shows %s..%s (playhead %s, loop 0:10..0:20)", FormatClock(a / double(sr), 3),
                               FormatClock(b / double(sr), 3), FormatClock(m_playhead / double(sr), 3)));
        setLoopOverlay(la, lb, lon);
    }
    // 12. typed View Start/Duration
    {
        beginEdit(Field::ViewDur);
        m_edit->ChangeValue("200ms");
        commitEdit();
        settle();
        beginEdit(Field::ViewStart);
        m_edit->ChangeValue("1:00");
        commitEdit();
        settle();
        check("typed_view_range", std::abs(m_vs - 60.0 * sr) < 1 && std::abs((m_ve - m_vs) - 0.2 * sr) < 1,
              wxString::Format("view %.4f..%.4f s (want 60.0000..60.2000)", m_vs / sr, m_ve / sr));
    }
    // 13. S cycles the views; split keeps x mapping on both areas
    {
        key('S');
        const WaveView v1 = m_viewMode;
        const Layout Ls = layout();
        key('S');
        const WaveView v2 = m_viewMode;
        key('S');
        const WaveView v3 = m_viewMode;
        check("key_S_view_cycle", v1 == WaveView::Split && v2 == WaveView::Spectrum && v3 == WaveView::Wave &&
                                      Ls.lanes.height > 0 && Ls.spec.height > 0 && waveArea().height == L.main.height,
              wxString::Format("split lanes %d px + spectrum %d px", Ls.lanes.height, Ls.spec.height));
    }
    // 14. Alt+wheel over the spectrum zooms frequency around the pointer
    {
        setViewMode(WaveView::Spectrum);
        setFreqRange(50, 10000);
        Update();
        const Layout Lp = layout();
        const int y = Lp.spec.y + Lp.spec.height * 2 / 3;
        const double f0 = specYToFreq(y, Lp);
        const double oct0 = std::log2(m_fHi / m_fLo);
        wheel(Lp.waveW / 2, y, 2, true);
        const double f1 = specYToFreq(y, layout());
        const double oct1 = std::log2(m_fHi / m_fLo);
        check("alt_wheel_frequency_zoom", std::abs(f1 / f0 - 1) < 1e-3 && std::abs(oct0 / oct1 - 1.44) < 1e-2,
              wxString::Format("%.0f Hz stays under the pointer (%.0f Hz); %.2f -> %.2f octaves", f0, f1, oct0, oct1));
        setFreqRange(50, 10000);
        setViewMode(WaveView::Wave);
    }
    // 15. spectral analysis finished and resolves a pure tone of the song
    {
        const bool ready = m_spec.wait(30);
        check("spectrum_ready", ready, wxString::Format("%d log bins, built in %.0f ms, display %.0f..%.0f dBFS", m_spec.bins(), m_spec.buildMs(),
                                                        m_spec.displayLoDb(), m_spec.displayHiDb()));
    }
    // 16. Mute L / Mute R: a click on each button mutes that channel in the engine and lights the button; a second
    //     click brings it back. No tool tip over the lanes (only over the buttons, fields and the Loop this chip).
    {
        PlaybackEngine& eng = AppContext::Get().engine();
        const bool saveL = eng.leftMuted(), saveR = eng.rightMuted();
        eng.setChannelMute(false, false);
        syncChannelMute();
        auto click = [&](int id) {
            for (const Button& b : buttons(layout()))
                if (b.id == id) {
                    const wxPoint c(b.r.x + b.r.width / 2, b.r.y + b.r.height / 2);
                    mouse(wxEVT_LEFT_DOWN, c.x, c.y, true);
                    mouse(wxEVT_LEFT_UP, c.x, c.y, false);
                    return true;
                }
            return false;
        };
        auto lit = [&](int id) { for (const Button& b : buttons(layout())) if (b.id == id) return b.active; return false; };
        const bool found = click(BTN_MUTE_L);
        const bool l1 = eng.leftMuted() && !eng.rightMuted() && lit(BTN_MUTE_L) && !lit(BTN_MUTE_R);
        click(BTN_MUTE_R);
        const bool l2 = eng.leftMuted() && eng.rightMuted() && lit(BTN_MUTE_R);
        click(BTN_MUTE_L);
        click(BTN_MUTE_R);
        const bool l3 = !eng.leftMuted() && !eng.rightMuted() && !lit(BTN_MUTE_L) && !lit(BTN_MUTE_R);
        check("mute_left_right_buttons", found && l1 && l2 && l3,
              wxString::Format("found %d, L only %d, both %d, both back %d", found, l1, l2, l3));
        mouse(wxEVT_MOTION, L.waveW / 2, laneY, false);
        check("no_tip_over_lanes", GetToolTip() == nullptr, GetToolTip() ? GetToolTipText() : wxString("none"));
        eng.setChannelMute(saveL, saveR);
        syncChannelMute();
    }
    setViewMode(saveMode);
    m_follow = saveFollow;
    m_linkLoop = saveLink;
    m_baseDirty = true;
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
    const WaveView saveMode = m_viewMode;
    m_follow = false;
    const bool specReady = m_spec.wait(60);
    FILE* csv = csvPath.empty() ? nullptr : std::fopen(csvPath.c_str(), "w");
    if (csv) std::fprintf(csv, "phase,step,view_start_s,view_span_s,frame_ms,raster_ms,spec_ms,compose_ms,rasterized,line_mode,spec_detail,blit_ms,text_ms,overlay_ms\n");

    struct Phase { std::string name; std::vector<double> frame, raster, spec; };
    std::vector<Phase> phases;
    std::vector<std::string> notes;
    auto record = [&](Phase& ph, int i, double ms) {
        ph.frame.push_back(ms);
        ph.raster.push_back(m_stats.rasterMs);
        ph.spec.push_back(m_stats.specMs);
        if (csv)
            std::fprintf(csv, "%s,%d,%.6f,%.6f,%.3f,%.3f,%.3f,%.3f,%d,%d,%d,%.3f,%.3f,%.3f\n", ph.name.c_str(), i, m_vs / sr, (m_ve - m_vs) / sr, ms,
                         m_stats.rasterMs, m_stats.specMs, m_stats.composeMs, m_stats.rasterized ? 1 : 0, m_stats.lineMode ? 1 : 0,
                         m_stats.specDetail ? 1 : 0, m_stats.blitMs, m_stats.textMs, m_stats.overlayMs);
    };
    auto step = [&](Phase& ph, double s, double e, int i) {
        const auto t0 = std::chrono::steady_clock::now();
        setViewExact(s, e, false);
        Refresh(false);
        Update();
        record(ph, i, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    };
    const double anchor = len * 0.55;
    const double minSpan = minSpanFrames();
    const int N = 120;
    auto suite = [&](const std::string& pre) {
        const Layout L0 = layout();
        {
            Phase ph{pre + "cold_full_song"};
            m_waveKey = {}; m_ovKey = {}; m_specKey = {}; m_colKey = {};
            step(ph, 0, len, 0);
            phases.push_back(ph);
        }
        {
            Phase ph{pre + "zoom_in_sweep_full_to_sample"};
            for (int i = 0; i <= N; ++i) {
                const double span = len * std::pow(minSpan / len, double(i) / N);
                step(ph, anchor - span * 0.5, anchor + span * 0.5, i);
            }
            phases.push_back(ph);
        }
        {
            Phase ph{pre + "zoom_out_sweep_sample_to_full"};
            for (int i = 0; i <= N; ++i) {
                const double span = minSpan * std::pow(len / minSpan, double(i) / N);
                step(ph, anchor - span * 0.5, anchor + span * 0.5, i);
            }
            phases.push_back(ph);
        }
        auto pan = [&](const std::string& name, double span, int n, double frac) {
            Phase ph{pre + name};
            double s = std::max(0.0, anchor - span * 5);
            for (int i = 0; i < n; ++i) { step(ph, s, s + span, i); s += span * frac; }
            phases.push_back(ph);
        };
        pan("pan_full_song_view", len, 1, 0);
        pan("pan_10s_view", 10.0 * sr, 120, 0.02);
        pan("pan_2s_view", 2.0 * sr, 120, 0.02);
        pan("pan_0.2s_view", 0.2 * sr, 120, 0.02);
        pan("pan_sample_level_view", std::max(minSpan * 2, 128.0), 120, 0.05);
        // Smooth wheel zoom exactly as a user triggers it: real wxEVT_MOUSEWHEEL
        // events through OnWheel (anchored at the pointer), then the easing
        // animation stepped at 8 ms until it settles; every step is a real paint.
        auto wheelPhase = [&](const std::string& name, int notchesPerBurst, int bursts) {
            Phase ph{pre + name};
            int frames = 0;
            for (int b = 0; b < bursts; ++b) {
                wxMouseEvent ev(wxEVT_MOUSEWHEEL);
                ev.SetEventObject(this);
                ev.m_x = L0.waveW * 2 / 3;
                ev.m_y = L0.main.y + L0.main.height / 3;
                ev.m_wheelRotation = 120 * notchesPerBurst;
                ev.m_wheelDelta = 120;
                ev.m_wheelAxis = wxMOUSE_WHEEL_VERTICAL;
                GetEventHandler()->ProcessEvent(ev);
                m_anim.Stop();   // stepped manually below with a fixed 8 ms dt
                for (int guard = 0; m_animating && guard < 400; ++guard) {
                    const auto t0 = std::chrono::steady_clock::now();
                    stepAnimation(0.008);
                    Update();
                    record(ph, frames, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                    ++frames;
                }
            }
            char b2[320];
            std::snprintf(b2, sizeof b2, "wave-bench: %s: %d wheel bursts of %d notches -> %d animation frames (%.1f per burst, %.0f ms per burst at 8 ms/frame), final view %.4f s",
                          ph.name.c_str(), bursts, std::abs(notchesPerBurst), frames, double(frames) / bursts, 8.0 * frames / bursts, (m_ve - m_vs) / sr);
            notes.push_back(b2);
            phases.push_back(ph);
        };
        setViewExact(0, len, false);
        Update();
        wheelPhase("wheel_zoom_in_animated", 3, 12);
        wheelPhase("wheel_zoom_out_animated", -3, 12);
        {
            Phase ph{pre + "playhead_only_20s_view"};
            const double s = anchor - 10.0 * sr;
            setViewExact(s, s + 20.0 * sr, false);
            Update();
            for (int i = 0; i < 120; ++i) {
                const auto t0 = std::chrono::steady_clock::now();
                setPlayhead(int64_t(s + i * sr / 30.0));
                Update();
                record(ph, i, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
            }
            phases.push_back(ph);
        }
    };
    setViewMode(WaveView::Wave);
    suite("wave/");
    if (specReady) {
        setViewMode(WaveView::Split);
        suite("split/");
        setViewMode(WaveView::Spectrum);
        suite("spectrum/");
    }
    if (csv) std::fclose(csv);

    setViewMode(saveMode);
    const Layout L = layout();
    char buf[600];
    std::snprintf(buf, sizeof buf, "wave-bench: song %.2f s, %lld frames, panel %dx%d px (main area %dx%d), peaks built in %.1f ms, spectrum (%d log bins, %d-frame hop, 3 FFT sizes) built in %.0f ms on background threads",
                  len / sr, (long long)len, GetClientSize().x, GetClientSize().y, L.main.width, L.main.height, m_peaks.buildMs(), m_spec.bins(),
                  Spectrogram::kHop, m_spec.buildMs());
    out.push_back(buf);
    std::vector<double> all;
    for (const Phase& ph : phases) {
        const double mean = std::accumulate(ph.frame.begin(), ph.frame.end(), 0.0) / std::max<size_t>(1, ph.frame.size());
        const double rmean = std::accumulate(ph.raster.begin(), ph.raster.end(), 0.0) / std::max<size_t>(1, ph.raster.size());
        const double smean = std::accumulate(ph.spec.begin(), ph.spec.end(), 0.0) / std::max<size_t>(1, ph.spec.size());
        std::snprintf(buf, sizeof buf,
                      "wave-bench: %-40s n=%3zu  frame ms: mean %6.2f  p50 %6.2f  p95 %6.2f  max %6.2f  | wave raster %5.2f  spectrum %5.2f ms",
                      ph.name.c_str(), ph.frame.size(), mean, Percentile(ph.frame, 0.5), Percentile(ph.frame, 0.95),
                      Percentile(ph.frame, 1.0), rmean, smean);
        out.push_back(buf);
        if (ph.name.find("cold_full_song") == std::string::npos) all.insert(all.end(), ph.frame.begin(), ph.frame.end());
    }
    for (const auto& n : notes) out.push_back(n);
    const double p95 = Percentile(all, 0.95), mx = Percentile(all, 1.0);
    const size_t over = size_t(std::count_if(all.begin(), all.end(), [](double v) { return v > 16.7; }));
    std::snprintf(buf, sizeof buf, "wave-bench: ALL interactive frames n=%zu  p50 %.2f ms  p95 %.2f ms  max %.2f ms  over 16.7 ms: %zu  (%s 16.7 ms / 60 fps budget)",
                  all.size(), Percentile(all, 0.5), p95, mx, over, mx <= 16.7 ? "all within" : (p95 <= 16.7 ? "p95 within" : "OVER"));
    out.push_back(buf);

    m_follow = saveFollow;
    m_playhead = savePh;
    setViewExact(saveS, saveE, false);
    m_baseDirty = true;
    Update();
    return out;
}

} // namespace rm
