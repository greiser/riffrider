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

    // Directory for per-user caches (stems cache lives under here). Created on demand.
    std::string cacheDir() const;
    // Shared deps root (venv, models, media). $RIFFMASTER_DEPS or the build-time default.
    std::string depsDir() const;

private:
    PlaybackEngine m_engine;
    AudioDataPtr m_track;
    std::string m_trackPath;
    std::vector<TrackListener> m_listeners;
};

} // namespace rm
