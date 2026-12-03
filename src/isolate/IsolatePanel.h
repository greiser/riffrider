#pragma once
// "Tune in" (round 13, "focus-any"; called "Isolate solo" before) on the Practice tab. Owned by: isolate piece.
//
// The player tunes into any sound by hand: a box on a neutral map of the loop's sound (frequency across, stereo position
// down) keeps what is inside it and turns the rest down (Rest 0 to -60 dB, or muted). The box is drawn, dragged (its
// center sweeps it through the spectrum), resized by its edges, moved and widened with the mouse wheel and the arrow keys
// (a semitone, Shift 5 cents, Ctrl an octave), or typed (Low / High in Hz or as notes, Left / Right stereo positions).
// Nothing is guessed or chosen for the player: the panel opens passing the whole sound (20 Hz - 20 kHz, the whole stereo
// width), there are no presets, no "likely" coloring, no fit. With the song's stems the box can listen through any
// separated part the player chooses ("Listen through": Mix, Guitar, Bass, Drums, Vocals, Piano, Other; round 15: several
// ticked together play their sum); nothing switches the source by itself. Without stems one control separates them (progress, time left, Cancel).
//
// The panel owns the IsolateFilter and installs it in the engine as the source filter (see IsolateFilter.h for the
// signal path and why it adds no latency).
#include "isolate/FocusMap.h"
#include "isolate/IsolateFilter.h"

#include <wx/panel.h>
#include <wx/timer.h>

#include <functional>
#include <future>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

class wxTextCtrl;
class wxBoxSizer;
class wxWrapSizer;
class wxSizerItem;

namespace rm {

class StemsPanel;
namespace ui { class Button; class Caption; class Slider; class Switch; }

namespace isolate {

class FocusMapView;
class BoxField;
class SepRow;

// UI-thread analysis of the audio at the playhead: 4096-point spectrum (the map's live line).
struct LiveSpectrum {
    static constexpr int kN = 4096, kBins = kN / 2 + 1;
    std::vector<float> db;      // smoothed level per bin (dBFS)
    double sampleRate = 44100.0;
    int64_t pos = 0;            // source frame the spectrum was taken at (the playhead)
    bool valid = false;
};

// The box: band lowHz..highHz x stereo panLo..panHi (the whole width = no stereo window).
struct Box {
    double lowHz = kMinHz, highHz = kMaxHz, panLo = -1.0, panHi = 1.0;
    bool operator==(const Box& o) const = default;
    bool whole() const { return lowHz <= kMinHz * 1.0001 && highHz >= kMaxHz * 0.9999 && panLo <= -1.0 && panHi >= 1.0; }
    double centerHz() const;
    double widthSt() const;
    double panCenter() const { return 0.5 * (panLo + panHi); }
    double panWidth() const { return panHi - panLo; }
};
inline constexpr double kMinWidthSt = 1.0;     // the narrowest box: one semitone
inline constexpr double kMinPanWidth = 0.05;   // ... one stereo row

class IsolatePanel : public wxPanel {
public:
    explicit IsolatePanel(wxWindow* parent);
    ~IsolatePanel() override;

    IsolateFilter& filter() { return *m_filter; }
    double partsLevel(int parts);   // the chosen parts' RMS under the mix (their Rest level is the slider's times this)
    void fitParts();              // the Listen through row fits the column (the caption gives way, never a chip)
    const Params& params() const { return m_p; }
    // Apply new settings (UI, CLI). persist = remember the sound settings (Rest, Mute, the Refine switches) for the next
    // session; the box itself is never kept across sessions (Tune in opens passing everything).
    void setParams(const Params& p, bool persist = true);
    bool isOn() const { return m_p.on; }
    void setOn(bool on);
    // True when the filter really processes (on, and not the whole sound through the mix, which is the untouched song).
    bool engagedSettings() const;

    // ---- the box
    Box box() const;
    // Set the box (record = the box before it goes onto the Step back history; a drag records at its start).
    void setBox(const Box& b, bool record = true);
    void setRegion(double lowHz, double highHz, double panLo, double panHi, bool record = true) { setBox({lowHz, highHz, panLo, panHi}, record); }
    void wholeRange();                                // the whole sound again (a step Step back can undo)
    // Tuning steps (keys, wheel): semitones (fractions: Shift 5 cents), stereo units. Snap applies to semitone steps.
    void moveCenter(double semitones);
    void changeWidth(double semitones);              // + wider, - narrower (both edges, around the center)
    void movePan(double delta);                      // + toward the right
    void changePanWidth(double delta);
    bool sendMapKey(int key, bool shift, bool ctrl, bool alt);   // the map's keys
    void mapWheel(int steps, bool shift, bool ctrl, bool alt, bool overPanAxis);
    // Step back: the player's previous box (every drawn / dragged / typed / tuned box; a burst of wheel or key steps is one)
    bool canStepBack() const { return !m_history.empty(); }
    bool stepBack();
    size_t historySize() const { return m_history.size(); }
    void beginGesture();                              // a drag starts: the box before it is what Step back returns to
    void endGesture();
    void setLiveDrag(bool on);                        // a box drag on the map is under way (readouts wait)
    bool liveDrag() const { return m_liveDrag; }
    bool snap() const { return m_snap; }
    void setSnap(bool on);
    double snapHz(double hz) const;                   // to the nearest note when Snap is on

    // ---- listen through: the mix (0) or one or more separated parts (round 15: a set, Params::parts)
    int parts() const { return m_p.parts; }
    bool setParts(int parts);                         // false: one of them is not available (nothing changes)
    bool setPart(int part) { return setParts(PartBit(part)); }   // that part alone (0 = the mix)
    bool togglePart(int part);                        // a part chip's click: tick / untick it (none left = the mix)
    bool partAvailable(int part) const;
    bool partsAvailable(int parts) const;
    std::vector<int> availableParts() const;
    ui::Button* partButton(int part) const;
    // One part's stem, or the sum of several built now (measurements and checks only: playback, the map and the live
    // spectrum sum the parts as they read them, so choosing parts never waits for this).
    AudioDataPtr partsAudio(int parts);

    // ---- the map
    std::shared_ptr<const EnergyMap> energyMap() const { return m_mapBuilder.latest(); }
    uint64_t mapSerial() const { return m_mapBuilder.serial(); }
    void requestMap();
    std::shared_ptr<const EnergyMap> buildMapNow();
    bool mapRequest(EnergyRequest& r) const;
    FocusMapView* mapView() const { return m_map; }
    void focusMap();
    // Hold the right button on the map (or Alt + click): only that small spot plays while held.
    void startSpotListen(double hz, double pan);
    void moveSpotListen(double hz, double pan);
    void stopSpotListen();
    bool spotListening() const { return m_spotListen; }
    double spotHz() const { return m_audHz; }
    double spotPan() const { return m_audPan; }
    // "Hear what's removed": a listening check (not saved; off when the panel closes).
    void setRemoved(bool on);
    bool removed() const { return m_p.removed; }
    // "Bigger map": the map takes the waveform's place on the Practice tab (never saved).
    bool bigMap() const { return m_bigMap; }
    void setBigMap(bool on);
    std::function<void()> onLayoutWanted;             // the panel wants another share of the column

    // ---- per song: a new song opens with the whole sound (setFresh(true)); the song list restores a song's own box
    bool fresh() const { return m_fresh; }
    void setFresh(bool on);

    // ---- stems and the separation
    void setStems(StemsPanel* s) { m_stems = s; refreshStems(); }
    bool stemsReady() const { for (const auto& a : m_partStems) if (a) return true; return false; }
    void refreshStems();
    bool stemsPending() const;                        // the song's stems are being identified or loaded: a cache hit may come
    bool separating() const;
    double separationProgress() const;                // 0..1
    enum class SepAction { None, Start, GetModel };
    SepAction separationAction() const;
    // The separation control (one click): starts it here, or (no model) shows the Stems tab; every click either starts or
    // says why not (separationNote()).
    bool startStemSeparation();
    bool separationQueued() const;                    // clicked while the song is still being identified: starts after it
    wxString separationNote() const;                  // what the last click did when it could not start at once ("" = nothing to say)
    double separationEtaSeconds() const;              // < 0 = still estimating (or not separating)
    wxString separationLabel(int form = 0) const;     // "Separating stems 42% · about 6 min left"
    static wxString FormatTimeLeft(double seconds);
    bool cancelStemSeparation();
    ui::Button* separateButton() const;               // shown now, null = none
    ui::Button* cancelSeparationButton() const;
    wxWindow* separationProgressControl() const;
    wxString separationProgressShown() const;
    bool partsJustArrived() const { return m_partsNote; }   // the parts became available while this song was open

    // ---- layout
    void setCompact(bool compact);
    bool compact() const { return m_compact; }
    bool refineOpen() const { return m_refineOpen; }
    void setRefineOpen(bool open);
    ui::Button* refineButton() const { return m_refineBtn; }
    wxString statusText() const;                      // the one status line (what plays now)
    std::vector<std::pair<wxWindow*, std::string>> controlPlaces() const;   // every control: visible / refine / hidden
    std::string controlName(wxWindow* w) const;
    wxWindow* controlByName(const std::string& name) const;

    // ---- misc
    void tick();                                      // ~30 Hz: live spectrum, stems, the map
    void useDefaults();                               // automated runs: defaults, never saved
    const LiveSpectrum& live() const { return m_live; }
    void analyzeNow();
    void setLiveReport(const std::string& path) { m_liveReport = path; }
    std::string liveStateJson();                      // what the live report writes (screen rects), also for --isolate-report
    void writeLiveReportNow() { m_liveLast = 0; m_liveLastText.clear(); writeLiveReport(); }   // automation: write it at once
    std::function<std::string()> liveReportExtra;     // the CLI adds what it knows (the loop)
    std::function<void()> onClose;                    // the panel's close button
    std::function<void()> onChanged;                  // any setting changed (top-row button state)

    // Automation / self-test access.
    wxTextCtrl* lowField() const;
    wxTextCtrl* highField() const;
    wxTextCtrl* leftField() const;
    wxTextCtrl* rightField() const;
    bool typeField(const std::string& which, const std::string& text);   // type into low / high / left / right and press Enter
    ui::Switch* onSwitch() const { return m_onSw; }
    ui::Switch* snapSwitch() const { return m_snapSw; }
    ui::Switch* fullerSwitch() const { return m_fullerSw; }
    ui::Switch* octavesSwitch() const { return m_harmSw; }
    ui::Slider* amountSlider() const { return m_amount; }
    ui::Button* muteChip() const { return m_mute; }
    ui::Button* removedChip() const { return m_removedBtn; }
    ui::Button* bigMapChip() const { return m_bigBtn; }
    ui::Button* stepBackButton() const { return m_stepBtn; }
    ui::Button* wholeButton() const { return m_wholeBtn; }
    void simulateMapDrag(double hz0, double pan0, double hz1, double pan1, int steps = 1, bool shift = false, bool ctrl = false);

private:
    friend class BoxField;
    friend class SepRow;
    void buildUi();
    void syncControls();
    void syncParts();
    void markPart(size_t i);
    void syncSeparation();
    void syncRefine();
    void save() const;
    void load();
    void onTimer(wxTimerEvent&);
    void pushHistory(bool force = false);             // the box now onto Step back's history (a burst counts once)
    void applyFilterParams();
    void fitToContent();
    void writeLiveReport();
    void trackSeparation();

    std::shared_ptr<IsolateFilter> m_filter;
    Params m_p;
    bool m_persist = true;
    bool m_fresh = true;
    StemsPanel* m_stems = nullptr;
    // the song's separated parts (index = part number - 1), null = not available
    std::vector<AudioDataPtr> m_partStems;
    int64_t m_partOffset = 0;
    // stem, mix, offset -> (PartLevel, empty): measured once when the stems arrive (a part switch never waits for it)
    std::vector<std::tuple<const AudioData*, const AudioData*, int64_t, double, bool>> m_emptyOf;
    bool emptyPart(const AudioData& stem, int64_t offset, const AudioData& mix);
    double levelOf(const AudioData& stem, int64_t offset, const AudioData& mix);
    // round 15: partsAudio's last sum (measurements only)
    int m_sumParts = 0;
    AudioDataPtr m_sumAudio;
    // round 15 iteration 2: the parts' pairwise inner products (every set's level), measured on a worker thread when
    // the stems arrive; until then a set's level is the root of its parts' squared levels
    std::future<PartGram> m_gramJob;
    std::vector<std::future<PartGram>> m_gramRetired;   // jobs for stems that went away, left to finish
    std::shared_ptr<const PartGram> m_gram;
    const void* m_gramFor = nullptr;
    void pollGram();
    const void* m_stemsFor = nullptr;                 // the mixer the parts were read from
    bool m_partsNote = false;
    double m_partsNoteUntil = 0;
    bool m_sawNoStems = false;
    const void* m_stemTrack = nullptr;

    FocusMapView* m_map = nullptr;
    wxWindow* m_col = nullptr;
    ui::Caption* m_title = nullptr;
    ui::Caption* m_status = nullptr;
    ui::Button* m_close = nullptr;
    ui::Button* m_refineBtn = nullptr;
    ui::Caption* m_listenLabel = nullptr;
    std::vector<ui::Button*> m_partBtns;              // Mix + kParts
    wxBoxSizer* m_partsSizer = nullptr;
    SepRow* m_sepRow = nullptr;
    BoxField* m_low = nullptr;
    BoxField* m_high = nullptr;
    BoxField* m_left = nullptr;
    BoxField* m_right = nullptr;
    ui::Slider* m_amount = nullptr;
    ui::Caption* m_amountText = nullptr;
    ui::Button* m_mute = nullptr;
    ui::Button* m_stepBtn = nullptr;
    ui::Button* m_wholeBtn = nullptr;
    // Refine
    ui::Switch* m_snapSw = nullptr;
    ui::Switch* m_harmSw = nullptr;
    ui::Switch* m_fullerSw = nullptr;
    ui::Button* m_removedBtn = nullptr;
    ui::Button* m_bigBtn = nullptr;
    ui::Switch* m_onSw = nullptr;
    wxBoxSizer* m_refineSizer = nullptr;
    wxBoxSizer* m_refRows[3] = {nullptr, nullptr, nullptr};
    wxBoxSizer* m_csMain = nullptr;      // the main column (tuning controls)
    wxBoxSizer* m_colOuter = nullptr;    // main column + (short window) the Refine group beside it
    bool m_refineSide = false;
    void placeRefine(bool side);
    void sizeColumn();
    wxSizerItem* m_refineItem = nullptr;
    wxBoxSizer* m_boxRows = nullptr;                  // Low / High and Left / Right: two rows, one row when compact
    wxBoxSizer* m_mainSizer = nullptr;
    wxSizerItem* m_colItem = nullptr;
    bool m_refineOpen = false;
    bool m_compact = false;
    bool m_bigMap = false;
    bool m_snap = false;

    std::vector<Box> m_history;
    long long m_lastStepMs = 0;                       // wheel / key bursts: one history entry
    bool m_inGesture = false;
    Box m_gestureStart;
    bool m_liveDrag = false;

    EnergyMapBuilder m_mapBuilder;
    uint64_t m_mapSeen = 0;
    bool m_spotListen = false, m_audStartedPlay = false;
    double m_audHz = 0, m_audPan = 0;

    // separation
    struct SepClock { double start = -1, firstT = -1, firstP = 0, lastT = -1, lastP = 0; } m_sepClock;
    wxString m_sepNote;
    double m_sepNoteUntil = 0;

    LiveSpectrum m_live;
    std::unique_ptr<Fft> m_fft;
    std::vector<std::complex<float>> m_fftBuf;
    std::vector<float> m_win;
    int64_t m_lastPos = -1;
    wxTimer m_timer;
    std::string m_liveReport;
    long long m_liveLast = 0;
    std::string m_liveLastText;
    struct Step { uint64_t seq; int64_t setNs, heardNs; };
    std::vector<Step> m_steps;                        // live report: the tuning steps heard (last 64)
};

// Formatting / parsing shared with the map and the CLI.
std::string FormatHz(double hz);                       // "700 Hz", "1.25 kHz"
std::string NoteName(double hz);                       // "E2", "C#5"
std::string NoteWithCents(double hz);                  // "A4", "A4 +20c"
double MidiOf(double hz);
double HzOfMidi(double midi);
bool ParseHz(const std::string& s, double& hz);        // "700", "700 Hz", "5k", "1.2 kHz"
bool ParseNoteHz(const std::string& s, double& hz);    // "A4", "C#5", "Bb3", "A4+20c", "E2-10c"
bool ParseHzOrNote(const std::string& s, double& hz);
std::string FormatPan(double v);                       // "L 40%", "C", "R 25%"
bool ParsePan(const std::string& s, double& v);        // "L40", "L 40%", "C", "R 25", "-0.4", "0.25"

} // namespace isolate
} // namespace rm
