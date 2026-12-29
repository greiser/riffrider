#pragma once
// A small neural network that hears where a song's sections change. Owned by: loop/region piece.
//
// Pure computation, no wx, nothing downloaded: the weights are compiled into the app (sections-net.bin,
// written by src/loop/eval/sections_net_export.py from a network trained by sections_net_train.py on the
// Harmonix Set's mel-spectrograms and the SALAMI Internet Archive training songs; see ARCHITECTURE.md).
//
// Input: the song as an 80-band mel-spectrogram at 22.05 kHz (2048-sample Hann window, hop 1024 = 46.4 ms,
// the Harmonix Set's format), in dB below the song's loudest cell over an 80 dB range.
// Network: three 3x3 convolutions over time x frequency (pooling to 10 bands and to 92.9 ms steps), then
// dilated convolutions over time (the last ones see about a minute and a half either side).
// Output per 92.9 ms step: the probability that a section starts here, that a beat / a bar starts here,
// and what kind of section this is (intro, verse, chorus, bridge, instrumental, outro, silence, other).
#include "audio/AudioTypes.h"

#include <cstddef>
#include <vector>

namespace rm {

inline constexpr int kSectionNetClasses = 8;
inline constexpr int kSectionNetMelBands = 80;

struct SectionNetOutput {
    bool valid = false;
    double stepSeconds = 0;                          // step i is centered on (i + 0.5) * stepSeconds
    std::vector<float> boundary, beat, downbeat;     // probabilities per step
    std::vector<float> classes;                      // steps x kSectionNetClasses, each row sums to 1
    double seconds = 0;                              // time it took
};

// melOut (dev): the normalized mel-spectrogram, frames x kSectionNetMelBands.
SectionNetOutput RunSectionNet(const AudioData& audio, std::vector<float>* melOut = nullptr);

// The network on a given normalized mel-spectrogram (frames x 80), for the checks.
SectionNetOutput RunSectionNetOnMel(const std::vector<float>& mel, int frames);

// Largest difference between this code's outputs and the training script's on the reference input stored
// with the weights; --loop-selftest wants it near 0. Negative when the weights are missing or unreadable.
double SectionNetSelfCheck();

} // namespace rm
