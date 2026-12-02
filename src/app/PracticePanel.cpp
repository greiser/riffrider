#include "app/PracticePanel.h"
#include "app/AppContext.h"
#include "isolate/IsolatePanel.h"
#include "loop/LoopControls.h"
#include "stems/StemsPanel.h"
#include "stretch/SpeedControl.h"
#include "ui/Shell.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "waveform/WaveformPanel.h"

#include <wx/config.h>
#include <wx/sizer.h>

#include <algorithm>

namespace rm {

namespace {
constexpr int kSectionRowsDip = 84;   // the Sections list showing two rows whole
}

PracticePanel::PracticePanel(wxWindow* parent) : wxPanel(parent)
{
    SetBackgroundColour(ui::C(ui::pal::bg0));
    auto& app = AppContext::Get();
    m_wave = new WaveformPanel(this);
    // LoopControls must be a direct child (it creates the lane and side panel as siblings).
    m_loop = new LoopControls(this, m_wave);
    m_empty = new ui::EmptyState(this);
    m_empty->onOpen = [this] { if (onOpenRequest) onOpenRequest(); };

    // Guitar focus strip, right of the edit toolbar.
    m_focusStrip = new wxPanel(this);
    m_focusStrip->SetBackgroundColour(ui::C(ui::pal::bg0));
    m_focusCaption = new ui::Caption(m_focusStrip, "HEAR", ui::pal::text3);
    m_focus = new ui::Segmented(m_focusStrip, wxID_ANY,
                                {{"Full mix", ui::Icon::Sliders}, {"Guitar only", ui::Icon::Guitar}, {"Play along", ui::Icon::Guitar}});
    m_focus->SetToolTip("Guitar only: hear (and see) just the guitar part.  Play along: the band without the guitar, "
                        "so you play it.  G cycles these.");
    m_isolate = new ui::Button(m_focusStrip, wxID_ANY, "Split into stems", ui::Icon::Guitar, ui::Button::Kind::Secondary);
    m_isolate->SetToolTip("Split this song into stems on the Stems tab (once; cached afterwards)");
    {
        auto* fs = new wxBoxSizer(wxHORIZONTAL);
        fs->Add(m_focusCaption, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(10));
        fs->Add(m_focus, 0, wxALIGN_CENTER_VERTICAL);
        fs->Add(m_isolate, 0, wxALIGN_CENTER_VERTICAL);
        m_focusStrip->SetSizer(fs);
    }
    m_focus->Bind(wxEVT_RADIOBUTTON, [this](wxCommandEvent&) {
        static const char* ids[] = {"full", "guitar-only", "no-guitar"};
        if (m_stems) m_stems->setFocus(ids[std::clamp(m_focus->GetSelection(), 0, 2)]);
        updateFocusStrip();
    });
    m_isolate->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { if (onShowStems) onShowStems(); });

    // Isolate piece: the "Tune in" toggle in the tool row (round 13; "Isolate solo" before), its panel under the waveform.
    m_isoPanel = new isolate::IsolatePanel(this);
    m_isoPanel->Hide();
    m_isoBtn = new ui::Button(this, wxID_ANY, "Tune in", ui::Icon::Sliders, ui::Button::Kind::Toggle);
    m_isoBtn->SetToolTip("Tune in to any sound: draw a box on a map of the sound around the frequencies and stereo position "
                         "you want to hear, then move and shape it by ear; the rest is turned down (I)");
    m_isoBtn->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { toggleIsolate(); });
    m_isoPanel->onClose = [this] { showIsolate(false); };
    m_isoPanel->onChanged = [this] { if (m_isoBtn) m_isoBtn->setChecked(isolateShown() && m_isoPanel->isOn()); };
    m_isoPanel->onLayoutWanted = [this] { fitIsolate(); Layout(); };

    const int pad = FromDIP(ui::sp::l);
    auto* content = new wxBoxSizer(wxVERTICAL);
    // One tool row: the edit toolbar (setEditBar inserts it here) + the guitar focus strip. The loop has no
    // toolbar of its own: loop on/off, Snap, Loop tools and Save as section are in the LOOP RANGE card.
    auto* top = new wxBoxSizer(wxHORIZONTAL);
    top->AddStretchSpacer();
    top->Add(m_isoBtn, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    top->Add(m_focusStrip, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
    m_topRow = top;
    m_topItem = content->Add(top, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad);
    m_topGap = content->AddSpacer(FromDIP(10));
    // Loop piece: bar/section lane directly above the waveform (shared x axis), sections panel at the right.
    auto* waveCol = new wxBoxSizer(wxVERTICAL);
    m_waveCol = waveCol;
    // Round 8 iteration 2: the guitar focus strip's own row (when it fits neither the tool row nor the column)
    // sits at the top of the waveform's column, so the right column keeps its full height.
    m_stripRow = new wxBoxSizer(wxHORIZONTAL);
    waveCol->Add(m_stripRow, 0, wxEXPAND | wxBOTTOM, 0);
    waveCol->Add(m_loop->lane(), 0, wxEXPAND);
    waveCol->Add(m_wave, 1, wxEXPAND);
    waveCol->Add(m_isoPanel, 0, wxEXPAND | wxTOP, FromDIP(8));
    auto* body = new wxBoxSizer(wxHORIZONTAL);
    m_body = body;
    body->Add(waveCol, 1, wxEXPAND);
    m_sideCol = new wxBoxSizer(wxVERTICAL);
    m_sideCol->Add(m_loop->sidePanel(), 1, wxEXPAND);
    body->Add(m_sideCol, 0, wxEXPAND | wxLEFT, pad);
    m_bodyItem = content->Add(body, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
    m_content = content;

    auto* s = new wxBoxSizer(wxVERTICAL);
    s->Add(content, 1, wxEXPAND);
    s->Add(m_empty, 1, wxEXPAND);
    SetSizer(s);

    m_wave->onSeek = [](int64_t f) { AppContext::Get().engine().seek(f); };
    Bind(wxEVT_SIZE, [this](wxSizeEvent& e) {
        e.Skip();
        CallAfter([this] {
            if (m_isoPanel && m_isoPanel->IsShown()) { fitIsolate(); Layout(); }
            placeFocusStrip();
        });
    });

    app.addTrackListener([this](const AudioDataPtr& audio, const std::string&) {
        m_track = audio;
        m_waveGuitar = false;
        m_wave->setPeakColor(wxColour());
        m_wave->setAudio(audio);
        showEmpty(!audio);
        tick();
    });
    // Edited audio (edit piece): same song, so keep view, selection and loop; the peaks update in place.
    app.addEditListener([this](const AudioDataPtr& audio, const AppContext::TrackEdit& e) {
        m_track = audio;
        if (m_waveGuitar) { m_waveGuitar = false; m_wave->setPeakColor(wxColour()); }
        m_wave->replaceAudio(audio, e.pieces.empty() ? nullptr : &e.pieces, e.hasKeep ? &e.keep : nullptr);
        m_wave->setPlayhead(AppContext::Get().engine().position());
        updateFocusStrip();
    }, "waveform");
    if (auto* c = wxConfigBase::Get()) c->Read("/layout/rightColumn", &m_sideShown, false);
    showEmpty(true);
}

wxWindow* PracticePanel::sideToggle() const { return m_sideBtn; }

void PracticePanel::setSideToggle(ui::Button* b)
{
    m_sideBtn = b;
    if (b) b->setChecked(m_sideShown);
}

void PracticePanel::showSideColumn(bool show, bool persist)
{
    if (m_focusMode) {
        // Focus mode: brought back (or hidden again) for now; the normal layout's choice stays as it was.
        if (m_sideBtn) m_sideBtn->setChecked(show);
        if (show == m_peekSide) return;
        m_peekSide = show;
    } else {
        if (persist) if (auto* c = wxConfigBase::Get()) { c->Write("/layout/rightColumn", show); c->Flush(); }
        if (m_sideBtn) m_sideBtn->setChecked(show);
        if (show == m_sideShown) return;
        m_sideShown = show;
    }
    applySideVisible();
    if (onSideColumnChanged) onSideColumnChanged(show);
}

void PracticePanel::applySideVisible()
{
    const bool show = sideColumnVisible();
    if (m_sideBtn) m_sideBtn->setChecked(show);
    if (m_track) {
        m_body->Show(m_sideCol, show, true);
        if (m_stripWhere == 1) m_stripWhere = -1;   // re-place the focus strip (it may sit in the column)
        m_shownState = -1;
        updateFocusStrip();
    }
    placeFocusStrip();
    Layout();
    if (show) CallAfter([this] { Layout(); m_loop->sidePanel()->Layout(); m_loop->sidePanel()->Refresh(); });
}

void PracticePanel::setFocusMode(bool on)
{
    if (on == m_focusMode) return;
    const bool sideBefore = sideColumnVisible();
    m_focusMode = on;
    m_peekSide = m_peekTools = m_peekView = false;   // focus mode always starts with everything put away
    applyFocusLayout();
    if (sideColumnVisible() != sideBefore) applySideVisible();
    else if (m_sideBtn) m_sideBtn->setChecked(sideColumnVisible());
}

void PracticePanel::showTools(bool show)
{
    if (!m_focusMode || show == m_peekTools) return;
    m_peekTools = show;
    applyFocusLayout();
    if (onFocusPiecesChanged) onFocusPiecesChanged();
}

void PracticePanel::showViewControls(bool show)
{
    if (!m_focusMode || show == m_peekView) return;
    m_peekView = show;
    applyFocusLayout();
    if (onFocusPiecesChanged) onFocusPiecesChanged();
}

// Margins, the tool row and the waveform's status strip for the current mode (the right column: applySideVisible).
void PracticePanel::applyFocusLayout()
{
    const int p = m_focusMode ? FromDIP(6) : FromDIP(ui::sp::l);
    const bool tools = toolsVisible();
    if (m_topItem) m_topItem->SetBorder(p);
    if (m_bodyItem) {
        m_bodyItem->SetFlag(wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM | (tools ? 0 : wxTOP));
        m_bodyItem->SetBorder(p);
    }
    if (m_track) {
        m_content->Show(m_topRow, tools);
        if (m_topGap) m_topGap->Show(tools);
    }
    m_wave->setStatusHidden(!viewControlsVisible());
    if (m_stripWhere != 0) m_stripWhere = -1;   // the guitar focus strip goes back to the tool row (hidden with it)
    m_shownState = -1;
    updateFocusStrip();
    placeFocusStrip();
    Layout();
}

// The guitar focus strip shows while there is a song, except in a hidden tool row.
void PracticePanel::syncStripShown()
{
    // Round 10 iteration 2: in a short window (the Isolate panel compact, 1280x720) with the Isolate panel open, a strip
    // that would need a row of its own under the tool row gives way: the waveform keeps its lanes (the i1 verifier: 53 px
    // with the stems loaded), and the panel's own stem switch plays the guitar from its stem meanwhile. Closing the panel
    // or a taller window brings it back; the Stems tab keeps its own controls.
    const bool isoShort = m_stripWhere == 2 && isolateShown() && m_isoPanel->compact() && !m_isoPanel->bigMap();
    const bool want = m_shownState > 0 && (m_stripWhere != 0 || toolsVisible()) && !isoShort && !m_shownIsoOwns;
    if (m_focusStrip->IsShown() != want) m_focusStrip->Show(want);
    if (wxSizerItem* it = m_waveCol ? m_waveCol->GetItem(m_stripRow) : nullptr) it->SetBorder(m_stripWhere == 2 && want ? FromDIP(8) : 0);
}

void PracticePanel::setEditBar(wxWindow* bar)
{
    if (!bar || !m_topRow) return;
    // Replaces the stretch spacer at the left of the tool row.
    m_topRow->Remove(0);
    m_topRow->Insert(0, bar, 1, wxALIGN_CENTER_VERTICAL);
    m_editBar = bar;
    showEmpty(!m_track);   // a window added after showEmpty(true) would otherwise show over the empty state
}

void PracticePanel::showEmpty(bool empty)
{
    GetSizer()->Show(m_content, !empty, true);
    if (!empty && !sideColumnVisible()) m_body->Show(m_sideCol, false, true);   // round 8: the right column on request only
    if (!empty && !toolsVisible()) {   // focus mode: the tool row stays put away
        m_content->Show(m_topRow, false);
        if (m_topGap) m_topGap->Show(false);
    }
    if (m_isoPanel) m_isoPanel->Show(!empty && m_isoWanted);   // the recursive Show above showed it
    fitIsolate();                                                // ... and its compact-hidden captions
    GetSizer()->Show(m_empty, empty);
    m_shownState = -1;            // Show(..., recursive) just showed every strip child: re-apply
    updateFocusStrip();
    Layout();
}

// Width the tool row needs for the edit toolbar, Isolate solo and the guitar focus strip on one row. Round 8: the
// edit toolbar gives up its selection readout and labels first (it does so itself below ~820 DIP, readable from
// ~700), since the song list now shares the window's width; the strip then still fits in the row.
int PracticePanel::toolRowNeed() const
{
    const int pad = m_focusMode ? FromDIP(6) : FromDIP(ui::sp::l);
    const int stripW = m_focusCaption->GetBestSize().x + FromDIP(10) +
                       (m_focus->IsShown() ? m_focus->GetBestSize().x : m_isolate->GetBestSize().x);
    return FromDIP(700) + FromDIP(14) + stripW + 2 * pad + m_isoBtn->GetBestSize().x + FromDIP(14);
}

// The strip sits right of the edit toolbar when both fit on one row; in a narrow window it moves to the top
// of the side column (caption above the toggle), so the edit toolbar never gets squeezed. Round 8: when the
// side column is hidden, it gets its own short row under the tool row instead.
void PracticePanel::placeFocusStrip()
{
    if (!m_topRow || !m_sideCol || !m_stripRow) return;
    const int pad = m_focusMode ? FromDIP(6) : FromDIP(ui::sp::l);
    auto* fs = static_cast<wxBoxSizer*>(m_focusStrip->GetSizer());
    // Round 8 iteration 2: the column takes the strip only when it is tall enough to keep two section rows
    // readable under it (a 1280x720 window with the song list open is not); else the strip gets its own row.
    const bool sideShown = sideColumnVisible();
    bool columnRoom = false;
    if (sideShown) {
        const int bodyH = GetClientSize().y - m_topRow->CalcMin().y - 2 * pad - FromDIP(10);
        // the strip in the column: caption above the toggle / button
        const int stripH = m_focusCaption->GetBestSize().y + FromDIP(6) +
                           (m_focus->IsShown() ? m_focus->GetBestSize().y : m_isolate->GetBestSize().y);
        // the side panel's own minimum holds a 120-DIP Sections list; two rows are enough here
        const int sideNeed = m_loop->sidePanel()->GetBestSize().y - FromDIP(120) + FromDIP(kSectionRowsDip);
        columnRoom = bodyH >= sideNeed + stripH + FromDIP(10);
    }
    // Focus mode with the tool row put away: the strip stays in that row, hidden with it.
    const int where = !toolsVisible() || GetClientSize().x >= toolRowNeed() ? 0 : sideShown && columnRoom ? 1 : 2;
    if (where == m_stripWhere) { syncStripShown(); return; }
    if (m_stripWhere == 0) m_topRow->Detach(m_focusStrip);
    else if (m_stripWhere == 1) m_sideCol->Detach(m_focusStrip);
    else if (m_stripWhere == 2) m_stripRow->Detach(m_focusStrip);
    else { m_topRow->Detach(m_focusStrip); m_sideCol->Detach(m_focusStrip); m_stripRow->Detach(m_focusStrip); }
    m_stripWhere = where;
    if (where == 1) {
        m_sideCol->Insert(0, m_focusStrip, 0, wxEXPAND | wxBOTTOM, FromDIP(10));
        fs->SetOrientation(wxVERTICAL);
        fs->GetItem(m_focusCaption)->SetFlag(wxALIGN_LEFT | wxBOTTOM);
        fs->GetItem(m_focusCaption)->SetBorder(FromDIP(6));
    } else {
        if (where == 0) m_topRow->Insert(m_topRow->GetItemCount() - 1, m_focusStrip, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(14));
        else m_stripRow->Add(m_focusStrip, 0, wxALIGN_CENTER_VERTICAL);
        fs->SetOrientation(wxHORIZONTAL);
        fs->GetItem(m_focusCaption)->SetFlag(wxALIGN_CENTER_VERTICAL | wxRIGHT);
        fs->GetItem(m_focusCaption)->SetBorder(FromDIP(10));
    }
    syncStripShown();   // (also the strip row's gap)
    m_focusStrip->Layout();
    Layout();
    // The side panel lays out its children again at its final size (the strip just left or joined its column).
    CallAfter([this] {
        if (!sideColumnVisible()) return;
        m_loop->sidePanel()->Layout();
        m_loop->sidePanel()->Refresh();
    });
}

void PracticePanel::setStems(StemsPanel* s)
{
    m_stems = s;
    if (m_isoPanel) m_isoPanel->setStems(s);
}

// Integration (r5): the Isolate panel and the waveform share the column. The panel takes about a third
// of the height (at least its own minimum); in a short window (1280x720: ~560 DIP here) it switches to
// its compact layout, so the waveform keeps real lanes above the level strip (two-tier there).
// Re-fit on every resize, not only when the panel opens.
// Isolate round 7 iteration 5: the solo map's "Bigger map" hides the lane and the waveform, so the panel (the map)
// takes the whole column; closing the panel or switching it off brings them back.
void PracticePanel::fitIsolate()
{
    // Round 13 iteration 2: in a short window (1280x720) the open Refine group stands beside the panel's tuning controls
    // (IsolatePanel::placeRefine), so the waveform, the ruler and the loop lane stay; only Bigger map takes the column
    // (round 12 gave the open Refine group the waveform's room too).
    const int ch = GetClientSize().y;
    const bool shortWin = ch < FromDIP(640);
    const bool big = m_isoPanel && m_isoPanel->IsShown() && m_isoPanel->bigMap() && m_track;
    if (m_wave && m_wave->IsShown() == big) {
        m_wave->Show(!big);
        m_loop->lane()->Show(!big);
    }
    if (!m_isoPanel || !m_isoPanel->IsShown()) { if (m_focusStrip && m_stripRow) syncStripShown(); return; }
    m_isoPanel->setCompact(shortWin && !m_isoPanel->bigMap());
    if (m_focusStrip && m_stripRow) syncStripShown();   // round 10 iteration 2: a short window gives the strip's row to the waveform
    m_isoPanel->SetMinSize(wxSize(-1, -1));
    const int h = big ? std::max(FromDIP(200), m_isoPanel->GetBestSize().y) : std::max(m_isoPanel->GetBestSize().y, ch * 33 / 100);
    m_isoPanel->SetMinSize(wxSize(-1, h));
    if (m_waveCol) {   // the panel stretches into the column while the waveform is hidden
        if (wxSizerItem* it = m_waveCol->GetItem(m_isoPanel)) it->SetProportion(big ? 1 : 0);
    }
}

bool PracticePanel::isolateShown() const { return m_isoPanel && m_isoPanel->IsShown(); }

void PracticePanel::showIsolate(bool show)
{
    if (!m_isoPanel) return;
    if (show && !m_track) return;
    m_isoPanel->setOn(show);
    m_isoWanted = show;
    if (show != m_isoPanel->IsShown()) {
        m_isoPanel->Show(show);
        if (!show && m_wave && !m_wave->IsShown()) { m_wave->Show(); m_loop->lane()->Show(); }   // after a Bigger map
        updateFocusStrip();   // round 10: Isolate's own separation control replaces the tool row's while it is open
        fitIsolate();
        Layout();
        if (show) m_isoPanel->analyzeNow();
        if (onIsolateShown) onIsolateShown();
    }
    m_isoBtn->setChecked(show);
}

void PracticePanel::togglePlay()
{
    auto& e = AppContext::Get().engine();
    if (!AppContext::Get().track()) return;
    if (e.isPlaying()) e.pause();
    else {
        if (e.position() >= e.length()) e.seek(0);
        e.play();
    }
    tick();
}

void PracticePanel::stop()
{
    AppContext::Get().engine().stop();
    tick();
}

void PracticePanel::tick()
{
    m_wave->setPlayhead(AppContext::Get().engine().position());
    updateFocusStrip();
}

// Swap what the waveform draws (same timeline, so view, playhead and loop stay put).
void PracticePanel::showWaveOf(const AudioDataPtr& audio, bool guitar)
{
    if (!audio || guitar == m_waveGuitar) return;
    const int64_t vs = m_wave->viewStart(), ve = m_wave->viewEnd();
    m_wave->setPeakColor(guitar ? StemMixerView::StemColor("guitar") : wxColour());
    m_wave->setAudio(audio);
    m_wave->setView(vs, ve);
    m_wave->setPlayhead(AppContext::Get().engine().position());
    if (m_loop->hasRegion()) m_wave->setLoopOverlay(m_loop->loopA(), m_loop->loopB(), m_loop->enabled());
    m_waveGuitar = guitar;
}

void PracticePanel::updateFocusStrip()
{
    if (!m_stems) return;
    // 0 = no song, 1 = stems ready (toggle), 2 = not separated / busy (button)
    using P = StemsPanel::Phase;
    const bool ready = m_stems->guitarReady();
    // Round 13 (startup): stems found in the cache and still loading already get the toggle's place (shown without a
    // selection and not clickable until they are loaded), so the tool row keeps its layout when they arrive.
    const bool loadingCached = !ready && m_stems->phase() == P::Loading && !m_stems->stemsStale();
    // ... and so do stems the song list knows this song has while the cache is still being looked up (the hint)
    const bool hinted = !ready && m_stems->phase() == P::Hashing && !m_stems->stemsStale() && m_stemsHint &&
                        !m_stemsHintPath.empty() && m_stemsHintPath == AppContext::Get().trackPath();
    const int state = !m_track ? 0 : ready || loadingCached || hinted ? 1 : 2;
    wxString isolate = m_stems->stemsStale() ? "Stems out of date - re-split" : "Split into stems";
    switch (m_stems->phase()) {
    case P::Separating:
        isolate = wxString::Format("Separating stems  %d%%", int(m_stems->separationProgress() * 100));
        break;
    // Right after an edit the edited audio is being identified, but the stems are already known
    // to be out of date: keep saying so (as the Stems tab does) instead of flashing "Loading".
    case P::Hashing: if (!m_stems->stemsStale()) isolate = "Loading stems..."; break;
    case P::Loading: isolate = "Loading stems..."; break;
    case P::Failed: isolate = "Stems: see the Stems tab"; break;
    default: break;
    }
    const std::string focus = ready ? m_stems->focus() : std::string();
    if (m_focus->IsEnabled() != ready) m_focus->Enable(ready);
    // Round 10 ("iso-stem"): while the Isolate panel is open without the stems, its own one separation control (with the
    // line that a clean guitar needs the stems) is the way to split the song; the tool row's button gives way to it, so a
    // first-time player never sees two separation controls.
    const bool isoOwns = state == 2 && isolateShown();
    if (state == m_shownState && focus == m_shownFocus && isolate == m_shownIsolate && isoOwns == m_shownIsoOwns) return;
    const bool relayout = state != m_shownState || isolate.length() != m_shownIsolate.length() || isoOwns != m_shownIsoOwns;
    m_shownIsoOwns = isoOwns;
    m_shownState = state;
    m_shownFocus = focus;
    m_shownIsolate = isolate;

    syncStripShown();
    m_focus->Show(state == 1);
    m_isolate->Show(state == 2);   // (round 10 iteration 2: the whole strip hides while the Isolate panel owns the separation, syncStripShown)
    m_isolate->SetLabel(isolate);
    if (state == 1) {
        m_focus->SetSelection(focus == "guitar-only" ? 1 : focus == "no-guitar" ? 2 : focus == "full" ? 0 : -1);
        // Guitar only: the waveform below turns the Stems tab's guitar color and shows the stem.
        m_focusCaption->SetLabel(focus == "guitar-only" ? wxString("SHOWING THE GUITAR STEM") : wxString("HEAR"));
        const wxColour gc = StemMixerView::StemColor("guitar");
        m_focusCaption->setColor(focus == "guitar-only" ? ui::Rgb{gc.Red(), gc.Green(), gc.Blue()} : ui::pal::text3);
    } else {
        m_focusCaption->SetLabel(state == 2 ? "STEMS" : "");
        m_focusCaption->setColor(ui::pal::text3);
    }

    // Guitar only: draw the guitar stem in the Practice waveform (same length and timeline as the song).
    AudioDataPtr guitar;
    if (focus == "guitar-only") {
        if (auto mx = m_stems->mixer()) {
            for (int i = 0; i < mx->stemCount(); ++i)
                if (mx->name(i) == "guitar" && mx->stemOffset() == 0 && m_track && mx->stem(i) &&
                    mx->stem(i)->frames() == m_track->frames())
                    guitar = mx->stem(i);
        }
    }
    if (guitar) showWaveOf(guitar, true);
    else if (m_waveGuitar) showWaveOf(m_track, false);

    (void)relayout;
    m_focusStrip->Layout();
    Layout();
    placeFocusStrip();
    if (onToolRowChanged) onToolRowChanged();
}

} // namespace rm
