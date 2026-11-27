#include "solve.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numeric>
#include <set>

#include "util.hpp"

namespace ist {

namespace {
const double NaN = std::numeric_limits<double>::quiet_NaN();
const double INF = std::numeric_limits<double>::infinity();

Vec3 sub(const Vec3& a, const Vec3& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
double dot(const Vec3& a, const Vec3& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
double norm(const Vec3& a) { return std::sqrt(dot(a, a)); }
Vec3 cross(const Vec3& a, const Vec3& b) {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double or_tiny(double v) { return v != 0.0 ? v : 1e-9; }

double median(std::vector<double> xs) {
    std::sort(xs.begin(), xs.end());
    size_t n = xs.size();
    return n % 2 ? xs[n / 2] : 0.5 * (xs[n / 2 - 1] + xs[n / 2]);
}

template <class M, class K, class V>
V get_or(const M& m, const K& k, V dflt) {
    auto it = m.find(k);
    return it == m.end() ? dflt : it->second;
}
}  // namespace

double dist(const Vec3& a, const Vec3& b) { return norm(sub(a, b)); }

Vec3 PositionAverage::add(double t, const Vec3& pos) {
    if (!(window_ > 0)) return pos;
    // Older than the window, or from a clock that went backwards (a new run): gone.
    std::erase_if(samples_, [&](const auto& s) { return s.first <= t - window_ || s.first > t; });
    auto mean = [&] {
        Vec3 m{0, 0, 0};
        for (auto& [ts, p] : samples_)
            for (int i = 0; i < 3; ++i) m[i] += p[i];
        for (auto& c : m) c /= static_cast<double>(samples_.size());
        return m;
    };
    if (!samples_.empty() && dist(mean(), pos) > AVERAGE_JUMP_M) samples_.clear();
    samples_.emplace_back(t, pos);
    return mean();
}

// --------------------------------------------------------------------------
// Small dense linear algebra
// --------------------------------------------------------------------------

std::vector<double> solve(const Mat& a, const std::vector<double>& b) {
    size_t n = b.size();
    Mat m(n);
    for (size_t i = 0; i < n; ++i) {
        m[i] = a[i];
        m[i].push_back(b[i]);
    }
    for (size_t c = 0; c < n; ++c) {
        size_t p = c;
        for (size_t r = c + 1; r < n; ++r)
            if (std::abs(m[r][c]) > std::abs(m[p][c])) p = r;
        if (std::abs(m[p][c]) < 1e-12) throw SolveError("singular system");
        std::swap(m[c], m[p]);
        for (size_t r = c + 1; r < n; ++r) {
            double f = m[r][c] / m[c][c];
            if (f != 0.0)
                for (size_t k = c; k <= n; ++k) m[r][k] -= f * m[c][k];
        }
    }
    std::vector<double> x(n, 0.0);
    for (size_t rr = n; rr-- > 0;) {
        double s = m[rr][n];
        for (size_t k = rr + 1; k < n; ++k) s -= m[rr][k] * x[k];
        x[rr] = s / m[rr][rr];
    }
    return x;
}

Mat inverse(const Mat& a) {
    size_t n = a.size();
    Mat out(n, std::vector<double>(n));
    for (size_t j = 0; j < n; ++j) {
        std::vector<double> e(n, 0.0);
        e[j] = 1.0;
        auto col = solve(a, e);
        for (size_t i = 0; i < n; ++i) out[i][j] = col[i];
    }
    return out;
}

std::pair<std::vector<double>, Mat> jacobi_eig(const Mat& s, int sweeps) {
    size_t n = s.size();
    Mat a = s;
    Mat v(n, std::vector<double>(n, 0.0));
    for (size_t i = 0; i < n; ++i) v[i][i] = 1.0;
    for (int sw = 0; sw < sweeps; ++sw) {
        double off = 0;
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j < n; ++j)
                if (i != j) off += a[i][j] * a[i][j];
        if (off < 1e-20) break;
        for (size_t p = 0; p < n; ++p) {
            for (size_t q = p + 1; q < n; ++q) {
                if (std::abs(a[p][q]) < 1e-15) continue;
                double theta = (a[q][q] - a[p][p]) / (2 * a[p][q]);
                double t = (theta >= 0 ? 1.0 : -1.0) / (std::abs(theta) + std::sqrt(theta * theta + 1));
                double c = 1 / std::sqrt(t * t + 1);
                double sn = t * c;
                for (size_t k = 0; k < n; ++k) {
                    double akp = a[k][p], akq = a[k][q];
                    a[k][p] = c * akp - sn * akq;
                    a[k][q] = sn * akp + c * akq;
                }
                for (size_t k = 0; k < n; ++k) {
                    double apk = a[p][k], aqk = a[q][k];
                    a[p][k] = c * apk - sn * aqk;
                    a[q][k] = sn * apk + c * aqk;
                }
                for (size_t k = 0; k < n; ++k) {
                    double vkp = v[k][p], vkq = v[k][q];
                    v[k][p] = c * vkp - sn * vkq;
                    v[k][q] = sn * vkp + c * vkq;
                }
            }
        }
    }
    std::vector<double> vals(n);
    for (size_t i = 0; i < n; ++i) vals[i] = a[i][i];
    return {vals, v};
}

// --------------------------------------------------------------------------
// Pair statistics
// --------------------------------------------------------------------------

double PairStat::var_mean() const {
    double s = std::isnan(std) ? 0.05 : std;
    return s * s / std::max(n, 1) + 0.005 * 0.005;
}

PairStats pair_stats(const std::vector<Range>& ranges, int min_samples) {
    std::map<Pair, std::vector<const Range*>> by_pair;
    for (auto& r : ranges) by_pair[r.pair()].push_back(&r);
    PairStats out;
    for (auto& [pair, rs] : by_pair) {
        const int total = static_cast<int>(rs.size());
        if (total < min_samples) continue;
        auto blocked = [](const Range* r) {
            return r->diag.cir > 0 && r->diag.pacc > 0 && r->diag.nlos_db() > NLOS_DROP_DB;
        };
        std::vector<double> xs, clear;
        for (auto r : rs) {
            xs.push_back(r->m());
            if (!blocked(r)) clear.push_back(r->m());
        }
        const int n_clear = static_cast<int>(clear.size());
        int n_blocked = 0;
        if (n_clear < total && n_clear >= min_samples && 2 * n_clear >= total) {
            n_blocked = total - n_clear;
            xs = std::move(clear);
        }
        double med = median(xs);
        std::vector<double> dev;
        for (double x : xs) dev.push_back(std::abs(x - med));
        double mad = median(dev) * 1.4826;
        if (mad == 0.0) mad = 0.01;
        std::vector<double> keep;
        for (double x : xs)
            if (std::abs(x - med) <= SAMPLE_MAD_GATE * mad) keep.push_back(x);
        int n = static_cast<int>(keep.size());
        double mean = std::accumulate(keep.begin(), keep.end(), 0.0) / n;
        double sd = NaN;
        if (n > 1) {
            double sq = 0;
            for (double x : keep) sq += (x - mean) * (x - mean);
            sd = std::sqrt(sq / (n - 1));
        }
        std::vector<double> nl;
        for (auto r : rs) nl.push_back(r->diag.nlos_db());
        out[pair] = PairStat{n, mean, sd, median(nl), total - n, n_blocked};
    }
    return out;
}

// --------------------------------------------------------------------------
// Antenna delays from tape-measured distances
// --------------------------------------------------------------------------

int DelayResult::new_delay(int addr, int current) const {
    return static_cast<int>(std::nearbyint(current + b.at(addr) / M_PER_DTU));
}

DelayResult solve_delays(const PairStats& stats, const std::map<Pair, double>& known,
                         const Prior& prior, double tape_sigma, double max_std, double gate) {
    std::vector<int> boards;
    for (auto& kv : prior) boards.push_back(kv.first);
    std::map<int, int> idx;
    for (size_t i = 0; i < boards.size(); ++i) idx[boards[i]] = static_cast<int>(i);
    std::vector<Pair> rows;
    for (auto& [p, d] : known)
        if (stats.count(p) && idx.count(p.first) && idx.count(p.second)) rows.push_back(p);
    std::map<Pair, std::string> dropped;
    std::vector<Pair> noisy;
    for (auto& p : rows) {
        double sd = stats.at(p).std;
        if (!std::isnan(sd) && sd > max_std) noisy.push_back(p);
    }
    for (auto& p : noisy) {
        if (rows.size() - 1 >= boards.size()) {
            rows.erase(std::find(rows.begin(), rows.end(), p));
            dropped[p] = std::format("spread {:.1f} cm (multipath?)", stats.at(p).std * 100);
        }
    }
    for (auto& [p, d] : known)
        if (!stats.count(p)) dropped[p] = "no measurements";

    while (true) {
        size_t n = boards.size();
        Mat nm(n, std::vector<double>(n, 0.0));
        std::vector<double> rhs(n, 0.0);
        for (auto& [a, ms] : prior) {
            int i = idx[a];
            nm[i][i] += 1 / (ms.second * ms.second);
            rhs[i] += ms.first / (ms.second * ms.second);
        }
        std::map<Pair, double> var;
        for (auto& p : rows) {
            int i = idx[p.first], j = idx[p.second];
            var[p] = stats.at(p).var_mean() + tape_sigma * tape_sigma;
            double w = 1 / var[p];
            double e = stats.at(p).mean - known.at(p);
            for (int u : {i, j}) {
                rhs[u] += w * e;
                for (int v : {i, j}) nm[u][v] += w;
            }
        }
        auto x = solve(nm, rhs);
        auto cov = inverse(nm);
        std::map<Pair, double> res;
        for (auto& p : rows)
            res[p] = stats.at(p).mean - known.at(p) - x[idx[p.first]] - x[idx[p.second]];
        const Pair* worst = nullptr;
        double worst_z = -1;
        for (auto& p : rows) {
            double zv = std::abs(res[p]) / std::sqrt(var[p]);
            if (zv > worst_z) {
                worst_z = zv;
                worst = &p;
            }
        }
        if (worst && worst_z > gate && rows.size() - 1 >= boards.size()) {
            Pair w = *worst;
            dropped[w] = std::format("residual {:+.1f} cm", res[w] * 100);
            rows.erase(std::find(rows.begin(), rows.end(), w));
            continue;
        }
        DelayResult r;
        for (auto a : boards) {
            r.b[a] = x[idx[a]];
            r.sigma[a] = std::sqrt(cov[idx[a]][idx[a]]);
        }
        r.residual = res;
        r.used = rows;
        r.dropped = dropped;
        r.spare = static_cast<int>(rows.size()) - static_cast<int>(boards.size());
        return r;
    }
}

// --------------------------------------------------------------------------
// Geometry helpers
// --------------------------------------------------------------------------

std::array<double, 3> extents(const std::vector<Vec3>& points) {
    size_t n = points.size();
    if (n == 0) return {0.0, 0.0, 0.0};
    Vec3 c{0, 0, 0};
    for (auto& p : points)
        for (int i = 0; i < 3; ++i) c[i] += p[i] / static_cast<double>(n);
    Mat cov(3, std::vector<double>(3, 0.0));
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double s = 0;
            for (auto& p : points) s += (p[i] - c[i]) * (p[j] - c[j]);
            cov[i][j] = s / static_cast<double>(n);
        }
    auto vals = jacobi_eig(cov).first;
    std::sort(vals.begin(), vals.end(), std::greater<>());
    return {std::sqrt(std::max(vals[0], 0.0)), std::sqrt(std::max(vals[1], 0.0)),
            std::sqrt(std::max(vals[2], 0.0))};
}

int max_dim(int n_anchors) { return std::max(0, std::min(n_anchors, 3)); }

// --------------------------------------------------------------------------
// Tag position from ranges to boards at known positions
// --------------------------------------------------------------------------

namespace {

// Position along the x axis: the foot of the perpendicular from the tag.
// r_i^2 - r_j^2 is linear in x and the tag's distance from the line drops
// out, so the result is exact wherever the tag is, not only on the line.
std::optional<Fix> fix_1d(const std::vector<Vec3>& anchors, const std::vector<double>& ranges) {
    double x0 = anchors[0][0], r0 = ranges[0];
    double num = 0, den = 0, gain = 0;
    for (size_t k = 1; k < anchors.size(); ++k) {
        double ax = anchors[k][0], r = ranges[k];
        double g = 2.0 * (ax - x0);
        num += g * (r0 * r0 - r * r + ax * ax - x0 * x0);
        den += g * g;
        gain += g * g * 4.0 * (r0 * r0 + r * r);
    }
    if (den < 1e-9) return std::nullopt;
    double x = num / den;
    gain /= den * den;
    double n = static_cast<double>(ranges.size());
    double h2 = 0;
    for (size_t k = 0; k < anchors.size(); ++k)
        h2 += ranges[k] * ranges[k] - (x - anchors[k][0]) * (x - anchors[k][0]);
    h2 /= n;
    double off = h2 >= 0 ? std::sqrt(h2) : -std::sqrt(-h2);
    double hh = std::max(h2, 0.0);
    double sq = 0;
    for (size_t k = 0; k < anchors.size(); ++k) {
        double e = std::sqrt((x - anchors[k][0]) * (x - anchors[k][0]) + hh) - ranges[k];
        sq += e * e;
    }
    return Fix{{x, 0.0, 0.0}, std::sqrt(sq / n), static_cast<int>(ranges.size()), off, gain};
}

double rms_of(const Vec3& p, const std::vector<Vec3>& anchors, const std::vector<double>& ranges) {
    double sq = 0;
    for (size_t k = 0; k < anchors.size(); ++k) {
        double e = norm(sub(p, anchors[k])) - ranges[k];
        sq += e * e;
    }
    return std::sqrt(sq / static_cast<double>(ranges.size()));
}

// Huber-weighted Gauss-Newton over the `free` axes of the position.
std::pair<Vec3, double> gauss_newton(const std::vector<Vec3>& anchors,
                                     const std::vector<double>& ranges, Vec3 p,
                                     const std::vector<int>& free) {
    size_t m = free.size();
    for (int it = 0; it < 25; ++it) {
        Mat jtj(m, std::vector<double>(m, 0.0));
        std::vector<double> jtr(m, 0.0);
        for (size_t k = 0; k < anchors.size(); ++k) {
            Vec3 d = sub(p, anchors[k]);
            double dd = or_tiny(norm(d));
            double r = dd - ranges[k];
            double w = std::abs(r) < 0.15 ? 1.0 : 0.15 / std::abs(r);
            std::vector<double> g(m);
            for (size_t i = 0; i < m; ++i) g[i] = d[free[i]] / dd;
            for (size_t i = 0; i < m; ++i) {
                jtr[i] += w * g[i] * r;
                for (size_t j = 0; j < m; ++j) jtj[i][j] += w * g[i] * g[j];
            }
        }
        for (size_t i = 0; i < m; ++i) jtj[i][i] += 1e-9;
        std::vector<double> step;
        try {
            std::vector<double> neg(m);
            for (size_t i = 0; i < m; ++i) neg[i] = -jtr[i];
            step = solve(jtj, neg);
        } catch (const SolveError&) {
            break;
        }
        // A step is never longer than 5 m: keeps a poor start from flying off.
        double sl = 0, sa = 0;
        for (double v : step) {
            sl += v * v;
            sa += std::abs(v);
        }
        double scale = std::min(1.0, 5.0 / or_tiny(std::sqrt(sl)));
        for (size_t i = 0; i < m; ++i) p[free[i]] += scale * step[i];
        if (sa < 1e-6) break;
    }
    return {p, rms_of(p, anchors, ranges)};
}

// Closed-form start: subtract the first range equation from the others.
std::optional<Vec3> linear_start(const std::vector<Vec3>& anchors, const std::vector<double>& ranges,
                                 const std::vector<int>& free, const Vec3& fixed) {
    const Vec3& a0 = anchors[0];
    double r0 = ranges[0];
    size_t m = free.size();
    Mat rows;
    std::vector<double> rhs;
    for (size_t k = 1; k < anchors.size(); ++k) {
        const Vec3& a = anchors[k];
        double r = ranges[k];
        std::vector<double> row;
        for (int ax : free) row.push_back(2.0 * (a[ax] - a0[ax]));
        rows.push_back(row);
        double kk = r0 * r0 - r * r + dot(a, a) - dot(a0, a0);
        // Known coordinates move to the right-hand side.
        for (int ax = 0; ax < 3; ++ax)
            if (std::find(free.begin(), free.end(), ax) == free.end())
                kk -= 2.0 * (a[ax] - a0[ax]) * fixed[ax];
        rhs.push_back(kk);
    }
    Mat ata(m, std::vector<double>(m, 0.0));
    std::vector<double> atb(m, 0.0);
    for (size_t i = 0; i < m; ++i) {
        for (size_t j = 0; j < m; ++j)
            for (auto& r : rows) ata[i][j] += r[i] * r[j];
        for (size_t k = 0; k < rows.size(); ++k) atb[i] += rows[k][i] * rhs[k];
    }
    double scale = 0;
    for (auto& row : ata)
        for (double v : row) scale = std::max(scale, std::abs(v));
    if (scale == 0.0) scale = 1.0;
    std::vector<double> sol;
    try {
        // Reject a nearly singular system (boards on a line or in a plane).
        auto vals = jacobi_eig(ata).first;
        if (*std::min_element(vals.begin(), vals.end()) < 1e-4 * scale) return std::nullopt;
        sol = solve(ata, atb);
    } catch (const SolveError&) {
        return std::nullopt;
    }
    Vec3 p = fixed;
    for (size_t i = 0; i < m; ++i) p[free[i]] = sol[i];
    return p;
}

}  // namespace

std::optional<Fix> fix_position(const std::vector<Vec3>& anchors, const std::vector<double>& ranges,
                                int dim, double z, std::optional<Vec3> prev) {
    if (dim < 1 || dim > 3 || anchors.size() != ranges.size() ||
        static_cast<int>(anchors.size()) < dim + 1)
        return std::nullopt;
    if (dim == 1) return fix_1d(anchors, ranges);
    std::vector<int> free = dim == 2 ? std::vector<int>{0, 1} : std::vector<int>{0, 1, 2};
    Vec3 c{0, 0, 0};
    for (auto& a : anchors)
        for (int i = 0; i < 3; ++i) c[i] += a[i] / static_cast<double>(anchors.size());
    std::vector<Vec3> starts;
    if (prev) {
        starts.push_back({(*prev)[0], (*prev)[1], dim == 3 ? (*prev)[2] : z});
    } else {
        if (auto lin = linear_start(anchors, ranges, free, {0.0, 0.0, z})) starts.push_back(*lin);
        if (dim == 2) {
            starts.push_back({c[0], c[1], z});
        } else {
            // Either side of the boards' plane (or of their centre).
            Vec3 nrm{0.0, 0.0, 1.0};
            if (anchors.size() >= 3) {
                Vec3 cr = cross(sub(anchors[1], anchors[0]), sub(anchors[2], anchors[0]));
                double nc = norm(cr);
                if (nc > 1e-6) nrm = {cr[0] / nc, cr[1] / nc, cr[2] / nc};
            }
            starts.push_back({c[0] + nrm[0], c[1] + nrm[1], c[2] + nrm[2]});
            starts.push_back({c[0] - nrm[0], c[1] - nrm[1], c[2] - nrm[2]});
        }
    }
    std::optional<std::pair<Vec3, double>> best;
    for (auto& st : starts) {
        auto [p, rms] = gauss_newton(anchors, ranges, st, free);
        if (dim == 2) p[2] = z;
        if (!best || rms < best->second - 0.005 ||
            (std::abs(rms - best->second) <= 0.005 &&
             std::abs(p[2] - z) < std::abs(best->first[2] - z) - 1e-6))
            best = std::make_pair(p, rms);
    }
    if (!best) return std::nullopt;
    return Fix{best->first, best->second, static_cast<int>(ranges.size())};
}

bool level_plane(const std::vector<Vec3>& boards, double tol) {
    if (boards.empty()) return false;
    for (auto& b : boards)
        if (std::abs(b[2] - boards[0][2]) > tol) return false;
    return true;
}

namespace {

// Huber-weighted Gauss-Newton over (x, y, u = height squared) for boards in
// the level plane at z0. u, not the height: the range is smooth in u right
// down to u = 0 (in the height it is flat there and the solve stalls), and u
// >= 0 is the only constraint. The height's sign never enters.
std::pair<std::array<double, 3>, double> gauss_newton_plane(const std::vector<Vec3>& anchors,
                                                           const std::vector<double>& ranges,
                                                           std::array<double, 3> q) {
    auto rho = [&](const std::array<double, 3>& v, size_t k) {
        double dx = v[0] - anchors[k][0], dy = v[1] - anchors[k][1];
        return std::sqrt(std::max(dx * dx + dy * dy + v[2], 1e-12));
    };
    auto rms = [&](const std::array<double, 3>& v) {
        double sq = 0;
        for (size_t k = 0; k < anchors.size(); ++k) sq += std::pow(rho(v, k) - ranges[k], 2);
        return std::sqrt(sq / static_cast<double>(anchors.size()));
    };
    for (int it = 0; it < 40; ++it) {
        Mat jtj(3, std::vector<double>(3, 0.0));
        std::vector<double> jtr(3, 0.0);
        for (size_t k = 0; k < anchors.size(); ++k) {
            double d = rho(q, k);
            double r = d - ranges[k];
            double w = std::abs(r) < 0.15 ? 1.0 : 0.15 / std::abs(r);
            double g[3] = {(q[0] - anchors[k][0]) / d, (q[1] - anchors[k][1]) / d, 0.5 / d};
            for (int i = 0; i < 3; ++i) {
                jtr[i] += w * g[i] * r;
                for (int j = 0; j < 3; ++j) jtj[i][j] += w * g[i] * g[j];
            }
        }
        // u pinned at 0 (the ranges are too short to reach the plane): solve x, y alone.
        const bool pinned = q[2] <= 0 && jtr[2] > 0;
        if (pinned) jtj[2] = {0, 0, 1}, jtj[0][2] = jtj[1][2] = 0, jtr[2] = 0;
        for (int i = 0; i < 3; ++i) jtj[i][i] += 1e-9;
        std::vector<double> step;
        try {
            step = solve(jtj, {-jtr[0], -jtr[1], -jtr[2]});
        } catch (const SolveError&) {
            break;
        }
        double sl = std::hypot(step[0], step[1]);
        double scale = std::min(1.0, 5.0 / or_tiny(sl));  // never more than 5 m sideways at once
        for (int i = 0; i < 3; ++i) q[i] += scale * step[i];
        q[2] = std::max(q[2], 0.0);
        if (std::abs(step[0]) + std::abs(step[1]) + std::abs(step[2]) < 1e-7) break;
    }
    return {q, rms(q)};
}

}  // namespace

std::optional<Fix> fix_plane(const std::vector<Vec3>& anchors, const std::vector<double>& ranges,
                             std::optional<Vec3> prev) {
    if (anchors.size() != ranges.size() || anchors.size() < 3) return std::nullopt;
    const double z0 = anchors[0][2];
    // The squared height that best fits the ranges for a given x, y.
    auto u_at = [&](double x, double y) {
        double u = 0;
        for (size_t k = 0; k < anchors.size(); ++k)
            u += ranges[k] * ranges[k] - std::pow(x - anchors[k][0], 2) - std::pow(y - anchors[k][1], 2);
        return std::max(u / static_cast<double>(anchors.size()), 0.0);
    };
    std::vector<std::array<double, 3>> starts;
    if (prev) starts.push_back({(*prev)[0], (*prev)[1], std::pow((*prev)[2] - z0, 2)});
    // Differences of squared ranges are linear in x and y, the height gone:
    // the closed-form start is unbiased by it (and nearly singular boards on
    // one line give none).
    if (auto lin = linear_start(anchors, ranges, {0, 1}, {0.0, 0.0, z0}))
        starts.push_back({(*lin)[0], (*lin)[1], u_at((*lin)[0], (*lin)[1])});
    if (starts.empty()) return std::nullopt;
    std::optional<std::pair<std::array<double, 3>, double>> best;
    for (auto& st : starts) {
        auto got = gauss_newton_plane(anchors, ranges, st);
        if (!best || got.second < best->second - 1e-6) best = got;
    }
    auto [q, rms] = *best;
    return Fix{{q[0], q[1], z0 + std::sqrt(q[2])}, rms, static_cast<int>(ranges.size())};
}

// --------------------------------------------------------------------------
// Kalman filter
// --------------------------------------------------------------------------

Ekf::Ekf(const std::vector<double>& pos, int dim_, double accel_, double sigma_)
    : dim(dim_), accel(accel_), sigma(sigma_) {
    int n = 2 * dim;
    s.assign(n, 0.0);
    for (int i = 0; i < dim; ++i) s[i] = i < static_cast<int>(pos.size()) ? pos[i] : 0.0;
    p.assign(n, std::vector<double>(n, 0.0));
    for (int i = 0; i < dim; ++i) {
        p[i][i] = 0.25;
        p[dim + i][dim + i] = 1.0;
    }
}

// Free height: its square starts with this variance (m^4) and wanders by this
// much per second (m^4/s), about 0.1 m of height per second at 1 m.
constexpr double EKF_HEIGHT_VAR0 = 0.5;
constexpr double EKF_HEIGHT_Q = 0.05;

void Ekf::free_height(double plane_z, double h0) {
    if (dim != 2 || hu_ >= 0) return;
    plane_z_ = plane_z;
    hu_ = static_cast<int>(s.size());
    s.push_back(h0 * h0);
    for (auto& row : p) row.push_back(0.0);
    p.emplace_back(s.size(), 0.0);
    p[hu_][hu_] = EKF_HEIGHT_VAR0;
}

Vec3 Ekf::position(double z) const {
    if (hu_ >= 0) z = plane_z_ + std::sqrt(std::max(s[hu_], 0.0));
    return {s[0], dim >= 2 ? s[1] : 0.0, dim == 3 ? s[2] : z};
}

void Ekf::predict(double dt) {
    dt = std::max(dt, 0.0);
    int d = dim, n = static_cast<int>(s.size());  // the height state, if any, does not move with velocity
    // F = [[I, dt I], [0, I]]
    std::vector<double> ns(n);
    for (int i = 0; i < n; ++i) ns[i] = s[i] + (i < d ? dt * s[d + i] : 0.0);
    s = ns;
    Mat fp(n, std::vector<double>(n));
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) fp[i][j] = p[i][j] + (i < d ? dt * p[d + i][j] : 0.0);
    Mat np(n, std::vector<double>(n));
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) np[i][j] = fp[i][j] + (j < d ? dt * fp[i][d + j] : 0.0);
    p = np;
    double q = accel * accel;
    for (int i = 0; i < d; ++i) {
        p[i][i] += q * std::pow(dt, 4) / 4;
        p[i][d + i] += q * std::pow(dt, 3) / 2;
        p[d + i][i] += q * std::pow(dt, 3) / 2;
        p[d + i][d + i] += q * dt * dt;
    }
    if (hu_ >= 0) p[hu_][hu_] += EKF_HEIGHT_Q * dt;
}

bool Ekf::scalar_update(const std::vector<double>& h, double innov, double var, double gate) {
    int n = static_cast<int>(s.size());
    std::vector<double> ph(n, 0.0);
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < n; ++k) ph[i] += p[i][k] * h[k];
    double sv = var;
    for (int i = 0; i < n; ++i) sv += h[i] * ph[i];
    if (innov * innov / sv > gate) {
        ++rejected;
        return false;
    }
    rejected = 0;
    for (int i = 0; i < n; ++i) s[i] += ph[i] / sv * innov;
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j) p[i][j] -= ph[i] / sv * ph[j];
    if (hu_ >= 0) s[hu_] = std::max(s[hu_], 0.0);  // a squared height
    return true;
}

bool Ekf::update(const Vec3& anchor, double rng, double z_tag, double gate) {
    std::vector<double> h(s.size(), 0.0);
    if (hu_ >= 0) {
        // The board is in the plane, the tag sqrt(u) above or below it.
        double dx = s[0] - anchor[0], dy = s[1] - anchor[1];
        double pred = std::sqrt(std::max(dx * dx + dy * dy + std::max(s[hu_], 0.0), 1e-12));
        h[0] = dx / pred;
        h[1] = dy / pred;
        h[hu_] = 0.5 / pred;
        return scalar_update(h, rng - pred, sigma * sigma, gate);
    }
    Vec3 d = sub(position(z_tag), anchor);
    double pred = or_tiny(norm(d));
    for (int i = 0; i < dim; ++i) h[i] = d[i] / pred;
    return scalar_update(h, rng - pred, sigma * sigma, gate);
}

bool Ekf::update_axis(int axis, double value, double var, double gate) {
    std::vector<double> h(s.size(), 0.0);
    h[axis] = 1.0;
    return scalar_update(h, value - s[axis], var, gate);
}

// --------------------------------------------------------------------------
// Layout
// --------------------------------------------------------------------------

Mat classical_mds(const Mat& d, int dim) {
    size_t n = d.size();
    Mat sq(n, std::vector<double>(n));
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) sq[i][j] = d[i][j] * d[i][j];
    std::vector<double> rm(n, 0.0);
    double gm = 0;
    for (size_t i = 0; i < n; ++i) {
        for (double v : sq[i]) rm[i] += v;
        rm[i] /= static_cast<double>(n);
        gm += rm[i];
    }
    gm /= static_cast<double>(n);
    Mat bm(n, std::vector<double>(n));
    for (size_t i = 0; i < n; ++i)
        for (size_t j = 0; j < n; ++j) bm[i][j] = -0.5 * (sq[i][j] - rm[i] - rm[j] + gm);
    auto [vals, vecs] = jacobi_eig(bm);
    std::vector<size_t> order(n);
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return vals[a] > vals[b]; });
    order.resize(std::min<size_t>(static_cast<size_t>(dim), n));
    Mat out(n);
    for (size_t i = 0; i < n; ++i)
        for (size_t k : order) out[i].push_back(vecs[i][k] * std::sqrt(std::max(vals[k], 0.0)));
    return out;
}

namespace {

// Move free-floating coordinates into the layout frame: point 0 at the
// origin, point 1 on +x, point 2 in the xy plane on the +y side.
std::vector<Vec3> to_frame(const Mat& pts, int dim) {
    auto pad = [](const std::vector<double>& p) {
        Vec3 v{0, 0, 0};
        for (size_t i = 0; i < std::min<size_t>(3, p.size()); ++i) v[i] = p[i];
        return v;
    };
    Vec3 o = pad(pts[0]);
    std::vector<Vec3> rel;
    for (auto& p : pts) rel.push_back(sub(pad(p), o));
    if (rel.size() < 2) return rel;
    Vec3 e1 = rel[1];
    double n1 = norm(e1);
    if (n1 == 0.0) n1 = 1.0;
    for (auto& v : e1) v /= n1;
    Vec3 e2{0, 0, 0};
    if (dim >= 2) {
        for (size_t k = 2; k < rel.size(); ++k) {
            double t = dot(rel[k], e1);
            Vec3 v{rel[k][0] - t * e1[0], rel[k][1] - t * e1[1], rel[k][2] - t * e1[2]};
            double nv = norm(v);
            if (nv > 1e-6) {
                e2 = {v[0] / nv, v[1] / nv, v[2] / nv};
                break;
            }
        }
    }
    Vec3 e3 = dim == 3 ? cross(e1, e2) : Vec3{0, 0, 0};
    std::vector<Vec3> out;
    for (auto& p : rel) out.push_back({dot(p, e1), dot(p, e2), dot(p, e3)});
    return out;
}

struct Row {
    double r;
    std::vector<std::pair<int, double>> g;  // parameter -> derivative
    double w;
};

void add_g(std::vector<std::pair<int, double>>& g, int p, double v) {
    for (auto& kv : g)
        if (kv.first == p) {
            kv.second += v;
            return;
        }
    g.emplace_back(p, v);
}

}  // namespace

// One robust fit over every link given; solve_layout drops the outliers.
static LayoutResult solve_layout_once(const std::vector<LayoutLink>& links, const std::vector<Node>& order,
                                      const std::map<Node, double>& heights, const LayoutOptions& opt) {
    const int dim = opt.dim;
    if (dim < 1 || dim > 3) throw SolveError("dim must be 1, 2 or 3");
    const Prior& prior = opt.prior;
    const bool est = opt.estimate_delays;
    std::vector<Node> nodes(order);
    for (auto& ln : links)
        for (const Node& k : {ln.a, ln.b})
            if (std::find(nodes.begin(), nodes.end(), k) == nodes.end()) nodes.push_back(k);
    std::map<Node, int> ni;
    for (size_t i = 0; i < nodes.size(); ++i) ni[nodes[i]] = static_cast<int>(i);
    std::set<int> bset;
    for (auto& ln : links) {
        bset.insert(ln.ba);
        bset.insert(ln.bb);
    }
    std::vector<int> boards(bset.begin(), bset.end());
    std::vector<std::string> notes;
    const int n = static_cast<int>(nodes.size());
    if (n < 2 || links.empty()) throw SolveError("need ranges between at least two boards");

    auto has_h = [&](int k) { return heights.count(nodes[k]) > 0; };
    auto base_z = [&](int k) { return dim >= 2 ? get_or(heights, nodes[k], 0.0) : 0.0; };
    auto free_axes = [&](int k) -> std::vector<int> {
        if (k == 0) return {};
        if (dim == 1 || k == 1) return {0};
        if (dim == 2 || k == 2 || has_h(k)) return {0, 1};
        return {0, 1, 2};
    };
    auto prior_of = [&](int a) { return get_or(prior, a, std::make_pair(0.0, 0.3)); };

    if (dim == 3) {
        size_t with_h = 0, lim = std::min<size_t>(order.size(), 3);
        for (size_t k = 0; k < lim; ++k)
            if (heights.count(order[k])) ++with_h;
        if (with_h && with_h < lim)
            notes.push_back("heights given for only some of the hub and first two anchors: the "
                            "others are taken as 0. Give all of them, or none.");
    }
    bool level = false;  // z values are real heights
    if (dim == 3)
        for (auto& k : order)
            if (heights.count(k)) level = true;

    // Parameter vector: the free coordinates of each node, then b per board.
    std::vector<std::pair<int, int>> index;
    std::vector<std::vector<int>> axes(n);
    for (int k = 0; k < n; ++k) {
        axes[k] = free_axes(k);
        for (int ax : axes[k]) index.emplace_back(k, ax);
    }
    std::map<std::pair<int, int>, int> slot;
    for (size_t i = 0; i < index.size(); ++i) slot[index[i]] = static_cast<int>(i);
    const int npos = static_cast<int>(index.size());
    std::map<int, int> b_index;
    for (size_t i = 0; i < boards.size(); ++i) b_index[boards[i]] = npos + static_cast<int>(i);
    const int npar = npos + (est ? static_cast<int>(boards.size()) : 0);

    using Bs = std::map<int, double>;
    auto unpack = [&](const std::vector<double>& par) {
        std::vector<Vec3> pts(n);
        for (int k = 0; k < n; ++k) pts[k] = {0.0, 0.0, base_z(k)};
        for (size_t i = 0; i < index.size(); ++i) pts[index[i].first][index[i].second] = par[i];
        Bs bs;
        if (est)
            for (int a : boards) bs[a] = par[b_index[a]];
        return std::make_pair(pts, bs);
    };
    auto pack = [&](const std::vector<Vec3>& pts, const Bs& bs) {
        std::vector<double> par;
        for (auto& [k, ax] : index) par.push_back(pts[k][ax]);
        if (est)
            for (int a : boards) par.push_back(get_or(bs, a, prior_of(a).first));
        return par;
    };

    // ---- Starting layout: MDS on the link means (minus prior offsets);
    // missing pairs get the shortest path through measured ones.
    auto guess_z = [&](int k) {
        const Node& key = nodes[k];
        return dim >= 2 ? get_or(heights, key, get_or(opt.z_hint, key, 0.0)) : 0.0;
    };
    const bool flat = dim == 2 || level;  // start from horizontal distances
    Mat d(n, std::vector<double>(n, INF));
    for (int i = 0; i < n; ++i) d[i][i] = 0.0;
    for (auto& ln : links) {
        double off = 0;
        if (est) off = get_or(prior, ln.ba, std::make_pair(0.0, 0.0)).first +
                       get_or(prior, ln.bb, std::make_pair(0.0, 0.0)).first;
        int i = ni[ln.a], j = ni[ln.b];
        double v = std::max(ln.mean - off, 0.05);
        if (flat) {
            double dz = guess_z(i) - guess_z(j);
            v = std::sqrt(std::max(v * v - dz * dz, 0.0025));
        }
        d[i][j] = d[j][i] = std::min(d[i][j], v);
    }
    for (int k = 0; k < n; ++k)
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j)
                if (d[i][k] + d[k][j] < d[i][j]) d[i][j] = d[i][k] + d[k][j];
    for (int i = 0; i < n; ++i)
        for (int j = 0; j < n; ++j)
            if (d[i][j] == INF) throw SolveError("ranges do not connect all boards");
    const int mds_dim = flat ? 2 : dim;
    Mat raw;
    if (n > 2) {
        raw = classical_mds(d, mds_dim);
    } else {
        raw = {std::vector<double>(mds_dim, 0.0), std::vector<double>(mds_dim, 0.0)};
        raw[1][0] = d[0][1];
    }
    std::vector<Vec3> pts0 = to_frame(raw, mds_dim);
    for (int k = 0; k < n; ++k) {
        if (flat)
            pts0[k][2] = guess_z(k);
        else if (dim == 3 && has_h(k))
            pts0[k][2] = heights.at(nodes[k]);
    }
    // Mirror conventions for the start (enforced again after the solve).
    if (dim >= 2 && order.size() > 2 && pts0[2][1] * opt.side < 0)
        for (auto& p : pts0) p[1] = -p[1];
    if (dim == 3 && !level && order.size() > 3 && pts0[3][2] * opt.up < 0)
        for (auto& p : pts0) p[2] = -p[2];

    // ---- Residuals
    auto residuals = [&](const std::vector<double>& par, bool robust) {
        auto [pts, bs] = unpack(par);
        std::vector<Row> rows;
        for (auto& ln : links) {
            int i = ni[ln.a], j = ni[ln.b];
            Vec3 dv = sub(pts[i], pts[j]);
            double dd = or_tiny(norm(dv));
            double pred = dd + (get_or(bs, ln.ba, 0.0) + get_or(bs, ln.bb, 0.0));
            double sg = std::sqrt(ln.var);
            double r = (ln.mean - pred) / sg;
            Row row{r, {}, 1.0};
            for (auto [k, sgn] : {std::make_pair(i, 1.0), std::make_pair(j, -1.0)})
                for (int ax : axes[k]) add_g(row.g, slot[{k, ax}], -sgn * dv[ax] / dd / sg);
            if (est)
                for (int a : {ln.ba, ln.bb}) add_g(row.g, b_index[a], -1.0 / sg);
            row.w = robust ? 1.0 / (1.0 + std::pow(r / 2.385, 2)) : 1.0;
            rows.push_back(std::move(row));
        }
        if (est) {
            for (int a : boards) {
                auto [mu, sg] = prior_of(a);
                rows.push_back(Row{(bs[a] - mu) / sg, {{b_index[a], 1.0 / sg}}, 1.0});
            }
        }
        for (auto& [kk, dist_true] : opt.known) {
            if (!ni.count(kk.first) || !ni.count(kk.second)) continue;
            int i = ni[kk.first], j = ni[kk.second];
            Vec3 dv = sub(pts[i], pts[j]);
            double dd = or_tiny(norm(dv));
            Row row{(dd - dist_true) / opt.tape_sigma, {}, 1.0};
            for (auto [k, sgn] : {std::make_pair(i, 1.0), std::make_pair(j, -1.0)})
                for (int ax : axes[k]) add_g(row.g, slot[{k, ax}], sgn * dv[ax] / dd / opt.tape_sigma);
            rows.push_back(std::move(row));
        }
        return rows;
    };
    auto cost = [](const std::vector<Row>& rows) {
        double c = 0;
        for (auto& r : rows) c += r.w * r.r * r.r;
        return c;
    };
    auto normal = [&](const std::vector<Row>& rows, Mat& jtj, std::vector<double>* jtr) {
        jtj.assign(npar, std::vector<double>(npar, 0.0));
        if (jtr) jtr->assign(npar, 0.0);
        for (auto& row : rows)
            for (auto& [pp, gp] : row.g) {
                if (jtr) (*jtr)[pp] += row.w * gp * row.r;
                for (auto& [q, gq] : row.g) jtj[pp][q] += row.w * gp * gq;
            }
    };

    auto refine = [&](std::vector<double> par) {
        double lam = 1e-3;
        for (int it = 0; it < opt.iters; ++it) {
            bool robust = it >= 3;
            auto rows = residuals(par, robust);
            Mat jtj;
            std::vector<double> jtr;
            normal(rows, jtj, &jtr);
            double c0 = cost(rows);
            bool improved = false;
            for (int tries = 0; tries < 10; ++tries) {
                Mat a = jtj;
                for (int i = 0; i < npar; ++i) a[i][i] += lam * (jtj[i][i] + 1e-9);
                std::vector<double> step;
                try {
                    std::vector<double> neg(npar);
                    for (int i = 0; i < npar; ++i) neg[i] = -jtr[i];
                    step = solve(a, neg);
                } catch (const SolveError&) {
                    lam *= 10;
                    continue;
                }
                std::vector<double> trial(npar);
                for (int i = 0; i < npar; ++i) trial[i] = par[i] + step[i];
                // The trial's residuals with the current weights.
                auto tr = residuals(trial, robust);
                for (size_t k = 0; k < tr.size(); ++k) tr[k].w = rows[k].w;
                double c1 = cost(tr);
                if (c1 < c0) {
                    par = trial;
                    lam = std::max(lam / 3, 1e-9);
                    improved = true;
                    break;
                }
                lam *= 10;
            }
            if (!improved || std::abs(c0 - cost(residuals(par, robust))) < 1e-10) break;
        }
        return par;
    };

    std::vector<double> par = refine(pack(pts0, {}));

    // ---- Re-place each remaining node from its ranges to the fixed boards.
    // MDS can leave a tag on the wrong side of the anchors, where the solve
    // cannot get it back out.
    std::set<int> fixed_idx;
    for (auto& k : order) fixed_idx.insert(ni[k]);
    {
        auto [pts, bs] = unpack(par);
        bool moved = false;
        for (int k = 0; k < n; ++k) {
            if (fixed_idx.count(k) || dim == 1) continue;
            std::vector<Vec3> anc;
            std::vector<double> rng;
            for (auto& ln : links) {
                int ia = ni[ln.a], ib = ni[ln.b];
                if ((ia == k) == (ib == k)) continue;
                int o = ia == k ? ib : ia;
                if (!fixed_idx.count(o)) continue;
                anc.push_back(pts[o]);
                rng.push_back(ln.mean - get_or(bs, ln.ba, 0.0) - get_or(bs, ln.bb, 0.0));
            }
            const auto& ax = axes[k];
            if (anc.size() < ax.size() + 1) continue;
            auto fx = fix_position(anc, rng, static_cast<int>(ax.size()), pts[k][2]);
            if (!fx) continue;
            double now_rms = rms_of(pts[k], anc, rng);
            if (fx->rms < now_rms - 0.01) {
                pts[k] = fx->pos;
                moved = true;
            }
        }
        if (moved) par = refine(pack(pts, bs));
    }
    auto [pts, bs] = unpack(par);

    // ---- Frame conventions (exact symmetries of the fit).
    if (pts[1][0] < 0)
        for (auto& p : pts) p[0] = -p[0];
    if (dim >= 2) {
        for (int k = 2; k < n; ++k)
            if (std::abs(pts[k][1]) > 1e-6) {
                if (pts[k][1] * opt.side < 0)
                    for (auto& p : pts) p[1] = -p[1];
                break;
            }
    }
    if (dim == 3 && !level) {
        for (int k = 3; k < n; ++k)
            if (std::abs(pts[k][2]) > 1e-6) {
                if (pts[k][2] * opt.up < 0)
                    for (auto& p : pts) p[2] = -p[2];
                break;
            }
    }
    par = pack(pts, bs);

    LayoutResult res;
    if (est) {
        auto rows = residuals(par, true);
        Mat jtj;
        normal(rows, jtj, nullptr);
        try {
            Mat cov = inverse(jtj);
            for (int a : boards) res.sigma_b[a] = std::sqrt(std::max(cov[b_index[a]][b_index[a]], 0.0));
        } catch (const SolveError&) {
            notes.push_back("delay covariance singular");
        }
    }

    double sq = 0;
    for (auto& ln : links) {
        int i = ni[ln.a], j = ni[ln.b];
        double e = ln.mean - norm(sub(pts[i], pts[j])) - get_or(bs, ln.ba, 0.0) - get_or(bs, ln.bb, 0.0);
        res.residual.emplace_back(ln.a, ln.b, e);
        sq += e * e;
    }
    int unknowns = npar;
    std::set<std::pair<Node, Node>> uniq;
    for (auto& l : links) uniq.insert({std::min(l.a, l.b), std::max(l.a, l.b)});
    int nlinks = static_cast<int>(uniq.size() + opt.known.size());
    if (est && nlinks < unknowns)
        notes.push_back(std::format(
            "{} links for {} unknowns: the delays stay close to their prior (factory values). Add "
            "tape-measured distances (--dist or --pos), more boards, or move the tags and range "
            "again (--data file1 --data file2).",
            nlinks, unknowns));
    if (!est && nlinks < unknowns)
        notes.push_back(std::format("{} links for {} unknowns: the layout is not determined.", nlinks,
                                    unknowns));
    std::vector<Vec3> fixed_pts;
    for (auto& k : order) fixed_pts.push_back(pts[ni[k]]);
    if (dim >= 2 && static_cast<int>(fixed_pts.size()) > dim) {
        auto ext = extents(fixed_pts);
        if (ext[dim - 1] < std::max(0.10, 0.05 * ext[0])) {
            const char* shape = dim == 2 ? "on one line" : "in one plane";
            notes.push_back(std::format(
                "the fixed boards are nearly {} (spread {:.0f} cm across it): the {} coordinate is "
                "poorly determined. Move an anchor, or use --dim {}.",
                shape, ext[dim - 1] * 100, dim == 2 ? "y" : "z", dim - 1));
        }
    }
    for (int k = 0; k < n; ++k) res.pos[nodes[k]] = pts[k];
    res.b = bs;
    res.links = nlinks;
    res.unknowns = unknowns;
    res.rms = std::sqrt(sq / static_cast<double>(links.size()));
    res.notes = notes;
    res.dim = dim;
    return res;
}

LayoutResult solve_layout(const std::vector<LayoutLink>& all_links, const std::vector<Node>& order,
                          const std::map<Node, double>& heights, const LayoutOptions& opt) {
    std::vector<LayoutLink> links = all_links;
    LayoutResult res = solve_layout_once(links, order, heights, opt);
    // How far each link is off the fit, in its own standard deviations
    // (residual is in link order).
    auto z_of = [](const std::vector<LayoutLink>& ls, const LayoutResult& r) {
        std::vector<double> z;
        for (size_t k = 0; k < ls.size(); ++k) z.push_back(std::abs(std::get<2>(r.residual[k])) / std::sqrt(ls[k].var));
        return z;
    };
    auto sumsq = [](const std::vector<double>& z) {
        double c = 0;
        for (double v : z) c += v * v;
        return c;
    };
    auto name = [&](const Node& k) {
        std::string s = opt.name ? opt.name(k.addr) : hex4(k.addr);
        return k.session >= 0 ? std::format("{} (run {})", s, k.session + 1) : s;
    };
    std::vector<std::string> left_out;
    // Leave out a link far off the others (blocked or reflected), but only one
    // that alone explains the misfit, and only while two spare links remain
    // afterwards to check the rest. With fewer, or when the misfit is spread
    // over many links (uncalibrated delays, boards not where the model says),
    // dropping the "worst" one mostly throws away geometry: keep them all.
    while (res.spare() >= 3) {
        auto z = z_of(links, res);
        const double c_all = sumsq(z);
        std::vector<size_t> by_z(links.size());
        for (size_t k = 0; k < by_z.size(); ++k) by_z[k] = k;
        std::sort(by_z.begin(), by_z.end(), [&](size_t a, size_t b) { return z[a] > z[b]; });
        if (by_z.empty() || z[by_z[0]] < LINK_Z_GATE) break;
        // The worst few in turn; keep the removal that leaves the others most
        // consistent. Each end must keep dim + 1 links, so its position stays
        // checked by a spare one and a bad link can still be told from a good one.
        std::map<Node, int> deg;
        for (auto& ln : links) ++deg[ln.a], ++deg[ln.b];
        std::optional<size_t> pick;
        double best_c = 0, best_z = 0;
        LayoutResult best;
        for (size_t t = 0; t < std::min<size_t>(3, by_z.size()) && z[by_z[t]] >= LINK_Z_GATE; ++t) {
            const LayoutLink& ln = links[by_z[t]];
            if (deg[ln.a] - 1 < opt.dim + 1 || deg[ln.b] - 1 < opt.dim + 1) continue;
            std::vector<LayoutLink> rest = links;
            rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(by_z[t]));
            LayoutResult r;
            try {
                r = solve_layout_once(rest, order, heights, opt);
            } catch (const SolveError&) {
                continue;
            }
            auto zr = z_of(rest, r);
            double c = sumsq(zr);
            if (!pick || c < best_c)
                pick = by_z[t], best_c = c, best_z = *std::max_element(zr.begin(), zr.end()), best = std::move(r);
        }
        // Explained: the rest then all fit, or the misfit falls to a quarter.
        if (!pick || (best_z >= LINK_Z_GATE && best_c > 0.25 * c_all)) break;
        const LayoutLink ln = links[*pick];
        links.erase(links.begin() + static_cast<std::ptrdiff_t>(*pick));
        res = std::move(best);
        // Off by: what was measured minus what the layout without it gives.
        double fit = norm(sub(res.pos.at(ln.a), res.pos.at(ln.b))) + get_or(res.b, ln.ba, 0.0) + get_or(res.b, ln.bb, 0.0);
        left_out.push_back(std::format("{}-{} ({:+.0f} cm)", name(ln.a), name(ln.b), (ln.mean - fit) * 100));
    }
    if (!left_out.empty())
        res.notes.push_back(std::format("left out, far off the other ranges (blocked or reflected line of sight?): {}",
                                        join(left_out, ", ")));
    res.left_out = left_out;
    return res;
}

// --------------------------------------------------------------------------
// The hub and anchors lying flat
// --------------------------------------------------------------------------

namespace {

using P2 = std::array<double, 2>;

double d2(const P2& a, const P2& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); }

// The two points at distance ri from pi and rj from pj (mirror images across
// the line pi-pj), and by how much the three distances miss forming a
// triangle (0 when they do).
std::tuple<P2, P2, double> two_circles(const P2& pi, const P2& pj, double ri, double rj) {
    double l = std::max(d2(pi, pj), 1e-9);
    P2 u{(pj[0] - pi[0]) / l, (pj[1] - pi[1]) / l};
    P2 nrm{-u[1], u[0]};
    double a = (ri * ri - rj * rj + l * l) / (2 * l);
    double h2 = ri * ri - a * a;
    double gap = std::max({0.0, l - ri - rj, std::abs(ri - rj) - l});
    double h = std::sqrt(std::max(h2, 0.0));
    P2 base{pi[0] + a * u[0], pi[1] + a * u[1]};
    return {P2{base[0] + h * nrm[0], base[1] + h * nrm[1]}, P2{base[0] - h * nrm[0], base[1] - h * nrm[1]}, gap};
}

P2 reflect(const P2& p, const P2& a, const P2& b) {
    double l = std::max(d2(a, b), 1e-9);
    P2 u{(b[0] - a[0]) / l, (b[1] - a[1]) / l};
    double t = (p[0] - a[0]) * u[0] + (p[1] - a[1]) * u[1];
    P2 f{a[0] + t * u[0], a[1] + t * u[1]};
    return {2 * f[0] - p[0], 2 * f[1] - p[1]};
}

}  // namespace

PlaneResult solve_plane(const std::map<Pair, PlaneLink>& all_links, const std::vector<int>& order, int side,
                        const std::function<std::string(int)>& name_fn) {
    const int n = static_cast<int>(order.size());
    if (n < 2) throw SolveError("need the hub and at least one anchor");
    auto name = [&](int k) { return name_fn ? name_fn(order[k]) : hex4(order[k]); };
    std::map<int, int> idx;
    for (int k = 0; k < n; ++k) idx[order[k]] = k;

    // The links between the listed boards, by index.
    struct L {
        int i, j;
        double mean, sg;
        bool used = true;
    };
    std::vector<L> links;
    std::map<std::pair<int, int>, size_t> at;
    for (auto& [p, l] : all_links) {
        if (!idx.count(p.first) || !idx.count(p.second) || p.first == p.second) continue;
        int i = idx[p.first], j = idx[p.second];
        if (i > j) std::swap(i, j);
        at[{i, j}] = links.size();
        links.push_back({i, j, l.mean, std::sqrt(std::max(l.var, 1e-8))});
    }
    auto link = [&](int i, int j) -> const L* {
        auto it = at.find({std::min(i, j), std::max(i, j)});
        return it == at.end() ? nullptr : &links[it->second];
    };

    PlaneResult res;
    auto note = [&](std::string s) { res.notes.push_back(std::move(s)); };

    // ---- Step 1: place the boards one by one.
    std::vector<P2> p(n, P2{0, 0});
    std::vector<std::pair<int, int>> ref(n, {-1, -1});  // the two boards each was placed from
    const L* l01 = link(0, 1);
    if (!l01) throw SolveError(std::format("no ranges between {} and {}: they must see each other", name(0), name(1)));
    if (l01->mean < 0.05) throw SolveError(std::format("{} and {} are too close together", name(0), name(1)));
    p[1] = {l01->mean, 0.0};
    for (int k = 2; k < n; ++k) {
        // The two placed boards with ranges to k that are farthest apart;
        // the hub and the x anchor first, so the y anchor is placed from them.
        int bi = -1, bj = -1;
        double best = -1;
        for (int i = 0; i < k; ++i)
            for (int j = i + 1; j < k; ++j) {
                if (!link(i, k) || !link(j, k)) continue;
                double l = d2(p[i], p[j]) + (i == 0 && j == 1 ? 1e3 : 0.0);
                if (l > best) best = l, bi = i, bj = j;
            }
        if (bi < 0 || (k == 2 && !(bi == 0 && bj == 1))) {
            std::vector<std::string> missing;
            for (int i = 0; i < k; ++i)
                if (!link(i, k)) missing.push_back(name(i) + "-" + name(k));
            throw SolveError(std::format("cannot place {}: no ranges for {}", name(k), join(missing, ", ")));
        }
        auto [a, b, gap] = two_circles(p[bi], p[bj], link(bi, k)->mean, link(bj, k)->mean);
        if (gap > 0.05)
            note(std::format("the ranges {}-{}, {}-{} and {}-{} miss forming a triangle by {:.0f} cm: one of them "
                             "is probably blocked or reflected",
                             name(bi), name(bj), name(bi), name(k), name(bj), name(k), gap * 100));
        ref[k] = {bi, bj};
        if (k == 2) {
            // a is on the left of hub -> x anchor, i.e. +y.
            p[k] = side >= 0 ? a : b;
            continue;
        }
        // The mirror image that fits the ranges to the other placed boards.
        double ca = 0, cb = 0;
        int checks = 0;
        for (int o = 0; o < k; ++o) {
            if (o == bi || o == bj) continue;
            if (auto lo = link(o, k)) {
                ca += std::pow((d2(a, p[o]) - lo->mean) / lo->sg, 2);
                cb += std::pow((d2(b, p[o]) - lo->mean) / lo->sg, 2);
                ++checks;
            }
        }
        if (!checks)
            note(std::format("{} has ranges only to {} and {}: which side of the line between them it is on is a "
                             "guess",
                             name(k), name(bi), name(bj)));
        p[k] = ca <= cb ? a : b;
    }

    // ---- Step 2: refine everything together. Parameters: x of board 1,
    // then x and y of boards 2.. (the hub stays at the origin, board 1 on x).
    const int npar = n == 2 ? 1 : 1 + 2 * (n - 2);
    auto slot = [](int k, int ax) { return k == 1 ? 0 : 1 + 2 * (k - 2) + ax; };  // ax 1 only for k >= 2
    auto pack = [&](const std::vector<P2>& q) {
        std::vector<double> v(npar);
        v[0] = q[1][0];
        for (int k = 2; k < n; ++k) v[slot(k, 0)] = q[k][0], v[slot(k, 1)] = q[k][1];
        return v;
    };
    auto unpack = [&](const std::vector<double>& v) {
        std::vector<P2> q(n, P2{0, 0});
        q[1] = {v[0], 0.0};
        for (int k = 2; k < n; ++k) q[k] = {v[slot(k, 0)], v[slot(k, 1)]};
        return q;
    };
    const double huber = 2.5;  // in standard deviations
    auto cost_of = [&](const std::vector<P2>& q) {
        double c = 0;
        for (auto& l : links) {
            if (!l.used) continue;
            double r = std::abs(d2(q[l.i], q[l.j]) - l.mean) / l.sg;
            c += r < huber ? r * r : 2 * huber * r - huber * huber;
        }
        return c;
    };
    auto normal = [&](const std::vector<P2>& q, Mat& jtj, std::vector<double>& jtr) {
        jtj.assign(npar, std::vector<double>(npar, 0.0));
        jtr.assign(npar, 0.0);
        for (auto& l : links) {
            if (!l.used) continue;
            double dx = q[l.i][0] - q[l.j][0], dy = q[l.i][1] - q[l.j][1];
            double dd = std::max(std::hypot(dx, dy), 1e-9);
            double r = (dd - l.mean) / l.sg;
            double w = std::abs(r) < huber ? 1.0 : huber / std::abs(r);
            std::vector<std::pair<int, double>> g;
            for (auto [k, sg] : {std::make_pair(l.i, 1.0), std::make_pair(l.j, -1.0)}) {
                if (k == 0) continue;
                g.emplace_back(slot(k, 0), sg * dx / dd / l.sg);
                if (k >= 2) g.emplace_back(slot(k, 1), sg * dy / dd / l.sg);
            }
            for (auto& [a, ga] : g) {
                jtr[a] += w * ga * r;
                for (auto& [b, gb] : g) jtj[a][b] += w * ga * gb;
            }
        }
    };
    auto refine = [&](std::vector<P2> q) {
        double lam = 1e-3;
        for (int it = 0; it < 100; ++it) {
            Mat jtj;
            std::vector<double> jtr;
            normal(q, jtj, jtr);
            double c0 = cost_of(q);
            bool better = false;
            for (int t = 0; t < 12 && !better; ++t) {
                Mat a = jtj;
                for (int i = 0; i < npar; ++i) a[i][i] += lam * (jtj[i][i] + 1e-6);
                std::vector<double> neg(npar);
                for (int i = 0; i < npar; ++i) neg[i] = -jtr[i];
                std::vector<double> step;
                try {
                    step = solve(a, neg);
                } catch (const SolveError&) {
                    lam *= 10;
                    continue;
                }
                auto v = pack(q);
                for (int i = 0; i < npar; ++i) v[i] += step[i];
                auto tq = unpack(v);
                double c1 = cost_of(tq);
                if (c1 < c0) {
                    better = true;
                    q = tq;
                    lam = std::max(lam / 3, 1e-9);
                    if (c0 - c1 < 1e-10) return q;
                } else {
                    lam *= 10;
                }
            }
            if (!better) break;
        }
        return q;
    };
    p = refine(p);

    // A range far off the others (blocked or reflected) is left out while at
    // least one spare range remains to check the rest.
    auto n_used = [&] {
        int c = 0;
        for (auto& l : links) c += l.used ? 1 : 0;
        return c;
    };
    auto sumsq = [&](const std::vector<P2>& q, double* worst_z) {
        double c = 0, wz = 0;
        for (auto& l : links) {
            if (!l.used) continue;
            double z = std::abs(l.mean - d2(q[l.i], q[l.j])) / l.sg;
            c += z * z;
            wz = std::max(wz, z);
        }
        if (worst_z) *worst_z = wz;
        return c;
    };
    std::vector<std::string> left_out;
    while (n_used() - npar >= 2) {
        double wz;
        sumsq(p, &wz);
        if (wz < 4.0) break;
        // Leave out, in turn, each range, and keep the one whose removal
        // leaves the others most consistent.
        L* pick = nullptr;
        double best_c = 0;
        std::vector<P2> best_p;
        for (auto& l : links) {
            if (!l.used) continue;
            std::vector<int> deg(n, 0);
            for (auto& m : links)
                if (m.used && &m != &l) ++deg[m.i], ++deg[m.j];
            if (deg[l.i] < 2 || deg[l.j] < 2) continue;
            l.used = false;
            auto q = refine(p);
            double c = sumsq(q, nullptr);
            l.used = true;
            if (!pick || c < best_c) pick = &l, best_c = c, best_p = q;
        }
        if (!pick || best_c > 0.5 * sumsq(p, nullptr)) break;  // no single range explains it
        pick->used = false;
        p = best_p;
        left_out.push_back(std::format("{}-{} ({:+.0f} cm)", name(pick->i), name(pick->j),
                                       (pick->mean - d2(p[pick->i], p[pick->j])) * 100));
    }

    // ---- Step 3: a board placed from two others could be the mirror image
    // across the line between them. Try each flip; keep it if it fits better,
    // and say so when the two fit about equally well.
    for (int k = 3; k < n; ++k) {
        auto [i, j] = ref[k];
        auto q = p;
        q[k] = reflect(p[k], p[i], p[j]);
        q = refine(q);
        if (d2(q[k], p[k]) < 0.25) continue;  // came back: no second solution
        double c_now = cost_of(p), c_alt = cost_of(q);
        if (c_alt < c_now - 1e-9) {
            std::swap(p, q);
            std::swap(c_now, c_alt);
        }
        if (c_alt - c_now < 9.0)
            note(std::format("{} could also be the mirror image across the line {}-{} (the ranges fit both about "
                             "as well): check its position, or move it farther from that line",
                             name(k), name(i), name(j)));
    }
    if (n > 2 && p[2][1] * side < 0)  // keep the convention (refinement never flips it, but be sure)
        for (auto& q : p) q[1] = -q[1];

    // ---- Results and checks.
    double sq = 0;
    for (auto& l : links) {
        double e = l.mean - d2(p[l.i], p[l.j]);
        res.residual[{std::min(order[l.i], order[l.j]), std::max(order[l.i], order[l.j])}] = e;
        if (!l.used) continue;
        sq += e * e;
        if (std::abs(e) > 0.05 && std::abs(e) > 3 * l.sg)
            note(std::format("the range {}-{} disagrees with the others by {:+.0f} cm: blocked or reflected line "
                             "of sight?",
                             name(l.i), name(l.j), e * 100));
    }
    if (!left_out.empty())
        note(std::format("left out, far off the other ranges (blocked or reflected line of sight?): {}",
                         join(left_out, ", ")));
    res.links = n_used();
    res.unknowns = npar;
    res.rms = res.links ? std::sqrt(sq / static_cast<double>(res.links)) : 0.0;
    if (n > 2) {
        double off = std::abs(p[2][1]);
        if (off < std::max(0.20, 0.10 * p[1][0]))
            note(std::format("{} is only {:.0f} cm from the line through {} and {}: the y direction is poorly "
                             "defined. Pick another anchor for +y/-y, or move it farther off that line",
                             name(2), off * 100, name(0), name(1)));
    }
    if (res.spare() > 0 && res.rms > 0.08)
        note(std::format("the ranges do not fit a flat layout well (rms {:.0f} cm): if the boards are not all in "
                         "one plane use --layout 3d, otherwise look for a blocked pair",
                         res.rms * 100));
    {
        Mat jtj;
        std::vector<double> jtr;
        normal(p, jtj, jtr);
        try {
            Mat cov = inverse(jtj);
            res.sigma[order[0]] = 0.0;
            res.sigma[order[1]] = std::sqrt(std::max(cov[0][0], 0.0));
            for (int k = 2; k < n; ++k)
                res.sigma[order[k]] =
                    std::sqrt(std::max(cov[slot(k, 0)][slot(k, 0)] + cov[slot(k, 1)][slot(k, 1)], 0.0));
        } catch (const SolveError&) {
        }
    }
    for (int k = 0; k < n; ++k) res.pos[order[k]] = {p[k][0], p[k][1], 0.0};
    return res;
}

}  // namespace ist
