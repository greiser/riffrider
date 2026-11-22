#include "countin/CountInControls.h"
#include "app/AppContext.h"
#include "countin/CountIn.h"
#include "loop/LoopControls.h"
#include "ui/Shell.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"
#include "waveform/WaveformPanel.h"

#include <wx/dc.h>
#include <wx/graphics.h>
#include <wx/sizer.h>

#include <algorithm>
#include <cmath>
#include <memory>

namespace rm {

CountInControls::CountInControls(ui::TransportBar* transport, LoopControls* loop, WaveformPanel* wave)
    : m_transport(transport), m_loop(loop), m_wave(wave), m_timer(this)
{
    auto& ci = CountIn::Get();
    AppContext::Get().engine().setCountIn(ci.generator());
    ci.generator()->setLoopStartQuery([this]() -> int64_t {
        return m_loop->enabled() && m_loop->hasRegion() ? m_loop->loopA() : -1;
    });
    m_transport->onCountIn = [this] { toggle(); };
    m_transport->onCountInMenu = [this](wxWindow* anchor) { showSettings(anchor); };
    m_wave->onPaintOverlay = [this](wxDC& dc, const wxRect& area) { paintOverlay(dc, area); };
    ci.addListener([this] { refreshTransport(); });
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { tick(); });
    m_timer.Start(15);
    refreshTransport();
}

CountInControls::~CountInControls()
{
    m_timer.Stop();
    CountIn::Get().generator()->setLoopStartQuery({});
    AppContext::Get().engine().setCountIn(nullptr);
}

void CountInControls::toggle()
{
    auto& ci = CountIn::Get();
    ci.setEnabled(!ci.settings().enabled);
}

void CountInControls::syncTempo()
{
    auto gen = CountIn::Get().generator();
    const auto& track = AppContext::Get().track();
    const bool ready = m_loop->analysisReady();
    const double bf = m_loop->beatFrames();
    const size_t nb = m_loop->bars().size();
    const int bpb = ready ? m_loop->analysis().beatsPerBar : 4;
    if (track.get() == m_fedTrack && bf == m_fedBeat && nb == m_fedBars && bpb == m_fedBpb) return;
    m_fedTrack = track.get();
    m_fedBeat = bf;
    m_fedBars = nb;
    m_fedBpb = bpb;
    gen->setTempo(bf, bpb, m_loop->bars(), m_loop->beats());
    refreshTransport();
}

void CountInControls::refreshTransport()
{
    auto& ci = CountIn::Get();
    auto gen = ci.generator();
    const CountInSettings& s = ci.settings();
    const auto& engine = AppContext::Get().engine();
    const int beat = m_lastBeat;
    const bool counting = beat >= 0;
    const double sp = engine.speed();
    const double bpm = gen->bpm();
    wxString label, tip;
    if (counting) {
        label = wxString::Format("%d / %d", beat + 1, std::max(1, gen->beats()));
    } else {
        label = wxString::FromUTF8(s.lengthLabel());
    }
    const wxString tempo = std::abs(sp - 1.0) < 1e-6
        ? wxString::Format("%.0f BPM", bpm)
        : wxString::Format("%.0f BPM (%.0f BPM at %.0f%%)", bpm * sp, bpm, sp * 100);
    if (s.enabled)
        tip = wxString::Format("Count-in on: %s at %s before playback. Click to turn it off (C); the arrow opens the settings.",
                               wxString::FromUTF8(s.lengthLabel()), tempo);
    else
        tip = "Count-in before playback (C): clicks on the song's own beats, at your practice speed, beat 1 of each bar accented. "
              "The arrow opens the settings.";
    m_transport->setCountIn(s.enabled, counting, label, tip);
}

void CountInControls::tick()
{
    syncTempo();
    // A count-in restarts the stretcher from a new, warmed-up one; build the next one here, off the audio thread.
    AppContext::Get().engine().maintain();
    auto gen = CountIn::Get().generator();
    gen->setLoopStart(m_loop->enabled() && m_loop->hasRegion() ? m_loop->loopA() : -1);
    const auto& engine = AppContext::Get().engine();
    int beat = gen->currentBeat();
    if (!gen->previewing()) {
        // (integration) The beat being HEARD: with render-ahead the clicks are generated up to the FIFO
        // target (60 ms) before the device plays them, so the generator's own beat would run ahead.
        const int64_t heard = engine.countInHeard();
        beat = heard >= 0 ? std::min(gen->clickAt(heard > 0 ? heard - 1 : 0), std::max(1, gen->beats()) - 1) : -1;
    }
    // A live countdown only while playing (a paused count-in is dropped).
    if (beat >= 0 && !engine.isPlaying() && engine.countInRemaining() > 0) beat = -1;
    if (beat != m_lastBeat) {
        m_lastBeat = beat;
        refreshTransport();
        m_wave->Refresh(false);
    }
}

void CountInControls::paintOverlay(wxDC& dc, const wxRect& area)
{
    auto gen = CountIn::Get().generator();
    const int beat = m_lastBeat;                    // what tick() showed on the transport too
    if (beat < 0 || area.IsEmpty()) return;
    const int beats = std::max(1, gen->beats());
    std::unique_ptr<wxGraphicsContext> gc(ui::CreateGc(dc));
    if (!gc) return;

    const int dot = m_wave->FromDIP(12), gap = m_wave->FromDIP(10);
    const int dotsW = beats * dot + (beats - 1) * gap;
    const int w = std::max(m_wave->FromDIP(240), dotsW + m_wave->FromDIP(56));
    const int h = m_wave->FromDIP(176);
    const wxRect card(area.x + (area.width - w) / 2, area.y + (area.height - h) / 2, w, h);
    // Each click's beat of the bar on the song's own bar grid (entering on beat 3 in 4/4, 1 bar: 3 4 1 2).
    auto beatOfBar = [&](int i) { return gen->clickBeatOfBar(i) - 1; };
    const bool accent = gen->clickAccent(beat);
    const ui::Rgb tone = accent ? ui::pal::loop : ui::pal::accent;
    ui::FillRoundRect(gc.get(), card, m_wave->FromDIP(16), ui::C(ui::pal::bg1, 248), ui::C(tone, 220), m_wave->FromDIP(2));

    // Caption: COUNT-IN · 77 BPM
    // Live: the plan being counted. Preview (screenshots): the tempo a count-in would use now, at the
    // current speed (there is no plan, or one made before --speed was applied).
    const int64_t capBeat = gen->previewing() ? gen->beatFramesAt(AppContext::Get().engine().speed())
                                              : gen->lastPlan().beatFrames;
    const double bpmOut = 60.0 * kEngineSampleRate / double(std::max<int64_t>(1, capBeat));
    gc->SetFont(ui::Font(ui::Type::Caption), ui::C(ui::pal::text2));
    ui::DrawTextCentered(gc.get(), wxString::FromUTF8("COUNT-IN  \xC2\xB7  ") + wxString::Format("%.0f BPM", bpmOut),
                        wxRect(card.x, card.y + m_wave->FromDIP(12), card.width, m_wave->FromDIP(20)));

    // The beat of the bar, large: 1 2 3 4 (beat 1 accented).
    gc->SetFont(ui::FontPt(54, wxFONTWEIGHT_BOLD), ui::C(tone));
    ui::DrawTextCentered(gc.get(), wxString::Format("%d", beatOfBar(beat) + 1),
                        wxRect(card.x, card.y + m_wave->FromDIP(34), card.width, m_wave->FromDIP(92)));

    // One dot per click: done / current / to come; bar downbeats ringed.
    int x = card.x + (card.width - dotsW) / 2;
    const int y = card.y + h - m_wave->FromDIP(32);
    for (int i = 0; i < beats; ++i, x += dot + gap) {
        const bool down = beatOfBar(i) == 0;
        wxColour fill = i < beat ? ui::C(ui::pal::text3) : i == beat ? ui::C(tone) : ui::C(ui::pal::bg3);
        gc->SetBrush(wxBrush(fill));
        gc->SetPen(down ? wxPen(ui::C(ui::pal::loop), m_wave->FromDIP(2)) : *wxTRANSPARENT_PEN);
        gc->DrawEllipse(x, y, dot, dot);
    }
}

ui::Popover* CountInControls::showSettings() { return showSettings(m_transport->countInButton()); }

ui::Popover* CountInControls::showSettings(wxWindow* anchor)
{
    auto* pop = new ui::Popover(anchor);
    wxWindow* p = pop->panel();
    auto* v = new wxBoxSizer(wxVERTICAL);
    const int pad = p->FromDIP(14);
    v->Add(new ui::Caption(p, "COUNT-IN", ui::pal::text2), 0, wxLEFT | wxRIGHT | wxTOP, pad);
    v->AddSpacer(p->FromDIP(10));
    auto* on = new ui::Switch(p, wxID_ANY, "Count in before playback");
    on->SetToolTip("Clicks before the music when you press Play, seek while playing, or start a loop (C)");
    v->Add(on, 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(12));

    v->Add(new ui::Caption(p, "LENGTH", ui::pal::text2), 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(6));
    auto* len = new ui::Segmented(p, wxID_ANY, {{"1 bar", ui::Icon::None}, {"2 bars", ui::Icon::None}, {"Beats", ui::Icon::None}});
    v->Add(len, 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(8));
    auto* beatsRow = new wxBoxSizer(wxHORIZONTAL);
    auto* beats = new ui::Slider(p, wxID_ANY, 2, 1, 8, p->FromDIP(220));
    auto* beatsVal = new ui::Caption(p, "", ui::pal::text, ui::Type::BodyStrong);
    beatsRow->Add(beats, 0, wxALIGN_CENTER_VERTICAL);
    beatsRow->AddSpacer(p->FromDIP(10));
    beatsRow->Add(beatsVal, 0, wxALIGN_CENTER_VERTICAL);
    v->Add(beatsRow, 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(12));

    auto* volHead = new wxBoxSizer(wxHORIZONTAL);
    volHead->Add(new ui::Caption(p, "CLICK VOLUME", ui::pal::text2), 0, wxALIGN_CENTER_VERTICAL);
    volHead->AddStretchSpacer();
    auto* volVal = new ui::Caption(p, "", ui::pal::text, ui::Type::BodyStrong);
    volHead->Add(volVal, 0, wxALIGN_CENTER_VERTICAL);
    v->Add(volHead, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    auto* vol = new ui::Slider(p, wxID_ANY, 80, 0, 100, p->FromDIP(280));
    vol->setDefault(80);
    v->Add(vol, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(12));

    auto* every = new ui::Switch(p, wxID_ANY, "Before every loop pass");
    every->SetToolTip("Trainer: count in again before each pass of the loop, not just the first");
    v->Add(every, 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(8));
    auto* align = new ui::Switch(p, wxID_ANY, "Start on the nearest bar line");
    align->SetToolTip("Starting in the middle of a bar: begin on the closest downbeat instead, so the music comes in on beat 1. "
                     "When this is off, the music comes in exactly where you start, on a beat or between beats; the clicks "
                     "are the song's own beats before that point, so they stay in time with the song, and the accent is on "
                     "the song's beat 1. Starting less than 50 ms of the song after a beat (the same at every speed up to 125 %) "
                     "does not click that beat: the music comes in with it.");
    v->Add(align, 0, wxLEFT | wxRIGHT, pad);
    v->AddSpacer(p->FromDIP(10));
    auto* note = new ui::Caption(p, "", ui::pal::text3, ui::Type::Small);
    v->Add(note, 0, wxLEFT | wxRIGHT | wxBOTTOM, pad);
    p->SetSizer(v);

    auto sync = [=, this] {
        const CountInSettings& s = CountIn::Get().settings();
        on->SetValue(s.enabled);
        len->SetSelection(s.bars == 1 ? 0 : s.bars == 2 ? 1 : 2);
        beats->SetValue(s.beats);
        beats->Enable(s.bars == 0);
        beatsVal->SetLabel(wxString::Format("%d beat%s", s.beats, s.beats == 1 ? "" : "s"));
        vol->SetValue(s.volume);
        volVal->SetLabel(wxString::Format("%d%%", s.volume));
        every->SetValue(s.everyPass);
        align->SetValue(s.alignToBar);
        auto gen = CountIn::Get().generator();
        const double sp = AppContext::Get().engine().speed(), bpm = gen->bpm();
        const int bpb = m_loop->analysisReady() ? m_loop->analysis().beatsPerBar : 4;
        note->SetLabel(wxString::Format("%d clicks at %.0f BPM: the song's %.0f BPM at %.0f%% speed, %d/4.\nThe clicks are the song's beats before your start; its beat 1 is accented.",
                                        s.totalBeats(bpb), bpm * sp, bpm, sp * 100, bpb));
        p->Layout();
    };
    auto apply = [sync](auto&& change) {
        CountInSettings s = CountIn::Get().settings();
        change(s);
        CountIn::Get().setSettings(s);
        sync();
    };
    sync();
    on->Bind(wxEVT_CHECKBOX, [apply](wxCommandEvent& e) { const bool b = e.IsChecked(); apply([b](CountInSettings& s) { s.enabled = b; }); });
    len->Bind(wxEVT_RADIOBUTTON, [apply](wxCommandEvent& e) {
        const int i = e.GetInt();
        apply([i](CountInSettings& s) { s.bars = i == 0 ? 1 : i == 1 ? 2 : 0; s.enabled = true; });
    });
    beats->Bind(wxEVT_SLIDER, [apply](wxCommandEvent& e) { const int n = e.GetInt(); apply([n](CountInSettings& s) { s.beats = n; s.bars = 0; }); });
    vol->Bind(wxEVT_SLIDER, [apply](wxCommandEvent& e) { const int n = e.GetInt(); apply([n](CountInSettings& s) { s.volume = n; }); });
    every->Bind(wxEVT_CHECKBOX, [apply](wxCommandEvent& e) { const bool b = e.IsChecked(); apply([b](CountInSettings& s) { s.everyPass = b; }); });
    align->Bind(wxEVT_CHECKBOX, [apply](wxCommandEvent& e) { const bool b = e.IsChecked(); apply([b](CountInSettings& s) { s.alignToBar = b; }); });
    pop->popupBelow(anchor);
    return pop;
}

} // namespace rm
