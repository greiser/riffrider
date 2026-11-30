#include "isolate/IsolatePanel.h"

#include "isolate/IsolateMapView.h"

#include "app/AppContext.h"
#include "app/Log.h"
#include "app/PracticePanel.h"
#include "loop/LoopControls.h"
#include "waveform/WaveformPanel.h"
#include "stems/StemsPanel.h"
#include "stems/native/ModelStore.h"
#include "stems/native/Recipe.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <wx/config.h>
#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/textctrl.h>
#include <wx/wrapsizer.h>

#include <chrono>
#include <fstream>
#include <filesystem>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace rm::isolate {

namespace {
constexpr double kViewLoHz = 30.0, kViewHiHz = 16000.0;
constexpr double kTopDb = -6.0, kBottomDb = -96.0;
constexpr int kPanBins = 41;
const ui::Rgb kGuitarColor{64, 200, 255};   // the guitar stem's color everywhere (StemMixerView)

wxColour A(ui::Rgb c, int alpha) { return ui::C(c, alpha); }
} // namespace

// ---------------------------------------------------------------------------
// Formatting
// ---------------------------------------------------------------------------
std::string FormatHz(double hz)
{
    char b[32];
    if (hz < 1000.0) std::snprintf(b, sizeof b, "%.0f Hz", hz);
    else if (hz < 10000.0) std::snprintf(b, sizeof b, "%.2f kHz", hz / 1000.0);
    else std::snprintf(b, sizeof b, "%.1f kHz", hz / 1000.0);
    std::string s = b;
    // "5.00 kHz" -> "5 kHz", "1.20 kHz" -> "1.2 kHz"
    const auto k = s.find(" kHz");
    if (k != std::string::npos && s.find('.') != std::string::npos) {
        size_t e = k;
        while (e > 0 && s[e - 1] == '0') --e;
        if (e > 0 && s[e - 1] == '.') --e;
        s = s.substr(0, e) + " kHz";
    }
    return s;
}

std::string NoteName(double hz)
{
    static const char* names[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (hz <= 0) return "";
    const int m = int(std::lround(69.0 + 12.0 * std::log2(hz / 440.0)));
    const int oct = m / 12 - 1;
    return std::string(names[((m % 12) + 12) % 12]) + std::to_string(oct);
}

std::string NoteWithCents(double hz)
{
    if (hz <= 0) return "";
    const double m = MidiOf(hz);
    const int c = int(std::lround((m - std::round(m)) * 100.0));
    if (c == 0) return NoteName(hz);
    return NoteName(hz) + (c > 0 ? " +" : " ") + std::to_string(c) + "c";
}

bool ParseHz(const std::string& in, double& hz)
{
    std::string s;
    for (char c : in) if (!std::isspace(static_cast<unsigned char>(c))) s += char(std::tolower(static_cast<unsigned char>(c)));
    if (s.empty()) return false;
    double mul = 1.0;
    auto strip = [&](const char* suf, double m) {
        const size_t n = std::strlen(suf);
        if (s.size() > n && s.compare(s.size() - n, n, suf) == 0) { s.resize(s.size() - n); mul = m; return true; }
        return false;
    };
    strip("khz", 1000.0) || strip("hz", 1.0) || strip("k", 1000.0);
    if (s.empty()) return false;
    char* end = nullptr;
    const double v = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v) || v <= 0) return false;
    hz = v * mul;
    return hz >= kMinHz && hz <= kMaxHz;
}

std::string FormatPan(double v)
{
    const int pct = int(std::lround(std::abs(v) * 100.0));
    if (pct == 0) return "C";
    return (v < 0 ? "L " : "R ") + std::to_string(pct) + "%";
}

// ---------------------------------------------------------------------------
// HzField: rounded dark box with a borderless text control (exact Hz).
// ---------------------------------------------------------------------------
class HzField : public wxPanel {
public:
    HzField(IsolatePanel* owner, wxWindow* parent, bool high) : wxPanel(parent, wxID_ANY), m_owner(owner), m_high(high)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(ui::C(ui::pal::bg2));
        m_text = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER);
        m_text->SetBackgroundColour(ui::C(ui::pal::bg2));
        m_text->SetForegroundColour(ui::C(ui::pal::accentHi));
        m_text->SetFont(ui::Font(ui::Type::BodyStrong));
        m_text->SetMinSize(wxSize(FromDIP(78), -1));
        m_text->SetToolTip(high ? "High handle: type a frequency (e.g. 5000, 5k, 4.5 kHz) and press Enter.  Up/Down: a semitone "
                                  "(Shift: 5 cents, Ctrl+Shift: 1 cent)."
                                : "Low handle: type a frequency (e.g. 700, 0.7k, 700 Hz) and press Enter.  Up/Down: a semitone "
                                  "(Shift: 5 cents, Ctrl+Shift: 1 cent).");
        auto* s = new wxBoxSizer(wxHORIZONTAL);
        s->Add(m_text, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(8));
        SetSizer(s);
        SetMinSize(wxSize(FromDIP(96), FromDIP(30)));
        Bind(wxEVT_PAINT, &HzField::onPaint, this);
        m_text->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { m_dirty = true; });
        m_text->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { commit(); });
        m_text->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) {
            e.Skip();
            Refresh();
            CallAfter([this] { if (m_text->HasFocus() && !m_dirty) m_text->SelectAll(); });
        });
        m_text->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            e.Skip();
            if (m_dirty) CallAfter([this] { if (m_dirty) commit(); });
            Refresh();
        });
        m_text->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            const int k = e.GetKeyCode();
            if (k == WXK_UP || k == WXK_DOWN || k == WXK_NUMPAD_UP || k == WXK_NUMPAD_DOWN)
                nudge(k == WXK_UP || k == WXK_NUMPAD_UP ? 1 : -1, e.ShiftDown() ? (e.ControlDown() ? 2 : 1) : 0);
            else if (k == WXK_ESCAPE) { m_dirty = false; m_error = false; show(); Refresh(); }
            else e.Skip();
        });
        auto wheel = [this](wxMouseEvent& e) { if (e.GetWheelRotation()) nudge(e.GetWheelRotation() > 0 ? 1 : -1, e.ShiftDown() ? 1 : 0); };
        m_text->Bind(wxEVT_MOUSEWHEEL, wheel);
        Bind(wxEVT_MOUSEWHEEL, wheel);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { m_text->SetFocus(); });
    }

    wxTextCtrl* text() const { return m_text; }
    bool dirty() const { return m_dirty; }

    void show()
    {
        if (m_dirty && m_text->HasFocus()) return;   // the user is typing here
        if (m_error) return;
        m_dirty = false;
        const Params& p = m_owner->params();
        const wxString v = wxString::FromUTF8(FormatHz(m_high ? p.highHz : p.lowHz));
        if (m_text->GetValue() != v) {
            const bool sel = m_text->HasFocus();
            m_text->ChangeValue(v);
            if (sel) m_text->SelectAll();
        }
    }

    bool commit()
    {
        double hz = 0;
        if (!ParseHz(m_text->GetValue().utf8_string(), hz)) {
            m_error = true;
            Refresh();
            return false;
        }
        m_error = false;
        m_dirty = false;
        Params p = m_owner->params();
        (m_high ? p.highHz : p.lowHz) = hz;
        // Typing past the other handle swaps them (the band is always low..high).
        if (p.lowHz > p.highHz) std::swap(p.lowHz, p.highHz);
        m_owner->setParams(p);
        show();
        if (m_text->HasFocus()) m_text->SelectAll();
        Refresh();
        return true;
    }

private:
    void nudge(int dir, int fine)
    {
        if (m_dirty && !commit()) return;
        m_owner->selectHandle(m_high ? 1 : 0);
        m_owner->nudgeHandle(m_high, dir, fine);
        show();
        if (m_text->HasFocus()) m_text->SelectAll();
    }

    void onPaint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const bool focus = m_text->HasFocus();
        const wxColour border = m_error ? ui::C(ui::pal::danger) : focus ? ui::C(ui::pal::accent) : ui::C(ui::pal::lineStrong);
        wxRect r = GetClientRect();
        r.Deflate(1);
        ui::FillRoundRect(gc.get(), r, FromDIP(5), ui::C(ui::pal::bg2), border, focus || m_error ? FromDIP(1.4) : 1.0);
    }

    IsolatePanel* m_owner;
    bool m_high;
    wxTextCtrl* m_text = nullptr;
    bool m_dirty = false, m_error = false;
};

// ---------------------------------------------------------------------------
// SpectrumView: live spectrum, kept band, Low/High handles.
// ---------------------------------------------------------------------------
class SpectrumView : public wxWindow {
public:
    enum class Drag { None, Low, High, Band };

    explicit SpectrumView(IsolatePanel* owner, wxWindow* parent) : wxWindow(parent, wxID_ANY), m_owner(owner)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(FromDIP(420), FromDIP(150)));
        Bind(wxEVT_PAINT, &SpectrumView::onPaint, this);
        Bind(wxEVT_LEFT_DOWN, &SpectrumView::onDown, this);
        Bind(wxEVT_LEFT_DCLICK, &SpectrumView::onDClick, this);
        Bind(wxEVT_MOTION, &SpectrumView::onMotion, this);
        Bind(wxEVT_LEFT_UP, &SpectrumView::onUp, this);
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { endDrag(); });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { m_hoverX = -1; Refresh(false); });
        Bind(wxEVT_MOUSEWHEEL, &SpectrumView::onWheel, this);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(false); e.Skip(); });
        // Arrow keys while the spectrum has the focus (click it): before the frame's own shortcuts.
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (!m_owner->sendSpectrumKey(e.GetKeyCode(), e.ShiftDown(), e.ControlDown())) e.Skip();
        });
        Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
        Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { Refresh(false); e.Skip(); });
        SetToolTip("Drag the Low and High handles onto the solo (or drag the band to move both); with Snap they land on notes "
                   "(hold Shift to drag freely). Click a handle, then Left/Right move it a semitone (Shift: 5 cents, "
                   "Ctrl+Shift: 1 cent), Up/Down move the whole band. Double-click a handle to type its frequency. "
                   "Mouse wheel: move the nearest handle a semitone.");
    }
    bool AcceptsFocus() const override { return true; }

    wxRect plot() const
    {
        const wxSize s = GetClientSize();
        const int l = FromDIP(38), r = FromDIP(10), t = FromDIP(30), b = FromDIP(22);
        return wxRect(l, t, std::max(10, s.x - l - r), std::max(10, s.y - t - b));
    }
    double xOf(double hz) const
    {
        const wxRect p = plot();
        return p.x + std::log(std::clamp(hz, kViewLoHz * 0.5, kViewHiHz * 2) / kViewLoHz) / std::log(kViewHiHz / kViewLoHz) * p.width;
    }
    double hzOf(double x) const
    {
        const wxRect p = plot();
        return std::clamp(kViewLoHz * std::exp((x - p.x) / p.width * std::log(kViewHiHz / kViewLoHz)), kMinHz, kMaxHz);
    }
    double yOf(double db) const
    {
        const wxRect p = plot();
        return p.y + (kTopDb - std::clamp(db, kBottomDb, kTopDb)) / (kTopDb - kBottomDb) * p.height;
    }

    // Synthetic gestures for the self-test (the same code as the mouse handlers).
    void simulateDrag(double fromHz, double toHz)
    {
        const int y = plot().y + plot().height / 2;
        wxMouseEvent d(wxEVT_LEFT_DOWN);
        d.SetPosition(wxPoint(int(std::lround(xOf(fromHz))), y));
        d.m_leftDown = true;
        onDown(d);
        wxMouseEvent m(wxEVT_MOTION);
        m.SetPosition(wxPoint(int(std::lround(xOf(toHz))), y));
        m.m_leftDown = true;
        onMotion(m);
        wxMouseEvent u(wxEVT_LEFT_UP);
        u.SetPosition(m.GetPosition());
        onUp(u);
    }
    Drag lastDrag() const { return m_lastDrag; }

private:
    Drag hit(int x) const
    {
        const Params& p = m_owner->params();
        const double xl = xOf(p.lowHz), xh = xOf(p.highHz), tol = FromDIP(8);
        const double dl = std::abs(x - xl), dh = std::abs(x - xh);
        if (dl <= tol || dh <= tol) return dl <= dh ? Drag::Low : Drag::High;
        if (x > xl && x < xh) return Drag::Band;
        return Drag::None;
    }

    void onDown(wxMouseEvent& e)
    {
        const int x = e.GetX();
        if (!HasFocus()) SetFocus();
        m_drag = hit(x);
        Params p = m_owner->params();
        if (m_drag == Drag::None) {
            // Outside the band: the nearest handle jumps here, then follows the drag.
            const double hz = hzOf(x);
            m_drag = std::abs(std::log(hz / p.lowHz)) <= std::abs(std::log(hz / p.highHz)) ? Drag::Low : Drag::High;
            (m_drag == Drag::Low ? p.lowHz : p.highHz) = hz;
            m_owner->setParams(p, false);
        }
        m_lastDrag = m_drag;
        if (m_drag == Drag::Low || m_drag == Drag::High) m_owner->selectHandle(m_drag == Drag::High ? 1 : 0);
        m_downX = x;
        m_downLo = p.lowHz;
        m_downHi = p.highHz;
        if (!HasCapture()) CaptureMouse();
        Refresh(false);
    }

    void onMotion(wxMouseEvent& e)
    {
        m_hoverX = e.GetX();
        if (m_drag == Drag::None || !e.LeftIsDown()) {
            const Drag h = hit(e.GetX());
            SetCursor(wxCursor(h == Drag::Low || h == Drag::High ? wxCURSOR_SIZEWE : h == Drag::Band ? wxCURSOR_HAND : wxCURSOR_ARROW));
            Refresh(false);
            return;
        }
        Params p = m_owner->params();
        const bool snap = m_owner->snap() && !e.ShiftDown();   // Shift: drag freely
        const double minRatio = std::exp2(1.0 / 12.0);   // the band is at least a semitone wide
        auto at = [&](double hz) { return snap ? SnapToNote(hz) : hz; };
        if (m_drag == Drag::Low) p.lowHz = std::min(at(hzOf(e.GetX())), p.highHz / minRatio * (snap ? 1.0001 : 1.0));
        else if (m_drag == Drag::High) p.highHz = std::max(at(hzOf(e.GetX())), p.lowHz * minRatio / (snap ? 1.0001 : 1.0));
        else {
            double ratio = hzOf(e.GetX()) / hzOf(m_downX);
            if (snap) ratio = std::exp2(std::round(12.0 * std::log2(ratio)) / 12.0);   // whole semitones
            double lo = m_downLo * ratio, hi = m_downHi * ratio;
            if (lo < kMinHz) { hi *= kMinHz / lo; lo = kMinHz; }
            if (hi > kMaxHz) { lo *= kMaxHz / hi; hi = kMaxHz; }
            p.lowHz = lo;
            p.highHz = hi;
        }
        m_owner->setParams(p, false);
    }

    void onUp(wxMouseEvent&) { endDrag(); }
    void endDrag()
    {
        if (HasCapture()) ReleaseMouse();
        if (m_drag != Drag::None) m_owner->setParams(m_owner->params(), true);   // remember the result
        m_drag = Drag::None;
        Refresh(false);
    }

    void onDClick(wxMouseEvent& e)
    {
        const Drag h = hit(e.GetX());
        if (h == Drag::Low || h == Drag::High) {
            wxTextCtrl* t = h == Drag::Low ? m_owner->lowField() : m_owner->highField();
            t->SetFocus();
            t->SelectAll();
        }
    }

    void onWheel(wxMouseEvent& e)
    {
        if (!e.GetWheelRotation()) return;
        const Params& p = m_owner->params();
        const double hz = hzOf(e.GetX());
        const bool low = std::abs(std::log(hz / p.lowHz)) <= std::abs(std::log(hz / p.highHz));
        m_owner->selectHandle(low ? 0 : 1);
        m_owner->nudgeHandle(!low, e.GetWheelRotation() > 0 ? 1 : -1, e.ShiftDown() ? 1 : 0);
    }

    void onPaint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        gc->SetAntialiasMode(wxANTIALIAS_DEFAULT);
        const wxRect pr = plot();
        const Params& p = m_owner->params();
        const bool on = p.on;
        const LiveSpectrum& L = m_owner->live();

        // ground
        ui::FillRoundRect(gc.get(), wxRect(pr.x - 1, pr.y - 1, pr.width + 2, pr.height + 2), FromDIP(4), wxColour(10, 12, 16),
                          ui::C(ui::pal::line));
        // grid + labels
        const wxFont small = ui::Font(ui::Type::Small);
        gc->SetFont(small, ui::C(ui::pal::text3));
        static const double grid[] = {50, 100, 200, 500, 1000, 2000, 5000, 10000};
        static const char* gridLabel[] = {"50", "100", "200", "500", "1k", "2k", "5k", "10k"};
        for (int i = 0; i < 8; ++i) {
            const double x = xOf(grid[i]);
            gc->SetPen(wxPen(A(ui::pal::line, 200), 1));
            gc->StrokeLine(x, pr.y, x, pr.GetBottom());
            double w, h;
            gc->GetTextExtent(gridLabel[i], &w, &h);
            gc->DrawText(gridLabel[i], x - w / 2, pr.GetBottom() + FromDIP(4));
        }
        {
            double w, h;
            gc->GetTextExtent("Hz", &w, &h);
            gc->DrawText("Hz", pr.GetRight() - w, pr.GetBottom() + FromDIP(4));
        }
        // dB grid every 20 dB; in the compact (short) panel every 40 dB, and no label that would
        // touch the "dB" unit at the top, so the scale never crowds.
        double tw, th;
        gc->GetTextExtent("-80", &tw, &th);
        const int step = (yOf(-40) - yOf(-20)) < th * 1.3 ? 40 : 20;
        for (int db = -step; db >= -80; db -= step) {
            const double y = yOf(db);
            gc->SetPen(wxPen(A(ui::pal::line, 140), 1));
            gc->StrokeLine(pr.x, y, pr.GetRight(), y);
            if (y - th / 2 < pr.y + th / 2 + FromDIP(2)) continue;
            const wxString s = wxString::Format("%d", db);
            double w, h;
            gc->GetTextExtent(s, &w, &h);
            gc->DrawText(s, pr.x - w - FromDIP(6), y - h / 2);
        }
        {
            double w, h;
            gc->GetTextExtent("dB", &w, &h);
            gc->DrawText("dB", pr.x - w - FromDIP(6), pr.y - h / 2 + FromDIP(2));
        }

        const double xl = xOf(p.lowHz), xh = xOf(p.highHz);
        const double gOut = OutsideGain(p.amountDb, p.mute);
        const double harmLvl = std::pow(10.0, p.harmDb / 20.0);
        // Keep harmonics as the filter applies it: after a fit from the mix alone each kept partial is
        // weighted by the fit's guitar share at the playhead (the same lookup as IsolateFilter).
        const HarmShareGrid* hg = p.harmonics ? m_owner->lastFit().harmShare.get() : nullptr;
        const float* hrow = nullptr;
        if (hg && hg->frames > 0 && hg->bins > 0) {
            const int64_t f = int64_t(std::floor(double(L.pos - hg->start - hg->window / 2) / hg->hop + 0.5));
            hrow = f >= 0 && f < hg->frames ? hg->share.data() + size_t(f) * size_t(hg->bins) : hg->mean.data();
        }
        auto harmKeep = [&](double hz) {
            double w = harmLvl * HarmonicWeight(hz, p.harmNotes);
            if (hrow && w > 0) {
                const int b = int(std::lround(hz * hg->window / L.sampleRate));
                w *= b >= 0 && b < hg->bins ? hrow[b] : 0.0;
            }
            return w;
        };

        // live spectrum: input (gray) and what you hear (accent)
        if (L.valid) {
            const int x0 = pr.x, x1 = pr.GetRight();
            std::vector<double> inDb(size_t(x1 - x0 + 1)), outDb(inDb.size());
            const double binHz = L.sampleRate / LiveSpectrum::kN;
            for (int x = x0; x <= x1; ++x) {
                const double fa = hzOf(x - 0.5), fb = hzOf(x + 0.5);
                int ba = int(std::floor(fa / binHz)), bb = int(std::ceil(fb / binHz));
                ba = std::clamp(ba, 1, LiveSpectrum::kBins - 1);
                bb = std::clamp(bb, ba, LiveSpectrum::kBins - 1);
                double vin = -200, vout = -200;
                if (bb - ba <= 1) {   // low end: fewer bins than pixels, interpolate
                    const double fb2 = hzOf(x) / binHz;
                    const int b0 = std::clamp(int(std::floor(fb2)), 1, LiveSpectrum::kBins - 2);
                    const double t = std::clamp(fb2 - b0, 0.0, 1.0);
                    vin = L.db[size_t(b0)] * (1 - t) + L.db[size_t(b0 + 1)] * t;
                    const double pan = L.pan[size_t(b0)] * (1 - t) + L.pan[size_t(b0 + 1)] * t;
                    double keep = KeepWeight(hzOf(x), p.lowHz, p.highHz, p.edgeOct, p.fuller ? 1.0 : 0.0);
                    if (p.harmonics) keep = std::max(keep, harmKeep(hzOf(x)));
                    if (p.panOn) keep *= PanWeight(pan, p.panLo, p.panHi);
                    vout = vin + 20.0 * std::log10(std::max(1e-6, gOut + (1 - gOut) * keep));
                } else {
                    for (int b = ba; b <= bb; ++b) {
                        vin = std::max(vin, double(L.db[size_t(b)]));
                        double keep = KeepWeight(b * binHz, p.lowHz, p.highHz, p.edgeOct, p.fuller ? 1.0 : 0.0);
                        if (p.harmonics) keep = std::max(keep, harmKeep(b * binHz));
                        if (p.panOn) keep *= PanWeight(L.pan[size_t(b)], p.panLo, p.panHi);
                        vout = std::max(vout, L.db[size_t(b)] + 20.0 * std::log10(std::max(1e-6, gOut + (1 - gOut) * keep)));
                    }
                }
                inDb[size_t(x - x0)] = vin;
                outDb[size_t(x - x0)] = vout;
            }
            auto area = [&](const std::vector<double>& v, const wxColour& fill, const wxColour& stroke) {
                wxGraphicsPath path = gc->CreatePath();
                path.MoveToPoint(x0, pr.GetBottom());
                for (int x = x0; x <= x1; ++x) path.AddLineToPoint(x, yOf(v[size_t(x - x0)]));
                path.AddLineToPoint(x1, pr.GetBottom());
                path.CloseSubpath();
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(fill));
                gc->FillPath(path);
                wxGraphicsPath line = gc->CreatePath();
                line.MoveToPoint(x0, yOf(v[0]));
                for (int x = x0 + 1; x <= x1; ++x) line.AddLineToPoint(x, yOf(v[size_t(x - x0)]));
                gc->SetPen(wxPen(stroke, FromDIP(1)));
                gc->StrokePath(line);
            };
            area(inDb, A(ui::pal::text3, 46), A(ui::pal::text2, on ? 110 : 170));
            if (on) area(outDb, A(ui::pal::accent, 110), A(ui::pal::accentHi, 255));
        } else {
            gc->SetFont(ui::Font(ui::Type::Body), ui::C(ui::pal::text3));
            ui::DrawTextCentered(gc.get(), "Play the song to see its live spectrum", pr);
        }

        // turned-down regions outside the band
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(wxColour(6, 7, 10, on ? 150 : 90)));
        if (xl > pr.x) gc->DrawRectangle(pr.x, pr.y, xl - pr.x, pr.height);
        if (xh < pr.GetRight()) gc->DrawRectangle(xh, pr.y, pr.GetRight() - xh, pr.height);
        const wxString outLabel = p.mute ? wxString("muted") : wxString::Format("%+.0f dB", p.amountDb);
        gc->SetFont(ui::Font(ui::Type::Small), A(ui::pal::text2, 220));
        auto label = [&](double a, double b) {
            double w, h;
            gc->GetTextExtent(outLabel, &w, &h);
            if (b - a > w + FromDIP(12)) gc->DrawText(outLabel, (a + b - w) / 2, pr.y + FromDIP(8));
        };
        label(pr.x, xl);
        label(xh, pr.GetRight());
        // kept band
        gc->SetBrush(wxBrush(A(ui::pal::accent, on ? 30 : 16)));
        gc->DrawRectangle(xl, pr.y, xh - xl, pr.height);
        gc->SetBrush(wxBrush(A(ui::pal::accent, on ? 230 : 110)));
        gc->DrawRectangle(xl, pr.y, xh - xl, FromDIP(3));
        // Keep harmonics: a thin mark at every kept partial (the kept notes' harmonics outside the band)
        if (p.harmonics && !p.harmNotes.empty()) {
            gc->SetBrush(wxBrush(A(ui::pal::accentHi, on ? 120 : 60)));
            for (int m : p.harmNotes)
                for (int k = 1; k <= kHarmPartials; ++k) {
                    const double f = NoteHz(m) * k;
                    if (f > 10000.0) break;
                    const double x = xOf(f);
                    if (x < pr.x || x > pr.GetRight() || (x >= xl && x <= xh)) continue;
                    gc->DrawRectangle(x - FromDIP(0.75), pr.y + FromDIP(6), FromDIP(1.5), pr.height - FromDIP(6));
                }
        }

        // guitar note range (low E 82 Hz .. 24th fret high E 1319 Hz)
        {
            const double ga = xOf(82.41), gb = xOf(1318.5), y = pr.GetBottom() - FromDIP(5);
            gc->SetBrush(wxBrush(A(kGuitarColor, 150)));
            gc->DrawRoundedRectangle(ga, y, gb - ga, FromDIP(3), FromDIP(1.5));
            gc->SetFont(ui::Font(ui::Type::Small), A(kGuitarColor, 220));
            // The caption goes on a free stretch of the line: never across the band (its handle lines and
            // the labels of the loop notes in it), so the two never overprint. Left of the band first, then
            // right of it; shortened, or left out, when neither stretch is wide enough.
            const double pad = FromDIP(16);
            const double bandA = std::max(xl - pad, double(pr.x)), bandB = std::min(xh + pad, double(pr.GetRight()));
            const std::pair<double, double> spans[] = {{ga + FromDIP(4), std::min(gb, bandA)}, {std::max(ga, bandB), gb - FromDIP(4)}};
            const wxString captions[] = {"GUITAR NOTES E2-E6", "GUITAR E2-E6"};
            bool drawn = false;
            for (const wxString& t : captions) {
                double w, h;
                gc->GetTextExtent(t, &w, &h);
                for (int i = 0; i < 2 && !drawn; ++i) {
                    const auto [a, b] = spans[i];
                    if (b - a < w) continue;
                    gc->DrawText(t, i == 1 ? b - w : a, y - h - FromDIP(1));
                    drawn = true;
                }
                if (drawn) break;
            }
        }

        // notes the loop plays (after a fit): bright inside the band, labeled; dim outside
        {
            const FitResult& fit = m_owner->lastFit();
            const double y = pr.GetBottom() - FromDIP(3.5);   // on the guitar note range line
            double lastLabelEnd = -1e9;
            std::vector<LoopNote> ns = fit.notes;
            const std::vector<int> kept = KeptNotes(fit.notes, p.lowHz, p.highHz);   // ringed: kept through an overtone
            std::sort(ns.begin(), ns.end(), [](const LoopNote& a, const LoopNote& b) { return a.midi < b.midi; });
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
            for (const auto& n : ns) {
                const double f = NoteHz(n.midi), x = xOf(f);
                if (x < pr.x || x > pr.GetRight()) continue;
                const bool in = f >= p.lowHz * std::exp2(-0.5 / 12) && f <= p.highHz * std::exp2(0.5 / 12);
                const bool over = !in && std::find(kept.begin(), kept.end(), n.midi) != kept.end();
                const double r = FromDIP(2.0 + 2.5 * std::min(1.0, n.share * 3.0));
                gc->SetPen(over ? wxPen(A(ui::pal::accentHi, 255), FromDIP(1.5)) : *wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(in ? A(ui::pal::accentHi, 255) : A(kGuitarColor, over ? 60 : 120)));
                gc->DrawEllipse(x - r, y - r, 2 * r, 2 * r);
                if (in) {
                    const wxString t = wxString::FromUTF8(NoteLabel(n.midi));
                    double w, h;
                    gc->GetTextExtent(t, &w, &h);
                    if (x - w / 2 > lastLabelEnd + FromDIP(3)) {
                        gc->DrawText(t, x - w / 2, y - r - h - FromDIP(1));
                        lastLabelEnd = x + w / 2;
                    }
                }
            }
        }

        // band width (semitones) inside the band
        {
            const double st = 12.0 * std::log2(p.highHz / p.lowHz);
            const double rs = std::round(st);
            const wxString full = std::abs(st - rs) < 0.005 ? wxString::Format("%.0f semitone%s", rs, rs == 1 ? "" : "s")
                                                            : wxString::Format("%.2f semitones", st);
            const wxString shortT = std::abs(st - rs) < 0.005 ? wxString::Format("%.0f st", rs) : wxString::Format("%.1f st", st);
            gc->SetFont(ui::Font(ui::Type::Small), A(ui::pal::accentHi, on ? 255 : 160));
            double w, h;
            gc->GetTextExtent(full, &w, &h);
            const wxString& t = (xh - xl) > w + FromDIP(10) ? full : shortT;
            gc->GetTextExtent(t, &w, &h);
            if ((xh - xl) > w + FromDIP(6)) gc->DrawText(t, (xl + xh - w) / 2, pr.y + FromDIP(8));
        }

        // handles with their exact frequency + note
        const bool focus = HasFocus();
        const int sel = m_owner->selectedHandle();
        auto handle = [&](double x, double hz, bool high) {
            const bool hot = (m_drag == (high ? Drag::High : Drag::Low)) ||
                             (m_drag == Drag::None && m_hoverX >= 0 && hit(m_hoverX) == (high ? Drag::High : Drag::Low));
            const bool selected = focus && sel == (high ? 1 : 0);
            const wxColour c = on ? ui::C(hot || selected ? ui::pal::text : ui::pal::accentHi) : ui::C(ui::pal::text2);
            gc->SetPen(wxPen(c, FromDIP(hot || selected ? 3 : 2)));
            gc->StrokeLine(x, pr.y, x, pr.GetBottom());
            const wxString t = wxString::FromUTF8(FormatHz(hz) + "  " + NoteWithCents(hz));
            gc->SetFont(ui::Font(ui::Type::BodyStrong), ui::C(on ? ui::pal::onAccent : ui::pal::text));
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            const double padX = FromDIP(7), th = h + FromDIP(6);
            // Low tag outside the band to the left, High tag to the right: they never cover each other.
            double tx = high ? x - FromDIP(1) : x - w - 2 * padX + FromDIP(1);
            tx = std::clamp(tx, 0.0, GetClientSize().x - w - 2 * padX);
            const wxRect tag(int(tx), pr.y - int(th) - FromDIP(3), int(w + 2 * padX), int(th));
            ui::FillRoundRect(gc.get(), tag, FromDIP(4), on ? c : ui::C(ui::pal::bg3));
            gc->DrawText(t, tag.x + padX, tag.y + (tag.height - h) / 2);
            // grab knob in the middle
            const double ky = pr.y + pr.height / 2.0;
            gc->SetPen(wxPen(ui::C(ui::pal::bg0), FromDIP(1)));
            gc->SetBrush(wxBrush(c));
            gc->DrawRoundedRectangle(x - FromDIP(4), ky - FromDIP(14), FromDIP(8), FromDIP(28), FromDIP(3));
            if (selected) {   // keyboard focus ring: the arrow keys move this handle
                gc->SetPen(wxPen(ui::C(ui::pal::accentHi), FromDIP(1.5)));
                gc->SetBrush(*wxTRANSPARENT_BRUSH);
                gc->DrawRoundedRectangle(x - FromDIP(7), ky - FromDIP(17), FromDIP(14), FromDIP(34), FromDIP(5));
            }
        };
        handle(xl, p.lowHz, false);
        handle(xh, p.highHz, true);
        if (focus) {   // fine-adjust hint
            const wxString t = wxString::Format("%s handle:  Left/Right a semitone%s,  Shift 5 cents,  Ctrl+Shift 1 cent,  Up/Down the band",
                                                sel ? "High" : "Low", m_owner->snap() ? " (snapped)" : "");
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text2));
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            if (w < pr.width - FromDIP(16)) {
                const double hx = pr.GetRight() - w - FromDIP(10), hy = pr.GetBottom() - h - FromDIP(30);
                ui::FillRoundRect(gc.get(), wxRect(int(hx) - FromDIP(6), int(hy) - FromDIP(3), int(w) + FromDIP(12), int(h) + FromDIP(6)), FromDIP(4),
                                  wxColour(6, 7, 10, 220), ui::C(ui::pal::line));
                gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text2));
                gc->DrawText(t, hx, hy);
            }
        }

        // pointer readout
        if (m_hoverX >= pr.x && m_hoverX <= pr.GetRight() && m_drag == Drag::None) {
            const double hz = hzOf(m_hoverX);
            gc->SetPen(wxPen(A(ui::pal::text, 70), 1, wxPENSTYLE_DOT));
            gc->StrokeLine(m_hoverX, pr.y, m_hoverX, pr.GetBottom());
            wxString t = wxString::FromUTF8(FormatHz(hz) + "  " + NoteName(hz));
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
            double w, h;
            gc->GetTextExtent(t, &w, &h);
            double tx = m_hoverX + FromDIP(6);
            if (tx + w > pr.GetRight()) tx = m_hoverX - w - FromDIP(6);
            gc->DrawText(t, tx, pr.GetBottom() - h - FromDIP(12));
        }
    }

    IsolatePanel* m_owner;
    Drag m_drag = Drag::None, m_lastDrag = Drag::None;
    int m_downX = 0;
    double m_downLo = 0, m_downHi = 0;
    int m_hoverX = -1;
};

// ---------------------------------------------------------------------------
// PanView: stereo-position window over a live histogram (L .. C .. R).
// ---------------------------------------------------------------------------
class PanView : public wxWindow {
public:
    enum class Drag { None, Lo, Hi, Window };
    explicit PanView(IsolatePanel* owner, wxWindow* parent) : wxWindow(parent, wxID_ANY), m_owner(owner)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(FromDIP(420), FromDIP(64)));
        Bind(wxEVT_PAINT, &PanView::onPaint, this);
        Bind(wxEVT_LEFT_DOWN, &PanView::onDown, this);
        Bind(wxEVT_MOTION, &PanView::onMotion, this);
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { endDrag(); });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { endDrag(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(false); e.Skip(); });
        SetToolTip("Stereo position (optional): only what sits between these handles is kept. "
                   "Drag a handle or the window; dragging here switches it on.");
    }
    wxRect plot() const
    {
        const wxSize s = GetClientSize();
        const int l = FromDIP(38), r = FromDIP(10), t = FromDIP(22), b = FromDIP(16);
        return wxRect(l, t, std::max(10, s.x - l - r), std::max(6, s.y - t - b));
    }
    double xOf(double v) const { const wxRect p = plot(); return p.x + (std::clamp(v, -1.0, 1.0) + 1.0) / 2.0 * p.width; }
    double vOf(double x) const { const wxRect p = plot(); return std::clamp((x - p.x) / p.width * 2.0 - 1.0, -1.0, 1.0); }

    void simulateDrag(double from, double to)
    {
        const int y = plot().y + plot().height / 2;
        wxMouseEvent d(wxEVT_LEFT_DOWN);
        d.SetPosition(wxPoint(int(std::lround(xOf(from))), y));
        d.m_leftDown = true;
        onDown(d);
        wxMouseEvent m(wxEVT_MOTION);
        m.SetPosition(wxPoint(int(std::lround(xOf(to))), y));
        m.m_leftDown = true;
        onMotion(m);
        endDrag();
    }

private:
    Drag hit(int x) const
    {
        const Params& p = m_owner->params();
        const double a = xOf(p.panLo), b = xOf(p.panHi), tol = FromDIP(8);
        if (std::abs(x - a) <= tol || std::abs(x - b) <= tol) return std::abs(x - a) <= std::abs(x - b) ? Drag::Lo : Drag::Hi;
        if (x > a && x < b) return Drag::Window;
        return Drag::None;
    }
    void onDown(wxMouseEvent& e)
    {
        Params p = m_owner->params();
        m_drag = hit(e.GetX());
        if (m_drag == Drag::None) {
            const double v = vOf(e.GetX());
            m_drag = std::abs(v - p.panLo) <= std::abs(v - p.panHi) ? Drag::Lo : Drag::Hi;
            (m_drag == Drag::Lo ? p.panLo : p.panHi) = v;
        }
        p.panOn = true;
        m_owner->setParams(p, false);
        m_downX = e.GetX();
        m_downLo = p.panLo;
        m_downHi = p.panHi;
        if (!HasCapture()) CaptureMouse();
    }
    void onMotion(wxMouseEvent& e)
    {
        if (m_drag == Drag::None || !e.LeftIsDown()) {
            const Drag h = hit(e.GetX());
            SetCursor(wxCursor(h == Drag::Lo || h == Drag::Hi ? wxCURSOR_SIZEWE : h == Drag::Window ? wxCURSOR_HAND : wxCURSOR_ARROW));
            return;
        }
        Params p = m_owner->params();
        const double v = vOf(e.GetX()), minW = 0.04;
        if (m_drag == Drag::Lo) p.panLo = std::min(v, p.panHi - minW);
        else if (m_drag == Drag::Hi) p.panHi = std::max(v, p.panLo + minW);
        else {
            double d = vOf(e.GetX()) - vOf(m_downX);
            d = std::clamp(d, -1.0 - m_downLo, 1.0 - m_downHi);
            p.panLo = m_downLo + d;
            p.panHi = m_downHi + d;
        }
        m_owner->setParams(p, false);
    }
    void endDrag()
    {
        if (HasCapture()) ReleaseMouse();
        if (m_drag != Drag::None) m_owner->setParams(m_owner->params(), true);
        m_drag = Drag::None;
    }

    void onPaint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const wxRect pr = plot();
        const Params& p = m_owner->params();
        const bool act = p.panOn && p.on;
        ui::FillRoundRect(gc.get(), wxRect(pr.x - 1, pr.y - 1, pr.width + 2, pr.height + 2), FromDIP(4), wxColour(10, 12, 16),
                          ui::C(ui::pal::line));
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text3));
        {
            gc->DrawText("STEREO POSITION", pr.x, FromDIP(3));
            const wxString state = p.panOn ? wxString::FromUTF8("KEEPS " + FormatPan(p.panLo) + "  TO  " + FormatPan(p.panHi))
                                           : wxString("OFF: THE WHOLE STEREO FIELD IS KEPT");
            double w, h;
            gc->GetTextExtent(state, &w, &h);
            gc->SetFont(ui::Font(ui::Type::Small), p.panOn ? ui::C(ui::pal::accentHi) : ui::C(ui::pal::text3));
            gc->DrawText(state, pr.GetRight() - w, FromDIP(3));
        }
        // histogram (energy per stereo position inside the frequency band)
        const LiveSpectrum& L = m_owner->live();
        const double bw = double(pr.width) / kPanBins;
        if (L.valid && L.panHist.size() == size_t(kPanBins)) {
            for (int i = 0; i < kPanBins; ++i) {
                const double v = -1.0 + (i + 0.5) * 2.0 / kPanBins;
                const double h = std::clamp(double(L.panHist[size_t(i)]), 0.0, 1.0) * (pr.height - 2);
                const bool in = !p.panOn || PanWeight(v, p.panLo, p.panHi) > 0.5;
                gc->SetPen(*wxTRANSPARENT_PEN);
                gc->SetBrush(wxBrush(in && act ? A(ui::pal::accentHi, 230) : in ? A(ui::pal::text2, 150) : A(ui::pal::text3, 90)));
                gc->DrawRectangle(pr.x + i * bw + 1, pr.GetBottom() - h, std::max(1.0, bw - 2), h);
            }
        }
        // center line + L / C / R labels
        gc->SetPen(wxPen(A(ui::pal::lineStrong, 255), 1));
        gc->StrokeLine(xOf(0), pr.y, xOf(0), pr.GetBottom());
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text3));
        for (auto [v, s] : {std::pair{-1.0, "L"}, {0.0, "C"}, {1.0, "R"}}) {
            double w, h;
            gc->GetTextExtent(s, &w, &h);
            gc->DrawText(s, std::clamp(xOf(v) - w / 2, double(pr.x), pr.GetRight() - w), pr.GetBottom() + FromDIP(2));
        }
        // window
        if (p.panOn) {
            const double a = xOf(p.panLo), b = xOf(p.panHi);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(wxColour(6, 7, 10, 140)));
            if (a > pr.x) gc->DrawRectangle(pr.x, pr.y, a - pr.x, pr.height);
            if (b < pr.GetRight()) gc->DrawRectangle(b, pr.y, pr.GetRight() - b, pr.height);
            gc->SetBrush(wxBrush(A(ui::pal::accent, 34)));
            gc->DrawRectangle(a, pr.y, b - a, pr.height);
            const wxColour c = act ? ui::C(ui::pal::accentHi) : ui::C(ui::pal::text2);
            gc->SetPen(wxPen(c, FromDIP(2)));
            gc->StrokeLine(a, pr.y, a, pr.GetBottom());
            gc->StrokeLine(b, pr.y, b, pr.GetBottom());
            gc->SetBrush(wxBrush(c));
            for (double x : {a, b}) gc->DrawRoundedRectangle(x - FromDIP(4), pr.y + pr.height / 2.0 - FromDIP(9), FromDIP(8), FromDIP(18), FromDIP(3));
        }
        gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text3));
        gc->DrawText("PAN", FromDIP(4), pr.y + pr.height / 2.0 - FromDIP(7));
    }

    IsolatePanel* m_owner;
    Drag m_drag = Drag::None;
    int m_downX = 0;
    double m_downLo = -1, m_downHi = 1;
};

// ---------------------------------------------------------------------------
// GuideCard: the STATUS CARD (round 9 "iso-guided", round 10 "iso-stem", round 12 "iso-refine"). Round 12: the one place
// that says what the player hears now, shown in every state, with the only controls the panel keeps outside the Refine
// group: the separation control (no stems), its progress and Cancel (separating), and Step back (when it applies).
//   - The song's stems exist: "You hear the whole guitar, from its separated stem" (or "inside your box"); press Play; a box
//     drawn on the map narrows it; Step back returns to the box before / the whole guitar.
//   - No stems (no model, or not split yet): ONE line that a clean guitar needs the stems, beside ONE button ("Separate stems")
//     that starts the separation here (the model is installed) or shows the Stems tab (it is not); and the status "a guess from
//     the mix" (said only here). Nothing on it says a box keeps the guitar's tone. While the separation runs, the button gives
//     way to its progress ("Separating stems 42% · about 6 min left", the time left measured from this run's progress rate)
//     and Cancel; when it is done the panel switches to the stem card by itself (IsolatePanel::refreshStems).
// ---------------------------------------------------------------------------
// Round 12: the separation's progress, readable: light text on a dark ground (the bar's fill is a dark teal), so the text
// has a contrast of 7:1 or more over the fill and the track (round 11's "Separating 77%" was a disabled button: gray on teal).
class SepProgress : public wxWindow {
public:
    SepProgress(wxWindow* parent) : wxWindow(parent, wxID_ANY)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(ui::C(ui::pal::bg2));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            paint(dc);
        });
    }
    void setState(double p, const std::vector<wxString>& forms)
    {
        if (std::abs(p - m_p) < 1e-9 && forms == m_forms) return;
        m_p = p;
        m_forms = forms;
        Refresh(false);
    }
    const wxString& shown() const { return m_shown; }
    void setMinW(int w) { if (w != m_minW) { m_minW = w; InvalidateBestSize(); } }

protected:
    wxSize DoGetBestSize() const override { return wxSize(std::max(m_minW, FromDIP(160)), FromDIP(32)); }

private:
    void paint(wxDC& dc)
    {
        dc.SetBackground(wxBrush(ui::C(ui::pal::bg2)));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const wxSize sz = GetClientSize();
        const double r = FromDIP(8);
        // the track and the fill: solid colors (no alpha over the text), the fill a dark teal
        gc->SetPen(wxPen(ui::C(ui::pal::lineStrong), 1));
        gc->SetBrush(wxBrush(ui::C(ui::pal::bg3)));
        gc->DrawRoundedRectangle(0.5, 0.5, sz.x - 1.0, sz.y - 1.0, r);
        const double fw = std::clamp(m_p, 0.0, 1.0) * (sz.x - 2.0);
        if (fw > 1) {
            gc->Clip(1, 1, fw, sz.y - 2.0);
            gc->SetPen(*wxTRANSPARENT_PEN);
            gc->SetBrush(wxBrush(wxColour(22, 92, 96)));
            gc->DrawRoundedRectangle(1, 1, sz.x - 2.0, sz.y - 2.0, r - 1);
            gc->ResetClip();
        }
        const wxFont f = ui::Font(ui::Type::BodyStrong);
        const double pad = FromDIP(12);
        m_shown = m_forms.empty() ? wxString() : m_forms.back();
        for (const wxString& t : m_forms)
            if (ui::TextExtent(f, t).x <= sz.x - 2 * pad) { m_shown = t; break; }
        gc->SetFont(f, ui::C(ui::pal::text));
        const wxSize te = ui::TextExtent(f, m_shown);
        gc->DrawText(m_shown, pad, (sz.y - te.y) / 2.0);
    }
    double m_p = -1;
    std::vector<wxString> m_forms;
    wxString m_shown;
    int m_minW = 0;
};

class GuideCard : public wxWindow {
public:
    GuideCard(IsolatePanel* owner, wxWindow* parent) : wxWindow(parent, wxID_ANY), m_owner(owner)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(ui::C(ui::pal::bg2));   // the buttons' ground: the card's fill
        m_sep = new ui::Button(this, wxID_ANY, "Separate stems", ui::Icon::None, ui::Button::Kind::Primary);
        m_sep->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_owner->startStemSeparation(); });
        m_prog = new SepProgress(this);
        m_prog->Hide();
        m_cancel = new ui::Button(this, wxID_ANY, "Cancel", ui::Icon::None, ui::Button::Kind::Secondary);
        m_cancel->SetToolTip("Stop separating this song (nothing is kept; Separate stems starts it again)");
        m_cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_owner->cancelStemSeparation(); });
        m_cancel->Hide();
        m_step = new ui::Button(this, wxID_ANY, "Step back", ui::Icon::Back, ui::Button::Kind::Secondary);
        m_step->setHeight(FromDIP(26));
        m_step->setFont(ui::Font(ui::Type::Small));
        m_step->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_owner->stepBack(); });
        m_step->Hide();
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            paint(dc);
        });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { place(); Refresh(false); e.Skip(); });
    }
    void setCompact(bool c)
    {
        if (c != m_compact) { m_compact = c; InvalidateBestSize(); }
        place();
        Refresh(false);
    }
    void setMinTextWidth(int w) { if (w != m_minW) { m_minW = w; InvalidateBestSize(); } }
    ui::Button* sep() const { return m_sep; }
    ui::Button* cancel() const { return m_cancel; }
    ui::Button* step() const { return m_step; }
    SepProgress* progress() const { return m_prog; }
    bool stemCard() const { return m_owner->stemAvailable(); }
    const std::vector<wxString>& shownLines() const { return m_shown; }
    void sync()   // the map, the stems or the separation changed
    {
        const wxSize before = GetBestSize();
        syncButtons();
        place();
        InvalidateBestSize();   // round 12: its lines, Step back and the progress row change its height
        if (GetBestSize() != before && GetParent()) GetParent()->Layout();
        Refresh(false);
    }
    // What the card says now (also for the report): the line beside the button (no-stem card) or at the top, and the lines
    // under it, each with shorter variants for a narrow card.
    struct Line { std::vector<wxString> variants; ui::Rgb color; ui::Type type; };
    std::vector<Line> content() const
    {
        std::vector<Line> l;
        const Params& p = m_owner->params();
        if (stemCard()) {
            const bool on = m_owner->stemState() && p.on;
            const wxString rest = p.mute ? wxString("muted") : wxString::Format("%+.0f dB", p.amountDb);
            const bool whole = p.lowHz <= kMinHz * 1.001 && p.highHz >= kMaxHz * 0.999 && !p.panOn;
            if (on && p.removed) {   // round 11 iteration 2: Hear removed plays what Isolate takes out: say that, not "the whole guitar"
                l.push_back({{"Hear removed is on: you hear what Isolate takes out, the band without the separated guitar",
                              "Hear removed: the band without the guitar", "Hear removed is on"},
                             ui::pal::accentHi, ui::Type::BodyStrong});
                l.push_back({{"Switch it off in Refine to hear the guitar again", "Refine: switch it off for the guitar", "Off in Refine"},
                             ui::pal::text, ui::Type::Body});
                return l;
            }
            if (!on) {
                l.push_back({{p.stemMask ? "Isolate is off: switch it on in Refine to hear the guitar from its stem"
                                         : "The guitar from its stem is off (Refine): the map shows the mix",
                              p.stemMask ? "Isolate is off (Refine: Isolate on)" : "Guitar from its stem is off", "Off"},
                             ui::pal::accentHi, ui::Type::BodyStrong});
                return l;
            }
            l.push_back({{whole ? "You hear the whole guitar, from its separated stem" : "You hear the separated guitar inside your box",
                          whole ? "The whole guitar, from its stem" : "The guitar inside your box", whole ? "The whole guitar" : "Your box"},
                         ui::pal::accentHi, ui::Type::BodyStrong});
            l.push_back({{"Press Play. The rest of the band stays down (Rest " + rest + ")", "Press Play. The band stays down (Rest " + rest + ")", "Press Play"},
                         ui::pal::text, ui::Type::Body});
            if (!m_compact)
                l.push_back({{whole ? wxString("To narrow it, drag a box on the map around what you want to hear") : wxString("Drag another box to change it"),
                              whole ? wxString("Drag a box on the map to narrow it") : wxString("Drag another box"), wxString("Drag a box")},
                             ui::pal::text2, ui::Type::Small});
            return l;
        }
        // no stems: the one line about the separation (beside the button, or under the progress while separating)
        const bool running = m_owner->separating();
        l.push_back({{m_owner->separationLine(0), m_owner->separationLine(1), m_owner->separationLine(2)},
                     running ? ui::pal::text : ui::pal::accentHi, running ? ui::Type::Body : ui::Type::BodyStrong});
        // the status, said once on the screen
        l.push_back({{"Now a guess from the mix: a box keeps everything in its range, the band too",
                      "Now a guess from the mix: the band stays in the box", "A guess from the mix"},
                     ui::pal::text2, ui::Type::Small});
        // the range where the map's readout is not shown (the Spectrum view)
        if (!m_compact && m_owner->view() == IsolatePanel::View::Spectrum) {
            const GainGuess g = m_owner->noStemGuess();
            if (g.ok)
                l.push_back({{m_owner->guessText(g, 0), m_owner->guessText(g, 1), m_owner->guessText(g, 2), m_owner->guessText(g, 3)},
                             ui::pal::text, ui::Type::Small});
        }
        return l;
    }

protected:
    wxSize DoGetBestSize() const override
    {
        const int pad = FromDIP(m_compact ? 5 : 6);
        const int bh = m_sep->GetBestSize().y;
        const auto lines = content();
        int h = pad + bh + FromDIP(m_compact ? 2 : 3);
        const bool firstBeside = !stemCard() && !m_owner->separating();
        for (size_t i = 0; i < lines.size(); ++i) {
            if (i == 0 && (firstBeside || stemCard())) continue;   // in the button row (no stems) / the top row (stems)
            h += ui::TextExtent(ui::Font(lines[i].type), "Ag").y;
        }
        if (stemCard()) {   // the first line is the top row (no button): its own height, not the button's
            h = pad + ui::TextExtent(ui::Font(ui::Type::BodyStrong), "Ag").y + FromDIP(4);
            for (size_t i = 1; i < lines.size(); ++i) h += ui::TextExtent(ui::Font(lines[i].type), "Ag").y;
        }
        if (m_step->IsShown()) h += m_step->GetBestSize().y + FromDIP(4);
        h += pad;
        return wxSize(std::max(m_minW, FromDIP(300)), h);
    }

private:
    void syncButtons()
    {
        const bool stems = stemCard();
        const bool running = !stems && m_owner->separating();
        m_sep->Show(!stems && !running);
        m_prog->Show(running);
        m_cancel->Show(running);
        m_step->Show(m_owner->canStepBack());
        m_step->SetLabel(m_owner->stemState() && m_owner->params().on ? "Step back" : "Step back");
        m_step->SetToolTip(m_owner->stemState() ? "Back to the box before; from your first box, the whole guitar again (Backspace on the map)"
                                                : "Back to the box before (Backspace on the map)");
        if (running) {
            const double p = m_owner->separationProgress();
            m_prog->setState(p, {m_owner->separationLabel(0), m_owner->separationLabel(1), m_owner->separationLabel(2)});
            m_prog->SetToolTip("Splitting this song into stems on this computer; the time left is measured from how fast it goes. "
                               "The song keeps playing meanwhile.");
        }
        if (stems || running) return;
        m_sep->Enable(m_owner->separationAction() != IsolatePanel::SepAction::None);
        m_sep->SetToolTip(m_owner->separationAction() == IsolatePanel::SepAction::GetModel
                              ? "Split this song into stems: the Stems tab opens, where the separation model is downloaded once and the song is split"
                              : "Split this song into stems here (once; cached afterwards). Isolate then plays the guitar from its stem by itself, your loop kept");
    }
    void place()
    {
        const int pad = FromDIP(m_compact ? 5 : 6);
        const wxSize cs = GetClientSize();
        const wxSize ub = m_sep->GetBestSize();
        m_sep->SetSize(pad, pad, ub.x, ub.y);
        const wxSize cb = m_cancel->GetBestSize();
        const int pw = std::max(FromDIP(160), cs.x - 2 * pad - cb.x - FromDIP(8));
        m_prog->SetSize(pad, pad + (ub.y - FromDIP(32)) / 2, pw, FromDIP(32));
        m_cancel->SetSize(pad + pw + FromDIP(8), pad + (ub.y - cb.y) / 2, cb.x, cb.y);
        const wxSize sb = m_step->GetBestSize();
        m_step->SetSize(cs.x - pad - sb.x, cs.y - pad - sb.y, sb.x, sb.y);
    }
    void paint(wxDC& dc)
    {
        dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        syncButtons();
        place();
        const wxSize sz = GetClientSize();
        const std::vector<Line> lines = content();
        const bool stems = stemCard();
        const bool running = !stems && m_owner->separating();
        ui::FillRoundRect(gc.get(), wxRect(0, 0, sz.x, sz.y), FromDIP(6), ui::C(ui::pal::bg2), ui::C(ui::pal::accent, 150));
        const int pad = FromDIP(m_compact ? 5 : 6);
        const wxRect ub = m_sep->GetRect();
        m_shown.clear();
        auto fit = [&](const Line& ln, double avail) {
            const wxFont f = ui::Font(ln.type);
            for (const wxString& v : ln.variants)
                if (ui::TextExtent(f, v).x <= avail) return v;
            return ln.variants.back();
        };
        double y;
        size_t first = 0;
        if (stems) {   // the first line in the top row, from the left
            y = pad;
        } else if (running) {   // the progress row has no line beside it
            y = ub.GetBottom() + 1 + FromDIP(m_compact ? 2 : 3);
        } else {   // the first line beside the button
            const Line& ln = lines[0];
            const double x = ub.GetRight() + 1 + FromDIP(10);
            const wxString t = fit(ln, sz.x - pad - x);
            gc->SetFont(ui::Font(ln.type), ui::C(ln.color));
            const double h = ui::TextExtent(ui::Font(ln.type), t).y;
            gc->DrawText(t, x, ub.y + (ub.height - h) / 2);
            m_shown.push_back(t);
            first = 1;
            y = ub.GetBottom() + 1 + FromDIP(m_compact ? 2 : 3);
        }
        if (running) m_shown.push_back(m_prog->shown());
        for (size_t i = first; i < lines.size(); ++i) {
            const Line& ln = lines[i];
            const wxString t = fit(ln, sz.x - 2 * pad - FromDIP(2));
            gc->SetFont(ui::Font(ln.type), ui::C(ln.color));
            gc->DrawText(t, pad + FromDIP(2), y);
            y += ui::TextExtent(ui::Font(ln.type), t).y + (stems && i == 0 ? FromDIP(4) : 0);
            m_shown.push_back(t);
        }
        if (m_step->IsShown()) m_shown.push_back(m_step->GetLabel());
    }

    IsolatePanel* m_owner;
    ui::Button* m_sep = nullptr;
    SepProgress* m_prog = nullptr;
    ui::Button* m_cancel = nullptr;
    ui::Button* m_step = nullptr;
    bool m_compact = false;
    int m_minW = 0;
    std::vector<wxString> m_shown;   // the lines as last painted
};

// ---------------------------------------------------------------------------
// IsolatePanel
// ---------------------------------------------------------------------------
IsolatePanel::IsolatePanel(wxWindow* parent)
    : wxPanel(parent, wxID_ANY), m_filter(std::make_shared<IsolateFilter>()), m_fft(std::make_unique<Fft>(LiveSpectrum::kN)),
      m_fftBuf(size_t(LiveSpectrum::kN)), m_win(size_t(LiveSpectrum::kN))
{
    SetBackgroundColour(ui::C(ui::pal::bg1));
    for (int j = 0; j < LiveSpectrum::kN; ++j) m_win[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * 3.14159265358979 * j / LiveSpectrum::kN));
    m_live.db.assign(size_t(LiveSpectrum::kBins), -120.f);
    m_live.rawDb.assign(size_t(LiveSpectrum::kBins), -120.f);
    m_live.pan.assign(size_t(LiveSpectrum::kBins), 0.f);
    m_live.panHist.assign(size_t(kPanBins), 0.f);
    load();

    // left: the solo map, or the live spectrum + stereo strip
    m_map = new MapView(this, this);
    m_spec = new SpectrumView(this, this);
    m_pan = new PanView(this, this);

    // right: the status card and the Refine group (round 12, "iso-refine": the round 11 verifier found about 15 controls with
    // vague names beside the one action that matters, and the status said twice; now only the card, Step back and the
    // separation control are always shown, everything else is in Refine, collapsed by default, under three headings, each
    // control named by what the player hears)
    auto* col = new wxPanel(this);
    col->SetBackgroundColour(ui::C(ui::pal::bg1));
    auto* head = new wxBoxSizer(wxHORIZONTAL);
    m_head = head;
    head->Add(new ui::Caption(col, "ISOLATE SOLO", ui::pal::text, ui::Type::BodyStrong), 0, wxALIGN_CENTER_VERTICAL);
    head->AddStretchSpacer();
    m_close = new ui::Button(col, wxID_ANY, "", ui::Icon::Close, ui::Button::Kind::Ghost);
    m_close->SetToolTip("Close Isolate (the song plays untouched again; I opens it again)");
    head->Add(m_close, 0, wxALIGN_CENTER_VERTICAL);

    auto* sub = new ui::Caption(col, "Keeps the band between the handles; turns the rest down.", ui::pal::text3, ui::Type::Small);

    // ---- Refine, heading 1: SHAPE THE BOX
    m_onSw = new ui::Switch(col, wxID_ANY, "Isolate on");
    m_onSw->SetToolTip("Off: hear the untouched song, to compare (I closes and opens the panel)");
    m_viewSeg = new ui::Segmented(col, wxID_ANY, {{"Map", ui::Icon::None}, {"Spectrum", ui::Icon::None}});
    m_viewSeg->SetToolTip("Map: the loop by pitch and left / right position, a box on it; Spectrum: the live spectrum with two handles");
    auto* fitRow = new wxBoxSizer(wxHORIZONTAL);
    m_fitRow = fitRow;
    m_fitBtn = new ui::Button(col, wxID_ANY, "Fit the band to the solo", ui::Icon::Wand, ui::Button::Kind::Chip);
    m_fitBtn->SetToolTip("Sets the box's band to where the guitar in the loop is strongest (a second or two); click again to stop");
    m_lineBtn = new ui::Button(col, wxID_ANY, "Lowest to highest note", ui::Icon::None, ui::Button::Kind::Chip);
    m_lineBtn->SetToolTip("After a fit: the band from the lowest to the highest note the loop's guitar plays often");
    m_playedBtn = new ui::Button(col, wxID_ANY, "Only the played notes", ui::Icon::None, ui::Button::Kind::Chip);
    m_playedBtn->SetToolTip("After a fit: the band that holds the pitches of the notes the guitar plays");
    m_fitText = new ui::Caption(col, "", ui::pal::text3, ui::Type::Small);
    fitRow->Add(m_fitBtn, 0, wxALIGN_CENTER_VERTICAL);
    auto* fitRow2 = new wxBoxSizer(wxHORIZONTAL);
    fitRow2->Add(m_lineBtn, 0, wxALIGN_CENTER_VERTICAL);
    fitRow2->Add(m_playedBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));

    auto* presets = new wxBoxSizer(wxHORIZONTAL);
    static const char* kPresetNames[] = {"Solo range", "Chord range", "Bass range", "Vocal range"};
    static const char* kPresetTips[] = {"The band where guitar solos usually are (and, with a loop, fitted to this solo)",
                                        "The band of strummed and picked chords", "The bass guitar's band", "The singing voice's band"};
    for (size_t i = 0; i < Presets().size(); ++i) {
        const auto& pr = Presets()[i];
        auto* b = new ui::Button(col, wxID_ANY, i < 4 ? wxString(kPresetNames[i]) : wxString::FromUTF8(pr.label), ui::Icon::None, ui::Button::Kind::Chip);
        b->SetToolTip(wxString::FromUTF8(std::string(i < 4 ? kPresetTips[i] : pr.hint) + " (" + FormatHz(pr.lowHz) + " to " + FormatHz(pr.highHz) + ")"));
        const std::string id = pr.id;
        b->Bind(wxEVT_BUTTON, [this, id](wxCommandEvent&) { applyPreset(id); });
        m_presets.push_back(b);
        presets->Add(b, 0, wxRIGHT, FromDIP(4));
    }

    auto* hz = new wxBoxSizer(wxHORIZONTAL);
    m_low = new HzField(this, col, false);
    m_high = new HzField(this, col, true);
    hz->Add(new ui::Caption(col, "Low", ui::pal::text2, ui::Type::Body), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    hz->Add(m_low, 0, wxALIGN_CENTER_VERTICAL);
    hz->AddSpacer(FromDIP(10));
    hz->Add(new ui::Caption(col, "High", ui::pal::text2, ui::Type::Body), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    hz->Add(m_high, 0, wxALIGN_CENTER_VERTICAL);
    m_snapSw = new ui::Switch(col, wxID_ANY, "Snap edges to notes");
    m_snapSw->SetToolTip("The box's edges land on notes when dragged or moved with the arrow keys (Shift: freely)");

    m_bandText = new ui::Caption(col, "", ui::pal::text2, ui::Type::Small);
    m_notesText = new ui::Caption(col, "", ui::pal::text3, ui::Type::Small);

    // ---- heading 2: SOUND
    auto* amt = new wxBoxSizer(wxHORIZONTAL);
    amt->Add(new ui::Caption(col, "Rest of the band", ui::pal::text2, ui::Type::Body), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    m_amount = new ui::Slider(col, wxID_ANY, int(m_p.amountDb), int(kMinAmountDb), 0, FromDIP(90));
    m_amount->setDefault(-40);
    m_amount->SetToolTip("How quiet everything outside the box is: 0 to -60 dB (double-click: -40 dB)");
    amt->Add(m_amount, 1, wxALIGN_CENTER_VERTICAL);
    m_amountText = new ui::Caption(col, "-40 dB", ui::pal::text, ui::Type::BodyStrong);
    m_amountText->SetMinSize(wxSize(FromDIP(52), -1));
    amt->Add(m_amountText, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    m_mute = new ui::Button(col, wxID_ANY, "Mute it", ui::Icon::None, ui::Button::Kind::Chip);
    m_mute->SetToolTip("Silence everything outside the box completely");
    amt->Add(m_mute, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    m_amtRow = amt;
    m_fullerSw = new ui::Switch(col, wxID_ANY, "Fuller tone: add an octave around the box");
    m_fullerSw->SetToolTip("Also plays an octave below and above the box, softer (-24 dB): a fuller sound, a little more of the band");
    m_harmSw = new ui::Switch(col, wxID_ANY, "Overtones: add the notes' overtones");
    m_harmSw->SetToolTip("After a fit: the overtones of the notes in the box also play, softer (-18 dB), outside it too");
    m_panSw = new ui::Switch(col, wxID_ANY, "Narrow by left / right position");
    m_panSw->SetToolTip("Also keep only the part of the left / right field the box covers on the map");
    m_panText = new ui::Caption(col, "", ui::pal::text3, ui::Type::Small);
    m_stemSw = new ui::Switch(col, wxID_ANY, "Guitar from its separated stem");
    m_stemSw->SetToolTip("Play the guitar from the song's separated guitar stem, the band down (needs the song's stems)");
    m_stemText = new ui::Caption(col, "", ui::pal::text3, ui::Type::Small);

    // ---- heading 3: LISTEN AND VIEW
    m_removedBtn = new ui::Button(col, wxID_ANY, "Hear what the box removes", ui::Icon::None, ui::Button::Kind::Chip);
    m_removedBtn->SetToolTip("Plays only what the box turns down, to check none of the solo is left out (click again for the box)");
    m_louderBtn = new ui::Button(col, wxID_ANY, "Mark louder sounds", ui::Icon::None, ui::Button::Kind::Chip);
    m_louderBtn->SetToolTip("Hatches the sounds 6 dB or more louder in this loop than in the rest of the song (only the picture changes)");
    m_bigBtn = new ui::Button(col, wxID_ANY, "Bigger map", ui::Icon::None, ui::Button::Kind::Chip);
    m_bigBtn->SetToolTip("The map takes the waveform's room too, to place the box more precisely (click again to go back)");
    // round 12: the one separation control is the status card's; these stay hidden (kept for the old interface)
    m_sepRowBtn = new ui::Button(col, wxID_ANY, "Separate stems", ui::Icon::None, ui::Button::Kind::Primary);
    m_sepChip = new ui::Button(col, wxID_ANY, "Separate stems", ui::Icon::None, ui::Button::Kind::Chip);
    m_sepChipText = new ui::Caption(col, "", ui::pal::accentHi, ui::Type::Small);
    m_sepNote1 = new ui::Caption(col, "", ui::pal::accentHi, ui::Type::Small);
    m_sepNote2 = new ui::Caption(col, "", ui::pal::accentHi, ui::Type::Small);
    for (wxWindow* w : std::initializer_list<wxWindow*>{m_sepRowBtn, m_sepChip, m_sepChipText, m_sepNote1, m_sepNote2}) w->Hide();

    m_refineBtn = new ui::Button(col, wxID_ANY, "Refine", ui::Icon::Sliders, ui::Button::Kind::Toggle);
    m_refineBtn->setDropdown(true);
    m_refineBtn->SetToolTip("More ways to shape what you hear: presets, the band in Hz, the rest's level, a fuller tone, the stereo window (click to show or hide)");
    m_refineBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setRefineOpen(!m_refineOpen); });

    m_sub = sub;
    m_guideCardW = new GuideCard(this, col);
    m_presetsRow = presets;
    m_hzRow = hz;
    auto heading = [&](const char* t) {
        auto* c = new ui::Caption(col, t, ui::pal::text3, ui::Type::Caption);
        m_refineHeads.push_back(c);
        return c;
    };
    // group 1: shape the box
    auto* g1 = new wxBoxSizer(wxVERTICAL);
    g1->Add(heading("SHAPE THE BOX"), 0, wxBOTTOM, FromDIP(3));
    m_gaps[0] = m_fitRowItem = g1->Add(fitRow, 0, 0, 0);
    g1->Add(fitRow2, 0, wxTOP, FromDIP(4));
    g1->Add(m_fitText, 0, wxEXPAND | wxTOP, FromDIP(2));
    m_presetsItem = g1->Add(presets, 0, wxTOP, FromDIP(4));
    hz->AddSpacer(FromDIP(12));
    hz->Add(m_snapSw, 0, wxALIGN_CENTER_VERTICAL);
    m_hzItem = m_gaps[1] = g1->Add(hz, 0, wxTOP, FromDIP(5));
    m_bandItem = g1->Add(m_bandText, 0, wxEXPAND | wxTOP, FromDIP(3));
    m_notesItem = g1->Add(m_notesText, 0, wxEXPAND | wxTOP, FromDIP(1));
    // group 2: the sound
    auto* g2 = new wxBoxSizer(wxVERTICAL);
    g2->Add(heading("SOUND"), 0, wxBOTTOM, FromDIP(3));
    m_gaps[2] = g2->Add(amt, 0, wxEXPAND, 0);
    m_switches = new wxBoxSizer(wxVERTICAL);
    m_switches->Add(m_fullerSw, 0, wxTOP, FromDIP(5));
    m_switches->Add(m_harmSw, 0, wxTOP, FromDIP(5));
    auto* rowPan = new wxBoxSizer(wxHORIZONTAL);
    rowPan->Add(m_panSw, 0, wxALIGN_CENTER_VERTICAL);
    rowPan->Add(m_panText, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    m_panItem = m_switches->Add(rowPan, 0, wxTOP, FromDIP(5));
    auto* stemRow = new wxBoxSizer(wxHORIZONTAL);
    stemRow->Add(m_stemSw, 0, wxALIGN_CENTER_VERTICAL);
    stemRow->Add(m_stemText, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    m_stemItem = m_switches->Add(stemRow, 0, wxTOP, FromDIP(5));
    m_gaps[3] = g2->Add(m_switches, 0, 0, 0);
    // group 3: listen and view
    auto* g3 = new wxBoxSizer(wxVERTICAL);
    g3->Add(heading("LISTEN AND VIEW"), 0, wxBOTTOM, FromDIP(3));
    // one row (the listening checks and the picture, then on / off and the view), two rows in a short window
    auto* chips = new wxBoxSizer(wxHORIZONTAL);
    m_chipRow = chips;
    auto* rowA = new wxBoxSizer(wxHORIZONTAL);
    rowA->Add(m_removedBtn, 0, wxALIGN_CENTER_VERTICAL);
    rowA->Add(m_louderBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    rowA->Add(m_bigBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    auto* rowB = new wxBoxSizer(wxHORIZONTAL);
    rowB->Add(m_onSw, 0, wxALIGN_CENTER_VERTICAL);
    rowB->Add(m_viewSeg, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
    chips->Add(rowA, 0, wxALIGN_CENTER_VERTICAL);
    m_rowBItem = chips->Add(rowB, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    g3->Add(chips, 0, 0, 0);
    // two columns (shape the box | sound), listen and view under both; one column in a short window, where the open Refine
    // group takes the waveform's place (the map keeps its width)
    auto* two = new wxBoxSizer(wxHORIZONTAL);
    m_refineTwo = two;
    two->Add(g1, 0, 0);
    m_g2Item = two->Add(g2, 0, wxLEFT, FromDIP(18));
    auto* refine = new wxBoxSizer(wxVERTICAL);
    refine->Add(two, 0, 0);
    refine->Add(g3, 0, wxTOP, FromDIP(6));
    m_g3 = g3;
    m_refineSizer = refine;

    // the header: the title, Refine (open / closed), close
    head->Insert(1, m_refineBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(16));
    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(head, 0, wxEXPAND);
    top->Add(sub, 0, wxTOP, FromDIP(2));
    m_guideItem = top->Add(m_guideCardW, 0, wxEXPAND | wxTOP, FromDIP(6));
    auto* cs = new wxBoxSizer(wxVERTICAL);
    m_chipRowItem = cs->Add(top, 0, wxEXPAND);
    m_refineItem = cs->Add(refine, 0, wxTOP, FromDIP(8));
    cs->AddStretchSpacer();
    col->SetSizer(cs);
    m_col = col;
    m_colSizer = cs;

    auto* left = new wxBoxSizer(wxVERTICAL);
    m_mapItem = left->Add(m_map, 1, wxEXPAND);
    m_specItem = left->Add(m_spec, 1, wxEXPAND);
    m_panViewItem = left->Add(m_pan, 0, wxEXPAND | wxTOP, FromDIP(4));
    m_leftSizer = left;
    auto* s = new wxBoxSizer(wxHORIZONTAL);
    m_leftItem = s->Add(left, 1, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(8));
    s->AddSpacer(FromDIP(16));
    m_colItem = s->Add(col, 0, wxEXPAND | wxTOP | wxBOTTOM | wxRIGHT, FromDIP(12));
    SetSizer(s);
    m_mainSizer = s;
    m_guideCardW->setMinTextWidth(FromDIP(400));

    m_onSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) {
        // iteration 4: switched off by the player while the map guides: box 1 is not put on for them afterwards
        if (e.GetInt() == 0 && m_guide) m_guideTried = true;
        setOn(e.GetInt() != 0);
        if (m_guideCardW) m_guideCardW->sync();
    });
    m_close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onClose) onClose(); });
    m_amount->Bind(wxEVT_SLIDER, [this](wxCommandEvent& e) {
        Params p = m_p;
        p.amountDb = e.GetInt();
        p.mute = false;
        setParams(p);
    });
    m_mute->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Params p = m_p; p.mute = !p.mute; setParams(p); });
    m_removedBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setRemoved(!m_p.removed); });
    m_louderBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setLouder(!m_louder); });
    m_bigBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setBigMap(!m_bigMap); });
    // a new song: no box chosen for it yet, the map shows its guidance again
    AppContext::Get().addTrackListener([this](const AudioDataPtr&, const std::string&) { setGuiding(true); });
    m_viewSeg->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent& e) { setView(e.GetInt() == 1 ? View::Spectrum : View::Map); });
    m_panSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { Params p = m_p; p.panOn = e.GetInt() != 0; setParams(p); });
    m_fullerSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { Params p = m_p; p.fuller = e.GetInt() != 0; setParams(p); });
    m_harmSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { Params p = m_p; p.harmonics = e.GetInt() != 0; setParams(p); });
    m_lineBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { leadLineRange(); });
    m_playedBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { playedNotes(); });
    m_snapSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { setSnap(e.GetInt() != 0); });
    m_fitBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        if (m_finder.running() && !m_finder.prefetching()) { m_finder.stop(); return; }
        fitToSolo();
    });
    m_stemSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) {
        // round 10: the guitar from its stem (the stem's share of each bin) on or off; off ends the stem guidance (the map
        // becomes the mix's again)
        Params p = m_p;
        p.stemMask = e.GetInt() != 0;
        p.useStem = false;
        if (p.stemMask) p.on = true;
        if (!p.stemMask && m_guide) { m_guide = false; m_guideOn = false; syncGuideRows(); }
        setParams(p);
        requestMap();
    });

    m_filter->setParams(m_p);
    AppContext::Get().engine().setSourceFilter(m_filter);
    setView(m_view);
    syncRefine();
    syncGuideRows();
    syncControls();
    m_timer.Bind(wxEVT_TIMER, &IsolatePanel::onTimer, this);
    m_timer.Start(33);
}

IsolatePanel::~IsolatePanel()
{
    m_timer.Stop();
    AppContext::Get().engine().setSourceFilter(nullptr);
}

wxTextCtrl* IsolatePanel::lowField() const { return m_low->text(); }
wxTextCtrl* IsolatePanel::highField() const { return m_high->text(); }
void IsolatePanel::commitFields()
{
    if (m_low->dirty()) m_low->commit();
    if (m_high->dirty()) m_high->commit();
}

void IsolatePanel::setParams(const Params& in, bool persist)
{
    Params p = in;
    p.lowHz = std::clamp(p.lowHz, kMinHz, kMaxHz);
    p.highHz = std::clamp(p.highHz, kMinHz, kMaxHz);
    if (p.lowHz > p.highHz) std::swap(p.lowHz, p.highHz);
    p.amountDb = std::clamp(p.amountDb, kMinAmountDb, 0.0);
    p.panLo = std::clamp(p.panLo, -1.0, 1.0);
    p.panHi = std::clamp(p.panHi, -1.0, 1.0);
    if (p.panLo > p.panHi) std::swap(p.panLo, p.panHi);
    // Keep harmonics: the notes the band keeps, from the fit's loop notes (they follow the handles).
    if (!m_fit.notes.empty()) p.harmNotes = KeptNotes(m_fit.notes, p.lowHz, p.highHz);
    {   // iteration 5: a band or region of the player's (or a preset's, a fit's) ends the fresh-load guidance
        const bool pw = p.panOn && (p.panLo > -1.0 || p.panHi < 1.0), ow = m_p.panOn && (m_p.panLo > -1.0 || m_p.panHi < 1.0);
        const bool moved = std::abs(p.lowHz - m_p.lowHz) > 1e-6 || std::abs(p.highHz - m_p.highHz) > 1e-6 || pw != ow ||
                           (pw && (std::abs(p.panLo - m_p.panLo) > 1e-9 || std::abs(p.panHi - m_p.panHi) > 1e-9));
        if (moved && m_guide && !m_guideApplying) {
            m_guide = false;
            m_guideOn = false;
            // round 9: a box drawn from the guidance is measured against box 1 (what the guidance offered); round 10: not in
            // the stem state (a wider box there lets no band back in: the stem keeps it down)
            if (!m_ref.valid && !(m_stemReady && p.stemMask))
                if (const auto m = soloMap(); m && m->done && !m->spots.empty()) {
                    const MapSpot& s1 = m->spots[0];
                    m_ref = StepRef{true, s1.lowHz, s1.highHz, s1.panLo, s1.panHi, s1.gainDb, s1.keepDb, 0};
                    fillEstimates(m_ref);
                }
            if (m_map) m_map->Refresh(false);
            if (!m_liveDrag) syncGuideRows();   // during a map drag: at its end (no re-layout while dragging)
        }
    }
    m_p = p;
    // ... and, after a fit from the mix alone, only where and when its analysis hears the guitar
    m_filter->setHarmShare(m_fit.ok ? m_fit.harmShare : nullptr);
    if (!m_spotListen) m_filter->setParams(p);   // while a spot is heard on its own the filter plays the spot
    if (persist) save();
    if (!m_liveDrag) {   // round 9: the box a later widening is measured against, and the box before this change
        const double pl = m_p.panOn ? m_p.panLo : -1.0, ph = m_p.panOn ? m_p.panHi : 1.0;
        if (guiding() && stemState()) {
            m_last = StepRef{true, m_p.lowHz, m_p.highHz, pl, ph, 0, 0, -1};   // round 10: the whole guitar is what Step back returns to
        } else if (guiding()) {
            m_last = StepRef{};   // the handles' default band under the guidance is no box of the player's
        } else if (!m_last.valid || std::abs(m_last.lowHz - m_p.lowHz) > 1e-6 || std::abs(m_last.highHz - m_p.highHz) > 1e-6 ||
            std::abs(m_last.panLo - pl) > 1e-9 || std::abs(m_last.panHi - ph) > 1e-9) {
            if (m_last.valid) m_prev = m_last;
            m_last = StepRef{true, m_p.lowHz, m_p.highHz, pl, ph, 0, 0, -1};
        }
        settleRef();
    }
    if (IsShownOnScreen()) analyzeNow();   // the stereo histogram follows the band
    syncControls();
    if (m_guideCardW) {   // iteration 4: "Box 1 is on" follows the On switch; round 12: Step back shows when it applies
        m_guideCardW->sync();
        if (!m_liveDrag) fitToContent();
    }
    if (onChanged) onChanged();
}

void IsolatePanel::setLiveDrag(bool on)
{
    // While the region is dragged on the map the text readouts (each change re-lays out the column, ~5 ms)
    // wait for the end of the drag; the map and the filter follow every move.
    m_liveDrag = on;
    if (!on) {
        syncGuideRows();   // round 9: the guidance card gives way once the drag that ended the guidance is over
        syncControls();
        // round 12: the status card may have grown during the drag (Step back): the column re-lays out and the panel is
        // fitted again, so nothing in the open Refine group is cut off
        m_col->Layout();
        Layout();
        fitToContent();
    }
}

void IsolatePanel::setOn(bool on)
{
    if (m_p.on == on) { syncControls(); return; }
    Params p = m_p;
    p.on = on;
    setParams(p, false);
}

bool IsolatePanel::applyPreset(const std::string& id)
{
    const Preset* pr = FindPreset(id);
    if (!pr) return false;
    Params p = m_p;
    p.lowHz = pr->lowHz;
    p.highHz = pr->highHz;
    p.panOn = false;   // a preset is a band: the whole stereo width (its region on the map)
    p.panLo = -1.0;
    p.panHi = 1.0;
    p.on = true;
    setParams(p);
    clearRef();   // round 9: a preset's band is not a box of the player's to step back to
    // Lead guitar solo with a loop or selection: fit the handles to the solo there (the preset's
    // handles are the starting point until the fit is done).
    if (std::string(pr->id) == "lead" && hasLoopOrSelection()) fitToSolo();
    return true;
}

// ---------------------------------------------------------------------------
// Fit to the solo
// ---------------------------------------------------------------------------
bool IsolatePanel::hasLoopOrSelection() const
{
    if (m_rangeB > m_rangeA) return true;
    auto* pp = dynamic_cast<PracticePanel*>(GetParent());
    if (!pp) return false;
    if (pp->waveform() && pp->waveform()->hasSelection() && pp->waveform()->selectionEnd() > pp->waveform()->selectionStart()) return true;
    return pp->loopControls() && pp->loopControls()->hasRegion();
}

bool IsolatePanel::fitRange(int64_t& a, int64_t& b, std::string& what) const
{
    const AudioDataPtr track = AppContext::Get().track();
    if (!track || track->frames() <= 0) return false;
    const int64_t len = track->frames();
    if (m_rangeB > m_rangeA) {
        a = std::clamp<int64_t>(m_rangeA, 0, len);
        b = std::clamp<int64_t>(m_rangeB, 0, len);
        what = "range";
        return b > a;
    }
    auto* pp = dynamic_cast<PracticePanel*>(GetParent());
    WaveformPanel* w = pp ? pp->waveform() : nullptr;
    if (w && w->hasSelection() && w->selectionEnd() > w->selectionStart()) {
        a = w->selectionStart();
        b = w->selectionEnd();
        what = "selection";
        return true;
    }
    if (pp && pp->loopControls() && pp->loopControls()->hasRegion()) {
        a = pp->loopControls()->loopA();
        b = pp->loopControls()->loopB();
        what = "loop";
        return true;
    }
    const int64_t pos = AppContext::Get().engine().position(), half = SecondsToFrames(6.7);
    a = std::max<int64_t>(0, std::min(pos - half, len - 2 * half));
    b = std::min(len, a + 2 * half);
    what = "playhead";
    return b > a;
}

bool IsolatePanel::fitRequest(FitRequest& r)
{
    r = {};
    r.mix = AppContext::Get().track();
    if (!r.mix || !fitRange(r.a, r.b, m_fitWhat)) return false;
    if (m_stemReady && m_stems) {
        if (auto mx = m_stems->mixer())
            for (int i = 0; i < mx->stemCount(); ++i)
                if (mx->name(i) == "guitar" && mx->stem(i)) { r.guitar = mx->stem(i); r.guitarOffset = mx->stemOffset(); }
    }
    r.params = m_p;
    r.allowFinder = m_finderAllowed;
    r.maxPieces = m_maxPieces;
    return true;
}

void IsolatePanel::scheduleFitClick(int ms)
{
    m_clickTimer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { fitToSolo(); });
    m_clickTimer.StartOnce(ms);
}

void IsolatePanel::fitToSolo(bool wait)
{
    FitRequest r;
    if (!fitRequest(r)) return;
    m_clickAt = wxGetLocalTimeMillis().GetValue();
    if (wait) {
        if (m_finder.running()) m_finder.cancel();
        applyFit(m_finder.runBlocking(r));
        return;
    }
    if (m_finder.running() && m_finder.sameRange(r)) {
        // Listening ahead for this range already: take it over (its newest result applies now).
        m_finder.claim();
        FitResult st;
        if (m_finder.pollStep(st)) applyFit(st);
        syncFitText();
        return;
    }
    m_finder.start(r);
    FitResult done;
    if (m_finder.poll(done)) applyFit(done);   // a stem or a cached analysis: instant
    else syncFitText();
}

bool IsolatePanel::listenAheadNow()
{
    if (!m_finderAllowed || m_finder.running() || m_stemReady || !hasLoopOrSelection() || !ListenerAvailable()) return false;
    FitRequest r;
    if (!fitRequest(r) || m_finder.cached(r)) return false;
    m_pfA = r.a;
    m_pfB = r.b;
    m_finder.start(r, true);
    Log("isolate: listening ahead for the guitar in %.2f-%.2f s", FramesToSeconds(r.a), FramesToSeconds(r.b));
    syncFitText();
    return true;
}

void IsolatePanel::maybePrefetch()
{
    // Listen ahead: with the panel open and a loop or selection that has stayed put for 1.5 s, the
    // guitar listener analyzes it in the background, so Fit to the solo is instant when clicked.
    if (!m_prefetchAllowed || !m_finderAllowed || m_finder.running() || m_stemReady || !IsShownOnScreen() || !hasLoopOrSelection()) return;
    FitRequest r;
    if (!fitRequest(r)) return;
    const long long now = wxGetLocalTimeMillis().GetValue();
    if (r.a != m_pfA || r.b != m_pfB) {
        m_pfA = r.a;
        m_pfB = r.b;
        m_pfSince = now;
        if (m_aheadReady) { m_aheadReady = false; syncFitText(); }
        return;
    }
    if (now - m_pfSince < 1500 || m_finder.cached(r) || !ListenerAvailable()) return;
    m_finder.start(r, true);
    Log("isolate: listening ahead for the guitar in %.2f-%.2f s", FramesToSeconds(r.a), FramesToSeconds(r.b));
    syncFitText();
}

bool IsolatePanel::leadLineRange()
{
    double lo = 0, hi = 0;
    if (!LeadLineRange(m_fit.notes, lo, hi)) return false;
    Params p = m_p;
    p.lowHz = lo;
    p.highHz = hi;
    p.on = m_fitKeepsOff ? m_p.on : true;
    setParams(p);
    clearRef();
    return true;
}

bool IsolatePanel::playedNotes()
{
    if (!(m_fit.ok && m_fit.playedLowHz > 0 && m_fit.playedHighHz >= m_fit.playedLowHz)) return false;
    Params p = m_p;
    p.lowHz = m_fit.playedLowHz;
    p.highHz = m_fit.playedHighHz;
    p.on = m_fitKeepsOff ? m_p.on : true;
    setParams(p);
    clearRef();
    return true;
}

void IsolatePanel::applyFit(const FitResult& in)
{
    FitResult r = in;
    if (r.ok && r.spectra) {
        // The analysis may have started with other settings (a prefetch): fit to the current ones.
        const FitResult f = FitFromSpectra(*r.spectra, m_p);
        if (f.ok) {
            r.lowHz = f.lowHz;
            r.highHz = f.highHz;
            r.estGainDb = f.estGainDb;
            r.estKeepDb = f.estKeepDb;
        }
        r.playedLowHz = r.playedHighHz = 0;
        PlayedNotesBand(*r.spectra, r.notes, m_p, r.playedLowHz, r.playedHighHz);
    }
    m_aheadReady = false;
    if (m_clickAt && !r.interim) {
        Log("isolate: Fit to the solo set the handles %.2f s after the click: %s - %s (%s%s)",
            (wxGetLocalTimeMillis().GetValue() - m_clickAt) / 1000.0, FormatHz(r.lowHz).c_str(), FormatHz(r.highHz).c_str(), r.source.c_str(),
            r.seconds == 0 ? ", analysis ready" : "");
        m_clickAt = 0;
    }
    if (r.ok) {
        m_fit = r;
        Params p = m_p;
        p.lowHz = r.lowHz;
        p.highHz = r.highHz;
        // the fit chooses a band for the whole stereo width: its region on the map spans it
        p.panOn = false;
        p.panLo = -1.0;
        p.panHi = 1.0;
        p.on = m_fitKeepsOff ? m_p.on : true;
        setParams(p);
        clearRef();   // round 9: nor a fit's
    } else if (r.detail != "canceled") {
        m_fit = r;
    }
    syncFitText();
    syncControls();
}

wxString IsolatePanel::fitStatus() const
{
    if (m_finder.prefetching())
        return wxString::Format("Listening ahead for the guitar in the loop...  %d%%", int(std::lround(m_finder.progress() * 100)));
    if (m_aheadReady && !m_finder.running()) return "Listened ahead: Fit to the solo is instant for this " + wxString::FromUTF8(m_fitWhat);
    if (m_finder.running())
        return (m_fit.ok && m_fit.interim ? wxString("Handles set; ") : wxString()) + wxString::FromUTF8(m_finder.stage()) +
               wxString::Format("...  %d%%", int(std::lround(m_finder.progress() * 100)));
    if (!m_fit.ok)
        return m_fit.detail.empty() ? wxString("Finds the band where the guitar is strongest") : wxString::FromUTF8("Fit failed: " + m_fit.detail);
    auto mmss = [](int64_t f) {
        const double t = FramesToSeconds(f);
        return wxString::Format("%d:%04.1f", int(t / 60), std::fmod(t, 60.0));
    };
    const wxString where = m_fitWhat == "playhead" ? wxString("the playhead")
                                                   : wxString::FromUTF8(m_fitWhat) + " " + mmss(m_fit.a) + "-" + mmss(m_fit.b);
    if (m_fit.source == "spectrum") return "Fitted to " + where + " (from the mix alone)";
    if (m_fit.source == "guitar stem") return "Fitted to " + where + " (guitar stem)";
    return "Fitted to " + where + wxString::Format(" (listened to %.0f s)", FramesToSeconds(int64_t(m_fit.pieces) * 88064));
}

wxString IsolatePanel::bandText() const { return m_bandText ? m_bandText->GetLabel() : wxString(); }

void IsolatePanel::syncFitText()
{
    if (!m_fitText) return;
    m_fitText->SetLabel(fitStatus());
    // round 12: in Refine, only while a fit runs or after one (the idle hint is the button's tool tip)
    const bool say = m_finder.running() || m_fit.ok || m_aheadReady || !m_fit.detail.empty();
    m_fitText->Show(m_refineOpen && !m_compact && say && !m_fitText->GetLabel().empty());
    m_fitText->setColor(m_finder.running() ? ui::pal::accentHi : m_fit.ok ? ui::pal::text2 : ui::pal::text3);
    m_fitBtn->SetLabel(m_finder.running() && !m_finder.prefetching() ? "Stop the fit" : "Fit the band to the solo");
    m_lineBtn->Enable(!m_fit.notes.empty());
    m_playedBtn->Enable(m_fit.ok && m_fit.playedLowHz > 0);
    m_fitBtn->GetParent()->Layout();
    fitToContent();   // iteration 2: its row may not fit the panel as fitted
}

std::string IsolatePanel::bandSummary() const
{
    const double st = 12.0 * std::log2(m_p.highHz / m_p.lowHz);
    char b[160];
    if (std::abs(st - std::round(st)) < 0.005)
        std::snprintf(b, sizeof b, "Band %s to %s, %.0f semitone%s", NoteWithCents(m_p.lowHz).c_str(), NoteWithCents(m_p.highHz).c_str(),
                      std::round(st), std::round(st) == 1 ? "" : "s");
    else
        std::snprintf(b, sizeof b, "Band %s to %s, %.2f semitones", NoteWithCents(m_p.lowHz).c_str(), NoteWithCents(m_p.highHz).c_str(), st);
    return b;
}

std::string IsolatePanel::notesSummary() const
{
    if (m_fit.notes.empty()) return m_fit.ok ? "No clear notes in the analyzed range" : "Fit to see which of the loop's notes are in the band";
    std::vector<int> in, over;
    NotesInBand(m_fit.notes, m_p.lowHz, m_p.highHz, in, over);
    auto list = [](const std::vector<int>& v, size_t max) {
        std::string s;
        for (size_t i = 0; i < v.size() && i < max; ++i) s += (i ? " " : "") + NoteLabel(v[i]);
        if (v.size() > max) s += " ...";
        return s;
    };
    std::string s;
    if (!in.empty()) s = "Loop notes in the band: " + list(in, 7);
    if (!over.empty()) s += (s.empty() ? "Band on the overtones of " : "; overtones of ") + list(over, in.empty() ? 7 : 4);
    if (s.empty()) s = "None of the loop's notes or their overtones are in the band";
    return s;
}

void IsolatePanel::setSnap(bool on)
{
    m_snap = on;
    if (m_persist)
        if (wxConfigBase* c = wxConfigBase::Get()) c->Write("/isolate/snap", m_snap);
    syncControls();
}

void IsolatePanel::selectHandle(int h)
{
    m_selHandle = h ? 1 : 0;
    m_selEdge = m_selHandle;
    m_spec->Refresh(false);
    m_map->Refresh(false);
}

void IsolatePanel::nudgeHandle(bool high, int steps, int fine)
{
    if (!steps) return;
    Params p = m_p;
    double& v = high ? p.highHz : p.lowHz;
    if (fine) {
        v *= std::exp2(steps * (fine == 2 ? 0.01 : 0.05) / 12.0);
    } else if (m_snap) {
        // to the next note in that direction (an off-grid handle first lands on the nearest note past it)
        const double m = MidiOf(v);
        const double target = steps > 0 ? std::floor(m + 1e-6) + steps : std::ceil(m - 1e-6) + steps;
        v = NoteHz(target);
    } else {
        v *= std::exp2(steps / 12.0);
    }
    v = std::clamp(v, kMinHz, kMaxHz);
    if (p.lowHz > p.highHz) return;   // the handles never cross
    setParams(p);
}

void IsolatePanel::focusSpectrum() { m_spec->SetFocus(); m_spec->Refresh(false); }

void IsolatePanel::moveBand(int semitones)
{
    Params p = m_p;
    const double r = std::exp2(semitones / 12.0);
    p.lowHz *= r;
    p.highHz *= r;
    if (m_snap) {
        p.lowHz = SnapToNote(p.lowHz);
        p.highHz = SnapToNote(p.highHz);
    }
    if (p.lowHz < kMinHz || p.highHz > kMaxHz) return;
    setParams(p);
}

bool IsolatePanel::sendSpectrumKey(int k, bool shift, bool ctrl)
{
    const bool left = k == WXK_LEFT || k == WXK_NUMPAD_LEFT, right = k == WXK_RIGHT || k == WXK_NUMPAD_RIGHT;
    const bool up = k == WXK_UP || k == WXK_NUMPAD_UP, down = k == WXK_DOWN || k == WXK_NUMPAD_DOWN;
    if (left || right) {
        if (ctrl && !shift) return false;   // Ctrl+arrows stay the loop's keys
        nudgeHandle(m_selHandle == 1, right ? 1 : -1, shift ? (ctrl ? 2 : 1) : 0);
        return true;
    }
    if (up || down) {
        if (ctrl) return false;
        moveBand(up ? 1 : -1);
        return true;
    }
    if (k == WXK_TAB && !ctrl && !shift) {   // Tab: the other handle
        selectHandle(1 - m_selHandle);
        return true;
    }
    return false;
}

std::string IsolatePanel::matchingPreset() const
{
    for (const auto& pr : Presets())
        if (std::abs(std::log2(pr.lowHz / m_p.lowHz)) < 0.005 && std::abs(std::log2(pr.highHz / m_p.highHz)) < 0.005) return pr.id;
    return "";
}

void IsolatePanel::setCompact(bool compact)
{
    // Always re-applied (no early return): a recursive Show() of the Practice content shows the
    // captions compact mode hides.
    m_compact = compact;
    applyWide(false);   // iteration 6: every row back first; the Bigger map layout again at the end
    // Short windows (1280x720): the waveform above keeps its lanes. Round 12: the card's shorter form, tighter gaps, and in
    // Refine no stereo / stem notes and no band / notes lines (the map's edge tags say the band).
    m_sub->Show(!compact && m_view == View::Spectrum);   // iteration 5: the map says what it does itself
    m_panText->Show(!compact && m_refineOpen);
    m_stemText->Show(!compact && m_refineOpen && m_stemReady);
    m_leftItem->SetBorder(FromDIP(compact ? 6 : 8));
    m_colItem->SetBorder(FromDIP(compact ? 8 : 12));
    // round 12: the map as tall as round 11 made it (its controls made the panel that tall; with Refine closed the card alone
    // would leave a 150 px plot at 1600x900, its border rows taking more of the drag)
    m_map->SetMinSize(wxSize(-1, compact ? -1 : FromDIP(330)));
    m_spec->SetMinSize(wxSize(FromDIP(420), FromDIP(compact ? 110 : 150)));
    m_pan->SetMinSize(wxSize(FromDIP(420), FromDIP(compact ? 48 : 64)));
    if (m_bigMap && m_view == View::Map) applyWide(true);
    syncRefine();
    syncGuideRows();
    syncSeparation();
    syncControls();
    m_col->Layout();
    Layout();
}

// Iteration 6: "Bigger map" also makes the map wider. The verifier of iteration 5 found it only taller (684 x 275 ->
// 684 x 570 px at 1600x900): the control column kept its width beside it. Now the map takes the panel's whole width and
// the controls collapse to one row under it (the header: On, Map / Spectrum, close; and the chips: Hear removed, Louder
// here, Bigger map to go back); the other controls come back with the normal layout.
void IsolatePanel::applyWide(bool wide)
{
    if (!m_mainSizer || !m_colSizer) return;
    if (wide == m_wide && m_mainSizer->GetOrientation() == (wide ? wxVERTICAL : wxHORIZONTAL)) return;
    m_wide = wide;
    // round 12: the Bigger map puts the map over the whole panel; the column goes under it as one row: the header, the status
    // card and Refine, and the open Refine group beside them
    m_mainSizer->SetOrientation(wide ? wxVERTICAL : wxHORIZONTAL);
    m_colSizer->SetOrientation(wide ? wxHORIZONTAL : wxVERTICAL);
    if (m_refineItem) {
        m_refineItem->SetFlag(wide ? wxLEFT : wxTOP);
        m_refineItem->SetBorder(FromDIP(wide ? 18 : 8));
    }
    if (m_guideCardW) m_guideCardW->setMinTextWidth(FromDIP(400));   // round 12: the card keeps its width (the line "A clean guitar needs the stems" whole)
    m_leftItem->SetFlag(wide ? wxEXPAND | wxTOP | wxLEFT | wxRIGHT : wxEXPAND | wxTOP | wxBOTTOM);
    m_colItem->SetFlag(wide ? wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM : wxEXPAND | wxTOP | wxBOTTOM | wxRIGHT);
}

void IsolatePanel::syncControls()
{
    m_onSw->SetValue(m_p.on);
    m_low->show();
    m_high->show();
    m_amount->SetValue(int(std::lround(m_p.amountDb)));
    m_amountText->SetLabel(m_p.mute ? wxString("muted") : wxString::Format("%+.0f dB", m_p.amountDb));
    m_mute->setChecked(m_p.mute);
    m_panSw->SetValue(m_p.panOn);
    m_fullerSw->SetValue(m_p.fuller);
    m_harmSw->SetValue(m_p.harmonics);
    m_lineBtn->Enable(!m_fit.notes.empty());
    m_playedBtn->Enable(m_fit.ok && m_fit.playedLowHz > 0);
    m_snapSw->SetValue(m_snap);
    if (!m_liveDrag) {
        m_bandText->SetLabel(wxString::FromUTF8(bandSummary()));
        m_notesText->SetLabel(wxString::FromUTF8(notesSummary()));
        m_panText->SetLabel(m_p.panOn ? wxString::FromUTF8(FormatPan(m_p.panLo) + " to " + FormatPan(m_p.panHi)) : wxString());
    }
    m_stemSw->SetValue(m_p.stemMask && m_stemReady);
    syncSeparation();
    const std::string match = matchingPreset();
    // round 9: not while the map guides (the handles' default band is not drawn then; it matched Lead guitar solo, and the lit
    // chip read as the app's choice)
    for (size_t i = 0; i < m_presets.size(); ++i) m_presets[i]->setChecked(!guiding() && match == Presets()[i].id);
    m_removedBtn->setChecked(m_p.removed);
    m_spec->Refresh(false);
    m_pan->Refresh(false);
    m_map->Refresh(false);
}

void IsolatePanel::save() const
{
    if (!m_persist) return;
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return;
    c->Write("/isolate/low", m_p.lowHz);
    c->Write("/isolate/high", m_p.highHz);
    c->Write("/isolate/amount", m_p.amountDb);
    c->Write("/isolate/mute", m_p.mute);
    c->Write("/isolate/panOn", m_p.panOn);
    c->Write("/isolate/panLo", m_p.panLo);
    c->Write("/isolate/panHi", m_p.panHi);
    c->Write("/isolate/useStem", m_p.useStem);
    c->Write("/isolate/fuller", m_p.fuller);
    c->Write("/isolate/harmonics", m_p.harmonics);
    c->Write("/isolate/snap", m_snap);
}

void IsolatePanel::load()
{
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return;
    Params p;   // defaults: the "Lead guitar solo" handles, -40 dB, no stereo window
    c->Read("/isolate/low", &p.lowHz, p.lowHz);
    c->Read("/isolate/high", &p.highHz, p.highHz);
    c->Read("/isolate/amount", &p.amountDb, p.amountDb);
    c->Read("/isolate/mute", &p.mute, p.mute);
    c->Read("/isolate/panOn", &p.panOn, p.panOn);
    c->Read("/isolate/panLo", &p.panLo, p.panLo);
    c->Read("/isolate/panHi", &p.panHi, p.panHi);
    c->Read("/isolate/useStem", &p.useStem, p.useStem);
    c->Read("/isolate/fuller", &p.fuller, p.fuller);
    c->Read("/isolate/harmonics", &p.harmonics, p.harmonics);
    c->Read("/isolate/snap", &m_snap, m_snap);
    c->Read("/isolate/refine", &m_refineOpen, false);   // round 12: the Refine group, collapsed on a fresh install
    long view = 0;
    c->Read("/isolate/view", &view, 0L);
    m_view = view == 1 ? View::Spectrum : View::Map;
    p.on = false;   // Isolate always starts off
    m_p = p;
}

void IsolatePanel::useDefaults()
{
    m_persist = false;
    m_prefetchAllowed = false;   // scripted runs: no background listening unless asked (--isolate-prefetch on)
    m_snap = true;
    setView(View::Map);
    Params p;
    p.on = m_p.on;
    setParams(p, false);
    m_bigMap = false;
    setGuiding(true);   // a fresh install: no box chosen yet
}

void IsolatePanel::setGuiding(bool on)
{
    m_guide = on;
    m_guideOn = false;
    if (on) {
        clearRef();   // a new song / a fresh map: nothing to step back to
        m_guideTried = false;   // iteration 4: box 1 is put on again once this song's map has one
        m_guideAutoApplied = false;
    }
    syncGuideRows();
    if (m_guideCardW) m_guideCardW->sync();
    syncControls();   // the presets' lit chip follows the guidance
}

// ---------------------------------------------------------------------------
// Round 9 ("iso-guided"): the guidance card, and the warning when a box is widened past the point where it lets the
// band back in, with one step back.
// ---------------------------------------------------------------------------
namespace {
// Iteration 2: the warning's score. Iteration 1 warned when the readout's estimate fell 2.5 dB below the box before each
// step; on the 13 eval excerpts that missed 3 of the 12 high-edge widenings that cost at least 3 dB of true isolation and
// 9 of 16 by other gestures, warned 8 of 40 that did not, and a widening a semitone at a time escaped it (the box before
// crept along). Now the box is measured against an anchor (StepRef) and the score adds the drop by the UNsharpened learned
// share (where the sharpened readout and the plain share disagree the trees are unsure, and the plain share was the better
// witness of the band coming back) to the readout's drop, the readout capped at kWarnCapDb (above it the readout is a
// ratio of small numbers: a +28 dB box widened a semitone read 5 dB lower while it truly isolated more). Chosen on box 1
// of every excerpt widened 1 to 24 semitones by either edge or both, and its stereo window widened 0.04 to 1.0 (1452
// widenings, the static-mask model of the true stems): at 3.5 it warned 95 % of those that cost at least 3 dB of true
// isolation and 3 % of those that cost less than 1 dB; through the app with the true stems (../eval/results/guided_eval.md,
// 152 widenings of box 1 by every gesture) 3.5 warned 25 of 32 that cost at least 3 dB and 3.0 warns 29 of 32, with the
// same 8 of 78 that cost less than 1 dB (23 of 120 that cost less than 3 dB, against 21): 3.0. With the guitar stem (no
// plain share) the readout alone, at kWarnDropStemDb.
constexpr double kWarnCapDb = 12.0;
constexpr double kWarnPlainW = 1.5;
// Iteration 3: kWarnScoreDb 3.0 -> 3.5, and a second witness: the wider box takes kWarnShareDb more of the mix (dB) than
// of the guitar by the plain share (its guitar share of the box falls). Chosen on the i2 verifier's sweeps of box 1 (13
// excerpts, high edge / low edge / both edges 1-12 semitones, stereo edge; the true drop through the app's mask; 564
// widenings; study scripts in riffrider-judge/r9/iso-guided/i3/reports/builder-scripts): iteration 2's rule warned 86 of
// the 95 that cost at least 3 dB, 19 of the 330 that cost less than 1 dB, and came late in 3 of the 13 sweeps that reach
// a 3 dB loss; this one 91 of 95, 20 of 330, late in 2 (Take On The Seas by the high edge and both edges: the estimates
// read the added band as guitar there). Fitted on these excerpts; nothing better was found with the map's estimates (a
// warning on time in every sweep warned 46 of the 330).
constexpr double kWarnScoreDb = 3.5;
// kWarnShareDb (0.46 dB): IsolatePanel.h
constexpr double kWarnDropStemDb = 2.5;
constexpr double kWarnMinRefDb = 3.0;      // nothing to warn about when the anchor isolated less than this
constexpr double kCover = 0.8;             // "widens it": the region covers at least this much of the anchor (band and stereo)
double PanW(const IsolatePanel::StepRef& r) { return r.panHi - r.panLo; }
double Octs(double lo, double hi) { return std::log2(std::max(hi, lo * 1.0000001) / lo); }
// how much of b (its band in octaves, its stereo window) lies inside a, 0..1 each
double CoverBand(const IsolatePanel::StepRef& a, const IsolatePanel::StepRef& b)
{
    const double ov = Octs(std::max(a.lowHz, b.lowHz), std::max(std::min(a.highHz, b.highHz), std::max(a.lowHz, b.lowHz)));
    return ov / std::max(1e-9, Octs(b.lowHz, b.highHz));
}
double CoverPan(const IsolatePanel::StepRef& a, const IsolatePanel::StepRef& b)
{
    const double ov = std::max(0.0, std::min(a.panHi, b.panHi) - std::max(a.panLo, b.panLo));
    return ov / std::max(1e-9, PanW(b));
}
bool Wider(const IsolatePanel::StepRef& now, const IsolatePanel::StepRef& r)
{
    return 12.0 * Octs(now.lowHz, now.highHz) > 12.0 * Octs(r.lowHz, r.highHz) + 0.5 || PanW(now) > PanW(r) + 0.039;
}
// the region widens the anchor: wider, and over most of it (a box drawn elsewhere, or moved away, is a new box)
bool Widens(const IsolatePanel::StepRef& now, const IsolatePanel::StepRef& r)
{
    return Wider(now, r) && CoverBand(now, r) >= kCover && CoverPan(now, r) >= kCover;
}
// the region lies within the anchor (narrowed, or the anchor itself): the anchor stays
bool Within(const IsolatePanel::StepRef& now, const IsolatePanel::StepRef& r)
{
    return CoverBand(r, now) >= 0.999 && CoverPan(r, now) >= 0.999;
}
} // namespace

wxWindow* IsolatePanel::guideCard() const { return m_guideCardW; }
ui::Button* IsolatePanel::guideUseButton() const { return nullptr; }   // round 10: the card has no Use / Keep box 1 button
std::vector<wxString> IsolatePanel::guideLines() const { return m_guideCardW && m_guideCardW->IsShownOnScreen() ? m_guideCardW->shownLines() : std::vector<wxString>{}; }

bool IsolatePanel::guideInfo(GuideInfo& g) const
{
    g = GuideInfo{};
    const auto m = soloMap();
    if (!m || !m->done || m->spots.empty()) return false;
    g.spot = m->spots[0];
    // the same box an octave wider (half an octave each side), the stereo window kept: what widening it for tone costs
    const double lo = std::max(kMapLoHz, g.spot.lowHz * std::exp2(-0.5)), hi = std::min(kMapHiHz, g.spot.highHz * std::exp2(0.5));
    double wg = 0, wk = 0;
    if (EstimateRegionGain(*m, lo, hi, g.spot.panLo, g.spot.panHi, wg, &wk)) {
        g.widerGainDb = wg;
        g.widerKeepDb = wk;
        g.hasWider = wg <= g.spot.gainDb - 2.0;
    }
    return true;
}

bool IsolatePanel::useGuideBox()
{
    if (stemState() && m_guide) {   // round 10: keep the whole guitar from its stem (the guidance ends)
        m_guide = false;
        m_guideOn = false;
        syncGuideRows();
        syncControls();
        return true;
    }
    if (!applySpot(0)) return false;
    if (m_map) m_map->SetFocus();   // the map's keys (edges, 1 2 3, Backspace) work from here
    return true;
}

void IsolatePanel::maybeGuideBox()
{
    // Iteration 4 ("ready to hear"): the i3 verifier found Isolate off on every fresh load, box 1 heard only after a click,
    // and box 1 drawn as one of several outlines. Now the finished map's box 1 becomes the region and Isolate is on as
    // soon as the map has it; the map keeps its guidance look (the lit spots, "start here": the same picture), the card
    // says "Box 1 is on". Never while the player switched Isolate off during the guidance, a scripted run keeps it off
    // (--isolate-off, the panel closed) or asked to wait (--isolate-guide-auto off).
    if (!m_guide || m_guideOn || m_guideTried || !m_guideAuto || m_fitKeepsOff || m_spotListen || m_liveDrag) return;
    if (m_view != View::Map || !IsShownOnScreen()) return;
    if (stemsPending()) return;   // round 10: the song's stems may be on their way (a cache hit): wait for them
    const auto m = soloMap();
    if (m_stemReady && (!m || !m->done || !m->stemView)) return;   // round 10: the stem view first
    if (m_stemReady) {
        // Round 10 ("iso-stem"): with the stems the guidance puts the WHOLE guitar on from its stem (the stem's share of every
        // bin, the rest at the Rest level): +13.5 dB guitar over the rest keeping -1.9 dB on the 13 eval excerpts, against
        // box 1 from the mix at about +11.8 / -8.7. The map shows the guitar stem (round 11: no numbered spots); a box narrows it.
        m_guideTried = true;
        Params p = m_p;
        p.lowHz = kMinHz;
        p.highHz = kMaxHz;
        p.panOn = false;
        p.panLo = -1.0;
        p.panHi = 1.0;
        p.stemMask = true;
        p.useStem = false;
        p.on = true;
        m_guideApplying = true;
        setParams(p, false);
        m_guideApplying = false;
        m_guideOn = true;
        m_guideAutoApplied = true;
        Log("isolate: the whole guitar is on from its stem, the map still guides");
        if (m_guideCardW) m_guideCardW->sync();
        if (m_map) m_map->Refresh(false);
        syncControls();
        return;
    }
    if (!m || !m->done || m->spots.empty()) return;
    m_guideTried = true;
    const MapSpot& s = m->spots[0];
    Params p = m_p;
    p.lowHz = std::min(s.lowHz, s.highHz);
    p.highHz = std::max(s.lowHz, s.highHz);
    p.panLo = std::clamp(std::min(s.panLo, s.panHi), -1.0, 1.0);
    p.panHi = std::clamp(std::max(s.panLo, s.panHi), -1.0, 1.0);
    p.panOn = !(p.panLo <= -1.0 && p.panHi >= 1.0);
    if (!p.panOn) { p.panLo = -1.0; p.panHi = 1.0; }
    p.on = true;
    m_guideApplying = true;
    setParams(p, false);   // a suggestion: the player's saved band is not overwritten until they keep a box
    m_guideApplying = false;
    m_guideOn = true;
    m_guideAutoApplied = true;
    Log("isolate: box 1 is on (%s - %s, stereo %s to %s), the map still guides", FormatHz(p.lowHz).c_str(), FormatHz(p.highHz).c_str(),
        FormatPan(p.panOn ? p.panLo : -1.0).c_str(), FormatPan(p.panOn ? p.panHi : 1.0).c_str());
    if (m_guideCardW) m_guideCardW->sync();
    if (m_map) m_map->Refresh(false);
    syncControls();
}

void IsolatePanel::syncGuideRows()
{
    if (!m_guideItem || !m_guideCardW) return;
    // round 12: the status card is always shown (the rows it stood in for while guiding are in Refine)
    bool changed = false;
    if (!m_guideItem->IsShown()) { m_guideItem->Show(true); changed = true; }
    const wxSize before = m_guideCardW->GetBestSize();
    m_guideCardW->setCompact(m_compact);
    m_guideCardW->sync();
    if (m_guideCardW->GetBestSize() != before) changed = true;
    syncSeparation();
    if (changed && !m_liveDrag) {
        m_col->Layout();
        Layout();
    }
    fitToContent();   // round 12: also when the card grew earlier (a drag, the separation's progress)
}

void IsolatePanel::fitToContent()
{
    // Iteration 2: rows that appear after the panel was fitted (the guidance giving way to the presets and Hz rows, a fit's
    // status line, the Spectrum view's subtitle) made the column taller than the panel, and its last row (Use the guitar
    // stem) was cut off at 1600x900. The Practice column fits the panel again (fitIsolate) when it no longer holds them.
    if (m_fitting || !onLayoutWanted || !IsShown() || m_liveDrag) return;
    InvalidateBestSize();
    if (GetBestSize().y <= GetSize().y) return;
    m_fitting = true;
    onLayoutWanted();
    m_fitting = false;
}

void IsolatePanel::fillEstimates(StepRef& r) const
{
    const auto m = soloMap();
    r.gainDb = r.keepDb = r.plainDb = r.plainKeepDb = r.mixDb = 0;
    r.hasPlain = false;
    if (!m) return;
    double g = 0, k = 0, p = 0;
    if (EstimateRegionGain(*m, r.lowHz, r.highHz, r.panLo, r.panHi, g, &k)) { r.gainDb = g; r.keepDb = k; }
    double pk = 0, mx = 0;
    if (EstimateRegionGainPlain(*m, r.lowHz, r.highHz, r.panLo, r.panHi, p, &pk, &mx)) { r.plainDb = p; r.plainKeepDb = pk; r.mixDb = mx; r.hasPlain = true; }
}

IsolatePanel::StepRef IsolatePanel::boxNow() const
{
    StepRef r{true, m_p.lowHz, m_p.highHz, m_p.panOn ? m_p.panLo : -1.0, m_p.panOn ? m_p.panHi : 1.0, 0, 0, -1};
    fillEstimates(r);
    return r;
}

bool IsolatePanel::widenWarning(double* nowGainDb, double* nowKeepDb, double* score, double* threshold, double* shareScore) const
{
    if (score) *score = 0;
    if (shareScore) *shareScore = 0;
    if (threshold) *threshold = 0;
    if (!m_ref.valid || guiding() || m_spotListen || stemState()) return false;   // round 10: the stem keeps the band down
    const auto m = soloMap();
    if (!m) return false;
    const StepRef now = boxNow();
    double g = 0, k = 0;
    if (!EstimateRegionGain(*m, now.lowHz, now.highHz, now.panLo, now.panHi, g, &k)) return false;
    if (nowGainDb) *nowGainDb = g;
    if (nowKeepDb) *nowKeepDb = k;
    const bool plain = m_ref.hasPlain && now.hasPlain;
    const double s = plain ? std::min(m_ref.gainDb, kWarnCapDb) - std::min(g, kWarnCapDb) + kWarnPlainW * (m_ref.plainDb - now.plainDb)
                           : m_ref.gainDb - g;
    const double t = plain ? kWarnScoreDb : kWarnDropStemDb;
    // iteration 3: the second witness, how much more of the mix the wider box takes than of the guitar (plain share)
    const double sh = plain ? (now.mixDb - m_ref.mixDb) - (now.plainKeepDb - m_ref.plainKeepDb) : 0.0;
    if (score) *score = s;
    if (threshold) *threshold = t;
    if (shareScore) *shareScore = sh;
    if (!Widens(now, m_ref) || m_ref.gainDb < kWarnMinRefDb) return false;
    return s >= t || (plain && sh >= kWarnShareDb);
}

void IsolatePanel::settleRef()
{
    // the anchor: kept while the region widens it or lies within it; anything else (a box drawn or moved elsewhere)
    // becomes the new anchor
    if (guiding() || m_spotListen || stemState()) return;
    const auto m = soloMap();
    if (!m || !m->done) return;
    const StepRef now = boxNow();
    if (m_ref.valid && (Widens(now, m_ref) || Within(now, m_ref))) return;
    m_ref = now;
}

bool IsolatePanel::stepBack()
{
    // with the warning, or (iteration 2) while the region widens the anchor at all: the anchor (box 1 after any widening
    // of it, warned or not); else the box before the last change (one step back)
    // round 10: in the stem state one step back (the first box narrowed from the whole guitar steps back to it)
    StepRef r = !stemState() && (widenWarning() || !m_prev.valid || (m_ref.valid && Widens(boxNow(), m_ref))) ? m_ref : m_prev;
    if (!r.valid) return false;
    fillEstimates(r);
    setRegion(r.lowHz, r.highHz, r.panLo, r.panHi);
    Log("isolate: step back to %s - %s, stereo %s to %s (estimated %+.1f dB, keeps %.1f dB)", FormatHz(r.lowHz).c_str(), FormatHz(r.highHz).c_str(),
        FormatPan(r.panLo).c_str(), FormatPan(r.panHi).c_str(), r.gainDb, r.keepDb);
    if (m_map) m_map->Refresh(false);
    return true;
}

void IsolatePanel::refreshRefEstimate()
{
    // a new or finished map: the anchor keeps its edges, its estimate is the new map's
    if (!m_ref.valid) return;
    const auto m = soloMap();
    if (!m || !m->done) return;
    double g = 0, k = 0;
    if (EstimateRegionGain(*m, m_ref.lowHz, m_ref.highHz, m_ref.panLo, m_ref.panHi, g, &k)) fillEstimates(m_ref);
    else clearRef();
}

void IsolatePanel::keepWider()
{
    if (!soloMap()) return;
    m_ref = boxNow();
    if (m_map) m_map->Refresh(false);
}

void IsolatePanel::setBigMap(bool on)
{
    // round 12: in a short window the Bigger map and the open Refine group do not fit side by side: the Bigger map closes
    // Refine (its button is then in the header's Refine group again; the map keeps the room)
    if (on && m_refineOpen && GetParent() && GetParent()->GetClientSize().y < GetParent()->FromDIP(640)) {
        m_refineOpen = false;
        syncRefine();
    }
    m_bigMap = on;
    if (m_bigBtn) m_bigBtn->setChecked(on);
    if (onLayoutWanted) onLayoutWanted();
    if (m_map) m_map->Refresh(false);
}

void IsolatePanel::setIgnoreStems(bool ignore)
{
    if (ignore == m_ignoreStems) return;
    m_ignoreStems = ignore;
    refreshStems();
    if (!m_stemReady && m_p.stemMask) {   // the mix-only guidance from the start, as on a song without stems
        Params p = m_p;
        p.stemMask = false;
        setParams(p, false);
        setGuiding(true);
    }
    requestMap();
}

void IsolatePanel::refreshStems()
{
    AudioDataPtr guitar;
    int64_t offset = 0;
    if (m_stems && m_stems->guitarReady() && !m_stems->stemsStale() && !m_ignoreStems) {
        if (auto mx = m_stems->mixer()) {
            for (int i = 0; i < mx->stemCount(); ++i)
                if (mx->name(i) == "guitar" && mx->stem(i)) { guitar = mx->stem(i); offset = mx->stemOffset(); }
        }
    }
    const bool ready = bool(guitar);
    const void* track = AppContext::Get().track().get();
    if (guitar.get() != m_stemPtr || ready != m_stemReady) {
        const bool arrived = ready && !m_stemReady;
        const bool sameSong = track == m_stemTrack;
        m_stemPtr = guitar.get();
        m_filter->setGuitarStem(guitar, offset);
        m_stemReady = ready;
        if (arrived) {
            // Round 10: the stems arrived (a cache hit on loading, or a separation of this song finished): the guidance
            // starts over with the guitar from its stem, without reloading the song (the loop, speed and view stay).
            if (sameSong && m_sawNoStems) {
                m_stemSwitched = true;
                m_stemSwitchSec = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
                Log("isolate: the stems are ready: switching to the guitar from its stem (the loop kept)");
            }
            setGuiding(true);
            requestMap();
        } else if (!ready && m_p.stemMask && !m_guide) {
            // the stems went away (another song, an edit): the guitar plays from the mix again
            Params p = m_p;
            p.stemMask = false;
            setParams(p, false);
        }
        syncControls();
    }
    if (track != m_stemTrack) { m_stemTrack = track; m_sawNoStems = false; m_stemSwitched = false; m_stemSwitchSec = 0; }
    if (m_stems && !ready && (m_stems->phase() == StemsPanel::Phase::NotSeparated || m_stems->phase() == StemsPanel::Phase::Separating ||
                              m_stems->phase() == StemsPanel::Phase::Failed))
        m_sawNoStems = true;
}

void IsolatePanel::analyzeNow()
{
    auto& app = AppContext::Get();
    const AudioDataPtr track = app.track();
    if (!track || track->frames() <= 0) { m_live.valid = false; return; }
    const int64_t pos = app.engine().position();
    m_live.pos = pos;
    const bool moving = pos != m_lastPos;
    m_lastPos = pos;
    const int N = LiveSpectrum::kN;
    const int64_t len = track->frames();
    const float* s = track->samples.data();
    // Playing: one frame per tick (the falloff below smooths it). Parked: the average of 7 frames
    // over +-70 ms around the playhead, so a still picture reads like the running display.
    const int nf = moving && m_live.valid ? 1 : 7;
    std::vector<double> pl(size_t(LiveSpectrum::kBins), 0.0), pr(pl.size(), 0.0);
    for (int f = 0; f < nf; ++f) {
        const int64_t start = pos - N / 2 + int64_t(f - nf / 2) * (N / 4);
        for (int j = 0; j < N; ++j) {
            const int64_t p = start + j;
            float l = 0, r = 0;
            if (p >= 0 && p < len) { l = s[2 * p]; r = s[2 * p + 1]; }
            m_fftBuf[size_t(j)] = {m_win[size_t(j)] * l, m_win[size_t(j)] * r};
        }
        m_fft->forward(m_fftBuf.data());
        for (int b = 0; b < LiveSpectrum::kBins; ++b) {
            const std::complex<float> zb = m_fftBuf[size_t(b)], zm = std::conj(m_fftBuf[size_t((N - b) % N)]);
            pl[size_t(b)] += std::norm(0.5f * (zb + zm)) / nf;
            pr[size_t(b)] += std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm)) / nf;
        }
    }
    const double norm = 4.0 / N;
    const double sr = track->sampleRate > 0 ? track->sampleRate : kEngineSampleRate;
    m_live.sampleRate = sr;
    std::vector<float> hist(size_t(kPanBins), 0.f);
    for (int b = 0; b < LiveSpectrum::kBins; ++b) {
        const double al = std::sqrt(pl[size_t(b)]), ar = std::sqrt(pr[size_t(b)]);
        const double amp = std::sqrt(0.5 * (al * al + ar * ar)) * norm;
        const float db = float(20.0 * std::log10(std::max(1e-9, amp)));
        m_live.rawDb[size_t(b)] = db;
        // peak-hold style falloff while playing (a steady, readable display); exact when parked
        m_live.db[size_t(b)] = moving && m_live.valid ? std::max(db, m_live.db[size_t(b)] - 2.0f) : db;
        const double pan = (al + ar) > 1e-12 ? (ar - al) / (ar + al) : 0.0;
        m_live.pan[size_t(b)] = float(pan);
        const double w = BandWeight(b * sr / N, m_p.lowHz, m_p.highHz, m_p.edgeOct);
        const int hb = std::clamp(int((pan + 1.0) / 2.0 * kPanBins), 0, kPanBins - 1);
        hist[size_t(hb)] += float(w * w * (al * al + ar * ar));
    }
    // display: square-root compressed, normalized to the tallest bar, smoothed
    float mx = 0;
    for (float& h : hist) { h = std::sqrt(h); mx = std::max(mx, h); }
    for (int i = 0; i < kPanBins; ++i) {
        const float v = mx > 0 ? hist[size_t(i)] / mx : 0.f;
        m_live.panHist[size_t(i)] = m_live.valid && moving ? 0.65f * m_live.panHist[size_t(i)] + 0.35f * v : v;
    }
    m_live.valid = true;
}

void IsolatePanel::tick()
{
    refreshStems();
    syncSeparation();
    writeLiveReport();
    if (m_finder.prefetching()) {
        // listening ahead for a range that is gone (loop moved, panel closed): drop it
        FitRequest r;
        if (!IsShownOnScreen() || !hasLoopOrSelection() || !fitRequest(r) || !m_finder.sameRange(r)) {
            m_finder.cancel();
            syncFitText();
        }
    }
    if (m_finder.running()) {
        FitResult st;
        if (m_finder.pollStep(st)) applyFit(st);   // progressive: the handles move as the listener hears more
        FitResult r;
        bool prefetch = false;
        if (m_finder.poll(r, &prefetch)) {
            if (!prefetch) {
                applyFit(r);
            } else {
                Log("isolate: listened ahead (%s, %d pieces, %.1f s): Fit to the solo is instant for this range", r.source.c_str(), r.pieces, r.seconds);
                m_aheadReady = r.ok;
                syncFitText();
            }
        } else if (m_fitText && m_fitText->GetLabel() != fitStatus()) {
            syncFitText();
        }
    } else {
        maybePrefetch();
    }
    ReleaseIdleListener(120.0);
    if (!IsShownOnScreen()) {
        if (m_p.removed) setRemoved(false);   // the listening check ends with the panel
        if (m_spotListen) stopSpotListen();
        return;
    }
    if (m_view == View::Map) {
        requestMap();
        if (m_mapBuilder.serial() != m_mapSeen) {
            m_mapSeen = m_mapBuilder.serial();
            // iteration 4: a new map (another loop) while box 1 is on from the guidance: its own box 1 once it is finished
            if (const auto nm = soloMap(); m_guideOn && m_guide && nm && nm->done && !nm->spots.empty() &&
                                           (std::abs(nm->spots[0].lowHz - m_p.lowHz) > 1e-6 || std::abs(nm->spots[0].highHz - m_p.highHz) > 1e-6)) {
                m_guideOn = false;
                m_guideTried = false;
            }
            m_map->Refresh(false);
            if (m_guideCardW) m_guideCardW->sync();   // round 9: the card says what the finished map found
            refreshRefEstimate();
        }
        else if (AppContext::Get().engine().isPlaying()) m_map->Refresh(false);   // the time slice follows the playhead
        if (m_keepMeter.serial() != m_keepSeen) {   // round 11 iteration 2: the readout's measurement landed
            m_keepSeen = m_keepMeter.serial();
            m_map->Refresh(false);
        }
        maybeGuideBox();
    }
    const int64_t pos = AppContext::Get().engine().position();
    if (pos != m_lastPos || !m_live.valid) {
        analyzeNow();
        m_spec->Refresh(false);
        m_pan->Refresh(false);
    }
}

void IsolatePanel::onTimer(wxTimerEvent&) { tick(); }

// ---------------------------------------------------------------------------
// Round 10 ("iso-stem"): the guitar from its stem, and the one control that gets the stems
// ---------------------------------------------------------------------------
bool IsolatePanel::stemMapWanted() const { return m_stemReady && !m_mapStem && (m_p.stemMask || m_guide); }

bool IsolatePanel::stemsPending() const
{
    if (!m_stems || !AppContext::Get().track()) return false;
    const auto ph = m_stems->phase();
    return ph == StemsPanel::Phase::Hashing || ph == StemsPanel::Phase::Loading;
}

bool IsolatePanel::separating() const { return m_stems && m_stems->phase() == StemsPanel::Phase::Separating; }
double IsolatePanel::separationProgress() const { return m_stems ? std::clamp(m_stems->separationProgress(), 0.0, 1.0) : 0.0; }

IsolatePanel::SepAction IsolatePanel::separationAction() const
{
    if (!m_stems || !AppContext::Get().track() || m_stemReady) return SepAction::None;
    // the model's files are checked at most once a second (Ready reads the recipe and the stamp)
    static long long lastMs = 0;
    static SepAction last = SepAction::None;
    static std::string lastModel;
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (now - lastMs < 1000 && lastModel == m_stems->model() + "/" + std::to_string(m_stems->shifts())) return last;
    lastMs = now;
    lastModel = m_stems->model() + "/" + std::to_string(m_stems->shifts());
    bool have = true;
    for (const sep::ModelSpec* m : sep::RecipeModels(m_stems->model(), m_stems->shifts()))
        if (!sep::ModelStore::Ready(*m) && sep::ModelStore::FindLocalCheckpoint(*m).empty()) have = false;
    last = have ? SepAction::Start : SepAction::GetModel;
    return last;
}

bool IsolatePanel::startStemSeparation()
{
    const SepAction a = separationAction();
    if (a == SepAction::None || separating()) return false;
    if (a == SepAction::GetModel) {
        // the model is not on this computer: the Stems tab, where the app fetches it (once) and splits the song
        Log("isolate: the separation control: the model is not installed, showing the Stems tab (its Separate stems fetches it)");
        if (auto* pp = dynamic_cast<PracticePanel*>(GetParent()); pp && pp->onShowStems) pp->onShowStems();
        return true;
    }
    const bool ok = m_stems->startSeparation(m_stems->phase() == StemsPanel::Phase::Failed);
    Log("isolate: the separation control: %s", ok ? "separating this song's stems (Isolate switches to them when done)" : m_stems->lastError().c_str());
    syncSeparation();
    if (m_guideCardW) m_guideCardW->sync();
    return ok;
}

wxString IsolatePanel::separationLine(int form) const
{
    form = std::clamp(form, 0, 2);
    if (separating()) {   // the button beside it shows the percentage (iteration 2: not twice)
        const wxString v[3] = {"The guitar switches on by itself when the stems are done", "Switches on by itself when done",
                               "Then it switches on"};
        return v[form];
    }
    if (m_stems && m_stems->phase() == StemsPanel::Phase::Failed) {
        const wxString v[3] = {"The stem separation failed: try again, or see the Stems tab", "Separation failed: try again", "Failed"};
        return v[form];
    }
    if (separationAction() == SepAction::GetModel) {
        const wxString v[3] = {"A clean guitar needs the stems separated (the model downloads once)", "A clean guitar needs the stems",
                               "Needs the stems"};
        return v[form];
    }
    const wxString v[3] = {"A clean guitar sound needs the stems separated", "A clean guitar needs the stems", "Needs the stems"};
    return v[form];
}

std::vector<ui::Button*> IsolatePanel::separateButtons() const
{
    return {m_guideCardW ? m_guideCardW->sep() : nullptr};   // round 12: the status card's, the one control
}

ui::Button* IsolatePanel::separateButton() const
{
    for (ui::Button* b : separateButtons())
        if (b && b->IsShownOnScreen()) return b;
    return nullptr;
}

void IsolatePanel::syncSeparation()
{
    if (!m_stemSw) return;
    trackSeparation();
    bool relayout = false;
    auto show = [&](wxWindow* w, bool on) { if (w->IsShown() != on) { w->Show(on); relayout = true; } };
    // round 12: the one separation control is the status card's (with its line, the progress and Cancel); the stem switch is
    // in Refine while the stems are loaded
    show(m_stemSw, m_stemReady && m_refineOpen);
    m_stemSw->Enable(m_stemReady);
    const wxString note = m_stemReady ? (m_p.stemMask ? wxString("on: the band stays down") : wxString("stems ready")) : wxString();
    if (m_stemText->GetLabel() != note) { m_stemText->SetLabel(note); relayout = true; }
    show(m_stemText, m_stemReady && !m_compact && !m_wide && m_refineOpen);
    m_stemSw->SetToolTip(m_stemReady ? wxString("Play the guitar from the song's separated guitar stem, the band down; a box narrows it")
                                     : wxString("Needs the song's stems: Separate stems splits it (once)"));
    if (m_guideCardW) {
        const wxSize before = m_guideCardW->GetBestSize();
        m_guideCardW->sync();
        if (m_guideCardW->GetBestSize() != before) relayout = true;
    }
    if (relayout && !m_liveDrag) {
        m_col->Layout();
        Layout();
        fitToContent();
    }
}

// ---------------------------------------------------------------------------
// Round 12 ("iso-refine"): the Refine group, Step back in the card, the separation's progress with the time left and Cancel,
// and the no-stem readout's calibrated range
// ---------------------------------------------------------------------------
void IsolatePanel::setRefineOpen(bool open)
{
    // round 12: in a short window opening Refine leaves the Bigger map (they do not fit side by side)
    if (open && m_bigMap && GetParent() && GetParent()->GetClientSize().y < GetParent()->FromDIP(640)) {
        m_bigMap = false;
        if (m_bigBtn) m_bigBtn->setChecked(false);
    }
    m_refineOpen = open;
    if (wxConfigBase* c = wxConfigBase::Get()) {   // kept across restarts (scripted runs: their private settings file)
        c->Write("/isolate/refine", m_refineOpen);
        c->Flush();
    }
    Log("isolate: Refine %s", open ? "open" : "closed");
    syncRefine();
    syncFitText();
    if (onLayoutWanted) onLayoutWanted();
    else { m_col->Layout(); Layout(); }
    Refresh(false);
}

void IsolatePanel::syncRefine()
{
    if (!m_refineItem || !m_refineSizer) return;
    const bool open = m_refineOpen;
    if (m_refineTwo && m_g2Item && m_chipRow && m_rowBItem) {   // one column in a short window (not in the Bigger map's row)
        const bool narrow = m_compact && !m_wide;
        m_refineTwo->SetOrientation(narrow ? wxVERTICAL : wxHORIZONTAL);
        m_g2Item->SetFlag(narrow ? wxTOP : wxLEFT);
        m_g2Item->SetBorder(FromDIP(narrow ? 8 : 18));
        // compact: LISTEN AND VIEW goes under the map (in the panel's left part), where a short window has the room
        if (m_g3 && m_leftSizer) {
            const bool inLeft = m_leftSizer->GetItem(m_g3) != nullptr;
            // its windows change parent with it (the column is a child panel; the map's part is this panel)
            const std::vector<wxWindow*> ws = {m_refineHeads.size() > 2 ? m_refineHeads[2] : nullptr, m_removedBtn, m_louderBtn, m_bigBtn, m_onSw, m_viewSeg};
            if (narrow && !inLeft) {
                m_refineSizer->Detach(m_g3);
                for (wxWindow* w : ws) if (w) w->Reparent(this);
                m_leftSizer->Add(m_g3, 0, wxTOP, FromDIP(6));
            } else if (!narrow && inLeft) {
                m_leftSizer->Detach(m_g3);
                for (wxWindow* w : ws) if (w) w->Reparent(m_col);
                m_refineSizer->Add(m_g3, 0, wxTOP, FromDIP(6));
            }
            // two rows under the map (the listening checks; on / off and the view), one row in the column
            m_chipRow->SetOrientation(narrow ? wxVERTICAL : wxHORIZONTAL);
            m_rowBItem->SetFlag(narrow ? wxTOP : wxLEFT | wxALIGN_CENTER_VERTICAL);
            m_rowBItem->SetBorder(FromDIP(narrow ? 4 : 14));
            m_g3->ShowItems(open);
            if (wxSizerItem* it = m_leftSizer->GetItem(m_g3)) it->Show(open);
        }
    }
    m_refineSizer->ShowItems(open);   // every control inside (then the ones that are not shown now hide again below)
    m_refineItem->Show(open);
    if (open) {
        if (m_fitText) {
            const bool say = m_finder.running() || m_fit.ok || m_aheadReady || !m_fit.detail.empty();
            m_fitText->Show(!m_compact && say && !m_fitText->GetLabel().empty());
        }
    }
    if (m_refineBtn) {
        m_refineBtn->setChecked(open);
        m_refineBtn->SetToolTip(open ? "Hide the Refine group (the presets, the band in Hz, the rest's level, the tone switches, the view)"
                                     : "More ways to shape what you hear: presets, the band in Hz, the rest's level, a fuller tone, the stereo window");
    }
    // the band and notes lines: only open, not compact; the notes line only after a fit
    if (m_bandText) m_bandText->Show(open && !m_compact && !m_wide);
    if (m_notesText) m_notesText->Show(open && !m_compact && (m_fit.ok || !m_fit.notes.empty()));
    if (m_panText) m_panText->Show(open && !m_compact && !m_wide);
    if (m_stemText) m_stemText->Show(open && !m_compact && !m_wide && m_stemReady);
    if (m_stemSw) m_stemSw->Show(open && m_stemReady);
    if (m_bigBtn) m_bigBtn->Show(open && m_view == View::Map);
    if (m_col) m_col->Layout();
}

bool IsolatePanel::canStepBack() const
{
    if (m_spotListen) return false;
    if (stemState()) {
        // narrowed from the whole guitar: back to the box before, or the whole guitar
        const bool whole = m_p.lowHz <= kMinHz * 1.001 && m_p.highHz >= kMaxHz * 0.999 && !m_p.panOn;
        return !whole && m_prev.valid;
    }
    if (m_stemReady || guiding()) return false;
    return m_prev.valid || (m_ref.valid && widenWarning());
}

ui::Button* IsolatePanel::stepBackButton() const { return m_guideCardW ? m_guideCardW->step() : nullptr; }
ui::Button* IsolatePanel::cancelSeparationButton() const { return m_guideCardW ? m_guideCardW->cancel() : nullptr; }
wxWindow* IsolatePanel::separationProgressControl() const { return m_guideCardW ? m_guideCardW->progress() : nullptr; }

bool IsolatePanel::cancelStemSeparation()
{
    if (!separating() || !m_stems) return false;
    Log("isolate: Cancel: stopping this song's separation at %.0f%%", 100.0 * separationProgress());
    m_stems->cancelSeparation();
    syncSeparation();
    if (m_guideCardW) m_guideCardW->sync();
    return true;
}

namespace {
double SteadyNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
// After the last chunk: writing the stems, loading them and the switch to the stem state (measured: 1-4 s for a 4 min song).
constexpr double kSepTailSec = 4.0;
} // namespace

void IsolatePanel::trackSeparation()
{
    if (!separating()) { m_sepClock = SepClock{}; return; }
    const double now = SteadyNow(), p = separationProgress();
    const bool preparing = m_stems && m_stems->separationStage().rfind("Preparing", 0) == 0;
    if (m_sepClock.start < 0 || preparing) { m_sepClock = SepClock{}; m_sepClock.start = now; m_sepClock.lastP = preparing ? 0.0 : p; return; }
    if (p < m_sepClock.lastP - 1e-9) {   // a new pass started from 0 (after the model's first-use preparation)
        m_sepClock = SepClock{};
        m_sepClock.start = now;
        m_sepClock.lastP = p;
        return;
    }
    if (p > m_sepClock.lastP + 1e-9) {   // a chunk finished
        if (m_sepClock.firstT < 0) { m_sepClock.firstT = now; m_sepClock.firstP = p; }
        m_sepClock.lastT = now;
        m_sepClock.lastP = p;
    }
}

double IsolatePanel::separationEtaSeconds() const
{
    if (!separating() || m_sepClock.lastT < 0 || m_sepClock.lastP < 0.02) return -1;
    if (m_stems && m_stems->separationStage().rfind("Preparing", 0) == 0) return -1;
    const SepClock& k = m_sepClock;
    // the rate from the first finished chunk to the latest one (what this run measured); with one chunk only, from the start
    double rate = 0;
    if (k.firstT >= 0 && k.lastT > k.firstT + 0.5 && k.lastP > k.firstP) rate = (k.lastP - k.firstP) / (k.lastT - k.firstT);
    else rate = k.lastP / std::max(1e-3, k.lastT - k.start);
    if (!(rate > 0)) return -1;
    const double left = (1.0 - k.lastP) / rate - (SteadyNow() - k.lastT) + kSepTailSec;
    return std::max(left, 1.0);
}

wxString IsolatePanel::FormatTimeLeft(double s)
{
    if (s < 10) return "almost done";
    if (s < 60) return wxString::Format("about %d s left", int(std::lround(s / 5.0)) * 5);
    if (s < 150) {
        const int t = int(std::lround(s / 10.0)) * 10;
        return t % 60 == 0 ? wxString::Format("about %d min left", t / 60) : wxString::Format("about %d min %d s left", t / 60, t % 60);
    }
    return wxString::Format("about %d min left", int(std::lround(s / 60.0)));
}

wxString IsolatePanel::separationLabel(int form) const
{
    form = std::clamp(form, 0, 2);
    if (!separating()) return wxString();
    if (m_stems && m_stems->separationStage().rfind("Preparing", 0) == 0) {
        const wxString v[3] = {wxString::FromUTF8("Separating stems \xC2\xB7 preparing the model (first use)"), "Preparing the model...", "Preparing..."};
        return v[form];
    }
    const int pct = int(std::lround(100.0 * separationProgress()));
    const double eta = separationEtaSeconds();
    const wxString dot = wxString::FromUTF8(" \xC2\xB7 ");
    const wxString left = eta < 0 ? wxString("estimating...") : FormatTimeLeft(eta);
    if (form == 0) return wxString::Format("Separating stems %d%%", pct) + dot + left;
    if (form == 1) return wxString::Format("Separating %d%%", pct) + dot + left;
    return wxString::Format("%d%%", pct) + dot + left;
}

bool IsolatePanel::guessSettingsOk() const
{
    return !m_p.mute && std::abs(m_p.amountDb - (-40.0)) < 0.5 && !m_p.fuller && !m_p.harmonics && !m_p.removed && !m_p.useStem && !m_p.stemMask;
}

GainGuess IsolatePanel::noStemGuessFor(double lowHz, double highHz, double panLo, double panHi) const
{
    if (m_stemReady) return {};
    const auto m = soloMap();
    if (!m || !m->done || m->stemView) return {};
    return NoStemGainGuess(*m, lowHz, highHz, panLo, panHi);
}

GainGuess IsolatePanel::noStemGuess() const
{
    return noStemGuessFor(m_p.lowHz, m_p.highHz, m_p.panOn ? m_p.panLo : -1.0, m_p.panOn ? m_p.panHi : 1.0);
}

wxString IsolatePanel::guessText(const GainGuess& g, int form) const
{
    form = std::clamp(form, 0, 3);
    if (!guessSettingsOk()) {
        const wxString v[4] = {"No range with these settings (it is for Rest -40 dB, Fuller tone and Overtones off)", "No range with these settings",
                               "No range here", "No range"};
        return v[form];
    }
    if (!g.ok) return wxString();
    if (!g.useful) {
        const wxString v[4] = {"The mix does not allow a useful guess for this box", "The mix allows no useful guess for this box",
                               "No useful guess here", "No guess"};
        return v[form];
    }
    const wxString r = wxString::FromUTF8(FormatGainRange(g.shownLo, g.shownHi));
    const wxString v[4] = {"Lifts the guitar over the rest by about " + r, "Guitar over the rest: about " + r, "Guitar over the rest: " + r, "Guitar " + r};
    return v[form];
}

std::vector<std::pair<wxWindow*, std::string>> IsolatePanel::controlPlaces() const
{
    std::vector<wxWindow*> refine = {m_fitBtn, m_lineBtn, m_playedBtn, m_low, m_high, m_snapSw, m_amount, m_mute, m_fullerSw, m_harmSw,
                                     m_panSw, m_stemSw, m_removedBtn, m_louderBtn, m_bigBtn, m_onSw, m_viewSeg};
    for (ui::Button* b : m_presets) refine.push_back(b);
    std::vector<wxWindow*> outside = {m_close, m_refineBtn};
    if (m_guideCardW) for (wxWindow* w : std::initializer_list<wxWindow*>{m_guideCardW->sep(), m_guideCardW->progress(), m_guideCardW->cancel(), m_guideCardW->step()}) outside.push_back(w);
    std::vector<std::pair<wxWindow*, std::string>> out;
    for (wxWindow* w : refine) if (w) out.push_back({w, !w->IsShownOnScreen() ? "hidden" : "refine"});
    for (wxWindow* w : outside) if (w) out.push_back({w, !w->IsShownOnScreen() ? "hidden" : "visible"});
    return out;
}

std::string IsolatePanel::controlName(wxWindow* w) const
{
    const std::pair<wxWindow*, const char*> names[] = {
        {m_fitBtn, "Fit the band to the solo"}, {m_lineBtn, "Lowest to highest note"}, {m_playedBtn, "Only the played notes"}, {m_low, "Low (Hz)"},
        {m_high, "High (Hz)"}, {m_snapSw, "Snap edges to notes"}, {m_amount, "Rest of the band"}, {m_mute, "Mute it"}, {m_fullerSw, "Fuller tone"},
        {m_harmSw, "Overtones"}, {m_panSw, "Narrow by left / right position"}, {m_stemSw, "Guitar from its separated stem"},
        {m_removedBtn, "Hear what the box removes"}, {m_louderBtn, "Mark louder sounds"}, {m_bigBtn, "Bigger map"}, {m_onSw, "Isolate on"},
        {m_viewSeg, "Map / Spectrum"}, {m_close, "Close"}, {m_refineBtn, "Refine"}};
    for (const auto& [p, n] : names)
        if (p == w) return n;
    for (size_t i = 0; i < m_presets.size(); ++i)
        if (m_presets[i] == w) return std::string(m_presets[i]->GetLabel().utf8_string());
    if (m_guideCardW) {
        if (w == m_guideCardW->sep()) return "Separate stems";
        if (w == m_guideCardW->progress()) return "Separation progress";
        if (w == m_guideCardW->cancel()) return "Cancel";
        if (w == m_guideCardW->step()) return "Step back";
    }
    return std::string(w->GetLabel().utf8_string());
}

void IsolatePanel::writeLiveReport()
{
    if (m_liveReport.empty()) return;
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (now - m_liveLast < 200) return;
    auto rectOf = [](wxWindow* w) {
        if (!w || !w->IsShownOnScreen()) return std::string("null");
        const wxPoint p = w->GetScreenPosition();
        const wxSize z = w->GetSize();
        char b[128];
        std::snprintf(b, sizeof b, "[%d, %d, %d, %d]", p.x, p.y, z.x, z.y);
        return std::string(b);
    };
    auto js = [](const wxString& t) {
        std::string o = "\"";
        for (char c : t.utf8_string()) {
            if (c == '"' || c == '\\') { o += '\\'; o += c; }
            else if (static_cast<unsigned char>(c) < 0x20) o += ' ';
            else o += c;
        }
        return o + "\"";
    };
    ui::Button* sb = separateButton();
    const auto map = soloMap();
    std::string lines = "[";
    for (const wxString& l : guideLines()) lines += (lines.size() > 1 ? ", " : "") + js(l);
    lines += "]";
    const char* phase = !m_stems ? "none" : [&] {
        switch (m_stems->phase()) {
        case StemsPanel::Phase::NoTrack: return "noTrack";
        case StemsPanel::Phase::Hashing: return "hashing";
        case StemsPanel::Phase::NotSeparated: return "notSeparated";
        case StemsPanel::Phase::Separating: return "separating";
        case StemsPanel::Phase::Loading: return "loading";
        case StemsPanel::Phase::Ready: return "ready";
        case StemsPanel::Phase::Failed: return "failed";
        }
        return "?";
    }();
    char b[1024];
    std::snprintf(b, sizeof b,
                  "{\"wallMs\": %lld, \"panelShown\": %s, \"on\": %s, \"guiding\": %s, \"guideBoxOn\": %s, \"stemReady\": %s, \"stemState\": %s, "
                  "\"stemMask\": %s, \"region\": [%.3f, %.3f, %.3f, %.3f], \"stemsPhase\": \"%s\", \"separating\": %s, \"progress\": %.4f, "
                  "\"sepAction\": \"%s\", \"switched\": %s, \"switchSec\": %.3f, \"nowSec\": %.3f, \"mapSource\": \"%s\", \"mapDone\": %s, \"spots\": %d, "
                  "\"sepButton\": %s, \"sepLabel\": %s",
                  now, IsShownOnScreen() ? "true" : "false", m_p.on ? "true" : "false", guiding() ? "true" : "false", guideBoxOn() ? "true" : "false",
                  m_stemReady ? "true" : "false", stemState() ? "true" : "false", m_p.stemMask ? "true" : "false", m_p.lowHz, m_p.highHz,
                  m_p.panOn ? m_p.panLo : -1.0, m_p.panOn ? m_p.panHi : 1.0, phase, separating() ? "true" : "false", separationProgress(),
                  separationAction() == SepAction::Start ? "start" : separationAction() == SepAction::GetModel ? "getModel" : "none",
                  m_stemSwitched ? "true" : "false", m_stemSwitchSec,
                  std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(), map ? map->source.c_str() : "",
                  map && map->done ? "true" : "false", map ? int(map->spots.size()) : 0, rectOf(sb).c_str(), sb ? js(sb->GetLabel()).c_str() : "null");
    std::string text = b;
    text += ", \"cardLines\": " + lines + ", \"panelRect\": " + rectOf(this);
    {   // round 11: the map's plot on the screen (for real mouse drags, eval/iso-trim-s6.ps1)
        std::string plotRect = "null";
        if (m_map && m_map->IsShownOnScreen()) {
            const wxRect pr = m_map->plot();
            const wxPoint o = m_map->ClientToScreen(pr.GetPosition());
            char q[128];
            std::snprintf(q, sizeof q, "[%d, %d, %d, %d]", o.x, o.y, pr.width, pr.height);
            plotRect = q;
        }
        text += ", \"mapPlot\": " + plotRect;
    }
    {   // round 12: the Refine group, the separation's progress as painted (with the time left), Cancel, Step back, the range
        SepProgress* pc = m_guideCardW ? m_guideCardW->progress() : nullptr;
        const GainGuess g = noStemGuess();
        char q[512];
        std::snprintf(q, sizeof q, ", \"refineOpen\": %s, \"etaSec\": %.2f, \"range\": {\"shown\": %s, \"useful\": %s, \"lo\": %d, \"hi\": %d, \"estDb\": %.3f}",
                      m_refineOpen ? "true" : "false", separationEtaSeconds(), g.ok && g.useful && guessSettingsOk() ? "true" : "false",
                      g.useful ? "true" : "false", g.shownLo, g.shownHi, g.estDb);
        text += q;
        text += ", \"refineButton\": " + rectOf(m_refineBtn) + ", \"progressControl\": " + rectOf(pc) +
                ", \"progressShown\": " + (pc && pc->IsShownOnScreen() ? js(pc->shown()) : std::string("null")) +
                ", \"progressLabel\": " + js(separationLabel(0)) + ", \"cancelButton\": " + rectOf(cancelSeparationButton()) +
                ", \"stepBackButton\": " + rectOf(stepBackButton()) + ", \"rangeText\": " + js(guessText(g, 0));
    }
    if (liveReportExtra) text += ", " + liveReportExtra();
    text += "}\n";
    // unchanged state is rewritten at most every second (the driver waits for a report written after its input)
    if (text.substr(text.find(',')) == (m_liveLastText.empty() ? std::string() : m_liveLastText.substr(m_liveLastText.find(','))) && now - m_liveLast < 1000) return;
    m_liveLast = now;
    m_liveLastText = text;
    const std::string tmp = m_liveReport + ".tmp";
    {
        std::ofstream o(std::filesystem::u8path(tmp), std::ios::binary | std::ios::trunc);
        if (!o) return;
        o << text;
    }
    std::error_code ec;
    std::filesystem::rename(std::filesystem::u8path(tmp), std::filesystem::u8path(m_liveReport), ec);
}

void IsolatePanel::simulateSpectrumDrag(double fromHz, double toHz) { m_spec->simulateDrag(fromHz, toHz); }
void IsolatePanel::simulatePanDrag(double from, double to) { m_pan->simulateDrag(from, to); }

// ---------------------------------------------------------------------------
// The solo map (round 7)
// ---------------------------------------------------------------------------
void IsolatePanel::setView(View v)
{
    m_view = v;
    if (m_viewSeg) m_viewSeg->SetSelection(int(v));
    if (m_mapItem) {
        m_mapItem->Show(v == View::Map);
        m_specItem->Show(v == View::Spectrum);
        m_panViewItem->Show(v == View::Spectrum);
        if (m_bigBtn) m_bigBtn->Show(v == View::Map && m_refineOpen);
        if (m_sub) m_sub->Show(v == View::Spectrum && !m_compact);
        Layout();
        syncGuideRows();   // round 9: the guidance card belongs to the Map view
        fitToContent();    // iteration 2: the Spectrum view's rows may need more height
    }
    if (onLayoutWanted && m_bigMap) onLayoutWanted();
    if (m_persist)
        if (wxConfigBase* c = wxConfigBase::Get()) c->Write("/isolate/view", long(v));
    if (v == View::Map && IsShownOnScreen()) requestMap();
    Refresh(false);
}

bool IsolatePanel::mapRequest(MapRequest& r)
{
    r = {};
    r.mix = AppContext::Get().track();
    std::string what;
    if (!r.mix || !fitRange(r.a, r.b, what)) return false;
    if (m_mapStem) {
        r.guitar = m_mapStem;
        r.guitarOffset = m_mapStemOffset;
    } else if (m_stemReady && m_stems) {
        if (auto mx = m_stems->mixer())
            for (int i = 0; i < mx->stemCount(); ++i)
                if (mx->name(i) == "guitar" && mx->stem(i)) { r.guitar = mx->stem(i); r.guitarOffset = mx->stemOffset(); }
    }
    r.contrast = m_mapContrast;
    r.stemView = r.guitar && stemMapWanted();   // round 10
    // Without a loop or selection the map follows the playhead's 13 s window, but only rebuilds once the
    // playhead has left the window the current map covers.
    if (what == "playhead") {
        if (auto m = m_mapBuilder.latest()) {
            const int64_t pos = AppContext::Get().engine().position();
            if (pos >= m->a && pos < m->b && r.mix.get() == m_mapBuilder.latestMix()) { r.a = m->a; r.b = m->b; }
        }
    }
    return true;
}

bool IsolatePanel::stemBoxKept(double& keptDb, bool wait)
{
    if (!stemState()) return false;
    MapRequest r;
    if (!mapRequest(r) || !r.stemView || !r.guitar) return false;
    StemKeepMeter::Job j;
    j.p = m_p;
    j.mix = r.mix;
    j.stem = r.guitar;
    j.offset = r.guitarOffset;
    j.a = r.a;
    j.b = r.b;
    j.harm = m_fit.ok ? m_fit.harmShare : nullptr;
    if (!j.p.harmonics) j.harm = nullptr;
    return wait ? m_keepMeter.measureNow(j, keptDb) : m_keepMeter.get(j, keptDb);
}

void IsolatePanel::requestMap(bool force)
{
    MapRequest r;
    if (!mapRequest(r)) return;
    if (!force && m_mapBuilder.sameRequest(r)) return;
    m_mapBuilder.start(r);
    m_map->mapChanged();
}

SoloMap IsolatePanel::buildMapNow()
{
    MapRequest r;
    if (!mapRequest(r)) return {};
    SoloMap m = m_mapBuilder.waitBlocking(r);
    m_mapSeen = m_mapBuilder.serial();
    m_map->mapChanged();
    if (m_guideCardW) m_guideCardW->sync();
    refreshRefEstimate();
    maybeGuideBox();   // iteration 4: box 1 ready to hear, as the timer does in the app
    return m;
}

void IsolatePanel::setRegion(double lowHz, double highHz, double panLo, double panHi, bool persist)
{
    Params p = m_p;
    p.lowHz = std::min(lowHz, highHz);
    p.highHz = std::max(lowHz, highHz);
    p.panLo = std::clamp(std::min(panLo, panHi), -1.0, 1.0);
    p.panHi = std::clamp(std::max(panLo, panHi), -1.0, 1.0);
    // The whole stereo width is no stereo window at all (renders exactly like the band alone).
    p.panOn = !(p.panLo <= -1.0 && p.panHi >= 1.0);
    if (!p.panOn) { p.panLo = -1.0; p.panHi = 1.0; }
    p.on = m_fitKeepsOff ? m_p.on : true;
    setParams(p, persist);
}

void IsolatePanel::selectEdge(int e)
{
    m_selEdge = std::clamp(e, 0, 3);
    if (m_selEdge < 2) m_selHandle = m_selEdge;
    m_map->Refresh(false);
    m_spec->Refresh(false);
}

void IsolatePanel::nudgePanEdge(bool right, double delta)
{
    double pl = m_p.panOn ? m_p.panLo : -1.0, ph = m_p.panOn ? m_p.panHi : 1.0;
    constexpr double minW = 0.08;
    if (right) ph = std::clamp(ph + delta, pl + minW, 1.0);
    else pl = std::clamp(pl + delta, -1.0, ph - minW);
    pl = std::round(pl * 1000.0) / 1000.0;   // steps of 0.04 / 0.01 land on round positions
    ph = std::round(ph * 1000.0) / 1000.0;
    setRegion(m_p.lowHz, m_p.highHz, pl, ph);
}

bool IsolatePanel::applySpot(int i)
{
    const auto m = soloMap();
    if (!m || i < 0 || i >= int(m->spots.size())) return false;
    const MapSpot& sp = m->spots[size_t(i)];
    setRegion(sp.lowHz, sp.highHz, sp.panLo, sp.panHi, true);
    if (m_guide) {   // iteration 4: box 1 was already the region (put on by the guidance): picking it ends the guidance too
        m_guide = false;
        m_guideOn = false;
        if (m_map) m_map->Refresh(false);
        syncGuideRows();
        syncControls();
    }
    // round 9: the spot is the anchor a widening is measured against (its shown estimate, the readout's)
    if (!stemState()) {
        // round 12 iteration 2: picking box 1 while the map guided set the region before the guidance ended, so it was not
        // recorded as the player's box and a box drawn next offered no Step back to it (iteration 1 only reached one by
        // widening box 1's edge, which a drag inside the now wider box 1 no longer does)
        m_last = StepRef{true, m_p.lowHz, m_p.highHz, m_p.panOn ? m_p.panLo : -1.0, m_p.panOn ? m_p.panHi : 1.0, 0, 0, -1};
        m_ref = boxNow();
        m_ref.spot = i;
    }
    return true;
}

bool IsolatePanel::sendMapKey(int k, bool shift, bool ctrl)
{
    if (!shift && !ctrl && k >= '1' && k < '1' + kMapSpots) return applySpot(k - '1');   // 1 / 2 / 3: that numbered spot
    if (k == WXK_BACK && !shift && !ctrl) return stepBack();   // round 9: Backspace = one step back to the box before the widening
    const bool left = k == WXK_LEFT || k == WXK_NUMPAD_LEFT, right = k == WXK_RIGHT || k == WXK_NUMPAD_RIGHT;
    const bool up = k == WXK_UP || k == WXK_NUMPAD_UP, down = k == WXK_DOWN || k == WXK_NUMPAD_DOWN;
    if (k == WXK_TAB && !ctrl) {   // Tab: the next edge (Shift+Tab: the previous)
        selectEdge((m_selEdge + (shift ? 3 : 1)) % 4);
        return true;
    }
    if (left || right) {
        if (ctrl && !shift) return false;   // Ctrl+arrows stay the loop's keys
        if (m_selEdge < 2) nudgeHandle(m_selEdge == 1, right ? 1 : -1, shift ? (ctrl ? 2 : 1) : 0);
        else {   // a stereo edge selected: Left/Right move the whole stereo window
            const double d = (right ? 1 : -1) * (shift ? 0.01 : 0.04);
            double pl = m_p.panOn ? m_p.panLo : -1.0, ph = m_p.panOn ? m_p.panHi : 1.0;
            const double dd = std::clamp(d, -1.0 - pl, 1.0 - ph);
            setRegion(m_p.lowHz, m_p.highHz, pl + dd, ph + dd);
        }
        return true;
    }
    if (up || down) {
        if (ctrl) return false;
        const double d = (down ? 1 : -1) * (shift ? 0.01 : 0.04);   // down = toward the right channel
        if (m_selEdge >= 2) nudgePanEdge(m_selEdge == 3, d);
        else moveBand(up ? 1 : -1);
        return true;
    }
    return false;
}

void IsolatePanel::focusMap() { m_map->SetFocus(); m_map->Refresh(false); }

void IsolatePanel::startSpotListen(double hz, double pan)
{
    m_spotListen = true;
    auto& eng = AppContext::Get().engine();
    m_audStartedPlay = !eng.isPlaying();
    moveSpotListen(hz, pan);
    if (m_audStartedPlay) eng.play();
}

void IsolatePanel::moveSpotListen(double hz, double pan)
{
    if (!m_spotListen) return;
    m_audHz = std::clamp(hz, kMinHz, kMaxHz);
    m_audPan = std::clamp(pan, -1.0, 1.0);
    Params q = m_p;
    q.on = true;
    q.lowHz = m_audHz * std::exp2(-1.0 / 12.0);
    q.highHz = m_audHz * std::exp2(1.0 / 12.0);
    q.panOn = true;
    q.panLo = std::max(-1.0, m_audPan - 0.12);
    q.panHi = std::min(1.0, m_audPan + 0.12);
    q.mute = true;
    q.removed = false;
    q.fuller = false;
    q.harmonics = false;
    q.useStem = false;
    m_filter->setParams(q);
    m_map->Refresh(false);
}

void IsolatePanel::stopSpotListen()
{
    if (!m_spotListen) return;
    m_spotListen = false;
    m_filter->setParams(m_p);
    if (m_audStartedPlay) AppContext::Get().engine().pause();
    m_audStartedPlay = false;
    m_map->Refresh(false);
}

void IsolatePanel::setLouder(bool on)
{
    m_louder = on;
    if (m_louderBtn) m_louderBtn->setChecked(on);
    if (m_map) m_map->mapChanged();
}

void IsolatePanel::setRemoved(bool on)
{
    Params p = m_p;
    p.removed = on;
    if (on) p.on = true;
    setParams(p, false);
    if (m_guideCardW) m_guideCardW->sync();   // round 11 iteration 2: the card and the map line say what plays now
    if (m_map) m_map->Refresh(false);
}

void IsolatePanel::simulateMapDrag(double hz0, double pan0, double hz1, double pan1, int steps, bool shift)
{
    steps = std::max(1, steps);
    m_map->simulatePress(hz0, pan0, shift);
    for (int i = 1; i <= steps; ++i) {
        const double u = double(i) / steps;
        m_map->simulateMove(hz0 * std::pow(hz1 / hz0, u), pan0 + (pan1 - pan0) * u, shift);
    }
    m_map->simulateRelease();
}

} // namespace rm::isolate
