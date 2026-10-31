#include "loop/SongSections.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <random>

namespace rm {
namespace {

using Mat = std::vector<std::vector<double>>;

// ---- tuning (chosen on the SALAMI eval set with src/loop/eval/sections_proto.py; see ARCHITECTURE.md) ----
constexpr int kKernel = 32;          // checkerboard half-size (beats) for the boundary novelty
constexpr int kFineKernel = 4;       // checkerboard half-size for placing a boundary exactly
constexpr int kPeakWindow = 16;      // a boundary is the highest novelty within +-16 beats
constexpr int kMinBeats = 8;         // sections are at least 8 beats long
constexpr double kSecondsPerSection = 16.0;
constexpr double kBarBonus = 1.3;    // novelty on a bar line counts 30 % more
constexpr int kRefine = 2;           // a boundary moves to the bar line within +-2 beats with the sharpest local change
constexpr int kSfHistory = 8;        // structural features: beats of history per row
constexpr double kSfKappa = 0.04;    // nearest neighbors: 4 % of the beats
constexpr double kSfSigmaTime = 8.0, kSfSigmaLag = 0.5;
constexpr int kSfShift = 2;
constexpr double kNoiseWeight = 0.5;
constexpr int kMfccFirst = 1, kMfccEnd = 13;   // MFCC 1..12 for the timbre (c0 is loudness)
constexpr int kLabelClusters = 3;
constexpr int kMaxLabelRows = 640;   // the spectral clustering groups beats beyond this many

double Median(std::vector<double> v)
{
    if (v.empty()) return 0.0;
    const size_t m = v.size() / 2;
    std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(m), v.end());
    if (v.size() % 2) return v[m];
    const double hi = v[m];
    return 0.5 * (hi + *std::max_element(v.begin(), v.begin() + std::ptrdiff_t(m)));
}

// numpy.percentile with linear interpolation.
double Percentile(std::vector<double> v, double q)
{
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    const double pos = q / 100.0 * double(v.size() - 1);
    const size_t lo = size_t(std::floor(pos)), hi = std::min(v.size() - 1, lo + 1);
    return v[lo] + (v[hi] - v[lo]) * (pos - double(lo));
}

Mat Columns(const Mat& x, int c0, int c1)
{
    Mat o(x.size());
    for (size_t i = 0; i < x.size(); ++i) o[i].assign(x[i].begin() + c0, x[i].begin() + std::min<int>(c1, int(x[i].size())));
    return o;
}

Mat ZScore(Mat x)
{
    if (x.empty()) return x;
    const size_t n = x.size(), d = x[0].size();
    for (size_t k = 0; k < d; ++k) {
        double m = 0;
        for (size_t i = 0; i < n; ++i) m += x[i][k];
        m /= double(n);
        double v = 0;
        for (size_t i = 0; i < n; ++i) v += (x[i][k] - m) * (x[i][k] - m);
        const double sd = std::sqrt(v / double(n)) + 1e-9;
        for (size_t i = 0; i < n; ++i) x[i][k] = (x[i][k] - m) / sd;
    }
    return x;
}

Mat UnitRows(Mat x, double scale = 1.0)
{
    for (auto& r : x) {
        const double nr = std::sqrt(std::inner_product(r.begin(), r.end(), r.begin(), 0.0)) + 1e-9;
        for (double& v : r) v = v / nr * scale;
    }
    return x;
}

Mat HStack(const Mat& a, const Mat& b)
{
    Mat o(a);
    for (size_t i = 0; i < o.size(); ++i) o[i].insert(o[i].end(), b[i].begin(), b[i].end());
    return o;
}

// Cosine self-similarity, row-major n x n.
std::vector<double> Ssm(const Mat& x)
{
    const Mat u = UnitRows(x);
    const size_t n = u.size();
    std::vector<double> s(n * n);
    for (size_t i = 0; i < n; ++i)
        for (size_t j = i; j < n; ++j) s[i * n + j] = s[j * n + i] = std::inner_product(u[i].begin(), u[i].end(), u[j].begin(), 0.0);
    return s;
}

// Foote checkerboard novelty with a Gaussian-tapered kernel of half-size h; edges repeat the border.
std::vector<double> Checkerboard(const std::vector<double>& S, int n, int h)
{
    std::vector<double> g(size_t(2 * h)), sg(size_t(2 * h));
    for (int a = 0; a < 2 * h; ++a) {
        const double u = a - h + 0.5;
        g[size_t(a)] = std::exp(-0.5 * std::pow(u / (h / 2.0), 2));
        sg[size_t(a)] = u > 0 ? 1.0 : -1.0;
    }
    std::vector<double> out(static_cast<size_t>(n), 0.0);
    for (int i = 2; i < n; ++i) {
        double s = 0;
        for (int a = 0; a < 2 * h; ++a) {
            const int x = std::clamp(i + a - h, 0, n - 1);
            const double* row = &S[size_t(x) * size_t(n)];
            double r = 0;
            for (int b = 0; b < 2 * h; ++b) r += row[std::clamp(i + b - h, 0, n - 1)] * g[size_t(b)] * sg[size_t(b)];
            s += r * g[size_t(a)] * sg[size_t(a)];
        }
        out[size_t(i)] = std::max(0.0, s);
    }
    return out;
}

// x - median, clipped at 0, scaled so that the 99th percentile is 1.
std::vector<double> Norm01(std::vector<double> x)
{
    const double m = Median(x);
    for (double& v : x) v -= m;
    const double p = Percentile(x, 99.0) + 1e-9;
    for (double& v : x) v = std::max(0.0, v) / p;
    return x;
}

// numpy.convolve(x, ones(w) / w, mode="same") for an even w (zeros outside).
std::vector<double> MovingMean(const std::vector<double>& x, int w)
{
    const int n = int(x.size()), off = (w - 1) / 2;
    std::vector<double> o(x.size(), 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0;
        for (int m = 0; m < w; ++m) {
            const int k = i + off - m;
            if (k >= 0 && k < n) s += x[size_t(k)];
        }
        o[size_t(i)] = s / w;
    }
    return o;
}

// Per-beat probability that the audio is not music (crowd noise, talk, silence): quiet against the
// song and no clear pitch class. Logistic rule fitted on half of the eval set (sections_proto.py).
std::vector<double> NoiseProbability(const SectionInput& in)
{
    const size_t n = in.mfcc.size();
    std::vector<double> c0(n), peak(n);
    for (size_t i = 0; i < n; ++i) {
        c0[i] = in.mfcc[i][0];
        peak[i] = *std::max_element(in.chroma[i].begin(), in.chroma[i].end());
    }
    const double med = Median(c0);
    for (double& v : c0) v -= med;
    c0 = MovingMean(c0, 8);
    peak = MovingMean(peak, 8);
    std::vector<double> z(n);
    for (size_t i = 0; i < n; ++i) {
        const double x = -0.78 - 0.0434 * c0[i] - 11.5 * (peak[i] - 0.5);
        z[i] = 1.0 / (1.0 + std::exp(-x));
    }
    return z;
}

// 1-D Gaussian filter (scipy.ndimage, truncate 4, mode "nearest") along rows or columns of an n x m matrix.
void Gaussian(std::vector<double>& a, int n, int m, double sigma, bool alongRows)
{
    const int r = int(4.0 * sigma + 0.5);
    if (r < 1) return;
    std::vector<double> w(size_t(2 * r + 1));
    double ws = 0;
    for (int t = -r; t <= r; ++t) ws += w[size_t(t + r)] = std::exp(-0.5 * t * t / (sigma * sigma));
    for (double& v : w) v /= ws;
    std::vector<double> out(a.size());
    if (alongRows) {          // filter over the row index i (time)
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < m; ++j) out[size_t(i) * size_t(m) + size_t(j)] = 0;
        for (int i = 0; i < n; ++i)
            for (int t = -r; t <= r; ++t) {
                const double wt = w[size_t(t + r)];
                const double* src = &a[size_t(std::clamp(i + t, 0, n - 1)) * size_t(m)];
                double* dst = &out[size_t(i) * size_t(m)];
                for (int j = 0; j < m; ++j) dst[j] += wt * src[j];
            }
    } else {
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < m; ++j) {
                double s = 0;
                for (int t = -r; t <= r; ++t) s += w[size_t(t + r)] * a[size_t(i) * size_t(m) + size_t(std::clamp(j + t, 0, m - 1))];
                out[size_t(i) * size_t(m) + size_t(j)] = s;
            }
    }
    a.swap(out);
}

// Structural features (Serra et al. 2014): novelty of the time-lag recurrence of 8-beat feature histories.
std::vector<double> StructuralNovelty(const Mat& chromaZ, const Mat& mfccZ)
{
    const Mat x = HStack(UnitRows(chromaZ, 0.5), UnitRows(mfccZ, 0.5));
    const int n = int(x.size()), d = int(x[0].size());
    std::vector<double> D(static_cast<size_t>(n) * size_t(n), 0.0);
    for (int i = 0; i < n; ++i)
        for (int j = i + 1; j < n; ++j) {
            double s = 0;
            for (int e = 0; e < kSfHistory; ++e) {
                const auto& a = x[size_t(std::max(0, i - e))];
                const auto& b = x[size_t(std::max(0, j - e))];
                for (int k = 0; k < d; ++k) s += (a[size_t(k)] - b[size_t(k)]) * (a[size_t(k)] - b[size_t(k)]);
            }
            D[size_t(i) * size_t(n) + size_t(j)] = D[size_t(j) * size_t(n) + size_t(i)] = s;
        }
    const int k = std::max(2, int(kSfKappa * n));
    std::vector<double> th(static_cast<size_t>(n));
    std::vector<double> row(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        std::copy(&D[size_t(i) * size_t(n)], &D[size_t(i) * size_t(n)] + n, row.begin());
        std::nth_element(row.begin(), row.begin() + std::min(k, n - 1), row.end());
        th[size_t(i)] = row[size_t(std::min(k, n - 1))];
    }
    std::vector<double> L(static_cast<size_t>(n) * size_t(n));
    for (int i = 0; i < n; ++i)
        for (int l = 0; l < n; ++l) {
            const int j = (i + l) % n;
            const double v = D[size_t(i) * size_t(n) + size_t(j)];
            L[size_t(i) * size_t(n) + size_t(l)] = (v <= th[size_t(i)] && v <= th[size_t(j)]) ? 1.0 : 0.0;
        }
    Gaussian(L, n, n, kSfSigmaTime, true);
    Gaussian(L, n, n, kSfSigmaLag, false);
    std::vector<double> c(static_cast<size_t>(n), 0.0);
    for (int i = 1; i < n; ++i) {
        double s = 0;
        for (int l = 0; l < n; ++l) {
            const double dv = L[size_t(i) * size_t(n) + size_t(l)] - L[size_t(i - 1) * size_t(n) + size_t(l)];
            s += dv * dv;
        }
        c[size_t(i)] = s;
    }
    // The rows look back 8 beats, so a change shows up a little late: move the curve 2 beats earlier.
    std::vector<double> o(static_cast<size_t>(n), 0.0);
    for (int i = 0; i + kSfShift < n; ++i) o[size_t(i)] = c[size_t(i + kSfShift)];
    return o;
}

// ---- spectral clustering of the beats (McFee & Ellis 2014) ---------------------------------------
std::vector<int> KMeans(const Mat& X, int k, int restarts)
{
    const int n = int(X.size()), d = int(X[0].size());
    std::mt19937 rng(0);
    auto uni = [&] { return double(rng()) / 4294967296.0; };
    auto dist2 = [&](const std::vector<double>& a, const std::vector<double>& b) {
        double s = 0;
        for (int q = 0; q < d; ++q) s += (a[size_t(q)] - b[size_t(q)]) * (a[size_t(q)] - b[size_t(q)]);
        return s;
    };
    std::vector<int> best(static_cast<size_t>(n), 0);
    double bestCost = std::numeric_limits<double>::infinity();
    for (int r = 0; r < restarts; ++r) {
        Mat c;
        c.push_back(X[size_t(std::min(n - 1, int(uni() * n)))]);
        std::vector<double> dm(static_cast<size_t>(n));
        while (int(c.size()) < k) {
            double tot = 0;
            for (int i = 0; i < n; ++i) {
                double m = std::numeric_limits<double>::infinity();
                for (const auto& cc : c) m = std::min(m, dist2(X[size_t(i)], cc));
                tot += dm[size_t(i)] = m;
            }
            int pick = std::min(n - 1, int(uni() * n));
            if (tot > 0) {
                double u = uni() * tot;
                for (int i = 0; i < n; ++i) { u -= dm[size_t(i)]; if (u <= 0) { pick = i; break; } }
            }
            c.push_back(X[size_t(pick)]);
        }
        std::vector<int> lab(static_cast<size_t>(n), 0);
        for (int it = 0; it < 50; ++it) {
            for (int i = 0; i < n; ++i) {
                double m = std::numeric_limits<double>::infinity();
                for (int q = 0; q < k; ++q)
                    if (const double v = dist2(X[size_t(i)], c[size_t(q)]); v < m) { m = v; lab[size_t(i)] = q; }
            }
            Mat nc(static_cast<size_t>(k), std::vector<double>(static_cast<size_t>(d), 0.0));
            std::vector<int> cnt(static_cast<size_t>(k), 0);
            for (int i = 0; i < n; ++i) {
                ++cnt[size_t(lab[size_t(i)])];
                for (int q = 0; q < d; ++q) nc[size_t(lab[size_t(i)])][size_t(q)] += X[size_t(i)][size_t(q)];
            }
            bool same = true;
            for (int q = 0; q < k; ++q) {
                if (!cnt[size_t(q)]) { nc[size_t(q)] = c[size_t(q)]; continue; }
                for (double& v : nc[size_t(q)]) v /= cnt[size_t(q)];
                if (dist2(nc[size_t(q)], c[size_t(q)]) > 1e-16) same = false;
            }
            c.swap(nc);
            if (same) break;
        }
        double cost = 0;
        for (int i = 0; i < n; ++i) cost += dist2(X[size_t(i)], c[size_t(lab[size_t(i)])]);
        if (cost < bestCost) { bestCost = cost; best = lab; }
    }
    return best;
}

// Cluster per row (beat or beat group): recurrence (mutual k-NN affinity, diagonal median filter) +
// MFCC path, normalized Laplacian, the 3 smoothest eigenvectors, k-means.
std::vector<int> SpectralClusters(const Mat& rec, const Mat& path, int k)
{
    const int n = int(rec.size());
    if (n < 2 * k + 8) return std::vector<int>(size_t(n), 0);
    constexpr int kWidth = 3;
    const int knn = std::min(n - 1, std::max(2, int(2.0 * std::ceil(std::sqrt(double(n - 2 * kWidth + 1))))));
    const double inf = std::numeric_limits<double>::infinity();
    std::vector<double> D(static_cast<size_t>(n) * size_t(n), inf);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            if (std::abs(i - j) < kWidth) continue;
            double s = 0;
            for (size_t q = 0; q < rec[0].size(); ++q) s += (rec[size_t(i)][q] - rec[size_t(j)][q]) * (rec[size_t(i)][q] - rec[size_t(j)][q]);
            D[size_t(i) * size_t(n) + size_t(j)] = std::sqrt(s);
        }
    std::vector<double> kth(static_cast<size_t>(n), inf);
    std::vector<char> nb(static_cast<size_t>(n) * size_t(n), 0);
    std::vector<int> idx(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        std::iota(idx.begin(), idx.end(), 0);
        const double* r = &D[size_t(i) * size_t(n)];
        std::partial_sort(idx.begin(), idx.begin() + knn, idx.end(), [&](int a, int b) { return r[a] < r[b] || (r[a] == r[b] && a < b); });
        for (int t = 0; t < knn; ++t)
            if (std::isfinite(r[idx[size_t(t)]])) nb[size_t(i) * size_t(n) + size_t(idx[size_t(t)])] = 1;
        kth[size_t(i)] = r[idx[size_t(knn - 1)]];
    }
    std::vector<double> fin;
    for (double v : kth) if (std::isfinite(v)) fin.push_back(v);
    const double bw = Median(fin) + 1e-9;
    std::vector<double> R(static_cast<size_t>(n) * size_t(n), 0.0);
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            if (nb[size_t(i) * size_t(n) + size_t(j)] && nb[size_t(j) * size_t(n) + size_t(i)])
                R[size_t(i) * size_t(n) + size_t(j)] = std::exp(-D[size_t(i) * size_t(n) + size_t(j)] / bw);
    // Median along the diagonals (time lag), 7 wide.
    std::vector<double> Rf(R.size());
    std::vector<double> win;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) {
            win.clear();
            for (int t = -3; t <= 3; ++t)
                if (i + t >= 0 && i + t < n && j + t >= 0 && j + t < n) win.push_back(R[size_t(i + t) * size_t(n) + size_t(j + t)]);
            Rf[size_t(i) * size_t(n) + size_t(j)] = Median(win);
        }
    // Path: similarity of successive rows' timbre.
    std::vector<double> pd(size_t(n - 1));
    for (int i = 0; i + 1 < n; ++i) {
        double s = 0;
        for (size_t q = 0; q < path[0].size(); ++q) s += (path[size_t(i + 1)][q] - path[size_t(i)][q]) * (path[size_t(i + 1)][q] - path[size_t(i)][q]);
        pd[size_t(i)] = s;
    }
    const double sig = Median(pd) + 1e-9;
    std::vector<double> ps(pd.size());
    for (size_t i = 0; i < pd.size(); ++i) ps[i] = std::exp(-pd[i] / sig);
    std::vector<double> dp(static_cast<size_t>(n), 0.0), dr(size_t(n), 0.0);
    for (int i = 0; i < n; ++i) {
        if (i > 0) dp[size_t(i)] += ps[size_t(i - 1)];
        if (i + 1 < n) dp[size_t(i)] += ps[size_t(i)];
        for (int j = 0; j < n; ++j) dr[size_t(i)] += Rf[size_t(i) * size_t(n) + size_t(j)];
    }
    double num = 0, den = 0;
    for (int i = 0; i < n; ++i) { num += dp[size_t(i)] * (dp[size_t(i)] + dr[size_t(i)]); den += std::pow(dp[size_t(i)] + dr[size_t(i)], 2); }
    const double mu = den > 0 ? num / den : 0.5;
    std::vector<double> A(Rf.size());
    for (size_t q = 0; q < Rf.size(); ++q) A[q] = mu * Rf[q];
    for (int i = 0; i + 1 < n; ++i) {
        A[size_t(i) * size_t(n) + size_t(i + 1)] += (1 - mu) * ps[size_t(i)];
        A[size_t(i + 1) * size_t(n) + size_t(i)] += (1 - mu) * ps[size_t(i)];
    }
    std::vector<double> dm(static_cast<size_t>(n), 0.0);
    for (int i = 0; i < n; ++i) {
        double s = 0;
        for (int j = 0; j < n; ++j) s += A[size_t(i) * size_t(n) + size_t(j)];
        dm[size_t(i)] = 1.0 / std::sqrt(s + 1e-9);
    }
    std::vector<double> Lp(A.size());
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            Lp[size_t(i) * size_t(n) + size_t(j)] = (i == j ? 1.0 : 0.0) - dm[size_t(i)] * A[size_t(i) * size_t(n) + size_t(j)] * dm[size_t(j)];
    std::vector<double> ev;
    Mat V;
    SymmetricEigen(Lp, n, ev, V);
    // The k smoothest eigenvectors, median-filtered over 9 rows, rows normalized.
    Mat X(static_cast<size_t>(n), std::vector<double>(static_cast<size_t>(k)));
    std::vector<double> w;
    for (int q = 0; q < k; ++q)
        for (int i = 0; i < n; ++i) {
            w.clear();
            for (int t = std::max(0, i - 4); t <= std::min(n - 1, i + 4); ++t) w.push_back(V[size_t(q)][size_t(t)]);
            X[size_t(i)][size_t(q)] = Median(w);
        }
    X = UnitRows(X);
    return KMeans(X, k, 4);
}

} // namespace

// ---------------------------------------------------------------------------------------------------
void SymmetricEigen(const std::vector<double>& a, int n, std::vector<double>& d, std::vector<std::vector<double>>& vectors)
{
    // Row-major work matrix V (n x n); columns become the eigenvectors.
    std::vector<double> V(a);
    auto at = [&](int i, int j) -> double& { return V[size_t(i) * size_t(n) + size_t(j)]; };
    d.assign(size_t(n), 0.0);
    std::vector<double> e(static_cast<size_t>(n), 0.0);
    for (int j = 0; j < n; ++j) d[size_t(j)] = at(n - 1, j);
    // Householder tridiagonalization (tred2).
    for (int i = n - 1; i > 0; --i) {
        double scale = 0.0, h = 0.0;
        for (int k = 0; k < i; ++k) scale += std::abs(d[size_t(k)]);
        if (scale == 0.0) {
            e[size_t(i)] = d[size_t(i - 1)];
            for (int j = 0; j < i; ++j) {
                d[size_t(j)] = at(i - 1, j);
                at(i, j) = 0.0;
                at(j, i) = 0.0;
            }
        } else {
            for (int k = 0; k < i; ++k) {
                d[size_t(k)] /= scale;
                h += d[size_t(k)] * d[size_t(k)];
            }
            double f = d[size_t(i - 1)];
            double g = std::sqrt(h);
            if (f > 0) g = -g;
            e[size_t(i)] = scale * g;
            h = h - f * g;
            d[size_t(i - 1)] = f - g;
            for (int j = 0; j < i; ++j) e[size_t(j)] = 0.0;
            for (int j = 0; j < i; ++j) {
                f = d[size_t(j)];
                at(j, i) = f;
                g = e[size_t(j)] + at(j, j) * f;
                for (int k = j + 1; k <= i - 1; ++k) {
                    g += at(k, j) * d[size_t(k)];
                    e[size_t(k)] += at(k, j) * f;
                }
                e[size_t(j)] = g;
            }
            f = 0.0;
            for (int j = 0; j < i; ++j) {
                e[size_t(j)] /= h;
                f += e[size_t(j)] * d[size_t(j)];
            }
            const double hh = f / (h + h);
            for (int j = 0; j < i; ++j) e[size_t(j)] -= hh * d[size_t(j)];
            for (int j = 0; j < i; ++j) {
                f = d[size_t(j)];
                g = e[size_t(j)];
                for (int k = j; k <= i - 1; ++k) at(k, j) -= (f * e[size_t(k)] + g * d[size_t(k)]);
                d[size_t(j)] = at(i - 1, j);
                at(i, j) = 0.0;
            }
        }
        d[size_t(i)] = h;
    }
    for (int i = 0; i < n - 1; ++i) {
        at(n - 1, i) = at(i, i);
        at(i, i) = 1.0;
        const double h = d[size_t(i + 1)];
        if (h != 0.0) {
            for (int k = 0; k <= i; ++k) d[size_t(k)] = at(k, i + 1) / h;
            for (int j = 0; j <= i; ++j) {
                double g = 0.0;
                for (int k = 0; k <= i; ++k) g += at(k, i + 1) * at(k, j);
                for (int k = 0; k <= i; ++k) at(k, j) -= g * d[size_t(k)];
            }
        }
        for (int k = 0; k <= i; ++k) at(k, i + 1) = 0.0;
    }
    for (int j = 0; j < n; ++j) {
        d[size_t(j)] = at(n - 1, j);
        at(n - 1, j) = 0.0;
    }
    if (n > 0) at(n - 1, n - 1) = 1.0;
    if (n > 0) e[0] = 0.0;
    // Implicit QL (tql2).
    for (int i = 1; i < n; ++i) e[size_t(i - 1)] = e[size_t(i)];
    if (n > 0) e[size_t(n - 1)] = 0.0;
    double f = 0.0, tst1 = 0.0;
    const double eps = std::pow(2.0, -52.0);
    for (int l = 0; l < n; ++l) {
        tst1 = std::max(tst1, std::abs(d[size_t(l)]) + std::abs(e[size_t(l)]));
        int m = l;
        while (m < n) {
            if (std::abs(e[size_t(m)]) <= eps * tst1) break;
            ++m;
        }
        if (m == n) m = n - 1;
        if (m > l) {
            int iter = 0;
            do {
                if (++iter > 60) break;
                double g = d[size_t(l)];
                double p = (d[size_t(l + 1)] - g) / (2.0 * e[size_t(l)]);
                double r = std::hypot(p, 1.0);
                if (p < 0) r = -r;
                d[size_t(l)] = e[size_t(l)] / (p + r);
                d[size_t(l + 1)] = e[size_t(l)] * (p + r);
                const double dl1 = d[size_t(l + 1)];
                double h = g - d[size_t(l)];
                for (int i = l + 2; i < n; ++i) d[size_t(i)] -= h;
                f += h;
                p = d[size_t(m)];
                double c = 1.0, c2 = c, c3 = c;
                const double el1 = e[size_t(l + 1)];
                double s = 0.0, s2 = 0.0;
                for (int i = m - 1; i >= l; --i) {
                    c3 = c2;
                    c2 = c;
                    s2 = s;
                    g = c * e[size_t(i)];
                    h = c * p;
                    r = std::hypot(p, e[size_t(i)]);
                    e[size_t(i + 1)] = s * r;
                    s = e[size_t(i)] / r;
                    c = p / r;
                    p = c * d[size_t(i)] - s * g;
                    d[size_t(i + 1)] = h + s * (c * g + s * d[size_t(i)]);
                    for (int k = 0; k < n; ++k) {
                        double* row = &V[size_t(k) * size_t(n)];
                        h = row[i + 1];
                        row[i + 1] = s * row[i] + c * h;
                        row[i] = c * row[i] - s * h;
                    }
                }
                p = -s * s2 * c3 * el1 * e[size_t(l)] / dl1;
                e[size_t(l)] = s * p;
                d[size_t(l)] = c * p;
            } while (std::abs(e[size_t(l)]) > eps * tst1);
        }
        d[size_t(l)] = d[size_t(l)] + f;
        e[size_t(l)] = 0.0;
    }
    std::vector<int> order(static_cast<size_t>(n));
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](int x, int y) { return d[size_t(x)] < d[size_t(y)]; });
    std::vector<double> dv(static_cast<size_t>(n));
    vectors.assign(size_t(n), std::vector<double>(size_t(n)));
    for (int q = 0; q < n; ++q) {
        dv[size_t(q)] = d[size_t(order[size_t(q)])];
        for (int k = 0; k < n; ++k) vectors[size_t(q)][size_t(k)] = at(k, order[size_t(q)]);
    }
    d.swap(dv);
}

std::vector<SectionCut> DetectSections(const SectionInput& in)
{
    const int n = int(in.beatTimes.size());
    std::vector<SectionCut> out;
    if (n < 4 * kMinBeats || int(in.chroma.size()) != n || int(in.mfcc.size()) != n || int(in.pitch.size()) != n) return out;

    const Mat chromaZ = ZScore(in.chroma);
    const Mat mfccZ = ZScore(Columns(in.mfcc, kMfccFirst, kMfccEnd));

    // ---- boundary novelty ----
    std::vector<double> nov(static_cast<size_t>(n), 0.0);
    const std::vector<double> sm = Ssm(mfccZ), sc = Ssm(chromaZ);
    {
        const auto a = Norm01(Checkerboard(sm, n, kKernel)), b = Norm01(Checkerboard(sc, n, kKernel));
        const auto c = Norm01(StructuralNovelty(chromaZ, mfccZ));
        for (int i = 0; i < n; ++i) nov[size_t(i)] = a[size_t(i)] + b[size_t(i)] + c[size_t(i)];
    }
    const std::vector<double> z = NoiseProbability(in);
    for (int i = 0; i < n; ++i) {
        double m1 = 0, m0 = 0;
        for (int t = 0; t < 4; ++t) {
            m1 += z[size_t(std::min(n - 1, i + t))];
            m0 += z[size_t(std::max(0, i - 4 + t))];
        }
        nov[size_t(i)] += kNoiseWeight * std::abs(m1 - m0) / 4.0 / 0.5;
    }
    for (int i = 0; i < n; ++i)
        if (in.barStart[size_t(i)]) nov[size_t(i)] *= kBarBonus;

    // ---- peaks: about one per 16 s, at least 8 beats apart ----
    std::vector<int> cand;
    for (int i = 2; i < n - 2; ++i) {
        if (nov[size_t(i)] <= 0) continue;
        const double mx = *std::max_element(nov.begin() + std::max(0, i - kPeakWindow), nov.begin() + std::min(n, i + kPeakWindow + 1));
        if (nov[size_t(i)] == mx) cand.push_back(i);
    }
    std::stable_sort(cand.begin(), cand.end(), [&](int a, int b) { return nov[size_t(a)] > nov[size_t(b)]; });
    const int target = std::max(1, int(std::lround(in.durationSeconds / kSecondsPerSection)));
    std::vector<int> cuts;
    for (int c : cand) {
        if (int(cuts.size()) >= target - 1) break;
        bool ok = true;
        for (int x : cuts) if (std::abs(c - x) < kMinBeats) ok = false;
        if (ok) cuts.push_back(c);
    }
    std::sort(cuts.begin(), cuts.end());

    // ---- snap each boundary to the bar line within +-2 beats with the sharpest local change ----
    {
        const auto a = Norm01(Checkerboard(sm, n, kFineKernel)), b = Norm01(Checkerboard(sc, n, kFineKernel));
        std::vector<int> moved;
        for (int c : cuts) {
            const int lo = std::max(1, c - kRefine), hi = std::min(n - 1, c + kRefine + 1);
            // A bar line whenever one of them shows any local change; only when none does (a pickup, a
            // dropped beat in a live take) the sharpest beat in between.
            int best = c;
            double bv = -1;
            for (int i = lo; i < hi; ++i) {
                const double v = (a[size_t(i)] + b[size_t(i)]) * (in.barStart[size_t(i)] ? 1000.0 : 1.0);
                if (v > bv) { bv = v; best = i; }
            }
            moved.push_back(best);
        }
        std::sort(moved.begin(), moved.end());
        moved.erase(std::unique(moved.begin(), moved.end()), moved.end());
        cuts.swap(moved);
    }

    // ---- segments; crowd noise / talk / silence at either end ----
    std::vector<std::pair<int, int>> segs;
    {
        int prev = 0;
        for (int c : cuts) { if (c > prev) segs.push_back({prev, c}); prev = c; }
        segs.push_back({prev, n});
    }
    const int ns = int(segs.size());
    std::vector<char> noise(static_cast<size_t>(ns), 0);
    auto noisy = [&](int s) {
        double m = 0;
        for (int i = segs[size_t(s)].first; i < segs[size_t(s)].second; ++i) m += z[size_t(i)];
        return m / std::max(1, segs[size_t(s)].second - segs[size_t(s)].first) > 0.5;
    };
    for (int s = 0; s < ns && noisy(s); ++s) noise[size_t(s)] = 1;
    for (int s = ns - 1; s >= 0 && noisy(s); --s) noise[size_t(s)] = 1;
    if (std::all_of(noise.begin(), noise.end(), [](char c) { return c != 0; })) std::fill(noise.begin(), noise.end(), 0);

    // ---- labels: majority spectral cluster of each music section ----
    int a0 = n, b0 = 0;
    for (int s = 0; s < ns; ++s)
        if (!noise[size_t(s)]) { a0 = std::min(a0, segs[size_t(s)].first); b0 = std::max(b0, segs[size_t(s)].second); }
    std::vector<int> beatCluster(static_cast<size_t>(n), 0);
    if (b0 > a0) {
        const int m = b0 - a0;
        const int group = std::max(1, (m + kMaxLabelRows - 1) / kMaxLabelRows);
        const int rows = (m + group - 1) / group;
        auto span = [&](const Mat& x, int c0, int c1) {
            Mat o;
            for (int i = a0; i < b0; ++i) o.push_back(std::vector<double>(x[size_t(i)].begin() + c0, x[size_t(i)].begin() + c1));
            return ZScore(o);
        };
        const Mat cz = UnitRows(span(in.chroma, 0, 12)), pz = UnitRows(span(in.pitch, 0, int(in.pitch[0].size()))),
                  mz = span(in.mfcc, kMfccFirst, kMfccEnd);
        Mat rec(static_cast<size_t>(rows)), path(static_cast<size_t>(rows));
        const Mat mu = UnitRows(mz);
        for (int r = 0; r < rows; ++r) {
            std::vector<double> rv(cz[0].size() + pz[0].size() + mu[0].size(), 0.0), pv(mz[0].size(), 0.0);
            int cnt = 0;
            for (int i = r * group; i < std::min(m, (r + 1) * group); ++i, ++cnt) {
                size_t q = 0;
                for (double v : cz[size_t(i)]) rv[q++] += v;
                for (double v : pz[size_t(i)]) rv[q++] += v;
                for (double v : mu[size_t(i)]) rv[q++] += v;
                for (size_t t = 0; t < pv.size(); ++t) pv[t] += mz[size_t(i)][t];
            }
            for (double& v : rv) v /= std::max(1, cnt);
            for (double& v : pv) v /= std::max(1, cnt);
            rec[size_t(r)] = rv;
            path[size_t(r)] = pv;
        }
        const std::vector<int> cl = SpectralClusters(rec, path, kLabelClusters);
        for (int i = a0; i < b0; ++i) beatCluster[size_t(i)] = cl[size_t((i - a0) / group)];
    }
    std::vector<int> renum(kLabelClusters, -1);
    int next = 0;
    for (int s = 0; s < ns; ++s) {
        SectionCut c;
        c.beat = segs[size_t(s)].first;
        if (noise[size_t(s)]) {
            c.label = segs[size_t(s)].first < a0 ? "Intro" : "Outro";
        } else {
            std::vector<int> cnt(kLabelClusters, 0);
            for (int i = segs[size_t(s)].first; i < segs[size_t(s)].second; ++i) ++cnt[size_t(beatCluster[size_t(i)])];
            const int k = int(std::max_element(cnt.begin(), cnt.end()) - cnt.begin());
            if (renum[size_t(k)] < 0) renum[size_t(k)] = next++;
            c.label = std::string(1, char('A' + renum[size_t(k)]));
        }
        out.push_back(c);
    }
    return out;
}

} // namespace rm
