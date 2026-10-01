#include "loop/LoopSidePanel.h"
#include "app/AppContext.h"
#include "loop/LoopControls.h"
#include "loop/LoopLane.h"
#include "stretch/TimeStretch.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dc.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/vlbox.h>

#include <algorithm>
#include <cmath>

namespace rm {

// ---------------------------------------------------------------------------
// SectionList: dark owner-drawn list of the song's sections.
// ---------------------------------------------------------------------------
class SectionList : public wxVListBox {
public:
    SectionList(wxWindow* parent, LoopControls* loop)
        : wxVListBox(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS), m_loop(loop)
    {
        SetBackgroundColour(wxColour(30, 33, 40));
        SetMinSize(FromDIP(wxSize(250, 160)));
        Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent& e) { m_loop->loopSection(e.GetSelection()); });
        Bind(wxEVT_LISTBOX, [this](wxCommandEvent& e) {
            // Single click selects and loops the section (like Moises' "Loop").
            if (e.GetSelection() >= 0 && e.GetSelection() != m_loop->activeSection()) m_loop->loopSection(e.GetSelection());
        });
        Bind(wxEVT_CONTEXT_MENU, [this](wxContextMenuEvent& e) {
            wxPoint p = e.GetPosition() == wxDefaultPosition ? wxPoint(0, 0) : ScreenToClient(e.GetPosition());
            int n = VirtualHitTest(p.y);
            if (n == wxNOT_FOUND) n = GetSelection();
            if (n != wxNOT_FOUND) { SetSelection(n); m_loop->showSectionMenu(this, n); }
        });
        Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            const int n = GetSelection();
            if (n == wxNOT_FOUND) { e.Skip(); return; }
            if (e.GetKeyCode() == WXK_F2) beginRename(n);
            else if (e.GetKeyCode() == WXK_DELETE) m_loop->removeSection(n);
            else if (e.GetKeyCode() == WXK_RETURN || e.GetKeyCode() == WXK_NUMPAD_ENTER) m_loop->loopSection(n);
            else e.Skip();
        });
    }

    void sync()
    {
        const size_t n = m_loop->sections().size();
        if (GetItemCount() != n) SetItemCount(n);
        const int act = m_loop->activeSection();
        if (GetSelection() != act) {
            SetSelection(act);
            if (act >= 0) ScrollToRow(size_t(std::max(0, act - 2)));
        }
        RefreshAll();
    }

    void beginRename(int n)
    {
        if (n < 0 || n >= int(m_loop->sections().size())) return;
        endRename(false);
        SetSelection(n);
        ScrollToRow(size_t(n));
        wxRect r = GetItemRect(size_t(n));
        r.Deflate(FromDIP(6), FromDIP(4));
        r.height = FromDIP(22);
        m_edit = new wxTextCtrl(this, wxID_ANY, wxString::FromUTF8(m_loop->sections()[size_t(n)].name), r.GetPosition(),
                                r.GetSize(), wxTE_PROCESS_ENTER);
        m_editIndex = n;
        m_edit->SelectAll();
        m_edit->SetFocus();
        m_edit->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { CallAfter([this] { endRename(true); }); });
        m_edit->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { e.Skip(); CallAfter([this] { endRename(true); }); });
        m_edit->Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE) CallAfter([this] { endRename(false); }); else e.Skip();
        });
    }

private:
    void endRename(bool commit)
    {
        if (!m_edit) return;
        wxTextCtrl* ed = m_edit;
        m_edit = nullptr;
        const std::string name = ed->GetValue().Trim().Trim(false).utf8_string();
        ed->Destroy();
        if (commit && !name.empty()) m_loop->renameSection(m_editIndex, name);
        SetFocus();
    }

    wxCoord OnMeasureItem(size_t) const override { return FromDIP(40); }

    void OnDrawBackground(wxDC& dc, const wxRect& r, size_t n) const override
    {
        const bool sel = IsSelected(n);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(sel ? wxColour(40, 56, 92) : wxColour(30, 33, 40)));
        dc.DrawRectangle(r);
        dc.SetPen(wxPen(wxColour(44, 48, 57)));
        dc.DrawLine(r.x, r.GetBottom(), r.GetRight() + 1, r.GetBottom());
    }

    void OnDrawItem(wxDC& dc, const wxRect& r, size_t n) const override
    {
        const auto& secs = m_loop->sections();
        if (n >= secs.size()) return;
        const Section& s = secs[n];
        const bool active = int(n) == m_loop->activeSection();
        const wxColour c = SectionColour(s.name);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c));
        dc.DrawRoundedRectangle(r.x + FromDIP(6), r.y + FromDIP(7), FromDIP(4), r.height - FromDIP(14), FromDIP(2));

        const int x = r.x + FromDIP(16);
        wxFont f = GetFont();
        dc.SetFont(active ? f.Bold() : f);
        dc.SetTextForeground(wxColour(236, 238, 243));
        wxString title = wxString::FromUTF8(s.name);
        if (active) title = wxString::FromUTF8("\xE2\x9F\xB3 ") + title + (m_loop->enabled() ? "" : " (off)");
        dc.DrawText(title, x, r.y + FromDIP(4));

        const wxString start = FormatClock(s.a, false);
        const int tw = dc.GetTextExtent(start).x;
        dc.SetFont(f);
        dc.SetTextForeground(wxColour(170, 176, 190));
        dc.DrawText(start, r.GetRight() - tw - FromDIP(10), r.y + FromDIP(4));

        // second line: range and length in bars
        wxString sub = FormatClock(s.a, true) + wxString::FromUTF8(" \xE2\x80\x93 ") + FormatClock(s.b, true);
        const int ia = m_loop->barNear(s.a, 2205), ib = m_loop->barNear(s.b, 2205);
        if (ia >= 0 && ib > ia)
            sub += wxString::Format(wxString::FromUTF8(" \xC2\xB7 %d bars"), ib - ia);
        else
            sub += wxString::Format(wxString::FromUTF8(" \xC2\xB7 %.1f s"), FramesToSeconds(s.b - s.a));
        dc.SetFont(f.Scaled(0.85f));
        dc.SetTextForeground(wxColour(128, 136, 152));
        dc.DrawText(sub, x, r.y + FromDIP(21));

        // playhead marker
        const int64_t ph = m_loop->playhead();
        if (ph >= s.a && ph < s.b) {
            const int w = r.width - FromDIP(26);
            const int px = x + int(double(ph - s.a) / double(s.b - s.a) * w);
            dc.SetPen(wxPen(wxColour(255, 82, 82), FromDIP(2)));
            dc.DrawLine(x, r.GetBottom() - FromDIP(2), px, r.GetBottom() - FromDIP(2));
        }
    }

    LoopControls* m_loop;
    wxTextCtrl* m_edit = nullptr;
    int m_editIndex = -1;
};

// ---------------------------------------------------------------------------

LoopSidePanel::LoopSidePanel(wxWindow* parent, LoopControls* loop) : wxPanel(parent), m_loop(loop)
{
    const int gap = FromDIP(6);
    auto* s = new wxBoxSizer(wxVERTICAL);

    // Header
    auto* head = new wxBoxSizer(wxHORIZONTAL);
    auto* title = new wxStaticText(this, wxID_ANY, "Sections");
    title->SetFont(title->GetFont().Bold().Scaled(1.15f));
    head->Add(title, 0, wxALIGN_CENTER_VERTICAL);
    m_count = new wxStaticText(this, wxID_ANY, "");
    m_count->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    head->Add(m_count, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    head->AddStretchSpacer();
    auto* add = new wxButton(this, wxID_ANY, "+ Save loop", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    add->SetToolTip("Save the current loop as a named section (M)");
    head->Add(add, 0, wxALIGN_CENTER_VERTICAL);
    auto* detect = new wxButton(this, wxID_ANY, "Detect", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    detect->SetToolTip("Re-detect song sections automatically (replaces the list)");
    head->Add(detect, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    s->Add(head, 0, wxEXPAND | wxBOTTOM, gap);

    m_list = new SectionList(this, loop);
    s->Add(m_list, 1, wxEXPAND | wxBOTTOM, gap);

    // Trainer
    auto* box = new wxStaticBoxSizer(wxVERTICAL, this, "Practice trainer");
    wxWindow* bp = box->GetStaticBox();
    auto* r1 = new wxBoxSizer(wxHORIZONTAL);
    m_countIn = new wxCheckBox(bp, wxID_ANY, "Count-in");
    m_countIn->SetToolTip("Metronome clicks at the song tempo before the loop starts (C)");
    r1->Add(m_countIn, 0, wxALIGN_CENTER_VERTICAL);
    m_countLen = new wxChoice(bp, wxID_ANY);
    m_countLen->Append("1 bar");
    m_countLen->Append("2 bars");
    m_countLen->Append("2 beats");
    m_countLen->SetSelection(0);
    r1->Add(m_countLen, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    m_countEvery = new wxCheckBox(bp, wxID_ANY, "every pass");
    r1->Add(m_countEvery, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    box->Add(r1, 0, wxALL, FromDIP(4));

    auto spin = [&](int lo, int hi, int v) {
        auto* c = new wxSpinCtrl(bp, wxID_ANY, wxString::Format("%d", v), wxDefaultPosition, FromDIP(wxSize(58, -1)),
                                 wxSP_ARROW_KEYS, lo, hi, v);
        return c;
    };
    auto* r2 = new wxBoxSizer(wxHORIZONTAL);
    m_speedUp = new wxCheckBox(bp, wxID_ANY, "Speed up from");
    m_speedUp->SetToolTip("Start slow and speed up automatically as you nail the loop (T)");
    r2->Add(m_speedUp, 0, wxALIGN_CENTER_VERTICAL);
    m_from = spin(int(kMinSpeed * 100), int(kMaxSpeed * 100), 70);
    r2->Add(m_from, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    r2->Add(new wxStaticText(bp, wxID_ANY, "% to"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    m_to = spin(int(kMinSpeed * 100), int(kMaxSpeed * 100), 100);
    r2->Add(m_to, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    r2->Add(new wxStaticText(bp, wxID_ANY, "%"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    box->Add(r2, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4));

    auto* r3 = new wxBoxSizer(wxHORIZONTAL);
    r3->Add(new wxStaticText(bp, wxID_ANY, "by +"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(20));
    m_step = spin(1, 50, 5);
    r3->Add(m_step, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    r3->Add(new wxStaticText(bp, wxID_ANY, "% every"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    m_every = spin(1, 99, 2);
    r3->Add(m_every, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    r3->Add(new wxStaticText(bp, wxID_ANY, "passes"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    box->Add(r3, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4));

    m_status = new wxStaticText(bp, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
    m_status->SetForegroundColour(wxColour(0, 110, 200));
    box->Add(m_status, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(4));
    s->Add(box, 0, wxEXPAND | wxBOTTOM, gap);

    // Tempo
    auto* tr = new wxBoxSizer(wxHORIZONTAL);
    m_tempo = new wxStaticText(this, wxID_ANY, "Tempo: detecting...");
    tr->Add(m_tempo, 1, wxALIGN_CENTER_VERTICAL);
    auto* barOne = new wxButton(this, wxID_ANY, "Bar 1 here", wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
    barOne->SetToolTip("Move the bar grid so a bar starts at the beat nearest the playhead");
    tr->Add(barOne, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(tr, 0, wxEXPAND | wxBOTTOM, gap);

    auto* keys = new wxStaticText(this, wxID_ANY,
        wxString::FromUTF8("L loop \xC2\xB7 [ ] set A/B \xC2\xB7 B bar \xC2\xB7 Shift+B section \xC2\xB7 M save\n"
                           "Ctrl+\xE2\x86\x90\xE2\x86\x92 nudge A (+Shift: B) \xC2\xB7 Ctrl+\xE2\x86\x91\xE2\x86\x93 \xC3\x97" "2 / \xC2\xBD\n"
                           "PgUp/PgDn move loop \xC2\xB7 1-9 loop section \xC2\xB7 C count-in \xC2\xB7 T speed-up"));
    keys->SetFont(keys->GetFont().Scaled(0.85f));
    keys->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    s->Add(keys, 0, wxEXPAND);

    SetSizer(s);
    SetMinSize(wxSize(FromDIP(300), -1));

    add->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int i = m_loop->addLoopAsSection();
        if (i >= 0) m_list->beginRename(i);
    });
    detect->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_loop->detectSections(true); });
    barOne->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_loop->setBarOneAt(m_loop->playhead()); });
    for (wxCheckBox* c : {m_countIn, m_countEvery, m_speedUp}) c->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { pushTrainer(); });
    m_countLen->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { pushTrainer(); });
    for (wxSpinCtrl* c : {m_from, m_to, m_step, m_every}) c->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { pushTrainer(); });

    loop->onRenameRequest = [this](int i) { m_list->beginRename(i); };
    loop->addListener([this] { refresh(); });
}

void LoopSidePanel::pushTrainer()
{
    if (m_updating) return;
    TrainerSettings t = m_loop->trainer();
    const int bpb = m_loop->analysisReady() ? m_loop->analysis().beatsPerBar : 4;
    const int sel = m_countLen->GetSelection();
    t.countInBeats = m_countIn->GetValue() ? (sel == 1 ? 2 * bpb : sel == 2 ? 2 : bpb) : 0;
    t.countInEveryPass = m_countEvery->GetValue();
    t.speedUp = m_speedUp->GetValue();
    t.speedStart = m_from->GetValue();
    t.speedTarget = m_to->GetValue();
    t.speedStep = m_step->GetValue();
    t.speedEvery = m_every->GetValue();
    m_loop->setTrainer(t);
}

void LoopSidePanel::refresh()
{
    m_updating = true;
    m_list->sync();
    const size_t n = m_loop->sections().size();
    m_count->SetLabel(n ? wxString::Format("%zu", n) : wxString());
    const TrainerSettings t = m_loop->trainer();
    const int bpb = m_loop->analysisReady() ? m_loop->analysis().beatsPerBar : 4;
    m_countIn->SetValue(t.countInBeats > 0);
    if (t.countInBeats > 0) m_countLen->SetSelection(t.countInBeats == 2 * bpb ? 1 : t.countInBeats == 2 ? 2 : 0);
    m_countEvery->SetValue(t.countInEveryPass);
    m_speedUp->SetValue(t.speedUp);
    if (m_from->GetValue() != t.speedStart) m_from->SetValue(t.speedStart);
    if (m_to->GetValue() != t.speedTarget) m_to->SetValue(t.speedTarget);
    if (m_step->GetValue() != t.speedStep) m_step->SetValue(t.speedStep);
    if (m_every->GetValue() != t.speedEvery) m_every->SetValue(t.speedEvery);
    if (m_loop->analysisReady() && m_loop->analysis().bpm > 0)
        m_tempo->SetLabel(wxString::Format(wxString::FromUTF8("Tempo \xE2\x89\x88 %.1f BPM \xC2\xB7 %d/4 \xC2\xB7 %zu bars"),
                                           m_loop->analysis().bpm, bpb, m_loop->bars().size()));
    else
        m_tempo->SetLabel(m_loop->analysisReady() ? "Tempo: not detected" : "Tempo: detecting...");
    m_updating = false;
    tick();
}

void LoopSidePanel::tick()
{
    auto c = m_loop->controller();
    wxString st;
    const TrainerSettings t = m_loop->trainer();
    if (m_loop->enabled()) {
        st = wxString::Format("Pass %d", c->passes() + 1);
        if (c->inCountIn()) st += "  \xB7  counting in";
        if (t.speedUp) {
            const int sp = int(std::lround(c->trainerSpeed() * 100));
            st += wxString::Format(wxString::FromUTF8("  \xC2\xB7  speed %d%%"), sp);
            if (sp < t.speedTarget) {
                const int left = t.speedEvery - (c->trainerPasses() % t.speedEvery);
                st += wxString::Format(wxString::FromUTF8(" \xE2\x86\x92 %d%% in %d pass%s"), std::min(t.speedTarget, sp + t.speedStep),
                                       left, left == 1 ? "" : "es");
            } else {
                st += " (target)";
            }
        }
    } else {
        st = "Turn the loop on to start practising";
    }
    if (m_status->GetLabel() != st) m_status->SetLabel(st);
    m_list->RefreshAll();
}

} // namespace rm
