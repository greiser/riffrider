#include "stems/StemExportDialog.h"

#include "app/AppContext.h"
#include "app/Log.h"
#include "loop/LoopControls.h"
#include "stems/StemMixerView.h"
#include "stems/StemsPanel.h"
#include "ui/Widgets.h"

#include <wx/dcbuffer.h>
#include <wx/dirdlg.h>
#include <wx/display.h>
#include <wx/filename.h>
#include <wx/graphics.h>
#include <wx/sizer.h>
#include <wx/stdpaths.h>
#include <wx/textctrl.h>
#include <wx/utils.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace rm {
namespace {

const wxColour kBg = ui::C(ui::pal::bg1);
const wxColour kCard = ui::C(ui::pal::bg2);

ui::Icon StemIcon(const std::string& stem)
{
    if (stem == "vocals") return ui::Icon::Mic;
    if (stem == "drums") return ui::Icon::Drum;
    if (stem == "bass" || stem == "guitar") return ui::Icon::Guitar;
    if (stem == "piano") return ui::Icon::Piano;
    return ui::Icon::Sparkle;
}

wxString Clock(int64_t frames, int sr, bool ms)
{
    const double s = double(frames) / sr;
    const int m = int(s / 60);
    if (!ms) { const int t = int(s + 0.5); return wxString::Format("%d:%02d", t / 60, t % 60); }
    return ms ? wxString::Format("%d:%06.3f", m, s - 60.0 * m) : wxString::Format("%d:%02d", m, int(s - 60.0 * m + 0.5) % 60);
}

wxString SpeedText(double speed, double pitch)
{
    wxString t = wxString::Format("%g%%", std::round(speed * 1000.0) / 10.0);
    if (std::fabs(pitch) > 1e-9) {
        const int c = int(std::lround(pitch * 100));
        t += c % 100 == 0 ? wxString::Format(", %+d semitone%s", c / 100, std::abs(c) == 100 ? "" : "s")
                          : wxString::Format(", %+d cents", c);
    }
    return t;
}

wxString Bytes(double b)
{
    if (b >= 1e9) return wxString::Format("%.1f GB", b / 1e9);
    if (b >= 1e6) return wxString::Format("%.0f MB", b / 1e6);
    return wxString::Format("%.0f KB", std::max(1.0, b / 1e3));
}

// Session memory: the dialog reopens with the last choices.
struct Last {
    bool set = false;
    std::vector<std::string> stems;
    bool combined = false, applyMix = false, loop = false, applySpeed = false;
    ExportFormat format = ExportFormat::Wav24;
    std::string outDir;
} g_last;

wxString DefaultFolder()
{
    wxFileName d(wxStandardPaths::Get().GetDocumentsDir(), "");
    d.AppendDir("RiffMaster exports");
    return d.GetPath();
}

} // namespace

// ---------------------------------------------------------------------------------------------
// Stem check boxes: two columns of rows (check box, stem tile, name, mixer state).

class StemExportDialog::StemPicker : public wxWindow {
public:
    StemPicker(wxWindow* parent, StemExportDialog& dlg) : wxWindow(parent, wxID_ANY), m_dlg(dlg)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
        Bind(wxEVT_LEFT_DOWN, [this](wxMouseEvent& e) {
            const int i = hit(e.GetPosition());
            if (i < 0) return;
            m_dlg.m_sel[size_t(i)] = !m_dlg.m_sel[size_t(i)];
            Refresh();
            m_dlg.refresh();
        });
        Bind(wxEVT_MOTION, [this](wxMouseEvent& e) {
            const int i = hit(e.GetPosition());
            if (i != m_hover) { m_hover = i; Refresh(); }
        });
        Bind(wxEVT_LEAVE_WINDOW, [this](wxMouseEvent&) { m_hover = -1; Refresh(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
        SetCursor(wxCursor(wxCURSOR_HAND));
    }
    int rows() const { return (int(m_dlg.m_snap.names.size()) + 1) / 2; }
    wxSize DoGetBestClientSize() const override
    {
        return wxSize(FromDIP(560), rows() * FromDIP(46) - FromDIP(6));
    }
    wxRect cell(int i) const
    {
        const int gap = FromDIP(8), h = FromDIP(40);
        const int w = (GetClientSize().x - gap) / 2;
        return wxRect((i % 2) * (w + gap), (i / 2) * (h + FromDIP(6)), w, h);
    }

private:
    int hit(wxPoint p) const
    {
        for (int i = 0; i < int(m_dlg.m_snap.names.size()); ++i) if (cell(i).Contains(p)) return i;
        return -1;
    }
    void paint()
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(kBg));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const auto& s = m_dlg.m_snap;
        for (int i = 0; i < int(s.names.size()); ++i) {
            const wxRect r = cell(i);
            const bool on = m_dlg.m_sel[size_t(i)];
            const wxColour c = StemMixerView::StemColor(s.names[size_t(i)]);
            ui::FillRoundRect(gc.get(), r, FromDIP(8), on ? ui::Mix(kCard, c, 0.10) : (m_hover == i ? ui::C(ui::pal::bg3) : kCard),
                              on ? ui::Mix(kCard, c, 0.55) : ui::C(ui::pal::line), 1.0);
            // check box
            const int cb = FromDIP(18);
            const wxRect box(r.x + FromDIP(12), r.y + (r.height - cb) / 2, cb, cb);
            if (on) {
                ui::FillRoundRect(gc.get(), box, FromDIP(4), c);
                ui::DrawIcon(gc.get(), ui::Icon::Check, box.x + FromDIP(2), box.y + FromDIP(2), cb - FromDIP(4), ui::C(ui::pal::bg0));
            } else {
                ui::FillRoundRect(gc.get(), box, FromDIP(4), ui::C(ui::pal::bg1), ui::C(ui::pal::lineStrong), 1.5);
            }
            // stem tile
            const int ts = FromDIP(26);
            const wxRect tile(box.GetRight() + FromDIP(12), r.y + (r.height - ts) / 2, ts, ts);
            ui::FillRoundRect(gc.get(), tile, ts * 0.28, ui::Mix(ui::C(ui::pal::bg1), c, on ? 0.24 : 0.10));
            const double is = ts * 0.6;
            ui::DrawIcon(gc.get(), StemIcon(s.names[size_t(i)]), tile.x + (ts - is) / 2, tile.y + (ts - is) / 2, is,
                         on ? c : ui::C(ui::pal::text3));
            gc->SetFont(ui::Font(ui::Type::BodyStrong), on ? ui::C(ui::pal::text) : ui::C(ui::pal::text2));
            const wxString name = StemMixerView::DisplayName(s.names[size_t(i)], s.names.size());
            double tw, th;
            gc->GetTextExtent(name, &tw, &th);
            gc->DrawText(name, tile.GetRight() + FromDIP(10), r.y + (r.height - th) / 2);
            // mixer state, right-aligned
            wxString hint;
            const float vol = std::max(s.gainL[size_t(i)], s.gainR[size_t(i)]);
            if (!s.audible[size_t(i)]) hint = "silent in mixer";   // muted, or another stem is soloed
            else if (std::fabs(s.gainL[size_t(i)] - s.gainR[size_t(i)]) > 1e-4f) hint = wxString::Format("%d%%, panned", int(std::lround(vol * 100)));
            else if (std::fabs(vol - 1.f) > 1e-4f) hint = wxString::Format("%d%% in mixer", int(std::lround(vol * 100)));
            if (!hint.empty()) {
                gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text3));
                gc->GetTextExtent(hint, &tw, &th);
                gc->DrawText(hint, r.GetRight() - FromDIP(12) - tw, r.y + (r.height - th) / 2);
            }
        }
    }
    StemExportDialog& m_dlg;
    int m_hover = -1;
};

// Thin progress bar (accent fill on a dark track).
class StemExportDialog::ProgressBar : public wxWindow {
public:
    explicit ProgressBar(wxWindow* parent) : wxWindow(parent, wxID_ANY)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        SetMinSize(wxSize(-1, FromDIP(6)));
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) {
            wxAutoBufferedPaintDC dc(this);
            dc.SetBackground(wxBrush(kBg));
            dc.Clear();
            std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
            if (!gc) return;
            const wxRect r(wxPoint(0, 0), GetClientSize());
            ui::FillRoundRect(gc.get(), r, r.height / 2.0, ui::C(ui::pal::bg3));
            if (m_value > 0) {
                wxRect f = r;
                f.width = std::max(r.height, int(r.width * std::min(1.0, m_value)));
                ui::FillRoundRect(gc.get(), f, r.height / 2.0, m_error ? ui::C(ui::pal::danger) : ui::C(ui::pal::accent));
            }
        });
    }
    void set(double v, bool error = false) { m_value = v; m_error = error; Refresh(false); }

private:
    double m_value = 0;
    bool m_error = false;
};

// What will be written (or was just written): one row per file, with a colored dot for every stem in
// it, the file name, and on the right which stems a combined file holds.
class StemExportDialog::FileList : public wxWindow {
public:
    struct Row {
        wxString name;
        std::vector<std::string> stems;   // stem names in the file
        wxString detail;                  // right-aligned
    };
    static constexpr int kMaxRows = 4;

    explicit FileList(wxWindow* parent) : wxWindow(parent, wxID_ANY)
    {
        SetBackgroundStyle(wxBG_STYLE_PAINT);
        Bind(wxEVT_PAINT, [this](wxPaintEvent&) { paint(); });
        Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { Refresh(); e.Skip(); });
    }
    void set(std::vector<Row> rows, bool saved, size_t total)
    {
        m_rows = std::move(rows);
        m_saved = saved;
        m_total = total;
        Refresh(false);
    }
    wxSize DoGetBestClientSize() const override { return wxSize(FromDIP(560), kMaxRows * rowH()); }

private:
    int rowH() const { return FromDIP(24); }
    void paint()
    {
        wxAutoBufferedPaintDC dc(this);
        dc.SetBackground(wxBrush(kBg));
        dc.Clear();
        std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
        if (!gc) return;
        const int w = GetClientSize().x, h = rowH();
        const size_t shown = std::min<size_t>(m_rows.size(), m_total > size_t(kMaxRows) ? kMaxRows - 1 : kMaxRows);
        double tw, th;
        for (size_t i = 0; i < shown; ++i) {
            const Row& row = m_rows[i];
            const int y = int(i) * h;
            const wxRect r(0, y + FromDIP(1), w, h - FromDIP(2));
            ui::FillRoundRect(gc.get(), r, FromDIP(5), m_saved ? ui::Mix(kCard, ui::C(ui::pal::accent), 0.08) : kCard);
            int x = FromDIP(10);
            if (m_saved) {
                const int is = FromDIP(14);
                ui::DrawIcon(gc.get(), ui::Icon::Check, x, y + (h - is) / 2, is, ui::C(ui::pal::accent));
                x += is + FromDIP(8);
            }
            // overlapping stem dots
            const int d = FromDIP(10);
            for (const std::string& st : row.stems) {
                gc->SetPen(wxPen(kCard, FromDIP(2)));
                gc->SetBrush(wxBrush(StemMixerView::StemColor(st)));
                gc->DrawEllipse(x, y + (h - d) / 2.0, d, d);
                x += d - FromDIP(2);
            }
            x += FromDIP(10);
            // right-aligned detail first, so the name can be clipped before it
            double dw = 0;
            if (!row.detail.empty()) {
                gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text3));
                gc->GetTextExtent(row.detail, &dw, &th);
                gc->DrawText(row.detail, w - FromDIP(10) - dw, y + (h - th) / 2);
                dw += FromDIP(16);
            }
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text));
            wxString name = row.name;
            const double room = w - FromDIP(10) - dw - x;
            gc->GetTextExtent(name, &tw, &th);
            while (tw > room && name.length() > 8) {
                name = name.Left(name.length() - 2);
                gc->GetTextExtent(name + "...", &tw, &th);
                if (tw <= room) { name += "..."; break; }
            }
            gc->DrawText(name, x, y + (h - th) / 2);
        }
        if (m_total > shown && shown > 0) {
            gc->SetFont(ui::Font(ui::Type::Small), ui::C(ui::pal::text3));
            const wxString more = wxString::Format("...and %d more", int(m_total - shown));
            gc->GetTextExtent(more, &tw, &th);
            gc->DrawText(more, FromDIP(10), int(shown) * h + (h - th) / 2);
        }
    }
    std::vector<Row> m_rows;
    bool m_saved = false;
    size_t m_total = 0;
};

// ---------------------------------------------------------------------------------------------

StemExportDialog::StemExportDialog(wxWindow* parent, StemsPanel& panel, const Initial& init)
    : wxDialog(parent, wxID_ANY, "Export stems", wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE),
      m_panel(panel), m_timer(this)
{
    if (auto mx = panel.mixer()) m_snap = StemMixSnapshot::From(*mx);
    m_sel.assign(m_snap.names.size(), true);
    if (LoopControls* lc = panel.loops(); lc && lc->hasRegion()) { m_loopA = lc->loopA(); m_loopB = lc->loopB(); }
    auto& eng = AppContext::Get().engine();
    m_speed = eng.speed();
    if (RubberBandStretch* rb = AsRubberBand(eng.timeStretch())) {
        m_pitch = rb->pitchSemitones();
        m_stretch = rb->config();
    }
    m_hasFfmpeg = !FindFfmpeg().empty();
    build(init);
    ui::StyleTopLevel(this);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { pollJob(); });
    Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { onClose(); });
    Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
        if (e.GetKeyCode() == WXK_ESCAPE) { onClose(); return; }
        e.Skip();
    });
}

StemExportDialog::~StemExportDialog()
{
    m_timer.Stop();
    m_job.cancel();
    m_job.join();
}

void StemExportDialog::build(const Initial& init)
{
    auto* root = new wxPanel(this);
    root->SetBackgroundColour(kBg);
    auto* v = new wxBoxSizer(wxVERTICAL);
    const int pad = FromDIP(24), gap = FromDIP(18);

    auto section = [&](const wxString& title) {
        v->AddSpacer(gap);
        v->Add(new ui::Caption(root, title, ui::pal::text3), 0, wxLEFT | wxRIGHT, pad);
        v->AddSpacer(FromDIP(8));
    };

    // Title
    auto* head = new wxBoxSizer(wxHORIZONTAL);
    auto* titles = new wxBoxSizer(wxVERTICAL);
    titles->Add(new ui::Caption(root, "Export stems", ui::pal::text, ui::Type::Title));
    wxString song = wxFileName(wxString::FromUTF8(AppContext::Get().trackPath())).GetName();
    if (song.empty()) song = "Untitled";
    titles->Add(new ui::Caption(root, song + wxString::FromUTF8("  \xC2\xB7  ") + Clock(m_snap.length, m_snap.sampleRate, false) +
                                          wxString::Format(wxString::FromUTF8("  \xC2\xB7  %d stems"), int(m_snap.names.size())),
                                ui::pal::text2, ui::Type::Small),
                0, wxTOP, FromDIP(3));
    head->Add(titles, 1, wxALIGN_CENTER_VERTICAL);
    v->AddSpacer(FromDIP(20));
    v->Add(head, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);

    // Stems
    section("STEMS TO EXPORT");
    auto* quick = new wxBoxSizer(wxHORIZONTAL);
    const bool hasGuitar = std::find(m_snap.names.begin(), m_snap.names.end(), "guitar") != m_snap.names.end();
    std::vector<std::pair<std::string, wxString>> picks;
    if (hasGuitar) picks = {{"guitar-only", "Guitar only"}, {"no-guitar", "Everything but guitar"}};
    picks.push_back({"all", "All stems"});
    picks.push_back({"audible", "As heard in the mixer"});
    for (auto& [id, label] : picks) {
        auto* b = new ui::Button(root, wxID_ANY, label, id == "guitar-only" ? ui::Icon::Guitar : ui::Icon::None, ui::Button::Kind::Chip);
        b->setAccent(id == "guitar-only" || id == "no-guitar" ? StemMixerView::StemColor("guitar") : ui::C(ui::pal::accent));
        const std::string pid = id;
        b->Bind(wxEVT_BUTTON, [this, pid](wxCommandEvent&) { applyQuickPick(pid); });
        quick->Add(b, 0, wxRIGHT, FromDIP(8));
        m_quick.push_back({id, b});
    }
    v->Add(quick, 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(FromDIP(10));
    m_picker = new StemPicker(root, *this);
    v->Add(m_picker, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);

    // Output
    section("OUTPUT");
    auto* out = new wxBoxSizer(wxHORIZONTAL);
    m_mode = new ui::Segmented(root, wxID_ANY, {{"One file per stem", ui::Icon::Sliders}, {"Combined into one file", ui::Icon::Wave}});
    m_mode->SetToolTip("One file per stem: a separate file for each checked stem.\n"
                       "Combined: one file with the checked stems mixed together.");
    m_applyMix = new ui::Switch(root, wxID_ANY, "Use the mixer's volume, pan and mute");
    m_applyMix->SetToolTip("Off: every stem at 100 %, centered (a flat mix; the sum of all stems is the song).\n"
                           "On: as you set them on the Stems tab (mute and solo apply to a combined file).");
    out->Add(m_mode, 0, wxALIGN_CENTER_VERTICAL);
    out->AddStretchSpacer(1);
    out->Add(m_applyMix, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(16));
    v->Add(out, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);

    // Range + speed
    section("RANGE AND SPEED");
    auto* rs = new wxBoxSizer(wxHORIZONTAL);
    const bool hasLoop = m_loopB > m_loopA;
    m_range = new ui::Segmented(root, wxID_ANY,
                                {{"Whole song  " + Clock(m_snap.length, m_snap.sampleRate, false), ui::Icon::Note},
                                 {hasLoop ? "Loop  " + Clock(m_loopA, m_snap.sampleRate, true) + wxString::FromUTF8(" \xE2\x80\x93 ") +
                                                Clock(m_loopB, m_snap.sampleRate, true)
                                          : wxString("Loop (none set)"),
                                  ui::Icon::Loop}});
    m_applySpeed = new ui::Switch(root, wxID_ANY, "Apply practice speed and pitch");
    m_applySpeed->SetToolTip("Render the export through the same time-stretch engine you hear, at the current speed and pitch.");
    m_speedNote = new ui::Caption(root, "", ui::pal::text3, ui::Type::Small);
    rs->Add(m_range, 0, wxALIGN_CENTER_VERTICAL);
    rs->AddStretchSpacer(1);
    auto* sp = new wxBoxSizer(wxVERTICAL);
    sp->Add(m_applySpeed, 0, wxALIGN_RIGHT);
    sp->Add(m_speedNote, 0, wxALIGN_RIGHT | wxTOP, FromDIP(2));
    rs->Add(sp, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(16));
    v->Add(rs, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);

    // Format
    section("FORMAT");
    auto* fm = new wxBoxSizer(wxHORIZONTAL);
    m_container = new ui::Segmented(root, wxID_ANY, {{"WAV", ui::Icon::None}, {"FLAC", ui::Icon::None}, {"MP3", ui::Icon::None}});
    m_depthWav = new ui::Segmented(root, wxID_ANY, {{"16-bit", ui::Icon::None}, {"24-bit", ui::Icon::None}, {"32-bit float", ui::Icon::None}});
    m_depthFlac = new ui::Segmented(root, wxID_ANY, {{"16-bit", ui::Icon::None}, {"24-bit", ui::Icon::None}});
    m_formatNote = new ui::Caption(root, "", ui::pal::text3, ui::Type::Small);
    fm->Add(m_container, 0, wxALIGN_CENTER_VERTICAL);
    fm->Add(m_depthWav, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
    fm->Add(m_depthFlac, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
    fm->Add(m_formatNote, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    v->Add(fm, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    auto* cl = new wxBoxSizer(wxHORIZONTAL);
    m_clipNote = new ui::Caption(root, "", ui::pal::solo, ui::Type::Small);
    m_avoidClip = new ui::Switch(root, wxID_ANY, "Lower the level so it does not clip");
    m_avoidClip->SetToolTip("Turns a file down just enough that its loudest sample fits (integer formats and MP3).\n"
                            "Off keeps the exact sum of the stems (overs are clipped). 32-bit float never clips.");
    cl->Add(m_clipNote, 1, wxALIGN_CENTER_VERTICAL);
    cl->Add(m_avoidClip, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(12));
    // The row always keeps its height (the note always shows the peak level), so turning options
    // on and off never grows the dialog and never pushes the buttons out of view.
    cl->SetMinSize(wxSize(-1, std::max(m_avoidClip->GetBestSize().y, FromDIP(28))));
    v->AddSpacer(FromDIP(8));
    v->Add(cl, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);

    // Save to
    section("SAVE TO");
    auto field = [&](const wxString& val, int w) {
        auto* t = new wxTextCtrl(root, wxID_ANY, val, wxDefaultPosition, wxSize(w, FromDIP(30)), wxBORDER_SIMPLE);
        t->SetBackgroundColour(kCard);
        t->SetForegroundColour(ui::C(ui::pal::text));
        t->SetFont(ui::Font(ui::Type::Body));
        return t;
    };
    auto* fs = new wxBoxSizer(wxHORIZONTAL);
    m_folder = field(init.outDir ? wxString::FromUTF8(*init.outDir) : g_last.set && !g_last.outDir.empty() ? wxString::FromUTF8(g_last.outDir)
                                                                                                             : DefaultFolder(), -1);
    auto* change = new ui::Button(root, wxID_ANY, "Change...", ui::Icon::Folder, ui::Button::Kind::Secondary);
    change->setHeight(FromDIP(30));
    change->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
        wxDirDialog d(this, "Choose a folder for the exported files", m_folder->GetValue(), wxDD_DEFAULT_STYLE);
        if (d.ShowModal() == wxID_OK) { m_folder->SetValue(d.GetPath()); refresh(); }
    });
    fs->Add(new ui::Caption(root, "Folder", ui::pal::text2, ui::Type::Body), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
    fs->Add(m_folder, 1, wxALIGN_CENTER_VERTICAL);
    fs->Add(change, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    fs->Add(new ui::Caption(root, "Name", ui::pal::text2, ui::Type::Body), 0, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(10));
    m_name = field(init.baseName ? wxString::FromUTF8(*init.baseName) : song, FromDIP(170));
    m_name->SetToolTip("The start of every file name");
    fs->Add(m_name, 0, wxALIGN_CENTER_VERTICAL);
    v->Add(fs, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    for (wxTextCtrl* t : {m_folder, m_name}) t->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { refresh(); });

    // Preview
    v->AddSpacer(FromDIP(14));
    m_summary = new ui::Caption(root, "", ui::pal::text2, ui::Type::Small);
    v->Add(m_summary, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    v->AddSpacer(FromDIP(6));
    m_files = new FileList(root);
    v->Add(m_files, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);

    // Progress + buttons
    v->AddSpacer(FromDIP(18));
    m_progress = new ProgressBar(root);
    v->Add(m_progress, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    v->AddSpacer(FromDIP(12));
    auto* bs = new wxBoxSizer(wxHORIZONTAL);
    m_status = new ui::Caption(root, "", ui::pal::text2, ui::Type::Small);
    m_showFolder = new ui::Button(root, wxID_ANY, "Show in folder", ui::Icon::Folder, ui::Button::Kind::Secondary);
    m_cancel = new ui::Button(root, wxID_ANY, "Close", ui::Icon::None, ui::Button::Kind::Secondary);
    m_export = new ui::Button(root, wxID_ANY, "Export", ui::Icon::Upload, ui::Button::Kind::Primary);
    m_export->setMinWidth(FromDIP(150));
    bs->Add(m_status, 1, wxALIGN_CENTER_VERTICAL);
    bs->Add(m_showFolder, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    bs->Add(m_cancel, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    bs->Add(m_export, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(8));
    v->Add(bs, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    v->AddSpacer(FromDIP(20));
    root->SetSizer(v);
    m_showFolder->Hide();

    // Initial state: CLI / last use / defaults.
    std::optional<std::vector<std::string>> stems = init.stems;
    if (!stems && g_last.set) stems = g_last.stems;
    if (stems) {
        for (size_t i = 0; i < m_snap.names.size(); ++i)
            m_sel[i] = std::find(stems->begin(), stems->end(), m_snap.names[i]) != stems->end();
    }
    m_mode->SetSelection(init.combined.value_or(g_last.set && g_last.combined) ? 1 : 0);
    m_applyMix->SetValue(init.applyMix.value_or(g_last.set && g_last.applyMix));
    m_range->SetSelection(hasLoop && init.loop.value_or(g_last.set ? g_last.loop : false) ? 1 : 0);
    m_applySpeed->SetValue(init.applySpeed.value_or(g_last.set ? g_last.applySpeed
                                                             : (std::fabs(m_speed - 1) > 1e-9 || std::fabs(m_pitch) > 1e-9)));
    ExportFormat f = init.format.value_or(g_last.set ? g_last.format : ExportFormat::Wav24);
    if (f == ExportFormat::Mp3 && !m_hasFfmpeg) f = ExportFormat::Wav24;
    m_container->SetSelection(f == ExportFormat::Flac16 || f == ExportFormat::Flac24 ? 1 : f == ExportFormat::Mp3 ? 2 : 0);
    m_depthWav->SetSelection(f == ExportFormat::Wav16 ? 0 : f == ExportFormat::Wav32f ? 2 : 1);
    m_depthFlac->SetSelection(f == ExportFormat::Flac16 ? 0 : 1);

    for (ui::Segmented* s : {m_mode, m_depthWav, m_depthFlac})
        s->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) { refresh(); });
    m_avoidClip->SetValue(init.avoidClip.value_or(false));
    for (ui::Switch* s : {m_applyMix, m_applySpeed, m_avoidClip}) s->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { refresh(); });
    m_range->Bind(wxEVT_RADIOBUTTON, [this, hasLoop](wxCommandEvent& e) {
        if (!hasLoop && m_range->GetSelection() == 1) m_range->SetSelection(0);
        e.Skip();
        refresh();
    });
    m_container->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) {
        if (m_container->GetSelection() == 2 && !m_hasFfmpeg) m_container->SetSelection(0);
        refresh();
    });
    m_export->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { startExport(); });
    m_cancel->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { onClose(); });
    m_showFolder->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { showInFolder(); });

    auto* top = new wxBoxSizer(wxVERTICAL);
    top->Add(root, 1, wxEXPAND);
    SetSizer(top);
    refresh();
    root->SetMinSize(wxSize(FromDIP(720), -1));
    Fit();
    CentreOnParent();
}

ExportFormat StemExportDialog::format() const
{
    switch (m_container->GetSelection()) {
    case 1: return m_depthFlac->GetSelection() == 0 ? ExportFormat::Flac16 : ExportFormat::Flac24;
    case 2: return ExportFormat::Mp3;
    default: return m_depthWav->GetSelection() == 0 ? ExportFormat::Wav16 : m_depthWav->GetSelection() == 2 ? ExportFormat::Wav32f : ExportFormat::Wav24;
    }
}

StemExportOptions StemExportDialog::options() const
{
    StemExportOptions o;
    for (size_t i = 0; i < m_sel.size(); ++i) if (m_sel[i]) o.stems.push_back(int(i));
    // guitar first, as everywhere in the app
    std::stable_sort(o.stems.begin(), o.stems.end(), [this](int a, int b) {
        return (m_snap.names[size_t(a)] == "guitar") > (m_snap.names[size_t(b)] == "guitar");
    });
    o.combined = m_mode->GetSelection() == 1;
    o.applyMix = m_applyMix->GetValue();
    if (m_range->GetSelection() == 1 && m_loopB > m_loopA) { o.start = m_loopA; o.end = m_loopB; o.rangeIsLoop = true; }
    o.applySpeed = m_applySpeed->GetValue();
    o.speed = m_speed;
    o.pitch = m_pitch;
    o.stretch = m_stretch;
    o.format = format();
    o.avoidClip = m_avoidClip->GetValue();
    o.outDir = m_folder->GetValue().utf8_string();
    o.baseName = m_name->GetValue().utf8_string();
    return o;
}

std::string StemExportDialog::activeQuickPick() const
{
    const size_t n = m_snap.names.size();
    auto is = [&](const std::function<bool(size_t)>& want) {
        for (size_t i = 0; i < n; ++i) if (bool(m_sel[i]) != want(i)) return false;
        return true;
    };
    if (is([&](size_t i) { return m_snap.names[i] == "guitar"; })) return "guitar-only";
    if (is([&](size_t i) { return m_snap.names[i] != "guitar"; })) return "no-guitar";
    if (is([](size_t) { return true; })) return "all";
    return "";
}

void StemExportDialog::applyQuickPick(const std::string& id)
{
    for (size_t i = 0; i < m_snap.names.size(); ++i) {
        const bool g = m_snap.names[i] == "guitar";
        m_sel[i] = id == "guitar-only" ? g : id == "no-guitar" ? !g : id == "audible" ? bool(m_snap.audible[i]) : true;
    }
    if (id == "audible") { m_mode->SetSelection(1); m_applyMix->SetValue(true); }
    m_picker->Refresh();
    refresh();
}

void StemExportDialog::refresh()
{
    const bool busy = m_job.running();
    const StemExportOptions o = options();
    const std::string qp = activeQuickPick();
    for (auto& [id, b] : m_quick) b->setChecked(id == qp);

    const bool speedChanged = std::fabs(m_speed - 1) > 1e-9 || std::fabs(m_pitch) > 1e-9;
    m_speedNote->SetLabel(speedChanged ? "Now: " + SpeedText(m_speed, m_pitch) + (o.applySpeed ? "" : " (not applied)")
                                       : wxString("Now 100%, no pitch change"));

    const int c = m_container->GetSelection();
    m_depthWav->Show(c == 0);
    m_depthFlac->Show(c == 1);
    const ExportFormat f = format();
    wxString note;
    if (c == 0) note = f == ExportFormat::Wav32f ? "Bit-exact stems, no clipping" : f == ExportFormat::Wav24 ? "Studio quality, works everywhere" : "CD quality, smallest WAV";
    if (c == 1) note = "Lossless, smaller than WAV";
    if (c == 2) note = "320 kbps, encoded by ffmpeg";
    if (!m_hasFfmpeg) {
        if (!note.empty()) note += wxString::FromUTF8("  \xC2\xB7  ");
        note += "MP3 needs ffmpeg (not found)";
    }
    m_formatNote->SetLabel(note);

    // clipping: peak of what will be written (before speed / pitch; the stretcher has its own limiter)
    {
        std::string key = std::to_string(o.combined) + std::to_string(o.applyMix) + std::to_string(o.start) + ":" + std::to_string(o.end);
        for (int i : o.stems) key += "," + std::to_string(i);
        if (key != m_peakKey) { m_peakKey = key; m_peak = o.stems.empty() ? 0.0 : PlannedPeak(o, m_snap); }
        const bool stretched = o.applySpeed && speedChanged;
        const bool over = m_peak > 1.0 && !stretched;
        const wxString db = wxString::Format("%+.1f dBFS", 20 * std::log10(std::max(m_peak, 1e-9)));
        wxString t;
        if (o.stems.empty()) t = "";
        else if (stretched) t = "Level: the speed change is rendered with the same limiter you hear, so it does not clip.";
        else if (!over) t = "Peaks at " + db + ": no clipping.";
        else if (over && f == ExportFormat::Wav32f) t = "Peaks at " + db + ": kept intact in 32-bit float (no clipping).";
        else if (over && !o.avoidClip) t = "Peaks at " + db + ": the loudest moments will clip in " + wxString::FromUTF8(FormatInfo(f).label) + ".";
        else if (over) t = wxString::Format("Peaks at %s: lowered by %.1f dB so nothing clips.", db, 20 * std::log10(m_peak));
        m_clipNote->SetLabel(t);
        m_clipNote->setColor(over && f != ExportFormat::Wav32f && !o.avoidClip ? ui::pal::solo : ui::pal::text3);
        m_avoidClip->Show(over && f != ExportFormat::Wav32f);
    }

    // summary + file names
    const bool showSaved = !busy && !m_doneKey.empty() && optionsKey(o) == m_doneKey;
    const auto names = o.stems.empty() ? std::vector<std::string>{} : showSaved ? m_saved : UniqueFileNames(o, m_snap);
    const int64_t len = (o.end > o.start ? o.end - o.start : m_snap.length);
    const int64_t outLen = o.applySpeed && speedChanged ? int64_t(std::llround(double(len) / m_speed)) : len;
    double bytes = double(outLen) * 2 * (f == ExportFormat::Wav16 || f == ExportFormat::Flac16 ? 2 : f == ExportFormat::Wav32f ? 4 : 3);
    if (c == 1) bytes *= 0.6;
    if (c == 2) bytes = double(outLen) / m_snap.sampleRate * 320000 / 8;
    bytes *= double(names.size());
    const wxString dot = wxString::FromUTF8("  \xC2\xB7  ");
    if (o.stems.empty()) m_summary->SetLabel("Check at least one stem.");
    else
        m_summary->SetLabel(wxString::Format("%s %d file%s", showSaved ? "Saved" : "Will write", int(names.size()), names.size() == 1 ? "" : "s") + dot +
                            Clock(outLen, m_snap.sampleRate, o.rangeIsLoop) + (names.size() > 1 ? " each" : "") + dot +
                            wxString::FromUTF8(FormatInfo(f).label) + dot + (showSaved ? Bytes(m_savedBytes) : "about " + Bytes(bytes)) +
                            (showSaved ? dot + "in " + m_folder->GetValue() : wxString()));
    m_summary->setColor(showSaved ? ui::pal::accent : ui::pal::text2);
    {
        std::vector<FileList::Row> rows;
        auto label = [&](int i) { return StemMixerView::DisplayName(m_snap.names[size_t(i)], m_snap.names.size()); };
        for (size_t k = 0; k < names.size() && k < size_t(FileList::kMaxRows); ++k) {
            FileList::Row row;
            row.name = wxString::FromUTF8(names[k]);
            if (o.combined) {
                for (int i : o.stems) {
                    row.stems.push_back(m_snap.names[size_t(i)]);
                    row.detail += (row.detail.empty() ? "" : " + ") + label(i);
                }
                if (o.applyMix) row.detail += ", as mixed";
            } else if (k < o.stems.size()) {
                row.stems.push_back(m_snap.names[size_t(o.stems[k])]);
                row.detail = label(o.stems[k]);
            }
            rows.push_back(std::move(row));
        }
        m_files->set(std::move(rows), showSaved, names.size());
    }

    m_export->SetLabel(o.combined ? wxString("Export 1 file") : wxString::Format("Export %d file%s", int(names.size()), names.size() == 1 ? "" : "s"));
    m_export->Enable(!busy && !o.stems.empty() && !m_folder->GetValue().Trim().empty());
    m_cancel->SetLabel(busy ? "Cancel" : "Close");
    for (auto& [id, b] : m_quick) b->Enable(!busy);
    for (wxWindow* w : std::initializer_list<wxWindow*>{m_picker, m_mode, m_applyMix, m_range, m_applySpeed, m_avoidClip, m_container, m_depthWav,
                                                        m_depthFlac, m_folder, m_name})
        w->Enable(!busy);
    if (wxWindow* r = m_export->GetParent()) r->Layout();
    ensureFits();
}

// Safety net: if the content ever needs more room than the dialog has (a longer label, a larger
// font), grow the dialog instead of cutting off the bottom row, and keep it on screen.
void StemExportDialog::ensureFits()
{
    if (!GetSizer()) return;
    const wxSize need = GetSizer()->CalcMin();
    const wxSize have = GetClientSize();
    if (need.x <= have.x && need.y <= have.y) return;
    SetClientSize(wxSize(std::max(need.x, have.x), std::max(need.y, have.y)));
    Layout();
    const int d = wxDisplay::GetFromWindow(this);
    const wxRect area = wxDisplay(d == wxNOT_FOUND ? 0u : unsigned(d)).GetClientArea();
    wxRect r = GetRect();
    if (r.GetBottom() > area.GetBottom()) r.y = std::max(area.y, area.GetBottom() - r.height);
    if (r.GetRight() > area.GetRight()) r.x = std::max(area.x, area.GetRight() - r.width);
    if (r.GetPosition() != GetPosition()) Move(r.GetPosition());
}

std::string StemExportDialog::layoutProblems() const
{
    std::string out;
    wxWindow* root = m_export->GetParent();
    const wxSize client = root->GetClientSize();
    const wxRect inside(wxPoint(0, 0), client);
    for (wxWindow* w : root->GetChildren()) {
        if (!w->IsShown()) continue;
        const wxRect r = w->GetRect();
        if (r.width <= 0 || r.height <= 0) continue;
        if (!inside.Contains(r)) {
            wxString label = w->GetLabel();
            if (label.empty()) label = w->GetClassInfo() ? wxString(w->GetClassInfo()->GetClassName()) : wxString("window");
            out += wxString::Format("'%s' at %d,%d %dx%d is outside the %dx%d dialog; ", label, r.x, r.y, r.width, r.height, client.x,
                                    client.y).utf8_string();
        }
    }
    if (GetSizer()) {
        const wxSize need = GetSizer()->CalcMin(), have = GetClientSize();
        if (need.y > have.y || need.x > have.x)
            out += wxString::Format("content needs %dx%d but the dialog is %dx%d; ", need.x, need.y, have.x, have.y).utf8_string();
    }
    return out;
}

void StemExportDialog::setApplySpeed(bool on)
{
    m_applySpeed->SetValue(on);
    refresh();
}

void StemExportDialog::setFormat(ExportFormat f)
{
    m_container->SetSelection(f == ExportFormat::Flac16 || f == ExportFormat::Flac24 ? 1 : f == ExportFormat::Mp3 ? 2 : 0);
    if (f == ExportFormat::Mp3 && !m_hasFfmpeg) m_container->SetSelection(0);
    m_depthWav->SetSelection(f == ExportFormat::Wav16 ? 0 : f == ExportFormat::Wav32f ? 2 : 1);
    m_depthFlac->SetSelection(f == ExportFormat::Flac16 ? 0 : 1);
    refresh();
}

void StemExportDialog::requestClose() { onClose(); }

std::string StemExportDialog::optionsKey(const StemExportOptions& o) const
{
    std::string k = std::to_string(o.combined) + std::to_string(o.applyMix) + std::to_string(o.applySpeed) + std::to_string(o.avoidClip) + "|" +
                    std::to_string(o.start) + ":" + std::to_string(o.end) + "|" + FormatInfo(o.format).id + "|" + o.outDir + "|" + o.baseName + "|";
    for (int i : o.stems) k += std::to_string(i) + ",";
    return k;
}

void StemExportDialog::startExport()
{
    if (m_job.running()) return;
    const StemExportOptions o = options();
    if (o.stems.empty()) return;
    g_last.set = true;
    g_last.stems.clear();
    for (int i : o.stems) g_last.stems.push_back(m_snap.names[size_t(i)]);
    g_last.combined = o.combined;
    g_last.applyMix = o.applyMix;
    g_last.loop = o.rangeIsLoop;
    g_last.applySpeed = o.applySpeed;
    g_last.format = o.format;
    g_last.outDir = o.outDir;
    m_showFolder->Hide();
    m_doneKey.clear();
    m_progress->set(0);
    m_status->setColor(ui::pal::text2);
    m_status->SetLabel("Starting...");
    Log("stems-export: dialog export of %d stem(s), %s, %s", int(o.stems.size()), o.combined ? "combined" : "one file per stem",
        FormatInfo(o.format).id);
    m_job.start(o, m_snap);
    m_timer.Start(50);
    refresh();
}

void StemExportDialog::pollJob()
{
    if (m_job.running()) {
        const double p = m_job.progress();
        m_progress->set(p);
        const std::string st = m_job.stage();
        m_status->SetLabel(wxString::Format("%s... %d%%", st.empty() ? std::string("Exporting") : st, int(p * 100)));
        return;
    }
    if (m_job.finished()) finishJob();
}

void StemExportDialog::finishJob()
{
    m_timer.Stop();
    m_job.join();
    const StemExportResult& r = m_job.result();
    if (r.ok) {
        m_progress->set(1.0);
        wxString msg = wxString::Format("Saved %d file%s in %.1f s", int(r.files.size()), r.files.size() == 1 ? "" : "s", r.seconds);
        if (r.gainDb < -0.01) msg += wxString::Format(" (lowered %.1f dB to avoid clipping)", -r.gainDb);
        if (r.clippedSamples > 0) msg += wxString::Format(" (%lld samples clipped)", static_cast<long long>(r.clippedSamples));
        m_status->SetLabel(msg);
        m_status->setColor(ui::pal::accent);
        m_lastFile = r.files.empty() ? std::string() : r.files.front();
        m_saved.clear();
        m_savedBytes = 0;
        for (const std::string& f : r.files) {
            const wxFileName fn(wxString::FromUTF8(f));
            m_saved.push_back(fn.GetFullName().utf8_string());
            m_savedBytes += fn.GetSize().ToDouble();
        }
        m_doneKey = optionsKey(options());
        m_showFolder->Show(!m_lastFile.empty());
    } else if (r.canceled) {
        m_progress->set(0);
        m_status->SetLabel("Export canceled. No files were left behind.");
        m_status->setColor(ui::pal::text2);
    } else {
        m_progress->set(1.0, true);
        m_status->SetLabel("Export failed: " + wxString::FromUTF8(r.error));
        m_status->setColor(ui::pal::danger);
    }
    refresh();
}

void StemExportDialog::showInFolder()
{
    if (m_lastFile.empty()) return;
    Log("stems-export: show in folder: %s", m_lastFile.c_str());
#ifdef __WXMSW__
    wxString path = wxString::FromUTF8(m_lastFile);
    path.Replace("/", "\\");
    wxExecute("explorer.exe /select,\"" + path + "\"", wxEXEC_ASYNC);
#else
    wxLaunchDefaultApplication(wxFileName(wxString::FromUTF8(m_lastFile)).GetPath());
#endif
}

void StemExportDialog::onClose()
{
    if (m_job.running()) {
        m_job.cancel();
        m_status->SetLabel("Canceling...");
        return;   // pollJob() reports when the workers have stopped
    }
    if (IsModal()) EndModal(wxID_CLOSE);
    else Destroy();
}

} // namespace rm
