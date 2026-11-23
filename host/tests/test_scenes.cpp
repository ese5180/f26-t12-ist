// The per-scene tag targets (scenes.json): round trip, hand edits, and the
// ways the file can be wrong.
#include <fstream>
#include <sstream>

#include "app.hpp"
#include "check.hpp"
#include "devices.hpp"
#include "scenes.hpp"
#include "sim.hpp"

using namespace ist;
using check::Capture;
using check::contains;
using check::TempDir;
namespace fs = std::filesystem;

namespace {

void write_file(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

Target target(const std::string& hwid, const std::string& name, double x, double y) {
    Target t;
    t.hwid = hwid;
    t.name = name;
    t.x = x;
    t.y = y;
    return t;
}

// devices.json knowing two tags, one with a user name.
void add_two_tags(DeviceRegistry& r) {
    Board a;
    a.addr = 0x1001;
    a.hwid = "aaaa000000000001";
    a.role = "tag";
    a.name = "tag1";
    Board b = a;
    b.addr = 0x1002;
    b.hwid = "bbbb000000000002";
    b.name = "tag2";
    r.seen({a, b}, 1.0, "simulator");
    r.set_label("bbbb000000000002", "rostrum");
}

const Parser PARSER;

std::unique_ptr<Session> sim_session(const fs::path& dir, int anchors, int tags, int seed = 1) {
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, seed, anchors, tags), seed + 1);
    return std::make_unique<Session>(std::make_shared<SimLink>(hub), dir, "test");
}

// The line of `text` that mentions `what` ("" when none does).
std::string line_with(const std::string& text, const std::string& what) {
    std::istringstream in(text);
    for (std::string l; std::getline(in, l);)
        if (contains(l, what)) return l;
    return "";
}

}  // namespace

TEST(scenes_round_trip) {
    TempDir tmp;
    Capture cap;
    SceneStore s;
    s.load(tmp / "scenes.json");
    Target a = target("aaaa000000000001", "tag1", 2.1, -1.35);
    Target b = target("bbbb000000000002", "rostrum", 0.0, 3.4);
    b.tolerance = 0.15;
    b.z = 0.5;
    s.set_target("act1", a);
    s.set_target("act1", b);
    s.set_target("act2", target("aaaa000000000001", "tag1", -4.0, 1.0));
    s.select("act2");

    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(again.loaded());
    CHECK(again.warnings().empty());
    CHECK(again.scenes().size() == 2);
    CHECK(again.selected() == std::optional<std::string>("act2"));
    CHECK(again.scenes()[0].name == "act1");
    CHECK(again.scenes()[0].targets.size() == 2);
    auto ra = again.target_for("act1", "aaaa000000000001");
    auto rb = again.target_for("act1", "bbbb000000000002");
    auto rc = again.target_for("act2", "aaaa000000000001");
    CHECK(ra && rb && rc);
    CHECK(ra->name == "tag1" && ra->x == 2.1 && ra->y == -1.35 && !ra->z && ra->tolerance == 0.05);
    CHECK(rb->name == "rostrum" && rb->x == 0.0 && rb->y == 3.4 && rb->z == std::optional<double>(0.5) &&
          rb->tolerance == 0.15);
    CHECK(rc->x == -4.0 && rc->y == 1.0);
    CHECK(!again.target_for("act2", "bbbb000000000002"));
    CHECK(!again.target_for("nope", "aaaa000000000001"));
    CHECK(cap.err().empty());
}

TEST(scenes_missing_file_is_empty_and_loaded) {
    TempDir tmp;
    Capture cap;
    SceneStore s;
    s.load(tmp / "scenes.json");
    CHECK(s.loaded());
    CHECK(s.scenes().empty());
    CHECK(!s.selected());
    CHECK(!s.frame());
    CHECK(s.warnings().empty());
    CHECK(cap.err().empty());
}

TEST(scenes_corrupt_file_refuses) {
    TempDir tmp;
    Capture cap;
    const std::string half = R"({"version": 1, "scenes": [ {"name": "act1", "targ)";
    write_file(tmp / "scenes.json", half);
    SceneStore s;
    s.load(tmp / "scenes.json");
    CHECK(!s.loaded());
    CHECK(s.warnings().size() == 1);
    CHECK(contains(cap.err(), "scenes.json"));
    s.set_target("act1", target("aaaa000000000001", "tag1", 1, 1));  // must not write
    s.save();
    CHECK(read_file(tmp / "scenes.json") == half);
    CHECK(!fs::exists(tmp / "scenes.json.tmp"));
}

TEST(scenes_name_only_target_resolves_through_devices) {
    TempDir tmp;
    Capture cap;
    write_file(tmp / "scenes.json", R"({"version": 1, "scenes": [{"name": "act1", "targets": [
        {"name": "rostrum", "x": 1.0, "y": 2.0},
        {"name": "tag1", "x": 3.0, "y": 4.0},
        {"hwid": "aaaa000000000001", "name": "rostrum", "x": 5.0, "y": 6.0},
        {"name": "ghost", "x": 7.0, "y": 8.0}]}]})");
    DeviceRegistry devs;
    add_two_tags(devs);
    SceneStore s;
    s.load(tmp / "scenes.json", &devs);
    CHECK(s.loaded());
    // "rostrum" is bbbb...2's label, "tag1" is aaaa...1's roster name.
    auto r = s.target_for("act1", "bbbb000000000002");
    CHECK(r && r->x == 1.0 && r->y == 2.0 && r->name == "rostrum");
    // hwid wins over a disagreeing name: the third target is aaaa...1's, so it
    // replaces the name-resolved second one (a duplicate, warned about).
    auto a = s.target_for("act1", "aaaa000000000001");
    CHECK(a && a->x == 5.0 && a->y == 6.0);
    // The unresolvable name is kept, not guided, and warned about.
    CHECK(s.find("act1")->targets.size() == 3);
    bool ghost_kept = false;
    for (auto& t : s.find("act1")->targets)
        if (t.name == "ghost") ghost_kept = t.hwid.empty() && t.x == 7.0;
    CHECK(ghost_kept);
    CHECK(!s.target_for("act1", ""));
    bool warned_ghost = false;
    for (auto& w : s.warnings()) warned_ghost = warned_ghost || contains(w, "ghost");
    CHECK(warned_ghost);
    CHECK(contains(cap.err(), "ghost"));

    // Saving keeps the unresolved target for the user to fix.
    s.save();
    CHECK(contains(read_file(tmp / "scenes.json"), "ghost"));
}

TEST(scenes_duplicate_target_and_scene_names) {
    TempDir tmp;
    Capture cap;
    write_file(tmp / "scenes.json", R"({"version": 1, "scenes": [
        {"name": "act1", "targets": [
            {"hwid": "aaaa000000000001", "x": 1.0, "y": 1.0},
            {"hwid": "aaaa000000000001", "x": 2.0, "y": 2.0}]},
        {"name": "act2", "targets": [{"hwid": "aaaa000000000001", "x": 9.0, "y": 9.0}]},
        {"name": "act2", "targets": [{"hwid": "aaaa000000000001", "x": 3.0, "y": 3.0}]}]})");
    SceneStore s;
    s.load(tmp / "scenes.json");
    CHECK(s.loaded());
    CHECK(s.scenes().size() == 2);
    CHECK(s.find("act1")->targets.size() == 1);
    CHECK(s.target_for("act1", "aaaa000000000001")->x == 2.0);
    CHECK(s.target_for("act2", "aaaa000000000001")->x == 3.0);
    CHECK(s.warnings().size() == 2);
    int dup_target = 0, dup_scene = 0;
    for (auto& w : s.warnings()) {
        if (contains(w, "act1")) ++dup_target;
        if (contains(w, "act2")) ++dup_scene;
    }
    CHECK(dup_target == 1 && dup_scene == 1);
    std::string printed = cap.err();
    CHECK(contains(printed, "act1") && contains(printed, "act2"));
}

TEST(scenes_bad_tolerance_is_clamped) {
    CHECK(clamp_tolerance(0.0) == 0.05);
    CHECK(clamp_tolerance(-1.0) == 0.05);
    CHECK(clamp_tolerance(0.005) == 0.01);
    CHECK(clamp_tolerance(0.01) == 0.01);
    CHECK(clamp_tolerance(0.15) == 0.15);
    CHECK(clamp_tolerance(std::nullopt) == 0.05);

    TempDir tmp;
    Capture cap;
    write_file(tmp / "scenes.json", R"({"version": 1, "scenes": [{"name": "s", "targets": [
        {"hwid": "aaaa000000000001", "x": 0, "y": 0, "tolerance": 0},
        {"hwid": "bbbb000000000002", "x": 0, "y": 0, "tolerance": -1},
        {"hwid": "cccc000000000003", "x": 0, "y": 0},
        {"hwid": "dddd000000000004", "x": 0, "y": 0, "tolerance": 0.2}]}]})");
    SceneStore s;
    s.load(tmp / "scenes.json");
    CHECK(s.target_for("s", "aaaa000000000001")->tolerance == 0.05);
    CHECK(s.target_for("s", "bbbb000000000002")->tolerance == 0.05);
    CHECK(s.target_for("s", "cccc000000000003")->tolerance == 0.05);
    CHECK(s.target_for("s", "dddd000000000004")->tolerance == 0.2);
    CHECK(s.warnings().size() == 2);  // the two bad ones; absent and valid are silent
    // Programmatic captures are clamped as well.
    Target t = target("eeee000000000005", "x", 0, 0);
    t.tolerance = 0.0;
    s.set_target("s", t);
    CHECK(s.target_for("s", "eeee000000000005")->tolerance == 0.05);
}

TEST(scenes_atomic_save_keeps_previous_on_failure) {
    TempDir tmp;
    Capture cap;
    SceneStore s;
    s.load(tmp / "scenes.json");
    s.set_target("act1", target("aaaa000000000001", "tag1", 1, 2));
    const std::string before = read_file(tmp / "scenes.json");
    CHECK(!before.empty());
    CHECK(!fs::exists(tmp / "scenes.json.tmp"));  // swapped in, not left behind
    cap.read();

    // The scratch file cannot be created (a folder sits in its place), so the
    // next save fails before the real file is touched.
    fs::create_directory(tmp / "scenes.json.tmp");
    bool threw = false;
    try {
        s.set_target("act1", target("bbbb000000000002", "tag2", 3, 4));
    } catch (const Abort&) {
        threw = true;  // a write that failed is not a recorded mark
    }
    CHECK(threw);
    CHECK(read_file(tmp / "scenes.json") == before);
    CHECK(contains(cap.err(), "cannot write"));
    CHECK(!s.target_for("act1", "bbbb000000000002"));  // and not kept in memory either
    CHECK(s.target_for("act1", "aaaa000000000001"));
}

TEST(scenes_frame_stamp_optional_and_set_on_first_capture) {
    TempDir tmp;
    Capture cap;
    write_file(tmp / "scenes.json",
               R"({"version": 1, "scenes": [{"name": "s", "targets": [{"hwid": "aaaa000000000001", "x": 1, "y": 1}]}]})");
    SceneStore s;
    s.load(tmp / "scenes.json");
    CHECK(s.loaded() && s.warnings().empty());
    CHECK(!s.frame());
    FrameStamp now{20261116, "2026-11-22T14:03:11Z", 0.021};
    CHECK(!s.frame_mismatch(now));  // nothing to compare
    s.stamp(now);
    CHECK(s.frame().has_value());

    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(again.warnings().empty());
    CHECK(again.frame() && again.frame()->cal_id == 20261116 && again.frame()->layout_time == now.layout_time &&
          again.frame()->rms_m == 0.021);
    CHECK(!again.frame_mismatch(now));
    FrameStamp moved = now;
    moved.cal_id = 20261201;
    auto why = again.frame_mismatch(moved);
    CHECK(why && contains(*why, "20261116") && contains(*why, "20261201"));
    FrameStamp relaid = now;
    relaid.layout_time = "2026-12-01T09:00:00Z";
    CHECK(again.frame_mismatch(relaid));
    CHECK(cap.err().empty());
}

TEST(scenes_direction_labels_default_and_round_trip) {
    TempDir tmp;
    Capture cap;
    SceneStore s;
    s.load(tmp / "scenes.json");
    const std::array<std::string, 4> defaults{"upstage", "downstage", "stage left", "stage right"};
    CHECK(s.direction_labels() == defaults);
    const std::array<std::string, 4> edited{"north", "south", "west", "east"};
    s.set_direction_labels(edited);
    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(again.direction_labels() == edited);
    // A file that never mentions them gets the defaults.
    write_file(tmp / "other.json", R"({"version": 1, "scenes": []})");
    SceneStore plain;
    plain.load(tmp / "other.json");
    CHECK(plain.direction_labels() == defaults);
}

TEST(scenes_empty_hwid_never_touches_unresolved_targets) {
    TempDir tmp;
    Capture cap;
    write_file(tmp / "scenes.json", R"({"version": 1, "scenes": [{"name": "s", "targets": [
        {"name": "ghost1", "x": 1, "y": 1}, {"name": "ghost2", "x": 2, "y": 2},
        {"hwid": "aaaa000000000001", "x": 3, "y": 3}]}]})");
    SceneStore s;
    s.load(tmp / "scenes.json");
    cap.read();
    s.clear_target("s", "");
    CHECK(s.find("s")->targets.size() == 3);
    bool threw = false;
    try {
        s.set_target("s", target("", "x", 9, 9));
    } catch (const Abort&) {
        threw = true;
    }
    CHECK(threw);
    CHECK(s.find("s")->targets.size() == 3);
    CHECK(s.find("s")->targets[0].x == 1.0 && s.find("s")->targets[1].x == 2.0);
}

TEST(scenes_snapshot_is_a_copy) {
    TempDir tmp;
    Capture cap;
    SceneStore s;
    s.load(tmp / "scenes.json");
    s.set_target("a", target("aaaa000000000001", "tag1", 1, 1));
    auto snap = s.snapshot();
    s.set_target("a", target("bbbb000000000002", "tag2", 2, 2));
    CHECK(snap.size() == 1 && snap[0].targets.size() == 1);
    CHECK(s.snapshot()[0].targets.size() == 2);
}

// Field values of the guidance byte: 2 bits per LED, led0 in the low bits.
namespace {
unsigned led(uint8_t b, int i) { return (b >> (2 * i)) & 3u; }
constexpr unsigned SLOW = 1, MEDIUM = 2, FAST = 3;
}  // namespace

TEST(guide_byte_on_mark_is_zero) {
    AxisState st;
    CHECK(guide_byte(0.0, 0.0, 0.05, st) == 0x00);
    CHECK(guide_byte(0.049, -0.049, 0.05, st) == 0x00);
    CHECK(!st.lit_x && !st.lit_y);
    CHECK(on_mark(0.049, -0.049, 0.05));
}

TEST(guide_byte_picks_the_lit_led_by_sign) {
    // The error is the push direction: +x upstage (led1), -x downstage (led0),
    // +y stage left (led3), -y stage right (led2).
    struct Case { double ex, ey; int lit; } cases[] = {
        {1.0, 0, 1}, {-1.0, 0, 0}, {0, 1.0, 3}, {0, -1.0, 2}};
    for (auto& c : cases) {
        AxisState st;
        uint8_t b = guide_byte(c.ex, c.ey, 0.05, st);
        for (int i = 0; i < 4; ++i) CHECK((led(b, i) != 0) == (i == c.lit));
    }
    // Both axes out: one LED per pair, never both of a pair.
    AxisState st;
    uint8_t b = guide_byte(-1.0, 1.0, 0.05, st);
    CHECK(led(b, 0) != 0 && led(b, 1) == 0 && led(b, 2) == 0 && led(b, 3) != 0);
}

TEST(guide_byte_rate_rises_as_it_closes) {
    auto rate_x = [](double ex) {
        AxisState st;
        return led(guide_byte(ex, 0, 0.05, st), 1);
    };
    auto rate_y = [](double ey) {
        AxisState st;
        return led(guide_byte(0, ey, 0.05, st), 3);
    };
    CHECK(rate_x(2.0) == SLOW);
    CHECK(rate_x(0.5) == MEDIUM);
    CHECK(rate_x(0.06) == FAST);  // just outside the tolerance
    CHECK(rate_y(2.0) == SLOW && rate_y(0.5) == MEDIUM && rate_y(0.06) == FAST);
    // Per axis independently: x far, y close.
    AxisState st;
    uint8_t b = guide_byte(2.0, 0.06, 0.05, st);
    CHECK(led(b, 1) == SLOW && led(b, 3) == FAST);
}

TEST(guide_byte_hysteresis) {
    // Lit at 0.20 stays lit at 0.06 (above tolerance, below 1.5x), dark at 0.04.
    AxisState st;
    CHECK(guide_byte(0.20, 0, 0.05, st) != 0);
    CHECK(guide_byte(0.06, 0, 0.05, st) != 0);
    CHECK(guide_byte(0.04, 0, 0.05, st) == 0);
    // Dark at 0.04 stays dark at 0.06 and lights again at 0.08 (>= 1.5x).
    CHECK(guide_byte(0.06, 0, 0.05, st) == 0);
    CHECK(guide_byte(0.08, 0, 0.05, st) != 0);
    // Same on the y axis, which carries its own state.
    AxisState sy;
    CHECK(guide_byte(0, -0.20, 0.05, sy) != 0);
    CHECK(guide_byte(0, -0.06, 0.05, sy) != 0);
    CHECK(guide_byte(0, -0.04, 0.05, sy) == 0);
    CHECK(guide_byte(0, -0.06, 0.05, sy) == 0);
    CHECK(guide_byte(0, -0.08, 0.05, sy) != 0);
    // A tolerance below the floor is raised, not trusted.
    AxisState sf;
    CHECK(guide_byte(0.04, 0, 0.0, sf) == 0);  // default 0.05 applies
}

TEST(guide_byte_axes_are_independent) {
    AxisState st;
    uint8_t b = guide_byte(0.01, 0.5, 0.05, st);
    CHECK(led(b, 0) == 0 && led(b, 1) == 0);
    CHECK(led(b, 2) == 0 && led(b, 3) == MEDIUM);
    CHECK(!st.lit_x && st.lit_y);
    // And the other way round.
    AxisState st2;
    b = guide_byte(-0.5, 0.01, 0.05, st2);
    CHECK(led(b, 0) == MEDIUM && led(b, 1) == 0 && (b >> 4) == 0);
}

static_assert(GUIDE_LOST == 0xFF && GUIDE_MARKED == 0xFE, "mirrors uwb_radio.h");

TEST(guide_on_mark_is_a_box_not_a_circle) {
    CHECK(on_mark(0.04, 0.04, 0.05));  // 0.057 m away, still on the mark
    CHECK(!on_mark(0.06, 0.0, 0.05));
    CHECK(!on_mark(0.0, 0.06, 0.05));
    CHECK(on_mark(-0.04, 0.04, 0.05));
}

TEST(guide_first_sighting_is_never_falsely_on_the_mark) {
    // No history: outside the box lights, whatever the hysteresis band says.
    AxisState a;
    uint8_t b = guide_byte(0.06, 0, 0.05, a);
    CHECK(led(b, 1) == FAST && a.lit_x && !a.lit_y);
    AxisState c;
    CHECK(guide_byte(0.04, 0, 0.05, c) == 0x00);
    AxisState d;
    CHECK(guide_byte(0, -0.06, 0.05, d) != 0 && d.lit_y);
    // Exactly the tolerance is outside the box (0.25 is exact in binary).
    CHECK(!on_mark(0.25, 0, 0.25));
    AxisState e;
    CHECK(guide_byte(0.25, 0, 0.25, e) != 0);
    // Once lit it stays lit at the boundary; once dark it stays dark there.
    CHECK(guide_byte(0.25, 0, 0.25, e) != 0);
    AxisState f;
    CHECK(guide_byte(0.1, 0, 0.25, f) == 0);
    CHECK(guide_byte(0.25, 0, 0.25, f) == 0);
}

TEST(guide_rate_thresholds_scale_with_the_tolerance) {
    // A 0.25 m tolerance: fast is still just outside the box, slow still far out.
    AxisState a;
    CHECK(led(guide_byte(0.30, 0, 0.25, a), 1) == FAST);
    AxisState b;
    CHECK(led(guide_byte(2.0, 0, 0.25, b), 1) == MEDIUM);
    AxisState c;
    CHECK(led(guide_byte(8.0, 0, 0.25, c), 1) == SLOW);
}

TEST(scenes_command_lists_creates_selects_and_clears) {
    TempDir tmp;
    Capture cap;
    {
        auto s = sim_session(tmp, 1, 2);
        s->identify(3, true);
    }
    cap.read();
    std::string o = tmp.path().string();
    auto run = [&](std::vector<std::string> a) {
        a.insert(a.begin(), {"--out", o, "scenes"});
        return run_main(a);
    };
    auto reload = [&] {
        auto st = std::make_unique<SceneStore>();
        st->load(tmp / "scenes.json");
        return st;
    };
    std::string hw1;
    {
        DeviceRegistry reg;
        reg.load(tmp / "devices.json");
        std::vector<Board> none;
        hw1 = reg.resolve("tag1", none);
    }

    CHECK(run({"--new", "act1", "--select", "act1"}) == 0);
    CHECK(reload()->selected() == std::optional<std::string>("act1"));
    // A mark by hand: the offline sibling of the tag's button.
    CHECK(run({"--capture", "tag1=1.5,2"}) == 0);
    auto [out1, err1] = cap.read();
    CHECK_MSG(contains(out1, "act1") && contains(out1, "1.500") && contains(out1, "2.000"), out1 + err1);
    auto t = reload()->target_for("act1", hw1);
    CHECK(t && t->x == 1.5 && t->y == 2.0 && t->tolerance == DEFAULT_TOLERANCE_M);
    CHECK(run({"--tolerance", "tag1=0.2"}) == 0);
    t = reload()->target_for("act1", hw1);
    CHECK(t && t->x == 1.5 && t->tolerance == 0.2);
    // Below the floor is raised to it, as everywhere.
    CHECK(run({"--tolerance", "tag1=0.001"}) == 0);
    CHECK(reload()->target_for("act1", hw1)->tolerance == MIN_TOLERANCE_M);
    // A second tag in the same scene; the first is untouched.
    CHECK(run({"--capture", "tag2=-1,0.5"}) == 0);
    CHECK(reload()->scenes()[0].targets.size() == 2);

    CHECK(run({"--rename", "act1=opening"}) == 0);
    {
        auto st = reload();
        CHECK(st->scenes().size() == 1 && st->scenes()[0].name == "opening");
        CHECK(st->selected() == std::optional<std::string>("opening"));  // the selection follows the name
        CHECK(st->scenes()[0].targets.size() == 2);
    }
    CHECK(run({"--clear", "tag1"}) == 0);
    CHECK(!reload()->target_for("opening", hw1) && reload()->scenes()[0].targets.size() == 1);
    CHECK(run({"--delete", "opening"}) == 0);
    {
        auto st = reload();
        CHECK(st->scenes().empty() && !st->selected());
    }

    // Each mistake is refused, naming what was got wrong.
    cap.read();
    CHECK(run({"--capture", "tag1=1,2"}) == 1);  // no scene selected
    CHECK(contains(cap.err(), "no scene is selected"));
    CHECK(run({"--new", "act1", "--new", "act1"}) == 1);
    {
        std::string e = cap.err();
        CHECK_MSG(contains(e, "'act1'") && contains(e, "already"), e);
    }
    CHECK(run({"--select", "nope"}) == 1);
    CHECK(contains(cap.err(), "no scene named 'nope'"));
    CHECK(run({"--delete", "nope"}) == 1);
    CHECK(contains(cap.err(), "no scene named 'nope'"));
    CHECK(run({"--rename", "act1"}) == 1);
    CHECK(contains(cap.err(), "--rename 'act1'"));
    CHECK(run({"--select", "act1", "--capture", "nobody=1,2"}) == 1);  // resolved before the store is touched
    CHECK(contains(cap.err(), "nobody"));
    CHECK(run({"--clear", "nobody"}) == 1);  // not a silent no-op
    CHECK(contains(cap.err(), "nobody"));
    CHECK(run({"--capture", "tag1"}) == 1);
    {
        std::string e = cap.err();
        CHECK_MSG(contains(e, "--capture 'tag1'") && contains(e, "TAG=X,Y"), e);
    }
    CHECK(run({"--tolerance", "tag1=wide"}) == 1);
    CHECK(contains(cap.err(), "--tolerance 'tag1=wide'"));
    CHECK(run({"--tolerance", "tag1=0.1"}) == 1);  // a tag with no mark in this scene
    {
        std::string e = cap.err();
        CHECK_MSG(contains(e, "tag1") && contains(e, "no target"), e);
    }
    CHECK(reload()->scenes()[0].targets.empty());
}

TEST(scenes_command_works_without_a_hub) {
    TempDir tmp;
    Capture cap;
    std::string o = tmp.path().string();
    // No link, no devices.json, no roster.json: the same as `devices`.
    CHECK(run_main({"--out", o, "scenes"}) == 0);
    CHECK_MSG(contains(cap.out(), "no scenes"), cap.out() + cap.err());
    CHECK(run_main({"--out", o, "scenes", "--new", "act1", "--select", "act1"}) == 0);
    CHECK(contains(cap.out(), "act1") && cap.err().empty());
    // The console lists them too, on a link.
    auto s = sim_session(tmp, 1, 1);
    CHECK(console_line(*s, PARSER, "scenes"));
    CHECK(contains(cap.out(), "act1"));
}

TEST(scenes_select_without_a_hub_compares_the_layout_time_and_says_it_was_partial) {
    TempDir tmp;
    Capture cap;
    std::string o = tmp.path().string();
    write_file(tmp / "layout.json", R"({"dim":2,"time":"2026-11-22 12:00:00","boards":{}})");
    auto stamped = [&](const char* time) {
        write_file(tmp / "scenes.json",
                   std::string(R"({"version": 1, "frame": {"cal_id": 20261116, "layout_time": ")") + time +
                       R"(", "rms_m": 0.02}, "scenes": [{"name": "act1", "targets": []}]})");
    };
    // The layout was redone since: warned, and the scene is selected all the same.
    stamped("2026-11-01 09:00:00");
    CHECK(run_main({"--out", o, "scenes", "--select", "act1"}) == 0);
    auto [out, err] = cap.read();
    CHECK_MSG(contains(err, "may have moved") && contains(err, "calibration id was not checked"), err);
    CHECK(contains(out, "scene 'act1' selected"));
    // Same layout time: not silent either, because only half was checked.
    stamped("2026-11-22 12:00:00");
    CHECK(run_main({"--out", o, "scenes", "--select", "act1"}) == 0);
    std::tie(out, err) = cap.read();
    CHECK(err.empty() && contains(out, "calibration id was not checked"));
    // A hand-written file has nothing to compare: nothing said.
    write_file(tmp / "scenes.json", R"({"version": 1, "scenes": [{"name": "act1", "targets": []}]})");
    CHECK(run_main({"--out", o, "scenes", "--select", "act1"}) == 0);
    std::tie(out, err) = cap.read();
    CHECK(err.empty() && !contains(out, "not checked"));
}

TEST(scenes_command_reports_a_target_whose_tag_is_absent) {
    TempDir tmp;
    Capture cap;
    {
        auto s = sim_session(tmp, 1, 1);
        s->identify(3, true);
    }
    DeviceRegistry reg;
    reg.load(tmp / "devices.json");
    std::vector<Board> none;
    std::string seen = reg.resolve("tag", none);
    const std::string gone = "dead000000000009";
    {
        SceneStore st;
        st.load(tmp / "scenes.json");
        st.set_target("act1", target(seen, "tag", 1.0, 2.0));
        st.set_target("act1", target(gone, "prop", 3.0, 4.0));  // a prop not on stage yet
        st.select("act1");
    }
    cap.read();
    std::string o = tmp.path().string();
    CHECK(run_main({"--out", o, "scenes"}) == 0);
    auto [out, err] = cap.read();
    CHECK_MSG(err.empty(), err);
    std::string absent = line_with(out, gone), present = line_with(out, seen);
    CHECK_MSG(contains(absent, "never seen") && contains(absent, "3.000"), out);
    CHECK_MSG(!present.empty() && !contains(present, "seen)") && !contains(present, "never seen"), out);
    // A tag identified once and not in the roster now is not seen either, with when it last was.
    fs::remove(tmp / "roster.json");
    CHECK(run_main({"--out", o, "scenes"}) == 0);
    std::string off = line_with(cap.out(), seen);
    CHECK_MSG(contains(off, "not seen (last 20"), off);
    // Changing something else keeps it in the file.
    CHECK(run_main({"--out", o, "scenes", "--new", "act2"}) == 0);
    CHECK(run_main({"--out", o, "scenes", "--tolerance", "tag=0.1"}) == 0);
    SceneStore again;
    again.load(tmp / "scenes.json");
    auto p = again.target_for("act1", gone);
    CHECK(p && p->name == "prop" && p->x == 3.0 && p->y == 4.0);
    CHECK(again.scenes().size() == 2);
}

TEST(track_scene_and_record_flags_parse) {
    TempDir tmp;
    Capture cap;
    Args d = PARSER.parse({"track"});
    CHECK(d.scene.empty() && !d.record && !d.no_guide);  // track mode, guiding, is the default
    Args a = PARSER.parse({"track", "--scene", "act 1", "--record", "--no-guide"});
    CHECK(a.scene == "act 1" && a.record && a.no_guide);
    CHECK(contains(PARSER.help("track"), "--scene") && contains(PARSER.help("track"), "--record") &&
          contains(PARSER.help("track"), "--no-guide"));
    Args n = PARSER.parse({"scenes", "--new", "a", "--select", "a", "--capture", "t=1,2", "--clear", "t",
                           "--tolerance", "t=0.1", "--rename", "a=b", "--delete", "b"});
    CHECK(n.command == "scenes" && n.new_scene.size() == 1 && n.select_scene == "a" && n.capture.size() == 1 &&
          n.clear_tag.size() == 1 && n.tolerance.size() == 1 && n.rename_scene.size() == 1 &&
          n.delete_scene.size() == 1);

    // The console switches the mode; anything else is refused and leaves it.
    auto s = sim_session(tmp, 1, 1);
    CHECK(s->mark_mode == MarkMode::Track);
    CHECK(console_line(*s, PARSER, "record on"));
    CHECK(s->mark_mode == MarkMode::Record && contains(cap.out(), "record mode"));
    CHECK(console_line(*s, PARSER, "record maybe"));
    CHECK(s->mark_mode == MarkMode::Record && contains(cap.err(), "record on|off"));
    CHECK(console_line(*s, PARSER, "record off"));
    CHECK(s->mark_mode == MarkMode::Track);

    // The run takes them: an unknown scene stops it before tracking; --record starts in record mode.
    s->identify(3, true);
    Args t = PARSER.defaults("track");
    t.scene = "nope";
    CHECK_THROWS(cmd_track(*s, t), Abort, "no scene named 'nope'");
    s->scenes.set_target("act1", target("aaaa000000000001", "x", 0, 0));
    t.scene = "act1";
    t.record = true;
    t.no_guide = true;
    t.seconds = 1;
    std::optional<MarkMode> during;
    s->on_track = [&](const TrackEvent& e) {
        if (e.kind == TrackEvent::Kind::Start) during = s->mark_mode;
    };
    cmd_track(*s, t);
    CHECK(s->scenes.selected() == std::optional<std::string>("act1"));
    CHECK(during == std::optional<MarkMode>(MarkMode::Record) && !s->guide_enabled);
    // --record belongs to that run: the next plain `track` is back in track mode.
    CHECK(s->mark_mode == MarkMode::Track);
    during.reset();
    cmd_track(*s, PARSER.parse({"track", "--seconds", "1"}));
    CHECK(during == std::optional<MarkMode>(MarkMode::Track) && s->mark_mode == MarkMode::Track);
    // Only the console's `record on` arms the mode between runs, and a plain run leaves it be.
    CHECK(console_line(*s, PARSER, "record on"));
    cmd_track(*s, PARSER.parse({"track", "--seconds", "1"}));
    CHECK(s->mark_mode == MarkMode::Record);
    // A run that never starts leaves the mode as it found it: refused before it is armed...
    s->mark_mode = MarkMode::Track;
    CHECK_THROWS(cmd_track(*s, PARSER.parse({"track", "--record", "--tags", "nobody"})), Abort, "nobody");
    CHECK(s->mark_mode == MarkMode::Track);
    // ...and refused after it is (an anchor position for a board that does not exist).
    CHECK_THROWS(cmd_track(*s, PARSER.parse({"track", "--record", "--anchor", "nobody=1"})), Abort, "nobody");
    CHECK(s->mark_mode == MarkMode::Track);
}

TEST(scenes_command_reply_says_record_applies_to_the_next_track) {
    TempDir tmp;
    Capture cap;
    auto s = sim_session(tmp, 1, 1);
    CHECK(console_line(*s, PARSER, "record on"));
    CHECK(contains(cap.out(), "next `track`"));
    CHECK(console_line(*s, PARSER, "help"));
    CHECK(contains(line_with(cap.out(), "record on|off"), "next track"));
}

TEST(scenes_command_clears_and_retunes_a_target_whose_device_is_unknown) {
    TempDir tmp;
    Capture cap;
    const std::string gone = "dead000000000009";
    {
        SceneStore st;
        st.load(tmp / "scenes.json");
        st.set_target("act1", target(gone, "prop", 3.0, 4.0));
        st.set_target("act1", target("dead00000000000a", "chair", 1.0, 1.0));
        st.select("act1");
    }
    std::string o = tmp.path().string();
    auto reload = [&] {
        auto st = std::make_unique<SceneStore>();
        st->load(tmp / "scenes.json");
        return st;
    };
    // By the hardware ID in the file, and by the name it carries; no devices.json at all.
    CHECK(run_main({"--out", o, "scenes", "--tolerance", gone + "=0.2"}) == 0);
    CHECK(reload()->target_for("act1", gone)->tolerance == 0.2);
    CHECK(run_main({"--out", o, "scenes", "--tolerance", "prop=0.3"}) == 0);
    CHECK(reload()->target_for("act1", gone)->tolerance == 0.3);
    CHECK(run_main({"--out", o, "scenes", "--clear", "prop"}) == 0);
    CHECK(!reload()->target_for("act1", gone));
    CHECK(run_main({"--out", o, "scenes", "--clear", "dead00000000000a"}) == 0);
    CHECK(reload()->scenes()[0].targets.empty());
    // A key that is neither a device nor in the scene is still refused, by name.
    cap.read();
    CHECK(run_main({"--out", o, "scenes", "--clear", "ghost"}) == 1);
    CHECK(contains(cap.err(), "ghost"));
}
