#include "app/AppContext.h"
#include "app/Env.h"
#include "app/Log.h"
#include "audio/AudioSource.h"

#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>

#include <chrono>

namespace rm {

AppContext& AppContext::Get()
{
    static AppContext ctx;
    return ctx;
}

void AppContext::setTrack(AudioDataPtr audio, const std::string& pathUtf8)
{
    if (m_track) for (auto& l : m_leaving) l();
    m_track = std::move(audio);
    m_trackPath = pathUtf8;
    m_engine.setSource(m_track ? std::make_shared<BufferSource>(m_track) : nullptr);
    static const bool profile = !AppEnv("PROFILE_STARTUP").empty();   // dev: what each listener costs
    for (size_t i = 0; i < m_listeners.size(); ++i) {
        const auto t0 = std::chrono::steady_clock::now();
        m_listeners[i](m_track, m_trackPath);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (profile && ms > 5) Log("profile: track listener %zu took %.0f ms", i, ms);
    }
}

void AppContext::replaceTrackAudio(AudioDataPtr audio, int64_t playhead, const TrackEdit& edit)
{
    m_track = std::move(audio);
    // Swap the engine source in place (keeps playing). A structural edit re-seeks to the mapped
    // playhead; a level edit keeps the read head where it is, so a live level change is seamless.
    using clk = std::chrono::steady_clock;
    m_editCosts.clear();
    auto t = clk::now();
    m_engine.swapSource(m_track ? std::make_shared<BufferSource>(m_track) : nullptr,
                        edit.structural ? playhead : -1);
    auto lap = [&](const std::string& name) {
        const auto now = clk::now();
        m_editCosts.push_back({name, std::chrono::duration<double, std::milli>(now - t).count()});
        t = now;
    };
    lap("engine");
    for (auto& l : m_editListeners) {
        l.fn(m_track, edit);
        lap(l.name.empty() ? std::string("listener") : l.name);
    }
}

std::string AppContext::cacheDir() const
{
    // $RIFFRIDER_CACHE (or its legacy name) overrides; otherwise the per-user default, which moves an
    // existing folder from before the rename on first use (see app/Env.h; computed once per run).
    wxString dir = AppEnv("CACHE");
    if (dir.empty()) {
        static const wxString def = DefaultCacheDir();
        dir = def;
    }
    wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    return dir.utf8_string();
}

std::string AppContext::depsDir() const
{
    const wxString env = AppEnv("DEPS");
    if (!env.empty()) return env.utf8_string();
#ifdef RIFFRIDER_DEPS_DIR   // developer builds only (-DRIFFRIDER_DEV_PATHS=ON)
    return RIFFRIDER_DEPS_DIR;
#else
    return {};
#endif
}

} // namespace rm
