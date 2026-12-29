#pragma once
// AppContext: the process-wide shared state every module may use. Owned by: app shell.
//   * the single PlaybackEngine (Practice and Stems tabs share it)
//   * the currently loaded track (decoded audio + path)
//   * track-changed notifications
#include "audio/AudioTypes.h"
#include "audio/PlaybackEngine.h"

#include <functional>
#include <string>
#include <vector>

namespace rm {

class AppContext {
public:
    static AppContext& Get();

    PlaybackEngine& engine() { return m_engine; }

    // Currently loaded track (null before any load). UI thread only.
    const AudioDataPtr& track() const { return m_track; }
    const std::string& trackPath() const { return m_trackPath; }   // UTF-8

    // Replaces the track, points the engine at a BufferSource over it (stopping
    // playback) and notifies listeners in registration order.
    void setTrack(AudioDataPtr audio, const std::string& pathUtf8);

    using TrackListener = std::function<void(const AudioDataPtr&, const std::string& pathUtf8)>;
    void addTrackListener(TrackListener l) { m_listeners.push_back(std::move(l)); }
    // Called at the start of setTrack(), while track() is still the outgoing song (library piece:
    // it keeps that song's state, its edits and their history in memory before anything resets).
    using TrackLeaving = std::function<void()>;
    void addTrackLeavingListener(TrackLeaving l) { m_leaving.push_back(std::move(l)); }

    // ---- waveform edits (edit piece) ------------------------------------------------
    // The same song, edited: replaces the track's audio WITHOUT the "new song" reset
    // (practice markers, stems cache lookup, analysis). The engine keeps playing:
    // its source is swapped in place and the playhead moves to `playhead` (already
    // mapped through the edit by the caller). Edit listeners are told what changed.
    struct TrackEdit {
        bool structural = false;     // length / timeline changed (cut, paste, crop ...)
        bool matchesFile = false;    // the audio is again exactly what the file on disk decodes to
        std::string label;           // "Cut", "Amplify +3.0 dB", "Undo Cut" ...
        // For incremental updates (both optional; empty = recompute from the audio):
        std::vector<AudioPiece> pieces;   // the edited audio as ranges of (cached) buffers
        std::vector<AudioKeep> keep;      // unchanged runs relative to the previous audio
        bool hasKeep = false;             // keep is meaningful (it may legitimately be empty)
    };
    void replaceTrackAudio(AudioDataPtr audio, int64_t playhead, const TrackEdit& edit);
    using EditListener = std::function<void(const AudioDataPtr&, const TrackEdit&)>;
    void addEditListener(EditListener l, std::string name = {}) { m_editListeners.push_back({std::move(l), std::move(name)}); }
    // What the last replaceTrackAudio cost on the UI thread: the engine swap and each listener (ms).
    struct EditCost { std::string name; double ms = 0; };
    const std::vector<EditCost>& lastEditCosts() const { return m_editCosts; }
    // After Save As: the track now lives at another path (no reload, no listeners).
    void setTrackPath(const std::string& pathUtf8) { m_trackPath = pathUtf8; }

    // Directory for per-user caches (stems, loops, models). $RIFFRIDER_CACHE, else %LOCALAPPDATA%\RiffRider
    // (moved from the folder of the app's old name on first use, see app/Env.h). Created on demand.
    std::string cacheDir() const;
    // Shared deps root (venv, models, media). $RIFFRIDER_DEPS; else "" (a developer build made with
    // -DRIFFRIDER_DEV_PATHS=ON falls back to its build-time deps folder).
    std::string depsDir() const;

private:
    PlaybackEngine m_engine;
    AudioDataPtr m_track;
    std::string m_trackPath;
    std::vector<TrackListener> m_listeners;
    std::vector<TrackLeaving> m_leaving;
    struct NamedEditListener { EditListener fn; std::string name; };
    std::vector<NamedEditListener> m_editListeners;
    std::vector<EditCost> m_editCosts;
};

} // namespace rm
