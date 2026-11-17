// The list of every board ever identified (devices.json), its names, and the
// `devices` command.
#include <fstream>

#include "app.hpp"
#include "check.hpp"
#include "sim.hpp"

using namespace ist;
using check::Capture;
using check::contains;
using check::TempDir;
namespace fs = std::filesystem;

namespace {

const Parser PARSER;

std::unique_ptr<Session> sim_session(const fs::path& dir, int anchors, int tags, int seed = 1) {
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, seed, anchors, tags), seed + 1);
    return std::make_unique<Session>(std::make_shared<SimLink>(hub), dir, "test");
}

Board board(int addr, const std::string& hwid, const std::string& role, const std::string& name) {
    Board b;
    b.addr = addr;
    b.hwid = hwid;
    b.role = role;
    b.name = name;
    b.delay = ANT_DELAY_NOMINAL;
    b.version = "1.3.0";
    return b;
}

}  // namespace

TEST(power_source_follows_the_role) {
    CHECK(power_source("hub") == PowerSource::External);
    CHECK(power_source("anchor") == PowerSource::External);
    CHECK(power_source("tag") == PowerSource::Battery);
    CHECK(power_source("?") == PowerSource::Unknown);
    CHECK(std::string(power_name(PowerSource::Battery)) == "battery");
}

TEST(registry_remembers_boards_across_scans_and_restarts) {
    TempDir tmp;
    DeviceRegistry r;
    r.load(tmp / "devices.json");
    CHECK(r.records().empty());
    std::vector<Board> scan1{board(0x3265, "aaaa000000000001", "hub", "hub"),
                             board(0x17c7, "bbbb000000000002", "anchor", "anchor")};
    r.seen(scan1, 1000.0, "simulator");
    r.save();
    // The anchor is gone at the next scan; a new one appears.
    std::vector<Board> scan2{board(0x3265, "aaaa000000000001", "hub", "hub"),
                             board(0x0100, "cccc000000000003", "anchor", "anchor")};
    r.seen(scan2, 2000.0, "USB");
    r.save();

    DeviceRegistry again;
    again.load(tmp / "devices.json");
    auto recs = again.records();
    CHECK(recs.size() == 3);
    CHECK(recs[0].role == "hub" && recs[0].scans == 2 && recs[0].first_seen == 1000.0 && recs[0].last_seen == 2000.0);
    CHECK(recs[0].link == "USB" && recs[0].version == "1.3.0");
    // anchors by address
    CHECK(recs[1].hwid == "cccc000000000003" && recs[2].hwid == "bbbb000000000002");
    CHECK(recs[2].last_seen == 1000.0 && recs[2].scans == 1);
    CHECK(recs[2].power() == PowerSource::External);
}

TEST(registry_labels_are_checked_and_unique) {
    TempDir tmp;
    DeviceRegistry r;
    r.load(tmp / "devices.json");
    r.seen({board(1, "h1", "hub", "hub"), board(2, "a2", "anchor", "anchor1"), board(3, "a3", "anchor", "anchor2")},
           1.0, "simulator");
    r.set_label("a2", "  Stage Left ");
    CHECK(r.find("a2")->label == "Stage Left");
    CHECK(r.find("a2")->display() == "Stage Left");
    CHECK(r.find("a3")->display() == "anchor2");
    CHECK(r.by_label("stage left")->hwid == "a2");
    CHECK_THROWS(r.set_label("a3", "STAGE LEFT"), Abort, "already used");
    CHECK_THROWS(r.set_label("a3", "x=1"), Abort, "cannot contain");
    CHECK_THROWS(r.set_label("a3", "-v"), Abort, "cannot start");
    CHECK_THROWS(r.set_label("zz", "ok"), Abort, "no device");
    r.set_label("a2", "");
    CHECK(r.find("a2")->label.empty());
    CHECK(r.forget("a3") && !r.find("a3") && !r.forget("a3"));
}

TEST(registry_resolves_names_addresses_and_ids) {
    DeviceRegistry r;
    r.seen({board(0x3265, "c386bbc4cd613e30", "hub", "hub"), board(0x17c7, "612e7696a6cecc1b", "anchor", "anchor")},
           1.0, "simulator");
    r.set_label("612e7696a6cecc1b", "door");
    std::vector<Board> roster{board(0x3265, "c386bbc4cd613e30", "hub", "hub")};
    CHECK(r.resolve("door", roster) == "612e7696a6cecc1b");
    CHECK(r.resolve("hub", roster) == "c386bbc4cd613e30");
    CHECK(r.resolve("17c7", roster) == "612e7696a6cecc1b");  // not in the roster, but known
    CHECK(r.resolve("612E", roster) == "612e7696a6cecc1b");  // a prefix of the hardware ID
    CHECK_THROWS(r.resolve("nobody", roster), Abort, "no device");
}

TEST(unreadable_registry_warns_and_starts_empty) {
    TempDir tmp;
    {
        std::ofstream f(tmp / "devices.json");
        f << "{not json";
    }
    Capture cap;
    DeviceRegistry r;
    r.load(tmp / "devices.json");
    CHECK(r.records().empty());
    CHECK(contains(cap.err(), "unreadable"));
}

TEST(scans_fill_the_device_list_and_labels_name_boards) {
    TempDir tmp;
    Capture cap;
    auto s = sim_session(tmp, 2, 1);
    s->identify(3, true);
    auto recs = s->devices.records();
    CHECK(recs.size() == 4);
    CHECK(recs[0].role == "hub" && recs[0].link == "simulator" && recs[0].scans == 1);
    CHECK(fs::exists(tmp / "devices.json"));
    // A board can be given by its label wherever a name is taken.
    std::string a1 = s->board("anchor1").hwid;
    s->devices.set_label(a1, "door");
    CHECK(s->board("DOOR").hwid == a1);
    s->identify(3, true);
    CHECK(s->devices.find(a1)->scans == 2 && s->devices.find(a1)->label == "door");
    print_roster(*s);
    auto o = cap.out();
    CHECK(contains(o, "  door      ") && contains(o, "(roster name anchor1)"));
    // A field calibration's stored positions reach the list.
    cmd_field(*s, PARSER.defaults("field"));
    auto rec = s->devices.find(a1);
    CHECK(rec->has_pos && rec->pos_mm[0] != 0);
}

TEST(devices_command_names_lists_and_forgets) {
    TempDir tmp;
    Capture cap;
    {
        auto s = sim_session(tmp, 1, 1);
        s->identify(3, true);
    }
    cap.read();
    std::string o = tmp.path().string();
    int rc = run_main({"--out", o, "devices", "--name", "anchor=stage left"});
    auto [out1, err1] = cap.read();
    CHECK_MSG(rc == 0, out1 + err1);
    CHECK(contains(out1, "named 'stage left'") && contains(out1, "3 device(s) seen"));
    CHECK(contains(out1, "stage left") && contains(out1, "external") && contains(out1, "battery"));
    CHECK(run_main({"--out", o, "devices", "--forget", "tag"}) == 0);
    CHECK(contains(cap.out(), "2 device(s) seen"));
    CHECK(run_main({"--out", o, "devices", "--name", "nobody=x"}) == 1);
    CHECK(contains(cap.err(), "no device 'nobody'"));
    // In the console too.
    auto s = sim_session(tmp, 1, 1);
    CHECK(console_line(*s, PARSER, "devices"));
    CHECK(contains(cap.out(), "stage left"));
    CHECK(!console_line(*s, PARSER, "quit"));
}

TEST(tracking_reports_events_for_a_display) {
    TempDir tmp;
    Capture cap;
    auto s = sim_session(tmp, 2, 1);
    s->identify(3, true);
    cmd_field(*s, PARSER.defaults("field"));
    std::vector<TrackEvent> evs;
    int msgs = 0;
    s->on_track = [&](const TrackEvent& e) { evs.push_back(e); };
    s->on_message = [&](const Message&) { ++msgs; };
    Args a = PARSER.defaults("track");
    a.seconds = 1;
    a.cal = "both";
    cmd_track(*s, a);
    CHECK(evs.size() > 3);
    CHECK(evs.front().kind == TrackEvent::Kind::Start && evs.front().dim == 2 && evs.front().fixed.size() == 3);
    CHECK(evs.back().kind == TrackEvent::Kind::Stop);
    int fixes = 0;
    for (auto& e : evs)
        if (e.kind == TrackEvent::Kind::Cycle && e.pos && e.pos_raw) ++fixes;
    CHECK(fixes > 3);
    CHECK(msgs > 10);
    auto fp = fixed_positions(*s);
    CHECK(fp.on.size() == 3 && fp.dim == 2);
}

TEST(registry_keeps_motion_gating_for_tags_only) {
    TempDir tmp;
    DeviceRegistry r;
    r.load(tmp / "devices.json");
    r.seen({board(1, "h1", "hub", "hub"), board(2, "a2", "anchor", "anchor"), board(3, "t3", "tag", "tag")}, 1.0,
           "simulator");
    CHECK(!r.find("t3")->gating);  // off unless asked for
    r.set_gating("t3", true);
    CHECK_THROWS(r.set_gating("a2", true), Abort, "motion gating is for tags");
    r.save();
    // A later scan does not touch it, and it survives a restart.
    r.seen({board(3, "t3", "tag", "tag")}, 2.0, "USB");
    r.save();
    DeviceRegistry again;
    again.load(tmp / "devices.json");
    CHECK(again.find("t3")->gating && !again.find("a2")->gating);
}

TEST(devices_command_sets_motion_gating) {
    TempDir tmp;
    Capture cap;
    auto s = sim_session(tmp, 1, 2);
    s->identify(3, true);
    Args a = PARSER.parse({"devices", "--gating", "tag1=on"});
    cmd_devices(s->devices, s->roster, a);
    CHECK(contains(cap.out(), "motion gating on; `track` applies it the next time the tag shows up"));
    CHECK(s->devices.find(s->board("tag1").hwid)->gating);
    CHECK(!s->devices.find(s->board("tag2").hwid)->gating);
    cmd_devices(s->devices, s->roster, PARSER.parse({"devices", "--gating", "all=on"}));
    CHECK(s->devices.find(s->board("tag2").hwid)->gating);
    cmd_devices(s->devices, s->roster, PARSER.parse({"devices", "--gating", "all=off"}));
    CHECK(!s->devices.find(s->board("tag1").hwid)->gating);
    CHECK_THROWS(cmd_devices(s->devices, s->roster, PARSER.parse({"devices", "--gating", "anchor=on"})), Abort,
                 "motion gating is for tags");
    CHECK_THROWS(cmd_devices(s->devices, s->roster, PARSER.parse({"devices", "--gating", "tag1=maybe"})), Abort,
                 "expected TAG=on");
}
