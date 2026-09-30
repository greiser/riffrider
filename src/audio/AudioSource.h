#pragma once
// IAudioSource: what the PlaybackEngine plays. Owned by: app shell (foundation).
//
// The default source is BufferSource (one decoded file). The stems module
// provides its own IAudioSource (a live mixer over N stems with per-stem
// gain/mute/solo) and hands it to PlaybackEngine::setSource(); speed and
// looping then apply to the stem mix unchanged.
#include "audio/AudioTypes.h"

#include <cstddef>

namespace rm {

class IAudioSource {
public:
    virtual ~IAudioSource() = default;
    virtual int sampleRate() const noexcept = 0;
    virtual int64_t length() const noexcept = 0;       // in frames
    // Audio thread. Copy up to `frames` interleaved stereo frames starting at
    // `pos` into dst. Returns frames written (< frames only at end of source).
    // Must be real-time safe: no locks that the UI can hold long, no allocation.
    virtual size_t read(int64_t pos, float* dst, size_t frames) noexcept = 0;
};
using AudioSourcePtr = std::shared_ptr<IAudioSource>;

// Plays one immutable AudioData buffer.
class BufferSource final : public IAudioSource {
public:
    explicit BufferSource(AudioDataPtr data) : m_data(std::move(data)) {}
    int sampleRate() const noexcept override { return m_data ? m_data->sampleRate : kEngineSampleRate; }
    int64_t length() const noexcept override { return m_data ? m_data->frames() : 0; }
    size_t read(int64_t pos, float* dst, size_t frames) noexcept override;
    const AudioDataPtr& data() const { return m_data; }
private:
    AudioDataPtr m_data;
};

} // namespace rm
