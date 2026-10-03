#pragma once
// StemMixer: the IAudioSource the Practice tab plays once a song has stems.
// Owned by: stems piece.
//
//   out = r * mix + sum_i (G_i - r) * stem_i          (per channel)
//       = sum_i G_i * stem_i + r * residual,  residual = mix - sum_i stem_i
//
// `mix` is the exact audio Demucs separated (mix.wav in the cache), G_i the
// stem's gain (volume x pan x mute/solo) and r the residual gain: the mean
// stem gain, or 0 while any stem is soloed. So a flat mix (every stem at 100%,
// centered, nothing muted/soloed) plays the untouched song *bit-exactly* (the
// same samples the Practice tab's BufferSource plays), muting
// vocals gives "mix minus vocals" (nothing Demucs left unassigned is lost),
// and soloing gives the pure stem. Gain changes are ramped per block (no
// clicks); "compare original" is the same flat path.
//
// Timeline: positions are the Practice waveform's frames (the app's decode of
// the file). `stemOffset` maps them onto the stem files: stemFrame = pos -
// stemOffset (found by cross-correlation; 0 whenever both decodes agree).
#include "audio/AudioSource.h"

#include <array>
#include <atomic>
#include <string>
#include <vector>

namespace rm {

class StemMixer final : public IAudioSource {
public:
    static constexpr int kMaxStems = 8;

    // `original` (optional) is the app's decode of the song (what BufferSource plays); when the
    // mix is flat it is played verbatim, so installing the mixer is inaudible until a control moves.
    StemMixer(AudioDataPtr mix, std::vector<AudioDataPtr> stems, std::vector<std::string> names,
              int64_t timelineLength, int64_t stemOffset, AudioDataPtr original = nullptr);

    int sampleRate() const noexcept override { return m_sampleRate; }
    int64_t length() const noexcept override { return m_length; }
    size_t read(int64_t pos, float* dst, size_t frames) noexcept override;

    // ---- UI thread (lock-free; picked up by the audio thread next block) ----
    int stemCount() const { return int(m_stems.size()); }
    const std::string& name(int i) const { return m_names[size_t(i)]; }
    const AudioDataPtr& stem(int i) const { return m_stems[size_t(i)]; }
    const AudioDataPtr& mix() const { return m_mix; }
    int64_t stemOffset() const { return m_offset; }

    void setVolume(int i, float v) { m_ch[size_t(i)].volume.store(v); }   // 0..kMaxVolume
    void setPan(int i, float p) { m_ch[size_t(i)].pan.store(p); }         // -1 (L) .. +1 (R)
    void setMute(int i, bool m) { m_ch[size_t(i)].mute.store(m); }
    void setSolo(int i, bool s) { m_ch[size_t(i)].solo.store(s); }
    float volume(int i) const { return m_ch[size_t(i)].volume.load(); }
    float pan(int i) const { return m_ch[size_t(i)].pan.load(); }
    bool mute(int i) const { return m_ch[size_t(i)].mute.load(); }
    bool solo(int i) const { return m_ch[size_t(i)].solo.load(); }
    void setCompareOriginal(bool on) { m_compare.store(on); }
    bool compareOriginal() const { return m_compare.load(); }
    void resetMix();

    bool audible(int i) const;            // after mute/solo
    bool isFlat() const;                  // current settings reproduce the mix exactly
    bool playingOriginal() const { return m_compare.load() || isFlat(); }

    static constexpr float kMaxVolume = 1.5f;

private:
    struct Gains { std::array<float, kMaxStems> l{}, r{}; float residual = 1.f; bool flat = true; };
    Gains targetGains() const;

    struct Channel {
        std::atomic<float> volume{1.f};
        std::atomic<float> pan{0.f};
        std::atomic<bool> mute{false};
        std::atomic<bool> solo{false};
    };

    AudioDataPtr m_mix;
    AudioDataPtr m_original;
    std::vector<AudioDataPtr> m_stems;
    std::vector<std::string> m_names;
    int m_sampleRate;
    int64_t m_length;
    int64_t m_offset;
    int64_t m_stemFrames;
    std::array<Channel, kMaxStems> m_ch;
    std::atomic<bool> m_compare{false};
    // audio-thread state: gains applied at the end of the previous block
    Gains m_cur;
};

} // namespace rm
