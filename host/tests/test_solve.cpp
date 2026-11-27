#include <cmath>
#include <format>
#include <limits>
#include <map>
#include <random>
#include <set>

#include "check.hpp"
#include "sim.hpp"
#include "solve.hpp"
#include "util.hpp"

static double NaN_d() { return std::numeric_limits<double>::quiet_NaN(); }

using namespace ist;

namespace {

double dist2(double ax, double ay, double bx, double by) { return std::hypot(ax - bx, ay - by); }

Vec3 v3(std::initializer_list<double> p) {
    Vec3 v{0, 0, 0};
    size_t i = 0;
    for (double x : p) v[i++] = x;
    return v;
}

std::vector<Node> nodes(std::initializer_list<int> ks) { return std::vector<Node>(ks.begin(), ks.end()); }

PairStat stat(double mean, double sd = 0.02, int n = 200) { return PairStat{n, mean, sd, 2.0, 0}; }

// Links between every pair of keys (key order as given), with offsets and noise.
std::vector<LayoutLink> links_for(const std::map<int, Vec3>& pts, const std::map<int, double>* b = nullptr,
                                  double noise = 0.0, Rng* rng = nullptr, std::set<std::pair<int, int>> skip = {}) {
    std::vector<LayoutLink> out;
    for (auto& [i, pi] : pts)
        for (auto& [j, pj] : pts) {
            if (!(i < j) || skip.count({i, j}) || skip.count({j, i})) continue;
            double d = dist(pi, pj);
            double off = b ? b->at(i) + b->at(j) : 0.0;
            double nz = rng ? rng->gauss(0, noise) : 0.0;
            out.push_back({Node(i), Node(j), i, j, d + off + nz, 0.01 * 0.01});
        }
    return out;
}

double worst(const LayoutResult& lay, const std::map<int, Vec3>& pts) {
    double w = 0;
    for (auto& [k, p] : pts) w = std::max(w, dist(lay.pos.at(Node(k)), p));
    return w;
}

LayoutOptions dimopt(int dim) {
    LayoutOptions o;
    o.dim = dim;
    return o;
}

std::vector<double> ranges_to(const Vec3& p, const std::vector<Vec3>& anchors) {
    std::vector<double> r;
    for (auto& a : anchors) r.push_back(dist(p, a));
    return r;
}

}  // namespace

TEST(linear_algebra) {
    Mat a{{4.0, 1.0, 0.0}, {1.0, 3.0, 1.0}, {0.0, 1.0, 2.0}};
    std::vector<double> b{1.0, 2.0, 3.0};
    auto x = solve(a, b);
    for (int i = 0; i < 3; ++i) {
        double s = 0;
        for (int j = 0; j < 3; ++j) s += a[i][j] * x[j];
        CHECK(std::abs(s - b[i]) < 1e-12);
    }
    auto inv = inverse(a);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) {
            double s = 0;
            for (int k = 0; k < 3; ++k) s += a[i][k] * inv[k][j];
            CHECK(std::abs(s - (i == j)) < 1e-12);
        }
    auto vals = jacobi_eig(a).first;
    CHECK(std::abs(vals[0] + vals[1] + vals[2] - 9.0) < 1e-9);
    CHECK_THROWS(solve(Mat{{1.0, 2.0}, {2.0, 4.0}}, {1.0, 2.0}), SolveError, "singular");
}

TEST(mds_recovers_distances) {
    std::vector<std::pair<double, double>> pts{{0, 0}, {4, 0}, {4, 3}, {0, 3}, {2, 1.5}};
    Mat d(5, std::vector<double>(5));
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 5; ++j) d[i][j] = dist2(pts[i].first, pts[i].second, pts[j].first, pts[j].second);
    auto xy = classical_mds(d);
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 5; ++j)
            CHECK(std::abs(dist2(xy[i][0], xy[i][1], xy[j][0], xy[j][1]) - d[i][j]) < 1e-6);
}

TEST(one_dimension_per_anchor_up_to_three) {
    std::vector<int> got;
    for (int n = 0; n < 6; ++n) got.push_back(max_dim(n));
    CHECK((got == std::vector<int>{0, 1, 2, 3, 3, 3}));
}

TEST(extents_show_a_line_and_a_plane) {
    auto line = extents({v3({0, 0, 0}), v3({2, 0, 0}), v3({5, 0, 0})});
    CHECK(line[0] > 1 && line[1] < 1e-9);
    auto plane = extents({v3({0, 0, 0}), v3({4, 0, 0}), v3({4, 3, 0}), v3({0, 3, 0})});
    CHECK(plane[1] > 1 && plane[2] < 1e-9);
}

// ---- antenna delays ----

TEST(delays_three_boards_exact) {
    std::map<int, double> b{{1, 0.06}, {2, -0.03}, {3, 0.11}};
    std::map<Pair, double> truth{{{1, 2}, 3.0}, {{1, 3}, 2.0}, {{2, 3}, 2.5}};
    PairStats stats;
    for (auto& [p, d] : truth) stats[p] = stat(d + b[p.first] + b[p.second]);
    Prior prior;
    for (auto& [a, v] : b) prior[a] = {0.0, 0.3};
    auto res = solve_delays(stats, truth, prior);
    CHECK(res.spare == 0);
    for (auto& [a, v] : b) CHECK(std::abs(res.b[a] - v) < 0.01);
}

TEST(delays_with_too_few_distances_use_prior) {
    Prior prior{{1, {0.05, 0.05}}, {2, {0.02, 0.05}}, {3, {-0.01, 0.05}}};
    PairStats stats{{{1, 2}, stat(3.0 + 0.07)}};
    auto res = solve_delays(stats, {{{1, 2}, 3.0}}, prior);
    CHECK(res.spare == -2);
    CHECK(std::abs(res.b[3] - (-0.01)) < 1e-9);          // untouched board keeps its prior
    CHECK(std::abs(res.b[1] + res.b[2] - 0.07) < 0.01);   // the measured pair is honoured
}

TEST(delays_drop_bad_link_with_many_boards) {
    Rng rng(3);
    std::map<int, Vec3> pts;
    for (int i = 1; i <= 6; ++i) pts[i] = {rng.uniform(0, 5), rng.uniform(0, 5), 0};
    std::map<int, double> b;
    for (auto& [i, p] : pts) b[i] = rng.uniform(-0.08, 0.08);
    std::map<Pair, double> known;
    PairStats stats;
    for (auto& [i, pi] : pts)
        for (auto& [j, pj] : pts)
            if (i < j) {
                double d = dist(pi, pj);
                known[{i, j}] = d;
                stats[{i, j}] = stat(d + b[i] + b[j] + rng.gauss(0, 0.003));
            }
    stats[{2, 5}] = stat(stats[{2, 5}].mean + 0.40);  // blocked path
    Prior prior;
    for (auto& [a, p] : pts) prior[a] = {0.0, 0.3};
    auto res = solve_delays(stats, known, prior);
    CHECK(res.dropped.count({2, 5}));
    double w = 0;
    for (auto& [a, p] : pts) w = std::max(w, std::abs(res.b[a] - b[a]));
    CHECK(w < 0.015);
}

// ---- layout ----

TEST(layout_1d_hub_and_one_anchor) {
    std::map<int, Vec3> pts{{1, v3({0.0})}, {2, v3({3.5})}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2}), {}, dimopt(1));
    CHECK(lay.dim == 1 && lay.spare() == 0 && lay.unknowns == 1);
    CHECK(worst(lay, pts) < 1e-6);
}

TEST(layout_1d_with_tags_on_the_line_and_a_bad_height_ignored) {
    std::map<int, Vec3> pts{{1, v3({0.0})}, {2, v3({4.0})}, {3, v3({1.0})}, {4, v3({5.5})}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2}), {{Node(2), 9.0}}, dimopt(1));  // heights do not apply in 1D
    CHECK(lay.spare() == 3);  // 6 links, 3 unknowns
    CHECK(worst(lay, pts) < 1e-4);
}

TEST(layout_2d_hub_and_two_anchors) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({3, 0})}, {3, v3({1, 2})}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2, 3}), {}, dimopt(2));
    CHECK(lay.spare() == 0 && lay.unknowns == 3);
    CHECK(worst(lay, pts) < 1e-3);
}

TEST(layout_2d_with_a_tag_as_an_extra_node) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({3, 0})}, {3, v3({1, 2})}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2}), {});
    CHECK(lay.spare() == 0);
    for (auto& [k, p] : pts) CHECK(dist2(lay.pos[Node(k)][0], lay.pos[Node(k)][1], p[0], p[1]) < 1e-3);
}

TEST(layout_2d_mirror_convention) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({3, 0})}, {3, v3({1, -2})}, {4, v3({2, 1})}};
    LayoutOptions o;
    o.side = 1;
    auto lay = solve_layout(links_for(pts), nodes({1, 2, 3}), {}, o);
    CHECK(lay.pos[Node(3)][1] > 0);  // order[2] forced to +y
    o.side = -1;
    lay = solve_layout(links_for(pts), nodes({1, 2, 3}), {}, o);
    CHECK(dist2(lay.pos[Node(4)][0], lay.pos[Node(4)][1], 2, 1) < 1e-3);
}

TEST(layout_2d_noisy_with_outlier) {
    Rng rng(7);
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({5, 0})}, {3, v3({5, 4})},
                            {4, v3({0, 4})}, {5, v3({2, 2})}, {6, v3({3, 1})}};
    auto links = links_for(pts, nullptr, 0.01, &rng);
    links[3].mean += 0.6;  // one multipath link
    auto lay = solve_layout(links, nodes({1, 2, 4}), {});
    double err = 0;
    for (auto& [k, p] : pts) err = std::max(err, dist2(lay.pos[Node(k)][0], lay.pos[Node(k)][1], p[0], p[1]));
    CHECK(err < 0.05);
}

TEST(layout_3d_hub_and_three_anchors) {
    std::map<int, Vec3> pts{{1, v3({0, 0, 0})}, {2, v3({4, 0, 0})}, {3, v3({4, 3, 0})}, {4, v3({0.5, 3, 1.2})}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2, 3, 4}), {}, dimopt(3));
    CHECK(lay.dim == 3 && lay.spare() == 0 && lay.unknowns == 6);
    CHECK(worst(lay, pts) < 1e-3);
}

TEST(layout_3d_tags_only_ranged_to_the_fixed_boards) {
    // Field mode has no tag-to-tag ranges; tags above and below the plane.
    std::map<int, Vec3> pts{{1, v3({0, 0, 0})},       {2, v3({4, 0, 0})},        {3, v3({4, 3, 0})},
                            {4, v3({0.5, 3, 1.2})},   {5, v3({1.5, 2.0, 0.3})},  {6, v3({2.5, 1.0, -0.6})},
                            {7, v3({3.0, 2.5, 0.9})}};
    auto lay = solve_layout(links_for(pts, nullptr, 0, nullptr, {{5, 6}, {5, 7}, {6, 7}}), nodes({1, 2, 3, 4}), {},
                            dimopt(3));
    CHECK(lay.spare() == 3);
    CHECK(worst(lay, pts) < 1e-3);
}

TEST(layout_3d_mirror_conventions) {
    std::map<int, Vec3> pts{{1, v3({0, 0, 0})}, {2, v3({4, 0, 0})}, {3, v3({4, 3, 0})},
                            {4, v3({0.5, 3, -1.2})}, {5, v3({1.5, 2.0, 0.3})}};
    LayoutOptions o = dimopt(3);
    o.up = 1;
    auto lay = solve_layout(links_for(pts), nodes({1, 2, 3, 4}), {}, o);
    CHECK(lay.pos[Node(4)][2] > 0);  // third anchor forced above
    CHECK(std::abs(lay.pos[Node(5)][2] + 0.3) < 1e-3);
    o.up = -1;
    lay = solve_layout(links_for(pts), nodes({1, 2, 3, 4}), {}, o);
    CHECK(worst(lay, pts) < 1e-3);
}

TEST(layout_3d_with_measured_heights_is_level) {
    // Anchors at different heights: with heights given the frame is the floor's.
    std::map<int, Vec3> pts{{1, v3({0, 0, 2.0})}, {2, v3({5, 0, 2.6})}, {3, v3({5, 4, 1.8})},
                            {4, v3({0, 4, 3.0})}, {5, v3({2.0, 1.5, 0.4})}};
    std::map<Node, double> heights;
    for (int k : {1, 2, 3, 4}) heights[Node(k)] = pts[k][2];
    LayoutOptions o = dimopt(3);
    o.z_hint = {{Node(5), 0.0}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2, 3, 4}), heights, o);
    CHECK(lay.unknowns == 5 + 3 && lay.spare() == 2);
    CHECK(worst(lay, pts) < 1e-3);
}

TEST(layout_warns_about_boards_in_one_plane) {
    std::map<int, Vec3> pts{{1, v3({0, 0, 0})}, {2, v3({4, 0, 0})}, {3, v3({4, 3, 0})}, {4, v3({0, 3, 0.02})}};
    auto lay = solve_layout(links_for(pts), nodes({1, 2, 3, 4}), {}, dimopt(3));
    bool found = false;
    for (auto& n : lay.notes) found = found || (check::contains(n, "in one plane") && check::contains(n, "--dim 2"));
    CHECK(found);
    auto flat = solve_layout(links_for(pts), nodes({1, 2, 3, 4}), {}, dimopt(2));
    CHECK(flat.notes.empty() && flat.spare() == 1);
}

TEST(self_calibration_seven_boards) {
    Rng rng(11);
    std::map<int, Vec3> pts;
    for (int i = 1; i <= 7; ++i) pts[i] = {rng.uniform(0, 6), rng.uniform(0, 6), 0};
    pts[1] = {0, 0, 0};
    pts[2] = {5, 0, 0};
    std::map<int, double> b;
    for (auto& [i, p] : pts) b[i] = rng.uniform(-0.06, 0.06);
    LayoutOptions o;
    o.estimate_delays = true;
    for (auto& [i, p] : pts) o.prior[i] = {b[i] + rng.gauss(0, 0.02), 0.05};
    auto links = links_for(pts, &b, 0.003, &rng);
    auto lay = solve_layout(links, nodes({1, 2}), {}, o);
    CHECK(lay.spare() >= 0);
    double w = 0;
    for (auto& [i, p] : pts) w = std::max(w, std::abs(lay.b[i] - b[i]));
    CHECK(w < 0.04);
}

TEST(self_calibration_three_boards_warns) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({3, 0})}, {3, v3({1, 2})}};
    LayoutOptions o;
    o.estimate_delays = true;
    for (auto& [i, p] : pts) o.prior[i] = {0.0, 0.05};
    auto lay = solve_layout(links_for(pts), nodes({1, 2}), {}, o);
    CHECK(lay.spare() < 0 && !lay.notes.empty());
}

// ---- tag position ----

TEST(fix_needs_one_more_board_than_dimensions) {
    std::vector<Vec3> a{v3({0, 0, 0}), v3({4, 0, 0}), v3({4, 3, 0}), v3({0, 3, 1})};
    Vec3 p{1.0, 1.0, 0.2};
    for (int dim = 1; dim <= 3; ++dim) {
        std::vector<Vec3> few(a.begin(), a.begin() + dim), enough(a.begin(), a.begin() + dim + 1);
        CHECK(!fix_position(few, ranges_to(p, few), dim));
        CHECK(fix_position(enough, ranges_to(p, enough), dim));
    }
}

TEST(fix_1d_is_the_foot_of_the_perpendicular) {
    std::vector<Vec3> anchors{v3({0, 0, 0}), v3({4, 0, 0})};
    for (Vec3 p : {v3({1.0, 0.0, 0.0}), v3({1.0, 0.7, 0.3}), v3({3.2, -1.5, 0.0}), v3({5.0, 0.4, 0.0}),
                   v3({-0.8, 0.0, 0.6})}) {
        auto fx = fix_position(anchors, ranges_to(p, anchors), 1);
        CHECK(fx && std::abs(fx->pos[0] - p[0]) < 1e-9 && fx->pos[1] == 0.0 && fx->pos[2] == 0.0);
        CHECK(std::abs(fx->off - std::hypot(p[1], p[2])) < 1e-6);
    }
}

TEST(fix_1d_flags_ranges_too_short_to_reach) {
    std::vector<Vec3> anchors{v3({0, 0, 0}), v3({4, 0, 0})};
    auto fx = fix_position(anchors, {1.5, 2.0}, 1);  // 3.5 m of range for a 4 m gap
    CHECK(fx && fx->off < 0);
}

TEST(fix_2d_three_boards_and_heights) {
    std::vector<Vec3> anchors{v3({0, 0, 2.5}), v3({6, 0, 2.5}), v3({6, 5, 1.0})};
    Vec3 p{2.2, 3.1, 1.2};
    auto fx = fix_position(anchors, ranges_to(p, anchors), 2, 1.2);
    CHECK(fx && dist(fx->pos, p) < 1e-4 && fx->rms < 1e-4);
    anchors.push_back(v3({0, 5, 1.0}));
    fx = fix_position(anchors, ranges_to(p, anchors), 2, 1.2);
    CHECK(fx && dist(fx->pos, p) < 1e-4 && fx->n == 4);
}

TEST(fix_3d_four_boards) {
    std::vector<Vec3> anchors{v3({0, 0, 0}), v3({4, 0, 0}), v3({4, 3, 0}), v3({0.5, 3, 1.2})};
    for (Vec3 p : {v3({1.5, 2.0, 0.3}), v3({2.5, 1.0, -0.8}), v3({3.5, 0.5, 2.0})}) {
        auto fx = fix_position(anchors, ranges_to(p, anchors), 3);
        CHECK(fx && dist(fx->pos, p) < 1e-4);
    }
}

TEST(fix_3d_boards_in_one_plane_uses_the_height_hint_then_the_last_fix) {
    std::vector<Vec3> anchors{v3({0, 0, 2.5}), v3({6, 0, 2.5}), v3({6, 5, 2.5}), v3({0, 5, 2.5})};
    Vec3 p{2.0, 3.0, 1.0};  // its mirror image is at z = 4.0
    auto r = ranges_to(p, anchors);
    CHECK(std::abs(fix_position(anchors, r, 3, 0.0)->pos[2] - 1.0) < 1e-3);
    CHECK(std::abs(fix_position(anchors, r, 3, 5.0)->pos[2] - 4.0) < 1e-3);
    CHECK(std::abs(fix_position(anchors, r, 3, 5.0, Vec3{2.0, 3.0, 1.2})->pos[2] - 1.0) < 1e-3);
}

TEST(fix_tolerates_one_long_range_with_a_spare_board) {
    std::vector<Vec3> anchors{v3({0, 0, 0}), v3({6, 0, 0}), v3({6, 5, 0}), v3({0, 5, 0}), v3({3, 6, 0})};
    Vec3 p{2.0, 2.0, 0.0};
    auto r = ranges_to(p, anchors);
    r[2] += 1.0;  // blocked path reads long
    auto fx = fix_position(anchors, r, 2);
    CHECK(fx && dist(fx->pos, p) < 0.25);
}

static void ekf_follows(int dim) {
    std::vector<Vec3> anchors{v3({0, 0, 0}), v3({6, 0, 0}), v3({6, 5, 0}), v3({0, 5, 2.0}), v3({3, 2, 3.0})};
    Ekf k({1.0, 1.0, 0.5}, dim);
    Rng rng(5);
    int rejected = 0;
    Vec3 p{};
    for (int step = 0; step < 100; ++step) {
        double t = step * 0.1;
        p = {1.0 + 0.3 * t, 1.0 + 0.2 * t, 0.5};
        k.predict(0.1);
        for (size_t i = 0; i < anchors.size(); ++i) {
            double r = dist(p, anchors[i]) + rng.gauss(0, 0.05);
            if (step == 60 && i == 2) {
                r += 1.5;  // blocked path reads long
                rejected += !k.update(anchors[i], r, 0.5);
            } else {
                k.update(anchors[i], r, 0.5);
            }
        }
    }
    CHECK(rejected == 1);
    CHECK(dist(k.position(0.5), p) < 0.15);
}

TEST(ekf_follows_and_rejects_blocked_range_2d) { ekf_follows(2); }
TEST(ekf_follows_and_rejects_blocked_range_3d) { ekf_follows(3); }

TEST(ekf_1d_takes_the_line_fix) {
    std::vector<Vec3> anchors{v3({0, 0, 0}), v3({5, 0, 0})};
    Ekf k({1.0}, 1);
    Rng rng(9);
    double x = 0;
    for (int step = 0; step < 80; ++step) {
        x = 1.0 + 0.04 * step;
        Vec3 p{x, 0.4, 0.0};  // 40 cm beside the line
        k.predict(0.1);
        std::vector<double> r;
        for (auto& a : anchors) r.push_back(dist(p, a) + rng.gauss(0, 0.03));
        auto fx = fix_position(anchors, r, 1);
        k.update_axis(0, fx->pos[0], fx->gain * 0.03 * 0.03);
    }
    CHECK(std::abs(k.position()[0] - x) < 0.08 && k.position()[1] == 0.0 && k.position()[2] == 0.0);
    CHECK(std::abs(k.s[1] - 0.4) < 0.15);  // the velocity state
}

// ---- the hub and anchors lying flat ----

namespace {

std::map<Pair, PlaneLink> plane_links(const std::map<int, Vec3>& pts, double noise = 0.0, Rng* rng = nullptr,
                                      std::set<std::pair<int, int>> skip = {}) {
    std::map<Pair, PlaneLink> out;
    for (auto& [i, pi] : pts)
        for (auto& [j, pj] : pts) {
            if (!(i < j) || skip.count({i, j})) continue;
            out[{i, j}] = {dist(pi, pj) + (rng ? rng->gauss(0, noise) : 0.0), 0.02 * 0.02};
        }
    return out;
}

double plane_worst(const PlaneResult& r, const std::map<int, Vec3>& pts) {
    double w = 0;
    for (auto& [k, p] : pts) w = std::max(w, dist(r.pos.at(k), p));
    return w;
}

bool has_note(const std::vector<std::string>& notes, const std::string& text) {
    for (auto& n : notes)
        if (check::contains(n, text)) return true;
    return false;
}

}  // namespace

TEST(plane_hub_and_three_anchors_any_side) {
    // x anchor on +x, the y anchor on -y (not on the y axis), the third on +y.
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4.2, 0})}, {3, v3({1.5, -3.1})}, {4, v3({3.0, 2.5})}};
    auto r = solve_plane(plane_links(pts), {1, 2, 3, 4}, -1);
    CHECK(r.links == 6 && r.unknowns == 5 && r.spare() == 1);
    CHECK(plane_worst(r, pts) < 1e-4);
    CHECK(r.notes.empty());
    // +y convention for the same boards: the mirror image.
    auto m = solve_plane(plane_links(pts), {1, 2, 3, 4}, 1);
    CHECK(m.pos[3][1] > 0 && m.pos[4][1] < 0);
}

TEST(plane_any_anchor_can_be_the_x_or_y_reference) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4.2, 0})}, {3, v3({1.5, -3.1})}, {4, v3({3.0, 2.5})}};
    auto r = solve_plane(plane_links(pts), {1, 4, 2, 3}, -1);  // board 4 on +x, board 2 to its right
    double l = std::hypot(3.0, 2.5);
    CHECK(std::abs(r.pos[4][0] - l) < 1e-4 && std::abs(r.pos[4][1]) < 1e-9);
    CHECK(r.pos[2][1] < 0);
    for (int a : {2, 3, 4})
        for (int b : {1, 2, 3, 4})
            if (a != b) CHECK(std::abs(dist(r.pos[a], r.pos[b]) - dist(pts[a], pts[b])) < 1e-4);
}

TEST(plane_noisy_with_six_anchors) {
    Rng rng(3);
    std::map<int, Vec3> pts{{1, v3({0, 0})},    {2, v3({6, 0})},    {3, v3({5, 4})},
                            {4, v3({-1, 4.5})}, {5, v3({2.5, -3})}, {6, v3({7, -2})}, {7, v3({3, 6})}};
    auto r = solve_plane(plane_links(pts, 0.02, &rng), {1, 2, 3, 4, 5, 6, 7}, 1);
    CHECK_MSG(plane_worst(r, pts) < 0.05, std::format("{:.3f}", plane_worst(r, pts)));
    CHECK(r.spare() == 21 - 11);
}

TEST(plane_flags_a_blocked_pair) {
    Rng rng(5);
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({5, 0})}, {3, v3({4, 4})}, {4, v3({0.5, 3.5})}, {5, v3({2.5, -2})}};
    auto links = plane_links(pts, 0.01, &rng);
    links[{3, 4}].mean += 0.45;  // through a wall
    auto r = solve_plane(links, {1, 2, 3, 4, 5}, 1);
    std::string dbg;
    for (auto& nn : r.notes) dbg += nn + " | ";
    for (auto& [k, q] : r.pos) dbg += std::format("{}:({:.2f},{:.2f}) ", k, q[0], q[1]);
    CHECK_MSG(plane_worst(r, pts) < 0.05, std::format("{:.3f} {}", plane_worst(r, pts), dbg));
    CHECK(has_note(r.notes, "left out") && has_note(r.notes, "0003-0004 (+4"));
    CHECK(r.spare() == 2);
}

TEST(plane_warns_when_the_y_anchor_is_on_the_x_axis) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4, 0})}, {3, v3({2, 0.05})}, {4, v3({1, 3})}};
    auto r = solve_plane(plane_links(pts), {1, 2, 3, 4}, 1, [](int a) { return std::format("b{}", a); });
    CHECK(has_note(r.notes, "b3 is only 5 cm from the line through b1 and b2"));
}

TEST(plane_warns_about_a_mirror_it_cannot_tell) {
    // Board 4 ranges only to the hub and the x anchor.
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4, 0})}, {3, v3({1, 3})}, {4, v3({2, -2})}};
    auto r = solve_plane(plane_links(pts, 0, nullptr, {{3, 4}}), {1, 2, 3, 4}, 1);
    CHECK(has_note(r.notes, "side of the line"));
}

TEST(plane_reports_a_missing_pair) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4, 0})}, {3, v3({1, 3})}};
    CHECK_THROWS(solve_plane(plane_links(pts, 0, nullptr, {{2, 3}}), {1, 2, 3}, 1), SolveError, "cannot place 0003");
    CHECK_THROWS(solve_plane(plane_links(pts, 0, nullptr, {{1, 2}}), {1, 2, 3}, 1), SolveError,
                 "no ranges between 0001 and 0002");
}

TEST(plane_hub_and_one_anchor) {
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({3.3, 0})}};
    auto r = solve_plane(plane_links(pts), {1, 2}, 1);
    CHECK(r.unknowns == 1 && std::abs(r.pos[2][0] - 3.3) < 1e-9);
}

TEST(plane_three_flat_anchors_with_range_noise) {
    // What used to go wrong: three anchors lying flat (they were solved in 3D).
    for (int seed = 1; seed <= 20; ++seed) {
        Rng rng(static_cast<uint64_t>(seed));
        std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4, 0})}, {3, v3({3.5, 3})}, {4, v3({0.5, 3.2})}};
        auto r = solve_plane(plane_links(pts, 0.02, &rng), {1, 2, 3, 4}, 1);
        CHECK_MSG(plane_worst(r, pts) < 0.08, std::format("seed {}: {:.3f}", seed, plane_worst(r, pts)));
    }
}

TEST(average_window_zero_passes_positions_through) {
    PositionAverage a(0.0);
    CHECK(a.add(0.0, v3({1, 2})) == v3({1, 2}));
    CHECK(a.add(0.1, v3({1.2, 2})) == v3({1.2, 2}) && a.size() == 0);
}

TEST(average_is_the_mean_of_the_last_window) {
    PositionAverage a(0.25);
    CHECK(a.add(0.0, v3({0.0})) == v3({0.0}));
    CHECK(std::abs(a.add(0.1, v3({0.1}))[0] - 0.05) < 1e-12);
    CHECK(std::abs(a.add(0.2, v3({0.2}))[0] - 0.1) < 1e-12);
    // t = 0.0 is now a full window old and drops out: (0.1 + 0.2 + 0.3) / 3.
    CHECK(std::abs(a.add(0.3, v3({0.3}))[0] - 0.2) < 1e-12 && a.size() == 3);
    // A gap longer than the window leaves only the new fix.
    CHECK(a.add(2.0, v3({0.31})) == v3({0.31}) && a.size() == 1);
}

TEST(average_starts_over_after_a_jump) {
    PositionAverage a(1.0);
    for (int i = 0; i < 5; ++i) a.add(i * 0.1, v3({1, 1}));
    CHECK(a.add(0.5, v3({2, 1})) == v3({2, 1}) && a.size() == 1);
    // A clock that went backwards (a new run) is a fresh start too.
    CHECK(a.add(0.0, v3({2, 2})) == v3({2, 2}) && a.size() == 1);
}

TEST(average_steadies_a_still_tag) {
    Rng rng(7);
    PositionAverage a(1.0);
    double raw = 0, avg = 0;
    for (int i = 0; i < 400; ++i) {
        Vec3 p = v3({1 + rng.gauss(0, 0.03), 2 + rng.gauss(0, 0.03)});
        Vec3 m = a.add(i * 0.1, p);
        if (i < 10) continue;  // the first window is still filling
        raw = std::max(raw, std::hypot(p[0] - 1, p[1] - 2));
        avg = std::max(avg, std::hypot(m[0] - 1, m[1] - 2));
    }
    CHECK_MSG(avg < raw / 2.5, std::format("worst raw {:.3f} m, averaged {:.3f} m", raw, avg));
}

// A range between boards 1 and 2 whose receive power is `nlos` dB above its
// first-path power (NaN: no diagnostics, as in an older file).
Range range_12(double m, double nlos) {
    Range r;
    r.init = 1;
    r.resp = 2;
    r.mm = static_cast<int>(std::lround(m * 1000));
    if (!std::isnan(nlos)) {
        const long long f = 1000;  // three equal first-path amplitudes
        r.diag = Diag{f, f, f, std::llround(3.0 * f * f * std::pow(10, nlos / 10) / 131072), 118};
    }
    return r;
}

TEST(pair_stats_drops_blocked_ranges) {
    Rng rng(3);
    std::vector<Range> rs;
    for (int i = 0; i < 20; ++i) rs.push_back(range_12(2.0 + rng.gauss(0, 0.01), 3));
    for (int i = 0; i < 6; ++i) rs.push_back(range_12(2.15, 13));  // blocked: long, and not a spike to the MAD
    auto st = pair_stats(rs).at({1, 2});
    CHECK(std::abs(range_12(0, 13).diag.nlos_db() - 13) < 0.1);
    CHECK_MSG(st.blocked == 6 && st.dropped >= 6 && std::abs(st.mean - 2.0) < 0.01,
              std::format("blocked {} dropped {} mean {:.3f}", st.blocked, st.dropped, st.mean));
}

TEST(pair_stats_keeps_a_mostly_blocked_pair_whole) {
    std::vector<Range> rs;
    for (int i = 0; i < 5; ++i) rs.push_back(range_12(2.0, 3));
    for (int i = 0; i < 15; ++i) rs.push_back(range_12(2.3, 13));
    auto st = pair_stats(rs).at({1, 2});
    CHECK(st.blocked == 0);  // judged as a link instead: its mean is off, its rx-fp shows it
    CHECK(st.nlos_db > NLOS_DROP_DB);
}

TEST(pair_stats_without_diagnostics_never_calls_a_range_blocked) {
    std::vector<Range> rs;
    for (int i = 0; i < 10; ++i) rs.push_back(range_12(2.0 + 0.001 * i, std::numeric_limits<double>::quiet_NaN()));
    auto st = pair_stats(rs).at({1, 2});
    CHECK(st.blocked == 0 && st.dropped == 0 && st.n == 10);
}

TEST(pair_stats_drops_spikes) {
    Rng rng(4);
    std::vector<Range> rs;
    for (int i = 0; i < 50; ++i) rs.push_back(range_12(3.0 + rng.gauss(0, 0.02), 3));
    rs.push_back(range_12(3.6, 3));
    rs.push_back(range_12(2.5, 3));
    auto st = pair_stats(rs).at({1, 2});
    CHECK(st.dropped == 2 && st.blocked == 0 && std::abs(st.mean - 3.0) < 0.01);
}

TEST(layout_leaves_out_a_blocked_link) {
    Rng rng(7);
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({5, 0})}, {3, v3({5, 4})},
                            {4, v3({0, 4})}, {5, v3({2, 2})}, {6, v3({3, 1})}};
    auto links = links_for(pts, nullptr, 0.01, &rng);
    auto clean = links;
    clean.erase(clean.begin() + 3);
    links[3].mean += 0.6;  // one multipath link
    LayoutOptions o;
    o.name = [](int a) { return std::format("b{}", a); };
    auto lay = solve_layout(links, nodes({1, 2, 4}), {}, o);
    auto ref = solve_layout(clean, nodes({1, 2, 4}), {}, o);  // as if that link had never been ranged
    double err = 0;
    for (auto& [k, p] : pts) err = std::max(err, dist(lay.pos[Node(k)], ref.pos[Node(k)]));
    std::string who = std::format("b{}-b{}", links[3].ba, links[3].bb);
    CHECK_MSG(lay.left_out.size() == 1 && lay.left_out[0].starts_with(who),
              std::format("left out: {}", join(lay.left_out, "; ")));
    CHECK_MSG(err < 1e-3, std::format("off the clean fit by {:.4f} m", err));
    CHECK(lay.residual.size() == links.size() - 1);
}

TEST(layout_keeps_every_link_without_outliers) {
    for (int seed = 1; seed <= 10; ++seed) {
        Rng rng(static_cast<uint64_t>(seed));
        std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({5, 0})}, {3, v3({5, 4})},
                                {4, v3({0, 4})}, {5, v3({2, 2})}, {6, v3({3, 1})}};
        auto lay = solve_layout(links_for(pts, nullptr, 0.01, &rng), nodes({1, 2, 4}), {});
        CHECK_MSG(lay.left_out.empty(), std::format("seed {}: {}", seed, join(lay.left_out, "; ")));
    }
}

TEST(layout_self_calibration_leaves_out_a_blocked_link) {
    // Delays and layout together (bench --self): a blocked link would otherwise
    // be split between two boards' delays.
    Rng rng(11);
    std::map<int, Vec3> pts{{1, v3({0, 0})}, {2, v3({4, 0})}, {3, v3({4, 3})}, {4, v3({0, 3})},
                            {5, v3({2, 1.5})}, {6, v3({1, 2.5})}, {7, v3({3, 0.5})}};
    std::map<int, double> b{{1, 0.10}, {2, 0.12}, {3, 0.09}, {4, 0.11}, {5, 0.10}, {6, 0.13}, {7, 0.08}};
    auto links = links_for(pts, &b, 0.005, &rng);
    auto clean = links;
    for (auto& ln : links)
        if (ln.ba == 3 && ln.bb == 6) ln.mean += 0.5;
    LayoutOptions o;
    o.estimate_delays = true;
    for (auto& [a, v] : b) o.prior[a] = {0.10, 0.05};
    auto lay = solve_layout(links, nodes({1, 2, 4}), {}, o);
    auto ref = solve_layout(clean, nodes({1, 2, 4}), {}, o);
    double worst_b = 0;
    for (auto& [a, v] : ref.b) worst_b = std::max(worst_b, std::abs(lay.b[a] - v));
    CHECK_MSG(lay.left_out.size() == 1 && lay.left_out[0].starts_with("0003-0006"), join(lay.left_out, "; "));
    CHECK_MSG(worst_b < 0.01, std::format("delays off the clean solve by up to {:.1f} cm", worst_b * 100));
}

// Boards flat on the floor, a tag carried at some height above (or below) them.
std::vector<Vec3> floor_boards() { return {v3({0, 0, 0}), v3({4, 0, 0}), v3({4, 3, 0}), v3({0, 3, 0})}; }
std::vector<double> ranges_to(const std::vector<Vec3>& boards, const Vec3& tag, double noise = 0, Rng* rng = nullptr) {
    std::vector<double> r;
    for (auto& b : boards) r.push_back(dist(b, tag) + (rng ? rng->gauss(0, noise) : 0.0));
    return r;
}

TEST(level_plane_needs_every_board_at_one_height) {
    CHECK(level_plane(floor_boards()));
    auto b = floor_boards();
    b[2][2] = 0.5;
    CHECK(!level_plane(b));
}

TEST(plane_fix_ignores_the_tag_height_above_or_below) {
    auto boards = floor_boards();
    for (double h : {0.0, 0.4, 1.2, 2.0, -0.8, -1.5}) {
        Vec3 tag = v3({1.3, 2.1, h});
        auto fx = fix_plane(boards, ranges_to(boards, tag));
        CHECK_MSG(fx && dist2(fx->pos[0], fx->pos[1], 1.3, 2.1) < 1e-6,
                  std::format("h {}: at {:.4f},{:.4f}", h, fx ? fx->pos[0] : NaN_d(), fx ? fx->pos[1] : NaN_d()));
        CHECK(fx && std::abs(fx->pos[2] - std::abs(h)) < 1e-4);  // the height, on the + side
    }
    // Three boards: an exact fit, still unbiased.
    std::vector<Vec3> three(boards.begin(), boards.begin() + 3);
    auto fx = fix_plane(three, ranges_to(three, v3({2.5, 1.0, 1.1})));
    CHECK(fx && dist2(fx->pos[0], fx->pos[1], 2.5, 1.0) < 1e-6);
}

TEST(held_height_shifts_xy_but_plane_fix_does_not) {
    // The bug: in 2D the tag was held at --tag-z (default 0), so a tag carried
    // 1.2 m up read every range as horizontal and slid off its real spot.
    auto boards = floor_boards();
    Vec3 tag = v3({1.0, 0.8, 1.2});
    auto held = fix_position(boards, ranges_to(boards, tag), 2, 0.0);
    auto plane = fix_plane(boards, ranges_to(boards, tag));
    CHECK(held && dist2(held->pos[0], held->pos[1], 1.0, 0.8) > 0.05);
    CHECK(plane && dist2(plane->pos[0], plane->pos[1], 1.0, 0.8) < 1e-6);
}

TEST(plane_fix_with_ranges_too_short_to_reach_the_plane) {
    // Noise can make the ranges fit no height at all: the plane itself, not NaN.
    auto boards = floor_boards();
    auto r = ranges_to(boards, v3({2, 1.5, 0}));
    for (auto& x : r) x -= 0.03;
    auto fx = fix_plane(boards, r);
    CHECK(fx && std::isfinite(fx->pos[0]) && std::abs(fx->pos[2]) < 1e-9 && dist2(fx->pos[0], fx->pos[1], 2, 1.5) < 0.05);
}

TEST(ekf_with_free_height_tracks_xy_of_a_raised_tag) {
    Rng rng(5);
    auto boards = floor_boards();
    for (double h : {1.1, -0.9}) {
        Vec3 tag = v3({1.5, 1.0, h});
        auto fx = fix_plane(boards, ranges_to(boards, tag, 0.03, &rng));
        Ekf k(std::vector<double>(fx->pos.begin(), fx->pos.end()), 2, 2.0, 0.10);
        k.free_height(0.0, fx->pos[2]);
        double worst = 0;
        for (int i = 0; i < 300; ++i) {
            tag[0] = 1.5 + 0.002 * i;  // pushed slowly along x
            k.predict(0.1);
            auto r = ranges_to(boards, tag, 0.03, &rng);
            for (size_t j = 0; j < boards.size(); ++j) k.update(boards[j], r[j]);
            Vec3 p = k.position(0.0);
            if (i > 30) worst = std::max(worst, dist2(p[0], p[1], tag[0], tag[1]));
        }
        CHECK_MSG(worst < 0.06, std::format("h {}: worst {:.3f} m", h, worst));
        CHECK_MSG(std::abs(k.position(0.0)[2] - std::abs(h)) < 0.15, std::format("height {:.2f}", k.position(0.0)[2]));
    }
}
