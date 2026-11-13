#include "loop/LoopSidePanel.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "countin/CountIn.h"
#include "loop/LoopControls.h"
#include "loop/LoopLane.h"
#include "loop/LoopRangePanel.h"
#include "stretch/TimeStretch.h"
#include "ui/Widgets.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dc.h>
#include <wx/dcclient.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/tokenzr.h>
#include <wx/vlbox.h>

#include <algorithm>
#include <cmath>

namespace rm {
namespace {
// Sections are never detected unasked (user feedback 2026-11-12), so an empty list says how to make one.
const char* const kEmptySections =
    "No sections yet. Loop a part and press M (Save as section) to name it, or click Detect to find them automatically.";

// Word-wraps kEmptySections to `width` px in the label's own font (wxStaticText::Wrap left this font's text on one
// line) and sizes the label to its lines, with no width of its own (it must never widen the column).
void WrapHint(wxStaticText* t, int width)
{
    wxClientDC dc(t);
    dc.SetFont(t->GetFont());
    wxString out, line;
    wxStringTokenizer words(kEmptySections, " ");
    int lines = 1;
    while (words.HasMoreTokens()) {
        const wxString w = words.GetNextToken();
        const wxString tryLine = line.empty() ? w : line + " " + w;
        if (!line.empty() && dc.GetTextExtent(tryLine).x > width) {
            out += line + "\n";
            line = w;
            ++lines;
        } else line = tryLine;
    }
    out += line;
    if (t->GetLabel() != out) t->SetLabel(out);
    t->SetMinSize(wxSize(width / 4, lines * dc.GetCharHeight()));
}
} // namespace

// ---------------------------------------------------------------------------
// SectionList: dark owner-drawn list of the song's sections. Each row shows
// the section's exact start and end as small "pill" fields: click one to type
// a new value (any unit, see LoopRange.h), Up/Down nudge it, Tab jumps from
// start to end, Enter applies, Esc cancels.
// ---------------------------------------------------------------------------
class SectionList : public wxVListBox {
public:
    SectionList(wxWindow* parent, LoopControls* loop, LoopRangePanel* range)
        : wxVListBox(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE | wxWANTS_CHARS), m_loop(loop), m_range(range)
    {
        SetBackgroundColour(ui::C(ui::pal::bg1));
        SetFont(ui::Font(ui::Type::Body));
        SetMinSize(FromDIP(wxSize(250, 120)));
        Bind(wxEVT_LISTBOX_DCLICK, [this](wxCommandEvent& e) { m_loop->loopSection(e.GetSelection()); });
        Bind(wxEVT_LISTBOX, [this](wxCommandEvent& e) {
            // Single click selects and loops the section (one click to practice it).
            if (e.GetSelection() >= 0 && e.GetSelection() != m_loop->activeSection()) m_loop->loopSection(e.GetSelection());
        });
        // Clicks on a start/end pill open the numeric editor instead of looping the row.
        auto pillClick = [this](wxMouseEvent& e) {
            int row = -1;
            RangeEdge edge;
            if (pillAt(e.GetPosition(), row, edge)) { beginTimeEdit(row, edge); return; }
            e.Skip();
        };
        Bind(wxEVT_LEFT_DOWN, pillClick);
        Bind(wxEVT_LEFT_DCLICK, pillClick);
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            int row = -1;
            RangeEdge edge;
            const bool on = pillAt(e.GetPosition(), row, edge);
            SetCursor(on ? wxCursor(wxCURSOR_IBEAM) : wxNullCursor);
            e.Skip();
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
            if (act >= 0 && !m_tedit) ScrollToRow(size_t(std::max(0, act - 2)));
        }
        if (m_tedit && !m_teditDirty) placeTimeEditor(false);
        RefreshAll();
    }

    void beginRename(int n)
    {
        if (n < 0 || n >= int(m_loop->sections().size())) return;
        endRename(false);
        endTimeEdit(false);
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

    // ---- numeric start/end editing ------------------------------------------------
    void beginTimeEdit(int n, RangeEdge edge)
    {
        if (n < 0 || n >= int(m_loop->sections().size())) return;
        endRename(false);
        if (m_tedit) endTimeEdit(true);
        m_tIndex = n;
        ++m_tGen;
        m_tEdge = edge;
        ScrollToRow(size_t(std::max(0, n - 1)));
        m_tedit = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize,
                                 wxTE_PROCESS_ENTER | wxTE_PROCESS_TAB | wxBORDER_SIMPLE);
        m_tedit->SetFont(ui::Font(ui::Type::Small));
        m_tedit->SetBackgroundColour(ui::C(ui::pal::bg3));
        m_tedit->SetForegroundColour(ui::C(ui::pal::loop));
        m_tedit->SetToolTip("Type a time (1:04.700), bars (b33.2) or samples (2853270smp). "
                            "Enter applies, Up/Down nudge, Tab: start/end, Esc cancels.");
        placeTimeEditor(true);
        m_tedit->SetFocus();
        m_tedit->SelectAll();
        m_tedit->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { m_teditDirty = true; });
        m_tedit->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) {
            if (commitTimeEdit()) CallAfter([this, g = m_tGen] { if (m_tedit && m_tGen == g) endTimeEdit(false); });
        });
        m_tedit->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) {
            e.Skip();
            CallAfter([this, g = m_tGen] { if (m_tedit && m_tGen == g && !m_tedit->HasFocus()) endTimeEdit(true); });
        });
        m_tedit->Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& e) {
            const int k = e.GetKeyCode();
            if (k == WXK_ESCAPE) { CallAfter([this, g = m_tGen] { if (m_tedit && m_tGen == g) endTimeEdit(false); }); return; }
            if (k == WXK_TAB) {
                if (!commitTimeEdit()) return;
                const RangeEdge next = m_tEdge == RangeEdge::Start ? RangeEdge::End : RangeEdge::Start;
                const int idx = m_tIndex;
                CallAfter([this, idx, next, g = m_tGen] { if (!m_tedit || m_tGen != g) return; endTimeEdit(false); beginTimeEdit(idx, next); });
                return;
            }
            if (k == WXK_UP || k == WXK_DOWN || k == WXK_PAGEUP || k == WXK_PAGEDOWN) {
                if (m_teditDirty && !commitTimeEdit()) return;
                const int dir = (k == WXK_UP || k == WXK_PAGEUP) ? 1 : -1;
                const bool bar = e.ShiftDown() || k == WXK_PAGEUP || k == WXK_PAGEDOWN;
                const auto step = bar ? LoopControls::NudgeStep::Bar : e.AltDown() ? LoopControls::NudgeStep::Sample : m_loop->nudgeStep();
                m_loop->nudge(m_tIndex, m_tEdge, dir, step);
                m_tIndex = m_loop->lastEditedSection();
                placeTimeEditor(true);
                m_tedit->SelectAll();
                return;
            }
            e.Skip();
        });
    }

    // Automation: open the editor, type, press Enter (the same handlers a user hits).
    bool typeInto(int n, RangeEdge edge, const wxString& text, std::string* error)
    {
        beginTimeEdit(n, edge);
        if (!m_tedit) { if (error) *error = "no such section"; return false; }
        m_tedit->SetValue(text);
        wxCommandEvent ev(wxEVT_TEXT_ENTER, m_tedit->GetId());
        ev.SetEventObject(m_tedit);
        m_tedit->GetEventHandler()->ProcessEvent(ev);
        if (error) *error = m_tLastError;
        if (m_tLastOk) endTimeEdit(false);
        return m_tLastOk;
    }
    void showTyping(int n, RangeEdge edge, const wxString& text)
    {
        beginTimeEdit(n, edge);
        if (!m_tedit) return;
        m_tedit->ChangeValue(text);
        m_teditDirty = true;
        m_tedit->SetInsertionPointEnd();
    }

private:
    // Start/end pill rectangles of row n (client coordinates).
    void pillRects(const wxRect& r, size_t n, wxRect& ra, wxRect& rb) const
    {
        const auto& s = m_loop->sections()[n];
        const wxFont f = ui::Font(ui::Type::Small);
        int wa = 0, wb = 0, h = 0, wArrow = 0;
        GetTextExtent(wxString(FormatTime(s.a)), &wa, &h, nullptr, nullptr, &f);
        GetTextExtent(wxString(FormatTime(s.b)), &wb, &h, nullptr, nullptr, &f);
        GetTextExtent(wxString::FromUTF8("\xE2\x86\x92"), &wArrow, &h, nullptr, nullptr, &f);
        // One line per section: the pills sit at the right end of the row, vertically centered.
        const int padX = FromDIP(5), padY = FromDIP(2);
        const int ph = h + 2 * padY, y = r.y + (r.height - ph) / 2;
        rb = wxRect(r.GetRight() - FromDIP(10) - (wb + 2 * padX), y, wb + 2 * padX, ph);
        ra = wxRect(rb.x - FromDIP(6) - wArrow - FromDIP(6) - (wa + 2 * padX), y, wa + 2 * padX, ph);
    }

    bool pillAt(const wxPoint& p, int& row, RangeEdge& edge) const
    {
        const int n = VirtualHitTest(p.y);
        if (n == wxNOT_FOUND || n >= int(m_loop->sections().size())) return false;
        wxRect ra, rb;
        pillRects(GetItemRect(size_t(n)), size_t(n), ra, rb);
        if (ra.Contains(p)) { row = n; edge = RangeEdge::Start; return true; }
        if (rb.Contains(p)) { row = n; edge = RangeEdge::End; return true; }
        return false;
    }

    void placeTimeEditor(bool setText)
    {
        if (!m_tedit) return;
        if (m_tIndex < 0 || m_tIndex >= int(m_loop->sections().size())) { endTimeEdit(false); return; }
        wxRect ra, rb;
        pillRects(GetItemRect(size_t(m_tIndex)), size_t(m_tIndex), ra, rb);
        wxRect r = m_tEdge == RangeEdge::Start ? ra : rb;
        r.Inflate(FromDIP(2), FromDIP(2));
        r.width = std::max(r.width, FromDIP(92));
        r.x = std::min(r.x, GetClientSize().x - r.width - FromDIP(2));
        m_tedit->SetSize(r);
        if (setText) {
            const auto& s = m_loop->sections()[size_t(m_tIndex)];
            m_tedit->ChangeValue(wxString(FormatTime(m_tEdge == RangeEdge::Start ? s.a : s.b)));
            m_teditDirty = false;
            m_tedit->SetForegroundColour(ui::C(ui::pal::loop));
        }
    }

    bool commitTimeEdit()
    {
        if (!m_tedit) return false;
        std::string err;
        const bool ok = m_loop->typeRange(m_tIndex, m_tEdge, RangeUnit::Time, m_tedit->GetValue().utf8_string(), &err);
        m_tLastOk = ok;
        m_tLastError = err;
        if (ok) {
            m_tIndex = m_loop->lastEditedSection();
            m_teditDirty = false;
            // Neighbors trimmed / edge clamped: say so, the strip and this list changed together.
            m_range->showStatus(wxString::FromUTF8(m_loop->lastEditNote()), false);
            RefreshAll();
            placeTimeEditor(true);
        } else {
            m_tedit->SetForegroundColour(ui::C(ui::pal::danger));
            m_tedit->Refresh();
            m_range->showStatus(wxString::FromUTF8("Section: " + err), true);
        }
        return ok;
    }

    void endTimeEdit(bool commit)
    {
        if (!m_tedit) return;
        if (commit && m_teditDirty) commitTimeEdit();
        wxTextCtrl* ed = m_tedit;
        m_tedit = nullptr;
        m_teditDirty = false;
        ed->Destroy();
        RefreshAll();
    }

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

    wxCoord OnMeasureItem(size_t) const override { return FromDIP(34); }

    void OnDrawBackground(wxDC& dc, const wxRect& r, size_t n) const override
    {
        const bool sel = IsSelected(n);
        const bool active = int(n) == m_loop->activeSection();
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(ui::C(ui::pal::bg1)));
        dc.DrawRectangle(r);
        if (sel || active) {
            const bool looping = active && m_loop->enabled();
            const wxColour tint = looping ? ui::C(ui::pal::loop) : ui::C(ui::pal::text3);
            dc.SetBrush(wxBrush(ui::Mix(ui::C(ui::pal::bg1), tint, looping ? 0.13 : 0.18)));
            dc.DrawRoundedRectangle(wxRect(r.x + FromDIP(2), r.y + FromDIP(2), r.width - FromDIP(4), r.height - FromDIP(4)),
                                    FromDIP(7));
        }
    }

    void OnDrawItem(wxDC& dc, const wxRect& r, size_t n) const override
    {
        const auto& secs = m_loop->sections();
        if (n >= secs.size()) return;
        const Section& s = secs[n];
        const bool active = int(n) == m_loop->activeSection();
        const bool looping = active && m_loop->enabled();
        const wxColour c = SectionColor(s.name);
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.SetBrush(wxBrush(c));
        dc.DrawRoundedRectangle(r.x + FromDIP(10), r.y + FromDIP(8), FromDIP(4), r.height - FromDIP(16), FromDIP(2));

        // One line: unique label ("B1", "B2", "Verse 2": two different sections never read the same),
        // its bar count, then the editable start -> end pills at the right. The looping row is tinted
        // amber (OnDrawBackground), so no "looping" word is needed.
        const int x = r.x + FromDIP(22);
        wxRect ra, rb;
        pillRects(r, n, ra, rb);
        const wxString ell = wxString::FromUTF8("\xE2\x80\xA6");
        wxString title = wxString::FromUTF8(m_loop->sectionLabel(int(n)));
        wxString bars = wxString::FromUTF8(m_loop->barsText(s.a, s.b));
        if (bars.empty()) bars = wxString::Format("%.1f s", FramesToSeconds(s.b - s.a));
        const wxFont fTitle = ui::Font(ui::Type::BodyStrong), fBars = ui::Font(ui::Type::Small);
        dc.SetFont(fBars);
        const wxSize bsz = dc.GetTextExtent(bars);
        const int gapTB = FromDIP(8), room = ra.x - FromDIP(10) - x;
        dc.SetFont(fTitle);
        const int titleRoom = std::max(FromDIP(16), room - bsz.x - gapTB);
        if (dc.GetTextExtent(title).x > titleRoom) {
            while (title.length() > 1 && dc.GetTextExtent(title + ell).x > titleRoom) title.RemoveLast();
            title += ell;
        }
        const wxSize tsz = dc.GetTextExtent(title);
        dc.SetTextForeground(ui::C(ui::pal::text));
        dc.DrawText(title, x, r.y + (r.height - tsz.y) / 2);
        if (tsz.x + gapTB + bsz.x <= room) {
            dc.SetFont(fBars);
            dc.SetTextForeground(looping ? ui::C(ui::pal::loop) : ui::C(ui::pal::text3));
            dc.DrawText(bars, x + tsz.x + gapTB, r.y + (r.height - bsz.y) / 2 + FromDIP(1));
        }
        dc.SetFont(fBars);
        const bool editing = m_tedit && m_tIndex == int(n);
        auto pill = [&](const wxRect& pr, int64_t f, bool hide) {
            if (hide) return;
            dc.SetPen(wxPen(ui::C(ui::pal::line)));
            dc.SetBrush(wxBrush(ui::C(ui::pal::bg2)));
            dc.DrawRoundedRectangle(pr, FromDIP(4));
            dc.SetTextForeground(looping ? ui::C(ui::pal::loop) : ui::C(ui::pal::text2));
            dc.DrawText(wxString(FormatTime(f)), pr.x + FromDIP(5), pr.y + FromDIP(2));
        };
        pill(ra, s.a, editing && m_tEdge == RangeEdge::Start);
        dc.SetTextForeground(ui::C(ui::pal::text3));
        dc.DrawText(wxString::FromUTF8("\xE2\x86\x92"), ra.GetRight() + FromDIP(6), ra.y + FromDIP(2));
        pill(rb, s.b, editing && m_tEdge == RangeEdge::End);

        // playhead marker
        const int64_t ph = m_loop->playhead();
        if (ph >= s.a && ph < s.b) {
            const int w = r.width - FromDIP(34);
            const int px = x + int(double(ph - s.a) / double(s.b - s.a) * w);
            dc.SetPen(wxPen(ui::C(ui::pal::playhead), FromDIP(2)));
            dc.DrawLine(x, r.GetBottom() - FromDIP(3), px, r.GetBottom() - FromDIP(3));
        }
    }

    LoopControls* m_loop;
    LoopRangePanel* m_range;
    wxTextCtrl* m_edit = nullptr;
    int m_editIndex = -1;
    wxTextCtrl* m_tedit = nullptr;
    int m_tIndex = -1;
    RangeEdge m_tEdge = RangeEdge::Start;
    bool m_teditDirty = false;
    unsigned m_tGen = 0;   // editor generation (deferred callbacks only act on their own editor)
    bool m_tLastOk = false;
    std::string m_tLastError;
};

// ---------------------------------------------------------------------------

LoopSidePanel::LoopSidePanel(wxWindow* parent, LoopControls* loop) : wxPanel(parent), m_loop(loop)
{
    SetBackgroundColour(ui::C(ui::pal::bg1));
    SetFont(ui::Font(ui::Type::Body));
    const int pad = FromDIP(14);
    const int gap = FromDIP(6);
    auto* s = new wxBoxSizer(wxVERTICAL);
    auto separator = [this, s] {
        auto* sep = new wxWindow(this, wxID_ANY, wxDefaultPosition, wxSize(-1, 1));
        sep->SetBackgroundColour(ui::C(ui::pal::line));
        s->Add(sep, 0, wxEXPAND | wxTOP | wxBOTTOM, FromDIP(10));
    };

    // Exact loop range
    m_range = new LoopRangePanel(this, loop);
    s->Add(m_range, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
    separator();

    // Sections header
    auto* head = new wxBoxSizer(wxHORIZONTAL);
    head->Add(new ui::Caption(this, "SECTIONS", ui::pal::text2), 0, wxALIGN_CENTER_VERTICAL);
    m_count = new wxStaticText(this, wxID_ANY, "");
    m_count->SetFont(ui::Font(ui::Type::Small));
    m_count->SetForegroundColour(ui::C(ui::pal::text3));
    head->Add(m_count, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    head->AddStretchSpacer();
    // SECTIONS n ........ [Remove] [Clear all] [Detect]: Remove = the selected section (also Del in the list),
    // Clear all asks first. Both show while the song has sections.
    m_removeSec = new ui::Button(this, wxID_ANY, "Remove", ui::Icon::Trash, ui::Button::Kind::Ghost);
    m_removeSec->setHeight(FromDIP(28));
    m_removeSec->setIconSize(FromDIP(14));
    m_removeSec->SetToolTip("Remove the selected section (Del). Click a section in the list to select it.");
    head->Add(m_removeSec, 0, wxALIGN_CENTER_VERTICAL);
    m_clearSecs = new ui::Button(this, wxID_ANY, "Clear all", ui::Icon::None, ui::Button::Kind::Ghost);
    m_clearSecs->setHeight(FromDIP(28));
    m_clearSecs->SetToolTip("Remove every section of this song, yours and detected ones (asks first; your loop stays)");
    head->Add(m_clearSecs, 0, wxALIGN_CENTER_VERTICAL);
    m_removeSec->Hide();
    m_clearSecs->Hide();
    auto* detect = new ui::Button(this, wxID_ANY, "Detect", ui::Icon::Wand, ui::Button::Kind::Ghost);
    detect->setHeight(FromDIP(28));
    detect->setIconSize(FromDIP(14));
    detect->SetToolTip("Find the song's sections automatically (sections you saved or edited stay as they are)");
    head->Add(detect, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(head, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    s->AddSpacer(FromDIP(2));
    // Sections are never detected unasked: with none yet, say how to make one.
    m_empty = new wxStaticText(this, wxID_ANY, kEmptySections);   // rewrapped to the column's width in layoutFit
    m_empty->SetFont(ui::Font(ui::Type::Small));
    WrapHint(m_empty, FromDIP(280));
    m_empty->SetForegroundColour(ui::C(ui::pal::text3));
    s->Add(m_empty, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
    m_removeSec->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        const int i = m_loop->activeSection();
        if (i >= 0) m_loop->removeSection(i);
    });
    m_clearSecs->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_loop->clearSectionsAsk(this); });

    m_list = new SectionList(this, loop, m_range);
    s->Add(m_list, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(6));

    // Trainer
    separator();
    auto* box = new wxBoxSizer(wxVERTICAL);
    wxWindow* bp = this;
    auto* th = new wxBoxSizer(wxHORIZONTAL);
    th->Add(new ui::Caption(this, "PRACTICE TRAINER", ui::pal::text2), 0, wxALIGN_CENTER_VERTICAL);
    m_trainerSummary = new ui::Caption(this, "", ui::pal::text3, ui::Type::Small);
    th->Add(m_trainerSummary, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    m_trainerToggle = new ui::Button(this, wxID_ANY, "", ui::Icon::ChevronDown, ui::Button::Kind::Ghost);
    m_trainerToggle->setHeight(FromDIP(24));
    m_trainerToggle->setIconSize(FromDIP(14));
    m_trainerToggle->SetToolTip("Show or hide the trainer settings");
    th->Add(m_trainerToggle, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(th, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    m_trainerBody = box;
    box->AddSpacer(FromDIP(6));
    auto* r1 = new wxBoxSizer(wxHORIZONTAL);
    m_countIn = new ui::Switch(bp, wxID_ANY, "Count-in");
    m_countIn->SetToolTip("Count-in at the song tempo and your practice speed (C). The same setting as the metronome button on the transport.");
    r1->Add(m_countIn, 0, wxALIGN_CENTER_VERTICAL);
    m_countLen = new wxChoice(bp, wxID_ANY);
    // Every length the transport offers: 1 bar, 2 bars, 1..8 beats (index = CountInLenIndex).
    m_countLen->Append("1 bar");
    m_countLen->Append("2 bars");
    for (int n = 1; n <= 8; ++n) m_countLen->Append(wxString::Format("%d beat%s", n, n == 1 ? "" : "s"));
    m_countLen->SetSelection(0);
    r1->Add(m_countLen, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    r1->AddStretchSpacer();
    m_countEvery = new ui::Switch(bp, wxID_ANY, "every pass");
    r1->Add(m_countEvery, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, gap);
    box->Add(r1, 0, wxEXPAND | wxBOTTOM, FromDIP(6));

    auto spin = [&](int lo, int hi, int v) {
        return new wxSpinCtrl(bp, wxID_ANY, wxString::Format("%d", v), wxDefaultPosition, FromDIP(wxSize(54, -1)),
                              wxSP_ARROW_KEYS, lo, hi, v);
    };
    auto text = [&](const wxString& t) {
        auto* st = new wxStaticText(bp, wxID_ANY, t);
        st->SetForegroundColour(ui::C(ui::pal::text2));
        return st;
    };
    auto* r2 = new wxBoxSizer(wxHORIZONTAL);
    m_speedUp = new ui::Switch(bp, wxID_ANY, "Speed up from");
    m_speedUp->SetToolTip("Start slow and speed up automatically as you nail the loop (T)");
    r2->Add(m_speedUp, 0, wxALIGN_CENTER_VERTICAL);
    m_from = spin(int(kMinSpeed * 100), int(kMaxSpeed * 100), 70);
    r2->Add(m_from, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    r2->Add(text("% to"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    m_to = spin(int(kMinSpeed * 100), int(kMaxSpeed * 100), 100);
    r2->Add(m_to, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    r2->Add(text("%"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(3));
    box->Add(r2, 0, wxBOTTOM, FromDIP(6));

    auto* r3 = new wxBoxSizer(wxHORIZONTAL);
    r3->Add(text("by +"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(38));
    m_step = spin(1, 50, 5);
    r3->Add(m_step, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    r3->Add(text("% every"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    m_every = spin(1, 99, 2);
    r3->Add(m_every, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    r3->Add(text("passes"), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(4));
    box->Add(r3, 0, wxBOTTOM, FromDIP(6));

    m_status = new wxStaticText(bp, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
    m_status->SetForegroundColour(ui::C(ui::pal::accent));
    m_trainerStatusRow = new wxBoxSizer(wxVERTICAL);
    m_trainerStatusRow->Add(m_status, 0, wxEXPAND);
    s->Add(box, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    s->Add(m_trainerStatusRow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad / 3);
    m_sizer = s;

    // Tempo
    separator();
    auto* tr = new wxBoxSizer(wxHORIZONTAL);
    m_tempo = new wxStaticText(this, wxID_ANY, "Tempo: detecting...");
    m_tempo->SetForegroundColour(ui::C(ui::pal::text2));
    tr->Add(m_tempo, 1, wxALIGN_CENTER_VERTICAL);
    m_meter = new wxChoice(this, wxID_ANY);
    for (int n = 2; n <= 7; ++n) m_meter->Append(wxString::Format("%d/4", n));
    m_meter->SetSelection(2);
    m_meter->SetToolTip("Time signature: beats per bar for the bar grid and the count-in");
    tr->Add(m_meter, 0, wxALIGN_CENTER_VERTICAL);
    s->Add(tr, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
    m_tempo->SetToolTip(wxString::FromUTF8("Press ? for every keyboard shortcut.\n"
                                           "L loop \xC2\xB7 [ ] set start/end at playhead \xC2\xB7 B bar \xC2\xB7 Shift+B section \xC2\xB7 M save\n"
                                           "Ctrl+arrows nudge \xC2\xB7 PgUp/PgDn move loop \xC2\xB7 1-9 loop section \xC2\xB7 C count-in \xC2\xB7 T speed-up"));

    SetSizer(s);
    SetMinSize(wxSize(FromDIP(360), -1));

    detect->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { m_loop->detectSections(); });
    m_meter->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) {
        if (m_updating || !m_loop->analysisReady()) return;
        const int n = m_meter->GetSelection() + 2;
        // Picking what was detected goes back to "detected" (follows a re-analysis).
        m_loop->setBeatsPerBar(n == m_loop->analysis().detectedBeatsPerBar ? 0 : n);
    });
    // Count-in controls edit the app-wide count-in setting directly (exact length, never
    // re-derived from a beat count); the other trainer controls go through pushTrainer,
    // which leaves the count-in untouched.
    m_countIn->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { pushCountIn(false); });
    m_countLen->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { pushCountIn(true); });
    m_countEvery->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { pushCountIn(false); });
    m_speedUp->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { pushTrainer(); });
    for (wxSpinCtrl* c : {m_from, m_to, m_step, m_every}) c->Bind(wxEVT_SPINCTRL, [this](wxSpinEvent&) { pushTrainer(); });

    m_trainerToggle->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        m_trainerOpen = !m_trainerOpen;
        m_trainerUserSet = true;
        applyTrainerOpen();
    });
    Bind(wxEVT_SIZE, [this](wxSizeEvent&) { layoutFit(); });
    loop->onRenameRequest = [this](int i) { m_list->beginRename(i); };
    loop->addListener([this] { refresh(); });
}

bool LoopSidePanel::typeSection(int i, RangeEdge e, const wxString& text, std::string* error)
{
    return m_list->typeInto(i, e, text, error);
}

void LoopSidePanel::showSectionTyping(int i, RangeEdge e, const wxString& text) { m_list->showTyping(i, e, text); }

void LoopSidePanel::applyTrainerOpen()
{
    if (!m_sizer || m_sizer->IsShown(m_trainerBody) == m_trainerOpen) return;
    m_sizer->Show(m_trainerBody, m_trainerOpen, true);
    layoutFit();
}

wxWindow* LoopSidePanel::removeSectionButton() const { return m_removeSec; }
wxWindow* LoopSidePanel::clearSectionsButton() const { return m_clearSecs; }

void LoopSidePanel::layoutFit()
{
    // Short windows (1280x720): drop the Samples row, then the Nudge row, then the key hint, from the LOOP RANGE card
    // before the Sections list would show fewer than three rows; and never show a half row.
    const int row = FromDIP(34);
    // The empty-sections hint wraps to the panel's width, never wider than the column's other content
    // (FromDIP(280)), so the hint can not widen the column itself.
    if (m_empty && GetClientSize().x > FromDIP(60)) WrapHint(m_empty, std::min(GetClientSize().x - 2 * FromDIP(14), FromDIP(280)));
    for (int level = 0; level <= 3; ++level) {
        m_range->setCompact(level);
        Layout();
        if (m_list->GetSize().y >= 3 * row) break;
    }
    const wxSize ls = m_list->GetSize();
    if (ls.y > row) m_list->SetSize(ls.x, ls.y - ls.y % row);
}

namespace {
// Count-in length <-> trainer dropdown index: 0 = 1 bar, 1 = 2 bars, 1 + n = n beats (1..8).
int CountInLenIndex(const CountInSettings& s)
{
    if (s.bars == 1) return 0;
    if (s.bars == 2) return 1;
    return 1 + std::clamp(s.beats, 1, 8);
}
void ApplyCountInLenIndex(int i, CountInSettings& s)
{
    if (i <= 0) s.bars = 1;
    else if (i == 1) s.bars = 2;
    else { s.bars = 0; s.beats = std::clamp(i - 1, 1, 8); }
}
} // namespace

void LoopSidePanel::pushCountIn(bool lengthChanged)
{
    if (m_updating) return;
    CountInSettings ci = CountIn::Get().settings();
    if (lengthChanged) {
        ApplyCountInLenIndex(m_countLen->GetSelection(), ci);
        ci.enabled = true;                       // picking a length turns the count-in on
    } else {
        ci.enabled = m_countIn->GetValue();
    }
    ci.everyPass = m_countEvery->GetValue();
    CountIn::Get().setSettings(ci);             // listeners refresh the trainer and the transport
}

wxString LoopSidePanel::countInLengthShown()
{
    refresh();
    return m_countLen->GetStringSelection();
}

void LoopSidePanel::clickTrainerSwitch(int which)
{
    refresh();
    ui::Switch* sw = which == 0 ? m_countIn : which == 1 ? m_countEvery : m_speedUp;
    sw->SetValue(!sw->GetValue());
    wxCommandEvent ev(wxEVT_CHECKBOX, sw->GetId());
    ev.SetEventObject(sw);
    ev.SetInt(sw->GetValue() ? 1 : 0);
    sw->GetEventHandler()->ProcessEvent(ev);
}

void LoopSidePanel::chooseCountInLength(int index)
{
    refresh();
    m_countLen->SetSelection(index);
    wxCommandEvent ev(wxEVT_CHOICE, m_countLen->GetId());
    ev.SetEventObject(m_countLen);
    ev.SetInt(index);
    m_countLen->GetEventHandler()->ProcessEvent(ev);
}

void LoopSidePanel::pushTrainer()
{
    if (m_updating) return;
    TrainerSettings t = m_loop->trainer();       // count-in fields stay as the app-wide setting has them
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
    if (m_empty->IsShown() != (n == 0)) {
        m_empty->Show(n == 0);
        m_removeSec->Show(n > 0);
        m_clearSecs->Show(n > 0);
        Layout();
        layoutFit();
    }
    m_removeSec->Enable(m_loop->activeSection() >= 0);
    const TrainerSettings t = m_loop->trainer();
    const int bpb = m_loop->analysisReady() ? m_loop->analysis().beatsPerBar : 4;
    m_countIn->SetValue(t.countInBeats > 0);
    {
        const CountInSettings& ci = CountIn::Get().settings();
        const int idx = CountInLenIndex(ci);
        if (m_countLen->GetSelection() != idx) m_countLen->SetSelection(idx);
    }
    m_countEvery->SetValue(t.countInEveryPass);
    m_speedUp->SetValue(t.speedUp);
    if (m_from->GetValue() != t.speedStart) m_from->SetValue(t.speedStart);
    if (m_to->GetValue() != t.speedTarget) m_to->SetValue(t.speedTarget);
    if (m_step->GetValue() != t.speedStep) m_step->SetValue(t.speedStep);
    if (m_every->GetValue() != t.speedEvery) m_every->SetValue(t.speedEvery);
    {
        const bool active = t.countInBeats > 0 || t.speedUp;
        wxString sum;
        if (t.countInBeats > 0) sum += "count-in " + wxString::FromUTF8(CountIn::Get().settings().lengthLabel());
        if (t.speedUp) sum += (sum.empty() ? wxString() : wxString::FromUTF8(" · ")) + wxString::Format(wxString::FromUTF8("%d→%d%%"), t.speedStart, t.speedTarget);
        if (!active) sum = "off";
        if (m_trainerSummary->GetLabel() != sum) m_trainerSummary->SetLabel(sum);
        // Opens by itself only for the speed-up: the count-in has its own button on the transport, and the
        // summary on the collapsed header already says "count-in 1 bar" (keeps room for the Sections list).
        if (!m_trainerUserSet && m_trainerOpen != t.speedUp) { m_trainerOpen = t.speedUp; applyTrainerOpen(); }
    }
    if (m_meter->GetSelection() != bpb - 2) m_meter->SetSelection(std::clamp(bpb - 2, 0, 5));
    m_meter->Enable(m_loop->analysisReady() && m_loop->analysis().bpm > 0);
    if (m_loop->analysisReady()) {
        const int det = m_loop->analysis().detectedBeatsPerBar;
        m_meter->SetToolTip(wxString::Format("Time signature: beats per bar for the bar grid and the count-in. Detected: %d/4%s", det,
                                             bpb != det ? wxString(" (changed by you)") : wxString()));
    }
    if (m_loop->analysisReady() && m_loop->analysis().bpm > 0)
        m_tempo->SetLabel(wxString::Format(wxString::FromUTF8("%.1f BPM  \xC2\xB7  %zu bars"),
                                           m_loop->analysis().bpm, m_loop->bars().size()));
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
        if (CountIn::Get().generator()->currentBeat() >= 0 && AppContext::Get().engine().isPlaying()) st += wxString::FromUTF8("  \xC2\xB7  counting in");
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
        st = "Turn the loop on to start practicing";
    }
    if (m_status->GetLabel() != st) m_status->SetLabel(st);
    m_list->RefreshAll();
}

} // namespace rm
