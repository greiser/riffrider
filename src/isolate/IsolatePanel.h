#pragma once
// "Isolate solo" on the Practice tab. Owned by: isolate piece.
//
// A manual frequency adjuster for hearing a guitar solo (or any part) clearly:
// a live spectrum of what is playing with two handles (Low / High) the user
// drags or types exact Hz into; the band between them is kept and everything
// outside it is turned down by an adjustable amount (0 to -60 dB, or muted).
// Secondary, off by default: a stereo-position window that narrows
// the box further, to where the part sits between left and right. Presets only set the handles.
// "Use the guitar stem" (when the song's stems exist) plays the guitar stem
// inside the box. Nothing is ever removed from inside the box: there is no
// remove / karaoke mode.
//
// The panel owns the IsolateFilter and installs it in the engine as the source
// filter (see IsolateFilter.h for the signal path and why it adds no latency).
#include "isolate/IsolateFilter.h"

#include <wx/panel.h>
#include <wx/timer.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class wxTextCtrl;
class wxBoxSizer;
class wxSizerItem;

namespace rm {

class StemsPanel;
namespace ui { class Button; class Caption; class Slider; class Switch; }

namespace isolate {

class SpectrumView;
class PanView;
class HzField;

// UI-thread analysis of the audio at the playhead: 4096-point spectrum with a
// stereo position per bin (for the display and the pan histogram).
struct LiveSpectrum {
    static constexpr int kN = 4096, kBins = kN / 2 + 1;
    std::vector<float> db;      // smoothed level per bin (dBFS)
    std::vector<float> pan;     // stereo position per bin (-1..1)
    std::vector<float> rawDb;   // this tick's level per bin
    std::vector<float> panHist; // energy per stereo position inside the band (41 bins, smoothed, 0..1)
    double sampleRate = 44100.0;
    bool valid = false;
};

class IsolatePanel : public wxPanel {
public:
    explicit IsolatePanel(wxWindow* parent);
    ~IsolatePanel() override;

    IsolateFilter& filter() { return *m_filter; }
    const Params& params() const { return m_p; }
    // Apply new settings (UI, CLI, presets). persist = remember them for the next session.
    void setParams(const Params& p, bool persist = true);
    bool isOn() const { return m_p.on; }
    void setOn(bool on);
    bool applyPreset(const std::string& id);          // false: unknown preset
    std::string matchingPreset() const;               // preset id whose handles match, "" if none

    void setStems(StemsPanel* s) { m_stems = s; refreshStems(); }
    bool stemAvailable() const { return m_stemReady; }
    void refreshStems();                              // pick up the song's guitar stem (or its absence)
    void tick();                                      // ~30 Hz: live spectrum, stem availability
    void useDefaults();                               // automated runs: defaults, never saved
    const LiveSpectrum& live() const { return m_live; }
    void analyzeNow();                                // refresh the live spectrum at the playhead
    // Short windows: a lower layout (no subtitle / footer, switches side by side) so the waveform
    // above keeps its lanes. PracticePanel decides from its height.
    void setCompact(bool compact);
    bool compact() const { return m_compact; }

    std::function<void()> onClose;                    // the panel's close button
    std::function<void()> onChanged;                  // any setting changed (top-row button state)

    // Automation / self-test access.
    SpectrumView* spectrumView() const { return m_spec; }
    PanView* panView() const { return m_pan; }
    wxTextCtrl* lowField() const;
    wxTextCtrl* highField() const;
    ui::Switch* onSwitch() const { return m_onSw; }
    ui::Switch* panSwitch() const { return m_panSw; }
    ui::Switch* stemSwitch() const { return m_stemSw; }
    ui::Slider* amountSlider() const { return m_amount; }
    ui::Button* muteChip() const { return m_mute; }
    ui::Button* presetChip(int i) const { return i >= 0 && i < int(m_presets.size()) ? m_presets[size_t(i)] : nullptr; }
    void commitFields();                              // apply what is typed in the Hz fields
    // Synthetic mouse drags through the real handlers (self-test): spectrum in Hz, stereo strip in pan units.
    void simulateSpectrumDrag(double fromHz, double toHz);
    void simulatePanDrag(double from, double to);

private:
    friend class SpectrumView;
    friend class PanView;
    friend class HzField;
    void syncControls();
    void save() const;
    void load();
    void onTimer(wxTimerEvent&);

    std::shared_ptr<IsolateFilter> m_filter;
    Params m_p;
    bool m_persist = true;
    StemsPanel* m_stems = nullptr;
    bool m_stemReady = false;
    const void* m_stemPtr = nullptr;

    SpectrumView* m_spec = nullptr;
    PanView* m_pan = nullptr;
    ui::Switch* m_onSw = nullptr;
    ui::Button* m_close = nullptr;
    std::vector<ui::Button*> m_presets;
    HzField* m_low = nullptr;
    HzField* m_high = nullptr;
    ui::Slider* m_amount = nullptr;
    ui::Caption* m_amountText = nullptr;
    ui::Button* m_mute = nullptr;
    ui::Switch* m_panSw = nullptr;
    ui::Caption* m_panText = nullptr;
    ui::Switch* m_stemSw = nullptr;
    ui::Caption* m_stemText = nullptr;
    ui::Caption* m_footer = nullptr;
    wxTimer m_timer;
    bool m_compact = false;
    wxWindow* m_col = nullptr;
    ui::Caption* m_sub = nullptr;
    wxBoxSizer* m_switches = nullptr;
    wxSizerItem* m_stemItem = nullptr;
    wxSizerItem* m_gaps[4] = {};
    wxSizerItem* m_leftItem = nullptr;
    wxSizerItem* m_colItem = nullptr;

    LiveSpectrum m_live;
    std::unique_ptr<Fft> m_fft;
    std::vector<std::complex<float>> m_fftBuf;
    std::vector<float> m_win;
    int64_t m_lastPos = -1;
};

// Formatting / parsing shared with the CLI.
std::string FormatHz(double hz);                       // "700 Hz", "1.25 kHz"
std::string NoteName(double hz);                       // "E2", "C#5"
bool ParseHz(const std::string& s, double& hz);        // "700", "700 Hz", "5k", "1.2 kHz"
std::string FormatPan(double v);                       // "L 40%", "C", "R 25%"

} // namespace isolate
} // namespace rm
