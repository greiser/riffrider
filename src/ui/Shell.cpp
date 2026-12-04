#include "ui/Shell.h"

#include <wx/dcbuffer.h>
#include <wx/dialog.h>
#include <wx/display.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/timer.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace rm::ui {
namespace {

std::unique_ptr<wxGraphicsContext> MakeGc(wxDC& dc)
{
    std::unique_ptr<wxGraphicsContext> gc(CreateGc(dc));
    return gc;
}

wxString ClockText(double s, bool tenths)
{
    if (s < 0) s = 0;
    const int m = int(s / 60);
    return tenths ? wxString::Format("%d:%04.1f", m, s - m * 60) : wxString::Format("%d:%02d", m, int(s) % 60);
}

// Brand mark: rounded tile with an accent gradient and five waveform bars.
void DrawLogo(wxGraphicsContext* gc, double x, double y, double size)
{
    auto brush = gc->CreateLinearGradientBrush(x, y, x + size, y + size, C(pal::accentHi), wxColour(30, 132, 214));
    gc->SetBrush(brush);
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->DrawRoundedRectangle(x, y, size, size, size * 0.28);
    const double bars[] = {0.28, 0.56, 0.78, 0.46, 0.30};
    const double bw = size * 0.085, gap = size * 0.07;
    const double total = 5 * bw + 4 * gap;
    double bx = x + (size - total) / 2;
    gc->SetBrush(wxBrush(wxColour(6, 22, 30)));
    for (double h : bars) {
        const double bh = size * h;
        gc->DrawRoundedRectangle(bx, y + (size - bh) / 2, bw, bh, bw / 2);
        bx += bw + gap;
    }
}

void DrawKeycap(wxGraphicsContext* gc, const wxString& key, double x, double cy, const wxFont& font, double* outW,
                double padX, double h)
{
    gc->SetFont(font, C(pal::text));
    double tw = 0, th = 0;
    gc->GetTextExtent(key, &tw, &th);
    const double w = std::max(h, tw + 2 * padX);
    gc->SetPen(wxPen(C(pal::lineStrong)));
    gc->SetBrush(wxBrush(C(pal::bg3)));
    gc->DrawRoundedRectangle(x, cy - h / 2, w, h, 5);
    gc->SetPen(wxPen(C(pal::bg0)));
    gc->StrokeLine(x + 3, cy + h / 2, x + w - 3, cy + h / 2);
    gc->DrawText(key, x + (w - tw) / 2, cy - th / 2 - 0.5);
    if (outW) *outW = w;
}

} // namespace

// ---------------------------------------------------------------------------
// Small display controls

class SongBadge : public Control {
public:
    explicit SongBadge(wxWindow* parent) : Control(parent, wxID_ANY), m_flashTimer(this)
    {
        Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
            m_flash = std::max(0.0, m_flash - 0.04);
            if (m_flash <= 0) m_flashTimer.Stop();
            Refresh();
        });
    }
    void set(const wxString& title, const wxString& meta)
    {
        if (title == m_title && meta == m_meta) return;
        m_title = title;
        m_meta = meta;
        Refresh();
    }
    const wxString& title() const { return m_title; }
    // Round 8 focus mode: the tile lights up and fades over ~1.5 s (a song switch with the list hidden).
    void flash()
    {
        m_flash = 1.0;
        if (!m_flashTimer.IsRunning()) m_flashTimer.Start(50);
        Refresh();
    }

protected:
    wxSize DoGetBestClientSize() const override { return wxSize(FromDIP(200), FromDIP(40)); }
    void paint(wxGraphicsContext* gc, const wxRect& r) override
    {
        const int tile = FromDIP(38);
        const wxRect t(r.x, r.y + (r.height - tile) / 2, tile, tile);
        const double f = std::min(1.0, m_flash * 1.6);
        FillRoundRect(gc, t, FromDIP(8), f > 0 ? Mix(C(pal::bg3), C(pal::accent), 0.8 * f) : C(pal::bg3));
        const int is = FromDIP(18);
        DrawIcon(gc, Icon::Note, t.x + (tile - is) / 2.0, t.y + (tile - is) / 2.0, is,
                 m_title.empty() ? C(pal::text3) : f > 0.5 ? C(pal::onAccent) : C(pal::accent));
        const double x = t.GetRight() + FromDIP(12);
        const double maxW = r.GetRight() - x;
        auto fit = [&](wxString s) {
            double w = 0, h = 0;
            gc->GetTextExtent(s, &w, &h);
            if (w <= maxW) return s;
            while (s.length() > 1) {
                s.RemoveLast();
                gc->GetTextExtent(s + wxString::FromUTF8("\xE2\x80\xA6"), &w, &h);
                if (w <= maxW) break;
            }
            return s + wxString::FromUTF8("\xE2\x80\xA6");
        };
        const wxString title = m_title.empty() ? wxString("No song loaded") : m_title;
        const wxString meta = m_title.empty() ? wxString("Open or drop an audio file to begin") : m_meta;
        gc->SetFont(Font(Type::Title), m_title.empty() ? C(pal::text2) : C(pal::text));
        double tw = 0, th = 0, mw = 0, mh = 0;
        gc->GetTextExtent("Ag", &tw, &th);
        gc->SetFont(Font(Type::Small), C(pal::text3));
        gc->GetTextExtent("Ag", &mw, &mh);
        const double top = r.y + (r.height - th - mh - FromDIP(1)) / 2;
        gc->SetFont(Font(Type::Title), m_title.empty() ? C(pal::text2) : C(pal::text));
        gc->DrawText(fit(title), x, top);
        gc->SetFont(Font(Type::Small), C(pal::text2));
        gc->DrawText(fit(meta), x, top + th + FromDIP(1));
    }

private:
    wxString m_title, m_meta;
    double m_flash = 0;
    wxTimer m_flashTimer;
};

class Clock : public Control {
public:
    explicit Clock(wxWindow* parent) : Control(parent, wxID_ANY) {}
    void set(const wxString& pos, const wxString& len)
    {
        if (pos == m_pos && len == m_len) return;
        m_pos = pos;
        m_len = len;
        Refresh();
    }

protected:
    wxSize DoGetBestClientSize() const override { return wxSize(FromDIP(190), FromDIP(44)); }
    void paint(wxGraphicsContext* gc, const wxRect& r) override
    {
        gc->SetFont(Font(Type::Caption), C(pal::text3));
        double cw = 0, ch = 0;
        gc->GetTextExtent("POSITION", &cw, &ch);
        gc->SetFont(Font(Type::Clock), C(pal::text));
        double w = 0, h = 0;
        gc->GetTextExtent(m_pos, &w, &h);
        const double top = r.y + (r.height - ch - h) / 2;
        gc->SetFont(Font(Type::Caption), C(pal::text3));
        gc->DrawText("POSITION", r.x, top);
        gc->SetFont(Font(Type::Clock), IsEnabled() ? C(pal::text) : C(pal::text3));
        gc->DrawText(m_pos, r.x, top + ch);
        gc->SetFont(Font(Type::Body), C(pal::text3));
        double lw = 0, lh = 0;
        gc->GetTextExtent(m_len, &lw, &lh);
        gc->DrawText(" / " + m_len, r.x + w + FromDIP(2), top + ch + h - lh - FromDIP(2));
    }

private:
    wxString m_pos = "0:00.0", m_len = "0:00.0";
};

class Scrubber : public Control {
public:
    explicit Scrubber(wxWindow* parent) : Control(parent, wxID_ANY)
    {
        SetCursor(wxCursor(wxCURSOR_HAND));
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            if (!IsEnabled()) return;
            m_pressed = true;
            if (!HasCapture()) CaptureMouse();
            seek(e.GetX());
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) { if (m_pressed && e.LeftIsDown()) seek(e.GetX()); });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { m_pressed = false; if (HasCapture()) ReleaseMouse(); Refresh(); });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { m_pressed = false; });
    }
    void set(double frac)
    {
        frac = std::clamp(frac, 0.0, 1.0);
        if (std::fabs(frac - m_frac) < 1e-4) return;
        m_frac = frac;
        Refresh();
    }
    std::function<void(double)> onSeek;

protected:
    wxSize DoGetBestClientSize() const override { return wxSize(FromDIP(440), FromDIP(16)); }
    void paint(wxGraphicsContext* gc, const wxRect& r) override
    {
        const int pad = FromDIP(6);
        const double th = FromDIP(m_hover || m_pressed ? 5 : 4);
        const double y = r.y + (r.height - th) / 2;
        const double w = r.width - 2 * pad;
        gc->SetPen(*wxTRANSPARENT_PEN);
        gc->SetBrush(wxBrush(C(pal::bg4)));
        gc->DrawRoundedRectangle(r.x + pad, y, w, th, th / 2);
        if (!IsEnabled()) return;
        gc->SetBrush(wxBrush(m_hover || m_pressed ? C(pal::accent) : C(pal::text2)));
        gc->DrawRoundedRectangle(r.x + pad, y, std::max(th, w * m_frac), th, th / 2);
        if (m_hover || m_pressed) {
            const double kr = FromDIP(6);
            gc->SetBrush(wxBrush(C(pal::text)));
            gc->DrawEllipse(r.x + pad + w * m_frac - kr, r.y + r.height / 2.0 - kr, 2 * kr, 2 * kr);
        }
    }

private:
    void seek(int x)
    {
        const int pad = FromDIP(6);
        const double f = std::clamp(double(x - pad) / std::max(1, GetClientSize().x - 2 * pad), 0.0, 1.0);
        m_frac = f;
        Refresh();
        if (onSeek) onSeek(f);
    }
    double m_frac = 0;
};

// ---------------------------------------------------------------------------
// TopBar

TopBar::TopBar(wxWindow* parent) : wxPanel(parent)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(C(pal::bg1));
    const int h = FromDIP(64);
    SetMinSize(wxSize(-1, h));

    m_tabs = new Segmented(this, wxID_ANY, {{"Practice", Icon::Wave}, {"Stems", Icon::Sliders}});
    m_tabs->SetToolTip("Switch view (Ctrl+1 / Ctrl+2)");
    m_tabs->reserveBadge(1, "8");   // round 13: the stem count comes and goes without moving the song badge
    m_song = new SongBadge(this);
    m_keys = new Button(this, wxID_ANY, "", Icon::Keyboard, Button::Kind::Ghost);
    m_keys->SetToolTip("Keyboard shortcuts (F1 or ?)");
    m_keys->setIconSize(FromDIP(20));
    m_open = new Button(this, wxID_OPEN, "Open song", Icon::Folder, Button::Kind::Secondary);
    m_open->SetToolTip("Open an audio file (Ctrl+O) - or drop one anywhere on the window");

    wxClientDC dc(this);
    dc.SetFont(Font(Type::Title));
    const int brandW = FromDIP(18) + FromDIP(30) + FromDIP(10) + dc.GetTextExtent("RiffRider").x + FromDIP(28);

    auto* s = new wxBoxSizer(wxHORIZONTAL);
    s->AddSpacer(brandW);
    s->Add(m_tabs, 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(FromDIP(28));
    s->Add(m_song, 1, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(10));
    s->AddSpacer(FromDIP(16));
    s->Add(m_keys, 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(FromDIP(6));
    s->Add(m_open, 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(FromDIP(16));
    SetSizer(s);

    Bind(wxEVT_PAINT, &TopBar::onPaint, this);
    m_tabs->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent& e) { if (onTab) onTab(e.GetInt()); });
    m_open->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onOpen) onOpen(); });
    m_keys->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onShortcuts) onShortcuts(); });
}

void TopBar::setSong(const wxString& title, const wxString& meta) { m_song->set(title, meta); }

void TopBar::insertAction(wxWindow* w)
{
    wxSizer* s = GetSizer();
    for (size_t i = 0; i < s->GetItemCount(); ++i) {
        if (s->GetItem(i)->GetWindow() != m_keys) continue;
        s->Insert(i, w, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
        Layout();
        return;
    }
}
wxString TopBar::songTitle() const { return m_song->title(); }
wxWindow* TopBar::songBadge() const { return m_song; }
wxWindow* TopBar::tabSwitcher() const { return m_tabs; }
void TopBar::flashSong() { m_song->flash(); }
void TopBar::setTab(int index) { m_tabs->SetSelection(index); }
int TopBar::tab() const { return m_tabs->GetSelection(); }
void TopBar::setTabBadge(int index, const wxString& badge, Rgb color) { m_tabs->setBadge(index, badge, color); }

void TopBar::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(C(pal::bg1)));
    dc.Clear();
    auto gc = MakeGc(dc);
    if (!gc) return;
    const wxSize sz = GetClientSize();
    const double logo = FromDIP(30);
    DrawLogo(gc.get(), FromDIP(18), (sz.y - logo) / 2, logo);
    gc->SetFont(Font(Type::Title), C(pal::text));
    double tw = 0, th = 0;
    gc->GetTextExtent("RiffRider", &tw, &th);
    gc->DrawText("RiffRider", FromDIP(18) + logo + FromDIP(10), (sz.y - th) / 2);
    gc->SetPen(wxPen(C(pal::line)));
    gc->StrokeLine(0, sz.y - 0.5, sz.x, sz.y - 0.5);
    // separator between the tab switcher and the song
    const wxRect tr = m_tabs->GetRect();
    gc->StrokeLine(tr.GetRight() + FromDIP(14) + 0.5, FromDIP(18), tr.GetRight() + FromDIP(14) + 0.5, sz.y - FromDIP(18));
}

// ---------------------------------------------------------------------------
// TransportBar

TransportBar::TransportBar(wxWindow* parent) : wxPanel(parent)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(C(pal::bg1));
    SetMinSize(wxSize(-1, FromDIP(88)));

    m_clock = new Clock(this);
    auto iconBtn = [this](Icon icon, const wxString& tip) {
        auto* b = new Button(this, wxID_ANY, "", icon, Button::Kind::Ghost);
        b->setHeight(FromDIP(38));
        b->setIconSize(FromDIP(18));
        b->SetToolTip(tip);
        return b;
    };
    m_stop = iconBtn(Icon::Stop, "Stop and return to the start (or loop start)");
    m_back = iconBtn(Icon::Back, "Back 5 seconds");
    m_play = new Button(this, wxID_ANY, "", Icon::Play, Button::Kind::Round);
    m_play->SetToolTip("Play / pause (Space)");
    m_fwd = iconBtn(Icon::Forward, "Forward 5 seconds");
    m_loop = new Button(this, wxID_ANY, "", Icon::Loop, Button::Kind::Toggle);
    m_loop->setHeight(FromDIP(38));
    m_loop->setIconSize(FromDIP(18));
    m_loop->setAccent(C(pal::loop));
    // Replaced on every refresh by what a click does now (setLoopTip, the loop piece's rule for this song).
    m_loop->SetToolTip("Loop on/off (L)");
    m_loop->SetName("transportLoop");   // --loop-live-report finds it by this name (its rect and tool tip)
    m_scrub = new Scrubber(this);
    m_scrub->SetToolTip("Song position - click or drag to seek");
    m_countIn = new Button(this, wxID_ANY, "1 bar", Icon::Metronome, Button::Kind::Toggle);
    m_countIn->setHeight(FromDIP(38));
    m_countIn->setIconSize(FromDIP(18));
    m_countIn->setMinWidth(FromDIP(92));
    m_countIn->setAccent(C(pal::accent));
    m_countIn->SetToolTip("Count-in before playback (C)");
    m_countInMenu = iconBtn(Icon::ChevronDown, "Count-in settings");
    m_countInMenu->setIconSize(FromDIP(14));

    auto* buttons = m_buttons = new wxBoxSizer(wxHORIZONTAL);
    buttons->Add(m_stop, 0, wxALIGN_CENTER_VERTICAL);
    m_gaps.push_back({buttons->AddSpacer(FromDIP(10)), false});
    buttons->Add(m_back, 0, wxALIGN_CENTER_VERTICAL);
    m_gaps.push_back({buttons->AddSpacer(FromDIP(14)), true});
    buttons->Add(m_play, 0, wxALIGN_CENTER_VERTICAL);
    m_gaps.push_back({buttons->AddSpacer(FromDIP(14)), true});
    buttons->Add(m_fwd, 0, wxALIGN_CENTER_VERTICAL);
    m_gaps.push_back({buttons->AddSpacer(FromDIP(10)), false});
    buttons->Add(m_loop, 0, wxALIGN_CENTER_VERTICAL);
    m_gaps.push_back({buttons->AddSpacer(FromDIP(10)), false});
    buttons->Add(m_countIn, 0, wxALIGN_CENTER_VERTICAL);
    buttons->Add(m_countInMenu, 0, wxALIGN_CENTER_VERTICAL);
    auto* center = new wxBoxSizer(wxVERTICAL);
    center->Add(buttons, 0, wxALIGN_CENTER_HORIZONTAL);
    center->AddSpacer(FromDIP(4));
    center->Add(m_scrub, 0, wxEXPAND);

    m_rightSlot = new wxBoxSizer(wxHORIZONTAL);
    auto* s = new wxBoxSizer(wxHORIZONTAL);
    s->AddSpacer(FromDIP(24));
    s->Add(m_clock, 0, wxALIGN_CENTER_VERTICAL);
    s->AddStretchSpacer(1);
    s->Add(center, 0, wxALIGN_CENTER_VERTICAL);
    s->AddStretchSpacer(1);
    s->Add(m_rightSlot, 0, wxALIGN_CENTER_VERTICAL);
    s->AddSpacer(FromDIP(20));
    SetSizer(s);

    Bind(wxEVT_PAINT, &TransportBar::onPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { fitColumns(); e.Skip(); });
    m_play->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onPlayPause) onPlayPause(); });
    m_stop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onStop) onStop(); });
    m_back->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onSkip) onSkip(-5); });
    m_countIn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onCountIn) onCountIn(); });
    m_countIn->Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent&) { if (onCountInMenu) onCountInMenu(m_countIn); });
    m_countInMenu->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onCountInMenu) onCountInMenu(m_countIn); });
    m_fwd->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onSkip) onSkip(5); });
    m_loop->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onLoop) onLoop(); });
    m_scrub->onSeek = [this](double f) { if (onSeekFraction) onSeekFraction(f); };
}

void TransportBar::setRightControl(wxWindow* w)
{
    m_rightSlot->Clear();
    m_rightSlot->Add(w, 0, wxALIGN_CENTER_VERTICAL);
    m_right = w;
    fitColumns();
}

// Equal side columns keep the transport buttons centered in the window when there is room; in a narrow
// window the clock keeps its natural width and the scrubber shrinks, so the speed / pitch controls at the
// right are never pushed off screen.
void TransportBar::fitColumns()
{
    if (!m_right) return;
    const int width = GetClientSize().x;
    // The clock's natural width, not the column width given to it last time (its best size includes the min size
    // set below): without this a window made narrower kept the wide column and pushed speed / pitch off the edge.
    m_clock->SetMinSize(wxDefaultSize);
    m_clock->InvalidateBestSize();
    const int clockW = m_clock->GetBestSize().x, rightW = m_right->GetBestSize().x;
    const int margins = FromDIP(24) + FromDIP(20) + FromDIP(32);
    const int scrubFull = FromDIP(440), scrubMin = FromDIP(220);
    const int side = std::max(clockW, rightW);
    // Count-in control: label + settings arrow; narrower: tighter button spacing; then a compact button
    // (no settings arrow: right-click or the Playback menu) that keeps room for the countdown "3/4", so
    // the countdown always shows on the transport as well as on the waveform; last, icon only when idle.
    for (int mode = 0; mode < 4; ++mode) {
        m_ciCompact = mode >= 2;
        m_countIn->SetLabel(ciShown());
        m_countIn->setMinWidth(mode < 2 ? FromDIP(92) : mode == 2 ? FromDIP(66) : 0);
        m_countInMenu->Show(!m_ciCompact);
        const int gapS = FromDIP(mode >= 1 ? 4 : 10), gapL = FromDIP(mode >= 1 ? 6 : 14);
        for (auto& [gap, large] : m_gaps) gap->AssignSpacer(large ? gapL : gapS, 0);
        const int buttonsW = m_buttons->CalcMin().x;
        const int centreMin = std::max(scrubMin, buttonsW);
        const bool centered = width <= 0 || width >= margins + 2 * side + centreMin;
        m_clock->SetMinSize(wxSize(centered ? side : clockW, -1));
        const int scrub = width <= 0 ? scrubFull
                          : std::clamp(width - margins - (centered ? 2 * side : clockW + rightW), scrubMin, scrubFull);
        m_scrub->SetMinSize(wxSize(scrub, FromDIP(16)));
        if (width <= 0 || GetSizer()->CalcMin().x <= width) break;
    }
    Layout();
}

void TransportBar::setLoopTip(const wxString& tip)
{
    if (!tip.empty()) SetTip(m_loop, tip);
}

void TransportBar::update(bool hasTrack, bool playing, double posSec, double lenSec, bool loopOn, bool loopAvailable)
{
    for (wxWindow* b : {static_cast<wxWindow*>(m_stop), static_cast<wxWindow*>(m_back), static_cast<wxWindow*>(m_play),
                        static_cast<wxWindow*>(m_fwd), static_cast<wxWindow*>(m_scrub), static_cast<wxWindow*>(m_clock)})
        if (b->IsEnabled() != hasTrack) b->Enable(hasTrack);
    if (m_loop->IsEnabled() != (hasTrack && loopAvailable)) m_loop->Enable(hasTrack && loopAvailable);
    if (playing != m_playing) {
        m_playing = playing;
        m_play->setIcon(playing ? Icon::Pause : Icon::Play);
        m_play->SetToolTip(playing ? "Pause (Space)" : "Play (Space)");
    }
    m_loop->setChecked(loopOn);
    m_clock->set(ClockText(posSec, true), ClockText(lenSec, true));
    m_scrub->set(lenSec > 0 ? posSec / lenSec : 0.0);
}

void TransportBar::setCountIn(bool on, bool counting, const wxString& label, const wxString& tip)
{
    m_countIn->setChecked(on || counting);
    m_countIn->setAccent(C(counting ? pal::loop : pal::accent));
    m_ciLabel = label;
    m_ciCounting = counting;
    const wxString shown = ciShown();
    if (m_countIn->GetLabel() != shown) m_countIn->SetLabel(shown);
    if (m_countIn->GetToolTipText() != tip) m_countIn->SetToolTip(tip);
}

wxWindow* TransportBar::countInButton() const { return m_countIn; }

wxWindow* TransportBar::control(const wxString& name) const
{
    if (name == "play") return m_play;
    if (name == "stop") return m_stop;
    if (name == "loop") return m_loop;
    if (name == "back") return m_back;
    if (name == "forward") return m_fwd;
    if (name == "clock") return m_clock;
    if (name == "scrubber") return m_scrub;
    if (name == "count-in") return m_countIn;
    if (name == "speed") return m_right;
    return nullptr;
}

int TransportBar::contentMinWidth() const { return GetSizer() ? GetSizer()->CalcMin().x : 0; }

bool TransportBar::countInArrowShown() const { return m_countInMenu && m_countInMenu->IsShown(); }

wxString TransportBar::ciShown() const
{
    if (!m_ciCompact) return m_ciLabel;
    if (!m_ciCounting) return wxString();
    wxString s = m_ciLabel;               // "3 / 4" -> "3/4"
    s.Replace(" ", "");
    return s;
}

void TransportBar::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(C(pal::bg1)));
    dc.Clear();
    dc.SetPen(wxPen(C(pal::line)));
    dc.DrawLine(0, 0, GetClientSize().x, 0);
}

// ---------------------------------------------------------------------------
// EmptyState

namespace {
struct Feature { Icon icon; const char* title; const char* body; };
const Feature kFeatures[] = {
    {Icon::Loop, "Loop the riff exactly", "Drag on the bar ruler, pick a section, or type exact start / end times."},
    {Icon::Gauge, "Slow it down, keep the pitch", "25-200 % speed, studio-grade. Retune by semitones and cents for alternate tunings."},
    {Icon::Guitar, "Hear just the guitar", "Split a song once on this computer, then solo the guitar or mute it and play along."},
};
struct Hint { const char* keys; const char* what; };
const Hint kHints[] = {{"Space", "Play / pause"}, {"[ ]", "Loop A / B"}, {"L", "Loop on / off"}, {", .", "Slower / faster"},
                       {"G", "Guitar only / play along"}, {"?", "All shortcuts"}};
} // namespace

EmptyState::EmptyState(wxWindow* parent) : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetBackgroundColour(C(pal::bg0));
    m_open = new Button(this, wxID_OPEN, "Open audio file", Icon::Folder, Button::Kind::Primary);
    m_open->setHeight(FromDIP(40));
    m_open->setMinWidth(FromDIP(190));
    m_open->SetToolTip("Ctrl+O");
    m_open->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onOpen) onOpen(); });
    Bind(wxEVT_PAINT, &EmptyState::onPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { layoutChildren(); Refresh(false); e.Skip(); });
    Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) { if (m_zone.Contains(e.GetPosition()) && onOpen) onOpen(); });
}

void EmptyState::layoutChildren()
{
    const wxSize sz = GetClientSize();
    const int zw = std::min(sz.x - FromDIP(64), FromDIP(880));
    const int zh = FromDIP(300);
    const int featH = FromDIP(112);
    const int noticeH = m_noticeTitle.empty() ? 0 : FromDIP(72);
    const int total = noticeH + zh + FromDIP(20) + featH + FromDIP(44);
    const int top = std::max(FromDIP(24), (sz.y - total) / 2) + noticeH;
    m_zone = wxRect((sz.x - zw) / 2, top, zw, zh);
    const wxSize bs = m_open->GetBestSize();
    m_open->SetSize(m_zone.x + (m_zone.width - bs.x) / 2, m_zone.y + FromDIP(212), bs.x, bs.y);
}

void EmptyState::setNotice(const wxString& title, const wxString& detail)
{
    if (title == m_noticeTitle && detail == m_noticeDetail) return;
    m_noticeTitle = title;
    m_noticeDetail = detail;
    layoutChildren();
    Refresh(false);
}

void EmptyState::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    dc.SetBackground(wxBrush(C(pal::bg0)));
    dc.Clear();
    auto gcp = MakeGc(dc);
    if (!gcp) return;
    wxGraphicsContext* gc = gcp.get();
    if (m_zone.IsEmpty()) layoutChildren();
    const wxRect z = m_zone;

    // Round 13: a notice above the drop zone (amber edge, title + one detail line).
    if (!m_noticeTitle.empty()) {
        const wxRect n(z.x, z.y - FromDIP(72), z.width, FromDIP(58));
        FillRoundRect(gc, n, FromDIP(10), Mix(C(pal::bg1), C(pal::loop), 0.10), Mix(C(pal::bg1), C(pal::loop), 0.55));
        double nw = 0, nh = 0;
        gc->SetFont(Font(Type::BodyStrong), C(pal::text));
        gc->GetTextExtent(m_noticeTitle, &nw, &nh);
        gc->DrawText(m_noticeTitle, n.x + FromDIP(16), n.y + FromDIP(10));
        if (!m_noticeDetail.empty()) {
            gc->SetFont(Font(Type::Small), C(pal::text2));
            const wxString ell = wxString::FromUTF8("\xE2\x80\xA6");
            wxString d = m_noticeDetail;
            double dw = 0, dh = 0;
            gc->GetTextExtent(d, &dw, &dh);
            const double maxW = n.width - FromDIP(32);
            if (dw > maxW) {
                while (d.length() > 4) {
                    d.RemoveLast();
                    gc->GetTextExtent(d + ell, &dw, &dh);
                    if (dw <= maxW) break;
                }
                d += ell;
            }
            gc->DrawText(d, n.x + FromDIP(16), n.y + FromDIP(10) + nh + FromDIP(4));
        }
    }

    // Drop zone: soft card with a dashed outline.
    gc->SetBrush(wxBrush(C(pal::bg1)));
    gc->SetPen(gc->CreatePen(wxGraphicsPenInfo(C(pal::lineStrong), FromDIP(1.5)).Style(wxPENSTYLE_SHORT_DASH)));
    gc->DrawRoundedRectangle(z.x + 0.5, z.y + 0.5, z.width - 1, z.height - 1, FromDIP(16));

    // Icon disc
    const double disc = FromDIP(68);
    const double dx = z.x + (z.width - disc) / 2, dy = z.y + FromDIP(34);
    gc->SetPen(*wxTRANSPARENT_PEN);
    gc->SetBrush(wxBrush(Mix(C(pal::bg1), C(pal::accent), 0.14)));
    gc->DrawEllipse(dx, dy, disc, disc);
    const double is = FromDIP(30);
    DrawIcon(gc, Icon::Upload, dx + (disc - is) / 2, dy + (disc - is) / 2, is, C(pal::accent));

    double tw = 0, th = 0;
    gc->SetFont(Font(Type::Display), C(pal::text));
    const wxString title = "Drop a song here to start practicing";
    gc->GetTextExtent(title, &tw, &th);
    gc->DrawText(title, z.x + (z.width - tw) / 2, z.y + FromDIP(118));
    gc->SetFont(Font(Type::Body), C(pal::text2));
    const wxString sub = wxString::FromUTF8("MP3, WAV, FLAC, OGG, M4A, AAC or Opus \xC2\xB7 nothing is uploaded, it all runs on this computer");
    double sw = 0, sh = 0;
    gc->GetTextExtent(sub, &sw, &sh);
    gc->DrawText(sub, z.x + (z.width - sw) / 2, z.y + FromDIP(118) + th + FromDIP(8));

    // Feature tiles
    const int gap = FromDIP(16);
    const int fy = z.GetBottom() + FromDIP(20);
    const int fw = (z.width - 2 * gap) / 3;
    const int fh = FromDIP(112);
    for (int i = 0; i < 3; ++i) {
        const wxRect t(z.x + i * (fw + gap), fy, fw, fh);
        FillRoundRect(gc, t, FromDIP(12), C(pal::bg1), C(pal::line));
        const double ib = FromDIP(34);
        FillRoundRect(gc, wxRect(t.x + FromDIP(16), t.y + FromDIP(16), int(ib), int(ib)), FromDIP(9), C(pal::bg3));
        const double ii = FromDIP(18);
        DrawIcon(gc, kFeatures[i].icon, t.x + FromDIP(16) + (ib - ii) / 2, t.y + FromDIP(16) + (ib - ii) / 2, ii,
                 i == 0 ? C(pal::loop) : C(pal::accent));
        gc->SetFont(Font(Type::BodyStrong), C(pal::text));
        gc->DrawText(wxString::FromUTF8(kFeatures[i].title), t.x + FromDIP(16) + ib + FromDIP(12), t.y + FromDIP(22));
        // body, wrapped
        gc->SetFont(Font(Type::Small), C(pal::text2));
        const double maxW = t.width - FromDIP(32);
        wxString line, body = wxString::FromUTF8(kFeatures[i].body);
        double ly = t.y + FromDIP(60);
        for (const wxString& word : wxSplit(body, ' ')) {
            const wxString trial = line.empty() ? word : line + " " + word;
            double w = 0, h = 0;
            gc->GetTextExtent(trial, &w, &h);
            if (w > maxW && !line.empty()) {
                gc->DrawText(line, t.x + FromDIP(16), ly);
                ly += h + FromDIP(2);
                line = word;
            } else line = trial;
        }
        if (!line.empty()) gc->DrawText(line, t.x + FromDIP(16), ly);
    }

    // Shortcut hints
    const wxFont keyFont = Font(Type::Small);
    const wxFont txtFont = Font(Type::Small);
    double totalW = 0;
    std::vector<double> widths;
    for (const Hint& h : kHints) {
        double kw = 0, kh = 0, ww = 0;
        gc->SetFont(keyFont, C(pal::text));
        gc->GetTextExtent(wxString::FromUTF8(h.keys), &kw, &kh);
        gc->SetFont(txtFont, C(pal::text3));
        gc->GetTextExtent(wxString::FromUTF8(h.what), &ww, &kh);
        const double w = std::max<double>(FromDIP(22), kw + FromDIP(14)) + FromDIP(7) + ww;
        widths.push_back(w);
        totalW += w;
    }
    totalW += FromDIP(22) * (std::size(kHints) - 1);
    double hx = z.x + (z.width - totalW) / 2;
    const double hy = fy + fh + FromDIP(28);
    for (size_t i = 0; i < std::size(kHints); ++i) {
        double kw = 0;
        DrawKeycap(gc, wxString::FromUTF8(kHints[i].keys), hx, hy, keyFont, &kw, FromDIP(7), FromDIP(22));
        gc->SetFont(txtFont, C(pal::text3));
        double ww = 0, wh = 0;
        gc->GetTextExtent(wxString::FromUTF8(kHints[i].what), &ww, &wh);
        gc->DrawText(wxString::FromUTF8(kHints[i].what), hx + kw + FromDIP(7), hy - wh / 2);
        hx += widths[i] + FromDIP(22);
    }
}

// ---------------------------------------------------------------------------
// Shortcuts sheet

namespace {
struct Row { const char* keys; const char* what; };
struct Group { const char* title; std::vector<Row> rows; };

const std::vector<Group>& Groups()
{
    static const std::vector<Group> g = {
        {"Playback", {{"Space", "Play / pause"},
                      {", / .", "Slower / faster (5 %)"},
                      {"/", "Back to 100 % speed"},
                      {"Shift+L / Shift+R", "Mute the left / right channel"},
                      {"Shift+, / Shift+.", "Pitch down / up a semitone"},
                      {"Ctrl+O", "Open a song"},
                      {"Alt+\xE2\x86\x91 / Alt+\xE2\x86\x93", "Previous / next song in the list"},
                      {"Ctrl+B / Ctrl+R", "Song list / Loop & sections panel"},
                      {"Ctrl+1 / Ctrl+2", "Practice / Stems view"},
                      {"F11", "Focus mode: the waveform takes the window"},
                      {"F1 or ?", "This sheet"}}},
        {"Waveform", {{"+ / -  or  \xE2\x86\x91 / \xE2\x86\x93", "Zoom in / out"},
                      {"Shift+\xE2\x86\x91 / \xE2\x86\x93,  Alt+wheel", "Amplitude zoom (spectrum: frequency)"},
                      {"S", "Waveform / Split / Spectrum view"},
                      {"\xE2\x86\x90 / \xE2\x86\x92", "Scroll (Shift: a page)"},
                      {"Home / End", "Start / end of the song"},
                      {"0 or F", "Fit the whole song"},
                      {"Z", "Zoom to the selection"},
                      {"Shift+C", "Center on the playhead"},
                      {"P", "Follow the playhead on / off"}}},
        {"Loop", {{"L / Esc", "Loop on / off / clear the loop"},
                  {"[ / ]", "Set loop start / end at the playhead"},
                  {"B / Shift+B", "Loop this bar / this section"},
                  {"Ctrl+\xE2\x86\x90 / \xE2\x86\x92", "Nudge the start a beat (+Shift: the end)"},
                  {"Ctrl+\xE2\x86\x91 / \xE2\x86\x93", "Double / halve the loop"},
                  {"PgUp / PgDn", "Move the loop back / forward"},
                  {"M", "Save the loop as a section"},
                  {"1 - 9", "Loop section 1 - 9"},
                  {"C / T", "Count-in / auto speed-up"}}},
        {"Guitar & stems", {{"G", "Guitar only \xE2\x86\x92 Play along \xE2\x86\x92 Full mix"},
                            {"I", "Tune in: hear one box of the sound"},
                            {"Z", "Zoom the view to the loop"},
                            {"Shift+, / Shift+.", "Retune a semitone (alternate tunings)"},
                            {"Ctrl+click S", "Solo one stem exclusively"},
                            {"Double-click a fader", "Back to 100 %"},
                            {"Shift+drag a lane", "New loop on the Stems tab"},
                            {"Alt+drag", "Loop edges without beat snap"}}},
        {"Editing", {{"Drag / Shift+click", "Select / extend the selection"},
                     {"Ctrl+X / C / V", "Cut / copy / paste at the playhead"},
                     {"Del / Ctrl+T", "Delete / crop to the selection"},
                     {"Ctrl+Z / Ctrl+Y", "Undo / redo (Edit > History panel)"},
                     {"Ctrl+A", "Select the whole song"},
                     {"Ctrl+L", "Loop the selection (Ctrl+Shift+L: select the loop)"},
                     {"Ctrl+S", "Save (Ctrl+Shift+S Save As, Ctrl+Shift+E Export)"}}},
    };
    return g;
}

// Where each caption and row of the sheet goes (DIP): one group per column when the five columns fit (1500 DIP),
// else the groups flow through 4 (or 3) columns, a group going on in the next column when it does not fit, so the
// sheet stays inside a 1280x720 window.
struct Placed { int col; int y; const Group* g; const Row* r; };   // r == nullptr: the group's caption

std::vector<Placed> PlaceGroups(int cols, int* heightDip)
{
    const auto& groups = Groups();
    std::vector<Placed> out;
    if (cols >= int(groups.size())) {
        int bottom = 0;
        for (size_t gi = 0; gi < groups.size(); ++gi) {
            int y = 96;
            out.push_back({int(gi), y, &groups[gi], nullptr});
            y += 24;
            for (const Row& r : groups[gi].rows) { out.push_back({int(gi), y, &groups[gi], &r}); y += 36; }
            bottom = std::max(bottom, y);
        }
        *heightDip = std::max(470, bottom + 14);
        return out;
    }
    for (int limit = 96 + 24 + 36; limit < 4000; limit += 12) {
        out.clear();
        int col = 0, y = 96, bottom = 0;
        for (const Group& g : groups) {
            const int gap = y > 96 ? 14 : 0;
            const int keep = std::min<int>(2, int(g.rows.size()));   // a caption never ends a column with < 2 rows
            if (y + gap + 24 + keep * 36 > limit) { ++col; y = 96; }
            else y += gap;
            out.push_back({col, y, &g, nullptr});
            y += 24;
            for (const Row& r : g.rows) {
                if (y + 36 > limit) { ++col; y = 96; }
                out.push_back({col, y, &g, &r});
                y += 36;
                bottom = std::max(bottom, y);
            }
        }
        if (col < cols) { *heightDip = bottom + 14; return out; }
    }
    *heightDip = 470;
    return out;
}

class ShortcutsView : public wxWindow {
public:
    // maxWidthPx: the room there is (the window it opens over); fewer columns when five do not fit
    ShortcutsView(wxWindow* parent, int maxWidthPx) : wxWindow(parent, wxID_ANY)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
        const int n = int(Groups().size());
        auto widthFor = [](int cols) { return 2 * 28 + cols * 266 + (cols - 1) * 28; };
        m_cols = n;
        if (maxWidthPx > 0 && FromDIP(1500) > maxWidthPx) m_cols = FromDIP(widthFor(4)) <= maxWidthPx ? 4 : 3;
        int h = 0;
        m_placed = PlaceGroups(m_cols, &h);
        SetMinSize(FromDIP(wxSize(m_cols == n ? 1500 : widthFor(m_cols), h)));
    }
    int columns() const { return m_cols; }

private:
    int m_cols = 5;
    std::vector<Placed> m_placed;

    void paint()
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(C(pal::bg1)));
        dc.Clear();
        auto gcp = MakeGc(dc);
        if (!gcp) return;
        wxGraphicsContext* gc = gcp.get();
        const wxSize sz = GetClientSize();
        const int pad = FromDIP(28);
        gc->SetFont(Font(Type::Display), C(pal::text));
        gc->DrawText("Keyboard shortcuts", pad, FromDIP(22));
        gc->SetFont(Font(Type::Small), C(pal::text3));
        gc->DrawText("Single keys work anywhere except while typing in a field.", pad, FromDIP(58));
        const int colGap = FromDIP(28);
        const int colW = (sz.x - 2 * pad - colGap * (m_cols - 1)) / m_cols;
        for (const Placed& p : m_placed) {
            const int x = pad + p.col * (colW + colGap);
            const int y = FromDIP(p.y);
            if (!p.r) {
                gc->SetFont(Font(Type::Caption), C(pal::accent));
                gc->DrawText(wxString(p.g->title).Upper(), x, y);
                continue;
            }
            {
                const Row& r = *p.r;
                double kw = 0;
                DrawKeycap(gc, wxString::FromUTF8(r.keys), x, y + FromDIP(12), Font(Type::Small), &kw, FromDIP(7), FromDIP(22));
                gc->SetFont(Font(Type::Small), C(pal::text2));
                const wxString what = wxString::FromUTF8(r.what);
                double tw = 0, th = 0;
                gc->GetTextExtent(what, &tw, &th);
                const double tx = x + std::max<double>(kw + FromDIP(10), FromDIP(118));
                if (tx + tw > x + colW) {
                    // wrap long descriptions onto two lines
                    const wxArrayString words = wxSplit(what, ' ');
                    wxString l1;
                    size_t k = 0;
                    for (; k < words.size(); ++k) {
                        const wxString t = l1.empty() ? words[k] : l1 + " " + words[k];
                        double w = 0, h = 0;
                        gc->GetTextExtent(t, &w, &h);
                        if (tx + w > x + colW && !l1.empty()) break;
                        l1 = t;
                    }
                    wxString l2;
                    for (; k < words.size(); ++k) l2 += (l2.empty() ? "" : " ") + words[k];
                    gc->DrawText(l1, tx, y + FromDIP(12) - th);
                    gc->DrawText(l2, tx, y + FromDIP(12));
                } else {
                    gc->DrawText(what, tx, y + FromDIP(12) - th / 2);
                }
            }
        }
    }
};
} // namespace

void ShowShortcuts(wxWindow* parent)
{
    wxDialog dlg(parent, wxID_ANY, "Keyboard shortcuts", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE);
    dlg.SetBackgroundColour(C(pal::bg1));
    auto* s = new wxBoxSizer(wxVERTICAL);
    // The room: the window it opens over (and the screen), less the dialog's own frame.
    int room = 0;
    if (wxWindow* top = parent ? wxGetTopLevelParent(parent) : nullptr) room = top->GetSize().x;
    const int di = parent ? wxDisplay::GetFromWindow(parent) : wxNOT_FOUND;
    const wxRect disp = wxDisplay(unsigned(di == wxNOT_FOUND ? 0 : di)).GetClientArea();
    if (disp.width > 0) room = room > 0 ? std::min(room, disp.width) : disp.width;
    if (room > 0) room -= dlg.FromDIP(24);
    s->Add(new ShortcutsView(&dlg, room), 1, wxEXPAND);
    auto* done = new Button(&dlg, wxID_OK, "Done", Icon::None, Button::Kind::Primary);
    done->setMinWidth(dlg.FromDIP(96));
    done->Bind(wxEVT_BUTTON, [&dlg](wxCommandEvent&) { dlg.EndModal(wxID_OK); });
    s->Add(done, 0, wxALIGN_RIGHT | wxRIGHT | wxBOTTOM, dlg.FromDIP(24));
    dlg.SetSizerAndFit(s);
    dlg.Bind(wxEVT_CHAR_HOOK, [&dlg](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_ESCAPE || e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_F1) dlg.EndModal(wxID_OK);
        else e.Skip();
    });
    StyleTopLevel(&dlg);
    dlg.CentreOnParent();
    dlg.ShowModal();
}

} // namespace rm::ui
