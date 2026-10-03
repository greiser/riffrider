#pragma once
// STFT / iSTFT matching torch.stft / torch.istft as the RoFormer models use them:
// periodic Hann window, center=True with reflect padding, onesided, not normalized.
// Stereo is transformed in one complex FFT (left = real, right = imaginary part).
// Owned by: stems piece. Thread-safe (const after construction).
#include <complex>
#include <vector>

namespace rm::sep {

class Stft {
public:
    Stft(int nfft, int hop);
    int nfft() const { return m_n; }
    int hop() const { return m_hop; }
    int bins() const { return m_n / 2 + 1; }
    int frames(int length) const { return length / m_hop + 1; }

    // left/right: `length` samples. Output: spec[(t * bins + f) * 4 + s * 2 + c] (s = channel, c = re/im),
    // i.e. the model's "b t (f s c)" layout.
    void forward(const float* left, const float* right, int length, float* spec) const;

    // Inverse of one stem: masked spectrum in the same layout -> left/right (`length` samples).
    // `scratch` is reused between calls (resized as needed).
    void inverse(const float* spec, int length, float* left, float* right, std::vector<float>& scratch) const;

    // In-place complex FFT of nfft() points (inverse: unnormalized).
    void fft(std::complex<float>* a, bool inverse) const;
    const std::vector<float>& window() const { return m_window; }

private:
    int m_n, m_hop, m_log2;
    std::vector<float> m_window;
    std::vector<std::complex<float>> m_tw;
    std::vector<int> m_rev;
};

} // namespace rm::sep
