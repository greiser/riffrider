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
#include "isolate/SoloFit.h"
#include "isolate/SoloMap.h"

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
namespace ui { class Button; class Caption; class Segmented; class Slider; class Switch; }

namespace isolate {

class SpectrumView;
class PanView;
class MapView;
class HzField;
class GuideCard;

// UI-thread analysis of the audio at the playhead: 4096-point spectrum with a
// stereo position per bin (for the display and the pan histogram).
struct LiveSpectrum {
    static constexpr int kN = 4096, kBins = kN / 2 + 1;
    std::vector<float> db;      // smoothed level per bin (dBFS)
    std::vector<float> pan;     // stereo position per bin (-1..1)
    std::vector<float> rawDb;   // this tick's level per bin
    std::vector<float> panHist; // energy per stereo position inside the band (41 bins, smoothed, 0..1)
    double sampleRate = 44100.0;
    int64_t pos = 0;            // source frame the spectrum was taken at (the playhead)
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
    bool applyPreset(const std::string& id);          // false: unknown preset (Lead guitar solo fits to the loop / selection)

    // "Fit to the solo": the handles from the guitar in the loop / selection (else ~13 s around the
    // playhead). Asynchronous unless `wait` (automation). See SoloFit.h.
    void fitToSolo(bool wait = false);
    bool fitting() const { return m_finder.running(); }
    const FitResult& lastFit() const { return m_fit; }
    // The range a fit uses now and what it is ("loop", "selection", "playhead"). False without a song.
    bool fitRange(int64_t& a, int64_t& b, std::string& what) const;
    bool hasLoopOrSelection() const;
    void setFitRangeOverride(int64_t a, int64_t b) { m_rangeA = a; m_rangeB = b; }   // CLI: an explicit range
    void setFinderAllowed(bool on) { m_finderAllowed = on; }
    void setPrefetchAllowed(bool on) { m_prefetchAllowed = on; }
    void setMaxPieces(int n) { m_maxPieces = n; }   // listen ahead while a loop / selection is set
    void setFitKeepsOff(bool keep) { m_fitKeepsOff = keep; }       // automation: a fit does not switch Isolate on
    bool prefetching() const { return m_finder.prefetching(); }
    // Automation: click Fit to the solo after `ms` (as a user would, e.g. after listening ahead); the
    // log then says how long after the click the final handles were set.
    void scheduleFitClick(int ms);
    bool listenAheadNow();                            // automation: start listening ahead at once (loop / selection set)
    // "Lead line range": the handles from the lowest to the highest note the loop plays often.
    bool leadLineRange();
    bool playedNotes();                               // "Played notes": the fit's best band on the loop's notes

    // Fine adjustment. Snap: handles land on note frequencies (drags, wheel, arrow keys; typed Hz stay exact).
    bool snap() const { return m_snap; }
    void setSnap(bool on);
    // Move a handle: steps = semitones (snap-aware); fine = 1 (5 cents) or 2 (1 cent) per step instead.
    void nudgeHandle(bool high, int steps, int fine = 0);
    void moveBand(int semitones);
    int selectedHandle() const { return m_selHandle; }   // 0 = Low, 1 = High (arrow keys move it)
    void selectHandle(int h);
    void focusSpectrum();                             // keyboard focus on the spectrum (arrow keys move the handle)
    std::string bandSummary() const;                  // "D5 to G5 Â· 5 semitones"
    std::string notesSummary() const;                 // the loop's notes inside the band
    std::string matchingPreset() const;               // preset id whose handles match, "" if none

    void setStems(StemsPanel* s) { m_stems = s; refreshStems(); }
    bool stemAvailable() const { return m_stemReady; }
    void refreshStems();                              // pick up the song's guitar stem (or its absence)
    // round 10 iteration 2, the self-test only: act as if the song had no stems (to check the mix-only guidance on a song
    // whose stems are cached), and back
    void setIgnoreStems(bool ignore);
    void tick();                                      // ~30 Hz: live spectrum, stem availability
    void useDefaults();                               // automated runs: defaults, never saved
    const LiveSpectrum& live() const { return m_live; }
    void analyzeNow();                                // refresh the live spectrum at the playhead
    // Short windows: a lower layout (no subtitle / footer, switches side by side) so the waveform
    // above keeps its lanes. PracticePanel decides from its height.
    void setCompact(bool compact);
    bool compact() const { return m_compact; }

    // ---- The solo map (round 7, SoloMap.h / IsolateMapView.h): frequency x stereo position of the loop,
    // the likely guitar highlighted; the kept region is a rectangle on it (band x stereo window).
    enum class View { Map = 0, Spectrum = 1 };
    View view() const { return m_view; }
    void setView(View v);
    std::shared_ptr<const SoloMap> soloMap() const { return m_mapBuilder.latest(); }
    uint64_t mapSerial() const { return m_mapBuilder.serial(); }
    // (Re)build the map when the range (loop / selection / playhead window) or the guitar stem changed.
    void requestMap(bool force = false);
    bool mapRequest(MapRequest& r);
    // Automation: build the map for the current range now and wait (returns the finished map).
    SoloMap buildMapNow();
    void setMapStemOverride(AudioDataPtr stem, int64_t offset) { m_mapStem = std::move(stem); m_mapStemOffset = offset; }
    void setMapContrast(bool on) { m_mapContrast = on; }
    // "Louder in this loop" (iteration 3): hatch the map's cells that are louder in the loop than in the rest of
    // the song (SoloMap::contrast >= kLouderDb). A view option, off by default, not saved.
    void setLouder(bool on);
    bool louder() const { return m_louder; }
    ui::Button* louderChip() const { return m_louderBtn; }
    // The region: band lowHz..highHz and stereo panLo..panHi (the whole width = no stereo window).
    void setRegion(double lowHz, double highHz, double panLo, double panHi, bool persist = true);
    // Make the map's numbered spot i (0 = spot 1, the best guess) the region (a click on it, or keys 1 / 2 / 3).
    bool applySpot(int i);
    int selectedEdge() const { return m_selEdge; }   // 0 = low, 1 = high, 2 = left (top), 3 = right (bottom)
    void selectEdge(int e);
    void nudgePanEdge(bool right, double delta);       // a stereo edge (the region narrower / wider)
    bool sendMapKey(int key, bool shift, bool ctrl);   // the map's key handler
    void focusMap();
    // Hear a small spot of the loop (while the right button is held on the map): only that spot plays.
    void startSpotListen(double hz, double pan);
    void moveSpotListen(double hz, double pan);
    void stopSpotListen();
    bool spotListening() const { return m_spotListen; }
    double spotHz() const { return m_audHz; }
    double spotPan() const { return m_audPan; }
    // "Hear what's removed": a listening check (not saved; off when the panel closes).
    void setRemoved(bool on);
    void setLiveDrag(bool on);                        // a region drag on the map is under way
    bool liveDrag() const { return m_liveDrag; }
    // Iteration 5: no box chosen yet for this song (a fresh load, a new song): the map shows its guidance (the lit
    // spots, "start here") instead of a box for the band the handles hold (that band is outlined faintly). Any change
    // of the band or the region (a drag, a spot, a preset, a fit, typed Hz, a nudge) ends it.
    bool guiding() const { return m_guide && m_view == View::Map; }
    void setGuiding(bool on);
    // Iteration 5: "Bigger map": the map takes the waveform's place on the Practice tab (Map view only; never saved).
    bool bigMap() const { return m_bigMap && m_view == View::Map; }
    void setBigMap(bool on);
    ui::Button* bigMapChip() const { return m_bigBtn; }
    std::function<void()> onLayoutWanted;             // the panel wants another share of the column (Bigger map)
    bool removed() const { return m_p.removed; }
    // Round 9 ("iso-guided"): the fresh-load guidance says what box 1 is and what widening it costs, and a box widened
    // past the point where it lets the band back in is warned about at once, with one step back.
    // What the guidance shows for box 1 (false while the map has no spots).
    struct GuideInfo {
        MapSpot spot;                 // box 1 (its estimate = the readout's)
        double widerGainDb = 0;       // the same box an octave wider (half an octave each side), estimated
        double widerKeepDb = 0;
        bool hasWider = false;        // the wider box isolates clearly less (at least 2 dB): worth saying
    };
    bool guideInfo(GuideInfo& g) const;
    wxWindow* guideCard() const;                      // the guidance card in the control column (shown while guiding)
    ui::Button* guideUseButton() const;               // its "Use box 1"
    std::vector<wxString> guideLines() const;         // what the card said when it was last painted
    bool useGuideBox();                               // "Use box 1" / "Keep box 1": spot 1 becomes the region, the guidance ends
    // Iteration 4: box 1 ready to hear. Once the finished map has a box 1 on a fresh load (guiding, nothing chosen, Isolate
    // not switched off by the player while it guides), box 1 becomes the region and Isolate is on; the map still shows its
    // guidance (the lit spots, "start here"), box 1's edges can be dragged, and the card says "Box 1 is on". Any change of
    // the region ends the guidance as before. setGuideAuto(false): wait for "Use box 1" instead (CLI --isolate-guide-auto off).
    bool guideBoxOn() const { return guiding() && m_guideOn; }
    bool guideAutoApplied() const { return m_guideAutoApplied; }
    void setGuideAuto(bool on) { m_guideAuto = on; }
    bool guideAuto() const { return m_guideAuto; }
    void maybeGuideBox();                             // apply box 1 now when the conditions above hold
    // The box a widening is measured against (iteration 2: an ANCHOR, not the box before each step: a spot picked, Use box
    // 1, a box drawn or moved elsewhere, Keep wider; widening it a semitone at a time, or narrowing it, keeps the anchor) and
    // the warning itself. plainDb: its gain by the unsharpened share (hasPlain: the map has one).
    struct StepRef {
        bool valid = false;
        double lowHz = 0, highHz = 0, panLo = -1, panHi = 1, gainDb = 0, keepDb = 0;
        int spot = -1;                // it is that numbered spot (0 = box 1)
        double plainDb = 0;
        bool hasPlain = false;
        double plainKeepDb = 0, mixDb = 0;   // iteration 3: the guitar kept by the plain share, the mix power in it (dB)
    };
    const StepRef& stepRef() const { return m_ref; }
    // True when the region widens the anchor (wider, and covers most of it) and the warning's score reaches its threshold
    // (IsolatePanel.cpp, kWarnScoreDb): it lets the band back in. nowGainDb / nowKeepDb: the region's estimate; score /
    // threshold: the warning's (dB, for the report); shareScore: iteration 3's second witness (more mix than guitar, dB).
    static constexpr double kWarnShareDb = 0.46;   // iteration 3: the warning's second witness (IsolatePanel.cpp)
    bool widenWarning(double* nowGainDb = nullptr, double* nowKeepDb = nullptr, double* score = nullptr, double* threshold = nullptr,
                      double* shareScore = nullptr) const;
    StepRef boxNow() const;                           // the region as a StepRef with its estimates (spot -1)
    bool stepBack();                                  // the reference box again (false: nothing to step back to)
    void keepWider();                                 // accept the wider box (the warning goes, it becomes the reference)
    MapView* mapView() const { return m_map; }
    ui::Button* removedChip() const { return m_removedBtn; }

    // ---- Round 10 ("iso-stem"): the guitar from its stem when the song is split, honest words when it is not.
    // stemState: the guitar plays from its stem (Params::stemMask with the stem loaded); the map is then the stem view
    // (SoloMap.h) and a box narrows the guitar to one of its parts. On a fresh load with the stems (and when a separation
    // started here finishes) the guidance puts the whole guitar on from its stem (maybeGuideBox).
    bool stemState() const { return m_stemReady && m_p.stemMask; }
    // Round 11 iteration 2: what share of the separated guitar the current box keeps, MEASURED by running the filter's own
    // mask over the loop with the stem pushed through it (IsolateFilter.h MeasureStemKept), off the UI thread. False while it
    // is being measured (the readout says so) or outside the stem state; wait = measure now (automation, reports).
    bool stemBoxKept(double& keptDb, bool wait = false);
    bool stemMapWanted() const;                       // the map is the stem view (stems loaded, the guitar from its stem or guiding)
    bool stemsPending() const;                        // the song's stems are being identified or loaded: a cache hit may come
    bool separating() const;                          // this song's stem separation is running
    double separationProgress() const;                // 0..1
    enum class SepAction { None, Start, GetModel };
    SepAction separationAction() const;               // what the separation control does now (Start: the model is here)
    bool startStemSeparation();                       // the separation control (one click): start it here, or show the Stems tab
    wxString separationLine(int form) const;          // the one line about it (form 0 = long .. 2 = shortest)
    ui::Button* separateButton() const;               // the separation control shown now (card, stem row or chip), null = none
    std::vector<ui::Button*> separateButtons() const; // round 12: the status card's only (the one control)
    // Round 12 ("iso-refine"): while separating, the card's control reads "Separating stems 42% · about 6 min left": the time
    // left from the MEASURED progress rate of this run (the time per finished chunk so far), "estimating..." until the first
    // few percent; the Cancel button beside it stops the separation (nothing is left in the cache, the no-stem state again).
    double separationEtaSeconds() const;              // < 0 = still estimating (or not separating)
    wxString separationLabel(int form = 0) const;     // the control's text while separating (form 0 = long .. 2 = shortest)
    static wxString FormatTimeLeft(double seconds);   // "about 6 min left", "about 1 min 40 s left", "about 30 s left"
    ui::Button* cancelSeparationButton() const;       // the card's Cancel (shown while separating), null = none
    bool cancelStemSeparation();                      // its click
    wxWindow* separationProgressControl() const;      // the progress control itself (shown while separating)
    // Round 12: the no-stem readout's calibrated range for the current region (SoloMap.h GainGuess); ok = false in the stem
    // state, without a map, or with settings it was not calibrated for (guessSettingsOk).
    GainGuess noStemGuess() const;
    GainGuess noStemGuessFor(double lowHz, double highHz, double panLo, double panHi) const;
    bool guessSettingsOk() const;                     // Rest -40 dB (not muted), Fuller tone, Keep harmonics, Hear removed off
    wxString guessText(const GainGuess& g, int form) const;   // what the readout says (form 0 = long .. 3 = shortest)
    // Round 12: the Refine group (every control but the status card, the map, Step back and the separation control), collapsed
    // by default; its open / closed state is kept in the settings store (/isolate/refine).
    bool refineOpen() const { return m_refineOpen; }
    void setRefineOpen(bool open);
    ui::Button* refineButton() const { return m_refineBtn; }
    // Round 12: Step back in the status card, when it applies (a box to step back to: the box before, or the whole guitar)
    bool canStepBack() const;
    ui::Button* stepBackButton() const;
    // Every control of the panel with where it is now ("visible": outside Refine, "refine": inside it, "hidden"), for the report.
    std::vector<std::pair<wxWindow*, std::string>> controlPlaces() const;
    std::string controlName(wxWindow* w) const;      // its name in the report ("Fuller tone", "Separate stems", ...)
    bool stemSwitched() const { return m_stemSwitched; }   // the stems arrived after this song was loaded: switched to them
    double stemSwitchSeconds() const { return m_stemSwitchSec; }   // when (steady clock seconds), 0 = not yet
    // Round 10: a live JSON state report rewritten every 200 ms while the app runs (--isolate-live-report), for checks driven by
    // real mouse input: what the panel shows, the separation control's screen rect, the stem state, the loop.
    void setLiveReport(const std::string& path) { m_liveReport = path; }
    std::function<std::string()> liveReportExtra;     // the CLI adds what it knows (the loop)
    // Synthetic map drags through the real handlers: from (hz, pan) to (hz, pan) in `steps` moves.
    void simulateMapDrag(double hz0, double pan0, double hz1, double pan1, int steps = 1, bool shift = false);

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
    ui::Switch* snapSwitch() const { return m_snapSw; }
    ui::Switch* fullerSwitch() const { return m_fullerSw; }
    ui::Switch* harmonicsSwitch() const { return m_harmSw; }
    ui::Button* leadLineButton() const { return m_lineBtn; }
    ui::Button* fitButton() const { return m_fitBtn; }
    wxString fitStatus() const;
    wxString bandText() const;
    bool sendSpectrumKey(int key, bool shift, bool ctrl);   // the spectrum's arrow-key handler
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
    void applyFit(const FitResult& r);
    void syncFitText();
    bool fitRequest(FitRequest& r);
    void maybePrefetch();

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
    ui::Button* m_fitBtn = nullptr;
    wxBoxSizer* m_head = nullptr;
    wxBoxSizer* m_fitRow = nullptr;
    wxSizerItem* m_fitRowItem = nullptr;
    ui::Caption* m_fitText = nullptr;
    ui::Switch* m_snapSw = nullptr;
    ui::Switch* m_fullerSw = nullptr;
    ui::Switch* m_harmSw = nullptr;
    ui::Button* m_lineBtn = nullptr;
    ui::Button* m_playedBtn = nullptr;
    ui::Caption* m_bandText = nullptr;
    ui::Caption* m_notesText = nullptr;
    SoloFinder m_finder;
    FitResult m_fit;
    bool m_snap = true;
    int m_selHandle = 1;
    int64_t m_rangeA = -1, m_rangeB = -1;
    bool m_finderAllowed = true;
    bool m_prefetchAllowed = true;
    int m_maxPieces = kMaxListen;
    bool m_fitKeepsOff = false;
    int64_t m_pfA = -1, m_pfB = -1;               // range seen by the prefetch watch, and since when
    long long m_pfSince = 0;
    bool m_aheadReady = false;                    // a finished listen-ahead waits for the click
    long long m_clickAt = 0;                      // when Fit to the solo was clicked (ms), 0 = no click pending
    wxTimer m_clickTimer;
    std::string m_fitWhat;
    wxTimer m_timer;
    bool m_compact = false;
    wxWindow* m_col = nullptr;
    ui::Caption* m_sub = nullptr;
    wxBoxSizer* m_switches = nullptr;
    wxSizerItem* m_stemItem = nullptr;
    wxSizerItem* m_panItem = nullptr;
    wxSizerItem* m_gaps[4] = {};
    wxSizerItem* m_leftItem = nullptr;
    wxSizerItem* m_colItem = nullptr;

    MapView* m_map = nullptr;
    ui::Segmented* m_viewSeg = nullptr;
    ui::Button* m_removedBtn = nullptr;
    ui::Button* m_louderBtn = nullptr;
    ui::Button* m_bigBtn = nullptr;
    wxBoxSizer* m_amtRow = nullptr;
    wxBoxSizer* m_chipRow = nullptr;
    wxSizerItem* m_chipRowItem = nullptr;
    bool m_guide = true;
    bool m_guideOn = false;            // iteration 4: box 1 is the region, put there by the guidance (still guiding)
    bool m_guideAuto = true;           // ... automatically once the map has a box 1
    bool m_guideTried = false;         // ... tried for this fresh load (or the player switched Isolate off while guided)
    bool m_guideApplying = false;      // setParams from maybeGuideBox: does not end the guidance
    bool m_guideAutoApplied = false;   // for the report: box 1 was put on automatically on this load
    bool m_bigMap = false;
    // round 9: the guidance card and the rows it stands in for while guiding; the widening reference
    GuideCard* m_guideCardW = nullptr;
    wxSizerItem* m_guideItem = nullptr;
    wxSizerItem* m_presetsItem = nullptr;
    wxSizerItem* m_hzItem = nullptr;
    wxSizerItem* m_bandItem = nullptr;
    wxSizerItem* m_notesItem = nullptr;
    wxBoxSizer* m_hzRow = nullptr;
    wxBoxSizer* m_presetsRow = nullptr;
    StepRef m_ref;
    StepRef m_prev, m_last;   // the region before the last change (Backspace without a warning) and the last settled one
    void syncGuideRows();
    void settleRef();                     // after a change of the region that is not a drag in progress
    void clearRef() { m_ref = m_prev = m_last = StepRef{}; }
    void refreshRefEstimate();
    void fillEstimates(StepRef& r) const;   // r's gain, keep and plain gain on the current map
    void fitToContent();                    // iteration 2: the Practice column re-fits the panel when its rows grow
    bool m_fitting = false;
    // round 10
    ui::Button* m_sepRowBtn = nullptr;   // the separation control in the stem row (not guiding)
    ui::Button* m_sepChip = nullptr;     // ... in the chip row (Bigger map)
    ui::Caption* m_sepChipText = nullptr;                          // iteration 2: the one line beside the chip
    ui::Caption* m_sepNote1 = nullptr, * m_sepNote2 = nullptr;     // ... and beside the row's button, compact (two lines)
    bool m_ignoreStems = false;          // iteration 2: the self-test's "no stems" (setIgnoreStems)
    bool m_stemSwitched = false;
    bool m_sawNoStems = false;          // this song was seen without stems (so their arrival is a switch)
    double m_stemSwitchSec = 0;
    const void* m_stemTrack = nullptr;   // the song the stem availability was last seen for
    std::string m_liveReport;
    long long m_liveLast = 0;
    std::string m_liveLastText;
    void writeLiveReport();
    void syncSeparation();               // the separation controls' labels, the stem row
    // round 12: the progress clock of this song's running separation (UI timer): when it started, the first and the latest
    // progress change (the separator reports each finished chunk)
    struct SepClock { double start = -1, firstT = -1, firstP = 0, lastT = -1, lastP = 0; } m_sepClock;
    void trackSeparation();
    bool m_refineOpen = false;
    ui::Button* m_refineBtn = nullptr;
    wxSizerItem* m_refineItem = nullptr;
    wxBoxSizer* m_refineSizer = nullptr;
    std::vector<ui::Caption*> m_refineHeads;
    wxSizerItem* m_snapItem = nullptr;
    wxBoxSizer* m_refineTwo = nullptr;     // SHAPE THE BOX | SOUND (one column when compact)
    wxSizerItem* m_g2Item = nullptr;
    wxSizerItem* m_rowBItem = nullptr;     // Isolate on + Map / Spectrum (its own row when compact)
    wxBoxSizer* m_g3 = nullptr;            // LISTEN AND VIEW: under the map when compact (the column has no room), else in Refine
    wxBoxSizer* m_leftSizer = nullptr;
    void syncRefine();
    bool m_wide = false;                // iteration 6: the Bigger map layout (the map across the whole panel)
    wxBoxSizer* m_mainSizer = nullptr;
    wxBoxSizer* m_colSizer = nullptr;
    void applyWide(bool wide);
    wxSizerItem* m_specItem = nullptr;
    wxSizerItem* m_panViewItem = nullptr;
    wxSizerItem* m_mapItem = nullptr;
    View m_view = View::Map;
    MapBuilder m_mapBuilder;
    uint64_t m_mapSeen = 0;
    StemKeepMeter m_keepMeter;           // round 11 iteration 2: the readout's measured share of the separated guitar
    uint64_t m_keepSeen = 0;
    AudioDataPtr m_mapStem;
    int64_t m_mapStemOffset = 0;
    bool m_mapContrast = true;
    bool m_louder = false;
    int m_selEdge = 1;
    bool m_spotListen = false, m_audStartedPlay = false, m_liveDrag = false;
    double m_audHz = 0, m_audPan = 0;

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
