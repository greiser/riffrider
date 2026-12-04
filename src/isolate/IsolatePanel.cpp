#include "isolate/IsolatePanel.h"
#include "isolate/FocusStage.h"

#include "isolate/FocusMapView.h"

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

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace rm::isolate {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr long long kBurstMs = 700;          // wheel / key steps closer than this are one Step back entry
constexpr size_t kMaxHistory = 64;
constexpr double kPartsNoteSec = 60.0;       // "the parts are ready" note
constexpr double kSepNoteSec = 12.0;         // what a click on Separate stems did (when it could not just start)
constexpr double kSepTailSec = 4.0;          // after the last chunk: writing, loading the stems (measured 1-4 s for a 4 min song)

double SteadyNow() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
long long NowMs() { return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string Lower(std::string s)
{
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string Strip(const std::string& in)
{
    std::string s;
    for (char c : in) if (!std::isspace(static_cast<unsigned char>(c))) s += c;
    return s;
}
} // namespace

// ---------------------------------------------------------------------------
// Formatting and parsing
// ---------------------------------------------------------------------------
double MidiOf(double hz) { return 69.0 + 12.0 * std::log2(std::max(hz, 1e-9) / 440.0); }
double HzOfMidi(double midi) { return 440.0 * std::exp2((midi - 69.0) / 12.0); }

double Box::centerHz() const { return std::sqrt(lowHz * highHz); }
double Box::widthSt() const { return 12.0 * std::log2(highHz / lowHz); }

std::string FormatHz(double hz)
{
    char b[32];
    if (hz < 1000.0) std::snprintf(b, sizeof b, "%.0f Hz", hz);
    else if (hz < 10000.0) std::snprintf(b, sizeof b, "%.2f kHz", hz / 1000.0);
    else std::snprintf(b, sizeof b, "%.1f kHz", hz / 1000.0);
    std::string s = b;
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
    const int m = int(std::lround(MidiOf(hz)));
    const int oct = int(std::floor(m / 12.0)) - 1;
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
    std::string s = Lower(Strip(in));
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

bool ParseNoteHz(const std::string& in, double& hz)
{
    const std::string s = Strip(in);
    if (s.empty()) return false;
    static const int base[7] = {9, 11, 0, 2, 4, 5, 7};   // A B C D E F G
    const char c = char(std::toupper(static_cast<unsigned char>(s[0])));
    if (c < 'A' || c > 'G') return false;
    int n = base[c - 'A'];
    size_t i = 1;
    while (i < s.size() && (s[i] == '#' || s[i] == 'b')) { n += s[i] == '#' ? 1 : -1; ++i; }
    // the octave (may be negative: C-1), then optional cents "+20c" / "-10c" / "+20"
    size_t j = i;
    if (j < s.size() && s[j] == '-' && j + 1 < s.size() && std::isdigit(static_cast<unsigned char>(s[j + 1]))) ++j;
    while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j]))) ++j;
    if (j == i || (j == i + 1 && s[i] == '-')) return false;
    const int oct = std::stoi(s.substr(i, j - i));
    double cents = 0;
    if (j < s.size()) {
        std::string r = Lower(s.substr(j));
        if (!r.empty() && r.back() == 'c') r.pop_back();
        if (r.size() > 5 && r.substr(r.size() - 5) == "cents") r.resize(r.size() - 5);
        char* end = nullptr;
        cents = std::strtod(r.c_str(), &end);
        if (r.empty() || !end || *end != '\0' || std::abs(cents) > 100) return false;
    }
    const double midi = n + 12.0 * (oct + 1) + cents / 100.0;
    hz = HzOfMidi(midi);
    return hz >= kMinHz * 0.999 && hz <= kMaxHz * 1.001;
}

bool ParseHzOrNote(const std::string& s, double& hz)
{
    if (ParseHz(s, hz)) return true;
    if (ParseNoteHz(s, hz)) { hz = std::clamp(hz, kMinHz, kMaxHz); return true; }
    return false;
}

std::string FormatPan(double v)
{
    const int pct = int(std::lround(std::abs(v) * 100.0));
    if (pct == 0) return "C";
    return (v < 0 ? "L " : "R ") + std::to_string(pct) + "%";
}

bool ParsePan(const std::string& in, double& v)
{
    std::string s = Lower(Strip(in));
    if (s.empty()) return false;
    if (s == "c" || s == "center" || s == "mid") { v = 0; return true; }
    double sign = 0;
    if (s[0] == 'l') { sign = -1; s = s.substr(1); }
    else if (s[0] == 'r') { sign = 1; s = s.substr(1); }
    bool pct = false;
    if (!s.empty() && s.back() == '%') { pct = true; s.pop_back(); }
    if (s.empty()) { if (sign == 0) return false; v = sign; return true; }   // "L" / "R" = all the way
    char* end = nullptr;
    const double x = std::strtod(s.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(x)) return false;
    if (sign != 0) v = sign * std::abs(x) / 100.0;   // "L40" = L 40 %
    else v = pct || std::abs(x) > 1.0 ? x / 100.0 : x;
    if (v < -1.0001 || v > 1.0001) return false;
    v = std::clamp(v, -1.0, 1.0);
    return true;
}

// ---------------------------------------------------------------------------
// BoxField: a dark rounded box with a borderless text control: Low / High (Hz or a note), Left / Right (stereo position).
// Enter applies; Up / Down (or the wheel) step it (a semitone, Shift 5 cents; stereo 5 %, Shift 1 %); Esc restores it.
// ---------------------------------------------------------------------------
class BoxField : public wxPanel {
public:
    enum Which { Low, High, Left, Right };
    BoxField(IsolatePanel* owner, wxWindow* parent, Which w) : wxPanel(parent, wxID_ANY), m_owner(owner), m_which(w)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(ui::C(ui::pal::bg2));
        m_text = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER);
        m_text->SetBackgroundColour(ui::C(ui::pal::bg2));
        m_text->SetForegroundColour(ui::C(ui::pal::accentHi));
        m_text->SetFont(ui::Font(ui::Type::BodyStrong));
        m_text->SetMinSize(wxSize(FromDIP(64), -1));
        static const char* tips[] = {
            "The box's low edge: type Hz (440, 1.2k, 1.2 kHz) or a note (A4, C#3, Bb2, A4+20c) and press Enter. Up/Down: a semitone (Shift: 5 cents)",
            "The box's high edge: type Hz (880, 5k) or a note (A5, E6-10c) and press Enter. Up/Down: a semitone (Shift: 5 cents)",
            "The box's left stereo edge: L 100% (all the way left) .. C .. R 100%; type L40, C, R20 or -0.4 .. 1 and press Enter. Up/Down: 5% (Shift: 1%)",
            "The box's right stereo edge: L 100% .. C .. R 100% (all the way right); type R40, C, L20 or -1 .. 1 and press Enter. Up/Down: 5% (Shift: 1%)"};
        m_text->SetToolTip(tips[w]);
        auto* s = new wxBoxSizer(wxHORIZONTAL);
        s->Add(m_text, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(7));
        SetSizer(s);
        SetMinSize(wxSize(FromDIP(84), FromDIP(28)));
        Bind(wxEVT_PAINT, &BoxField::onPaint, this);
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
                nudge(k == WXK_UP || k == WXK_NUMPAD_UP ? 1 : -1, e.ShiftDown());
            else if (k == WXK_ESCAPE) { m_dirty = false; m_error = false; show(); Refresh(); }
            else e.Skip();
        });
        auto wheel = [this](wxMouseEvent& e) { if (e.GetWheelRotation()) nudge(e.GetWheelRotation() > 0 ? 1 : -1, e.ShiftDown()); };
        m_text->Bind(wxEVT_MOUSEWHEEL, wheel);
        Bind(wxEVT_MOUSEWHEEL, wheel);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { m_text->SetFocus(); });
    }

    wxTextCtrl* text() const { return m_text; }
    bool dirty() const { return m_dirty; }
    bool error() const { return m_error; }

    wxString valueText() const
    {
        const Box b = m_owner->box();
        switch (m_which) {
        case Low: return wxString::FromUTF8(FormatHz(b.lowHz));
        case High: return wxString::FromUTF8(FormatHz(b.highHz));
        case Left: return wxString::FromUTF8(FormatPan(b.panLo));
        case Right: return wxString::FromUTF8(FormatPan(b.panHi));
        }
        return {};
    }

    void show()
    {
        if (m_dirty && m_text->HasFocus()) return;   // the player is typing here
        if (m_error) return;
        m_dirty = false;
        const wxString v = valueText();
        if (m_text->GetValue() != v) {
            const bool sel = m_text->HasFocus();
            m_text->ChangeValue(v);
            if (sel) m_text->SelectAll();
        }
    }

    bool commit()
    {
        const std::string t = m_text->GetValue().utf8_string();
        Box b = m_owner->box();
        bool ok = false;
        if (m_which == Low || m_which == High) {
            double hz = 0;
            ok = ParseHzOrNote(t, hz);
            if (ok) {
                (m_which == High ? b.highHz : b.lowHz) = hz;
                if (b.lowHz > b.highHz) std::swap(b.lowHz, b.highHz);   // typing past the other edge swaps them
            }
        } else {
            double v = 0;
            ok = ParsePan(t, v);
            if (ok) {
                (m_which == Right ? b.panHi : b.panLo) = v;
                if (b.panLo > b.panHi) std::swap(b.panLo, b.panHi);
            }
        }
        if (!ok) {
            m_error = true;
            Refresh();
            return false;
        }
        m_error = false;
        m_dirty = false;
        m_owner->setBox(b, true);
        show();
        if (m_text->HasFocus()) m_text->SelectAll();
        Refresh();
        return true;
    }

private:
    void nudge(int dir, bool fine)
    {
        if (m_dirty && !commit()) return;
        Box b = m_owner->box();
        if (m_which == Low || m_which == High) {
            double& hz = m_which == High ? b.highHz : b.lowHz;
            hz = std::clamp(hz * std::exp2(dir * (fine ? 0.05 : 1.0) / 12.0), kMinHz, kMaxHz);
            if (m_owner->snap() && !fine) hz = m_owner->snapHz(hz);
            if (b.highHz < b.lowHz * std::exp2(kMinWidthSt / 12.0)) return;
        } else {
            double& v = m_which == Right ? b.panHi : b.panLo;
            v = std::clamp(std::round((v + dir * (fine ? 0.01 : 0.05)) * 100.0) / 100.0, -1.0, 1.0);
            if (b.panHi - b.panLo < kMinPanWidth - 1e-9) return;
        }
        m_owner->setBox(b, true);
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
    Which m_which;
    wxTextCtrl* m_text = nullptr;
    bool m_dirty = false, m_error = false;
};

// ---------------------------------------------------------------------------
// The separation's progress, readable: light text on a dark ground (the fill is a dark teal), 7:1 or more (round 12).
// ---------------------------------------------------------------------------
class SepProgress : public wxWindow {
public:
    SepProgress(wxWindow* parent) : wxWindow(parent, wxID_ANY)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(ui::C(ui::pal::bg1));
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

protected:
    wxSize DoGetBestSize() const override { return wxSize(FromDIP(200), FromDIP(30)); }

private:
    void paint(wxDC& dc)
    {
        dc.SetBackground(wxBrush(ui::C(ui::pal::bg1)));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const wxSize sz = GetClientSize();
        const double r = FromDIP(7);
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
        const double pad = FromDIP(10);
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
};

// The row without stems: "Separate stems" and one line beside it; while separating (or queued) the progress and Cancel.
class SepRow : public wxPanel {
public:
    SepRow(IsolatePanel* owner, wxWindow* parent) : wxPanel(parent, wxID_ANY), m_owner(owner)
    {
        SetBackgroundColour(ui::C(ui::pal::bg1));
        m_sep = new ui::Button(this, wxID_ANY, "Separate stems", ui::Icon::None, ui::Button::Kind::Primary);
        m_sep->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_owner->startStemSeparation(); m_owner->syncSeparation(); });
        m_line = new ui::Caption(this, "", ui::pal::text2, ui::Type::Small);
        m_prog = new SepProgress(this);
        m_cancel = new ui::Button(this, wxID_ANY, "Cancel", ui::Icon::None, ui::Button::Kind::Secondary);
        m_cancel->SetToolTip("Stop separating this song (nothing is kept; Separate stems starts it again)");
        m_cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_owner->cancelStemSeparation(); m_owner->syncSeparation(); });
        auto* s = new wxBoxSizer(wxHORIZONTAL);
        s->Add(m_sep, 0, wxALIGN_CENTER_VERTICAL);
        s->Add(m_prog, 1, wxALIGN_CENTER_VERTICAL);
        s->Add(m_cancel, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        s->Add(m_line, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
        SetSizer(s);
        m_prog->Hide();
        m_cancel->Hide();
    }
    ui::Button* sep() const { return m_sep; }
    ui::Button* cancel() const { return m_cancel; }
    SepProgress* progress() const { return m_prog; }
    ui::Caption* line() const { return m_line; }
    // returns true when what is shown changed size
    bool sync()
    {
        const bool running = m_owner->separating(), queued = !running && m_owner->separationQueued();
        bool changed = false;
        auto show = [&](wxWindow* w, bool on) { if (w->IsShown() != on) { w->Show(on); changed = true; } };
        show(m_sep, !running && !queued);
        show(m_prog, running || queued);
        show(m_cancel, running || queued);
        show(m_line, !running && !queued);
        if (running || queued) {
            if (queued)
                m_prog->setState(0.0, {"Starting: reading the song first...", "Starting...", "Starting"});
            else
                m_prog->setState(m_owner->separationProgress(), {m_owner->separationLabel(0), m_owner->separationLabel(1), m_owner->separationLabel(2)});
            ui::SetTip(m_prog, "Splitting this song into stems on this computer; the time left is measured from how fast it goes. "
                               "The song keeps playing meanwhile.");
        } else {
            const auto a = m_owner->separationAction();
            m_sep->Enable(true);   // round 13: always clickable; a click that cannot start says why
            ui::SetTip(m_sep, a == IsolatePanel::SepAction::GetModel
                                  ? "Split this song into stems: the Stems tab opens, where the separation model is downloaded once"
                                  : "Split this song into stems here (once; kept for next time). Then you can listen through one or more of its parts");
            wxString t = m_owner->separationNote();
            if (t.empty()) {
                const bool failed = m_owner->separationAction() == IsolatePanel::SepAction::None && !m_owner->stemsReady();
                t = failed ? wxString("Split the song to listen through its parts")
                           : a == IsolatePanel::SepAction::GetModel ? wxString("To hear one part by itself (the model downloads once)")
                                                                     : wxString("To hear one part by itself (guitar, bass, voice...)");
            }
            if (m_line->GetLabel() != t) { m_line->SetLabel(t); changed = true; }
            m_line->setColor(m_owner->separationNote().empty() ? ui::pal::text2 : ui::pal::accentHi);
        }
        if (changed) Layout();
        return changed;
    }

private:
    IsolatePanel* m_owner;
    ui::Button* m_sep = nullptr;
    ui::Caption* m_line = nullptr;
    SepProgress* m_prog = nullptr;
    ui::Button* m_cancel = nullptr;
};

// ---------------------------------------------------------------------------
// IsolatePanel
// ---------------------------------------------------------------------------
IsolatePanel::IsolatePanel(wxWindow* parent)
    : wxPanel(parent, wxID_ANY), m_filter(std::make_shared<IsolateFilter>()), m_fft(std::make_unique<Fft>(LiveSpectrum::kN)),
      m_fftBuf(size_t(LiveSpectrum::kN)), m_win(size_t(LiveSpectrum::kN))
{
    SetBackgroundColour(ui::C(ui::pal::bg1));
    for (int j = 0; j < LiveSpectrum::kN; ++j) m_win[size_t(j)] = float(0.5 - 0.5 * std::cos(2.0 * kPi * j / LiveSpectrum::kN));
    m_live.db.assign(size_t(LiveSpectrum::kBins), -120.f);
    m_partStems.assign(kParts.size(), nullptr);
    load();
    buildUi();
    // a new song: the whole sound again, listening through the mix (its own box comes back from the song list)
    AppContext::Get().addTrackListener([this](const AudioDataPtr&, const std::string&) { setFresh(true); });
    applyFilterParams();
    AppContext::Get().engine().setSourceFilter(m_filter);
    AppContext::Get().engine().setOutputStage(m_filter->liveStage());   // the box, applied after the FIFO while playing
    syncRefine();
    syncControls();
    syncParts();
    m_timer.Bind(wxEVT_TIMER, &IsolatePanel::onTimer, this);
    m_timer.Start(33);
}

IsolatePanel::~IsolatePanel()
{
    m_timer.Stop();
    AppContext::Get().engine().setOutputStage(nullptr);
    AppContext::Get().engine().setSourceFilter(nullptr);
}

void IsolatePanel::buildUi()
{
    m_map = new FocusMapView(this, this);
    auto* col = new wxPanel(this);
    col->SetBackgroundColour(ui::C(ui::pal::bg1));
    m_col = col;

    // header: the title, Refine, close; the status under it (said once)
    m_title = new ui::Caption(col, "TUNE IN", ui::pal::text, ui::Type::BodyStrong);
    m_title->SetToolTip("Tune in to any sound: draw a box on the map around it, then move and shape the box by ear (I opens and closes)");
    m_refineBtn = new ui::Button(col, wxID_ANY, "Refine", ui::Icon::Sliders, ui::Button::Kind::Toggle);
    m_refineBtn->setDropdown(true);
    m_refineBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setRefineOpen(!m_refineOpen); });
    m_close = new ui::Button(col, wxID_ANY, "", ui::Icon::Close, ui::Button::Kind::Ghost);
    m_close->SetToolTip("Close Tune in (the song plays untouched again; I opens it again)");
    m_close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onClose) onClose(); });
    m_status = new ui::Caption(col, "", ui::pal::text2, ui::Type::Small);

    // listen through: the mix or a separated part (with the stems); else the one separation control
    m_listenLabel = new ui::Caption(col, "Listen through", ui::pal::text2, ui::Type::Small);
    m_listenLabel->SetToolTip("What the box listens to: the whole mix, or one or more separated parts of the song together "
                              "(tick each one you want; your choice, nothing switches by itself)");
    m_partsSizer = new wxBoxSizer(wxHORIZONTAL);   // one row (compact chips): a predictable height
    m_partsSizer->Add(m_listenLabel, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
    for (int i = 0; i <= int(kParts.size()); ++i) {
        // round 15: a part chip is a tick (+ to add it, a check mark when it plays); several play together, so keys the
        // split put partly in Piano and partly in Other can be heard through both. Mix clears the ticks.
        auto* b = new ui::Button(col, wxID_ANY, PartLabel(i), i == 0 ? ui::Icon::None : ui::Icon::Plus, ui::Button::Kind::Chip);
        b->setFont(ui::Font(ui::Type::Small));
        b->setHeight(FromDIP(24));
        if (i > 0) b->setIconSize(FromDIP(9));
        b->setPadX(FromDIP(i == 0 ? 12 : 9));   // seven chips (and the caption) fit the column at 1600 x 900
        b->SetToolTip(i == 0 ? wxString("The box listens to the whole mix (clears the ticked parts)")
                             : wxString::Format("Tick to add the song's separated %s part to what the box listens to; "
                                                "untick to take it out (several parts play together)", kParts[size_t(i - 1)]));
        b->Bind(wxEVT_BUTTON, [this, i](wxCommandEvent&) { if (i == 0) setParts(0); else togglePart(i); });
        m_partBtns.push_back(b);
        m_partsSizer->Add(b, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(2));
    }
    m_sepRow = new SepRow(this, col);

    // the box as values: Low / High (Hz or notes), Left / Right (stereo)
    m_low = new BoxField(this, col, BoxField::Low);
    m_high = new BoxField(this, col, BoxField::High);
    m_left = new BoxField(this, col, BoxField::Left);
    m_right = new BoxField(this, col, BoxField::Right);
    auto label = [&](const char* t, int w) {
        auto* c = new ui::Caption(col, t, ui::pal::text2, ui::Type::Body);
        c->SetMinSize(wxSize(FromDIP(w), -1));
        return c;
    };
    auto* rowA = new wxBoxSizer(wxHORIZONTAL);
    rowA->Add(label("Low", 40), 0, wxALIGN_CENTER_VERTICAL);
    rowA->Add(m_low, 0, wxALIGN_CENTER_VERTICAL);
    rowA->Add(label("High", 36), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
    rowA->Add(m_high, 0, wxALIGN_CENTER_VERTICAL);
    auto* rowB = new wxBoxSizer(wxHORIZONTAL);
    rowB->Add(label("Left", 40), 0, wxALIGN_CENTER_VERTICAL);
    rowB->Add(m_left, 0, wxALIGN_CENTER_VERTICAL);
    rowB->Add(label("Right", 36), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
    rowB->Add(m_right, 0, wxALIGN_CENTER_VERTICAL);
    m_boxRows = new wxBoxSizer(wxVERTICAL);
    m_boxRows->Add(rowA, 0, 0);
    m_boxRows->Add(rowB, 0, wxTOP, FromDIP(5));

    // the rest of the sound
    auto* amt = new wxBoxSizer(wxHORIZONTAL);
    amt->Add(label("Rest", 40), 0, wxALIGN_CENTER_VERTICAL);
    m_amount = new ui::Slider(col, wxID_ANY, int(m_p.amountDb), int(kMinAmountDb), 0, FromDIP(110));
    m_amount->setDefault(-40);
    m_amount->SetToolTip("How loud everything else is, under what you listen through (the mix, or the part): 0 to -60 dB (double-click: -40 dB)");
    amt->Add(m_amount, 1, wxALIGN_CENTER_VERTICAL);
    m_amountText = new ui::Caption(col, "-40 dB", ui::pal::text, ui::Type::BodyStrong);
    m_amountText->SetMinSize(wxSize(FromDIP(50), -1));
    amt->Add(m_amountText, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    m_mute = new ui::Button(col, wxID_ANY, "Mute", ui::Icon::None, ui::Button::Kind::Chip);
    m_mute->SetToolTip("Silence everything outside the box completely");
    amt->Add(m_mute, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));

    // actions: Step back, the whole sound
    m_stepBtn = new ui::Button(col, wxID_ANY, "Step back", ui::Icon::Back, ui::Button::Kind::Secondary);
    m_stepBtn->setHeight(FromDIP(26));
    m_stepBtn->setFont(ui::Font(ui::Type::Small));
    m_stepBtn->SetToolTip("Back to your box before the last change (Backspace on the map)");
    m_stepBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { stepBack(); });
    m_wholeBtn = new ui::Button(col, wxID_ANY, "Whole sound", ui::Icon::Reset, ui::Button::Kind::Secondary);
    m_wholeBtn->setHeight(FromDIP(26));
    m_wholeBtn->setFont(ui::Font(ui::Type::Small));
    m_wholeBtn->SetToolTip("Let everything through again: 20 Hz - 20 kHz, the whole stereo width (Home on the map; Step back undoes it)");
    m_wholeBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { wholeRange(); });
    auto* acts = new wxBoxSizer(wxHORIZONTAL);
    acts->Add(m_stepBtn, 0, wxALIGN_CENTER_VERTICAL);
    acts->Add(m_wholeBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));

    // Refine (collapsed on a fresh install, remembered)
    m_snapSw = new ui::Switch(col, wxID_ANY, "Snap edges to notes");
    m_snapSw->SetToolTip("Box edges land on notes when dragged or stepped (Shift drags freely)");
    m_harmSw = new ui::Switch(col, wxID_ANY, "Keep octaves above");
    m_harmSw->SetToolTip("Also plays your band one, two and three octaves up, softer (-12 dB): the octave overtones of the notes in it");
    m_fullerSw = new ui::Switch(col, wxID_ANY, "Fuller tone");
    m_fullerSw->SetToolTip("Also plays an octave below and above the band, softer (-24 dB)");
    m_onSw = new ui::Switch(col, wxID_ANY, "Tune in on");
    m_onSw->SetToolTip("Off: hear the untouched song, to compare");
    m_removedBtn = new ui::Button(col, wxID_ANY, "Hear removed", ui::Icon::None, ui::Button::Kind::Chip);
    m_removedBtn->SetToolTip("Plays only what the box turns down, to check nothing you want is outside it (click again for the box)");
    m_bigBtn = new ui::Button(col, wxID_ANY, "Bigger map", ui::Icon::None, ui::Button::Kind::Chip);
    m_bigBtn->SetToolTip("The map takes the waveform's room too, for finer placing (click again to go back)");
    auto* r1 = new wxBoxSizer(wxHORIZONTAL);
    r1->Add(m_snapSw, 0, wxALIGN_CENTER_VERTICAL);
    r1->Add(m_harmSw, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    auto* r2 = new wxBoxSizer(wxHORIZONTAL);
    r2->Add(m_fullerSw, 0, wxALIGN_CENTER_VERTICAL);
    r2->Add(m_onSw, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    auto* r3 = new wxBoxSizer(wxHORIZONTAL);
    r3->Add(m_removedBtn, 0, wxALIGN_CENTER_VERTICAL);
    r3->Add(m_bigBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    m_refRows[0] = r1;
    m_refRows[1] = r2;
    m_refRows[2] = r3;
    m_refineSizer = new wxBoxSizer(wxVERTICAL);
    m_refineSizer->Add(r1, 0, 0);
    m_refineSizer->Add(r2, 0, wxTOP, FromDIP(5));
    m_refineSizer->Add(r3, 0, wxTOP, FromDIP(5));

    auto* head = new wxBoxSizer(wxHORIZONTAL);
    head->Add(m_title, 0, wxALIGN_CENTER_VERTICAL);
    head->AddStretchSpacer();
    head->Add(m_refineBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    head->Add(m_close, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    auto* cs = new wxBoxSizer(wxVERTICAL);
    cs->Add(head, 0, wxEXPAND);
    cs->Add(m_status, 0, wxEXPAND | wxTOP, FromDIP(1));
    cs->Add(m_partsSizer, 0, wxEXPAND | wxTOP, FromDIP(6));
    cs->Add(m_sepRow, 0, wxEXPAND | wxTOP, FromDIP(6));
    cs->Add(m_boxRows, 0, wxTOP, FromDIP(6));
    cs->Add(amt, 0, wxEXPAND | wxTOP, FromDIP(6));
    cs->Add(acts, 0, wxTOP, FromDIP(6));
    m_refineItem = cs->Add(m_refineSizer, 0, wxTOP, FromDIP(8));
    cs->AddStretchSpacer();
    // round 13 iteration 2: the column's own sizer holds the main column and, in a short window, Refine beside it
    m_csMain = cs;
    m_colOuter = new wxBoxSizer(wxHORIZONTAL);
    m_colOuter->Add(cs, 1, wxEXPAND);
    col->SetSizer(m_colOuter);
    col->SetMinSize(wxSize(FromDIP(440), -1));
    col->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { e.Skip(); CallAfter([this] { fitParts(); }); });

    auto* s = new wxBoxSizer(wxHORIZONTAL);
    s->Add(m_map, 1, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(6));
    s->AddSpacer(FromDIP(14));
    m_colItem = s->Add(col, 0, wxEXPAND | wxTOP | wxBOTTOM | wxRIGHT, FromDIP(8));
    SetSizer(s);
    m_mainSizer = s;

    m_amount->Bind(wxEVT_SLIDER, [this](wxCommandEvent& e) {
        Params p = m_p;
        p.amountDb = e.GetInt();
        p.mute = false;
        setParams(p);
    });
    m_mute->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { Params p = m_p; p.mute = !p.mute; setParams(p); });
    m_snapSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { setSnap(e.GetInt() != 0); });
    m_harmSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { Params p = m_p; p.harmonics = e.GetInt() != 0; setParams(p); });
    m_fullerSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { Params p = m_p; p.fuller = e.GetInt() != 0; setParams(p); });
    m_onSw->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& e) { setOn(e.GetInt() != 0); });
    m_removedBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setRemoved(!m_p.removed); });
    m_bigBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { setBigMap(!m_bigMap); });
}

// ---------------------------------------------------------------------------
// Settings
// ---------------------------------------------------------------------------
bool IsolatePanel::engagedSettings() const
{
    if (!m_p.on) return false;
    return !(box().whole() && m_p.parts == 0 && !m_p.removed);   // the whole sound through the mix = the untouched song
}

void IsolatePanel::applyFilterParams()
{
    if (m_spotListen) return;   // while a spot is heard on its own the filter plays the spot
    Params q = m_p;
    q.on = engagedSettings();
    q.useStem = m_p.parts != 0 && partsAvailable(m_p.parts);
    // Round 15 iteration 2: the filter holds every part and sums the chosen ones as it reads them: a new set is only
    // a parameter change (nothing is built here)
    IsolateFilter::PartStems ps{};
    for (size_t i = 0; i < ps.size() && i < m_partStems.size(); ++i) ps[i] = m_partStems[i];
    m_filter->setPartStems(ps, m_partOffset, q.useStem ? partsLevel(m_p.parts) : 1.0);
    m_filter->setParams(q);
}

void IsolatePanel::pollGram()
{
    if (m_gramJob.valid() && m_gramJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        m_gram = std::make_shared<const PartGram>(m_gramJob.get());
        if (PartCount(m_p.parts) > 1) applyFilterParams();   // the set's exact level (it was the uncorrelated estimate)
    }
    std::erase_if(m_gramRetired, [](std::future<PartGram>& f) { return f.wait_for(std::chrono::seconds(0)) == std::future_status::ready; });
}

double IsolatePanel::partsLevel(int parts)
{
    const AudioDataPtr mix = AppContext::Get().track();
    if (!parts || !partsAvailable(parts) || !mix) return 1.0;
    if (const int one = SinglePart(parts)) return levelOf(*m_partStems[size_t(one - 1)], m_partOffset, *mix);
    if (m_gram) return m_gram->level(parts);
    double e = 0.0;   // until the pairs are measured: as if the parts did not correlate
    for (int i = 1; i <= int(kParts.size()); ++i)
        if ((parts & PartBit(i)) && m_partStems[size_t(i - 1)]) { const double l = levelOf(*m_partStems[size_t(i - 1)], m_partOffset, *mix); e += l * l; }
    return std::clamp(std::sqrt(e), 1e-6, 1.0);
}

AudioDataPtr IsolatePanel::partsAudio(int parts)
{
    if (!parts || !partsAvailable(parts)) return nullptr;
    if (const int one = SinglePart(parts)) return m_partStems[size_t(one - 1)];
    if (m_sumAudio && m_sumParts == parts) return m_sumAudio;
    // Several parts as one buffer, for measurements (--isolate-apply, the self-test); playback never waits for it.
    auto sum = std::make_shared<AudioData>();
    int64_t frames = 0;
    for (int i = 1; i <= int(kParts.size()); ++i)
        if (parts & PartBit(i)) frames = std::max(frames, m_partStems[size_t(i - 1)]->frames());
    sum->sampleRate = kEngineSampleRate;
    sum->channels = kChannels;
    sum->samples.assign(size_t(frames) * kChannels, 0.f);
    for (int i = 1; i <= int(kParts.size()); ++i) {
        if (!(parts & PartBit(i))) continue;
        const std::vector<float>& x = m_partStems[size_t(i - 1)]->samples;
        float* y = sum->samples.data();
        for (size_t j = 0; j < x.size(); ++j) y[j] += x[j];
    }
    m_sumParts = parts;
    m_sumAudio = std::move(sum);
    return m_sumAudio;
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
    if (!p.panOn) { p.panLo = -1.0; p.panHi = 1.0; }
    p.parts &= kAllParts;
    if (p.parts && !partsAvailable(p.parts)) p.parts = 0;
    p.useStem = p.parts != 0;
    m_p = p;
    if (!box().whole() || p.parts) m_fresh = false;   // a box (or a part) of the player's: no longer the fresh state
    applyFilterParams();
    if (persist) save();
    syncControls();
    if (onChanged) onChanged();
}

void IsolatePanel::setOn(bool on)
{
    if (m_p.on == on) { syncControls(); return; }
    Params p = m_p;
    p.on = on;
    setParams(p, false);
}

Box IsolatePanel::box() const
{
    return Box{m_p.lowHz, m_p.highHz, m_p.panOn ? m_p.panLo : -1.0, m_p.panOn ? m_p.panHi : 1.0};
}

void IsolatePanel::setBox(const Box& in, bool record)
{
    Box b = in;
    b.lowHz = std::clamp(std::min(in.lowHz, in.highHz), kMinHz, kMaxHz);
    b.highHz = std::clamp(std::max(in.lowHz, in.highHz), kMinHz, kMaxHz);
    const double minR = std::exp2(kMinWidthSt / 12.0) * (1.0 - 1e-9);
    if (b.highHz < b.lowHz * minR) {   // at least a semitone wide (around its middle, inside the range)
        const double c = std::sqrt(b.lowHz * b.highHz), h = std::sqrt(minR);
        b.lowHz = std::clamp(c / h, kMinHz, kMaxHz / minR);
        b.highHz = b.lowHz * minR / (1.0 - 1e-9);
    }
    b.panLo = std::clamp(std::min(in.panLo, in.panHi), -1.0, 1.0);
    b.panHi = std::clamp(std::max(in.panLo, in.panHi), -1.0, 1.0);
    if (b.panHi - b.panLo < kMinPanWidth - 1e-9) {
        const double c = 0.5 * (b.panLo + b.panHi);
        b.panLo = std::clamp(c - kMinPanWidth / 2, -1.0, 1.0 - kMinPanWidth);
        b.panHi = b.panLo + kMinPanWidth;
    }
    if (record) pushHistory(true);
    Params p = m_p;
    p.lowHz = b.lowHz;
    p.highHz = b.highHz;
    p.panOn = !(b.panLo <= -1.0 && b.panHi >= 1.0);
    p.panLo = p.panOn ? b.panLo : -1.0;
    p.panHi = p.panOn ? b.panHi : 1.0;
    p.on = true;
    m_fresh = false;
    setParams(p, false);
    if (m_map) m_map->Refresh(false);
}

void IsolatePanel::pushHistory(bool force)
{
    if (m_inGesture) return;   // a drag: its start was recorded
    const long long now = NowMs();
    const bool burst = !force && m_lastStepMs > 0 && now - m_lastStepMs < kBurstMs;
    m_lastStepMs = force ? 0 : now;
    if (burst) return;
    const Box b = box();
    if (!m_history.empty() && m_history.back() == b) return;
    m_history.push_back(b);
    if (m_history.size() > kMaxHistory) m_history.erase(m_history.begin());
}

void IsolatePanel::beginGesture()
{
    m_inGesture = true;
    m_gestureStart = box();
    m_lastStepMs = 0;
}

void IsolatePanel::endGesture()
{
    if (!m_inGesture) return;
    m_inGesture = false;
    if (!(box() == m_gestureStart) && (m_history.empty() || !(m_history.back() == m_gestureStart))) {
        m_history.push_back(m_gestureStart);
        if (m_history.size() > kMaxHistory) m_history.erase(m_history.begin());
    }
    syncControls();
}

bool IsolatePanel::stepBack()
{
    if (m_history.empty()) return false;
    Box b = m_history.back();
    m_history.pop_back();
    m_lastStepMs = 0;
    setBox(b, false);
    Log("isolate: Step back to %s - %s, %s .. %s", FormatHz(b.lowHz).c_str(), FormatHz(b.highHz).c_str(), FormatPan(b.panLo).c_str(),
        FormatPan(b.panHi).c_str());
    return true;
}

void IsolatePanel::wholeRange()
{
    if (box().whole()) return;
    setBox(Box{}, true);
}

void IsolatePanel::setLiveDrag(bool on)
{
    m_liveDrag = on;
    if (!on) syncControls();
}

void IsolatePanel::setSnap(bool on)
{
    m_snap = on;
    if (m_snapSw) m_snapSw->SetValue(on);
    save();
}

double IsolatePanel::snapHz(double hz) const
{
    if (!m_snap) return hz;
    return std::clamp(HzOfMidi(std::round(MidiOf(hz))), kMinHz, kMaxHz);
}

void IsolatePanel::moveCenter(double st)
{
    Box b = box();
    if (b.lowHz <= kMinHz * 1.0001 && b.highHz >= kMaxHz * 0.9999) return;   // the whole band has nowhere to move
    double r = std::exp2(st / 12.0);
    r = std::clamp(r, kMinHz / b.lowHz, kMaxHz / b.highHz);
    double lo = b.lowHz * r;
    if (m_snap && std::abs(st - std::round(st)) < 1e-9) {
        const double s = snapHz(lo);
        r = std::clamp(s / b.lowHz, kMinHz / b.lowHz, kMaxHz / b.highHz);
        lo = b.lowHz * r;
    }
    b.highHz = b.highHz * r;
    b.lowHz = lo;
    pushHistory();
    setBox(b, false);
}

void IsolatePanel::changeWidth(double st)
{
    Box b = box();
    const double c = b.centerHz();
    const double w = std::clamp(b.widthSt() + st, kMinWidthSt, 12.0 * std::log2(kMaxHz / kMinHz));
    double lo = c * std::exp2(-w / 24.0), hi = c * std::exp2(w / 24.0);
    if (lo < kMinHz) { hi *= kMinHz / lo; lo = kMinHz; }
    if (hi > kMaxHz) { lo *= kMaxHz / hi; hi = kMaxHz; }
    b.lowHz = std::max(kMinHz, lo);
    b.highHz = std::min(kMaxHz, hi);
    pushHistory();
    setBox(b, false);
}

void IsolatePanel::movePan(double d)
{
    Box b = box();
    if (b.panLo <= -1.0 && b.panHi >= 1.0) return;   // the whole width has nowhere to move
    d = std::clamp(d, -1.0 - b.panLo, 1.0 - b.panHi);
    b.panLo = std::round((b.panLo + d) * 1000.0) / 1000.0;
    b.panHi = std::round((b.panHi + d) * 1000.0) / 1000.0;
    pushHistory();
    setBox(b, false);
}

void IsolatePanel::changePanWidth(double d)
{
    Box b = box();
    const double c = b.panCenter();
    const double w = std::clamp(b.panWidth() + d, kMinPanWidth, 2.0);
    double lo = c - w / 2, hi = c + w / 2;
    if (lo < -1.0) { hi += -1.0 - lo; lo = -1.0; }
    if (hi > 1.0) { lo -= hi - 1.0; hi = 1.0; }
    b.panLo = std::round(std::max(-1.0, lo) * 1000.0) / 1000.0;
    b.panHi = std::round(std::min(1.0, hi) * 1000.0) / 1000.0;
    pushHistory();
    setBox(b, false);
}

bool IsolatePanel::sendMapKey(int k, bool shift, bool ctrl, bool alt)
{
    const double st = ctrl ? 12.0 : shift ? 0.05 : 1.0;
    const double ps = ctrl ? 0.25 : shift ? 0.01 : 0.05;
    const bool left = k == WXK_LEFT || k == WXK_NUMPAD_LEFT, right = k == WXK_RIGHT || k == WXK_NUMPAD_RIGHT;
    const bool up = k == WXK_UP || k == WXK_NUMPAD_UP, down = k == WXK_DOWN || k == WXK_NUMPAD_DOWN;
    if (left || right) {
        if (alt) changeWidth(right ? st : -st);
        else moveCenter(right ? st : -st);
        return true;
    }
    if (up || down) {
        if (alt) return false;   // Alt+Up / Alt+Down stay the song list's keys
        movePan(up ? -ps : ps);  // up = toward the left (the top of the map)
        return true;
    }
    if (!alt && (k == '+' || k == '=' || k == WXK_NUMPAD_ADD)) { changeWidth(st); return true; }
    if (!alt && (k == '-' || k == '_' || k == WXK_NUMPAD_SUBTRACT)) { changeWidth(-st); return true; }
    if (k == WXK_PAGEUP || k == WXK_PAGEDOWN) { changePanWidth(k == WXK_PAGEUP ? ps : -ps); return true; }
    if (k == WXK_BACK && !ctrl && !alt) return stepBack() || true;
    if (k == WXK_HOME && !ctrl && !alt) { wholeRange(); return true; }
    return false;
}

void IsolatePanel::mapWheel(int steps, bool shift, bool ctrl, bool alt, bool overPan)
{
    const double st = ctrl ? 12.0 : shift ? 0.05 : 1.0;
    const double ps = ctrl ? 0.25 : shift ? 0.01 : 0.05;
    if (overPan) {
        if (alt) changePanWidth(steps * ps);
        else movePan(-steps * ps);   // wheel up = toward the left (the top)
    } else {
        if (alt) changeWidth(steps * st);
        else moveCenter(steps * st);
    }
}

// ---------------------------------------------------------------------------
// Listen through
// ---------------------------------------------------------------------------
bool IsolatePanel::partAvailable(int part) const
{
    if (part == 0) return true;
    return part > 0 && size_t(part) <= m_partStems.size() && m_partStems[size_t(part - 1)] != nullptr;
}

bool IsolatePanel::partsAvailable(int parts) const
{
    if (parts & ~kAllParts) return false;
    for (int i = 1; i <= int(kParts.size()); ++i)
        if ((parts & PartBit(i)) && !partAvailable(i)) return false;
    return true;
}

std::vector<int> IsolatePanel::availableParts() const
{
    std::vector<int> v;
    for (int i = 1; i <= int(kParts.size()); ++i) if (partAvailable(i)) v.push_back(i);
    return v;
}

ui::Button* IsolatePanel::partButton(int part) const
{
    return part >= 0 && size_t(part) < m_partBtns.size() ? m_partBtns[size_t(part)] : nullptr;
}

bool IsolatePanel::setParts(int parts)
{
    if (!partsAvailable(parts)) return false;
    Params p = m_p;
    p.parts = parts;
    p.on = true;
    m_partsNote = false;
    setParams(p, false);
    requestMap();
    Log("isolate: listening through %s", PartsLabel(parts).c_str());
    return true;
}

bool IsolatePanel::togglePart(int part)
{
    if (part <= 0 || !partAvailable(part)) return false;
    return setParts(m_p.parts ^ PartBit(part));
}

namespace {
constexpr double kEmptyPartLevel = 1e-3;      // -60 dB under the mix over the song ...
constexpr double kEmptyPartPresence = 0.05;    // ... or within 60 dB of the mix in fewer than 1 in 20 of its seconds (or 2 s)
} // namespace

bool IsolatePanel::emptyPart(const AudioData& stem, int64_t offset, const AudioData& mix)
{
    for (const auto& [st, mx, off, level, empty] : m_emptyOf)
        if (st == &stem && mx == &mix && off == offset) return empty;
    const double level = PartLevel(stem, offset, mix);
    const bool empty = level < kEmptyPartLevel || PartPresence(stem, offset, mix) < kEmptyPartPresence;
    if (m_emptyOf.size() > 32) m_emptyOf.clear();
    m_emptyOf.emplace_back(&stem, &mix, offset, level, empty);
    return empty;
}

double IsolatePanel::levelOf(const AudioData& stem, int64_t offset, const AudioData& mix)
{
    emptyPart(stem, offset, mix);
    for (const auto& [st, mx, off, level, empty] : m_emptyOf)
        if (st == &stem && mx == &mix && off == offset) return level;
    return 1.0;
}

void IsolatePanel::refreshStems()
{
    std::vector<AudioDataPtr> parts(kParts.size());
    int64_t offset = 0;
    const void* mixerId = nullptr;
    if (m_stems && m_stems->phase() == StemsPanel::Phase::Ready && !m_stems->stemsStale()) {
        if (auto mx = m_stems->mixer()) {
            mixerId = mx.get();
            offset = mx->stemOffset();
            const AudioDataPtr mix = AppContext::Get().track();
            for (int i = 0; i < mx->stemCount(); ++i) {
                const int idx = PartIndex(mx->name(i));
                if (idx <= 0 || !mx->stem(i)) continue;
                // round 13 iteration 2: a part the split found next to nothing for (more than 60 dB under the mix, or that
                // loud only in one second, or in fewer than 1 in 20) is empty for listening: it is not offered (what played was the rest of the mix)
                if (mix && emptyPart(*mx->stem(i), offset, *mix)) continue;
                parts[size_t(idx - 1)] = mx->stem(i);
            }
        }
    }
    const void* track = AppContext::Get().track().get();
    if (track != m_stemTrack) { m_stemTrack = track; m_sawNoStems = false; m_partsNote = false; }
    bool had = false, has = false;
    for (const auto& a : m_partStems) had = had || bool(a);
    for (const auto& a : parts) has = has || bool(a);
    if (parts != m_partStems || offset != m_partOffset || mixerId != m_stemsFor) {
        m_partStems = parts;
        m_partOffset = offset;
        m_stemsFor = mixerId;
        if (has && !had && m_sawNoStems) {
            // the separation finished while this song was open: the parts become available in the choice; the source does
            // NOT change (the player chooses)
            m_partsNote = true;
            m_partsNoteUntil = SteadyNow() + kPartsNoteSec;
            Log("isolate: the stems are ready: the parts are offered under Listen through (the source stays %s)", PartsLabel(m_p.parts).c_str());
        }
        syncControls();   // round 13 iteration 2: the status line shows the note now (it was only set before)
        m_sumAudio.reset();   // the stems changed: a sum is built again from the new ones (measurements only)
        m_sumParts = 0;
        // every pair of the new parts measured on a worker thread (a 4-minute song: well under a second); until then a
        // set's level is estimated, then corrected without a step anyone hears (the rest level by a fraction of a dB)
        m_gram.reset();
        if (m_gramJob.valid()) m_gramRetired.push_back(std::move(m_gramJob));
        const AudioDataPtr gmix = AppContext::Get().track();
        int count = 0;
        std::array<AudioDataPtr, kParts.size()> gs{};
        for (size_t i = 0; i < gs.size() && i < parts.size(); ++i) { gs[i] = parts[i]; count += parts[i] ? 1 : 0; }
        if (gmix && count > 1)
            m_gramJob = std::async(std::launch::async, [gs, gmix, offset] { return MeasurePartGram(gs, offset, *gmix); });
        if (m_p.parts && !partsAvailable(m_p.parts)) {   // the parts went away (another song, an edit): the mix
            Params p = m_p;
            p.parts = 0;
            setParams(p, false);
        } else {
            applyFilterParams();
        }
        syncParts();
        requestMap();
    }
    if (m_stems && !has) {
        const auto ph = m_stems->phase();
        if (ph == StemsPanel::Phase::NotSeparated || ph == StemsPanel::Phase::Separating || ph == StemsPanel::Phase::Failed) m_sawNoStems = true;
    }
    if (m_partsNote && SteadyNow() > m_partsNoteUntil) { m_partsNote = false; syncControls(); }
}

void IsolatePanel::markPart(size_t i)
{
    // Mix lit when nothing is ticked; a part chip shows + (add it) or a check mark (it plays)
    ui::Button* b = m_partBtns[i];
    const bool on = i == 0 ? m_p.parts == 0 : (m_p.parts & PartBit(int(i))) != 0;
    if (b->checked() != on) b->setChecked(on);
    if (i > 0) {
        const ui::Icon ic = on ? ui::Icon::Check : ui::Icon::Plus;
        if (b->icon() != ic) b->setIcon(ic);
    }
}

void IsolatePanel::syncParts()
{
    if (m_partBtns.empty()) return;
    const bool stems = stemsReady();
    bool relayout = false;
    auto show = [&](wxWindow* w, bool on) { if (w->IsShown() != on) { w->Show(on); relayout = true; } };
    show(m_listenLabel, stems);
    for (size_t i = 0; i < m_partBtns.size(); ++i) {
        show(m_partBtns[i], stems && partAvailable(int(i)));
        markPart(i);
    }
    show(m_sepRow, !stems);
    if (m_sepRow->IsShown() && m_sepRow->sync()) relayout = true;
    if (relayout && !m_liveDrag) {
        m_col->Layout();
        Layout();
        fitToContent();
    }
    fitParts();
}

void IsolatePanel::fitParts()
{
    // Every chip keeps its full size: when the row is wider than the column, the "Listen through" caption goes (its
    // tooltip and the chips' own say what they are) instead of a chip being squeezed under its label.
    if (!m_col || !m_listenLabel || m_partBtns.empty() || !stemsReady()) return;
    int need = m_listenLabel->GetBestSize().x + FromDIP(6);
    for (ui::Button* b : m_partBtns)
        if (b->IsShown()) need += b->GetBestSize().x + FromDIP(2);
    const bool label = need <= m_col->GetClientSize().x;
    if (m_listenLabel->IsShown() != label) {
        m_listenLabel->Show(label);
        m_col->Layout();
    }
}

void IsolatePanel::fitToContent()
{
    if (onLayoutWanted) onLayoutWanted();
}

// ---------------------------------------------------------------------------
// The map
// ---------------------------------------------------------------------------
bool IsolatePanel::mapRequest(EnergyRequest& r) const
{
    const AudioDataPtr track = AppContext::Get().track();
    if (!track || track->frames() <= 0) return false;
    const int64_t len = track->frames();
    int64_t a = 0, b = len;
    std::string what = "song";
    auto* pp = dynamic_cast<PracticePanel*>(GetParent());
    WaveformPanel* w = pp ? pp->waveform() : nullptr;
    if (pp && pp->loopControls() && pp->loopControls()->hasRegion() && pp->loopControls()->loopB() > pp->loopControls()->loopA()) {
        a = pp->loopControls()->loopA();
        b = pp->loopControls()->loopB();
        what = "loop";
    } else if (w && w->hasSelection() && w->selectionEnd() > w->selectionStart()) {
        a = w->selectionStart();
        b = w->selectionEnd();
        what = "selection";
    }
    r.a = std::clamp<int64_t>(a, 0, len);
    r.b = std::clamp<int64_t>(b, 0, len);
    r.range = what;
    if (m_p.parts && partsAvailable(m_p.parts)) {
        // the chosen parts, summed by the map builder as it reads them (round 15 iteration 2)
        for (int i = 1; i <= int(kParts.size()); ++i) {
            if (!(m_p.parts & PartBit(i)) || !m_partStems[size_t(i - 1)]) continue;
            if (!r.audio) r.audio = m_partStems[size_t(i - 1)];
            else r.more.push_back(m_partStems[size_t(i - 1)]);
        }
        r.offset = m_partOffset;
        r.source = PartsName(m_p.parts);
    } else {
        r.audio = track;
        r.offset = 0;
        r.source = "mix";
    }
    return r.b - r.a > 2048;
}

void IsolatePanel::requestMap()
{
    EnergyRequest r;
    if (mapRequest(r)) m_mapBuilder.request(r);
}

std::shared_ptr<const EnergyMap> IsolatePanel::buildMapNow()
{
    EnergyRequest r;
    if (!mapRequest(r)) return nullptr;
    auto m = m_mapBuilder.buildNow(r);
    m_mapSeen = m_mapBuilder.serial();
    if (m_map) m_map->mapChanged();
    return m;
}

void IsolatePanel::focusMap() { m_map->SetFocus(); m_map->Refresh(false); }

void IsolatePanel::startSpotListen(double hz, double pan)
{
    m_spotListen = true;
    auto& eng = AppContext::Get().engine();
    m_audStartedPlay = !eng.isPlaying();
    moveSpotListen(hz, pan);
    if (m_audStartedPlay) eng.play();
    syncControls();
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
    q.useStem = m_p.parts != 0 && partsAvailable(m_p.parts);
    m_filter->setParams(q);
    if (m_map) m_map->Refresh(false);
}

void IsolatePanel::stopSpotListen()
{
    if (!m_spotListen) return;
    m_spotListen = false;
    applyFilterParams();
    if (m_audStartedPlay) AppContext::Get().engine().pause();
    m_audStartedPlay = false;
    if (m_map) m_map->Refresh(false);
    syncControls();
}

void IsolatePanel::setRemoved(bool on)
{
    Params p = m_p;
    p.removed = on;
    if (on) p.on = true;
    setParams(p, false);
    if (m_map) m_map->Refresh(false);
}

void IsolatePanel::setBigMap(bool on)
{
    if (on && m_refineOpen && GetParent() && GetParent()->GetClientSize().y < GetParent()->FromDIP(640)) {
        m_refineOpen = false;   // a short window: the Bigger map and the open Refine group leave each other
        syncRefine();
    }
    m_bigMap = on;
    if (m_bigBtn) m_bigBtn->setChecked(on);
    if (onLayoutWanted) onLayoutWanted();
    Refresh(false);
}

void IsolatePanel::setFresh(bool on)
{
    m_fresh = on;
    if (!on) return;
    m_history.clear();
    m_lastStepMs = 0;
    if (m_spotListen) stopSpotListen();
    Params p = m_p;
    p.lowHz = kMinHz;
    p.highHz = kMaxHz;
    p.panOn = false;
    p.panLo = -1.0;
    p.panHi = 1.0;
    p.parts = 0;
    p.removed = false;
    setParams(p, false);
    m_partsNote = false;
    m_sepNote.clear();
    requestMap();
}

// ---------------------------------------------------------------------------
// Layout, Refine, status
// ---------------------------------------------------------------------------
void IsolatePanel::setCompact(bool compact)
{
    // the Practice tab shows its windows recursively (ShowItems) before it calls this: hide again what this state hides
    syncParts();
    syncRefine();
    if (compact == m_compact) { m_col->Layout(); Layout(); return; }
    m_compact = compact;
    placeRefine(compact);
    // short window: Low / High and Left / Right side by side
    if (m_boxRows) {
        m_boxRows->SetOrientation(compact ? wxHORIZONTAL : wxVERTICAL);
        if (wxSizerItem* it = m_boxRows->GetItem(size_t(1))) {
            it->SetFlag(compact ? wxLEFT : wxTOP);
            it->SetBorder(FromDIP(compact ? 14 : 5));
        }
    }
    sizeColumn();
    syncControls();
    m_col->Layout();
    Layout();
}

void IsolatePanel::placeRefine(bool side)
{
    // Round 13 iteration 2: in a short window (1280 x 720) the open Refine group stands beside the tuning controls, one
    // item per line, instead of under them: the panel keeps its height, so the waveform, the ruler and the loop lane stay
    // (round 12 gave the open group the waveform's room). In a tall window it sits under them, two per line.
    if (!m_refineSizer || !m_colOuter || !m_csMain || side == m_refineSide) return;
    if (m_refineSide) m_colOuter->Detach(m_refineSizer);
    else m_csMain->Detach(m_refineSizer);
    for (wxBoxSizer* r : m_refRows) {
        if (!r) continue;
        r->SetOrientation(side ? wxVERTICAL : wxHORIZONTAL);
        if (wxSizerItem* a = r->GetItem(size_t(0))) a->SetFlag(side ? 0 : wxALIGN_CENTER_VERTICAL);
        if (wxSizerItem* b = r->GetItem(size_t(1))) {
            const bool chip = b->GetWindow() == m_bigBtn;
            b->SetFlag(side ? wxTOP : (wxALIGN_CENTER_VERTICAL | wxLEFT));
            b->SetBorder(FromDIP(side ? 3 : (chip ? 4 : 14)));
        }
    }
    if (wxSizerItem* it = m_refineSizer->GetItem(size_t(1))) it->SetBorder(FromDIP(side ? 3 : 5));
    if (wxSizerItem* it = m_refineSizer->GetItem(size_t(2))) it->SetBorder(FromDIP(side ? 5 : 5));
    for (ui::Button* b : {m_removedBtn, m_bigBtn})
        if (b) b->setHeight(side ? FromDIP(24) : 0);
    if (side) m_refineItem = m_colOuter->Add(m_refineSizer, 0, wxLEFT | wxTOP, FromDIP(16));
    else m_refineItem = m_csMain->Insert(m_csMain->GetItemCount() - 1, m_refineSizer, 0, wxTOP, FromDIP(8));
    m_refineSide = side;
    if (m_refineItem) m_refineItem->Show(m_refineOpen);
    sizeColumn();
}

void IsolatePanel::sizeColumn()
{
    // the column's minimum width: the tuning controls, plus the Refine group when it stands beside them and is open
    if (!m_col) return;
    int w = FromDIP(m_compact ? 520 : 440);
    if (m_refineSide && m_refineOpen && m_refineSizer) w += m_refineSizer->CalcMin().x + FromDIP(16);
    m_col->SetMinSize(wxSize(w, -1));
}

void IsolatePanel::setRefineOpen(bool open)
{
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
    if (onLayoutWanted) onLayoutWanted();
    else { m_col->Layout(); Layout(); }
    Refresh(false);
}

void IsolatePanel::syncRefine()
{
    if (!m_refineItem || !m_refineSizer) return;
    m_refineSizer->ShowItems(m_refineOpen);
    m_refineItem->Show(m_refineOpen);
    sizeColumn();
    if (m_refineBtn) {
        m_refineBtn->setChecked(m_refineOpen);
        ui::SetTip(m_refineBtn, m_refineOpen ? "Hide the Refine group" : "More: snap to notes, keep octaves, fuller tone, Hear removed, Bigger map, on / off");
    }
    if (m_col) m_col->Layout();
}

wxString IsolatePanel::statusText() const
{
    const Box b = box();
    const wxString rest = m_p.mute ? wxString("muted") : wxString::Format("at %+.0f dB", m_p.amountDb);
    // more than two parts: "3 separated parts" (the chips show which), so the line stays on one row of the column
    const wxString part = !m_p.parts ? wxString()
                          : PartCount(m_p.parts) > 2 ? wxString::Format("%d", PartCount(m_p.parts))
                                                     : wxString::FromUTF8(PartsLabel(m_p.parts)).Lower();
    const wxString what = PartCount(m_p.parts) > 2 ? part + " separated parts" : "the separated " + part;
    if (m_spotListen) return "You hear only the spot under the pointer";
    if (!m_p.on) return "Off: you hear the song untouched";
    if (m_p.removed) return "Hear removed: you hear everything except the box";
    if (b.whole() && m_p.parts == 0) return "You hear the whole sound. Drag a box on the map around what you want";
    if (b.whole()) return "You hear " + what + ", the rest " + rest + " under it";
    if (m_p.parts) return "You hear " + what + " inside the box, the rest " + rest + " under it";
    return "You hear the box, the rest of the mix " + rest;
}

void IsolatePanel::syncControls()
{
    if (!m_status) return;
    if (m_low) { m_low->show(); m_high->show(); m_left->show(); m_right->show(); }
    if (m_amount && m_amount->GetValue() != int(std::lround(m_p.amountDb))) m_amount->SetValue(int(std::lround(m_p.amountDb)));
    if (m_amountText) {
        const wxString t = m_p.mute ? wxString("Muted") : wxString::Format("%d dB", int(std::lround(m_p.amountDb)));
        if (m_amountText->GetLabel() != t) m_amountText->SetLabel(t);
    }
    if (m_mute) m_mute->setChecked(m_p.mute);
    if (m_snapSw && m_snapSw->GetValue() != m_snap) m_snapSw->SetValue(m_snap);
    if (m_harmSw && m_harmSw->GetValue() != m_p.harmonics) m_harmSw->SetValue(m_p.harmonics);
    if (m_fullerSw && m_fullerSw->GetValue() != m_p.fuller) m_fullerSw->SetValue(m_p.fuller);
    if (m_onSw && m_onSw->GetValue() != m_p.on) m_onSw->SetValue(m_p.on);
    if (m_removedBtn) m_removedBtn->setChecked(m_p.removed);
    if (m_bigBtn) m_bigBtn->setChecked(m_bigMap);
    if (m_stepBtn) m_stepBtn->Enable(canStepBack());
    if (m_wholeBtn) m_wholeBtn->Enable(!box().whole());
    for (size_t i = 0; i < m_partBtns.size(); ++i) markPart(i);
    wxString st = statusText();
    if (m_partsNote) st = "Stems ready: tick one or more parts under Listen through";
    if (m_status->GetLabel() != st) m_status->SetLabel(st);
    m_status->setColor(m_partsNote ? ui::pal::accentHi : ui::pal::text2);
    ui::SetTip(m_status, st);
    if (m_map) m_map->Refresh(false);
}

std::vector<std::pair<wxWindow*, std::string>> IsolatePanel::controlPlaces() const
{
    std::vector<wxWindow*> outside = {m_close, m_refineBtn, m_low, m_high, m_left, m_right, m_amount, m_mute, m_stepBtn, m_wholeBtn,
                                      m_sepRow ? m_sepRow->sep() : nullptr, m_sepRow ? m_sepRow->progress() : nullptr,
                                      m_sepRow ? m_sepRow->cancel() : nullptr, m_map};
    for (ui::Button* b : m_partBtns) outside.push_back(b);
    std::vector<wxWindow*> refine = {m_snapSw, m_harmSw, m_fullerSw, m_onSw, m_removedBtn, m_bigBtn};
    std::vector<std::pair<wxWindow*, std::string>> out;
    for (wxWindow* w : outside) if (w) out.push_back({w, !w->IsShownOnScreen() ? "hidden" : "visible"});
    for (wxWindow* w : refine) if (w) out.push_back({w, !w->IsShownOnScreen() ? "hidden" : "refine"});
    return out;
}

std::string IsolatePanel::controlName(wxWindow* w) const
{
    const std::pair<wxWindow*, const char*> names[] = {
        {m_close, "Close"}, {m_refineBtn, "Refine"}, {m_low, "Low"}, {m_high, "High"}, {m_left, "Left"}, {m_right, "Right"},
        {m_amount, "Rest"}, {m_mute, "Mute"}, {m_stepBtn, "Step back"}, {m_wholeBtn, "Whole sound"}, {m_snapSw, "Snap edges to notes"},
        {m_harmSw, "Keep octaves above"}, {m_fullerSw, "Fuller tone"}, {m_onSw, "Tune in on"}, {m_removedBtn, "Hear removed"},
        {m_bigBtn, "Bigger map"}, {m_map, "Map"}};
    for (const auto& [p, n] : names)
        if (p == w) return n;
    for (size_t i = 0; i < m_partBtns.size(); ++i)
        if (m_partBtns[i] == w) return std::string("Listen through: ") + PartLabel(int(i));
    if (m_sepRow) {
        if (w == m_sepRow->sep()) return "Separate stems";
        if (w == m_sepRow->progress()) return "Separation progress";
        if (w == m_sepRow->cancel()) return "Cancel";
    }
    return std::string(w->GetLabel().utf8_string());
}

wxWindow* IsolatePanel::controlByName(const std::string& name) const
{
    for (const auto& [w, place] : controlPlaces())
        if (controlName(w) == name) return w;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Persistence: the sound settings only (the box is never kept across sessions)
// ---------------------------------------------------------------------------
void IsolatePanel::save() const
{
    if (!m_persist) return;
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return;
    c->Write("/isolate/amount", m_p.amountDb);
    c->Write("/isolate/mute", m_p.mute);
    c->Write("/isolate/fuller", m_p.fuller);
    c->Write("/isolate/octaves", m_p.harmonics);
    c->Write("/isolate/snapNotes", m_snap);
}

void IsolatePanel::load()
{
    wxConfigBase* c = wxConfigBase::Get();
    if (!c) return;
    Params p;
    c->Read("/isolate/amount", &p.amountDb, p.amountDb);
    c->Read("/isolate/mute", &p.mute, p.mute);
    c->Read("/isolate/fuller", &p.fuller, p.fuller);
    c->Read("/isolate/octaves", &p.harmonics, p.harmonics);
    c->Read("/isolate/snapNotes", &m_snap, false);   // round 13: off by default (round 12's "/isolate/snap" was on by default)
    c->Read("/isolate/refine", &m_refineOpen, false);
    p.on = false;   // Tune in always starts off
    m_p = p;
}

void IsolatePanel::useDefaults()
{
    m_persist = false;
    m_snap = false;
    Params p;
    p.on = m_p.on;
    setParams(p, false);
    m_bigMap = false;
    setFresh(true);
}

// ---------------------------------------------------------------------------
// Live spectrum and the timer
// ---------------------------------------------------------------------------
void IsolatePanel::analyzeNow()
{
    auto& app = AppContext::Get();
    AudioDataPtr track = app.track();
    int64_t off = 0;
    std::vector<const AudioData*> more;   // several parts: summed as they are read
    if (m_p.parts && partsAvailable(m_p.parts)) {
        AudioDataPtr first;
        for (int i = 1; i <= int(kParts.size()); ++i) {
            if (!(m_p.parts & PartBit(i)) || !m_partStems[size_t(i - 1)]) continue;
            if (!first) first = m_partStems[size_t(i - 1)];
            else more.push_back(m_partStems[size_t(i - 1)].get());
        }
        if (first) { track = first; off = m_partOffset; }
    }
    if (!track || track->frames() <= 0) { m_live.valid = false; return; }
    const int64_t pos = app.engine().position();
    const bool moving = pos != m_lastPos;
    m_lastPos = pos;
    m_live.pos = pos;
    const int N = LiveSpectrum::kN;
    const int64_t len = track->frames();
    const float* s = track->samples.data();
    const int nf = moving && m_live.valid ? 1 : 5;
    std::vector<double> pw(size_t(LiveSpectrum::kBins), 0.0);
    for (int f = 0; f < nf; ++f) {
        const int64_t start = pos - off - N / 2 + int64_t(f - nf / 2) * (N / 4);
        for (int j = 0; j < N; ++j) {
            const int64_t p = start + j;
            float l = 0, r = 0;
            if (p >= 0 && p < len) { l = s[2 * p]; r = s[2 * p + 1]; }
            for (const AudioData* x : more)
                if (p >= 0 && p < x->frames()) { l += x->samples[size_t(2 * p)]; r += x->samples[size_t(2 * p + 1)]; }
            m_fftBuf[size_t(j)] = {m_win[size_t(j)] * l, m_win[size_t(j)] * r};
        }
        m_fft->forward(m_fftBuf.data());
        for (int b = 0; b < LiveSpectrum::kBins; ++b) {
            const std::complex<float> zb = m_fftBuf[size_t(b)], zm = std::conj(m_fftBuf[size_t((N - b) % N)]);
            pw[size_t(b)] += (std::norm(0.5f * (zb + zm)) + std::norm(std::complex<float>(0.f, -0.5f) * (zb - zm))) / nf;
        }
    }
    const double norm = 4.0 / N;
    m_live.sampleRate = track->sampleRate > 0 ? track->sampleRate : kEngineSampleRate;
    for (int b = 0; b < LiveSpectrum::kBins; ++b) {
        const double amp = std::sqrt(0.5 * pw[size_t(b)]) * norm;
        const float db = float(20.0 * std::log10(std::max(1e-9, amp)));
        m_live.db[size_t(b)] = moving && m_live.valid ? std::max(db, m_live.db[size_t(b)] - 3.0f) : db;
    }
    m_live.valid = true;
}

void IsolatePanel::tick()
{
    refreshStems();
    pollGram();
    syncSeparation();
    writeLiveReport();
    if (!IsShownOnScreen()) {
        if (m_p.removed) setRemoved(false);   // the listening check ends with the panel
        if (m_spotListen) stopSpotListen();
        return;
    }
    requestMap();
    if (m_mapBuilder.serial() != m_mapSeen) {
        m_mapSeen = m_mapBuilder.serial();
        m_map->mapChanged();
    }
    const int64_t pos = AppContext::Get().engine().position();
    if (pos != m_lastPos || !m_live.valid) {
        analyzeNow();
        m_map->Refresh(false);
    }
}

void IsolatePanel::onTimer(wxTimerEvent&) { tick(); }

// ---------------------------------------------------------------------------
// The separation (round 10 / 12, round 13: every click starts it or says why not)
// ---------------------------------------------------------------------------
bool IsolatePanel::stemsPending() const
{
    if (!m_stems || !AppContext::Get().track()) return false;
    const auto ph = m_stems->phase();
    return (ph == StemsPanel::Phase::Hashing && !m_stems->separationPending()) || ph == StemsPanel::Phase::Loading;
}

bool IsolatePanel::separating() const { return m_stems && m_stems->phase() == StemsPanel::Phase::Separating; }
double IsolatePanel::separationProgress() const { return m_stems ? std::clamp(m_stems->separationProgress(), 0.0, 1.0) : 0.0; }
bool IsolatePanel::separationQueued() const
{
    return m_stems && m_stems->phase() == StemsPanel::Phase::Hashing && m_stems->separationPending();
}

IsolatePanel::SepAction IsolatePanel::separationAction() const
{
    if (!m_stems || !AppContext::Get().track() || stemsReady()) return SepAction::None;
    static long long lastMs = 0;
    static SepAction last = SepAction::None;
    static std::string lastModel;
    const long long now = NowMs();
    const std::string key = m_stems->model() + "/" + std::to_string(m_stems->shifts());
    if (now - lastMs < 1000 && lastModel == key) return last;
    lastMs = now;
    lastModel = key;
    bool have = true;
    for (const sep::ModelSpec* m : sep::RecipeModels(m_stems->model(), m_stems->shifts()))
        if (!sep::ModelStore::Ready(*m) && sep::ModelStore::FindLocalCheckpoint(*m).empty()) have = false;
    last = have ? SepAction::Start : SepAction::GetModel;
    return last;
}

wxString IsolatePanel::separationNote() const
{
    if (m_sepNote.empty() || SteadyNow() > m_sepNoteUntil) return wxString();
    return m_sepNote;
}

bool IsolatePanel::startStemSeparation()
{
    auto note = [this](const wxString& t) {
        m_sepNote = t;
        m_sepNoteUntil = SteadyNow() + kSepNoteSec;
        Log("isolate: Separate stems: %s", t.utf8_string().c_str());
    };
    if (!m_stems || !AppContext::Get().track()) { note("Open a song first"); return false; }
    if (stemsReady()) { note("The stems are ready: tick one or more parts under Listen through"); return false; }
    if (separating()) { note("Already separating: see the progress"); return true; }
    if (separationQueued()) { note("Starting as soon as the song is read"); return true; }
    if (m_stems->phase() == StemsPanel::Phase::Loading) { note("Loading this song's stems (a few seconds)"); return true; }
    if (separationAction() == SepAction::GetModel) {
        note("The separation model is not on this computer: the Stems tab opened to get it");
        if (auto* pp = dynamic_cast<PracticePanel*>(GetParent()); pp && pp->onShowStems) pp->onShowStems();
        return true;
    }
    const bool hashing = m_stems->phase() == StemsPanel::Phase::Hashing;
    const bool ok = m_stems->startSeparation(m_stems->phase() == StemsPanel::Phase::Failed);
    if (!ok) note("Could not start: " + wxString::FromUTF8(m_stems->lastError()));
    else if (hashing) note("Starting as soon as the song is read");
    else { m_sepNote.clear(); Log("isolate: Separate stems: separating this song's stems"); }
    syncSeparation();
    return ok;
}

bool IsolatePanel::cancelStemSeparation()
{
    if (!m_stems || (!separating() && !separationQueued())) return false;
    Log("isolate: Cancel: stopping this song's separation at %.0f%%", 100.0 * separationProgress());
    m_stems->cancelSeparation();
    m_sepNote.clear();
    syncSeparation();
    return true;
}

ui::Button* IsolatePanel::separateButton() const
{
    return m_sepRow && m_sepRow->sep()->IsShownOnScreen() ? m_sepRow->sep() : nullptr;
}
ui::Button* IsolatePanel::cancelSeparationButton() const
{
    return m_sepRow && m_sepRow->cancel()->IsShownOnScreen() ? m_sepRow->cancel() : nullptr;
}
wxWindow* IsolatePanel::separationProgressControl() const
{
    return m_sepRow && m_sepRow->progress()->IsShownOnScreen() ? m_sepRow->progress() : nullptr;
}
wxString IsolatePanel::separationProgressShown() const
{
    return m_sepRow && m_sepRow->progress()->IsShownOnScreen() ? m_sepRow->progress()->shown() : wxString();
}

void IsolatePanel::syncSeparation()
{
    trackSeparation();
    if (m_sepRow && m_sepRow->IsShown() && m_sepRow->sync() && !m_liveDrag) {
        m_col->Layout();
        Layout();
    }
}

void IsolatePanel::trackSeparation()
{
    if (!separating()) { m_sepClock = SepClock{}; return; }
    const double now = SteadyNow(), p = separationProgress();
    const bool preparing = m_stems && m_stems->separationStage().rfind("Preparing", 0) == 0;
    if (m_sepClock.start < 0 || preparing) { m_sepClock = SepClock{}; m_sepClock.start = now; m_sepClock.lastP = preparing ? 0.0 : p; return; }
    if (p < m_sepClock.lastP - 1e-9) {
        m_sepClock = SepClock{};
        m_sepClock.start = now;
        m_sepClock.lastP = p;
        return;
    }
    if (p > m_sepClock.lastP + 1e-9) {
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

// ---------------------------------------------------------------------------
// Automation
// ---------------------------------------------------------------------------
wxTextCtrl* IsolatePanel::lowField() const { return m_low->text(); }
wxTextCtrl* IsolatePanel::highField() const { return m_high->text(); }
wxTextCtrl* IsolatePanel::leftField() const { return m_left->text(); }
wxTextCtrl* IsolatePanel::rightField() const { return m_right->text(); }

bool IsolatePanel::typeField(const std::string& which, const std::string& text)
{
    BoxField* f = which == "low" ? m_low : which == "high" ? m_high : which == "left" ? m_left : which == "right" ? m_right : nullptr;
    if (!f) return false;
    f->text()->SetValue(wxString::FromUTF8(text));   // fires wxEVT_TEXT (dirty), as typing does
    return f->commit();
}

void IsolatePanel::simulateMapDrag(double hz0, double pan0, double hz1, double pan1, int steps, bool shift, bool ctrl)
{
    steps = std::max(1, steps);
    m_map->simulatePress(hz0, pan0, shift, false, ctrl);
    for (int i = 1; i <= steps; ++i) {
        const double u = double(i) / steps;
        m_map->simulateMove(hz0 * std::pow(hz1 / hz0, u), pan0 + (pan1 - pan0) * u, shift, ctrl);
    }
    m_map->simulateRelease();
}

std::string IsolatePanel::liveStateJson()
{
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
    const Box b = box();
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    std::string parts = "[";
    for (int i : availableParts()) parts += std::string(parts.size() > 1 ? ", " : "") + "\"" + kParts[size_t(i - 1)] + "\"";
    parts += "]";
    std::string plotRect = "null";
    if (m_map && m_map->IsShownOnScreen()) {
        const wxRect pr = m_map->plot();
        const wxPoint o = m_map->ClientToScreen(pr.GetPosition());
        char q[128];
        std::snprintf(q, sizeof q, "[%d, %d, %d, %d]", o.x, o.y, pr.width, pr.height);
        plotRect = q;
    }
    auto& eng = AppContext::Get().engine();
    char hdr[1400];
    std::snprintf(hdr, sizeof hdr,
                  "{\"wallMs\": %lld, \"panelShown\": %s, \"on\": %s, \"engaged\": %s, \"box\": [%.4f, %.4f, %.4f, %.4f], \"whole\": %s, "
                  "\"centerHz\": %.4f, \"widthSt\": %.4f, \"panCenter\": %.4f, \"panWidth\": %.4f, \"part\": \"%s\", \"chosenParts\": %d, \"parts\": %s, "
                  "\"amountDb\": %.2f, \"mute\": %s, \"removed\": %s, \"spotListening\": %s, \"snap\": %s, \"octaves\": %s, \"fuller\": %s, "
                  "\"history\": %zu, \"stemsPhase\": \"%s\", \"stemsReady\": %s, \"separating\": %s, \"queued\": %s, \"progress\": %.4f, "
                  "\"etaSec\": %.2f, \"refineOpen\": %s, \"bigMap\": %s, \"compact\": %s, \"playing\": %s, \"posSec\": %.3f, "
                  "\"paramSeq\": %llu, \"pickedSeq\": %llu, \"pickupMs\": %.3f, \"renderAheadMs\": %.1f, \"aheadFrames\": %lld",
                  now, IsShownOnScreen() ? "true" : "false", m_p.on ? "true" : "false", engagedSettings() ? "true" : "false", b.lowHz,
                  b.highHz, b.panLo, b.panHi, b.whole() ? "true" : "false", b.centerHz(), b.widthSt(), b.panCenter(), b.panWidth(),
                  PartsName(m_p.parts).c_str(), PartCount(m_p.parts), parts.c_str(), m_p.amountDb, m_p.mute ? "true" : "false",
                  m_p.removed ? "true" : "false", m_spotListen ? "true" : "false", m_snap ? "true" : "false", m_p.harmonics ? "true" : "false",
                  m_p.fuller ? "true" : "false", m_history.size(), phase, stemsReady() ? "true" : "false", separating() ? "true" : "false",
                  separationQueued() ? "true" : "false", separationProgress(), separationEtaSeconds(), m_refineOpen ? "true" : "false",
                  m_bigMap ? "true" : "false", m_compact ? "true" : "false", eng.isPlaying() ? "true" : "false",
                  FramesToSeconds(eng.position()), (unsigned long long)m_filter->paramSeq(), (unsigned long long)m_filter->pickedSeq(),
                  m_filter->pickupMs(), eng.renderAheadMs(), (long long)eng.aheadFrames());
    std::string text = hdr;
    text += ", \"status\": " + js(m_status ? m_status->GetLabel() : wxString()) + ", \"boxReadout\": " + js(m_map ? m_map->boxReadout() : wxString()) +
            ", \"hoverReadout\": " + js(m_map ? m_map->hoverReadout() : wxString()) + ", \"sepNote\": " + js(separationNote()) +
            ", \"progressShown\": " + js(separationProgressShown()) + ", \"progressLabel\": " + js(separationLabel(0)) +
            ", \"mapPlot\": " + plotRect + ", \"panelRect\": " + rectOf(this) + ", \"sepButton\": " + rectOf(separateButton()) +
            ", \"cancelButton\": " + rectOf(cancelSeparationButton()) + ", \"progressControl\": " + rectOf(separationProgressControl()) +
            ", \"stepBackButton\": " + rectOf(m_stepBtn) + ", \"wholeButton\": " + rectOf(m_wholeBtn) + ", \"refineButton\": " + rectOf(m_refineBtn) +
            ", \"lowField\": " + rectOf(m_low) + ", \"highField\": " + rectOf(m_high) + ", \"leftField\": " + rectOf(m_left) +
            ", \"rightField\": " + rectOf(m_right) + ", \"restSlider\": " + rectOf(m_amount);
    text += ", \"partButtons\": {";
    for (size_t i = 0; i < m_partBtns.size(); ++i)
        text += std::string(i ? ", " : "") + "\"" + (i == 0 ? std::string("mix") : std::string(kParts[i - 1])) + "\": " + rectOf(m_partBtns[i]);
    text += "}";
    if (const auto st = m_filter->liveStage()) {
        // round 13 iteration 2: the output stage's timing (steady_clock ns = QPC ticks scaled to ns on Windows): the last
        // setParams() and the start of the callback that played it; the FIFO short-reads so far
        char t[256];
        std::snprintf(t, sizeof t, ", \"stage\": {\"setNs\": %lld, \"setSeq\": %llu, \"heardNs\": %lld, \"heardSeq\": %llu, \"shortReads\": %llu}",
                      (long long)st->filter().lastSetNs(), (unsigned long long)st->filter().paramSeq(), (long long)st->heardNs(),
                      (unsigned long long)st->heardSeq(), (unsigned long long)st->shortReads());
        text += t;
        // Round 14 iteration 2: every tuning step the report saw played, oldest first (seq, setNs, heardNs; the last 64),
        // so a measurement of input-to-speaker time can split it into input-to-setParams, setParams-to-callback (both in
        // the app) and callback-to-speaker (the device and the system after it) for each step, not just the last one.
        const uint64_t hs = st->heardSeq();
        if (hs != 0 && hs == st->filter().paramSeq() && (m_steps.empty() || m_steps.back().seq != hs)) {
            m_steps.push_back({hs, st->filter().lastSetNs(), st->heardNs()});
            if (m_steps.size() > 64) m_steps.erase(m_steps.begin());
        }
        text += ", \"steps\": [";
        for (size_t i = 0; i < m_steps.size(); ++i) {
            std::snprintf(t, sizeof t, "%s[%llu, %lld, %lld]", i ? ", " : "", (unsigned long long)m_steps[i].seq, (long long)m_steps[i].setNs,
                          (long long)m_steps[i].heardNs);
            text += t;
        }
        text += "]";
    }
    if (const LowLatencyOutput* lo = AppContext::Get().engine().lowLatencyOutput()) {
        // Round 14 iteration 2: the device path a step takes after the callback (the low-latency stream's period, margin
        // and late top-ups); absent = the portable device layer.
        char t[256];
        std::snprintf(t, sizeof t, ", \"output\": {\"periodFrames\": %u, \"bufferFrames\": %u, \"marginFrames\": %u, \"late\": %llu, \"delayMs\": %.2f}",
                      lo->periodFrames(), lo->bufferFrames(), lo->marginFrames(), (unsigned long long)lo->lateCount(), lo->delayMs());
        text += t;
    }
    if (liveReportExtra) text += ", " + liveReportExtra();
    text += "}";
    return text;
}

void IsolatePanel::writeLiveReport()
{
    if (m_liveReport.empty()) return;
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    if (now - m_liveLast < 50) return;
    const std::string text = liveStateJson() + "\n";
    const auto body = text.substr(text.find(','));
    if (!m_liveLastText.empty() && body == m_liveLastText.substr(m_liveLastText.find(',')) && now - m_liveLast < 200) return;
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

} // namespace rm::isolate
