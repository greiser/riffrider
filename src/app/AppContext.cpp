#include "app/AppContext.h"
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
    m_track = std::move(audio);
    m_trackPath = pathUtf8;
    m_engine.setSource(m_track ? std::make_shared<BufferSource>(m_track) : nullptr);
    for (auto& l : m_listeners) l(m_track, m_trackPath);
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
    wxString env;
    wxString dir;
    if (wxGetEnv("RIFFMASTER_CACHE", &env) && !env.empty()) dir = env;
    else {
        wxStandardPaths& sp = wxStandardPaths::Get();
        sp.SetFileLayout(wxStandardPaths::FileLayout_XDG);
        dir = sp.GetUserDir(wxStandardPaths::Dir_Cache) + wxFILE_SEP_PATH + "RiffMaster";
    }
    wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
    return dir.utf8_string();
}

std::string AppContext::depsDir() const
{
    wxString env;
    if (wxGetEnv("RIFFMASTER_DEPS", &env) && !env.empty()) return env.utf8_string();
    return RIFFMASTER_DEPS_DIR;
}

} // namespace rm
