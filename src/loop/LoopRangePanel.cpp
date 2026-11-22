#include "loop/LoopRangePanel.h"
#include "loop/LoopControls.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "waveform/WaveformPanel.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/timer.h>

#include <algorithm>
#include <memory>

namespace rm {

namespace {

// Two stacked chevrons at the right edge of a field. Never takes focus.
class Spin : public wxWindow {
public:
    Spin(wxWindow* parent, std::function<void(int dir, bool shift, bool alt)> onStep)
        : wxWindow(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE), m_onStep(std::move(onStep)), m_timer(this)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(FromDIP(wxSize(14, 20)));
        SetCursor(wxCursor(wxCURSOR_HAND));
        Bind(wxEVT_PAINT, &Spin::onPaint, this);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            m_dir = e.GetY() < GetClientSize().y / 2 ? 1 : -1;
            m_shift = e.ShiftDown();
            m_alt = e.AltDown();
            if (!HasCapture()) CaptureMouse();
            m_onStep(m_dir, m_shift, m_alt);
            m_timer.StartOnce(380);
            Refresh();
        });
        Bind(wxEVT_LEFT_DCLICK, [this](wxMouseEvent& e) {
            m_onStep(e.GetY() < GetClientSize().y / 2 ? 1 : -1, e.ShiftDown(), e.AltDown());
        });
        Bind(wxEVT_LEFT_UP, [this](wxMouseEvent&) { stop(); });
        Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { stop(); });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            const int h = e.GetY() < GetClientSize().y / 2 ? 1 : -1;
            if (h != m_hover) { m_hover = h; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { m_hover = 0; Refresh(); });
        Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
            if (!m_dir) return;
            m_onStep(m_dir, m_shift, m_alt);
            m_timer.StartOnce(55);
        });
        SetToolTip("Nudge by the selected step (Shift: a bar, Alt: one sample)");
    }
    bool AcceptsFocus() const override { return false; }
    bool AcceptsFocusFromKeyboard() const override { return false; }

private:
    void stop()
    {
        m_timer.Stop();
        m_dir = 0;
        if (HasCapture()) ReleaseMouse();
        Refresh();
    }
    void onPaint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const wxSize s = GetClientSize();
        for (int half : {1, -1}) {
            const bool hot = m_hover == half || m_dir == half;
            const double cx = s.x / 2.0, cy = half > 0 ? s.y * 0.30 : s.y * 0.70;
            const double w = FromDIP(3.5), h = FromDIP(2.5);
            wxGraphicsPath p = gc->CreatePath();
            p.MoveToPoint(cx - w, cy + half * h * 0.5);
            p.AddLineToPoint(cx, cy - half * h * 0.9);
            p.AddLineToPoint(cx + w, cy + half * h * 0.5);
            gc->SetPen(wxPen(hot ? ui::C(ui::pal::loop) : ui::C(ui::pal::text3), FromDIP(1.4)));
            gc->StrokePath(p);
        }
    }

    std::function<void(int, bool, bool)> m_onStep;
    wxTimer m_timer;
    int m_dir = 0, m_hover = 0;
    bool m_shift = false, m_alt = false;
};

} // namespace

// ---------------------------------------------------------------------------
// Field: rounded dark box with a borderless text control and a spinner.
// ---------------------------------------------------------------------------
class LoopRangePanel::Field : public wxPanel {
public:
    Field(LoopRangePanel* owner, wxWindow* parent, RangeEdge e, RangeUnit u)
        : wxPanel(parent, wxID_ANY), m_owner(owner), m_edge(e), m_unit(u)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetBackgroundColour(ui::C(ui::pal::bg2));
        m_text = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxTE_PROCESS_ENTER);
        m_text->SetBackgroundColour(ui::C(ui::pal::bg2));
        m_text->SetForegroundColour(ui::C(ui::pal::loop));
        m_text->SetFont(ui::Font(ui::Type::Body));
        m_text->SetMinSize(wxSize(FromDIP(40), -1));
        auto* s = new wxBoxSizer(wxHORIZONTAL);
        s->Add(m_text, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(7));
        m_spin = new Spin(this, [this](int dir, bool shift, bool alt) { nudge(dir, shift, alt, false); });
        s->Add(m_spin, 0, wxEXPAND | wxTOP | wxBOTTOM | wxRIGHT, FromDIP(3));
        SetSizer(s);
        SetMinSize(wxSize(FromDIP(64), FromDIP(28)));

        Bind(wxEVT_PAINT, &Field::onPaint, this);
        m_text->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { m_dirty = true; });
        m_text->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { commit(); });
        m_text->Bind(wxEVT_SET_FOCUS, [this](wxFocusEvent& ev) {
            ev.Skip();
            Refresh();
            CallAfter([this] { if (m_text->HasFocus() && !m_dirty) m_text->SelectAll(); });
        });
        m_text->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& ev) {
            ev.Skip();
            if (m_dirty) CallAfter([this] { if (m_dirty) commit(); });
            Refresh();
        });
        m_text->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& ev) {
            const int k = ev.GetKeyCode();
            if (k == WXK_UP || k == WXK_DOWN || k == WXK_NUMPAD_UP || k == WXK_NUMPAD_DOWN)
                nudge(k == WXK_UP || k == WXK_NUMPAD_UP ? 1 : -1, ev.ShiftDown(), ev.AltDown(), true);
            else if (k == WXK_PAGEUP || k == WXK_PAGEDOWN)
                nudge(k == WXK_PAGEUP ? 1 : -1, true, false, true);
            else if (k == WXK_ESCAPE) {
                m_dirty = false;
                m_error = false;
                m_owner->showStatus("", false);
                m_owner->refresh();
                m_owner->m_loop->waveform()->SetFocus();
            } else
                ev.Skip();
        });
        auto wheel = [this](wxMouseEvent& ev) {
            if (ev.GetWheelRotation() == 0) return;
            nudge(ev.GetWheelRotation() > 0 ? 1 : -1, ev.ShiftDown(), ev.AltDown(), false);
        };
        m_text->Bind(wxEVT_MOUSEWHEEL, wheel);
        Bind(wxEVT_MOUSEWHEEL, wheel);
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent&) { m_text->SetFocus(); });
    }

    void setValue(const wxString& v)
    {
        if (m_dirty && m_text->HasFocus()) return;   // the user is typing here
        if (m_error) return;
        m_dirty = false;
        if (m_text->GetValue() != v) {
            const bool sel = m_text->HasFocus();
            m_text->ChangeValue(v);
            if (sel) m_text->SelectAll();
        }
    }

    bool commit()
    {
        std::string err;
        const bool ok = m_owner->m_loop->typeRange(-1, m_edge, m_unit, m_text->GetValue().utf8_string(), &err);
        m_lastOk = ok;
        m_lastError = err;
        m_error = !ok;
        if (ok) {
            m_dirty = false;
            m_owner->showStatus("", false);
            m_owner->refresh();
            if (m_text->HasFocus()) m_text->SelectAll();
        } else {
            m_owner->showStatus(wxString::FromUTF8(err), true);
        }
        Refresh();
        return ok;
    }

    void nudge(int dir, bool shift, bool alt, bool fromKey)
    {
        if (m_dirty && !commit()) return;
        LoopControls* L = m_owner->m_loop;
        const auto step = shift ? LoopControls::NudgeStep::Bar : alt ? LoopControls::NudgeStep::Sample : L->nudgeStep();
        L->nudge(-1, m_edge, dir, step);
        m_error = false;
        m_dirty = false;
        m_owner->showStatus("", false);
        m_owner->refresh();
        if (fromKey && m_text->HasFocus()) m_text->SelectAll();
    }

    wxTextCtrl* text() const { return m_text; }
    bool lastOk() const { return m_lastOk; }
    const std::string& lastError() const { return m_lastError; }
    void clearError() { m_error = false; Refresh(); }
    void markDirty() { m_dirty = true; }

private:
    void onPaint(wxPaintEvent&)
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(GetParent()->GetBackgroundColour()));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const bool focus = m_text->HasFocus();
        const wxColour border = m_error ? ui::C(ui::pal::danger) : focus ? ui::C(ui::pal::loop) : ui::C(ui::pal::line);
        wxRect r = GetClientRect();
        r.Deflate(1);
        ui::FillRoundRect(gc.get(), r, FromDIP(5), ui::C(ui::pal::bg2), border, focus || m_error ? FromDIP(1.4) : 1.0);
    }

    LoopRangePanel* m_owner;
    RangeEdge m_edge;
    RangeUnit m_unit;
    wxTextCtrl* m_text = nullptr;
    Spin* m_spin = nullptr;
    bool m_dirty = false, m_error = false, m_lastOk = false;
    std::string m_lastError;
};

// ---------------------------------------------------------------------------

LoopRangePanel::LoopRangePanel(wxWindow* parent, LoopControls* loop) : wxPanel(parent), m_loop(loop)
{
    SetBackgroundColour(parent->GetBackgroundColour());
    SetFont(ui::Font(ui::Type::Body));
    auto* s = new wxBoxSizer(wxVERTICAL);

    auto* head = new wxBoxSizer(wxHORIZONTAL);
    head->Add(new ui::Caption(this, "LOOP RANGE", ui::pal::text2), 0, wxALIGN_CENTER_VERTICAL);
    m_state = new ui::Caption(this, "", ui::pal::text3, ui::Type::Small);
    head->Add(m_state, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    m_loopBtn = new ui::Button(this, wxID_ANY, "Loop", ui::Icon::Loop, ui::Button::Kind::Toggle);
    m_loopBtn->setAccent(ui::C(ui::pal::loop));
    m_loopBtn->setHeight(FromDIP(28));
    m_loopBtn->setIconSize(FromDIP(14));
    m_loopBtn->SetToolTip("Loop on/off (L). Turning it on loops exactly a part you highlighted while the loop was off; "
                          "otherwise it brings the last loop back (a highlight made with Ctrl+drag stays for editing). "
                          "With nothing highlighted and no loop yet it loops the bar under the playhead. While the loop is on, "
                          "dragging a new part on the waveform moves the loop there (Ctrl+drag: highlight only).");
    head->Add(m_loopBtn, 0, wxALIGN_CENTER_VERTICAL);
    m_toolsBtn = new ui::Button(this, wxID_ANY, "Loop tools", ui::Icon::None, ui::Button::Kind::Secondary);
    m_toolsBtn->setDropdown(true);
    m_toolsBtn->setHeight(FromDIP(28));
    m_toolsBtn->SetToolTip("Every loop action with its shortcut: loop a bar or section, set start/end at the playhead, "
                           "nudge, double/halve, move, Bar 1 here, re-detect sections");
    head->Add(m_toolsBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
    s->Add(head, 0, wxEXPAND | wxBOTTOM, FromDIP(6));

    auto* grid = new wxFlexGridSizer(4, FromDIP(5), FromDIP(5));
    for (int c = 1; c < 4; ++c) grid->AddGrowableCol(c, 1);
    grid->AddSpacer(1);
    for (const char* h : {"Start", "End", "Length"}) {
        auto* cap = new ui::Caption(this, h, ui::pal::text3, ui::Type::Small);
        grid->Add(cap, 0, wxLEFT, FromDIP(8));
    }
    static const char* kUnitLabel[] = {"Time", "Bars", "Samples"};
    static const char* kTips[] = {
        "Minutes:seconds.milliseconds. Type 1:04.7, 64.7 or +0.25 (relative). Up/Down nudge.",
        "Bar.beat.tick (960 ticks per beat). Type 33, 33.2 or 33.2.480; lengths are bars.beats.ticks (4 = four bars).",
        "Exact sample index at 44.1 kHz.",
    };
    for (int u = 0; u < 3; ++u) {
        auto* lbl = new ui::Caption(this, kUnitLabel[u], ui::pal::text2, ui::Type::Small);
        m_unitLbl[u] = lbl;
        grid->Add(lbl, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(2));
        for (int e = 0; e < 3; ++e) {
            auto* f = new Field(this, this, RangeEdge(e), RangeUnit(u));
            f->text()->SetToolTip(wxString(kTips[u]) + "\nAny field also takes another unit: 1:04.7 (time), b33.2 (bars), 2853270smp.");
            m_fields[u][e] = f;
            grid->Add(f, 1, wxEXPAND);
        }
    }
    s->Add(grid, 0, wxEXPAND);

    auto* nr = new wxBoxSizer(wxHORIZONTAL);
    nr->Add(new ui::Caption(this, "Nudge", ui::pal::text3, ui::Type::Small), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(8));
    m_step = new ui::Segmented(this, wxID_ANY,
                               {{"1 smp", ui::Icon::None}, {"1 ms", ui::Icon::None}, {"10 ms", ui::Icon::None},
                                {"Beat", ui::Icon::None}, {"Bar", ui::Icon::None}});
    m_step->SetFont(ui::Font(ui::Type::Small));
    m_step->InvalidateBestSize();
    m_step->SetToolTip("Step for Up/Down, the spinners and the mouse wheel in the range fields");
    nr->Add(m_step, 1, wxALIGN_CENTER_VERTICAL);
    s->Add(nr, 0, wxEXPAND | wxTOP, FromDIP(8));
    m_nudgeRow = nr;
    m_sizer = s;

    // Edge behavior: (o) Snap  (o) Zero-cross
    auto* br = new wxBoxSizer(wxHORIZONTAL);
    m_snap = new ui::Switch(this, wxID_ANY, "Snap");
    m_snap->SetToolTip("Snap dragged loop edges to bars, beats, sections and the playhead (hold Alt to bypass)");
    br->Add(m_snap, 0, wxALIGN_CENTER_VERTICAL);
    m_zero = new ui::Switch(this, wxID_ANY, "Zero-cross");
    m_zero->SetToolTip("Move loop and section edges to the nearest zero crossing (within 10 ms)");
    br->Add(m_zero, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
    s->Add(br, 0, wxEXPAND | wxTOP, FromDIP(6));

    // The two loop actions, side by side and full size: [x Clear loop] [Save as section]
    // (user feedback 2026-11-12: clearing a loop needs a plain, prominent button).
    auto* ar = new wxBoxSizer(wxHORIZONTAL);
    m_clearBtn = new ui::Button(this, wxID_ANY, "Clear loop", ui::Icon::Close, ui::Button::Kind::Secondary);
    m_clearBtn->setHeight(FromDIP(30));
    m_clearBtn->setIconSize(FromDIP(14));
    m_clearBtn->SetToolTip("Remove the loop and its marks from the waveform (Esc)");
    ar->Add(m_clearBtn, 1, wxALIGN_CENTER_VERTICAL);
    auto* save = m_saveBtn = new ui::Button(this, wxID_ANY, "Save as section", ui::Icon::Bookmark, ui::Button::Kind::Secondary);
    save->setHeight(FromDIP(30));
    save->setIconSize(FromDIP(14));
    save->SetToolTip("Save this exact loop range as a named section in the list below (M)");
    ar->Add(save, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    s->Add(ar, 0, wxEXPAND | wxTOP, FromDIP(8));

    m_msg = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE | wxST_ELLIPSIZE_END);
    m_msg->SetFont(ui::Font(ui::Type::Small));
    s->Add(m_msg, 0, wxEXPAND | wxTOP, FromDIP(2));
    showStatus("", false);
    SetSizer(s);

    m_zero->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { m_loop->setZeroCross(m_zero->GetValue()); });
    m_snap->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { m_loop->setSnapOn(m_snap->GetValue()); });
    m_loopBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_loop->setEnabled(!m_loop->enabled()); });
    m_toolsBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_loop->showMenu(m_toolsBtn); });
    m_clearBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (m_loop->hasRegion()) m_loop->clear(); });
    m_step->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent& e) { m_loop->setNudgeStep(LoopControls::NudgeStep(e.GetInt())); });
    save->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int i = m_loop->addLoopAsSection();
        if (i >= 0 && m_loop->onRenameRequest) m_loop->onRenameRequest(i);
    });
    loop->addListener([this] { refresh(); });
    refresh();
}

wxWindow* LoopRangePanel::clearButton() const { return m_clearBtn; }

void LoopRangePanel::setCompact(int level)
{
    level = std::clamp(level, 0, 3);
    if (level == m_compact) return;
    m_compact = level;
    const bool samples = level < 1, nudge = level < 2, hint = level < 3;
    m_unitLbl[int(RangeUnit::Samples)]->Show(samples);
    for (int e = 0; e < 3; ++e) m_fields[int(RangeUnit::Samples)][e]->Show(samples);
    m_sizer->Show(m_nudgeRow, nudge, true);
    m_msg->Show(hint || m_error);   // level 3: the key hint goes (an error message still shows)
    Layout();
}

void LoopRangePanel::showStatus(const wxString& msg, bool error)
{
    m_error = error;
    m_msg->SetForegroundColour(error ? ui::C(ui::pal::danger) : ui::C(ui::pal::text3));
    wxString hint;
    if (error || !msg.empty()) hint = msg;
    else if (!m_loop->hasRegion()) hint = "No loop yet: highlight part of the waveform and press L, click a section, or press B";
    else hint = wxString::FromUTF8("Enter applies \xC2\xB7 \xE2\x86\x91\xE2\x86\x93 nudge \xC2\xB7 Shift bar \xC2\xB7 Alt 1 sample");
    m_msg->SetLabel(hint);
    m_msg->Refresh();
    // Compact level 3 has no room for the key hint, but a message (a typing error) still shows.
    if (m_compact >= 3 && m_msg->IsShown() != (error || !msg.empty())) {
        m_msg->Show(error || !msg.empty());
        if (GetParent()) GetParent()->Layout();
    }
}

void LoopRangePanel::refresh()
{
    const bool has = m_loop->hasRegion();
    const BeatGrid g = m_loop->grid();
    const int64_t a = m_loop->loopA(), b = m_loop->loopB();
    for (int u = 0; u < 3; ++u)
        for (int e = 0; e < 3; ++e) {
            wxString v;
            if (has) {
                const RangeUnit unit = RangeUnit(u);
                v = wxString::FromUTF8(e == 0 ? FormatPosition(a, unit, g) : e == 1 ? FormatPosition(b, unit, g) : FormatLength(a, b, unit, g));
            }
            m_fields[u][e]->setValue(v);
        }
    if (m_step->GetSelection() != int(m_loop->nudgeStep())) m_step->SetSelection(int(m_loop->nudgeStep()));
    if (m_zero->GetValue() != m_loop->zeroCross()) m_zero->SetValue(m_loop->zeroCross());
    if (m_snap->GetValue() != m_loop->snapOn()) m_snap->SetValue(m_loop->snapOn());
    if (m_loopBtn->checked() != m_loop->enabled()) m_loopBtn->setChecked(m_loop->enabled());
    m_saveBtn->Enable(has);
    m_clearBtn->Enable(has);
    const wxString st = wxString::FromUTF8(m_loop->loopStateText());
    if (m_state->GetLabel() != st) {
        m_state->SetLabel(st);
        m_state->setColor(m_loop->enabled() ? ui::pal::loop : ui::pal::text3);
    }
    // No loop yet: the hint line says how to make one (the fields are empty).
    if (!m_error) {
        const bool hadLoop = m_hintHasLoop;
        m_hintHasLoop = has;
        if (hadLoop != has || m_msg->GetLabel().empty()) showStatus("", false);
    }
}

bool LoopRangePanel::typeInto(RangeEdge e, RangeUnit u, const wxString& text, std::string* error)
{
    Field* f = field(e, u);
    f->clearError();
    f->text()->SetFocus();
    f->text()->SetValue(text);          // like typing: fires wxEVT_TEXT
    f->markDirty();
    wxCommandEvent ev(wxEVT_TEXT_ENTER, f->text()->GetId());
    ev.SetEventObject(f->text());
    ev.SetString(text);
    f->text()->GetEventHandler()->ProcessEvent(ev);   // the Enter key
    if (error) *error = f->lastError();
    return f->lastOk();
}

void LoopRangePanel::keyInto(RangeEdge e, RangeUnit u, int keyCode, bool shift, bool alt)
{
    Field* f = field(e, u);
    f->text()->SetFocus();
    wxKeyEvent ev(wxEVT_KEY_DOWN);
    ev.m_keyCode = keyCode;
    ev.m_shiftDown = shift;
    ev.m_altDown = alt;
    ev.SetEventObject(f->text());
    f->text()->GetEventHandler()->ProcessEvent(ev);
}

wxString LoopRangePanel::fieldText(RangeEdge e, RangeUnit u) const { return field(e, u)->text()->GetValue(); }

void LoopRangePanel::showTyping(RangeEdge e, RangeUnit u, const wxString& text)
{
    Field* f = field(e, u);
    f->text()->SetFocus();
    f->text()->ChangeValue(text);
    f->markDirty();
    f->text()->SetInsertionPointEnd();
    f->Refresh();
}

} // namespace rm
