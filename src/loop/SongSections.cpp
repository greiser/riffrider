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

// ---- tuning (chosen on 71 SALAMI songs outside both eval sets; src/loop/eval/sections_train.py) ----
constexpr int kMinBeats = 8;         // sections are at least 8 beats long
constexpr int kPeakWindow = 6;       // a boundary is the highest "change near" within +-6 beats
constexpr int kNetSnap = 1;      // the network's peaks: to a bar line within +-1 beat, else on their own beat
constexpr int kSnap = 2;             // ... placed on the bar line within +-2 beats where the change is most exact
constexpr double kCandidateThreshold = 0.15;   // candidate boundaries: "change near" peaks above this ...
constexpr double kCutKeep = 0.30;              // ... kept while the cut trees give them at least this
constexpr double kSameMerge = 0.5;             // same label on both sides and below this: one section
constexpr double kNoiseSection = 0.6;   // an end piece is noise when its mean noise probability is above this
constexpr double kShortEnd = 2.0;    // seconds: a shorter lead-in / tail joins the Intro / Outro
constexpr double kSoloSure = 0.5;    // a Solo: mean solo probability above this (i4: 0.4 -> 0.5, 8 in 10 chips right),
constexpr double kSoloVoice = 0.6;   // ... mean voice probability below this
constexpr double kSoloSeconds = 8.0; // ... and at least 8 s long
constexpr int kSfHistory = 8;        // structural features: beats of history per row
constexpr double kSfKappa = 0.04;    // nearest neighbors: 4 % of the beats
constexpr double kSfSigmaTime = 8.0, kSfSigmaLag = 0.5;
constexpr int kSfShift = 2;
constexpr int kMfccFirst = 1, kMfccEnd = 13;   // MFCC 1..12 for the timbre (c0 is loudness)
constexpr int kLabelClusters = 3;
constexpr double kLabelJoin = 0.3;          // letters: groups of sections joined while this alike (DiagSim)
constexpr double kLabelClusterBonus = 0.1;  // ... plus this when their beats share a spectral cluster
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


// ---------------------------------------------------------------------------------------------------
namespace {

// sklearn.ensemble.HistGradientBoostingClassifier exported by sections_train.py: P = sigmoid(base + sum of trees).
struct TreeNode { int f; double t; int l, r; double v; };      // f < 0: leaf with value v; x[f] <= t goes left
struct TreeModel {
    const char* name;
    int features;
    double base;
    int trees;
    const int* roots;
    const TreeNode* nodes;
    int refRows;
    const double* refX;          // refRows x features
    const double* refP;          // the training script's probabilities for them
};

#include "loop/SongSectionsTrees.inc"

double Predict(const TreeModel& m, const double* x)
{
    double s = m.base;
    for (int t = 0; t < m.trees; ++t) {
        int k = m.roots[t];
        while (m.nodes[k].f >= 0) k = x[m.nodes[k].f] <= m.nodes[k].t ? m.nodes[k].l : m.nodes[k].r;
        s += m.nodes[k].v;
    }
    return 1.0 / (1.0 + std::exp(-s));
}

std::vector<double> PredictRows(const TreeModel& m, const Mat& X)
{
    std::vector<double> p(X.size());
    for (size_t i = 0; i < X.size(); ++i) p[i] = Predict(m, X[i].data());
    return p;
}

// max of x over [i - w, i + w] (clipped to the song)
std::vector<double> LocalMax(const std::vector<double>& x, int w)
{
    const int n = int(x.size());
    std::vector<double> o(x.size());
    for (int i = 0; i < n; ++i) o[size_t(i)] = *std::max_element(x.begin() + std::max(0, i - w), x.begin() + std::min(n, i + w + 1));
    return o;
}

// x shifted by s beats (o[i] = x[i + s]), the ends repeated.
std::vector<double> Shift(const std::vector<double>& x, int s)
{
    const int n = int(x.size());
    std::vector<double> o(x.size());
    for (int i = 0; i < n; ++i) o[size_t(i)] = x[size_t(std::clamp(i + s, 0, n - 1))];
    return o;
}

// mean of x[i, i + h) - mean of x[i - h, i) (both clipped; 0 when one side is empty)
std::vector<double> MeanStep(const std::vector<double>& x, int h)
{
    const int n = int(x.size());
    std::vector<double> cs(size_t(n) + 1, 0.0), o(x.size(), 0.0);
    for (int i = 0; i < n; ++i) cs[size_t(i) + 1] = cs[size_t(i)] + x[size_t(i)];
    for (int i = 0; i < n; ++i) {
        const int a0 = std::max(0, i - h), b1 = std::min(n, i + h);
        if (i > a0 && b1 > i) o[size_t(i)] = (cs[size_t(b1)] - cs[size_t(i)]) / (b1 - i) - (cs[size_t(i)] - cs[size_t(a0)]) / (i - a0);
    }
    return o;
}

// Mean over beats [i - w/2, i + w/2 - 1] with the song's first / last value repeated past the ends
// (numpy.convolve(pad(x, w, "edge"), ones(w) / w, "same") for an even w).
std::vector<double> EdgeMean(const std::vector<double>& x, int w)
{
    const int n = int(x.size());
    std::vector<double> o(x.size());
    for (int i = 0; i < n; ++i) {
        double s = 0;
        for (int k = i - w / 2; k <= i + w / 2 - 1; ++k) s += x[size_t(std::clamp(k, 0, n - 1))];
        o[size_t(i)] = s / w;
    }
    return o;
}

double MeanOf(const std::vector<double>& v)
{
    return v.empty() ? 0.0 : std::accumulate(v.begin(), v.end(), 0.0) / double(v.size());
}

// Mean of x over beats [a, b) (0 for an empty range).
double MeanRange(const std::vector<double>& x, int a, int b)
{
    if (b <= a) return 0.0;
    return std::accumulate(x.begin() + a, x.begin() + b, 0.0) / double(b - a);
}

// Mean row of x over beats [a, b).
std::vector<double> MeanRows(const Mat& x, int a, int b)
{
    std::vector<double> m(x.empty() ? 0 : x[0].size(), 0.0);
    for (int i = a; i < b; ++i)
        for (size_t k = 0; k < m.size(); ++k) m[k] += x[size_t(i)][k];
    for (double& v : m) v /= std::max(1, b - a);
    return m;
}

double Cosine(const std::vector<double>& u, const std::vector<double>& v)
{
    const double uv = std::inner_product(u.begin(), u.end(), v.begin(), 0.0);
    const double nu = std::sqrt(std::inner_product(u.begin(), u.end(), u.begin(), 0.0));
    const double nv = std::sqrt(std::inner_product(v.begin(), v.end(), v.begin(), 0.0));
    return uv / (nu * nv + 1e-9);
}

// Cosine of the mean rows of x over [a, b) and [c, d).
double CosMeans(const Mat& x, int a, int b, int c, int d)
{
    return Cosine(MeanRows(x, a, b), MeanRows(x, c, d));
}

// How well two passages repeat each other: the best mean similarity along one diagonal of the block
// [a, b) x [c, d) of the beat self-similarity S (n x n), over every lag where the diagonal covers at
// least half of the shorter passage. A verse and its repeat score high even when they do not start
// on the same beat, a verse against a chorus scores low.
double DiagSim(const std::vector<double>& S, int n, int a, int b, int c, int d)
{
    const int la = b - a, lb = d - c;
    if (la <= 0 || lb <= 0) return 0.0;
    const int need = (std::min(la, lb) + 1) / 2;
    double best = -1.0;
    for (int off = -(la - 1); off < lb; ++off) {
        const int i0 = std::max(0, -off), i1 = std::min(la, lb - off);
        if (i1 - i0 < need) continue;
        double sum = 0;
        for (int i = i0; i < i1; ++i) sum += S[size_t(a + i) * size_t(n) + size_t(c + i + off)];
        best = std::max(best, sum / double(i1 - i0));
    }
    return best;
}

// DiagSim of every pair of the sections [0, cuts[0]), [cuts[0], cuts[1]) ... [cuts.back(), n): m x m, row-major.
std::vector<double> SectionDiag(const std::vector<double>& S, int n, const std::vector<std::pair<int, int>>& segs)
{
    const size_t m = segs.size();
    std::vector<double> D(m * m, 1.0);
    for (size_t x = 0; x < m; ++x)
        for (size_t y = x + 1; y < m; ++y)
            D[x * m + y] = D[y * m + x] = DiagSim(S, n, segs[x].first, segs[x].second, segs[y].first, segs[y].second);
    return D;
}

std::vector<std::pair<int, int>> SegmentsOf(const std::vector<int>& cuts, int n)
{
    std::vector<std::pair<int, int>> segs;
    int prev = 0;
    for (int x : cuts) { segs.push_back({prev, x}); prev = x; }
    segs.push_back({prev, n});
    return segs;
}

// Inputs of the second look at each boundary (the "cut" trees): the boundary in the context of the
// sections on either side of it.
struct CutContext {
    Mat chroma, timbre, pitch, both;   // unit rows of the z-scored chroma, MFCC 1..12, semitone bands; chroma + timbre
    std::vector<double> loud;          // MFCC c0 minus its median
    const std::vector<double>* pExact = nullptr;
    const std::vector<double>* pNear = nullptr;
    const std::vector<double>* pNoise = nullptr;
    const std::vector<double>* beatTimes = nullptr;
    const std::vector<double>* chromaSsm = nullptr;   // n x n beat self-similarity of the harmony (unit z-scored chroma)
    const std::vector<double>* timbreSsm = nullptr;   // ... and of the timbre (MFCC 1..12)
    double duration = 1;
    int beatsPerBar = 4, downbeat = 0, n = 0;
};

// The repeat similarity (DiagSim) of every pair of sections for one set of cuts, harmony and timbre.
struct CutDiag {
    std::vector<double> chroma, timbre;
    size_t m = 0;
};

CutDiag CutDiagOf(const CutContext& cx, const std::vector<int>& cuts)
{
    const std::vector<std::pair<int, int>> segs = SegmentsOf(cuts, cx.n);
    CutDiag d;
    d.m = segs.size();
    d.chroma = SectionDiag(*cx.chromaSsm, cx.n, segs);
    d.timbre = SectionDiag(*cx.timbreSsm, cx.n, segs);
    return d;
}

// The kCutFeatures numbers of boundary k of `cuts` (sorted beats, 0 < cut < n); peak = its "change near" peak.
std::vector<double> CutFeatures(const CutContext& cx, const std::vector<int>& cuts, const std::vector<double>& peak, size_t k, const CutDiag& dg)
{
    const int n = cx.n, bpb = cx.beatsPerBar;
    const int c = cuts[k], p = k > 0 ? cuts[k - 1] : 0, q = k + 1 < cuts.size() ? cuts[k + 1] : n;
    std::vector<double> r{peak[k], (*cx.pExact)[size_t(c)], (*cx.pNear)[size_t(c)]};
    for (const Mat* x : {&cx.chroma, &cx.timbre, &cx.pitch}) {
        r.push_back(CosMeans(*x, p, c, c, q));
        r.push_back(CosMeans(*x, std::max(p, c - 8), c, c, std::min(q, c + 8)));
        r.push_back(CosMeans(*x, std::max(0, c - 16), c, c, std::min(n, c + 16)));
    }
    auto phase = [&](int period) { return ((c - cx.downbeat) % period + period) % period; };
    r.push_back(double(c - p) / bpb);
    r.push_back(double(q - c) / bpb);
    r.push_back(MeanRange(cx.loud, c, q) - MeanRange(cx.loud, p, c));
    r.push_back(phase(4 * bpb) == 0 ? 1.0 : 0.0);
    r.push_back(phase(8 * bpb) == 0 ? 1.0 : 0.0);
    r.push_back((*cx.beatTimes)[size_t(c)] / cx.duration);
    r.push_back(MeanOf(peak));
    r.push_back(MeanRange(*cx.pNoise, p, c));
    r.push_back(MeanRange(*cx.pNoise, c, q));
    // how much the section before / after resembles some other section of the song
    std::vector<std::pair<int, int>> segs;
    {
        int prev = 0;
        for (int x : cuts) { segs.push_back({prev, x}); prev = x; }
        segs.push_back({prev, n});
    }
    std::vector<std::vector<double>> means;
    for (const auto& s : segs) means.push_back(MeanRows(cx.both, s.first, s.second));
    auto bestOther = [&](size_t self) {
        double best = -1;
        for (size_t s = 0; s < segs.size(); ++s)
            if (s != self && segs[s].second > segs[s].first) best = std::max(best, Cosine(means[self], means[s]));
        return best;
    };
    const double l = bestOther(k), rr = bestOther(k + 1);
    r.push_back(l);
    r.push_back(rr);
    r.push_back(Cosine(means[k], means[k + 1]) - std::max(l, rr));
    // Round 7 iteration 4: does the section before / after repeat the other one, or another section of the
    // song (DiagSim: the same chords or sound in the same order, at any lag)?
    const size_t m = dg.m, L = k, R = k + 1;
    auto other = [&](const std::vector<double>& D, size_t self) {
        double best = -1;
        for (size_t s = 0; s < m; ++s)
            if (s != L && s != R) best = std::max(best, D[self * m + s]);
        return best;
    };
    const double oL = other(dg.chroma, L), oR = other(dg.chroma, R);
    r.push_back(dg.chroma[L * m + R]);
    r.push_back(dg.timbre[L * m + R]);
    r.push_back(oL);
    r.push_back(oR);
    r.push_back(other(dg.timbre, L));
    r.push_back(other(dg.timbre, R));
    r.push_back(dg.chroma[L * m + R] - std::max(oL, oR));
    return r;
}

std::vector<double> Column(const Mat& x, int c)
{
    std::vector<double> o(x.size());
    for (size_t i = 0; i < x.size(); ++i) o[i] = x[i][size_t(c)];
    return o;
}

// The 312 per-beat numbers of the noise and voice trees.
Mat BeatFeatures(const SectionInput& in)
{
    const int n = int(in.mfcc.size());
    std::vector<std::vector<double>> cols;
    auto rel = [](std::vector<double> v) {
        const double m = Median(v);
        for (double& x : v) x -= m;
        return v;
    };
    cols.push_back(rel(Column(in.mfcc, 0)));
    for (int c = 1; c < 13; ++c) cols.push_back(Column(in.mfcc, c));
    for (int c = 1; c < 13; ++c) cols.push_back(rel(Column(in.mfcc, c)));
    for (int c = 0; c < 12; ++c) cols.push_back(Column(in.spread, c));
    for (int c = 0; c < 12; ++c) cols.push_back(rel(Column(in.spread, c)));
    for (int c = 0; c < 60; c += 3) cols.push_back(rel(Column(in.pitch, c)));
    for (int c = 0; c < 16; ++c) cols.push_back(Column(in.motion, c));
    for (int c = 0; c < 16; ++c) cols.push_back(rel(Column(in.motion, c)));
    std::vector<double> pk(static_cast<size_t>(n)), lo(in.lowOnset), on(in.onset);
    for (int i = 0; i < n; ++i) pk[size_t(i)] = *std::max_element(in.chroma[size_t(i)].begin(), in.chroma[size_t(i)].end());
    const double mlo = Median(lo) + 1e-9, mon = Median(on) + 1e-9;
    for (double& v : lo) v /= mlo;
    for (double& v : on) v /= mon;
    cols.push_back(pk);
    cols.push_back(lo);
    cols.push_back(on);
    const size_t base = cols.size();      // 104
    for (int w : {8, 32})
        for (size_t c = 0; c < base; ++c) cols.push_back(EdgeMean(cols[c], w));
    Mat X(static_cast<size_t>(n), std::vector<double>(cols.size()));
    for (size_t c = 0; c < cols.size(); ++c)
        for (int i = 0; i < n; ++i) X[size_t(i)][c] = cols[c][size_t(i)];
    return X;
}

int PhaseOf(const std::vector<double>& score, int n, int bpb)
{
    int best = 0;
    double bv = -1;
    for (int q = 0; q < bpb; ++q) {
        double s = 0;
        int c = 0;
        for (int i = q; i < n; i += bpb) { s += score[size_t(i)]; ++c; }
        s /= std::max(1, c);
        if (s > bv) { bv = s; best = q; }
    }
    return best;
}

} // namespace

double SectionTreesSelfCheck()
{
    double worst = 0;
    for (const TreeModel* m : {&kTreesNear, &kTreesExact, &kTreesNoise, &kTreesVoice, &kTreesSolo, &kTreesCut})
        for (int r = 0; r < m->refRows; ++r)
            worst = std::max(worst, std::abs(Predict(*m, m->refX + size_t(r) * size_t(m->features)) - m->refP[r]));
    return worst;
}

SectionResult DetectSections(const SectionInput& in, SectionDebug* debug)
{
    const int n = int(in.beatTimes.size());
    const int bpb = std::max(1, in.beatsPerBar);
    SectionResult res;
    if (n < 4 * kMinBeats || int(in.chroma.size()) != n || int(in.mfcc.size()) != n || int(in.pitch.size()) != n ||
        int(in.spread.size()) != n || int(in.motion.size()) != n || int(in.lowOnset.size()) != n || int(in.onset.size()) != n)
        return res;

    const Mat chromaZ = ZScore(in.chroma);
    const Mat mfccZ = ZScore(Columns(in.mfcc, kMfccFirst, kMfccEnd));
    const std::vector<double> sm = Ssm(mfccZ), sc = Ssm(chromaZ);
    const std::vector<double> nm = Norm01(Checkerboard(sm, n, 32)), nc = Norm01(Checkerboard(sc, n, 32)),
                              nm16 = Norm01(Checkerboard(sm, n, 16)), nc16 = Norm01(Checkerboard(sc, n, 16)),
                              sf = Norm01(StructuralNovelty(chromaZ, mfccZ)), fm = Norm01(Checkerboard(sm, n, 4)),
                              fc = Norm01(Checkerboard(sc, n, 4));
    std::vector<double> ch(static_cast<size_t>(n), 0.0);
    for (int i = 1; i < n; ++i)
        ch[size_t(i)] = 1.0 - std::inner_product(in.chroma[size_t(i)].begin(), in.chroma[size_t(i)].end(), in.chroma[size_t(i - 1)].begin(), 0.0);

    // The section network's curves, when the caller has them (loop/SectionNet.*).
    const bool useNet = in.netStep > 0 && in.netBoundary.size() > 8 && in.netDownbeat.size() == in.netBoundary.size();
    auto netAt = [&](const std::vector<float>& p, double t) {
        const double x = std::clamp(t / in.netStep - 0.5, 0.0, double(p.size() - 1));
        const size_t i = std::min(size_t(x), p.size() - 2);
        const double f = x - double(i);
        return double(p[i]) * (1.0 - f) + double(p[i + 1]) * f;
    };

    // ---- downbeat phase: short-range change + chord change + low-band onsets ----
    {
        std::vector<double> fine(static_cast<size_t>(n)), score(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) fine[size_t(i)] = fm[size_t(i)] + fc[size_t(i)];
        const double mf = MeanOf(fine) + 1e-9, mc = MeanOf(ch) + 1e-9, ml = MeanOf(in.lowOnset) + 1e-9;
        for (int i = 0; i < n; ++i) score[size_t(i)] = fine[size_t(i)] / mf + ch[size_t(i)] / mc + in.lowOnset[size_t(i)] / ml;
        res.downbeat = PhaseOf(score, n, bpb);
        if (useNet && in.netPhase > 0) {
            // The network's "a bar starts here" at each beat (the highest of the three steps around it).
            std::vector<double> bar(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                const double t = in.beatTimes[size_t(i)];
                bar[size_t(i)] = std::max({netAt(in.netDownbeat, t - in.netStep), netAt(in.netDownbeat, t), netAt(in.netDownbeat, t + in.netStep)});
            }
            if (in.netPhase == 1) res.downbeat = PhaseOf(bar, n, bpb);
            else {
                const double mb = MeanOf(bar) + 1e-9, ms = MeanOf(score) + 1e-9;
                for (int i = 0; i < n; ++i) score[size_t(i)] = score[size_t(i)] / ms + bar[size_t(i)] / mb;
                res.downbeat = PhaseOf(score, n, bpb);
            }
        }
    }
    const int db = res.downbeat;
    auto phaseAt = [&](int i, int period) { return ((i - db) % period + period) % period; };

    // ---- the 49 boundary numbers per beat ----
    Mat BX(static_cast<size_t>(n));
    {
        std::vector<std::vector<double>> cols;
        for (const std::vector<double>* x : {&nm, &nc, &nm16, &nc16, &sf, &fm, &fc}) {
            cols.push_back(*x);
            cols.push_back(LocalMax(*x, 2));
            const std::vector<double> m16 = LocalMax(*x, 16);
            std::vector<double> r(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) r[size_t(i)] = (*x)[size_t(i)] / (m16[size_t(i)] + 1e-9);
            cols.push_back(r);
            cols.push_back(Shift(*x, -1));
            cols.push_back(Shift(*x, 1));
        }
        const std::vector<double> zr = NoiseProbability(in);
        std::vector<double> zc(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) {
            double m1 = 0, m0 = 0;
            for (int t = 0; t < 4; ++t) {
                m1 += zr[size_t(std::min(n - 1, i + t))];
                m0 += zr[size_t(std::max(0, i - 4 + t))];
            }
            zc[size_t(i)] = std::abs(m1 - m0) / 4.0 / 0.5;
        }
        std::vector<double> c0 = Column(in.mfcc, 0);
        const double c0m = Median(c0);
        for (double& v : c0) v -= c0m;
        const std::vector<double> d8 = MeanStep(c0, 8), d2 = MeanStep(c0, 2);
        std::vector<double> a8(d8), a2(d2), lo(in.lowOnset), on(in.onset);
        for (double& v : a8) v = std::abs(v);
        for (double& v : a2) v = std::abs(v);
        const double mlo = MeanOf(lo) + 1e-9, mon = MeanOf(on) + 1e-9;
        for (double& v : lo) v /= mlo;
        for (double& v : on) v /= mon;
        cols.push_back(zc);
        cols.push_back(zr);
        cols.push_back(a8);
        cols.push_back(d8);
        cols.push_back(a2);
        cols.push_back(ch);
        cols.push_back(lo);
        cols.push_back(on);
        std::vector<double> b1(static_cast<size_t>(n)), b4(static_cast<size_t>(n)), b8(static_cast<size_t>(n)), tp(static_cast<size_t>(n)),
            ts(static_cast<size_t>(n)), te(static_cast<size_t>(n));
        const double dur = std::max(1e-9, in.durationSeconds);
        for (int i = 0; i < n; ++i) {
            b1[size_t(i)] = phaseAt(i, bpb) == 0 ? 1.0 : 0.0;
            b4[size_t(i)] = phaseAt(i, 4 * bpb) == 0 ? 1.0 : 0.0;
            b8[size_t(i)] = phaseAt(i, 8 * bpb) == 0 ? 1.0 : 0.0;
            const double t = in.beatTimes[size_t(i)];
            tp[size_t(i)] = t / dur;
            ts[size_t(i)] = std::min(t, 60.0) / 60.0;
            te[size_t(i)] = std::min(dur - t, 60.0) / 60.0;
        }
        for (const std::vector<double>* v : {&b1, &b4, &b8, &tp, &ts, &te}) cols.push_back(*v);
        for (int i = 0; i < n; ++i) {
            BX[size_t(i)].resize(cols.size());
            for (size_t c = 0; c < cols.size(); ++c) BX[size_t(i)][c] = cols[c][size_t(i)];
        }
    }
    const std::vector<double> pNear = PredictRows(kTreesNear, BX), pExact = PredictRows(kTreesExact, BX);
    const Mat CX = BeatFeatures(in);
    const std::vector<double> pNoise = PredictRows(kTreesNoise, CX), pVoice = PredictRows(kTreesVoice, CX);
    Mat SX(CX);
    for (int i = 0; i < n; ++i) SX[size_t(i)].push_back(in.beatTimes[size_t(i)] / std::max(1e-9, in.beatTimes[size_t(n - 1)]));
    const std::vector<double> pSolo = PredictRows(kTreesSolo, SX);
    if (debug) {
        debug->boundaryFeatures = BX;
        debug->beatFeatures = CX;
        debug->pNear = pNear;
        debug->pExact = pExact;
        debug->pNoise = pNoise;
        debug->pVoice = pVoice;
        debug->pSolo = pSolo;
    }

    // ---- boundaries: peaks of "a change is near", each on the bar line within +-2 beats where the
    //      change is most likely exactly there ----
    std::vector<int> cuts;
    std::vector<std::pair<int, double>> cutProb;   // (boundary beat, the cut trees' probability)
    {
        std::vector<std::pair<int, double>> peaks;     // (bar beat, peak value), in order of first appearance
        if (useNet) {
            // The network's peaks: each goes to the bar line within one beat of its nearest beat; with none
            // there (a change in the middle of a bar) it stays on that beat.
            const std::vector<float>& nb = in.netBoundary;
            const int m = int(nb.size());
            for (int s = 1; s < m - 1; ++s) {
                const float v = nb[size_t(s)];
                if (v < in.netThreshold) continue;
                const int lo = std::max(0, s - in.netWindow), hi = std::min(m, s + in.netWindow + 1);
                if (v < *std::max_element(nb.begin() + lo, nb.begin() + hi)) continue;
                const double l = nb[size_t(s - 1)], r = nb[size_t(s + 1)], den = l - 2.0 * v + r;
                const double t = (s + 0.5 + (den < -1e-9 ? std::clamp(0.5 * (l - r) / den, -0.5, 0.5) : 0.0)) * in.netStep;
                int c = int(std::lower_bound(in.beatTimes.begin(), in.beatTimes.end(), t) - in.beatTimes.begin());
                if (c > 0 && (c >= n || t - in.beatTimes[size_t(c - 1)] < in.beatTimes[size_t(c)] - t)) --c;   // the nearest beat
                c = std::clamp(c, 1, n - 2);
                int best = -1;
                for (int i = std::max(1, c - kNetSnap); i <= std::min(n - 2, c + kNetSnap); ++i)
                    if (phaseAt(i, bpb) == 0 && (best < 0 || std::abs(in.beatTimes[size_t(i)] - t) < std::abs(in.beatTimes[size_t(best)] - t))) best = i;
                if (best < 0) best = c;                  // no bar line within a beat: the change is on this beat
                if (best < 0) continue;
                auto it = std::find_if(peaks.begin(), peaks.end(), [&](const std::pair<int, double>& p) { return p.first == best; });
                if (it == peaks.end()) peaks.push_back({best, double(v)});
                else it->second = std::max(it->second, double(v));
            }
        }
        for (int c = 1; c < n - 1 && !useNet; ++c) {
            const double mx = *std::max_element(pNear.begin() + std::max(0, c - kPeakWindow), pNear.begin() + std::min(n, c + kPeakWindow + 1));
            if (pNear[size_t(c)] != mx) continue;
            int best = -1;
            for (int i = std::max(1, c - kSnap); i < std::min(n - 1, c + kSnap + 1); ++i)
                if (phaseAt(i, bpb) == 0 && (best < 0 || pExact[size_t(i)] > pExact[size_t(best)])) best = i;
            if (best < 0) continue;
            auto it = std::find_if(peaks.begin(), peaks.end(), [&](const std::pair<int, double>& p) { return p.first == best; });
            if (it == peaks.end()) peaks.push_back({best, pNear[size_t(c)]});
            else it->second = std::max(it->second, pNear[size_t(c)]);
        }
        std::stable_sort(peaks.begin(), peaks.end(), [](const std::pair<int, double>& a, const std::pair<int, double>& b) { return a.second > b.second; });
        for (const auto& [c, v] : peaks) {
            if (v < (useNet ? in.netThreshold : kCandidateThreshold)) break;
            bool ok = true;
            for (int x : cuts) if (std::abs(c - x) < kMinBeats) ok = false;
            if (ok) cuts.push_back(c);
        }
        std::sort(cuts.begin(), cuts.end());
        std::vector<double> peak;
        for (int c : cuts)
            peak.push_back(std::find_if(peaks.begin(), peaks.end(), [&](const std::pair<int, double>& p) { return p.first == c; })->second);

        // Second look: each boundary in the context of the sections on either side ("cut" trees); the
        // least likely one goes while it is below kCutKeep, and the others are looked at again.
        CutContext cx;
        cx.chroma = UnitRows(chromaZ);
        cx.timbre = UnitRows(mfccZ);
        cx.pitch = UnitRows(ZScore(in.pitch));
        cx.both = HStack(cx.chroma, cx.timbre);
        cx.loud = Column(in.mfcc, 0);
        const double lm = Median(cx.loud);
        for (double& v : cx.loud) v -= lm;
        cx.pExact = &pExact;
        cx.pNear = &pNear;
        cx.pNoise = &pNoise;
        cx.beatTimes = &in.beatTimes;
        cx.chromaSsm = &sc;
        cx.timbreSsm = &sm;
        cx.duration = std::max(1e-9, in.durationSeconds);
        cx.beatsPerBar = bpb;
        cx.downbeat = db;
        cx.n = n;
        if (debug) {
            debug->cutBeats = cuts;
            debug->cutFeatures.clear();
            const CutDiag dg = CutDiagOf(cx, cuts);
            for (size_t k = 0; k < cuts.size(); ++k) debug->cutFeatures.push_back(CutFeatures(cx, cuts, peak, k, dg));
        }
        if (useNet && !in.netCutTrees) {
            // The network has heard each boundary in the context of the whole song: its peaks stand.
            for (size_t k = 0; k < cuts.size(); ++k) cutProb.push_back({cuts[k], peak[k]});
        }
        while (!cuts.empty() && !(useNet && !in.netCutTrees)) {
            size_t worst = 0;
            double wp = 2.0;
            std::vector<double> pk(cuts.size());
            const CutDiag dg = CutDiagOf(cx, cuts);
            for (size_t k = 0; k < cuts.size(); ++k) {
                pk[k] = Predict(kTreesCut, CutFeatures(cx, cuts, peak, k, dg).data());
                if (pk[k] < wp) { wp = pk[k]; worst = k; }
            }
            if (wp >= kCutKeep) {
                for (size_t k = 0; k < cuts.size(); ++k) cutProb.push_back({cuts[k], pk[k]});
                break;
            }
            cuts.erase(cuts.begin() + std::ptrdiff_t(worst));
            peak.erase(peak.begin() + std::ptrdiff_t(worst));
        }
    }

    // ---- segments; noise (crowd, talk, tuning, silence) at either end ----
    std::vector<std::pair<int, int>> segs;
    {
        int prev = 0;
        for (int c : cuts) { if (c > prev) segs.push_back({prev, c}); prev = c; }
        segs.push_back({prev, n});
    }
    auto secondsOf = [&](const std::pair<int, int>& s) {
        const double a = s.first == 0 ? 0.0 : in.beatTimes[size_t(s.first)];
        const double b = s.second >= n ? in.durationSeconds : in.beatTimes[size_t(s.second)];
        return b - a;
    };
    std::vector<char> noise(segs.size(), 0);
    {
        const int ns = int(segs.size());
        auto noisy = [&](int s) {
            double m = 0;
            for (int i = segs[size_t(s)].first; i < segs[size_t(s)].second; ++i) m += pNoise[size_t(i)];
            return m / std::max(1, segs[size_t(s)].second - segs[size_t(s)].first) > kNoiseSection;
        };
        for (int s = 0; s < ns && noisy(s); ++s) noise[size_t(s)] = 1;
        for (int s = ns - 1; s >= 0 && noisy(s); --s) noise[size_t(s)] = 1;
        if (std::all_of(noise.begin(), noise.end(), [](char c) { return c != 0; })) std::fill(noise.begin(), noise.end(), 0);
        // A lead-in before the first bar line or a tail shorter than 2 s: part of the Intro / Outro.
        if (ns > 1 && secondsOf(segs.front()) < kShortEnd) noise.front() = 1;
        if (ns > 1 && secondsOf(segs.back()) < kShortEnd) noise.back() = 1;
        // Consecutive noise pieces are one.
        std::vector<std::pair<int, int>> s2;
        std::vector<char> z2;
        for (size_t s = 0; s < segs.size(); ++s) {
            if (!s2.empty() && noise[s] && z2.back()) s2.back().second = segs[s].second;
            else { s2.push_back(segs[s]); z2.push_back(noise[s]); }
        }
        segs.swap(s2);
        noise.swap(z2);
    }
    const int ns = int(segs.size());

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
    if (debug) {
        debug->keptBeats.clear();
        debug->keptProb.clear();
        for (const auto& [b, p] : cutProb) { debug->keptBeats.push_back(b); debug->keptProb.push_back(p); }
        debug->beatCluster = beatCluster;
    }

    // ---- Solo: a music section the solo trees are sure of, with little voice ----
    auto meanOver = [&](const std::vector<double>& p, int s) {
        double v = 0;
        for (int i = segs[size_t(s)].first; i < segs[size_t(s)].second; ++i) v += p[size_t(i)];
        return v / std::max(1, segs[size_t(s)].second - segs[size_t(s)].first);
    };

    // Letters: the music sections are grouped by how well they repeat each other (DiagSim of the harmony,
    // a bonus when their beats fall in the same spectral cluster), average linkage, joined while the
    // two closest groups are above kLabelJoin. A verse and its repeat share a letter; a passage that
    // repeats nothing gets its own.
    std::vector<int> group(static_cast<size_t>(ns), -1);
    {
        std::vector<int> idx, base;
        for (int s = 0; s < ns; ++s) {
            if (noise[size_t(s)]) continue;
            std::vector<int> cnt(kLabelClusters, 0);
            for (int i = segs[size_t(s)].first; i < segs[size_t(s)].second; ++i) ++cnt[size_t(beatCluster[size_t(i)])];
            idx.push_back(s);
            base.push_back(int(std::max_element(cnt.begin(), cnt.end()) - cnt.begin()));
        }
        const size_t m = idx.size();
        std::vector<std::pair<int, int>> ms;
        for (int s : idx) ms.push_back(segs[size_t(s)]);
        std::vector<double> S = SectionDiag(sc, n, ms);
        for (size_t x = 0; x < m; ++x)
            for (size_t y = 0; y < m; ++y)
                if (base[x] == base[y]) S[x * m + y] += kLabelClusterBonus;
        std::vector<std::vector<size_t>> groups;
        for (size_t x = 0; x < m; ++x) groups.push_back({x});
        while (groups.size() > 1) {
            double best = -1e9;
            size_t bp = 0, bq = 0;
            for (size_t p = 0; p < groups.size(); ++p)
                for (size_t q = p + 1; q < groups.size(); ++q) {
                    double v = 0;
                    for (size_t i : groups[p])
                        for (size_t k : groups[q]) v += S[i * m + k];
                    v /= double(groups[p].size() * groups[q].size());
                    if (v > best) { best = v; bp = p; bq = q; }
                }
            if (best < kLabelJoin) break;
            groups[bp].insert(groups[bp].end(), groups[bq].begin(), groups[bq].end());
            groups.erase(groups.begin() + std::ptrdiff_t(bq));
        }
        for (size_t g = 0; g < groups.size(); ++g)
            for (size_t x : groups[g]) group[size_t(idx[x])] = int(g);
    }

    std::vector<int> renum(static_cast<size_t>(ns) + 1, -1);
    int next = 0;
    bool music = false;
    for (int s = 0; s < ns; ++s) {
        SectionCut c;
        c.beat = segs[size_t(s)].first;
        if (noise[size_t(s)]) {
            c.label = music ? "Outro" : "Intro";
        } else {
            music = true;
            const int k = std::max(0, group[size_t(s)]);
            if (meanOver(pSolo, s) > kSoloSure && meanOver(pVoice, s) < kSoloVoice && secondsOf(segs[size_t(s)]) >= kSoloSeconds) {
                c.label = "Solo";
            } else {
                if (renum[size_t(k)] < 0) renum[size_t(k)] = next++;
                c.label = std::string(1, char('A' + std::min(25, renum[size_t(k)])));
            }
        }
        // The same label on both sides of a boundary: one section when the cut trees are unsure of it, and
        // always for two Solo pieces (a solo is one section to loop).
        if (!res.cuts.empty() && s > 0 && !noise[size_t(s)] && !noise[size_t(s - 1)] && res.cuts.back().label == c.label) {
            if (c.label == "Solo") continue;
            auto it = std::find_if(cutProb.begin(), cutProb.end(), [&](const std::pair<int, double>& x) { return x.first == c.beat; });
            if (it != cutProb.end() && it->second < (useNet && !in.netCutTrees ? in.netMerge : kSameMerge)) continue;
        }
        res.cuts.push_back(c);
    }
    return res;
}

} // namespace rm
