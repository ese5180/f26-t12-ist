// The GUI without a window: its isometric projection, its options, and its
// controller running the console's commands against the simulated hub.
#include <cmath>
#include <fstream>

#include "check.hpp"
#include "controller.hpp"
#include "iso.hpp"
#include "ota_worker.hpp"

using namespace ist;
using namespace ist::gui;
using check::Capture;
using check::contains;
using check::TempDir;

namespace {

bool near(double a, double b, double tol = 1e-9) { return std::abs(a - b) < tol; }

std::string log_text(Controller& c) {
    size_t total = 0;
    std::string s;
    for (auto& l : c.log().since(0, total)) s += l.text + "\n";
    return s;
}

LinkSpec sim(const std::string& boards) {
    LinkSpec s;
    s.kind = LinkSpec::Kind::Sim;
    s.target = boards;
    s.fast = true;
    return s;
}

}  // namespace

TEST(iso_projection_is_isometric) {
    IsoView v;
    v.scale = 100;
    v.origin = {500, 400};
    // The three unit axes are drawn alike: x and y at 30 degrees, z straight up.
    P2 o = v.to_screen(0, 0, 0), x = v.to_screen(1, 0, 0), y = v.to_screen(0, 1, 0), z = v.to_screen(0, 0, 1);
    CHECK(near(o.x, 500) && near(o.y, 400));
    CHECK(near(x.x - o.x, 100 * IsoView::COS30) && near(x.y - o.y, -50));
    CHECK(near(y.x - o.x, -100 * IsoView::COS30) && near(y.y - o.y, -50));
    CHECK(near(z.x, o.x) && near(z.y - o.y, -100));
    // Quarter turns keep it isometric and come back after four.
    for (int q = 0; q < 4; ++q) {
        v.rotate(1);
        P2 a = v.to_screen(1, 0, 0);
        double len = std::hypot(a.x - o.x, a.y - o.y);
        CHECK(near(len, 100));
        // screen -> floor -> screen
        auto f = v.to_floor(v.to_screen(1.25, -2.5, 0));
        CHECK(near(f[0], 1.25, 1e-6) && near(f[1], -2.5, 1e-6));
    }
    CHECK(v.quarter == 0);
    v.rotate(-1);
    CHECK(v.quarter == 3);
}

TEST(iso_zoom_keeps_the_point_under_the_mouse_and_fit_frames_points) {
    IsoView v;
    v.origin = {100, 100};
    v.scale = 50;
    P2 before = v.to_screen(2, 1, 0);
    v.zoom(2.0, before);
    P2 after = v.to_screen(2, 1, 0);
    CHECK(near(before.x, after.x, 1e-6) && near(before.y, after.y, 1e-6));
    CHECK(near(v.scale, 100));
    std::vector<std::array<double, 3>> pts{{0, 0, 0}, {5, 0, 0}, {0, 4, 0}, {3, 3, 2.5}};
    v.fit(pts, {0, 0}, {800, 600}, 20);
    for (auto& p : pts) {
        P2 s = v.to_screen(p);
        CHECK(s.x >= 19 && s.x <= 781 && s.y >= 19 && s.y <= 581);
    }
    CHECK(near(nice_step(10, 10), 1) && near(nice_step(37, 10), 5) && near(nice_step(0.9, 10), 0.1));
}

TEST(gui_options) {
    auto o = parse_gui_args({"--sim", "3,1", "--demo", "--out", "x", "--screenshot", "a.bmp", "--after", "2.5"});
    CHECK(o.link && o.link->kind == LinkSpec::Kind::Sim && o.link->target == "3,1");
    CHECK(o.demo && o.out == "x" && o.screenshot == "a.bmp" && o.after == 2.5);
    auto b = parse_gui_args({"--ble"});
    CHECK(b.link && b.link->kind == LinkSpec::Kind::Ble && b.link->target == "ist-hub");
    auto b2 = parse_gui_args({"--ble", "F3:5A:11:22:33:44", "--fast"});
    CHECK(b2.link->target == "F3:5A:11:22:33:44" && b2.link->fast);
    CHECK(parse_gui_args({"--ble=my-hub"}).link->target == "my-hub");
    CHECK(parse_gui_args({"--port", "COM7"}).link->kind == LinkSpec::Kind::Usb);
    CHECK(!parse_gui_args({}).link && parse_gui_args({"-h"}).help);
    CHECK_THROWS(parse_gui_args({"--ble", "--sim", "1,1"}), UsageError, "only one");
    CHECK_THROWS(parse_gui_args({"--demo"}), UsageError, "--demo needs");
    CHECK_THROWS(parse_gui_args({"--bogus"}), UsageError, "unrecognized");
    CHECK(quote("abc") == "abc" && quote("a b") == "\"a b\"" && quote("") == "\"\"");
}

TEST(log_sink_collects_lines) {
    LogSink sink;
    LineBuf buf(sink, LogLine::Kind::Out);
    std::ostream os(&buf);
    os << "one\ntw" << std::flush;
    os << "o\r\n    hub @M idle 1 1 1\n";
    size_t total = 0;
    auto lines = sink.since(0, total);
    CHECK(total == 3 && lines.size() == 3);
    CHECK(lines[0].text == "one" && lines[1].text == "two" && lines[0].kind == LogLine::Kind::Out);
    CHECK(lines[2].kind == LogLine::Kind::Hub);
    os << "  @R 1 2 3\n";
    lines = sink.since(3, total);
    CHECK(total == 4 && lines.size() == 1 && lines[0].kind == LogLine::Kind::Hub);
    sink.clear();
    lines = sink.since(4, total);
    CHECK(lines.empty() && total == 4);
}

TEST(controller_connects_calibrates_tracks_and_names) {
    TempDir tmp;
    Capture cap;
    Controller c(tmp.path());
    CHECK(!c.command("scan"));  // not connected
    c.connect(sim("2,1"));
    CHECK(c.wait_idle(30));
    Snapshot s = c.snapshot();
    CHECK_MSG(s.connected, log_text(c));
    CHECK(s.link_name == "simulator" && s.roster.size() == 4 && s.devices.size() == 4);
    CHECK(!s.hub_hwid.empty() && s.mode[0] == "idle");
    CHECK(s.fixed.size() <= 1);  // nothing calibrated yet
    for (auto& d : s.devices) CHECK(s.heard.count(d.addr));

    CHECK(c.command("field --rounds 20"));
    CHECK(c.wait_idle(60));
    s = c.snapshot();
    CHECK_MSG(s.fixed.size() == 3 && s.dim == 2, log_text(c));
    unsigned gen = s.layout_gen;

    CHECK(c.command("track --seconds 1 --cal both"));
    CHECK(c.wait_idle(60));
    s = c.snapshot();
    CHECK(!s.tracking && s.tags.size() == 1);
    auto& t = s.tags.begin()->second;
    CHECK(t.pos && t.pos_raw && t.trail.size() > 3 && !t.ranges.empty());
    CHECK(s.layout_gen == gen);  // the same layout
    CHECK(contains(log_text(c), "ist> track --seconds 1 --cal both"));
    CHECK(contains(log_text(c), "tracking mode"));

    // Names, kept in devices.json.
    std::string anchor;
    for (auto& d : s.devices)
        if (d.role == "anchor") anchor = d.hwid;
    CHECK(!c.rename(anchor, "door"));
    CHECK(c.rename(anchor, "a=b").has_value());
    s = c.snapshot();
    bool named = false;
    for (auto& d : s.devices) named |= d.hwid == anchor && d.label == "door";
    CHECK(named);
    // ... and usable in commands.
    CHECK(c.command("ring --rounds 5 --boards hub door"));
    CHECK(c.wait_idle(30));
    CHECK(contains(log_text(c), "ranging all pairs of 2 boards"));

    // Stop ends a tracking run that would go on forever.
    CHECK(c.command("track"));
    sleep_s(0.3);
    CHECK(c.busy());
    c.stop();
    CHECK(c.wait_idle(10));
    CHECK(contains(log_text(c), "stopping"));

    c.disconnect();
    CHECK(c.wait_idle(10));
    s = c.snapshot();
    CHECK(!s.connected);
    // The list stays, with the name, while not connected.
    named = false;
    for (auto& d : s.devices) named |= d.label == "door";
    CHECK(named && !c.forget(anchor) && c.snapshot().devices.size() == 3);
}

TEST(controller_motion_gating_and_stale_positions) {
    TempDir tmp;
    Capture cap;
    Controller c(tmp.path());
    c.connect(sim("1,1"));
    CHECK(c.wait_idle(30));
    Snapshot s = c.snapshot();
    std::string tag, anchor;
    int addr = 0;
    for (auto& d : s.devices) {
        if (d.role == "tag") tag = d.hwid, addr = d.addr;
        if (d.role == "anchor") anchor = d.hwid;
    }
    // The scan reported the tag's motion detection, gating off.
    CHECK(s.gating.count(addr) && !s.gating.at(addr) && s.moving.count(addr));
    CHECK(!c.set_gating(tag, true));
    CHECK(c.set_gating(anchor, true).has_value());  // tags only
    s = c.snapshot();
    for (auto& d : s.devices)
        if (d.hwid == tag) CHECK(d.gating);
    CHECK(c.command("track --seconds 2"));
    CHECK(c.wait_idle(60));
    CHECK(contains(log_text(c), "motion gating on (polls once a second while still)"));
    s = c.snapshot();
    CHECK(!s.gating.at(addr));  // tracking ended, and with it the tag's gating
    CHECK(!c.set_gating(tag, false));

    // SRS-03: 0.5 s, or 1.5 s for a still tag with gating on (MOT-09).
    Snapshot v;
    CHECK(near(v.stale_after(7), 0.5));
    v.gating[7] = true;
    v.moving[7] = false;
    CHECK(near(v.stale_after(7), 1.5));
    v.moving[7] = true;  // a motion report ends the exception at once
    CHECK(near(v.stale_after(7), 0.5));
    v.gating[7] = false;
    v.moving[7] = false;
    CHECK(near(v.stale_after(7), 0.5));
}

TEST(controller_low_power_buttons) {
    TempDir tmp;
    Capture cap;
    Controller c(tmp.path());
    CHECK(contains(c.set_low_power(true, false), "connect"));
    c.connect(sim("1,1"));
    CHECK(c.wait_idle(30));
    c.set_low_power(true, false);
    CHECK(c.wait_idle(30));
    Snapshot s = c.snapshot();
    CHECK(s.hub_lp && !s.hub_lp->tags && s.hub_lp->anchors);
    c.set_low_power(false, false);
    CHECK(c.wait_idle(30));
    s = c.snapshot();
    CHECK(s.hub_lp && !s.hub_lp->anchors && !s.hub_lp->tags);
    c.set_low_power(false, true, 3000);
    c.set_low_power(true, true);
    CHECK(c.wait_idle(30));
    s = c.snapshot();
    CHECK(s.hub_lp && s.hub_lp->anchors && s.hub_lp->tags && s.hub_lp->sync_ms == 3000);
    CHECK(c.command("track --seconds 1"));
    CHECK(c.wait_idle(60));
    s = c.snapshot();
    CHECK(!s.tag_lp.empty() && s.tag_lp.begin()->second);
}

TEST(controller_idle_sleep_buttons) {
    TempDir tmp;
    Capture cap;
    Controller c(tmp.path());
    CHECK(contains(c.set_idle_sleep(false), "connect"));
    c.connect(sim("2,1"));
    CHECK(c.wait_idle(30));
    c.set_idle_sleep(false);
    CHECK(c.wait_idle(30));
    Snapshot s = c.snapshot();
    CHECK(s.hub_idle && !s.hub_idle->on);
    c.set_idle_sleep(true, 2000);
    CHECK(c.wait_idle(30));
    s = c.snapshot();
    CHECK(s.hub_idle && s.hub_idle->on && s.hub_idle->interval_ms == 2000);
    CHECK(c.command("track --seconds 1"));
    CHECK(c.wait_idle(60));
    s = c.snapshot();
    CHECK(s.asleep.size() == 3);
    for (auto& [addr, on] : s.asleep) CHECK(on);
    CHECK(c.command("scan"));
    CHECK(c.wait_idle(60));
    CHECK(c.snapshot().asleep.empty());
}

TEST(controller_reports_a_failed_connection) {
    TempDir tmp;
    Capture cap;
    Controller c(tmp.path());
    c.connect(sim("x,y"));
    CHECK(c.wait_idle(10));
    auto s = c.snapshot();
    CHECK(!s.connected && !s.connecting && contains(s.last_error, "--sim"));
    CHECK(contains(log_text(c), "error:"));
}

TEST(ota_worker_updates_simulated_boards) {
    TempDir tmp;
    Controller c(tmp.path());
    OtaWorker w(c);
    w.set_simulated(true);
    auto world = w.sim_world();
    world->seconds_per_kb = 0;
    world->reboot_s = 0.1;
    CHECK(w.scan(0.1) && w.wait_idle(5));
    CHECK(w.view().found.size() == 3 && w.view().result_ok);
    CHECK(!w.is_hub_link("ist-hub"));  // simulated boards never share the hub link

    // From nRF Cloud, Test and Confirm.
    CHECK(w.check_cloud("ist-anchor") && w.wait_idle(10));
    auto v = w.view();
    CHECK_MSG(v.result_ok && v.image && v.image->version.str() == "1.4.0", v.result);
    CHECK(v.device && v.device->running()->version == "1.3.0");
    CHECK(w.update("ist-anchor", OtaMode::TestAndConfirm) && w.wait_idle(20));
    v = w.view();
    CHECK_MSG(v.result_ok && contains(v.result, "runs 1.4.0, confirmed"), v.result);
    CHECK(v.step == OtaStep::Done && v.done == v.total && !v.busy);
    CHECK(contains(log_text(c), "ota: confirmed"));

    // From a file, Test only, then confirmed from the window.
    std::string bin = build_image({2, 0, 0, 0}, 3000, 5);
    {
        std::ofstream(tmp / "new.signed.bin", std::ios::binary) << bin;
    }
    w.load_file((tmp / "new.signed.bin").string());
    CHECK(w.view().image && w.view().image_from == "file");
    CHECK(w.update("ist-tag", OtaMode::TestOnly) && w.wait_idle(20));
    v = w.view();
    CHECK_MSG(v.result_ok && contains(v.result, "as a test"), v.result);
    CHECK(w.confirm("ist-tag") && w.wait_idle(10) && w.view().device->running()->confirmed);

    // A bad file, and one operation at a time.
    w.load_file((tmp / "missing.bin").string());
    CHECK(!w.view().image && contains(w.view().image_error, "cannot open"));
    world->seconds_per_kb = 0.5;
    w.load_file((tmp / "new.signed.bin").string());
    CHECK(w.update("ist-hub", OtaMode::TestAndConfirm));
    CHECK(!w.scan(0.1));
    w.cancel();
    CHECK(w.wait_idle(20) && w.view().result == "cancelled");
}

// ---- scenes: the window's panel and map ----

namespace {

// Calls `ok` until it holds, up to `timeout` seconds.
template <class F>
bool wait_for(F ok, double timeout = 20) {
    double end = now() + timeout;
    while (now() < end) {
        if (ok()) return true;
        sleep_s(0.02);
    }
    return ok();
}

// A calibrated simulator hub with one tag, tracking until the test ends.
struct Tracking {
    Controller c;
    int tag = 0;
    std::string hwid;
    explicit Tracking(const fs::path& dir) : c(dir) {
        c.connect(sim("2,1"));
        c.wait_idle(30);
        c.command("field --rounds 20");
        c.wait_idle(60);
        for (auto& d : c.snapshot().devices)
            if (d.role == "tag") tag = d.addr, hwid = d.hwid;
        c.command("track");
    }
    bool has_fix() {
        return wait_for([&] { return c.snapshot().fix_pos(tag, now()).has_value(); });
    }
    ~Tracking() {
        c.stop();
        c.wait_idle(10);
    }
};

}  // namespace

TEST(gui_scene_selection_updates_the_snapshot) {
    TempDir tmp;
    Capture cap;
    Tracking g(tmp.path());
    CHECK(g.has_fix());
    Snapshot s = g.c.snapshot();
    CHECK(s.scene_names.empty() && s.selected_scene.empty() && s.targets.empty());
    CHECK(!g.c.new_scene("act1") && !g.c.new_scene("act2"));
    CHECK(g.c.new_scene("act1").has_value());  // a duplicate is refused, with the reason
    CHECK(!g.c.select_scene("act1"));
    g.c.set_mark_mode(MarkMode::Record);  // Capture obeys the mode, as the tag's button does
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return g.c.snapshot().targets.count(g.hwid) > 0; }));
    s = g.c.snapshot();
    CHECK((s.scene_names == std::vector<std::string>{"act1", "act2"}) && s.selected_scene == "act1");
    CHECK(s.targets.size() == 1 && s.targets.at(g.hwid).tolerance > 0);
    {
        // Present, seen, and with the push vector the tick was judged by (target minus fix).
        auto& v = s.targets.at(g.hwid);
        CHECK(v.present && v.addr == g.tag && !v.name.empty());
        if (v.seen) CHECK(v.on_mark == (std::abs(v.ex) <= v.tolerance && std::abs(v.ey) <= v.tolerance));
    }
    // Another scene has no marks: the set from the first does not linger.
    CHECK(!g.c.select_scene("act2"));
    s = g.c.snapshot();
    CHECK(s.selected_scene == "act2" && s.targets.empty());
    CHECK(!g.c.select_scene("act1"));
    CHECK(g.c.snapshot().targets.size() == 1);
    // Rename and delete follow the selection, and a scene that does not exist is refused.
    CHECK(!g.c.rename_scene("act1", "prologue"));
    s = g.c.snapshot();
    CHECK(s.selected_scene == "prologue" && s.targets.size() == 1);
    CHECK(g.c.select_scene("nowhere").has_value());
    CHECK(!g.c.clear_target(g.hwid));
    CHECK(g.c.snapshot().targets.empty());
    CHECK(!g.c.delete_scene("prologue"));
    s = g.c.snapshot();
    CHECK(s.selected_scene.empty() && s.scene_names == std::vector<std::string>{"act2"});
    // The direction labels default to stage terms and round-trip through scenes.json.
    CHECK((s.direction_labels == std::array<std::string, 4>{"upstage", "downstage", "stage left", "stage right"}));
    g.c.set_direction_labels({"back", "front", "left", "right"});
    CHECK(g.c.snapshot().direction_labels[0] == "back");
    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(again.direction_labels()[3] == "right");

    // A mark whose tag is not here stays in the window, greyed, and can still be cleared.
    CHECK(!g.c.select_scene("act2") && !g.c.new_scene("act3") && !g.c.select_scene("act3"));
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return g.c.snapshot().targets.count(g.hwid) > 0; }));
    g.c.stop();
    CHECK(g.c.wait_idle(10));
    g.c.disconnect();
    CHECK(g.c.wait_idle(10));
    s = g.c.snapshot();
    CHECK(s.targets.size() == 1 && s.targets.begin()->first == g.hwid);
    CHECK(!s.targets.begin()->second.present && !s.targets.begin()->second.seen && !s.targets.begin()->second.on_mark);
    CHECK(!g.c.clear_target(g.hwid) && g.c.snapshot().targets.empty());

    // An unreadable scenes.json is refused in the panel too, and left untouched.
    TempDir bad;
    std::ofstream(bad / "scenes.json", std::ios::binary) << "{ not json";
    Controller b(bad.path());
    CHECK(!b.snapshot().scenes_loaded);
    CHECK(contains(b.new_scene("x").value_or(""), "left alone"));
    CHECK(b.set_direction_labels({"a", "b", "c", "d"}).has_value() && b.delete_scene("x").has_value());
    CHECK(b.snapshot().scene_names.empty());
}

TEST(gui_shows_a_moved_frame_while_a_scene_is_selected) {
    TempDir tmp;
    Capture cap;
    // Marks captured against a calibration this simulator never had.
    std::ofstream(tmp.path() / "scenes.json", std::ios::binary)
        << R"({"version": 1, "frame": {"cal_id": 1, "layout_time": "2020-01-01 00:00:00", "rms_m": 0.0},
              "scenes": [{"name": "act1", "targets": []}, {"name": "act2", "targets": []}]})";
    Tracking g(tmp.path());
    CHECK(g.has_fix());
    CHECK(g.c.snapshot().frame_warning.empty());  // no scene selected: nothing to rely on yet
    CHECK(!g.c.select_scene("act1"));              // warned about, never refused
    Snapshot s = g.c.snapshot();
    CHECK(s.selected_scene == "act1" && contains(s.frame_warning, "may have moved"));
    CHECK(!g.c.select_scene("act2"));
    CHECK(contains(g.c.snapshot().frame_warning, "may have moved"));
    CHECK(!g.c.select_scene(""));
    CHECK(g.c.snapshot().frame_warning.empty());
}

TEST(gui_checks_the_layout_time_of_a_selected_scene_with_no_hub) {
    TempDir tmp;
    Capture cap;
    std::ofstream(tmp.path() / "scenes.json", std::ios::binary)
        << R"({"version": 1, "frame": {"cal_id": 1, "layout_time": "2020-01-01 00:00:00", "rms_m": 0.0},
              "scenes": [{"name": "act1", "targets": []}]})";
    std::ofstream(tmp.path() / "layout.json", std::ios::binary) << R"({"time": "2026-11-22 12:00:00", "dim": 2})";
    Controller c(tmp.path());
    CHECK(!c.snapshot().connected);
    CHECK(!c.select_scene("act1"));
    CHECK(contains(c.snapshot().frame_warning, "may have moved"));
    CHECK(!c.select_scene(""));
    CHECK(c.snapshot().frame_warning.empty());
}

TEST(gui_says_nothing_of_the_frame_for_an_unstamped_file) {
    TempDir tmp;
    Capture cap;
    std::ofstream(tmp.path() / "scenes.json", std::ios::binary)
        << R"({"version": 1, "scenes": [{"name": "act1", "targets": []}]})";
    Tracking g(tmp.path());
    CHECK(g.has_fix());
    CHECK(!g.c.select_scene("act1"));
    CHECK(g.c.snapshot().frame_warning.empty());
}

TEST(gui_capture_drops_a_pin_and_raises_a_banner) {
    TempDir tmp;
    Capture cap;
    Tracking g(tmp.path());
    CHECK(g.has_fix());
    g.c.set_mark_mode(MarkMode::Record);
    // No scene is selected: refused, and the banner says so in its own colour.
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return g.c.snapshot().banner.has_value(); }));
    Snapshot s = g.c.snapshot();
    CHECK(!s.banner->ok && contains(s.banner->text, "no scene") && s.pins.empty());
    unsigned refused = s.banner->seq;
    CHECK(!g.c.new_scene("act1") && !g.c.select_scene("act1"));
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return g.c.snapshot().pins.size() == 1; }));
    s = g.c.snapshot();
    CHECK(s.banner && s.banner->ok && s.banner->seq != refused);
    // The pin is where the mark went, and says whose it is.
    auto& t = s.targets.at(g.hwid);
    CHECK(near(s.pins[0].x, t.x) && near(s.pins[0].y, t.y) && !s.pins[0].tag.empty());
    CHECK(near(s.pins[0].wall, now(), 5));
    CHECK(contains(log_text(g.c), "mark recorded"));
}

TEST(gui_capture_in_track_mode_is_refused_and_leaves_the_mark) {
    TempDir tmp;
    Capture cap;
    Tracking g(tmp.path());
    CHECK(g.has_fix());
    CHECK(!g.c.new_scene("act1") && !g.c.select_scene("act1"));
    CHECK(g.c.snapshot().mark_mode == MarkMode::Track);
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return g.c.snapshot().banner.has_value(); }));
    Snapshot s = g.c.snapshot();
    CHECK(!s.banner->ok && contains(s.banner->text, "Record") && s.pins.empty() && s.targets.empty());
}

TEST(gui_pins_and_banners_expire) {
    TempDir tmp;
    Capture cap;
    Tracking g(tmp.path());
    g.c.pin_lifetime = 0.4;
    g.c.banner_lifetime = 0.2;
    CHECK(g.has_fix());
    CHECK(!g.c.new_scene("act1") && !g.c.select_scene("act1"));
    g.c.set_mark_mode(MarkMode::Record);
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return !g.c.snapshot().pins.empty(); }, 5));
    CHECK(g.c.snapshot().pins.size() == 1);
    sleep_s(0.3);
    Snapshot s = g.c.snapshot();
    CHECK(!s.banner && s.pins.size() == 1);  // the banner goes first
    sleep_s(0.4);
    s = g.c.snapshot();
    CHECK(!s.banner && s.pins.empty());
    CHECK(s.targets.size() == 1);  // the mark itself stays
}

TEST(gui_mark_mode_switch_round_trips) {
    TempDir tmp;
    Capture cap;
    Controller c(tmp.path());
    CHECK(c.snapshot().mark_mode == MarkMode::Track);  // the default
    c.set_mark_mode(MarkMode::Record);                  // also before connecting
    CHECK(c.snapshot().mark_mode == MarkMode::Record);
    c.connect(sim("1,1"));
    CHECK(c.wait_idle(30));
    CHECK(c.snapshot().mark_mode == MarkMode::Record);
    // The session's own, which the console's `record` command changes too.
    CHECK(c.command("record off"));
    CHECK(c.wait_idle(10));
    CHECK(c.snapshot().mark_mode == MarkMode::Track);
    // Mid-run: the switch takes effect on the session that is tracking.
    CHECK(c.command("track"));
    CHECK(wait_for([&] { return c.snapshot().tracking; }));
    c.set_mark_mode(MarkMode::Record);
    CHECK(c.snapshot().mark_mode == MarkMode::Record && c.snapshot().tracking);
    c.set_mark_mode(MarkMode::Track);
    CHECK(c.snapshot().mark_mode == MarkMode::Track);
    c.stop();
    CHECK(c.wait_idle(10));
    CHECK(c.snapshot().mark_mode == MarkMode::Track);
}

TEST(gui_on_mark_uses_the_box_test) {
    Target t;
    t.x = 1;
    t.y = 1;
    t.tolerance = 0.05;
    // The corner of the box: 0.057 m away, and on the mark all the same.
    auto in = target_view(t, Vec3{0.96, 0.96, 0}, 2);
    CHECK(in.seen && in.on_mark && on_mark(0.04, 0.04, 0.05));
    CHECK(std::hypot(0.04, 0.04) > 0.05);
    CHECK(near(in.x, 1) && near(in.tolerance, 0.05));
    CHECK(!target_view(t, Vec3{0.94, 0.96, 0}, 2).on_mark);
    // No trusted fix: nobody knows. One dimension cannot see y.
    auto none = target_view(t, std::nullopt, 2);
    CHECK(!none.seen && !none.on_mark);
    // One dimension cannot see y: it does not call that "on the mark" (the LEDs show lost).
    auto flat = target_view(t, Vec3{0.99, 5, 0}, 1);
    CHECK(!flat.seen && !flat.on_mark);
    // A tolerance of nothing is the default, as for the tag.
    t.tolerance = 0;
    CHECK(near(target_view(t, Vec3{1, 1, 0}, 2).tolerance, DEFAULT_TOLERANCE_M));

    // One trust predicate for the tick and the LEDs: a fix that rests on no accepted range,
    // or is too old, never counts as a position, even though the filter still produces one.
    Snapshot v;
    double w = now();
    v.tags[7].fix = TagFix{{1, 1, 0}, w, 2, w};
    CHECK(v.fix_pos(7, w + 0.1));
    CHECK(!v.fix_pos(7, w + 0.6));  // stale after 0.5 s
    v.tags[7].fix = TagFix{{1, 1, 0}, w, 0, w};
    CHECK(!v.fix_pos(7, w + 0.1));  // n == 0
    CHECK(!v.fix_pos(8, w));        // no such tag
}

TEST(gui_tolerance_is_set_per_mark_and_for_every_mark) {
    TempDir tmp;
    Capture cap;
    Tracking g(tmp.path());
    CHECK(g.has_fix());
    CHECK(g.c.set_tolerance(g.hwid, 0.1).has_value());  // no scene selected
    CHECK(!g.c.new_scene("act1") && !g.c.select_scene("act1"));
    CHECK(contains(g.c.set_tolerance("", 0.1).value_or(""), "no marks"));
    g.c.set_mark_mode(MarkMode::Record);
    g.c.capture(g.tag);
    CHECK(wait_for([&] { return g.c.snapshot().targets.count(g.hwid) > 0; }));
    CHECK(std::abs(g.c.snapshot().targets.at(g.hwid).tolerance - DEFAULT_TOLERANCE_M) < 1e-9);
    // One mark: shown at once, saved to scenes.json, and the position stays.
    double x = g.c.snapshot().targets.at(g.hwid).x;
    CHECK(!g.c.set_tolerance(g.hwid, 0.12));
    auto v = g.c.snapshot().targets.at(g.hwid);
    CHECK(std::abs(v.tolerance - 0.12) < 1e-9 && v.x == x);
    if (v.seen) CHECK(v.on_mark == (std::abs(v.ex) < 0.12 && std::abs(v.ey) < 0.12));
    SceneStore again;
    again.load(tmp / "scenes.json");
    CHECK(std::abs(again.target_for("act1", g.hwid)->tolerance - 0.12) < 1e-9);
    // Every mark; under the floor is raised to it; nonsense is refused.
    CHECK(!g.c.set_tolerance("", 0.002));
    CHECK(std::abs(g.c.snapshot().targets.at(g.hwid).tolerance - MIN_TOLERANCE_M) < 1e-9);
    CHECK(g.c.set_tolerance(g.hwid, -1).has_value() && g.c.set_tolerance(g.hwid, std::nan("")).has_value());
    CHECK(contains(g.c.set_tolerance("0123456789abcdef", 0.1).value_or(""), "no mark"));
}
