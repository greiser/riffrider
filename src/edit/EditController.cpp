#include "edit/EditController.h"
#include "app/AppContext.h"
#include "app/Log.h"
#include "app/MainFrame.h"
#include "app/PracticePanel.h"
#include "edit/Editor.h"
#include "loop/LoopControls.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "waveform/WaveformPanel.h"

#include <wx/accel.h>
#include <wx/bookctrl.h>
#include <wx/choice.h>
#include <wx/config.h>
#include <wx/dialog.h>
#include <wx/dirdlg.h>
#include <wx/filename.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stdpaths.h>
#include <wx/textctrl.h>
#include <wx/utils.h>
#include <wx/vlbox.h>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#endif

#include <algorithm>
#include <cmath>

namespace rm {

namespace pal = ui::pal;
using ui::C;
using namespace edit;

namespace {

enum {
    ID_Undo = wxID_HIGHEST + 900, ID_Redo, ID_History, ID_Cut, ID_Copy, ID_Paste, ID_PasteNew, ID_Delete, ID_Crop,
    ID_Silence, ID_SelectAll, ID_Deselect, ID_LoopSel, ID_SelLoop, ID_Link, ID_Amplify, ID_Normalize, ID_FadeInLin,
    ID_FadeInLog, ID_FadeInCos, ID_FadeOutLin, ID_FadeOutLog, ID_FadeOutCos, ID_Save, ID_SaveAs, ID_Export,
};

wxString W(const std::string& s) { return wxString::FromUTF8(s); }

wxStaticText* Label(wxWindow* parent, const wxString& text, ui::Rgb color = pal::text, ui::Type type = ui::Type::Body)
{
    auto* t = new wxStaticText(parent, wxID_ANY, text);
    t->SetForegroundColour(C(color));
    t->SetBackgroundColour(parent->GetBackgroundColour());
    t->SetFont(ui::Font(type));
    return t;
}

wxString RangeText(Editor* ed)
{
    if (ed->hasSelection()) {
        const double a = FramesToSeconds(ed->selA()), b = FramesToSeconds(ed->selB());
        return "the selection, " + WaveformPanel::FormatClock(a, 3) + wxString::FromUTF8(" \xE2\x80\x93 ") +
               WaveformPanel::FormatClock(b, 3) + wxString::Format(" (%.3f s)", b - a);
    }
    return wxString::Format("the whole song (%s)", WaveformPanel::FormatClock(ed->audio()->durationSeconds(), 1));
}

// Common dark dialog frame: title, content sizer, button row.
class DarkDialog : public wxDialog {
public:
    DarkDialog(wxWindow* parent, const wxString& title) : wxDialog(parent, wxID_ANY, title, wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE)
    {
        SetBackgroundColour(C(pal::bg1));
        SetForegroundColour(C(pal::text));
        m_body = new wxBoxSizer(wxVERTICAL);
        m_buttons = new wxBoxSizer(wxHORIZONTAL);
        m_buttons->AddStretchSpacer();
        auto* outer = new wxBoxSizer(wxVERTICAL);
        outer->Add(m_body, 1, wxEXPAND | wxALL, FromDIP(20));
        outer->Add(m_buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(20));
        SetSizer(outer);
        Bind(wxEVT_CHAR_HOOK, [this](wxKeyEvent& e) {
            if (e.GetKeyCode() == WXK_ESCAPE) { finish(false); return; }
            e.Skip();
        });
        Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { finish(false); });
    }
    ui::Button* addButton(const wxString& label, bool primary)
    {
        auto* b = new ui::Button(this, wxID_ANY, label, ui::Icon::None, primary ? ui::Button::Kind::Primary : ui::Button::Kind::Secondary);
        b->setMinWidth(FromDIP(96));
        m_buttons->Add(b, 0, wxLEFT, FromDIP(8));
        return b;
    }
    void done()
    {
        Fit();
        SetMinSize(GetSize());
        ui::StyleTopLevel(this);
        SetBackgroundColour(C(pal::bg1));   // StyleTopLevel paints the ground bg0; dialogs are bg1 panels
        CentreOnParent();
    }
    // Modal: EndModal; modeless (screenshots): destroy.
    virtual void finish(bool ok)
    {
        if (IsModal()) EndModal(ok ? wxID_OK : wxID_CANCEL);
        else Destroy();
    }
    wxBoxSizer* body() const { return m_body; }

protected:
    wxBoxSizer* m_body;
    wxBoxSizer* m_buttons;
};

// ---------------------------------------------------------------- Amplify

class AmplifyDialog : public DarkDialog {
public:
    AmplifyDialog(wxWindow* parent, Editor* ed, double initialDb) : DarkDialog(parent, "Amplify"), m_ed(ed)
    {
        int64_t a, b;
        ed->targetRange(a, b);
        MeasurePeak(ed->audio()->samples.data() + a * kChannels, b - a, m_pl, m_pr);
        body()->Add(Label(this, "Amplify", pal::text, ui::Type::Title), 0, wxBOTTOM, FromDIP(4));
        body()->Add(Label(this, "Changes the level of " + RangeText(ed) + ".", pal::text2, ui::Type::Small), 0, wxBOTTOM, FromDIP(16));
        auto* grid = new wxFlexGridSizer(3, FromDIP(8), FromDIP(12));
        grid->AddGrowableCol(1);
        const char* names[2] = {"Left gain", "Right gain"};
        for (int c = 0; c < 2; ++c) {
            grid->Add(Label(this, names[c], pal::text2), 0, wxALIGN_CENTER_VERTICAL);
            m_slider[c] = new ui::Slider(this, wxID_ANY, int(std::lround(initialDb * 10)), -400, 400, FromDIP(300));
            m_slider[c]->setDefault(0);
            m_slider[c]->setBipolar(true);
            grid->Add(m_slider[c], 1, wxEXPAND | wxALIGN_CENTER_VERTICAL);
            m_text[c] = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(78), -1), wxTE_PROCESS_ENTER | wxTE_RIGHT);
            grid->Add(m_text[c], 0, wxALIGN_CENTER_VERTICAL);
            m_slider[c]->Bind(wxEVT_SLIDER, [this, c](wxCommandEvent&) { fromSlider(c); });
            m_text[c]->Bind(wxEVT_TEXT_ENTER, [this, c](wxCommandEvent&) { fromText(c); });
            m_text[c]->Bind(wxEVT_KILL_FOCUS, [this, c](wxFocusEvent& e) { e.Skip(); fromText(c); });
        }
        body()->Add(grid, 0, wxEXPAND | wxBOTTOM, FromDIP(12));
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        m_link = new ui::Switch(this, wxID_ANY, "Link sliders");
        m_link->SetValue(true);
        m_preview = new ui::Switch(this, wxID_ANY, "Preview (hear and see it live)");
        m_preview->SetValue(true);
        row->Add(m_link, 0, wxRIGHT, FromDIP(24));
        row->Add(m_preview, 0);
        row->AddStretchSpacer();
        for (double p : {-6.0, -3.0, 3.0, 6.0}) {
            auto* chip = new ui::Button(this, wxID_ANY, wxString::Format("%+.0f dB", p), ui::Icon::None, ui::Button::Kind::Chip);
            chip->Bind(wxEVT_BUTTON, [this, p](wxCommandEvent&) { set(p, p); });
            row->Add(chip, 0, wxLEFT, FromDIP(6));
        }
        body()->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(14));
        m_info = Label(this, "", pal::text2, ui::Type::Small);
        m_info->SetMinSize(wxSize(FromDIP(520), FromDIP(34)));
        body()->Add(m_info, 0, wxEXPAND);
        m_link->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { if (m_link->GetValue()) set(m_db[0], m_db[0]); });
        m_preview->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) {
            if (m_preview->GetValue()) m_ed->setPreviewGain(m_db[0], m_db[1]);
            else m_ed->endPreview(false);
        });
        addButton("Cancel", false)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(false); });
        addButton("Apply", true)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(true); });
        set(initialDb, initialDb);
        done();
    }
    // Link off with different left / right gains (screenshots, self-test)
    void setUnlinked(double l, double r)
    {
        m_link->SetValue(false);
        set(l, r);
    }
    void finish(bool ok) override
    {
        if (m_finished) return;
        m_finished = true;
        m_ed->endPreview(false);
        if (ok && (std::fabs(m_db[0]) > 1e-9 || std::fabs(m_db[1]) > 1e-9)) {
            if (!m_ed->amplify(m_db[0], m_db[1])) wxBell();
        }
        DarkDialog::finish(ok);
    }

private:
    void fromSlider(int c)
    {
        const double v = m_slider[c]->GetValue() / 10.0;
        if (m_link->GetValue()) set(v, v);
        else set(c == 0 ? v : m_db[0], c == 1 ? v : m_db[1]);
    }
    void fromText(int c)
    {
        // Closing the dialog moves the focus out of a gain field (wxEVT_KILL_FOCUS): after Cancel /
        // Apply that must not start the preview again.
        if (m_finished) return;
        wxString t = m_text[c]->GetValue();
        t.Replace("dB", "");
        t.Trim().Trim(false);
        double v;
        if (!t.ToCDouble(&v)) { set(m_db[0], m_db[1]); return; }
        v = std::clamp(v, -40.0, 40.0);
        if (m_link->GetValue()) set(v, v);
        else set(c == 0 ? v : m_db[0], c == 1 ? v : m_db[1]);
    }
    void set(double l, double r)
    {
        m_db[0] = std::round(l * 10) / 10;
        m_db[1] = std::round(r * 10) / 10;
        for (int c = 0; c < 2; ++c) {
            m_slider[c]->SetValue(int(std::lround(m_db[c] * 10)));
            m_text[c]->ChangeValue(wxString::Format("%+.1f dB", m_db[c]));
        }
        const double outL = m_pl * DbToGain(m_db[0]), outR = m_pr * DbToGain(m_db[1]);
        const double peak = std::max(outL, outR);
        // Levels over full scale carry a plus sign ("+4.5 dBFS"), so they never read as a loss.
        auto dbfs = [](double g) { const double d = GainToDb(g); return wxString::Format(d >= 0.05 ? "%+.1f" : "%.1f", d); };
        wxString info = wxString::FromUTF8("Peak now ") + dbfs(std::max(m_pl, m_pr)) + wxString::FromUTF8(" dBFS  \xE2\x86\x92  after ") +
                        dbfs(peak) + " dBFS.";
        if (peak > 1.0)
            info += "\nAbove 0 dBFS: kept in memory and in 32-bit float WAV; 16/24-bit WAV, FLAC and MP3 clip those peaks.";
        m_info->SetLabel(info);
        m_info->SetForegroundColour(peak > 1.0 ? C(pal::loop) : C(pal::text2));
        if (m_preview->GetValue() && !m_finished) m_ed->setPreviewGain(m_db[0], m_db[1]);
        Layout();
        if (IsShown()) Fit();
    }

    Editor* m_ed;
    ui::Slider* m_slider[2];
    wxTextCtrl* m_text[2];
    ui::Switch* m_link;
    ui::Switch* m_preview;
    wxStaticText* m_info;
    double m_db[2] = {0, 0};
    float m_pl = 0, m_pr = 0;
    bool m_finished = false;
};

// ---------------------------------------------------------------- Normalize

class NormalizeDialog : public DarkDialog {
public:
    NormalizeDialog(wxWindow* parent, Editor* ed) : DarkDialog(parent, "Normalize"), m_ed(ed)
    {
        int64_t a, b;
        ed->targetRange(a, b);
        MeasurePeak(ed->audio()->samples.data() + a * kChannels, b - a, m_pl, m_pr);
        double last = -1.0;
        bool equal = true;
        if (auto* cfg = wxConfigBase::Get()) { cfg->Read("edit/normalizeDb", &last, -1.0); cfg->Read("edit/normalizeEqual", &equal, true); }
        body()->Add(Label(this, "Normalize", pal::text, ui::Type::Title), 0, wxBOTTOM, FromDIP(4));
        body()->Add(Label(this, "Brings the loudest peak of " + RangeText(ed) + " to a level.", pal::text2, ui::Type::Small), 0,
                    wxBOTTOM, FromDIP(16));
        auto* row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(Label(this, "Normalize to", pal::text2), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(12));
        m_slider = new ui::Slider(this, wxID_ANY, int(std::lround(last * 10)), -200, 0, FromDIP(260));
        m_slider->setDefault(-10);
        row->Add(m_slider, 1, wxALIGN_CENTER_VERTICAL);
        m_text = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxSize(FromDIP(78), -1), wxTE_PROCESS_ENTER | wxTE_RIGHT);
        row->Add(m_text, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(10));
        row->Add(Label(this, "dBFS peak", pal::text3, ui::Type::Small), 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        body()->Add(row, 0, wxEXPAND | wxBOTTOM, FromDIP(14));
        m_equal = new ui::Switch(this, wxID_ANY, "Normalize all channels equally (off: each channel to the level on its own)");
        m_equal->SetValue(equal);
        body()->Add(m_equal, 0, wxBOTTOM, FromDIP(14));
        m_info = Label(this, "", pal::text2, ui::Type::Small);
        body()->Add(m_info, 0, wxEXPAND);
        m_slider->Bind(wxEVT_SLIDER, [this](wxCommandEvent&) { set(m_slider->GetValue() / 10.0); });
        m_text->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent&) { fromText(); });
        m_text->Bind(wxEVT_KILL_FOCUS, [this](wxFocusEvent& e) { e.Skip(); fromText(); });
        m_equal->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { set(m_db); });
        addButton("Cancel", false)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(false); });
        addButton("Apply", true)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(true); });
        set(last);
        done();
    }
    void finish(bool ok) override
    {
        if (m_finished) return;
        m_finished = true;
        if (ok) {
            if (auto* cfg = wxConfigBase::Get()) { cfg->Write("edit/normalizeDb", m_db); cfg->Write("edit/normalizeEqual", m_equal->GetValue()); }
            if (!m_ed->normalize(m_db, !m_equal->GetValue())) wxBell();
        }
        DarkDialog::finish(ok);
    }

private:
    void fromText()
    {
        wxString t = m_text->GetValue();
        t.Replace("dB", "");
        t.Trim().Trim(false);
        double v;
        if (t.ToCDouble(&v)) set(std::clamp(v, -20.0, 0.0));
        else set(m_db);
    }
    void set(double db)
    {
        m_db = std::round(db * 10) / 10;
        m_slider->SetValue(int(std::lround(m_db * 10)));
        m_text->ChangeValue(wxString::Format("%.1f", m_db));
        const double target = DbToGain(m_db);
        double gl, gr;
        if (m_equal->GetValue()) gl = gr = std::max(m_pl, m_pr) > 0 ? target / std::max(m_pl, m_pr) : 1.0;
        else { gl = m_pl > 0 ? target / m_pl : 1.0; gr = m_pr > 0 ? target / m_pr : 1.0; }
        m_info->SetLabel(wxString::FromUTF8(wxString::Format("Peak now: left %.2f dBFS, right %.2f dBFS.  Gain: left %+.2f dB, right %+.2f dB.",
                                                             GainToDb(m_pl), GainToDb(m_pr), GainToDb(gl), GainToDb(gr)).utf8_string()));
        Layout();
    }
    Editor* m_ed;
    ui::Slider* m_slider;
    wxTextCtrl* m_text;
    ui::Switch* m_equal;
    wxStaticText* m_info;
    double m_db = -1;
    float m_pl = 0, m_pr = 0;
    bool m_finished = false;
};

// ---------------------------------------------------------------- Save As / Export

class SaveAsDialog : public DarkDialog {
public:
    SaveAsDialog(wxWindow* parent, Editor* ed, bool exportCopy, const wxString& lastDir, const ExportFormat* initial = nullptr)
        : DarkDialog(parent, exportCopy ? "Export" : "Save As"), m_ed(ed), m_export(exportCopy)
    {
        const wxFileName cur(W(ed->path().empty() ? std::string("Untitled.wav") : ed->path()));
        ExportFormat def = ed->defaultFormat();
        if (!ed->fileFormat().writable) def = ExportFormat{};
        if (initial) def = *initial;
        // MP3 bit rates offered; the file's own encoding (Save keeps it) is listed and preselected.
        m_mp3Opts = {{128, -1}, {160, -1}, {192, -1}, {256, -1}, {320, -1}, {Mp3VbrAverageKbps(0), 0}, {Mp3VbrAverageKbps(2), 2}};
        const ProbeResult& pf = ed->fileFormat();
        if (pf.container == Container::Mp3 && pf.mp3Kbps > 0) {
            const std::pair<int, int> own{pf.mp3VbrQuality >= 0 ? Mp3VbrAverageKbps(pf.mp3VbrQuality) : pf.mp3Kbps, pf.mp3VbrQuality};
            auto same = [&](const std::pair<int, int>& o) { return o.second >= 0 ? o.second == own.second : (own.second < 0 && o.first == own.first); };
            if (std::none_of(m_mp3Opts.begin(), m_mp3Opts.end(), same)) m_mp3Opts.insert(m_mp3Opts.begin(), own);
            m_mp3Own = int(std::find_if(m_mp3Opts.begin(), m_mp3Opts.end(), same) - m_mp3Opts.begin());
        }
        m_mp3Init = 4;   // 320 kbps
        if (def.container == Container::Mp3)
            for (size_t i = 0; i < m_mp3Opts.size(); ++i)
                if (def.mp3VbrQuality >= 0 ? m_mp3Opts[i].second == def.mp3VbrQuality
                                           : (m_mp3Opts[i].second < 0 && m_mp3Opts[i].first == def.mp3Kbps))
                    m_mp3Init = int(i);
        body()->Add(Label(this, exportCopy ? "Export a copy" : "Save As", pal::text, ui::Type::Title), 0, wxBOTTOM, FromDIP(4));
        body()->Add(Label(this, exportCopy ? "Writes the edited audio to a new file. The song you are editing stays as it is."
                                           : "Writes the edited audio to a file, which becomes the song you are editing.",
                          pal::text2, ui::Type::Small), 0, wxBOTTOM, FromDIP(16));
        auto* g = new wxFlexGridSizer(3, FromDIP(10), FromDIP(12));
        g->AddGrowableCol(1);
        auto field = [&](const wxString& name, wxWindow* w, wxWindow* extra) {
            g->Add(Label(this, name, pal::text2), 0, wxALIGN_CENTER_VERTICAL);
            g->Add(w, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL);
            if (extra) g->Add(extra, 0, wxALIGN_CENTER_VERTICAL);
            else g->AddSpacer(0);
        };
        wxString base = cur.GetName();
        if (exportCopy) base += " (edited)";
        m_name = new wxTextCtrl(this, wxID_ANY, base, wxDefaultPosition, wxSize(FromDIP(320), -1));
        m_ext = Label(this, "", pal::text3);
        field("File name", m_name, m_ext);
        wxString dir = cur.GetPath();
        if (dir.empty()) dir = lastDir.empty() ? wxStandardPaths::Get().GetDocumentsDir() : lastDir;
        m_dir = new wxTextCtrl(this, wxID_ANY, dir);
        auto* browse = new ui::Button(this, wxID_ANY, "Browse...", ui::Icon::Folder, ui::Button::Kind::Secondary);
        browse->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            wxDirDialog dd(this, "Choose a folder", m_dir->GetValue(), wxDD_DEFAULT_STYLE | wxDD_DIR_MUST_EXIST);
            if (dd.ShowModal() == wxID_OK) m_dir->ChangeValue(dd.GetPath());
        });
        field("Location", m_dir, browse);
        m_format = new wxChoice(this, wxID_ANY);
        m_format->Append("WAV (uncompressed)");
        m_format->Append("FLAC (lossless, smaller)");
        m_format->Append(FfmpegAvailable() ? "MP3 (lossy, via ffmpeg)" : "MP3 (needs ffmpeg - not found)");
        m_format->SetSelection(def.container == Container::Wav ? 0 : def.container == Container::Flac ? 1 : 2);
        field("Format", m_format, nullptr);
        m_rate = new wxChoice(this, wxID_ANY);
        for (int r : SupportedSampleRates()) m_rate->Append(wxString::Format("%d Hz", r));
        const auto& rates = SupportedSampleRates();
        m_rate->SetSelection(int(std::find(rates.begin(), rates.end(), def.sampleRate) - rates.begin()));
        field("Sample rate", m_rate, nullptr);
        m_depth = new wxChoice(this, wxID_ANY);
        m_depthLabel = Label(this, "Bit depth", pal::text2);
        g->Add(m_depthLabel, 0, wxALIGN_CENTER_VERTICAL);
        g->Add(m_depth, 1, wxEXPAND);
        g->AddSpacer(0);
        body()->Add(g, 0, wxEXPAND | wxBOTTOM, FromDIP(14));
        m_dither = new ui::Switch(this, wxID_ANY, "Dither when reducing to 16 or 24 bits");
        body()->Add(m_dither, 0, wxBOTTOM, FromDIP(8));
        m_selOnly = new ui::Switch(this, wxID_ANY, "Only the selection");
        m_selOnly->Show(exportCopy && ed->hasSelection());
        body()->Add(m_selOnly, 0, wxBOTTOM, FromDIP(8));
        m_size = Label(this, "", pal::text, ui::Type::BodyStrong);
        body()->Add(m_size, 0, wxTOP, FromDIP(6));
        m_note = Label(this, "", pal::text3, ui::Type::Small);
        body()->Add(m_note, 0, wxEXPAND | wxTOP, FromDIP(4));
        m_initDepth = def.container == Container::Mp3 ? 3 : def.sample == SampleType::S16 ? 0 : def.sample == SampleType::S24 ? 1 : 2;
        fillDepth();
        m_format->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { fillDepth(); });
        m_rate->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { update(); });
        m_depth->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { update(); });
        m_selOnly->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent&) { update(); });
        addButton("Cancel", false)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(false); });
        addButton(exportCopy ? "Export" : "Save", true)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) {
            if (m_format->GetSelection() == 2 && !FfmpegAvailable()) { wxBell(); return; }
            finish(true);
        });
        update();
        done();
    }
    ExportFormat format() const
    {
        ExportFormat f;
        const int fi = m_format->GetSelection();
        f.container = fi == 0 ? Container::Wav : fi == 1 ? Container::Flac : Container::Mp3;
        f.sampleRate = SupportedSampleRates()[size_t(std::max(0, m_rate->GetSelection()))];
        const int d = m_depth->GetSelection();
        if (f.container == Container::Mp3) {
            const auto& o = m_mp3Opts[size_t(std::clamp(d, 0, int(m_mp3Opts.size()) - 1))];
            f.mp3Kbps = o.first;
            f.mp3VbrQuality = o.second;
        }
        else f.sample = d == 0 ? SampleType::S16 : d == 1 ? SampleType::S24 : SampleType::F32;
        f.dither = m_dither->GetValue();
        return f;
    }
    std::string path() const
    {
        wxFileName fn(m_dir->GetValue(), m_name->GetValue());
        fn.SetExt(W(format().extension()));
        return fn.GetFullPath().utf8_string();
    }
    bool selectionOnly() const { return m_selOnly->IsShown() && m_selOnly->GetValue(); }
    bool accepted = false;

    void finish(bool ok) override
    {
        accepted = ok;
        DarkDialog::finish(ok);
    }

private:
    void fillDepth()
    {
        const int fi = m_format->GetSelection();
        const int prev = m_depth->GetSelection();
        m_depth->Clear();
        if (fi == 2) {
            m_depthLabel->SetLabel("Bit rate");
            for (size_t i = 0; i < m_mp3Opts.size(); ++i) {
                const auto& o = m_mp3Opts[i];
                wxString s = o.second >= 0 ? wxString::Format("Variable, V%d (about %d kbps)", o.second, o.first)
                                           : wxString::Format("%d kbps", o.first);
                if (int(i) == m_mp3Own) s += " - same as the file";
                m_depth->Append(s);
            }
            m_depth->SetSelection(std::clamp(m_mp3Init, 0, int(m_mp3Opts.size()) - 1));
        } else {
            m_depthLabel->SetLabel("Bit depth");
            m_depth->Append("16-bit integer (CD)");
            m_depth->Append("24-bit integer");
            if (fi == 0) m_depth->Append("32-bit float (keeps levels above 0 dBFS)");
            int sel = m_initDepth >= 0 ? m_initDepth : prev;
            m_initDepth = -1;
            if (sel < 0 || sel >= int(m_depth->GetCount())) sel = std::min(1, int(m_depth->GetCount()) - 1);
            m_depth->SetSelection(sel);
        }
        update();
    }
    void update()
    {
        const ExportFormat f = format();
        m_ext->SetLabel("." + W(f.extension()));
        m_dither->Enable(f.container != Container::Mp3 && f.sample != SampleType::F32);
        int64_t frames = m_ed->length();
        if (selectionOnly()) frames = m_ed->selB() - m_ed->selA();
        const double mb = EstimateBytes(frames, m_ed->sampleRate(), f) / 1e6;
        m_size->SetLabel(wxString::Format("Estimated file size: %.2f MB%s", mb, f.container == Container::Flac ? " (approx.)" : ""));
        float pl, pr;
        MeasurePeak(m_ed->audio()->samples.data(), m_ed->length(), pl, pr);
        wxString note = W(f.describe()) + ", stereo.";
        if (std::max(pl, pr) > 1.0f && !(f.container == Container::Wav && f.sample == SampleType::F32))
            note += wxString::Format("  The audio peaks at %+.1f dBFS: this format clips everything above 0 dBFS "
                                     "(choose WAV 32-bit float to keep it, or Normalize first).", GainToDb(std::max(pl, pr)));
        else if (f.container == Container::Mp3)
            note += "  MP3 is lossy: keep a WAV or FLAC if you plan to edit again.";
        m_note->SetLabel(note);
        m_note->Wrap(FromDIP(520));
        Layout();
        Fit();
    }

    Editor* m_ed;
    bool m_export;
    wxTextCtrl* m_name;
    wxStaticText* m_ext;
    wxTextCtrl* m_dir;
    wxChoice* m_format;
    wxChoice* m_rate;
    wxChoice* m_depth;
    wxStaticText* m_depthLabel;
    ui::Switch* m_dither;
    ui::Switch* m_selOnly;
    wxStaticText* m_size;
    wxStaticText* m_note;
    int m_initDepth = -1;
    std::vector<std::pair<int, int>> m_mp3Opts;   // (kbps, VBR quality or -1)
    int m_mp3Own = -1, m_mp3Init = 0;
};

// First Save over the original file: confirm, offer a backup.
class OverwriteDialog : public DarkDialog {
public:
    OverwriteDialog(wxWindow* parent, Editor* ed) : DarkDialog(parent, "Save")
    {
        const wxFileName fn(W(ed->path()));
        body()->Add(Label(this, "Save over " + fn.GetFullName() + "?", pal::text, ui::Type::Title), 0, wxBOTTOM, FromDIP(8));
        wxString msg = "The file on disk is replaced by the edited audio (" + W(ed->defaultFormat().describe()) + ").";
        if (ed->defaultFormat().container == Container::Mp3)
            msg += "\nMP3 is re-encoded, which loses a little quality each time. Save As FLAC or WAV keeps it all.";
        auto* m = Label(this, msg, pal::text2, ui::Type::Small);
        m->Wrap(FromDIP(460));
        body()->Add(m, 0, wxBOTTOM, FromDIP(14));
        backup = new ui::Switch(this, wxID_ANY, "Keep a backup of the original as \"" +
                                                    wxFileName(W(ed->backupPathFor(ed->path()))).GetFullName() + "\"");
        backup->SetValue(true);
        body()->Add(backup, 0, wxBOTTOM, FromDIP(8));
        dontAsk = new ui::Switch(this, wxID_ANY, "Don't ask again");
        body()->Add(dontAsk, 0);
        addButton("Cancel", false)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(false); });
        addButton("Save", true)->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { finish(true); });
        done();
    }
    ui::Switch* backup;
    ui::Switch* dontAsk;
};

// Screenshots (--edit-show): a modeless dialog goes over the right part of the window (the side panel),
// so the waveform it acts on stays visible.
void placeForScreenshot(wxDialog* dlg)
{
    wxWindow* frame = dlg->GetParent();
    const wxRect fr(frame->ClientToScreen(wxPoint(0, 0)), frame->GetClientSize());
    const wxSize ds = dlg->GetSize();
    dlg->Move(std::max(fr.x, fr.GetRight() - ds.x - frame->FromDIP(28)), fr.y + std::max(frame->FromDIP(120), (fr.height - ds.y) / 2 - frame->FromDIP(40)));
}

} // namespace

// ---------------------------------------------------------------- controller

EditController::EditController(MainFrame* frame, Editor* ed) : m_frame(frame), m_ed(ed)
{
    PracticePanel* pp = frame->practice();
    m_bar = new EditBar(pp, this, ed);
    pp->setEditBar(m_bar);
    m_history = new HistoryPanel(pp->waveform(), ed);   // floats over the waveform (child: drawn and captured on top)
    m_history->Hide();
    m_history->onClose = [this] { toggleHistory(); };
    WaveformPanel* wave = pp->waveform();
    wave->SetWindowStyleFlag(wave->GetWindowStyleFlag() | wxCLIP_CHILDREN);
    // The Level control lives in the status strip under the waveform (a slot the waveform reserves), never over it.
    wave->setStatusSlot(wave->FromDIP(118));
    m_level = new LevelControl(wave, ed);
    m_level->Hide();
    m_level->onApplied = [this](const wxString& msg) { report(true, msg); };
    wave->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { e.Skip(); m_frame->CallAfter([this] { m_level->place(); placeHistory(); }); });
    pp->Bind(wxEVT_SIZE, [this](wxSizeEvent& e) { e.Skip(); m_frame->CallAfter([this] { placeHistory(); }); });
    ed->addListener([this] { onChanged(); });
    AppContext::Get().addEditListener([this](const AudioDataPtr&, const AppContext::TrackEdit&) { m_level->place(); }, "level");

    m_frame->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent& e) {
        if (e.CanVeto() && !confirmDiscard("closing")) { e.Veto(); return; }
        e.Skip();
    });
    if (auto* cfg = wxConfigBase::Get()) m_lastDir = cfg->Read("edit/lastDir", "");
    onChanged();
}

bool EditController::historyShown() const { return m_history && m_history->IsShown(); }

void EditController::populateMenus(wxMenuBar* bar)
{
    // File: Save / Save As / Export after Open.
    m_fileMenu = bar->GetMenu(0);
    m_fileMenu->Insert(1, ID_Save, "&Save\tCtrl+S", "Save over the file (asks the first time)");
    m_fileMenu->Insert(2, ID_SaveAs, "Save &As...\tCtrl+Shift+S", "Write the edited audio to a new file and keep editing that file");
    m_fileMenu->Insert(3, ID_Export, "&Export...\tCtrl+Shift+E", "Write a copy (WAV, FLAC, MP3; any sample rate)");
    m_fileMenu->InsertSeparator(4);

    m_editMenu = new wxMenu;
    m_editMenu->Append(ID_Undo, "&Undo\tCtrl+Z");
    m_editMenu->Append(ID_Redo, "&Redo\tCtrl+Y");
    m_editMenu->AppendCheckItem(ID_History, "&History panel", "Every edit; click one to go back to it");
    m_editMenu->AppendSeparator();
    m_editMenu->Append(ID_Cut, "Cu&t\tCtrl+X");
    m_editMenu->Append(ID_Copy, "&Copy\tCtrl+C");
    m_editMenu->Append(ID_Paste, "&Paste\tCtrl+V", "At the playhead; replaces the selection if there is one");
    m_editMenu->Append(ID_PasteNew, "Paste to &New\tCtrl+Alt+V", "Start a new untitled song from the clipboard");
    m_editMenu->AppendSeparator();
    m_editMenu->Append(ID_Delete, "&Delete\tDel");
    m_editMenu->Append(ID_Crop, "C&rop\tCtrl+T", "Keep only the selection");
    m_editMenu->Append(ID_Silence, "Si&lence", "Replace the selection with silence (keeps the length)");
    m_editMenu->AppendSeparator();
    m_editMenu->Append(ID_SelectAll, "Select &All\tCtrl+A");
    m_editMenu->Append(ID_Deselect, "Deselect All\tCtrl+Shift+A");
    m_editMenu->Append(ID_LoopSel, "&Loop the Selection\tCtrl+L");
    m_editMenu->Append(ID_SelLoop, "Select the L&oop\tCtrl+Shift+L");
    m_editMenu->AppendCheckItem(ID_Link, "Dragging Also Sets the Loop", "Link the waveform selection to the practice loop");

    auto* fx = new wxMenu;
    fx->Append(ID_Amplify, "&Amplify...", "Change the level in dB, with live preview");
    fx->Append(ID_Normalize, "&Normalize...", "Bring the peak to a level");
    auto* fin = new wxMenu;
    fin->Append(ID_FadeInLin, "&Linear");
    fin->Append(ID_FadeInLog, "L&ogarithmic");
    fin->Append(ID_FadeInCos, "&Cosine (S-curve)");
    auto* fout = new wxMenu;
    fout->Append(ID_FadeOutLin, "&Linear");
    fout->Append(ID_FadeOutLog, "L&ogarithmic");
    fout->Append(ID_FadeOutCos, "&Cosine (S-curve)");
    fx->AppendSubMenu(fin, "Fade &In");
    fx->AppendSubMenu(fout, "Fade &Out");
    bar->Insert(1, m_editMenu, "&Edit");
    bar->Insert(2, fx, "Effe&cts");

    // Second Redo shortcut (as in most editors): a menu item shows one accelerator,
    // so Ctrl+Shift+Z goes through the frame's accelerator table to the same command.
    {
        wxAcceleratorEntry acc[1];
        acc[0].Set(wxACCEL_CTRL | wxACCEL_SHIFT, 'Z', ID_Redo);
        m_frame->SetAcceleratorTable(wxAcceleratorTable(1, acc));
    }
    auto on = [this](int id, std::function<void()> fn) { m_frame->Bind(wxEVT_MENU, [fn](wxCommandEvent&) { fn(); }, id); };
    on(ID_Undo, [this] { undo(); });
    on(ID_Redo, [this] { redo(); });
    on(ID_History, [this] { toggleHistory(); });
    on(ID_Cut, [this] { cut(); });
    on(ID_Copy, [this] { copy(); });
    on(ID_Paste, [this] { paste(); });
    on(ID_PasteNew, [this] { pasteToNew(); });
    on(ID_Delete, [this] {
        // The Sections list uses Del to remove a section: hand the key to it when it has the focus.
        wxWindow* f = wxWindow::FindFocus();
        // (round 8) Likewise the song list (Del removes a song from the list there).
        if (f && (wxDynamicCast(f, wxVListBox) || wxDynamicCast(f, wxTextCtrl) || f->GetName() == "songlist")) {
            wxKeyEvent ke(wxEVT_KEY_DOWN);
            ke.m_keyCode = WXK_DELETE;
            ke.SetEventObject(f);
            f->GetEventHandler()->ProcessEvent(ke);
            return;
        }
        del();
    });
    on(ID_Crop, [this] { crop(); });
    on(ID_Silence, [this] { silence(); });
    on(ID_SelectAll, [this] { selectAll(); });
    on(ID_Deselect, [this] { deselect(); });
    on(ID_LoopSel, [this] { loopSelection(); });
    on(ID_SelLoop, [this] { selectLoop(); });
    on(ID_Link, [this] { toggleLink(); });
    on(ID_Amplify, [this] { amplifyDialog(); });
    on(ID_Normalize, [this] { normalizeDialog(); });
    on(ID_FadeInLin, [this] { fade(true, FadeCurve::Linear); });
    on(ID_FadeInLog, [this] { fade(true, FadeCurve::Logarithmic); });
    on(ID_FadeInCos, [this] { fade(true, FadeCurve::Cosine); });
    on(ID_FadeOutLin, [this] { fade(false, FadeCurve::Linear); });
    on(ID_FadeOutLog, [this] { fade(false, FadeCurve::Logarithmic); });
    on(ID_FadeOutCos, [this] { fade(false, FadeCurve::Cosine); });
    on(ID_Save, [this] { save(); });
    on(ID_SaveAs, [this] { saveAsDialog(false); });
    on(ID_Export, [this] { saveAsDialog(true); });
    updateMenus();
}

void EditController::updateMenus()
{
    if (!m_editMenu) return;
    const bool has = m_ed->hasAudio(), sel = has && m_ed->hasSelection(), clip = has && m_ed->hasClipboard();
    m_editMenu->SetLabel(ID_Undo, W(m_ed->undoLabel()) + "\tCtrl+Z");
    m_editMenu->SetLabel(ID_Redo, W(m_ed->redoLabel()) + "\tCtrl+Y");
    m_editMenu->Enable(ID_Undo, m_ed->canUndo());
    m_editMenu->Enable(ID_Redo, m_ed->canRedo());
    m_editMenu->Check(ID_History, historyShown());
    for (int id : {ID_Cut, ID_Copy, ID_Crop, ID_LoopSel}) m_editMenu->Enable(id, sel);
    m_editMenu->Enable(ID_Delete, true);   // Del also reaches the Sections list
    m_editMenu->Enable(ID_Paste, clip);
    m_editMenu->Enable(ID_PasteNew, clip);
    for (int id : {ID_Silence, ID_SelectAll, ID_Deselect, ID_History, ID_Link}) m_editMenu->Enable(id, has);
    m_editMenu->Enable(ID_SelLoop, has && m_ed->loops()->hasRegion());
    m_editMenu->Check(ID_Link, m_ed->linkedToLoop());
    if (wxMenuBar* mb = m_frame->GetMenuBar()) {
        for (int id : {ID_Amplify, ID_Normalize, ID_FadeInLin, ID_FadeInLog, ID_FadeInCos, ID_FadeOutLin, ID_FadeOutLog, ID_FadeOutCos})
            mb->Enable(id, has);
        mb->Enable(ID_Save, has);
        mb->Enable(ID_SaveAs, has);
        mb->Enable(ID_Export, has);
    }
}

void EditController::onChanged()
{
    m_bar->refresh();
    if (m_history->IsShown()) m_history->refresh();
    updateMenus();
    if (m_ed->hasAudio()) m_level->place();
    else m_level->Hide();
    m_frame->refreshSongInfo();
}

void EditController::placeHistory()
{
    if (!m_history || !m_history->IsShown()) return;
    WaveformPanel* wave = m_frame->practice()->waveform();
    const wxRect area = wave->waveArea();
    const int w = m_frame->FromDIP(290), pad = m_frame->FromDIP(8);
    const int h = std::min(m_frame->FromDIP(400), area.height - 2 * pad);
    m_history->SetSize(area.GetRight() - w - pad, area.y + pad, w, h);
    m_history->Raise();
    m_history->refresh();
}

void EditController::toggleHistory(bool forceShow)
{
    const bool show = forceShow || !m_history->IsShown();
    m_history->Show(show);
    if (show) placeHistory();
    m_bar->refresh();
    updateMenus();
}

void EditController::report(bool ok, const wxString& what)
{
    if (ok) {
        if (!what.empty()) m_bar->toast(what, false);
        return;
    }
    wxString err = W(m_ed->lastError());
    if (!err.empty()) err[0] = wxToupper(err[0]);
    Log("edit: %s", m_ed->lastError().c_str());
    m_bar->toast(err, true);
}

void EditController::run(int id)
{
    switch (id) {
    case EditBar::Cut: cut(); break;
    case EditBar::Copy: copy(); break;
    case EditBar::Paste: paste(); break;
    case EditBar::Delete: del(); break;
    case EditBar::Crop: crop(); break;
    case EditBar::Undo: undo(); break;
    case EditBar::Redo: redo(); break;
    case EditBar::History: toggleHistory(); break;
    case EditBar::Amplify: amplifyDialog(); break;
    case EditBar::Normalize: normalizeDialog(); break;
    case EditBar::FadeIn: fade(true, FadeCurve::Linear); break;
    case EditBar::FadeOut: fade(false, FadeCurve::Linear); break;
    case EditBar::LoopSel: loopSelection(); break;
    case EditBar::SelLoop: selectLoop(); break;
    case EditBar::Link: toggleLink(); break;
    case EditBar::Save: save(); break;
    default: break;
    }
}

void EditController::cut() { report(m_ed->cut()); }
void EditController::copy()
{
    const bool ok = m_ed->copy();
    report(ok, ok ? wxString::Format("Copied %.3f s", FramesToSeconds(m_ed->clipboardFrames())) : wxString());
}
void EditController::paste() { report(m_ed->paste()); }
void EditController::pasteToNew()
{
    if (!m_ed->hasClipboard()) { report(m_ed->pasteToNew()); return; }
    if (!confirmDiscard("starting a new song")) return;
    report(m_ed->pasteToNew());
}
void EditController::del() { report(m_ed->deleteSelection()); }
void EditController::crop() { report(m_ed->crop()); }
void EditController::silence() { report(m_ed->silence()); }
void EditController::selectAll() { m_ed->selectAll(); }
void EditController::deselect() { m_ed->setSelection(0, 0); }
void EditController::fade(bool in, FadeCurve c) { report(m_ed->fade(in, c)); }
void EditController::loopSelection() { report(m_ed->loopSelection(), "The selection is the loop now"); }
void EditController::selectLoop() { report(m_ed->selectLoop()); }
void EditController::toggleLink()
{
    m_ed->setLinkedToLoop(!m_ed->linkedToLoop());
    m_bar->toast(m_ed->linkedToLoop() ? "Dragging on the waveform now also sets the loop"
                                      : "Dragging on the waveform selects for editing; the loop stays", false);
}

void EditController::undo()
{
    if (auto* t = wxDynamicCast(wxWindow::FindFocus(), wxTextCtrl)) { t->Undo(); return; }
    report(m_ed->undo());
}
void EditController::redo()
{
    if (auto* t = wxDynamicCast(wxWindow::FindFocus(), wxTextCtrl)) { t->Redo(); return; }
    report(m_ed->redo());
}

void EditController::amplifyDialog(double initialDb, bool modeless, const double* rightDb)
{
    if (!m_ed->hasAudio()) return;
    auto* dlg = new AmplifyDialog(m_frame, m_ed, initialDb);
    if (rightDb) dlg->setUnlinked(initialDb, *rightDb);
    if (modeless) { m_modeless = dlg; placeForScreenshot(dlg); dlg->Show(); return; }
    dlg->ShowModal();
    dlg->Destroy();
}

void EditController::normalizeDialog(bool modeless)
{
    if (!m_ed->hasAudio()) return;
    auto* dlg = new NormalizeDialog(m_frame, m_ed);
    if (modeless) { m_modeless = dlg; placeForScreenshot(dlg); dlg->Show(); return; }
    dlg->ShowModal();
    dlg->Destroy();
}

bool EditController::saveTo(const std::string& path, const ExportFormat& f, bool changeDoc, bool selOnly)
{
    if (wxFileExists(W(path)) && path != m_ed->path() && !m_quiet) {
        wxMessageDialog q(m_frame, wxFileName(W(path)).GetFullName() + " already exists. Replace it?", changeDoc ? "Save As" : "Export",
                          wxYES_NO | wxNO_DEFAULT | wxICON_WARNING);
        q.SetYesNoLabels("Replace", "Cancel");
        if (q.ShowModal() != wxID_YES) return false;
    }
    wxBusyCursor busy;
    const bool ok = m_ed->saveAs(path, f, changeDoc, selOnly);
    if (ok) {
        m_lastDir = wxFileName(W(path)).GetPath();
        if (auto* cfg = wxConfigBase::Get()) cfg->Write("edit/lastDir", m_lastDir);
        wxString msg = (changeDoc ? "Saved " : "Exported ") + wxFileName(W(path)).GetFullName();
        if (m_ed->lastWrite().clippedSamples > 0) msg += wxString::Format(" (%lld samples clipped)", static_cast<long long>(m_ed->lastWrite().clippedSamples));
        report(true, msg);
    } else {
        report(false);
        if (!m_quiet) wxMessageBox("Could not write the file:\n" + W(m_ed->lastError()), "RiffRider", wxOK | wxICON_ERROR, m_frame);
    }
    return ok;
}

void EditController::save()
{
    if (!m_ed->hasAudio()) return;
    bool needsSaveAs = false;
    if (m_ed->path().empty() || !m_ed->fileFormat().writable ||
        (m_ed->defaultFormat().container == Container::Mp3 && !FfmpegAvailable())) {
        saveAsDialog(false);
        return;
    }
    bool backup = true;
    bool asked = false;
    if (auto* cfg = wxConfigBase::Get()) { cfg->Read("edit/overwriteConfirmed", &asked, false); cfg->Read("edit/backup", &backup, true); }
    if (!asked && !m_quiet) {
        OverwriteDialog dlg(m_frame, m_ed);
        if (dlg.ShowModal() != wxID_OK) return;
        backup = dlg.backup->GetValue();
        if (auto* cfg = wxConfigBase::Get()) {
            cfg->Write("edit/backup", backup);
            if (dlg.dontAsk->GetValue()) cfg->Write("edit/overwriteConfirmed", true);
            cfg->Flush();
        }
    }
    wxBusyCursor busy;
    if (m_ed->save(backup, &needsSaveAs)) {
        wxString msg = "Saved " + W(m_ed->displayName());
        if (m_ed->lastWrite().clippedSamples > 0) msg += wxString::Format(" (%lld samples clipped)", static_cast<long long>(m_ed->lastWrite().clippedSamples));
        report(true, msg);
    } else if (needsSaveAs) {
        saveAsDialog(false);
    } else {
        report(false);
        if (!m_quiet) wxMessageBox("Could not save:\n" + W(m_ed->lastError()), "RiffRider", wxOK | wxICON_ERROR, m_frame);
    }
}

void EditController::saveAsDialog(bool exportCopy, bool modeless, const ExportFormat* initial)
{
    if (!m_ed->hasAudio()) return;
    auto* dlg = new SaveAsDialog(m_frame, m_ed, exportCopy, m_lastDir, initial);
    if (modeless) { m_modeless = dlg; placeForScreenshot(dlg); dlg->Show(); return; }
    dlg->ShowModal();
    if (dlg->accepted) saveTo(dlg->path(), dlg->format(), !exportCopy, dlg->selectionOnly());
    dlg->Destroy();
}

bool EditController::confirmDiscard(const wxString& action)
{
    if (!m_ed->modified() || m_quiet) return true;
    wxMessageDialog q(m_frame, "Save your edits to " + W(m_ed->displayName()) + " before " + action + "?", "RiffRider",
                      wxYES_NO | wxCANCEL | wxYES_DEFAULT | wxICON_QUESTION);
    q.SetExtendedMessage("Your edits are only in memory until you save them.");
    q.SetYesNoCancelLabels("Save", "Don't Save", "Cancel");
    const int r = q.ShowModal();
    if (r == wxID_CANCEL) return false;
    if (r == wxID_NO) return true;
    save();
    return !m_ed->modified();
}

bool EditController::finishModeless(bool apply)
{
    auto* d = dynamic_cast<DarkDialog*>(m_modeless);
    m_modeless = nullptr;
    if (!d) return false;
    d->finish(apply);
    return true;
}

bool EditController::showForScreenshot(const std::string& whatIn)
{
    std::string what = whatIn, arg;
    if (auto c = what.find(':'); c != std::string::npos) { arg = what.substr(c + 1); what = what.substr(0, c); }
    const double v = arg.empty() ? 0.0 : std::atof(arg.c_str());
    if (what == "menu" || what == "effects-menu" || what == "file-menu") {
#ifdef __WXMSW__
        const WPARAM key = what == "menu" ? 'e' : what == "file-menu" ? 'f' : 'c';
        m_frame->Raise();
        m_frame->CallAfter([this, key] {
            ::SetForegroundWindow(static_cast<HWND>(m_frame->GetHWND()));
            ::PostMessage(static_cast<HWND>(m_frame->GetHWND()), WM_SYSCOMMAND, SC_KEYMENU, key);
        });
        Log("edit-show: opening the %s menu", what == "menu" ? "Edit" : what == "file-menu" ? "File" : "Effects");
        return true;
#else
        return false;
#endif
    }
    if (what == "amplify" && arg.find('/') != std::string::npos) {
        const double r = std::atof(arg.c_str() + arg.find('/') + 1);
        amplifyDialog(v, true, &r);
        Log("edit-show: Amplify dialog, Link off (L %+.1f / R %+.1f dB preview)", v, r);
        return true;
    }
    if (what == "amplify") { amplifyDialog(arg.empty() ? 3.0 : v, true); Log("edit-show: Amplify dialog (%+.1f dB preview)", arg.empty() ? 3.0 : v); return true; }
    if (what == "normalize") { normalizeDialog(true); return true; }
    if (what == "history") { toggleHistory(true); return true; }
    if (what == "save-as" || what == "export") {
        ExportFormat f;
        const bool have = !arg.empty() && ParseFormatName(arg, f);
        if (!arg.empty() && !have) return false;
        saveAsDialog(what == "export", true, have ? &f : nullptr);
        return true;
    }
    if (what == "level" || what == "hud") {   // "hud": its old name
        m_level->place();
        m_ed->beginPreview();
        m_level->setValue(arg.empty() ? 4.5 : v, true);
        return true;
    }
    return false;
}

} // namespace rm
