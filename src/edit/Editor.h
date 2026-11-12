#pragma once
// Editor: audio-editor-style waveform editing of the loaded song, on the Practice tab.
// Owned by: edit piece.
//
// The document is the song's audio as a Timeline (piece table, see EditCore.h) plus a
// linear history of states. Every operation (Cut, Copy, Paste, Paste to New, Delete,
// Crop, Silence, Amplify, Normalize, Fade In/Out) creates a new state; Undo / Redo /
// clicking a History row moves between states, bit-identically. Each state also keeps
// the practice markers (sections, loop, beat grid) that belong to its audio, so markers
// follow cuts and pastes and come back exactly on undo.
//
// Operations apply to the waveform selection, or to the whole file when nothing is
// selected (Cut/Copy/Delete/Crop need a selection; Paste goes to the playhead and
// replaces the selection if there is one).
//
// Edited audio replaces the track through AppContext::replaceTrackAudio: playback keeps
// running (speed, pitch, loop), the waveform keeps its view, stems are flagged stale.
// Nothing touches the file on disk until Save / Save As; Export writes a copy.
#include "app/AppContext.h"
#include "edit/AudioExport.h"
#include "edit/EditCore.h"
#include "loop/LoopControls.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace rm {

class MainFrame;
class PracticePanel;
class StemsPanel;
class WaveformPanel;

class Editor {
public:
    enum class Kind { Open, Cut, Paste, Delete, Crop, Silence, Amplify, Normalize, FadeIn, FadeOut, New };

    struct State {
        std::string name;
        Kind kind = Kind::Open;
        edit::Timeline timeline;
        std::vector<edit::Splice> splices;          // how the previous state's timeline became this one
        std::shared_ptr<LoopControls::EditSnapshot> markers;
        int64_t selA = 0, selB = 0;                  // selection right after the operation
    };

    Editor(MainFrame* frame, PracticePanel* practice, StemsPanel* stems);

    // ---- document
    bool hasAudio() const { return !m_states.empty() && m_audio; }
    AudioDataPtr audio() const { return m_audio; }
    int64_t length() const { return m_audio ? m_audio->frames() : 0; }
    int sampleRate() const { return m_audio ? m_audio->sampleRate : kEngineSampleRate; }
    bool modified() const { return !m_states.empty() && m_index != m_savedIndex; }
    const std::string& path() const { return m_path; }       // "" = untitled (Paste to New)
    std::string displayName() const;
    const edit::ProbeResult& fileFormat() const { return m_fileFmt; }

    // ---- selection (the waveform's)
    bool hasSelection() const;
    int64_t selA() const;
    int64_t selB() const;
    void setSelection(int64_t a, int64_t b);         // a == b clears
    void selectAll();
    // Selection <-> practice loop.
    bool loopSelection();                            // the selection becomes the loop (on)
    bool selectLoop();                               // the loop becomes the selection
    bool linkedToLoop() const;
    void setLinkedToLoop(bool on);

    // ---- operations. Ranges are frames [a, b); false + lastError() on failure.
    bool cut();
    bool copy();
    bool paste();
    bool pasteToNew();
    bool deleteSelection();
    bool crop();
    bool silence();
    bool amplify(double dbL, double dbR);            // selection or whole file
    bool normalize(double peakDb, bool perChannel);  // selection or whole file
    bool fade(bool fadeIn, edit::FadeCurve curve);   // selection or whole file
    // Same, on explicit ranges (CLI / scripts); `at` < 0 = playhead.
    bool cutRange(int64_t a, int64_t b);
    bool copyRange(int64_t a, int64_t b);
    bool pasteAt(int64_t at, int64_t replaceA, int64_t replaceB);
    bool deleteRange(int64_t a, int64_t b);
    bool cropRange(int64_t a, int64_t b);
    bool silenceRange(int64_t a, int64_t b);
    bool amplifyRange(int64_t a, int64_t b, double dbL, double dbR);
    bool normalizeRange(int64_t a, int64_t b, double peakDb, bool perChannel);
    bool fadeRange(int64_t a, int64_t b, bool fadeIn, edit::FadeCurve curve);
    bool hasClipboard() const { return m_clip.length() > 0; }
    int64_t clipboardFrames() const { return m_clip.length(); }
    const std::string& lastError() const { return m_error; }
    double lastApplyMs() const { return m_lastApplyMs; }   // UI cost of the last edit / undo / redo
    // Where the next level operation applies: the selection, or [0, length).
    void targetRange(int64_t& a, int64_t& b) const;

    // ---- history
    bool canUndo() const { return m_index > 0; }
    bool canRedo() const { return m_index + 1 < int(m_states.size()); }
    bool undo();
    bool redo();
    bool goTo(int index);                            // History row
    void clearHistory();                             // keep the current state only
    int historyIndex() const { return m_index; }
    int historyCount() const { return int(m_states.size()); }
    const State& state(int i) const { return m_states[size_t(i)]; }
    std::string undoLabel() const;                   // "Undo Cut" / "Undo"
    std::string redoLabel() const;

    // ---- live level preview (Amplify dialog, HUD knob): playback through a gain stage and the
    // waveform redrawn with the gain, without touching the history. end(true) commits.
    void beginPreview();
    void setPreviewGain(double dbL, double dbR);
    void endPreview(bool commit);
    bool previewing() const { return m_preview != nullptr; }
    // Gain being previewed (0 dB when none) and its range; the Level control mirrors whatever is
    // previewed (its own drag or the Amplify dialog), so the two never disagree.
    void previewDb(double& dbL, double& dbR) const;
    void previewRange(int64_t& a, int64_t& b) const;
    void addPreviewListener(std::function<void()> fn) { m_previewListeners.push_back(std::move(fn)); }

    // ---- files
    // Save over the current file in its own format. needsSaveAs = true when that is impossible
    // (untitled, or a format RiffRider cannot write such as OGG / M4A).
    bool save(bool backup, bool* needsSaveAs = nullptr);
    // Write the document; changeDocument = Save As (the document now is that file), false = Export a copy.
    // selectionOnly writes just the selection (Export only).
    bool saveAs(const std::string& path, const edit::ExportFormat& fmt, bool changeDocument, bool selectionOnly = false);
    const edit::WriteResult& lastWrite() const { return m_lastWrite; }
    std::string backupPathFor(const std::string& path) const;
    edit::ExportFormat defaultFormat() const;        // the file's own format (or 16-bit WAV)

    // ---- several songs (library piece, round 8): the document of a song you switch away from is
    // parked in memory with its whole history, and adopted again when you switch back, so unsaved
    // edits and undo / redo survive a song switch. park() takes the document (the editor is left
    // with nothing until the next track); null when there is nothing worth keeping (one unedited
    // state). unpark() is called right after AppContext::setTrack() put the song's decoded file (or
    // the untitled audio) back: it adopts the history and applies its current state (edited audio,
    // markers, selection) like an undo would.
    struct Parked;
    std::shared_ptr<Parked> park();
    bool unpark(const std::shared_ptr<Parked>& doc);
    static bool ParkedModified(const Parked& doc);
    static int ParkedHistoryCount(const Parked& doc);
    static int ParkedHistoryIndex(const Parked& doc);
    static std::string ParkedUndoLabel(const Parked& doc);
    static const LoopControls::EditSnapshot* ParkedMarkers(const Parked& doc);   // of its current state
    static AudioDataPtr ParkedAudio(const Parked& doc);                          // its current audio

    // Change notifications (toolbar, history list, title).
    void addListener(std::function<void()> fn) { m_listeners.push_back(std::move(fn)); }

    WaveformPanel* waveform() const;
    LoopControls* loops() const;
    StemsPanel* stems() const { return m_stems; }

private:
    void onTrack(const AudioDataPtr& audio, const std::string& path);
    // Push a new state (drops any redo states), apply it to the app.
    bool commit(State st, int64_t playheadAfter);
    void applyIndex(int target, const std::vector<edit::Splice>* splicesForEngine, const std::string& label);
    bool levelEdit(int64_t a, int64_t b, Kind kind, const std::string& name,
                   const std::function<void(float*, int64_t)>& process);
    bool needAudio();
    bool needRange(int64_t& a, int64_t& b, const char* what);
    void refreshCurrentMarkers();
    void prune();
    void notify();
    void syncPersistPath(bool deferred = false);
    std::string costText(double matMs, double markersMs, double uiMs) const;
    // Materialized buffers the app has let go of, refilled by the next edit (no 80 MB allocation).
    std::shared_ptr<AudioData> takeRetired(size_t samples);
    void retire(const AudioDataPtr& audio);
    std::vector<AudioDataPtr> m_retired;

    MainFrame* m_frame;
    PracticePanel* m_practice;
    StemsPanel* m_stems;
    std::vector<State> m_states;
    int m_index = 0;
    int m_savedIndex = 0;             // history index the file on disk matches (-1: none)
    int m_fileIndex = 0;              // index whose audio is exactly the decode of m_path (-1: none)
    AudioDataPtr m_audio;
    std::string m_path;
    edit::ProbeResult m_fileFmt;
    edit::Timeline m_clip;
    std::string m_error;
    edit::WriteResult m_lastWrite;
    std::vector<std::function<void()>> m_listeners;
    std::vector<std::function<void()>> m_previewListeners;
    void notifyPreview();
    bool m_applying = false;
    std::string m_persist;            // where LoopControls currently saves the markers
    double m_lastApplyMs = 0;

    struct Preview;
    std::shared_ptr<Preview> m_preview;
};

const char* EditKindIconName(Editor::Kind k);

} // namespace rm
