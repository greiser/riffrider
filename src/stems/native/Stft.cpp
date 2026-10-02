#include "stems/native/Stft.h"

#include <cmath>
#include <stdexcept>

namespace rm::sep {

Stft::Stft(int nfft, int hop) : m_n(nfft), m_hop(hop)
{
    m_log2 = 0;
    while ((1 << m_log2) < nfft) ++m_log2;
    if ((1 << m_log2) != nfft) throw std::invalid_argument("nfft must be a power of two");
    m_window.resize(size_t(nfft));
    const double pi = 3.14159265358979323846;
    for (int i = 0; i < nfft; ++i) m_window[size_t(i)] = float(0.5 - 0.5 * std::cos(2.0 * pi * i / nfft));   // periodic
    m_tw.resize(size_t(nfft / 2));
    for (int i = 0; i < nfft / 2; ++i)
        m_tw[size_t(i)] = std::complex<float>(float(std::cos(-2.0 * pi * i / nfft)), float(std::sin(-2.0 * pi * i / nfft)));
    m_rev.resize(size_t(nfft));
    for (int i = 0; i < nfft; ++i) {
        int r = 0;
        for (int b = 0; b < m_log2; ++b) if (i & (1 << b)) r |= 1 << (m_log2 - 1 - b);
        m_rev[size_t(i)] = r;
    }
}

void Stft::fft(std::complex<float>* a, bool inverse) const
{
    const int n = m_n;
    for (int i = 0; i < n; ++i) {
        const int r = m_rev[size_t(i)];
        if (i < r) std::swap(a[i], a[r]);
    }
    for (int len = 2; len <= n; len <<= 1) {
        const int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len) {
            for (int k = 0; k < half; ++k) {
                std::complex<float> w = m_tw[size_t(k * step)];
                if (inverse) w = std::conj(w);
                const std::complex<float> u = a[i + k], v = a[i + k + half] * w;
                a[i + k] = u + v;
                a[i + k + half] = u - v;
            }
        }
    }
}

void Stft::forward(const float* left, const float* right, int length, float* spec) const
{
    const int n = m_n, half = n / 2, nb = bins();
    const int T = frames(length);
    std::vector<std::complex<float>> buf(static_cast<size_t>(n));
    auto sample = [&](const float* x, int i) {   // reflect padding by n/2 (torch "reflect": no edge repeat)
        int j = i - half;
        while (j < 0 || j >= length) {
            if (j < 0) j = -j;
            if (j >= length) j = 2 * (length - 1) - j;
        }
        return x[j];
    };
    for (int t = 0; t < T; ++t) {
        const int s0 = t * m_hop;
        const bool inside = s0 - half >= 0 && s0 - half + n <= length;
        for (int i = 0; i < n; ++i) {
            const float w = m_window[size_t(i)];
            const float l = inside ? left[s0 - half + i] : sample(left, s0 + i);
            const float r = inside ? right[s0 - half + i] : sample(right, s0 + i);
            buf[size_t(i)] = {l * w, r * w};
        }
        fft(buf.data(), false);
        float* o = spec + size_t(t) * size_t(nb) * 4;
        for (int k = 0; k < nb; ++k) {
            const std::complex<float> z = buf[size_t(k)], zc = std::conj(buf[size_t((n - k) % n)]);
            const std::complex<float> L = 0.5f * (z + zc);
            const std::complex<float> R = std::complex<float>(0.f, -0.5f) * (z - zc);
            o[k * 4 + 0] = L.real();
            o[k * 4 + 1] = L.imag();
            o[k * 4 + 2] = R.real();
            o[k * 4 + 3] = R.imag();
        }
    }
}

void Stft::inverse(const float* spec, int length, float* left, float* right, std::vector<float>& scratch) const
{
    const int n = m_n, half = n / 2, nb = bins();
    const int T = frames(length);
    const int padded = (T - 1) * m_hop + n;
    scratch.assign(size_t(padded) * 3, 0.f);   // acc L, acc R, envelope
    float* accL = scratch.data();
    float* accR = accL + padded;
    float* env = accR + padded;
    std::vector<std::complex<float>> buf(static_cast<size_t>(n));
    const float inv = 1.0f / float(n);
    for (int t = 0; t < T; ++t) {
        const float* s = spec + size_t(t) * size_t(nb) * 4;
        // Z = X_L + i X_R over the full (Hermitian-extended) spectrum.
        for (int k = 0; k < nb; ++k) {
            float lr = s[k * 4 + 0], li = s[k * 4 + 1], rr = s[k * 4 + 2], ri = s[k * 4 + 3];
            if (k == 0 || k == n / 2) { li = 0.f; ri = 0.f; }   // c2r ignores these imaginary parts
            buf[size_t(k)] = {lr - ri, li + rr};
            if (k > 0 && k < n / 2) buf[size_t(n - k)] = {lr + ri, rr - li};   // conj(XL) + i conj(XR)
        }
        fft(buf.data(), true);
        const int s0 = t * m_hop;
        for (int i = 0; i < n; ++i) {
            const float w = m_window[size_t(i)];
            accL[s0 + i] += buf[size_t(i)].real() * inv * w;
            accR[s0 + i] += buf[size_t(i)].imag() * inv * w;
            env[s0 + i] += w * w;
        }
    }
    for (int i = 0; i < length; ++i) {
        const int j = i + half;
        const float e = j < padded ? env[j] : 0.f;
        const float g = e > 1e-11f ? 1.0f / e : 0.f;
        left[i] = j < padded ? accL[j] * g : 0.f;
        right[i] = j < padded ? accR[j] * g : 0.f;
    }
}

} // namespace rm::sep
