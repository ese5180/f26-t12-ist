// The full host flow against the simulated hub: identify, bench calibration,
// field calibration and tracking, in one, two and three dimensions (the hub
// with one, two and three anchors).
#include <deque>
#include <fstream>
#include <functional>
#include <memory>
#include <set>

#include "app.hpp"
#include "check.hpp"
#include "sim.hpp"

using namespace ist;
using check::Capture;
using check::contains;
using check::median;
using check::TempDir;
namespace fs = std::filesystem;

namespace {

const Parser PARSER;

struct Rig {
    std::shared_ptr<SimHub> hub;
    std::unique_ptr<Session> s;
};

Rig session(const fs::path& dir, int anchors, int tags, const std::string& cmd = "test", int seed = 1,
            bool raised = false) {
    Rig r;
    r.hub = std::make_shared<SimHub>(default_layout(std::nullopt, seed, anchors, tags, raised), seed + 1);
    r.s = std::make_unique<Session>(std::make_shared<SimLink>(r.hub), dir, cmd);
    return r;
}

Args args(const std::string& command, const std::function<void(Args&)>& set = {}) {
    Args a = PARSER.defaults(command);
    if (set) set(a);
    return a;
}

// A tape-measured distance for every pair of boards.
std::vector<std::string> tape(Session& s, SimHub& hub) {
    std::vector<std::string> out;
    std::vector<std::string> names;
    for (auto& b : s.roster) names.push_back(b.name);
    for (size_t i = 0; i < names.size(); ++i)
        for (size_t j = i + 1; j < names.size(); ++j) {
            double d = hub.truth(s.board(names[i]).addr, s.board(names[j]).addr);
            out.push_back(std::format("{}-{}={:.3f}", names[i], names[j], d));
        }
    return out;
}

std::optional<DelayResult> bench_with_tape(Session& s, SimHub& hub, const std::function<void(Args&)>& set = {}) {
    s.identify(3, true);
    auto t = tape(s, hub);
    return cmd_bench(s, args("bench", [&](Args& a) {
                         a.rounds = 60;
                         a.dist = t;
                         if (set) set(a);
                     }));
}

// A board's true position in the layout frame (the hub is the origin).
Vec3 truth(SimHub& hub, const SimBoard& b, std::optional<double> t = std::nullopt) {
    Vec3 p = b.where(t), o = hub.hub().pos;
    return {p[0] - o[0], p[1] - o[1], p[2] - o[2]};
}

double dist_dim(const Vec3& a, const Vec3& b, int dim) {
    double s = 0;
    for (int i = 0; i < dim; ++i) s += (a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(s);
}

// Rounded like track.csv.
double r3(double v) { return std::nearbyint(v * 1000) / 1000; }

std::vector<double> track_errors(Session& s, SimHub& hub, const std::vector<TrackRow>& rows, int dim,
                                 const std::string& cal = "on") {
    std::vector<double> errs;
    for (auto& r : rows) {
        if (r.cal != cal) continue;
        auto& tag = hub.board(s.board(r.tag).addr);
        Vec3 p = truth(hub, tag, r3(r.t));
        errs.push_back(dist_dim({r3(r.pos[0]), r3(r.pos[1]), r3(r.pos[2])}, p, dim));
    }
    return errs;
}

std::vector<fs::path> glob(const fs::path& dir, const std::string& file) {
    std::vector<fs::path> out;
    for (auto& e : fs::directory_iterator(dir))
        if (e.is_directory() && fs::exists(e.path() / file)) out.push_back(e.path() / file);
    return out;
}

std::vector<fs::path> dirs_ending(const fs::path& dir, const std::string& suffix) {
    std::vector<fs::path> out;
    for (auto& e : fs::directory_iterator(dir)) {
        auto n = e.path().filename().string();
        if (e.is_directory() && n.size() >= suffix.size() && n.compare(n.size() - suffix.size(), suffix.size(), suffix) == 0)
            out.push_back(e.path());
    }
    return out;
}

}  // namespace

// ---- identification ----

TEST(scan_identifies_and_reports_the_dimension) {
    TempDir tmp;
    Capture cap;
    for (auto [anchors, text] : std::vector<std::pair<int, std::string>>{{1, "1D"}, {2, "2D"}, {3, "2D"}, {5, "2D"}}) {
        auto r = session(tmp / std::to_string(anchors), anchors, 1);
        r.s->identify();
        CHECK(r.s->roster.size() == static_cast<size_t>(anchors + 2));
        auto o = cap.out();
        CHECK(contains(o, "tracking in " + text) && contains(o, "with the boards flat"));
        CHECK(contains(o, "in 3D with anchors at different heights") == (anchors >= 3));
        CHECK(pick_dim(*r.s, 0) == std::min(anchors, 3));
        CHECK((r.s->hub_mode() ==
               std::vector<std::string>{"idle", std::to_string(std::min(anchors, 3)), std::to_string(anchors), "1"}));
    }
}

TEST(hub_refuses_boards_it_has_not_identified) {
    TempDir tmp;
    auto r = session(tmp, 2, 1);
    auto& s = *r.s;
    // Before any scan the hub knows nobody.
    for (const char* mode : {"track", "bench", "field"})
        CHECK_THROWS(s.run(std::format("mode {} 5", mode), is_done('M', "idle")), Abort, "too few identified boards");
    auto& stranger = r.hub->boards[2];  // an anchor that stays silent
    r.hub->silent.insert(stranger.addr);
    s.identify(3, true);
    for (auto& b : s.roster) CHECK(b.addr != stranger.addr);
    int me = r.hub->hub().addr;
    for (auto& cmd : {std::format("pair {:04x} {:04x} 3", me, stranger.addr),
                      std::format("ring 2 {:04x},{:04x}", me, stranger.addr),
                      std::format("setcal {:04x} 16450 1", stranger.addr),
                      std::format("setpos {:04x} 1 2 3 1", stranger.addr)})
        CHECK_THROWS(s.run(cmd, is_done('D')), Abort, "not identified");
    // With one anchor left the system is one-dimensional.
    auto m = s.hub_mode();
    CHECK(m[0] == "idle" && m[1] == "1");
    r.hub->silent.clear();
    s.identify(3, true);
    m = s.hub_mode();
    CHECK(m[0] == "idle" && m[1] == "2");
}

TEST(identify_stops_a_mode_left_running) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    r.s->link->send("mode track");  // left running, e.g. by a crashed session
    CHECK(r.s->link->read_line(0));
    r.s->identify(3, true);
    CHECK(contains(cap.out(), "busy") && r.hub->mode == "idle");
}

// ---- bench calibration ----

static void bench_calibration_with_tape(int anchors, int tags) {
    TempDir tmp;
    auto r = session(tmp, anchors, tags);
    bench_with_tape(*r.s, *r.hub);
    // Every board's programmed delay is now within ~1.5 cm of range of the truth.
    for (auto& b : r.hub->boards) CHECK_MSG(std::abs((b.true_delay - b.delay) * M_PER_DTU) < 0.015, b.role);
    // And a fresh ring reads the true distances.
    std::vector<Board*> all;
    for (auto& b : r.s->roster) all.push_back(&b);
    auto st = pair_stats(run_ring(*r.s, all, 40));
    for (auto& [p, v] : st) CHECK(std::abs(v.mean - r.hub->truth(p.first, p.second)) < 0.02);
}

TEST(bench_calibration_with_tape_1_1) { bench_calibration_with_tape(1, 1); }
TEST(bench_calibration_with_tape_3_3) { bench_calibration_with_tape(3, 3); }

TEST(bench_calibration_from_positions_along_a_tape) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    std::vector<std::string> pos;
    for (auto& b : r.s->roster) pos.push_back(std::format("{}={:.3f}", b.name, r.hub->board(b.addr).pos[0]));
    auto res = cmd_bench(*r.s, args("bench", [&](Args& a) {
                             a.rounds = 60;
                             a.pos = pos;
                         }));
    CHECK(res && res->spare == 0);
    for (auto& b : r.hub->boards) CHECK_MSG(std::abs((b.true_delay - b.delay) * M_PER_DTU) < 0.015, b.role);
}

TEST(bench_without_tape_says_what_to_measure) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    CHECK_THROWS(cmd_bench(*r.s, args("bench")), Abort, "--pos hub=0");
    for (auto& b : r.hub->boards) CHECK(b.delay == ANT_DELAY_NOMINAL);
}

TEST(bench_self_calibration_attempts_and_warns) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    cmd_bench(*r.s, args("bench", [](Args& a) {
                  a.dry_run = true;
                  a.self_cal = true;
              }));
    auto e = cap.err();
    CHECK(contains(e, "links for") && contains(e, "prior"));
    for (auto& b : r.hub->boards) CHECK(b.delay == ANT_DELAY_NOMINAL);  // --dry-run stores nothing
}

TEST(bench_clear_goes_back_to_uncalibrated) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    bench_with_tape(*r.s, *r.hub);
    for (auto& b : r.s->roster) CHECK(b.cal_id);
    cmd_bench(*r.s, args("bench", [](Args& a) { a.clear = true; }));
    for (auto& b : r.hub->boards) CHECK(b.delay == ANT_DELAY_NOMINAL && b.cal_id == 0);
    CHECK(!calibrated(*r.s));
}

// ---- field calibration and tracking, per dimension ----

static void field_calibration_and_tracking(int anchors, int tags, int dim) {
    TempDir tmp;
    bool raised = dim == 3;  // anchors at different heights; otherwise all flat
    auto r = session(tmp, anchors, tags, "test", 1, raised);
    auto& s = *r.s;
    bench_with_tape(s, *r.hub);
    auto pos = cmd_field(s, args("field", [&](Args& a) {
                             a.rounds = 60;
                             if (raised) a.layout = "3d";
                         }));
    for (auto b : s.fixed()) {
        CHECK_MSG(dist(pos[b->name], truth(*r.hub, r.hub->board(b->addr))) < 0.06, b->name);
        CHECK(b->has_pos);  // stored on the board
    }
    auto lay = load_layout(s);
    CHECK(lay && lay->at("dim").as_int() == dim);
    auto rows = cmd_track(s, args("track", [](Args& a) {
                              a.seconds = 5;
                              a.push = true;
                          }));
    CHECK(rows.size() > static_cast<size_t>(40 * tags));
    auto errs = track_errors(s, *r.hub, rows, dim);
    CHECK_MSG(median(errs) < (dim < 3 ? 0.10 : 0.15), std::format("median {:.3f}", median(errs)));
    CHECK(!glob(tmp, "track.csv").empty() && !glob(tmp, "track_ranges.csv").empty());
    CHECK(r.hub->mode == "idle");
}

TEST(field_calibration_and_tracking_1d) { field_calibration_and_tracking(1, 1, 1); }
TEST(field_calibration_and_tracking_2d) { field_calibration_and_tracking(2, 2, 2); }
TEST(field_calibration_and_tracking_3_flat_anchors) { field_calibration_and_tracking(3, 2, 2); }
TEST(field_calibration_and_tracking_3d) { field_calibration_and_tracking(3, 2, 3); }
TEST(field_calibration_and_tracking_4_anchors) { field_calibration_and_tracking(4, 1, 3); }

TEST(one_dimension_ignores_a_tag_beside_the_line) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    auto& tag = r.hub->boards[2];
    tag.pos = {1.5, 0.9, 1.0};                                // 90 cm beside the hub-anchor line
    tag.motion = std::array<double, 5>{2.0, 0.9, 1.0, 0.0, 0.7};  // and moving parallel to it
    bench_with_tape(*r.s, *r.hub);
    auto pos = cmd_field(*r.s, args("field", [](Args& a) { a.rounds = 40; }));
    CHECK(std::abs(pos["anchor"][0] - 4.0) < 0.03);  // not stretched by the tag
    auto rows = cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 4; }));
    std::vector<double> errs;
    for (auto& row : rows) errs.push_back(std::abs(r3(row.pos[0]) - tag.where(r3(row.t))[0]));
    CHECK(median(errs) < 0.08);
    for (auto& row : rows) CHECK(row.pos[1] == 0 && row.pos[2] == 0);
}

// --tags-on-line: a tag standing on the hub-anchor line adds its two ranges to
// the 1D fit (the default leaves tags out, see the test above).
TEST(one_dimension_tags_on_line_adds_the_tags_ranges) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.hub->boards[2].pos = {1.2, 0.0, 1.0};  // on the line
    bench_with_tape(*r.s, *r.hub);
    auto plain = cmd_field(*r.s, args("field", [](Args& a) {
                               a.rounds = 40;
                               a.dry_run = true;
                           }));
    CHECK(contains(cap.out(), "over 1 links"));
    auto with = cmd_field(*r.s, args("field", [](Args& a) {
                              a.rounds = 40;
                              a.dry_run = true;
                              a.tags_on_line = true;
                          }));
    CHECK(contains(cap.out(), "over 3 links"));
    CHECK(std::abs(with["anchor"][0] - 4.0) < 0.03 && std::abs(plain["anchor"][0] - 4.0) < 0.03);
}

TEST(flat_layout_is_the_default_for_boards_in_one_plane) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 3, 1);  // all flat
    bench_with_tape(*r.s, *r.hub);
    cmd_field(*r.s, args("field", [](Args& a) {
                  a.rounds = 40;
                  a.layout = "3d";
                  a.dry_run = true;
              }));
    CHECK(contains(cap.err(), "in one plane"));  // 3d on flat boards: z is undetermined
    auto pos = cmd_field(*r.s, args("field", [](Args& a) { a.rounds = 40; }));
    CHECK(load_layout(*r.s)->at("dim").as_int() == 2);
    for (auto b : r.s->fixed()) CHECK(dist_dim(pos[b->name], r.hub->board(b->addr).pos, 2) < 0.05);
    auto rows = cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 3; }));
    CHECK(median(track_errors(*r.s, *r.hub, rows, 2)) < 0.10);
    auto r2 = session(tmp / "b", 2, 1);
    CHECK_THROWS(cmd_field(*r2.s, args("field", [](Args& a) { a.dim = 3; })), Abort, "--dim 3 needs 3 anchors");
}

TEST(field_order_picks_the_axes) {
    TempDir tmp;
    auto r = session(tmp, 2, 1);
    bench_with_tape(*r.s, *r.hub);
    auto pos = cmd_field(*r.s, args("field", [](Args& a) {
                             a.rounds = 40;
                             a.order = {"anchor2"};
                             a.dry_run = true;
                         }));
    CHECK(std::abs(pos["anchor2"][1]) < 1e-9 && std::abs(pos["anchor2"][0] - 5.0) < 0.05);
    CHECK(pos["anchor1"][1] > 0);
}

// The setup the field step is built for: hub and three anchors flat on the
// floor, the operator picks the x anchor and says on which side the y anchor is.
TEST(field_flat_with_chosen_x_and_y_anchors) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 3, 1);
    auto& hb = r.hub->boards;
    // hub at (0,0); anchors anywhere on the floor, none on an axis.
    hb[0].pos = {0.0, 0.0, 0.0};
    hb[1].pos = {1.0, 3.5, 0.0};   // anchor1
    hb[2].pos = {4.5, 0.6, 0.0};   // anchor2: the one picked for +x
    hb[3].pos = {3.0, -2.5, 0.0};  // anchor3
    hb[4].pos = {2.0, 1.0, 0.0};
    hb[4].motion.reset();
    bench_with_tape(*r.s, *r.hub);
    // Rotate the truth into the frame: anchor2 on +x.
    double th = std::atan2(0.6, 4.5);
    auto frame = [&](const Vec3& p) {
        return Vec3{p[0] * std::cos(th) + p[1] * std::sin(th), -p[0] * std::sin(th) + p[1] * std::cos(th), 0.0};
    };
    // anchor3 is to the right of the hub->anchor2 line: the -y side.
    auto pos = cmd_field(*r.s, args("field", [](Args& a) {
                             a.rounds = 60;
                             a.x_anchor = "anchor2";
                             a.y_anchor = "anchor3";
                             a.side = -1;
                         }));
    for (int i = 1; i <= 3; ++i) {
        auto name = std::format("anchor{}", i);
        CHECK_MSG(dist(pos[name], frame(hb[static_cast<size_t>(i)].pos)) < 0.05, name);
    }
    auto o = cap.out();
    CHECK(contains(o, "anchor2 on +x, anchor3 on the -y side, all flat"));
    CHECK(contains(o, "layout (m)"));  // every pair, measured against the layout
    auto lay = load_layout(*r.s);
    CHECK(lay->at("layout").as_string() == "flat" && lay->at("dim").as_int() == 2);
    CHECK(lay->at("x_anchor").as_string() == "anchor2" && lay->at("y_anchor").as_string() == "anchor3");
    // The tag check lands where the tag is.
    CHECK(contains(o, "tag stood at"));
    // Wrong side given: the mirror image, anchor1 and anchor3 swap sides.
    auto m = cmd_field(*r.s, args("field", [](Args& a) {
                           a.rounds = 30;
                           a.x_anchor = "anchor2";
                           a.y_anchor = "anchor3";
                           a.dry_run = true;
                       }));
    CHECK(m["anchor3"][1] > 0 && m["anchor1"][1] < 0);
    CHECK_THROWS(cmd_field(*r.s, args("field", [](Args& a) {
                     a.x_anchor = "anchor2";
                     a.y_anchor = "anchor2";
                 })),
                 Abort, "both the x axis and the y side");
}

// ---- tracking with and without calibration ----

TEST(tracking_mode_works_before_any_calibration) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    auto rows = cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 2; }));
    CHECK(rows.empty());  // no positions yet ...
    CHECK(contains(cap.err(), "only ranges are shown"));
    auto files = glob(tmp, "track_ranges.csv");
    CHECK(!files.empty());
    std::ifstream f(files[0]);
    int lines = 0;
    for (std::string l; std::getline(f, l);) ++lines;
    CHECK(lines > 30);  // ... but the tracking ran
    // A tape-measured anchor position is enough for positions.
    rows = cmd_track(*r.s, args("track", [](Args& a) {
                         a.seconds = 3;
                         a.anchor = {"anchor=4.0"};
                     }));
    auto errs = track_errors(*r.s, *r.hub, rows, 1);
    CHECK(!errs.empty() && median(errs) < 0.30);  // uncalibrated: decimetres
}

TEST(tracking_with_and_without_corrections) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    bench_with_tape(*r.s, *r.hub);
    cmd_field(*r.s, args("field", [](Args& a) { a.rounds = 60; }));
    CHECK(contains(cap.out(), "would differ by up to"));
    auto rows = cmd_track(*r.s, args("track", [](Args& a) {
                              a.seconds = 5;
                              a.cal = "both";
                          }));
    double on = median(track_errors(*r.s, *r.hub, rows, 2, "on"));
    double off = median(track_errors(*r.s, *r.hub, rows, 2, "off"));
    // Uncorrected ranges read long. In a flat layout the solved tag height takes up the part
    // all ranges share, so x and y suffer less than they would, but the corrections still win.
    CHECK_MSG(on < 0.10 && off > 2 * on, std::format("on {:.3f} off {:.3f}", on, off));
    CHECK(contains(cap.out(), "uncorrected"));
    rows = cmd_track(*r.s, args("track", [](Args& a) {
                         a.seconds = 3;
                         a.cal = "off";
                     }));
    for (auto& row : rows) CHECK(row.cal == "off");

    // "off" is what a system that was never bench-calibrated measures: the
    // same boards, field-calibrated and tracked with their nominal delays.
    auto r2 = session(tmp / "uncalibrated", 2, 1);
    cmd_field(*r2.s, args("field", [](Args& a) { a.rounds = 60; }));
    auto rows2 = cmd_track(*r2.s, args("track", [](Args& a) { a.seconds = 5; }));
    double never = median(track_errors(*r2.s, *r2.hub, rows2, 2, "on"));
    CHECK_MSG(std::abs(never - off) < 0.08, std::format("never {:.3f} off {:.3f}", never, off));
}

TEST(correction_is_the_stored_delay_against_nominal) {
    std::map<int, int> delays{{1, ANT_DELAY_NOMINAL + 10}, {2, ANT_DELAY_NOMINAL - 4}};
    CHECK(std::abs(correction_m(delays, 1, 2) - 6 * M_PER_DTU) < 1e-12);
    CHECK(correction_m(delays, 3, 4) == 0.0);  // unknown boards: nominal
}

TEST(field_again_is_asked_for_after_a_new_bench_calibration) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    cmd_field(*r.s, args("field", [](Args& a) { a.rounds = 30; }));
    bench_with_tape(*r.s, *r.hub);
    CHECK(contains(cap.out(), "run `field` again"));
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    CHECK(contains(cap.err(), "delays changed since the field calibration"));
}

TEST(field_clear_removes_positions) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    cmd_field(*r.s, args("field", [](Args& a) { a.rounds = 30; }));
    CHECK(r.hub->boards[1].stored.has_value());
    cmd_field(*r.s, args("field", [](Args& a) { a.clear = true; }));
    CHECK(!r.hub->boards[1].stored && !load_layout(*r.s));
}

TEST(tracking_selected_tags_only) {
    TempDir tmp;
    auto r = session(tmp, 2, 2);
    bench_with_tape(*r.s, *r.hub);
    cmd_field(*r.s, args("field", [](Args& a) { a.rounds = 40; }));
    auto rows = cmd_track(*r.s, args("track", [](Args& a) {
                              a.seconds = 2;
                              a.tags = {"tag2"};
                          }));
    CHECK(!rows.empty());
    for (auto& row : rows) CHECK(row.tag == "tag2");
}

// ---- modes, raw commands and the console ----

TEST(mode_switching_ends_the_running_mode) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    auto& s = *r.s;
    s.identify(3, true);
    s.link->send("mode track");
    std::vector<std::string> first;
    for (int i = 0; i < 6; ++i) first.push_back(s.link->read_line(0).value_or(""));
    CHECK(starts_with(first[0], "@M track 1 1 1") && r.hub->mode == "track");
    s.link->send("mode");          // a query does not disturb it
    s.link->send("scan");          // anything else is refused
    s.link->send("mode bench 3");  // a new mode replaces it
    std::vector<std::pair<char, std::string>> kinds;
    while (auto line = s.link->read_line(0)) {
        auto m = parse_line(*line);
        if (!m) continue;
        if (auto sm = std::get_if<Simple>(&*m); sm && std::string("METD").find(sm->kind) != std::string::npos)
            kinds.emplace_back(sm->kind, sm->fields.empty() ? "" : sm->fields[0]);
    }
    auto idx = [&](char k, const std::string& f) {
        return std::find(kinds.begin(), kinds.end(), std::make_pair(k, f)) - kinds.begin();
    };
    auto has = [&](char k, const std::string& f) { return idx(k, f) < static_cast<long>(kinds.size()); };
    CHECK(has('M', "track") && has('E', "busy"));
    CHECK(idx('M', "idle") < idx('M', "bench"));
    CHECK(kinds.size() >= 2 && kinds[kinds.size() - 2] == std::make_pair('D', std::string("ring")) &&
          kinds.back() == std::make_pair('M', std::string("idle")));
    CHECK(r.hub->mode == "idle");
}

TEST(stream_shows_a_raw_hub_command) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    r.s->identify(3, true);
    cap.read();
    int n = stream(*r.s, std::string("mode field 2"));
    auto o = cap.out();
    CHECK(n > 10 && contains(o, "@M field 2 2 1") && contains(o, "@D field") && contains(o, "@M idle"));
    CHECK(stream(*r.s, std::string("mode")) == 1);
    stream(*r.s, std::string("pair 1 2 3"));
    CHECK(contains(cap.out(), "@E"));
}

TEST(verbose_echoes_every_line) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->set_verbose(true);
    r.s->identify(3, true);
    auto o = cap.out();
    CHECK(contains(o, "hub > scan 3") && contains(o, "hub @N") && contains(o, "hub @D scan 3"));
}

TEST(console_runs_commands_on_one_connection) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1, "console");
    std::deque<std::string> typed{"help",
                                  "scan",
                                  "mode",
                                  "bench --rounds 20 --pos hub=0 --pos anchor=4 --pos tag=1.2",
                                  "field --rounds 20",
                                  "track --seconds 1 --cal both",
                                  "track --bogus",
                                  "mode field 2",
                                  "nonsense",
                                  "idle",
                                  "quit"};
    cmd_console(*r.s, args("console"), PARSER, [&](const std::string&) -> std::optional<std::string> {
        if (typed.empty()) return std::nullopt;
        auto l = typed.front();
        typed.pop_front();
        return l;
    });
    auto [o, e] = cap.read();
    CHECK(contains(o, "tracking in 1D") && contains(o, "@M idle 1 1 1"));
    CHECK(contains(o, "bench calibration mode") && contains(o, "field calibration (flat layout, tracking in 1D"));
    CHECK(contains(o, "uncorrected") && contains(o, "@D field"));
    CHECK(contains(o, "unknown command") && contains(o, "hub mode: idle"));
    CHECK(contains(e, "unrecognized arguments: --bogus"));
    CHECK(dirs_ending(tmp, "-track").size() == 1 && !dirs_ending(tmp, "-bench").empty());
}

static int cli(const std::vector<std::string>& argv) {
    Capture cap;
    return run_main(argv);
}

TEST(cli_all_sim) {
    for (const char* spec : {"3", "1,1", "2,1", "3,1"}) {
        TempDir tmp;
        CHECK_MSG(cli({"--sim", spec, "--fast", "--out", tmp.path().string(), "all", "--rounds", "20", "--seconds", "2"}) == 0,
                  spec);
    }
    TempDir tmp;
    CHECK(cli({"--sim", "3,1,3d", "--fast", "--out", tmp.path().string(), "all", "--layout", "3d", "--rounds", "20",
               "--seconds", "2"}) == 0);
}

TEST(cli_old_command_names_and_errors) {
    TempDir tmp;
    std::vector<std::string> base{"--sim", "2,1", "--fast", "--out", tmp.path().string()};
    auto with = [&](std::vector<std::string> more) {
        auto v = base;
        v.insert(v.end(), more.begin(), more.end());
        return v;
    };
    CHECK(cli(with({"delay", "--rounds", "10", "--dry-run", "--self"})) == 0);
    CHECK(cli(with({"bench", "--rounds", "10"})) == 1);  // no tape
    CHECK(cli(with({"layout", "--rounds", "10", "--dry-run"})) == 0);
    CHECK(cli(with({"status"})) == 0);
    CHECK(cli(with({"field", "--dim", "3"})) == 1);
    CHECK(cli({"--sim", "2", "--out", tmp.path().string(), "scan"}) == 2);
    CHECK(cli(with({"track", "--cal", "maybe"})) == 2);
    CHECK(cli({"--help"}) == 0);
}

TEST(ble_flag_does_not_swallow_command) {
    struct Case {
        std::vector<std::string> argv;
        std::optional<std::string> ble;
        std::string command;
    };
    for (auto& c : std::vector<Case>{{{"--ble", "console"}, "", "console"},  // bare --ble before a command
                                     {{"--ble", "track", "--seconds", "30"}, "", "track"},
                                     {{"--ble", "myhub", "scan"}, "myhub", "scan"},  // --ble NAME still works
                                     {{"--port", "COM3", "scan"}, std::nullopt, "scan"}}) {
        auto a = PARSER.parse(split_ble(c.argv));
        CHECK(a.ble == c.ble && a.command == c.command);
    }
    auto a = PARSER.parse(split_ble({"--ble", "track", "--seconds", "30"}));
    CHECK(a.seconds == 30);
}

TEST(parser_options_and_defaults) {
    auto a = PARSER.parse({"field", "--side", "-1", "--order", "anchor2", "anchor1", "--z", "hub=2.5", "--dry-run"});
    CHECK(a.side == -1 && (a.order == std::vector<std::string>{"anchor2", "anchor1"}) && a.dry_run && a.rounds == 50);
    CHECK(PARSER.defaults("scan").rounds == 3 && PARSER.defaults("all").seconds == 10);
    CHECK_THROWS(PARSER.parse({"field", "--dim", "4"}), UsageError, "invalid choice");
    CHECK_THROWS(PARSER.parse({"bogus"}), UsageError, "invalid choice");
    CHECK_THROWS(PARSER.parse({"--sim", "1,1", "--port", "COM3", "scan"}), UsageError, "only one of");
    CHECK(shell_split("log --cmd \"mode track\" 'a b'") == (std::vector<std::string>{"log", "--cmd", "mode track", "a b"}));
}

// ---- heartbeat: a Memfault heartbeat from the hub to nRF Cloud ----

namespace {

// Records what would be POSTed.
struct Posts {
    std::vector<std::pair<std::string, std::string>> sent;  // uri, chunk
    bool fail = false;
    Uploader uploader() {
        return [this](const MdsInfo& m, const std::string& c) {
            if (fail) return UploadResult{false, 401, "HTTP 401 unauthorized"};
            sent.emplace_back(m.uri, c);
            return UploadResult{true, 202, ""};
        };
    }
};

// A link like USB: commands, but no Memfault diagnostics.
class NoDiagLink : public SimLink {
public:
    using SimLink::SimLink;
    std::optional<MdsInfo> diagnostics() override { return std::nullopt; }
};

}  // namespace

TEST(heartbeat_is_captured_collected_and_uploaded) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1, "heartbeat");
    Posts posts;
    r.s->uploader = posts.uploader();
    auto res = cmd_heartbeat(*r.s, args("heartbeat"));
    const std::string& id = r.hub->hub().hwid;
    CHECK(res.captured && res.chunks == 2 && res.uploaded == 2 && res.lost == 0 && res.device_id == id);
    CHECK(posts.sent.size() == 2);
    CHECK(posts.sent[0].first == "https://chunks.memfault.com/api/v0/chunks/" + id);
    CHECK(posts.sent[0].second == "simulated heartbeat chunk 0");  // without the chunk-number byte
    CHECK(fs::exists(r.s->run_dir / "chunks" / "chunk-001.bin"));
    CHECK(fs::exists(r.s->run_dir / "chunks" / "mds.json"));
    CHECK(contains(cap.out(), "uploaded 2 chunk(s)"));
    // Nothing left on the hub: a second heartbeat sends only its own chunks.
    CHECK(cmd_heartbeat(*r.s, args("heartbeat")).chunks == 2);
}

TEST(heartbeat_dry_run_keeps_the_chunks) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1, "heartbeat");
    Posts posts;
    r.s->uploader = posts.uploader();
    auto res = cmd_heartbeat(*r.s, args("heartbeat", [](Args& a) { a.dry_run = true; }));
    CHECK(res.chunks == 2 && res.uploaded == 0 && posts.sent.empty());
    CHECK(contains(cap.out(), "not uploaded"));
}

TEST(heartbeat_reports_a_failed_upload) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1, "heartbeat");
    Posts posts;
    posts.fail = true;
    r.s->uploader = posts.uploader();
    CHECK_THROWS(cmd_heartbeat(*r.s, args("heartbeat")), Abort, "401");
    CHECK(fs::exists(r.s->run_dir / "chunks" / "chunk-000.bin"));
}

TEST(heartbeat_on_the_simulator_sends_nothing) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1, "heartbeat");
    auto res = cmd_heartbeat(*r.s, args("heartbeat"));
    CHECK(res.uploaded == 2 && contains(cap.out(), "nothing sent"));
}

TEST(heartbeat_while_tracking) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1, "heartbeat");
    r.s->identify(3, true);
    r.s->link->send("mode track");
    CHECK(r.s->link->read_line(0));
    Posts posts;
    r.s->uploader = posts.uploader();
    CHECK(cmd_heartbeat(*r.s, args("heartbeat")).uploaded == 2);
    CHECK(r.hub->mode == "track");  // the mode keeps running
    r.s->stop_hub();
}

TEST(heartbeat_without_diagnostics_or_fleet) {
    TempDir tmp;
    Capture cap;
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, 1, 1, 1), 2);
    {
        Session s(std::make_shared<NoDiagLink>(hub), tmp, "heartbeat");
        auto res = cmd_heartbeat(s, args("heartbeat"));
        CHECK(res.captured && res.chunks == 0 && hub->heartbeats == 1);
        CHECK(contains(cap.out(), "Bluetooth"));
    }
    hub->fleet = false;
    Session s(std::make_shared<SimLink>(hub), tmp, "heartbeat");
    CHECK_THROWS(cmd_heartbeat(s, args("heartbeat")), Abort, "without the fleet layer");
}

TEST(motion_gating_is_applied_each_time_the_tag_shows_up) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    int tag = r.s->tags()[0]->addr;
    CHECK(r.s->hub_gating.count(tag) && !r.s->hub_gating.at(tag));  // the scan reported it
    cmd_devices(r.s->devices, r.s->roster, PARSER.parse({"devices", "--gating", "tag=on"}));
    // Count the hub's "gating 1" reports; after the first, the tag "reboots"
    // (comes back with gating off), so the host has to send it again.
    int on_reports = 0;
    r.s->on_message = [&](const Message& m) {
        auto x = as_simple(m, 'X');
        if (!x || x->fields.size() < 3 || x->fields[1] != "gating" || x->fields[2] != "1") return;
        if (++on_reports == 1) r.hub->board(tag).gated = false;
    };
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 4; }));
    CHECK(on_reports >= 2);
    CHECK(contains(cap.out(), "motion gating on (polls once a second while still)"));
    CHECK(!r.hub->board(tag).gated);  // the session ended: the tag turned it off
    CHECK(!r.s->hub_gating.at(tag));   // ... and the host knows (@T)
    // Wanted off again: the next track leaves the tag ungated.
    cmd_devices(r.s->devices, r.s->roster, PARSER.parse({"devices", "--gating", "tag=off"}));
    on_reports = 0;
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 2; }));
    CHECK(on_reports == 0);
}

TEST(motion_gating_skips_a_tag_without_motion_detection) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    for (auto& b : r.hub->boards) b.sensor = false;  // no accelerometer, or older firmware
    r.s->identify(3, true);
    int tag = r.s->tags()[0]->addr;
    CHECK(!r.s->hub_gating.count(tag));
    cmd_devices(r.s->devices, r.s->roster, PARSER.parse({"devices", "--gating", "tag=on"}));
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 2; }));
    std::string err = cap.err();
    CHECK(contains(err, "reports no motion detection for it"));
    CHECK(!r.hub->board(tag).gated);
}

TEST(session_follows_the_hubs_motion_reports) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    Session& s = *r.s;
    auto feed = [&](const char* line) { s.note_motion(*parse_line(line)); };
    feed("@X 0042 moving 1");
    feed("@X 0042 gating 1");
    feed("@X 0043 gating 1");
    CHECK(s.hub_moving.at(0x42) && s.hub_gating.at(0x42) && s.hub_gating.at(0x43));
    feed("@M track 2 1 1");  // tracking starts: gating stays
    CHECK(s.hub_gating.at(0x42));
    feed("@T 40");  // the session ended: every tag turned gating off
    CHECK(!s.hub_gating.at(0x42) && !s.hub_gating.at(0x43));
    feed("@X 0042 gating 1");
    feed("@M bench 2 1 1");  // MOT-08: the hub broadcast "gating off"
    CHECK(!s.hub_gating.at(0x42));
    CHECK(s.hub_moving.at(0x42));  // detection keeps running
    feed("@X 0043 missing");  // no accelerometer after all
    CHECK(!s.hub_gating.count(0x43) && !s.hub_moving.count(0x43));
}

TEST(session_follows_the_hubs_anchor_low_power_reports) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    Session& s = *r.s;
    auto feed = [&](const char* line) { s.note_motion(*parse_line(line)); };
    feed("@Y lp 1 5000");  // a hub without the tag switch
    CHECK(s.hub_lp && s.hub_lp->anchors && s.hub_lp->sync_ms == 5000 && !s.hub_lp->has_tags);
    feed("@Y lp 0 3000 0");
    CHECK(!s.hub_lp->anchors && s.hub_lp->sync_ms == 3000 && s.hub_lp->has_tags && !s.hub_lp->tags);
    feed("@Y 0050 sleep 1");
    CHECK(s.tag_lp.at(0x50));
    feed("@Y 0042 sync 1");
    feed("@Y 0042 stat 50 48 -12 0 1");
    CHECK(s.anchor_lp.at(0x42).synced && s.anchor_lp.at(0x42).windows == 50);
    CHECK(s.anchor_lp.at(0x42).drift_us == -12 && s.anchor_lp.at(0x42).lease_exp == 1);
    feed("@Y 0042 sync 0");
    CHECK(!s.anchor_lp.at(0x42).synced && s.anchor_lp.at(0x42).stats);
}

TEST(anchor_low_power_while_tracking) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    r.s->identify(3, true);
    int ranges = 0;
    std::vector<std::string> syncs;
    r.s->on_message = [&](const Message& m) {
        if (std::get_if<Range>(&m)) ++ranges;
        if (auto y = as_simple(m, 'Y'); y && y->fields.size() >= 3 && y->fields[1] == "sync")
            syncs.push_back(y->fields[0] + "=" + y->fields[2]);
    };
    cmd_track(*r.s, args("track", [](Args& a) {
        a.seconds = 3;
        a.anchor_lp = "on";
        a.anchor_sync_ms = 1000;
    }));
    CHECK(r.hub->lp_on && r.hub->lp_sync_ms == 1000);
    CHECK(syncs.size() == 4);  // two anchors on, then off at the end
    CHECK(ranges > 0);
    for (auto a : r.s->anchors()) {
        auto& st = r.s->anchor_lp.at(a->addr);
        CHECK(!st.synced && st.stats && st.windows > 0);
    }
    std::string out = cap.out();
    CHECK(contains(out, "low power, receiving only in the hub's windows"));
    CHECK(contains(out, "re-sync every 1 s"));
    // Off: the anchors keep receiving all the time and the hub reports none.
    syncs.clear();
    cmd_track(*r.s, args("track", [](Args& a) {
        a.seconds = 1;
        a.anchor_lp = "off";
    }));
    CHECK(!r.hub->lp_on && r.hub->lp_sync_ms == 1000 && syncs.empty());
    CHECK(contains(cap.out(), "anchor low power off"));
}

TEST(anchor_low_power_with_old_anchor_firmware) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    for (auto& b : r.hub->boards) b.lp = false;
    r.s->identify(3, true);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    int a = r.s->anchors()[0]->addr;
    CHECK(r.s->anchor_lp.count(a) && !r.s->anchor_lp.at(a).synced && !r.s->anchor_lp.at(a).stats);
    CHECK(contains(cap.out(), "receiving all the time"));
}

TEST(lowpower_command_sets_anchors_and_tags) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    auto h = cmd_lowpower(*r.s, args("lowpower", [](Args& a) {
        a.anchor_lp = "off";
        a.tag_lp = "off";
    }));
    CHECK(h && !h->anchors && !h->tags && h->has_tags);
    CHECK(!r.hub->lp_on && !r.hub->lp_tags);
    CHECK(contains(cap.out(), "anchor low power off; tag low power off"));
    h = cmd_lowpower(*r.s, args("lowpower", [](Args& a) {
        a.anchor_lp = "on";
        a.anchor_sync_ms = 2000;
    }));
    CHECK(h && h->anchors && h->sync_ms == 2000 && !h->tags);
    h = cmd_lowpower(*r.s, args("lowpower"));  // just the query
    CHECK(h && h->anchors && !h->tags && r.hub->lp_sync_ms == 2000);
}

TEST(low_power_switched_while_tracking) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    int tag = r.s->tags()[0]->addr;
    std::vector<std::string> sync, sleep;
    int cycles = 0;
    r.s->on_message = [&](const Message& m) {
        if (auto y = as_simple(m, 'Y'); y && y->fields.size() >= 3) {
            if (y->fields[1] == "sync") sync.push_back(y->fields[2]);
            if (y->fields[1] == "sleep") sleep.push_back(y->fields[2]);
        }
        // Like the GUI's buttons, a while after tracking started.
        if (as_simple(m, 'K') && ++cycles == 5) {
            r.s->lp_want.anchors = 0;
            r.s->lp_want.tags = 0;
        }
    };
    cmd_track(*r.s, args("track", [](Args& a) {
        a.seconds = 12;
        a.anchor_sync_ms = 1000;
    }));
    CHECK(!r.hub->lp_on && !r.hub->lp_tags);
    CHECK(r.s->lp_want.anchors == -1 && r.s->lp_want.tags == -1);  // applied, so forgotten
    CHECK(sync.size() == 2 && sync[0] == "1" && sync[1] == "0");  // left at a re-sync
    CHECK(sleep.size() == 2 && sleep[0] == "1" && sleep[1] == "0");
    CHECK(!r.s->tag_lp.at(tag));
    std::string out = cap.out();
    CHECK(contains(out, "radio idle between polls (low power off)"));
    CHECK(contains(out, "anchor low power off; tag low power off"));
}

TEST(console_printouts_use_the_users_device_names) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    r.s->identify(3, true);
    r.s->devices.set_label(r.s->board("anchor1").hwid, "Door");
    r.s->devices.set_label(r.s->board("tag").hwid, "Wand");
    CHECK(r.s->name(r.s->board("anchor1").addr) == "Door" && r.s->key(r.s->board("anchor1").addr) == "anchor1");
    bench_with_tape(*r.s, *r.hub);
    auto o = cap.out();
    CHECK(contains(o, "hub-Door") && contains(o, "  Door: stored"));
    auto pos = cmd_field(*r.s, args("field", [](Args& a) {
                             a.rounds = 30;
                             a.x_anchor = "Door";  // labels work as names on the command line too
                         }));
    o = cap.out();
    CHECK(contains(o, "Door on +x, anchor2 on the +y side") && contains(o, "Wand stood at"));
    CHECK(contains(o, "(hub, Door, anchor2)"));
    CHECK(pos.count("anchor1"));  // the saved layout keeps the roster names
    CHECK(load_layout(*r.s)->at("boards").contains("anchor1"));
}

// ---- target placement: guidance in the track loop, record mode, capture ----

namespace {

// A simulated link that remembers every guide line it is sent, and when
// (the hub's time).
struct SentLink : SimLink {
    using SimLink::SimLink;
    std::vector<std::pair<double, std::string>> guides;

protected:
    void do_send(const std::string& cmd) override {
        if (cmd.starts_with("guide ")) guides.emplace_back(hub->t, cmd);
        SimLink::do_send(cmd);
    }
};

// Two anchors and `tags` still tags, with exact antenna delays and no range
// failures, so the tracked position is the true one to a couple of centimetres.
struct Guided {
    std::shared_ptr<SimHub> hub;
    std::shared_ptr<SentLink> link;
    std::unique_ptr<Session> s;
    int tag = 0;
    std::string hwid;
    std::vector<std::string> anchors;  // --anchor name=x,y at the true positions

    Vec3 where() const { return truth(*hub, hub->board(tag)); }
    void aim(double x, double y, double tol = 0.05, const std::string& scene = "act1") const {
        Target t;
        t.hwid = hwid;
        t.name = "tag";
        t.x = x;
        t.y = y;
        t.tolerance = tol;
        s->scenes.set_target(scene, t);
        s->scenes.select(scene);
    }
    void run(double seconds) const {
        cmd_track(*s, args("track", [&](Args& a) {
                      a.seconds = seconds;
                      a.anchor = anchors;
                  }));
    }
};

Guided guided(const fs::path& dir, int tags = 1) {
    Guided g;
    g.hub = std::make_shared<SimHub>(default_layout(std::nullopt, 1, 2, tags, false), 2);
    g.hub->fail_rate = 0;
    g.hub->outlier_rate = 0;
    for (auto& b : g.hub->boards) {
        b.motion.reset();
        b.true_delay = b.delay;
    }
    g.link = std::make_shared<SentLink>(g.hub);
    g.s = std::make_unique<Session>(g.link, dir, "test");
    g.s->identify(3, true);
    g.tag = g.s->tags()[0]->addr;
    g.hwid = g.s->tags()[0]->hwid;
    for (auto a : g.s->anchors()) {
        Vec3 p = truth(*g.hub, g.hub->board(a->addr));
        g.anchors.push_back(std::format("{}={:.3f},{:.3f}", a->name, p[0], p[1]));
    }
    return g;
}

// Calls `f(cycle)` as each of the tag's cycles is reported, before the host
// has handled it (so guide_of still shows what the previous cycle sent).
void each_cycle(Guided& g, const std::function<void(int)>& f) {
    int tag = g.tag;
    g.s->on_message = [tag, f](const Message& m) {
        auto k = as_simple(m, 'K');
        if (k && k->fields.size() >= 2 && to_int(k->fields[1], 16) == tag) f(to_int(k->fields[0]));
    };
}

void write_text(const fs::path& p, const std::string& text) { std::ofstream(p, std::ios::binary) << text; }

bool near_eq(double a, double b, double tol = 1e-6) { return std::abs(a - b) < tol; }

int x_level(int byte) { return (byte >> 2) & 3; }  // led1_green: push upstage (+x)

}  // namespace

TEST(track_sends_guidance_for_a_tag_with_a_target) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Vec3 p = g.where();
    g.aim(p[0] + 1.5, p[1]);  // 1.5 m upstage of the tag
    std::vector<int> bytes;   // what the tag was last told, each cycle
    each_cycle(g, [&](int c) {
        if (c < 30) g.hub->board(g.tag).pos[0] += 0.05;  // walked there over three seconds
        if (auto b = g.hub->guide_of(g.tag)) bytes.push_back(*b);
    });
    g.run(6);
    CHECK(bytes.size() > 40);
    // The error is target minus fix: upstage, so led1_green and never led0_red.
    CHECK(x_level(bytes.front()) == 1 && (bytes.front() & 0x03) == 0);
    // Slow when far, then medium, then fast as the tag closes in, then dark.
    auto first = [&](auto pred) {
        for (size_t i = 0; i < bytes.size(); ++i)
            if (pred(bytes[i])) return static_cast<int>(i);
        return 1 << 20;
    };
    int slow = first([](int b) { return x_level(b) == 1 && !(b & 3); });
    int medium = first([](int b) { return x_level(b) == 2 && !(b & 3); });
    int fast = first([](int b) { return x_level(b) == 3 && !(b & 3); });
    int dark = first([](int b) { return b == 0x00; });
    CHECK_MSG(slow < medium && medium < fast && fast < dark, std::format("{} {} {} {}", slow, medium, fast, dark));
    CHECK(bytes.back() == 0x00);
    CHECK(first([](int b) { return b == 0xFF || b == 0xFE; }) == 1 << 20);
}

TEST(track_sends_lost_byte_when_the_fix_is_untrusted) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Vec3 p = g.where();
    g.aim(p[0] + 2, p[1]);
    std::map<int, int> at;  // the byte the tag had been given by the start of cycle c
    each_cycle(g, [&](int c) {
        if (c == 20) g.hub->fail_rate = 1.0;  // every range lost: the filter still guesses a position
        if (c == 40) g.hub->fail_rate = 0.0;
        if (auto b = g.hub->guide_of(g.tag)) at[c] = *b;
    });
    g.run(6);
    for (int c = 5; c <= 18; ++c) CHECK_MSG(at.at(c) != 0xFF, std::to_string(c));
    for (int c = 24; c <= 39; ++c) CHECK_MSG(at.at(c) == 0xFF, std::to_string(c));
    for (int c = 45; c <= 58; ++c) CHECK_MSG(at.at(c) != 0xFF, std::to_string(c));
    // The test of trust itself: no accepted range, or older than SRS-03 allows.
    CHECK(!fix_trusted(TagFix{{}, 1.0, 0}, 1.0, 0.5));
    CHECK(fix_trusted(TagFix{{}, 1.0, 2}, 1.4, 0.5));
    CHECK(!fix_trusted(TagFix{{}, 1.0, 2}, 1.6, 0.5));
    // The window is longer for a still, gated tag (its polling period plus 0.5 s).
    CHECK(near_eq(g.s->fix_stale_after(g.tag), 0.5));
    g.s->hub_gating[g.tag] = true;
    g.s->hub_moving[g.tag] = false;
    CHECK(near_eq(g.s->fix_stale_after(g.tag), 1.5));
    g.s->hub_moving[g.tag] = true;
    CHECK(near_eq(g.s->fix_stale_after(g.tag), 0.5));

    // Losing the fix also loses the hysteresis: a tag that was dark on its mark
    // and comes back 1.24 tolerances off must be told so, not left dark by the
    // band it was in before the gap.
    auto h = guided(tmp / "gap");
    h.hub->noise = 0;
    Vec3 q = h.where();
    h.aim(q[0], q[1]);
    std::map<int, int> seen;
    each_cycle(h, [&](int c) {
        if (c == 20) h.hub->fail_rate = 1.0;
        if (c == 25) h.hub->board(h.tag).pos[0] -= 0.062;  // nudged while nobody could see it
        if (c == 40) h.hub->fail_rate = 0.0;
        if (auto b = h.hub->guide_of(h.tag)) seen[c] = *b;
    });
    cmd_track(*h.s, args("track", [&](Args& a) {
                  a.seconds = 6;
                  a.anchor = h.anchors;
                  a.no_ekf = true;  // the fix itself, with none while the ranges are lost
              }));
    for (int c = 8; c <= 18; ++c) CHECK_MSG(seen.at(c) == 0x00, std::to_string(c));
    for (int c = 24; c <= 39; ++c) CHECK_MSG(seen.at(c) == 0xFF, std::to_string(c));
    CHECK(seen.at(44) == 0x0C);  // upstage, fast
}

TEST(track_snap_off_sends_zero_twice_then_stops) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Vec3 p = g.where();
    g.aim(p[0] + 3, p[1] + 2);  // far, so a zero is never the byte of a tag on its mark
    size_t cleared = 0, back = 0, deselected = 0;
    each_cycle(g, [&](int c) {
        if (c == 20) {
            cleared = g.link->guides.size();
            g.s->scenes.clear_target("act1", g.hwid);
        }
        if (c == 35) {
            back = g.link->guides.size();
            g.aim(p[0] + 3, p[1] + 2);
        }
        if (c == 50) {
            deselected = g.link->guides.size();
            g.s->scenes.select("");
        }
    });
    g.run(8);
    auto& sent = g.link->guides;
    auto zero = [&](size_t i) { return sent[i].second.ends_with(" 00"); };
    CHECK(cleared > 0 && back == cleared + 2 && deselected > back);
    CHECK(zero(cleared) && zero(cleared + 1));  // exactly two, then silence until a target is back
    for (size_t i = back; i < deselected; ++i) CHECK(!zero(i));
    CHECK(sent.size() == deselected + 2);  // deselected: two zeros, and nothing after
    CHECK(zero(deselected) && zero(deselected + 1));
}

TEST(track_keepalive_at_least_every_second) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Vec3 p = g.where();
    g.aim(p[0] + 3, p[1] + 2);  // held still, far off the mark: the byte never changes
    g.run(5);
    auto& sent = g.link->guides;
    CHECK(sent.size() >= 4);   // at least one a second ...
    CHECK(sent.size() <= 12);  // ... but not one a cycle
    for (size_t i = 1; i < sent.size(); ++i)
        CHECK_MSG(sent[i].first - sent[i - 1].first <= 1.05, std::format("{} -> {}", sent[i - 1].first, sent[i].first));
}

TEST(track_turns_gating_off_for_an_off_mark_tag) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    cmd_devices(g.s->devices, g.s->roster, PARSER.parse({"devices", "--gating", "tag=on"}));
    g.hub->board(g.tag).gated = true;  // it comes up gated, as devices.json asks
    Vec3 p = g.where();
    g.aim(p[0] + 2, p[1]);
    std::map<int, bool> gated;
    each_cycle(g, [&](int c) {
        gated[c] = g.hub->board(g.tag).gated;
        if (c == 30) g.aim(p[0], p[1], 0.2);      // moved onto its mark
        if (c == 60) g.aim(p[0] + 2, p[1], 0.2);  // and knocked off it again
    });
    g.run(9);
    for (int c = 8; c <= 29; ++c) CHECK_MSG(!gated.at(c), std::to_string(c));  // placing: the full 10 Hz
    for (int c = 45; c <= 59; ++c) CHECK_MSG(gated.at(c), std::to_string(c));   // on the mark: devices.json again
    for (int c = 75; c <= 88; ++c) CHECK_MSG(!gated.at(c), std::to_string(c));  // off it: full rate again

    // A dark axis stays dark through the band between the tolerance and 1.5 of
    // it, so a tag 1.24 tolerances off can still be sent 0x00. It is not on its
    // mark, and still needs the full rate.
    auto h = guided(tmp / "band");
    h.hub->noise = 0;
    cmd_devices(h.s->devices, h.s->roster, PARSER.parse({"devices", "--gating", "tag=on"}));
    Vec3 q = h.where();
    h.aim(q[0], q[1]);
    std::map<int, bool> gated2;
    std::map<int, int> seen;
    each_cycle(h, [&](int c) {
        if (c == 0) h.hub->board(h.tag).gated = true;
        if (c == 30) h.hub->board(h.tag).pos[0] -= 0.062;
        gated2[c] = h.hub->board(h.tag).gated;
        if (auto b = h.hub->guide_of(h.tag)) seen[c] = *b;
    });
    cmd_track(*h.s, args("track", [&](Args& a) {
                  a.seconds = 8;
                  a.anchor = h.anchors;
                  a.no_ekf = true;
              }));
    CHECK(gated2.at(25));                                                           // on its mark: devices.json
    for (int c = 36; c <= 79; ++c) CHECK_MSG(seen.at(c) == 0x00, std::to_string(c));  // dark in the band ...
    for (int c = 45; c <= 79; ++c) CHECK_MSG(!gated2.at(c), std::to_string(c));      // ... but placing
}

TEST(capture_in_record_mode_writes_the_fix) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Vec3 p = g.where();
    g.aim(9, 9, 0.1);  // somewhere else, with a tolerance of its own
    g.s->mark_mode = MarkMode::Record;
    each_cycle(g, [&](int c) {
        if (c == 5) g.hub->press_button(g.tag);
    });
    g.run(3);
    auto t = g.s->scenes.target_for("act1", g.hwid);
    CHECK(t && std::abs(t->x - p[0]) < 0.06 && std::abs(t->y - p[1]) < 0.06);
    CHECK(t && near_eq(t->tolerance, 0.1));  // a tolerance already set is kept
    int marked = 0;
    for (auto& [at, line] : g.link->guides) marked += line.ends_with(" fe");
    CHECK(marked == 3);  // a single packet can be dropped
    CHECK(contains(cap.out(), "mark recorded"));
    // It is on disk, not only in memory.
    SceneStore again;
    again.load(tmp / "scenes.json");
    auto t2 = again.target_for("act1", g.hwid);
    CHECK(t2 && near_eq(t2->x, t->x));
}

TEST(capture_in_track_mode_changes_nothing) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    g.aim(9, 9, 0.1);
    CHECK(g.s->mark_mode == MarkMode::Track);  // the default
    each_cycle(g, [&](int c) {
        if (c == 5) g.hub->press_button(g.tag);
    });
    g.run(3);
    auto t = g.s->scenes.target_for("act1", g.hwid);
    CHECK(t && near_eq(t->x, 9) && near_eq(t->y, 9) && near_eq(t->tolerance, 0.1));
    std::string out = cap.out();
    auto at = out.find("ignored");
    CHECK(at != std::string::npos && out.find("ignored", at + 1) == std::string::npos);  // one line, once
    CHECK(!contains(out, "mark recorded"));
    for (auto& [when, line] : g.link->guides) CHECK(!line.ends_with(" fe"));
}

TEST(track_record_is_restored_only_if_still_armed) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    // --record arms the run and puts the mode back afterwards ...
    auto run = [&] {
        cmd_track(*g.s, args("track", [&](Args& a) {
                      a.seconds = 2;
                      a.anchor = g.anchors;
                      a.record = true;
                  }));
    };
    int seen = 0;
    g.s->on_message = [&](const Message&) { seen += g.s->mark_mode == MarkMode::Record; };
    run();
    CHECK(seen > 0 && g.s->mark_mode == MarkMode::Track);
    // ... but not over a switch to Track made mid-run (the window's switch): that choice stands.
    g.s->mark_mode = MarkMode::Record;  // armed beforehand, then disarmed by the operator mid-run
    int n = 0;
    g.s->on_message = [&](const Message&) {
        if (++n == 10) g.s->mark_mode = MarkMode::Track;
    };
    run();
    CHECK(n > 10 && g.s->mark_mode == MarkMode::Track);
    // And with Record armed beforehand and left alone, it stays Record.
    g.s->mark_mode = MarkMode::Record;
    g.s->on_message = {};
    run();
    CHECK(g.s->mark_mode == MarkMode::Record);
}

TEST(capture_refused_without_scene_or_fix) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Session& s = *g.s;
    auto refused = [&](const std::string& why) {
        bool wrote = capture_mark(s, g.tag);
        std::string err = cap.err();
        auto t = s.scenes.target_for("act1", g.hwid);
        return !wrote && contains(err, why) && (!t || near_eq(t->x, 9));
    };
    CHECK(refused("no scene is selected"));
    g.aim(9, 9);
    CHECK(refused("no current position"));  // nothing tracked yet
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 2.0, 0, now()};  // a guess: every range rejected
    CHECK(refused("no accepted range"));
    // The hub's cycle counter and the fix's stamp freeze together when the hub
    // goes quiet, so their difference says nothing: the wall clock does.
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 2.0, 2, now() - 1.0};
    CHECK(refused("stale"));
    // Marks are for two-dimensional guidance: a one-dimensional run has no y.
    s.track_dim = 1;
    s.last_fix[g.tag] = TagFix{{1.0, 0.0, 0.0}, 2.0, 2, now()};
    CHECK(refused("one-dimensional"));
    s.track_dim = 2;
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 2.0, 2, now()};
    CHECK(capture_mark(s, g.tag));
    auto t = s.scenes.target_for("act1", g.hwid);
    CHECK(t && near_eq(t->x, 1.0) && near_eq(t->y, 1.0));
}

TEST(capture_burst_does_not_outlive_its_target) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    Vec3 p = g.where();
    g.aim(9, 9, 0.1);
    g.s->mark_mode = MarkMode::Record;
    each_cycle(g, [&](int c) {
        if (c == 5) g.hub->press_button(g.tag);
        if (c == 7) g.s->scenes.select("");           // the scene is dropped within the burst ...
        if (c == 12) g.s->scenes.select("act1");      // ... and comes back
    });
    g.run(3);
    int marked = 0;
    for (auto& [at, line] : g.link->guides) marked += line.ends_with(" fe");
    CHECK_MSG(marked == 1, std::to_string(marked));  // the flash that went out, and no phantom later
    (void)p;
}

TEST(guide_step_goes_dark_for_a_tag_whose_fix_is_stale) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp, 1);
    g.aim(1.0, 1.0);
    Session& s = *g.s;
    GuideRun run;
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 1.0, 2, now()};
    run.step(s, g.tag, 1.0, 2, true);  // its own cycle, on the mark
    CHECK(g.link->guides.size() == 1 && g.hub->guide_of(g.tag) == 0x00);
    run.step(s, g.tag, 1.3, 2, false);  // another tag's cycle; this fix is 0.3 s old: nothing to say
    CHECK(g.link->guides.size() == 1);
    run.step(s, g.tag, 1.6, 2, false);  // 0.6 s old, past SRS-03's 0.5 s: lost, with no cycle of its own
    CHECK(g.link->guides.size() == 2 && g.hub->guide_of(g.tag) == 0xFF);
    // Still silent a second later: the keepalive repeats it, never a real byte.
    run.step(s, g.tag, 2.7, 2, false);
    CHECK(g.link->guides.size() == 3 && g.hub->guide_of(g.tag) == 0xFF);
    // Its own cycle with a fresh fix brings it back.
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 2.8, 2, now()};
    run.step(s, g.tag, 2.8, 2, true);
    CHECK(g.link->guides.size() == 4 && g.hub->guide_of(g.tag) == 0x00);
    // A fix with no accepted range is lost on its own cycle too.
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 2.9, 0, now()};
    run.step(s, g.tag, 2.9, 2, true);
    CHECK(g.hub->guide_of(g.tag) == 0xFF);
}

TEST(track_event_carries_the_accepted_range_count_and_a_run_starts_afresh) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    std::vector<std::pair<double, std::optional<int>>> seen;  // (t, n) per cycle with a position
    g.s->on_track = [&](const TrackEvent& e) {
        if (e.kind == TrackEvent::Kind::Cycle && e.pos) seen.emplace_back(e.t, e.n);
    };
    g.run(2);
    CHECK(!seen.empty());
    for (auto& [t, n] : seen) CHECK_MSG(n && *n > 0 && *n <= 3, std::format("{} {}", t, n ? std::to_string(*n) : "none"));  // accepted ranges
    seen.clear();
    each_cycle(g, [&](int c) {
        if (c == 5) g.hub->fail_rate = 1.0;  // every range lost: the filter still has a position
    });
    g.run(2);
    bool guess = false;
    for (auto& [t, n] : seen) guess = guess || (n && *n == 0);
    CHECK(guess);
}

TEST(capture_stamps_an_unstamped_file) {
    TempDir tmp;
    Capture cap;
    // The frame in use: the field calibration's layout, and the hub's calibration id.
    write_text(tmp / "layout.json", R"({"dim":2,"time":"2026-11-22 12:00:00","rms_m":0.021,"boards":{}})");
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, 1, 2, 1, false), 2);
    hub->hub().cal_id = 20261116;
    Session s(std::make_shared<SimLink>(hub), tmp, "test");
    s.identify(3, true);
    int tag = s.tags()[0]->addr;
    std::string hwid = s.tags()[0]->hwid;
    Target t;
    t.hwid = hwid;
    t.name = "tag";
    t.x = 9;
    t.y = 9;
    s.scenes.set_target("act1", t);  // a hand-written file: targets, no frame
    s.scenes.select("act1");
    CHECK(!s.scenes.frame());
    s.last_fix[tag] = TagFix{{1.0, 1.0, 0.0}, 1.0, 2, now()};
    s.track_dim = 2;
    CHECK(capture_mark(s, tag));
    auto f = s.scenes.frame();
    CHECK(f && f->cal_id == 20261116 && f->layout_time == "2026-11-22 12:00:00" && near_eq(f->rms_m, 0.021));
    // Later captures leave the stamp alone, even if the layout has since changed.
    write_text(tmp / "layout.json", R"({"dim":2,"time":"2026-12-01 09:00:00","rms_m":0.5,"boards":{}})");
    CHECK(capture_mark(s, tag));
    CHECK(s.scenes.frame()->layout_time == "2026-11-22 12:00:00");
    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(again.frame() && again.frame()->cal_id == 20261116);
}

// ---- the frame stamp: warn loudly, still guide ----

namespace {

constexpr const char* LAYOUT_NOW = R"({"dim":2,"time":"2026-11-22 12:00:00","rms_m":0.02,"boards":{}})";

long long hub_cal_id(Session& s) {
    for (auto& b : s.roster)
        if (b.role == "hub") return b.cal_id;
    return 0;
}

int count_of(const std::string& text, const std::string& what) {
    int n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size())) ++n;
    return n;
}

// Tracks a short run with the tag one metre off its mark, so it is being guided.
// Returns the guide bytes that went out.
std::vector<int> guided_run(Guided& g, const std::optional<FrameStamp>& stamp) {
    write_text(g.s->out / "layout.json", LAYOUT_NOW);
    Vec3 p = g.where();
    g.aim(p[0] + 1.0, p[1]);
    if (stamp) g.s->scenes.stamp(*stamp);
    std::vector<int> bytes;
    each_cycle(g, [&](int) {
        if (auto b = g.hub->guide_of(g.tag)) bytes.push_back(*b);
    });
    g.run(4);
    return bytes;
}

}  // namespace

TEST(track_warns_once_when_the_frame_has_moved_and_still_guides) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    // Captured against another calibration and an earlier layout.
    auto bytes = guided_run(g, FrameStamp{hub_cal_id(*g.s) + 1, "2026-11-01 09:00:00", 0.02});
    auto e = cap.err();
    CHECK_MSG(count_of(e, "may have moved") == 1, e);  // once for the run, not once a cycle
    CHECK(contains(e, "warning:") && contains(e, "guiding anyway"));
    // Warned, not refused: the tag is still told which way to push.
    CHECK(bytes.size() > 20);
    CHECK(x_level(bytes.front()) == 1 && bytes.front() != 0xFF && bytes.front() != 0xFE);
}

TEST(track_warns_when_only_the_layout_time_differs) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    guided_run(g, FrameStamp{hub_cal_id(*g.s), "2026-11-01 09:00:00", 0.02});
    CHECK(count_of(cap.err(), "may have moved") == 1);
}

TEST(track_does_not_warn_when_the_frame_matches) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    guided_run(g, FrameStamp{hub_cal_id(*g.s), "2026-11-22 12:00:00", 0.02});
    CHECK(!contains(cap.err(), "may have moved"));
}

TEST(track_does_not_warn_when_the_hub_has_a_real_calibration_id) {
    TempDir tmp;
    Capture cap;
    // The hub's cal_id arrives with its identity, so the roster has it before track begins.
    auto g = guided(tmp, 1);
    for (auto& b : g.hub->boards)
        if (b.role == "hub") b.cal_id = 20261116;
    g.s->identify(3, true);
    CHECK(hub_cal_id(*g.s) == 20261116);
    guided_run(g, FrameStamp{20261116, "2026-11-22 12:00:00", 0.02});
    CHECK(!contains(cap.err(), "may have moved"));
}

TEST(track_does_not_warn_for_a_file_with_no_stamp) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    auto bytes = guided_run(g, std::nullopt);  // a hand-written file: nothing to compare
    CHECK(!g.s->scenes.frame());
    CHECK(!contains(cap.err(), "may have moved"));
    CHECK(bytes.size() > 20);
}

TEST(track_does_not_warn_without_a_scene_selected) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp);
    write_text(g.s->out / "layout.json", LAYOUT_NOW);
    g.aim(1, 1);
    g.s->scenes.stamp(FrameStamp{hub_cal_id(*g.s) + 1, "2026-11-01 09:00:00", 0});
    g.s->scenes.select("");
    g.run(2);
    CHECK(!contains(cap.err(), "may have moved"));
}

TEST(no_field_calibration_gives_every_tag_the_lost_byte) {
    TempDir tmp;
    Capture cap;
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, 1, 1, 2, false), 2);
    auto link = std::make_shared<SentLink>(hub);
    Session s(link, tmp, "test");
    s.identify(3, true);
    for (auto t : s.tags()) {
        Target tg;
        tg.hwid = t->hwid;
        tg.name = t->name;
        tg.x = 1;
        tg.y = 1;
        s.scenes.set_target("act1", tg);
    }
    s.scenes.select("act1");
    std::map<int, int> last;
    s.on_message = [&](const Message& m) {
        if (!as_simple(m, 'K')) return;
        for (auto t : s.tags())
            if (auto b = hub->guide_of(t->addr)) last[t->addr] = *b;
    };
    cmd_track(s, args("track", [](Args& a) { a.seconds = 2; }));  // no positions for the fixed boards
    CHECK(last.size() == 2);
    for (auto& [addr, b] : last) CHECK(b == 0xFF);
    for (auto& [when, line] : link->guides) CHECK(line.ends_with(" ff"));
    CHECK(link->guides.size() >= 2);
}

// ---- the final whole-branch review's fixes ----

TEST(one_dimensional_run_gives_every_tag_the_lost_byte) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp, 1);
    g.aim(1.0, 9.0);  // x is right, y is metres away: one dimension cannot tell
    Session& s = *g.s;
    GuideRun run;
    s.last_fix[g.tag] = TagFix{{1.0, 0.0, 0.0}, 1.0, 2, now()};
    run.step(s, g.tag, 1.0, 1, true);
    CHECK(g.hub->guide_of(g.tag) == 0xFF);  // not 0x00: dark means on the mark
    CHECK(run.placing(s, g.tag));
    run.step(s, g.tag, 1.1, 2, true);  // the same fix in two dimensions is a real push
    CHECK(g.hub->guide_of(g.tag) != 0xFF && g.hub->guide_of(g.tag) != 0x00);
    // And through a whole run: --dim 1 never sends the dark byte for a mark it cannot judge.
    TempDir tmp2;
    auto h = guided(tmp2, 1);
    h.aim(h.where()[0], h.where()[1] + 5.0);
    cmd_track(*h.s, args("track", [&](Args& a) {
                  a.seconds = 2;
                  a.anchor = h.anchors;
                  a.dim = 1;
              }));
    CHECK(h.link->guides.size() >= 1);
    for (auto& [when, line] : h.link->guides) CHECK(line.ends_with(" ff"));
}

TEST(failed_scenes_write_is_not_a_recorded_mark) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp, 1);
    Session& s = *g.s;
    s.scenes.select("");
    s.scenes.add_scene("act1");
    s.scenes.select("act1");
    s.track_dim = 2;
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 1.0, 2, now()};
    // scenes.json becomes something that cannot be replaced by a file.
    fs::remove(tmp / "scenes.json");
    fs::create_directory(tmp / "scenes.json");
    std::vector<CaptureEvent> evs;
    s.on_capture = [&](const CaptureEvent& e) { evs.push_back(e); };
    CHECK(!capture_mark(s, g.tag));
    CHECK(evs.size() == 1 && !evs[0].ok && contains(evs[0].why, "could not be saved"));
    CHECK(!s.scenes.target_for("act1", g.hwid));  // not in memory either: the file is the truth
    CHECK(!contains(cap.out(), "mark recorded"));
    CHECK(s.marked_left.empty());
    CHECK(!fs::exists(tmp / "scenes.json.tmp"));
}

TEST(window_capture_obeys_the_mark_mode) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp, 1);
    g.aim(9, 9, 0.1);
    Session& s = *g.s;
    s.track_dim = 2;
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 1.0, 2, now()};
    std::vector<CaptureEvent> evs;
    s.on_capture = [&](const CaptureEvent& e) { evs.push_back(e); };
    s.mark_mode = MarkMode::Track;
    s.request_capture(g.tag);
    s.run_capture_requests();
    CHECK(evs.size() == 1 && !evs[0].ok && contains(evs[0].why, "Record"));
    auto t = s.scenes.target_for("act1", g.hwid);
    CHECK(t && near_eq(t->x, 9) && near_eq(t->y, 9));  // the mark stands
    s.mark_mode = MarkMode::Record;
    s.request_capture(g.tag);
    s.run_capture_requests();
    t = s.scenes.target_for("act1", g.hwid);
    CHECK(evs.size() == 2 && evs[1].ok && t && near_eq(t->x, 1.0));
}

TEST(non_finite_fix_is_lost_and_never_recorded) {
    TempDir tmp;
    Capture cap;
    double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK(!fix_trusted(TagFix{{nan, 1.0, 0.0}, 1.0, 2}, 1.0, 0.5));
    CHECK(!fix_trusted(TagFix{{1.0, nan, 0.0}, 1.0, 2}, 1.0, 0.5));
    CHECK(!fix_trusted(TagFix{{std::numeric_limits<double>::infinity(), 1.0, 0.0}, 1.0, 2}, 1.0, 0.5));
    AxisState st;
    CHECK(guide_byte(nan, 0.0, 0.05, st) == GUIDE_LOST);
    auto g = guided(tmp, 1);
    g.aim(1, 1);
    Session& s = *g.s;
    GuideRun run;
    s.last_fix[g.tag] = TagFix{{nan, 1.0, 0.0}, 1.0, 2, now()};
    run.step(s, g.tag, 1.0, 2, true);
    CHECK(g.hub->guide_of(g.tag) == 0xFF);
    s.track_dim = 2;
    CHECK(!capture_mark(s, g.tag));
    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(again.loaded());  // the file is still readable
}

TEST(uncorrected_run_warns_and_refuses_capture) {
    TempDir tmp;
    Capture cap;
    auto g = guided(tmp, 1);
    g.aim(9, 9);
    cmd_track(*g.s, args("track", [&](Args& a) {
                  a.seconds = 2;
                  a.anchor = g.anchors;
                  a.cal = "off";
              }));
    CHECK(contains(cap.err(), "guidance and captures in this run use positions WITHOUT"));
    Session& s = *g.s;
    s.track_dim = 2;
    s.track_uncorrected = true;
    s.last_fix[g.tag] = TagFix{{1.0, 1.0, 0.0}, 1.0, 2, now()};
    CHECK(!capture_mark(s, g.tag));
    CHECK(contains(cap.err(), "WITHOUT the calibration corrections"));
    auto t = s.scenes.target_for("act1", g.hwid);
    CHECK(t && near_eq(t->x, 9));
}

// ---- Idle sleep between sessions (dwm1001_twr 1.7) ----

namespace {
// Every @Y line the session sees, as "field0 field1 ...".
void watch_y(Session& s, std::vector<std::string>& ys) {
    s.on_message = [&ys](const Message& m) {
        if (auto y = as_simple(m, 'Y')) ys.push_back(join(y->fields, " "));
    };
}
bool seen(const std::vector<std::string>& ys, const std::string& line) {
    return std::find(ys.begin(), ys.end(), line) != ys.end();
}
}  // namespace

TEST(session_follows_idle_sleep_reports) {
    TempDir tmp;
    auto r = session(tmp, 1, 1);
    Session& s = *r.s;
    auto feed = [&](const char* line) { s.note_motion(*parse_line(line)); };
    feed("@Y idle 0 2500");
    CHECK(s.hub_idle && !s.hub_idle->on && s.hub_idle->interval_ms == 2500);
    feed("@Y 0042 asleep 1");
    CHECK(s.asleep.count(0x42) && s.asleep.at(0x42));
    feed("@Y sleep 1 1");
    feed("@Y wake 900");
    CHECK(s.asleep.size() == 1);
    feed("@Y wake done");
    CHECK(s.asleep.empty());
}

TEST(track_end_puts_boards_to_sleep_and_scan_wakes_them) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    r.s->identify(3, true);
    std::vector<std::string> ys;
    watch_y(*r.s, ys);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    CHECK(seen(ys, "sleep 3 3"));
    for (auto& b : r.hub->boards) {
        if (b.role == "hub") continue;
        CHECK(r.s->asleep.count(b.addr) && r.s->asleep.at(b.addr));
        CHECK(b.asleep);
    }
    r.s->identify(3, true);
    CHECK(seen(ys, "wake done"));
    CHECK(r.s->asleep.empty());
    CHECK(r.s->roster.size() == 4);
    for (auto& b : r.hub->boards) CHECK(!b.asleep);
}

TEST(idle_sleep_off_keeps_boards_listening) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    r.s->run("lp idle off", is_done('Y', "lp"), 3.0);
    CHECK(r.s->hub_idle && !r.s->hub_idle->on);
    std::vector<std::string> ys;
    watch_y(*r.s, ys);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    CHECK(r.s->asleep.empty());
    for (auto& y : ys) CHECK(!y.starts_with("sleep "));
}

TEST(idle_sleep_with_old_board_firmware) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    r.s->identify(3, true);
    int tag = r.s->tags()[0]->addr;
    r.hub->board(tag).idle = false;
    std::vector<std::string> ys;
    watch_y(*r.s, ys);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    CHECK(seen(ys, "sleep 2 3"));
    CHECK(!r.s->asleep.count(tag));
    CHECK(!r.hub->board(tag).asleep);
    for (auto a : r.s->anchors()) CHECK(r.s->asleep.count(a->addr));
}

TEST(bench_right_after_track_finds_every_board) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 2, 1);
    r.s->identify(3, true);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    CHECK(!r.s->asleep.empty());
    std::set<std::pair<int, int>> pairs;
    r.s->on_message = [&](const Message& m) {
        if (auto g = std::get_if<Range>(&m)) pairs.insert({std::min(g->init, g->resp), std::max(g->init, g->resp)});
    };
    r.s->run("mode bench 2", is_done('M', "idle"), 5.0);
    CHECK(pairs.size() == 6);  // 4 boards: every pair ranged
}

TEST(sim_hub_reboot_while_asleep_wakes_on_first_scan) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    r.hub->reboot();
    std::vector<std::string> ys;
    watch_y(*r.s, ys);
    r.s->identify(3, true);
    CHECK(!ys.empty() && ys.front().starts_with("wake 1"));  // the 10 s burst after a boot
    CHECK(seen(ys, "wake done"));
    CHECK(r.s->roster.size() == 3);
}

TEST(host_wakes_boards_the_hub_forgot) {
    // Another hub (or a hub that lost its record) does not know the boards
    // sleep: the host notices the missing boards and sends `wake` itself.
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    r.hub->forget();
    std::vector<std::string> ys;
    watch_y(*r.s, ys);
    r.s->identify(3, true);
    CHECK(seen(ys, "wake done"));
    CHECK(r.s->roster.size() == 3);
    CHECK(r.s->asleep.empty());
}

TEST(sim_wake_burst_reports_progress_every_second) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    r.s->run("lp idle on 5000", is_done('Y', "lp"), 3.0);
    cmd_track(*r.s, args("track", [](Args& a) { a.seconds = 1; }));
    std::vector<std::string> ys;
    watch_y(*r.s, ys);
    r.s->identify(3, true);
    int progress = 0;
    for (auto& y : ys)
        if (y.starts_with("wake ") && y != "wake done") ++progress;
    CHECK(progress >= 5);
}

TEST(lowpower_command_sets_idle_sleep) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    cmd_lowpower(*r.s, args("lowpower", [](Args& a) { a.idle = "off"; }));
    CHECK(!r.hub->idle_on);
    CHECK(contains(cap.out(), "idle sleep off"));
    cmd_lowpower(*r.s, args("lowpower", [](Args& a) {
        a.idle = "on";
        a.idle_ms = 2000;
    }));
    CHECK(r.hub->idle_on && r.hub->idle_ms == 2000);
    CHECK(r.s->hub_idle && r.s->hub_idle->on && r.s->hub_idle->interval_ms == 2000);
    CHECK(contains(cap.out(), "idle sleep on, listening every 2 s"));
    CHECK_THROWS(cmd_lowpower(*r.s, args("lowpower", [](Args& a) { a.idle_ms = 50; })), Abort, "100-10000");
    CHECK(r.hub->idle_ms == 2000);
}

TEST(sleep_and_wake_commands) {
    TempDir tmp;
    Capture cap;
    auto r = session(tmp, 1, 1);
    r.s->identify(3, true);
    cmd_sleep(*r.s);
    CHECK(r.s->asleep.size() == 2);
    for (auto& b : r.hub->boards) CHECK(b.role == "hub" || b.asleep);
    cmd_wake(*r.s);
    CHECK(r.s->asleep.empty());
    for (auto& b : r.hub->boards) CHECK(!b.asleep);
}
