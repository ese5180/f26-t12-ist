// Calibration and positioning math.
//
// Problem sizes are tiny (at most a few dozen boards), so small dense solvers
// are plenty. All lengths are metres.
//
// Range model (docs/research/uwb-calibration-algorithms.md section 6.1):
//
//     measured_ij = |p_i - p_j| + b_i + b_j + noise
//
// b_i is board i's range offset from a wrong antenna delay. With the delay d_i
// programmed for both TX and RX, the board's corrected delay is
// d_i + b_i / M_PER_DTU (4.69 mm per unit).
//
// Everything that involves positions works in 1, 2 or 3 dimensions. The hub
// and its anchors are the fixed boards; n anchors (n + 1 fixed boards) carry
// min(n, 3) dimensions: one anchor a line, two a plane, three space.
#pragma once

#include <array>
#include <compare>
#include <functional>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "protocol.hpp"

namespace ist {

using Vec3 = std::array<double, 3>;
using Mat = std::vector<std::vector<double>>;

// A system that cannot be solved (Python's ValueError).
struct SolveError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// ---- small dense linear algebra ----

std::vector<double> solve(const Mat& a, const std::vector<double>& b);  // throws SolveError
Mat inverse(const Mat& a);
// Eigen-decomposition of a symmetric matrix: (values, vectors as columns).
std::pair<std::vector<double>, Mat> jacobi_eig(const Mat& s, int sweeps = 60);

double dist(const Vec3& a, const Vec3& b);

// ---- pair statistics ----

struct PairStat {
    int n = 0;
    double mean = 0;     // metres, after outlier trimming
    double std = 0;      // metres (NaN with one sample)
    double nlos_db = 0;  // median receive minus first-path power
    int dropped = 0;
    // Variance of the mean, with a 5 mm floor for unmodelled bias.
    double var_mean() const;
};

using PairStats = std::map<Pair, PairStat>;

// Per-pair mean and spread, both directions pooled, with samples more than 4
// robust deviations from the median dropped (multipath spikes).
PairStats pair_stats(const std::vector<Range>& ranges, int min_samples = 3);

// ---- antenna delays from tape-measured distances ----

using Prior = std::map<int, std::pair<double, double>>;  // addr -> (mean, sigma)

struct DelayResult {
    std::map<int, double> b;                 // range offset per board (m)
    std::map<int, double> sigma;             // its standard deviation (m)
    std::map<Pair, double> residual;         // measured - true - b_i - b_j (m)
    std::vector<Pair> used;
    std::map<Pair, std::string> dropped;
    int spare = 0;                           // equations minus unknowns
    int new_delay(int addr, int current) const;
};

// Weighted least squares for b over every board in `prior`. Each pair with a
// known distance gives mean_ij - D_ij = b_i + b_j. Noisy links (std > max_std)
// and links whose residual exceeds `gate` sigmas are dropped while enough
// equations remain.
DelayResult solve_delays(const PairStats& stats, const std::map<Pair, double>& known,
                         const Prior& prior, double tape_sigma = 0.01, double max_std = 0.10,
                         double gate = 3.0);

// ---- geometry ----

// RMS spread of the points along their three principal axes, largest first.
std::array<double, 3> extents(const std::vector<Vec3>& points);

// Dimensions the hub plus n anchors can calibrate and track: one per anchor, up to three.
int max_dim(int n_anchors);

// ---- tag position from ranges to boards at known positions ----

struct Fix {
    Vec3 pos{};
    double rms = 0;    // rms range residual (m)
    int n = 0;         // ranges used
    double off = 0;    // 1D only: distance from the line; negative when the
                       // ranges are too short to reach it (range bias)
    double gain = 1;   // 1D only: variance of x per unit of range variance
};

// dim 1: at least 2 boards; the position along the x axis.
// dim 2: at least 3 boards; (x, y) with the tag at height z.
// dim 3: at least 4 boards; (x, y, z). If the boards lie in one plane the two
//        mirror images fit equally well: the one nearer `prev`, or else nearer
//        height z, is returned.
std::optional<Fix> fix_position(const std::vector<Vec3>& anchors, const std::vector<double>& ranges,
                                int dim, double z = 0.0, std::optional<Vec3> prev = std::nullopt);

// Constant-velocity Kalman filter in 1, 2 or 3 dimensions.
class Ekf {
public:
    Ekf(const std::vector<double>& pos, int dim, double accel = 2.0, double sigma = 0.10);
    Vec3 position(double z = 0.0) const;
    void predict(double dt);
    // One range to a board at a known position; false if gated out.
    bool update(const Vec3& anchor, double rng, double z_tag = 0.0, double gate = 9.0);
    // A direct measurement of one coordinate; false if gated out.
    bool update_axis(int axis, double value, double var, double gate = 9.0);

    int dim;
    std::vector<double> s;  // state: position, then velocity
    Mat p;
    double accel, sigma;
    int rejected = 0;

private:
    bool scalar_update(const std::vector<double>& h, double innov, double var, double gate);
};

// ---- layout (and optional delay self-calibration) from ranges alone ----

// Coordinates whose distances best match d (Torgerson MDS).
Mat classical_mds(const Mat& d, int dim = 2);

// A node of the layout: a fixed board (session -1), or a tag in one session.
struct Node {
    int session = -1;
    int addr = 0;
    Node() = default;
    Node(int a) : addr(a) {}  // NOLINT: a fixed board by its address
    Node(int s, int a) : session(s), addr(a) {}
    auto operator<=>(const Node&) const = default;
};

struct LayoutLink {
    Node a, b;       // node keys
    int ba = 0, bb = 0;  // board addresses (for delay offsets)
    double mean = 0;
    double var = 0;
};

struct LayoutResult {
    std::map<Node, Vec3> pos;
    std::map<int, double> b;
    std::map<int, double> sigma_b;
    std::vector<std::tuple<Node, Node, double>> residual;
    int links = 0;
    int unknowns = 0;
    double rms = 0;
    std::vector<std::string> notes;
    int dim = 2;
    int spare() const { return links - unknowns; }
};

struct LayoutOptions {
    int dim = 2;
    bool estimate_delays = false;
    Prior prior;
    std::map<std::pair<Node, Node>, double> known;
    int side = 1;
    int up = 1;
    std::map<Node, double> z_hint;
    int iters = 80;
    double tape_sigma = 0.01;
};

// Positions of every node in 1, 2 or 3 dimensions, optionally with each
// board's range offset b. The frame is pinned by the order of the fixed boards:
//   order[0] (the hub) the origin; order[1] on +x; order[2] on the +y side
//   (side -1: -y), dim >= 2; order[3] above the plane of the first three
//   (up -1: below), dim 3.
// Throws SolveError.
LayoutResult solve_layout(const std::vector<LayoutLink>& links, const std::vector<Node>& order,
                          const std::map<Node, double>& heights, const LayoutOptions& opt = {});

// ---- the hub and anchors lying flat, from their distances alone ----

struct PlaneLink {
    double mean = 0;  // measured distance (m), delay-corrected
    double var = 0;   // its variance (m^2)
};

struct PlaneResult {
    std::map<int, Vec3> pos;          // z = 0 for every board
    std::map<Pair, double> residual;  // measured - fitted distance (m)
    std::map<int, double> sigma;      // rough position uncertainty per board (m)
    std::vector<std::string> notes;   // warnings, in words (board addresses as %04x)
    double rms = 0;
    int links = 0;
    int unknowns = 0;
    int spare() const { return links - unknowns; }
};

// Positions of boards that all lie in one plane, from the distance between
// every pair. order[0] (the hub) is the origin; order[1] lies on +x;
// order[2] is on the +y side (side -1: -y), not necessarily on the y axis.
// Each further board is placed from its distances to two boards already
// placed, the mirror image chosen by its distances to the others, and then
// all positions are refined together by robust weighted least squares.
// Throws SolveError when a board cannot be placed (a missing pair).
// `name` turns an address into the board's name for the notes.
PlaneResult solve_plane(const std::map<Pair, PlaneLink>& links, const std::vector<int>& order, int side = 1,
                        const std::function<std::string(int)>& name = {});

}  // namespace ist
