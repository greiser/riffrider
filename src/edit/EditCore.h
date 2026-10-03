#pragma once
// Waveform editing core: a non-destructive piece table over immutable audio
// buffers plus the sample operations (gain, normalize, fades, silence).
// Owned by: edit piece. Pure C++ (no wx), used by EditDocument and the
// --edit-selftest.
//
// A Timeline is a list of segments, each a frame range of an immutable
// AudioData (the original decode, a clipboard, or the output of a level
// effect). Cut / copy / paste / delete / crop only rearrange segments (no
// sample is touched, so undo is bit-identical by construction); a level
// effect renders just the affected range into a new buffer and splices it in.
// materialize() flattens a timeline into one contiguous AudioData for the
// engine, the waveform and the stems module.
//
// Every structural edit is described as Splices (remove `removed` frames at
// `at`, then insert `inserted` frames there), which is how practice markers
// (sections, loop, beat grid) and the playhead follow the audio.
#include "audio/AudioTypes.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace rm::edit {

struct Segment {
    AudioDataPtr buf;
    int64_t off = 0;      // first frame in buf
    int64_t len = 0;      // frames
};

class Timeline {
public:
    Timeline() = default;
    explicit Timeline(AudioDataPtr whole);

    int64_t length() const { return m_len; }
    const std::vector<Segment>& segments() const { return m_segs; }

    Timeline slice(int64_t a, int64_t b) const;          // frames [a, b)
    void erase(int64_t a, int64_t b);
    void insert(int64_t at, const Timeline& t);
    void replace(int64_t a, int64_t b, const Timeline& t) { erase(a, b); insert(a, t); }

    // Contiguous copy of [a, b) into dst (interleaved stereo).
    void read(int64_t a, int64_t b, float* dst) const;
    // `reuse`: a buffer to fill instead of allocating (used only when nothing else holds it).
    AudioDataPtr materialize(std::shared_ptr<AudioData> reuse = nullptr) const;

private:
    void merge();        // join neighbours that are contiguous in one buffer
    std::vector<Segment> m_segs;
    int64_t m_len = 0;
};

struct Splice {
    int64_t at = 0, removed = 0, inserted = 0;
};

// Old-timeline frame -> new-timeline frame after the splices (applied in order).
// A frame inside a removed range collapses onto the splice point.
int64_t MapFrame(int64_t f, const std::vector<Splice>& splices);

// ---- sample operations (operate on interleaved stereo float, in place)

enum class FadeCurve { Linear, Logarithmic, Cosine };
const char* FadeCurveName(FadeCurve c);
bool ParseFadeCurve(const std::string& s, FadeCurve& out);

// Gain g(i) of sample i of an n-sample fade-in: g(0) = 0, g(n-1) = 1, monotonic.
double FadeInGain(int64_t i, int64_t n, FadeCurve c);

void ApplyGain(float* x, int64_t frames, double gainL, double gainR);
void ApplyFade(float* x, int64_t frames, bool fadeIn, FadeCurve c);
// Peak |sample| per channel over the buffer.
void MeasurePeak(const float* x, int64_t frames, float& peakL, float& peakR);

inline double DbToGain(double db) { return std::pow(10.0, db / 20.0); }
double GainToDb(double g);

} // namespace rm::edit
