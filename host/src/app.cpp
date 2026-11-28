#include "app.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iostream>
#include <limits>
#include <set>
#include <condition_variable>
#include <ctime>
#include <mutex>
#include <sstream>

#include "ota.hpp"
#include "sim.hpp"
#include "smp_sim.hpp"

namespace ist {

namespace {

const char* AXES = "xyz";
const double RANGE_SIGMA = 0.10;  // range noise assumed by the tracking filter (m)
const double NaN = std::numeric_limits<double>::quiet_NaN();

std::string dim_name(int dim) {
    switch (dim) {
        case 1: return "1D (a line)";
        case 2: return "2D (a plane)";
        default: return "3D";
    }
}

std::string names_of(const Session& s, const std::vector<Board*>& bs) {
    std::vector<std::string> n;
    for (auto b : bs) n.push_back(s.name(b->addr));
    return join(n, ", ");
}

void write_text(const fs::path& p, const std::string& text) {
    std::ofstream f(p, std::ios::binary);
    f << text;
}

std::string read_text(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

Json vec_json(const Vec3& v) {
    Json a = Json::array();
    for (double x : v) a.push_back(x);
    return a;
}

Vec3 json_vec(const Json& j) { return {j[0].as_double(), j[1].as_double(), j[2].as_double()}; }

}  // namespace

Done is_done(char kind, const char* first) {
    std::string f = first ? first : "";
    bool has_first = first != nullptr;
    return [kind, f, has_first](const Message& m) {
        return as_simple(m, kind, has_first ? f.c_str() : nullptr) != nullptr;
    };
}

// --------------------------------------------------------------------------
// Session
// --------------------------------------------------------------------------

Session::Session(std::shared_ptr<Link> l, fs::path o, const std::string& command, bool v)
    : link(std::move(l)), out(std::move(o)), verbose(v) {
    fs::create_directories(out);
    begin(command);
    load_roster();
    devices.load(out / "devices.json");
    scenes.load(out / "scenes.json", &devices);
    set_verbose(v);
}

Session::~Session() { close(); }

void Session::begin(const std::string& command) {
    std::string stamp = local_time("%Y%m%d-%H%M%S");
    fs::path dir = out / std::format("{}-{}", stamp, command);
    int n = 1;
    while (fs::exists(dir)) {
        ++n;
        dir = out / std::format("{}-{}-{}", stamp, command, n);
    }
    fs::create_directories(dir);
    run_dir = dir;
    link->set_log(nullptr);
    if (log_.is_open()) log_.close();
    log_.open(run_dir / "raw.log", std::ios::binary);
    link->set_log(&log_);
}

void Session::set_verbose(bool on) {
    verbose = on;
    if (on)
        link->set_echo([](const std::string& line) { say("    hub " + line); });
    else
        link->set_echo({});
}

void Session::close() {
    if (link) {
        link->set_log(nullptr);
        link->set_echo({});
    }
    if (log_.is_open()) log_.close();
}

void Session::load_roster() {
    fs::path p = out / "roster.json";
    if (!fs::exists(p)) return;
    try {
        auto j = Json::parse(read_text(p));
        roster.clear();
        for (auto& d : j.elements()) roster.push_back(Board::from_json(d));
    } catch (const std::exception& e) {
        warn(std::format("{} is unreadable ({}): ignored", p.string(), e.what()));
        roster.clear();
    }
}

void Session::save_roster() {
    Json a = Json::array();
    for (auto& b : roster) a.push_back(b.to_json());
    std::string data = a.dump(2);
    write_text(out / "roster.json", data);
    write_text(run_dir / "roster.json", data);
    devices.refresh(roster);
    devices.save();
    if (on_roster) on_roster(roster);
}

Board& Session::board(const std::string& key_) {
    std::string key = lower(trim(key_));
    for (auto& b : roster) {
        int same_role = 0;
        for (auto& x : roster) same_role += x.role == b.role;
        if (key == b.name || key == hex4(b.addr) || (key == b.role && same_role == 1)) return b;
    }
    if (auto r = devices.by_label(key))
        for (auto& b : roster)
            if (b.hwid == r->hwid) return b;
    std::vector<std::string> n;
    for (auto& b : roster) {
        auto r = devices.find(b.hwid);
        n.push_back(r && !r->label.empty() ? std::format("{} ({})", b.name, r->label) : b.name);
    }
    throw Abort(std::format("unknown board '{}'; identified: {}", key, join(n, ", ")));
}

std::string Session::name(int addr) const {
    for (auto& b : roster)
        if (b.addr == addr) {
            auto r = devices.find(b.hwid);
            return r && !r->label.empty() ? r->label : b.name;
        }
    return hex4(addr);
}

std::string Session::key(int addr) const {
    for (auto& b : roster)
        if (b.addr == addr) return b.name;
    return hex4(addr);
}

Board& Session::hub() {
    for (auto& b : roster)
        if (b.role == "hub") return b;
    throw Abort("no hub in the roster; run scan");
}

static std::vector<Board*> by_role(std::vector<Board>& roster, const std::string& role) {
    std::vector<Board*> out;
    for (auto& b : roster)
        if (b.role == role) out.push_back(&b);
    std::stable_sort(out.begin(), out.end(), [](Board* a, Board* b) { return a->addr < b->addr; });
    return out;
}

std::vector<Board*> Session::anchors() { return by_role(roster, "anchor"); }
std::vector<Board*> Session::tags() { return by_role(roster, "tag"); }

std::vector<Board*> Session::fixed() {
    std::vector<Board*> res;
    for (auto& b : roster)
        if (b.role == "hub") res.push_back(&b);
    for (auto a : anchors()) res.push_back(a);
    return res;
}

std::map<int, int> Session::delays() const {
    std::map<int, int> d;
    for (auto& b : roster) d[b.addr] = b.delay;
    return d;
}

std::vector<Message> Session::run(const std::string& cmd, const Done& done, double idle, const OnMsg& on_msg) {
    link->drain();
    try {
        link->send(cmd);
    } catch (const LinkError& e) {
        throw Abort(e.what());
    }
    std::vector<Message> msgs;
    double last = now();
    auto words = split_ws(cmd);
    while (true) {
        check_interrupt();
        auto line = link->read_line(0.2);
        if (!line) {
            if (!link->alive) throw Abort(std::format("the {} link to the hub was lost", link->name));
            if (now() - last > idle)
                throw Abort(std::format("no answer from the hub for {:.0f} s after '{}'", idle, cmd));
            continue;
        }
        auto msg = parse_line(*line, now());
        if (!msg) continue;
        last = now();
        note_motion(*msg);
        if (on_message) on_message(*msg);
        if (auto e = as_simple(*msg, 'E')) {
            std::string text = join(e->fields, " ");
            if (text.find("unknown command") != std::string::npos && !words.empty() && words[0] == "mode")
                throw Abort("the hub firmware has no `mode` command: update the hub, anchors and tags to dwm1001_twr 1.4.0 or later");
            throw Abort(std::format("hub: {} (command '{}')", text, cmd));
        }
        if (auto w = as_simple(*msg, 'W')) warn("hub: " + join(w->fields, " "));
        msgs.push_back(*msg);
        if (on_msg) on_msg(msgs.back());
        if (done(msgs.back())) return msgs;
    }
}

void Session::stop_hub(double wait) {
    try {
        link->send("mode idle");
    } catch (const LinkError&) {
        return;
    }
    double end = now() + wait;
    double quiet = now();
    while (now() < end && now() - quiet < 1.0) {
        auto line = link->read_line(0.1);
        if (!line) continue;
        quiet = now();
        auto m = parse_line(*line, now());
        if (m) note_motion(*m);
        if (m && on_message) on_message(*m);
        // @T is followed by @M idle when a mode was running.
        if (m && (as_simple(*m, 'T') || as_simple(*m, 'M', "idle"))) end = std::min(end, now() + 0.3);
    }
}

void Session::note_lp(const Message& m) {
    auto y = as_simple(m, 'Y');
    if (!y || y->fields.size() < 2) return;
    auto& f = y->fields;
    if (f[0] == "lp") {
        if (f.size() >= 3) {
            HubLp h;
            h.anchors = f[1] == "1";
            h.sync_ms = to_int(f[2]);
            h.has_tags = f.size() >= 4;
            h.tags = !h.has_tags || f[3] == "1";
            hub_lp = h;
        }
        return;
    }
    if (f[0] == "idle") {  // @Y idle <on> <interval_ms>
        if (f.size() >= 3) hub_idle = HubIdle{f[1] == "1", to_int(f[2])};
        return;
    }
    if (f[0] == "wake") {  // @Y wake <ms_left> | done | stopped
        if (f[1] == "done") asleep.clear();
        return;
    }
    if (f[0] == "sleep") return;  // @Y sleep <acked> <listed>
    int addr = to_int(f[0], 16);
    if (f[1] == "asleep" && f.size() >= 3) {
        asleep[addr] = f[2] == "1";
    } else if (f[1] == "sleep" && f.size() >= 3) {
        tag_lp[addr] = f[2] == "1";
    } else if (f[1] == "sync" && f.size() >= 3) {
        anchor_lp[addr].synced = f[2] == "1";
    } else if (f[1] == "stat" && f.size() >= 7) {
        AnchorLp& a = anchor_lp[addr];
        a.stats = true;
        a.windows = to_int(f[2]);
        a.polls = to_int(f[3]);
        a.drift_us = to_int(f[4]);
        a.wake_fail = to_int(f[5]);
        a.lease_exp = to_int(f[6]);
    }
}

void Session::note_motion(const Message& m) {
    note_lp(m);
    // The hub turns gating off without an @X line when a tracking session
    // ends (@T; the tag drops it too) and when bench, field or idle starts
    // (@M, after its "gating off" broadcast).
    auto t = as_simple(m, 'T');
    auto md = as_simple(m, 'M');
    if (t || (md && !md->fields.empty() && md->fields[0] != "track")) {
        for (auto& [addr, on] : hub_gating) on = false;
        return;
    }
    auto x = as_simple(m, 'X');
    if (!x || x->fields.size() < 2) return;
    int addr = to_int(x->fields[0], 16);
    if (x->fields[1] == "missing") {  // no accelerometer: no motion detection
        hub_moving.erase(addr);
        hub_gating.erase(addr);
        return;
    }
    if (x->fields.size() < 3) return;
    if (x->fields[1] == "moving") hub_moving[addr] = x->fields[2] == "1";
    if (x->fields[1] == "gating") hub_gating[addr] = x->fields[2] == "1";
}

std::vector<Board>& Session::identify(int rounds, bool quiet) {
    auto done = is_done('D', "scan");
    hub_moving.clear();
    hub_gating.clear();
    anchor_lp.clear();
    tag_lp.clear();
    std::string cmd = std::format("scan {}", rounds);
    // Boards the hub put to sleep: the scan's wake burst should bring them back.
    auto was_asleep = asleep;
    std::vector<Message> msgs;
    try {
        msgs = run(cmd, done, 5.0);
    } catch (const Abort& e) {
        if (std::string(e.what()).find("busy") == std::string::npos) throw;
        say("the hub is busy (a mode is running): stopping it first");
        stop_hub();
        msgs = run(cmd, done, 5.0);
    }
    auto boards_of = [](const std::vector<Message>& ms) {
        std::vector<Board> out;
        for (auto& m : ms) {
            if (auto b = std::get_if<Board>(&m)) {
                auto it = std::find_if(out.begin(), out.end(), [&](const Board& x) { return x.addr == b->addr; });
                if (it != out.end())
                    *it = *b;
                else
                    out.push_back(*b);
            }
        }
        return out;
    };
    auto missing = [&](const std::vector<Board>& bs) {
        std::vector<int> out;
        for (auto& [addr, on] : was_asleep)
            if (on && std::none_of(bs.begin(), bs.end(), [&](const Board& b) { return b.addr == addr; }))
                out.push_back(addr);
        return out;
    };
    std::vector<Board> boards = boards_of(msgs);
    if (!missing(boards).empty()) {
        // The hub may not know they sleep (another hub, or it lost its record):
        // wake them from here, then look again, once.
        say("boards that were asleep did not answer: sending a wake-up and scanning again");
        cmd_wake(*this);
        boards = boards_of(run(cmd, done, 5.0));
    }
    for (int addr : missing(boards))
        warn(std::format("{}: was asleep and did not answer after the wake-up (still asleep, out of range or off)",
                         name(addr)));
    roster = boards;
    assign_names(roster);
    devices.seen(roster, now(), link->name);
    save_roster();
    if (!quiet) print_roster(*this);
    return roster;
}

std::vector<std::string> Session::hub_mode() {
    auto msgs = run("mode", is_done('M'), 3.0);
    return std::get<Simple>(msgs.back()).fields;
}

// --------------------------------------------------------------------------
// scan: identify the boards
// --------------------------------------------------------------------------

void assign_names(std::vector<Board>& boards) {
    for (const char* role : {"anchor", "tag"}) {
        auto group = by_role(boards, role);
        for (size_t i = 0; i < group.size(); ++i)
            group[i]->name = group.size() > 1 ? std::format("{}{}", role, i + 1) : role;
    }
    for (auto& b : boards)
        if (b.role == "hub") b.name = "hub";
}

static int role_rank(const std::string& r) {
    if (r == "hub") return 0;
    if (r == "anchor") return 1;
    if (r == "tag") return 2;
    return 3;
}

void print_roster(Session& s) {
    say(std::format("{} boards identified:", s.roster.size()));
    say(std::format("  {:<9} {:<5} {:<7} {:<17} {:>6} {:>7} {:>10}  field position (mm)", "name", "addr",
                    "role", "hardware id", "delay", "factory", "bench cal"));
    std::vector<const Board*> sorted;
    for (auto& b : s.roster) sorted.push_back(&b);
    std::stable_sort(sorted.begin(), sorted.end(), [](const Board* a, const Board* b) {
        return std::make_pair(role_rank(a->role), a->addr) < std::make_pair(role_rank(b->role), b->addr);
    });
    for (auto b : sorted) {
        auto fac = b->factory_delay();
        std::string pos = b->has_pos ? std::format("{} {} {}", b->pos_mm[0], b->pos_mm[1], b->pos_mm[2]) : "-";
        auto rec = s.devices.find(b->hwid);
        std::string label = rec && !rec->label.empty() ? std::format("  (roster name {})", b->name) : "";
        say(std::format("  {:<9} {:04x}  {:<7} {:<17} {:>6} {:>7} {:>10}  {}{}", s.name(b->addr), b->addr, b->role,
                        b->hwid, b->delay, fac ? std::to_string(*fac) : "-",
                        b->cal_id ? std::to_string(b->cal_id) : "-", pos, label));
    }
    int na = static_cast<int>(s.anchors().size()), nt = static_cast<int>(s.tags().size());
    int dim = max_dim(na);
    if (dim)
        say(std::format("  {} anchor(s), {} tag(s): tracking in {} with the boards flat{}", na, nt,
                        dim_name(std::min(dim, 2)), dim > 2 ? ", in 3D with anchors at different heights" : ""));
    int hubs = 0;
    for (auto& b : s.roster) hubs += b.role == "hub";
    if (na < 1 || nt < 1 || hubs != 1)
        warn("the smallest working set is one hub, one anchor and one tag (one more dimension per extra "
             "anchor, up to three)");
    std::set<std::string> hw;
    std::set<int> ad;
    for (auto& b : s.roster) {
        hw.insert(b.hwid);
        ad.insert(b.addr);
    }
    if (hw.size() != s.roster.size()) warn("two boards report the same hardware ID");
    if (ad.size() != s.roster.size()) warn("two boards have the same UWB address");
}

static void identify_briefly(Session& s) {
    s.identify(3, true);
    int na = static_cast<int>(s.anchors().size()), nt = static_cast<int>(s.tags().size());
    int dim = max_dim(na);
    say(std::format("{} boards identified: hub, {} anchor(s), {} tag(s){}", s.roster.size(), na, nt,
                    dim ? std::format(" -> {} with the boards flat{}", dim_name(std::min(dim, 2)),
                                      dim > 2 ? " (3D: --layout 3d)" : "")
                        : ""));
}

int pick_dim(Session& s, int requested, std::optional<int> n_anchors) {
    int na = n_anchors ? *n_anchors : static_cast<int>(s.anchors().size());
    int most = max_dim(na);
    if (most < 1) throw Abort("no anchor identified: one hub, one anchor and one tag are the minimum");
    if (requested && requested > most)
        throw Abort(std::format("--dim {} needs {} anchors besides the hub; {} identified", requested,
                                requested, na));
    return requested ? requested : most;
}

// Low power on the hub (dwm1001_twr 1.5.0 or later): set what is given,
// then return what the hub reports. Nothing from a hub without `lp`.
static std::optional<HubLp> hub_lp_set(Session& s, const std::string& anchors, const std::string& tags,
                                       int sync_ms, const std::string& idle = "", int idle_ms = 0) {
    std::vector<std::string> cmds;
    if (!anchors.empty() || sync_ms > 0) {
        bool on = anchors.empty() ? (!s.hub_lp || s.hub_lp->anchors) : anchors == "on";
        cmds.push_back(std::format("lp anchors {}", on ? "on" : "off"));
        if (sync_ms > 0) cmds.back() += std::format(" {}", sync_ms);
    }
    if (!tags.empty()) cmds.push_back(std::format("lp tags {}", tags));
    if (!idle.empty() || idle_ms > 0) {
        bool on = idle.empty() ? (!s.hub_idle || s.hub_idle->on) : idle == "on";
        cmds.push_back(std::format("lp idle {}", on ? "on" : "off"));
        if (idle_ms > 0) cmds.back() += std::format(" {}", idle_ms);
    }
    if (cmds.empty()) cmds.push_back("lp");
    bool asked = !anchors.empty() || !tags.empty() || sync_ms > 0 || !idle.empty() || idle_ms > 0;
    for (auto& c : cmds) {
        try {
            s.run(c, is_done('Y', "lp"), 3.0);
        } catch (const Abort& e) {
            std::string what = e.what();
            bool old = what.find("unknown command") != std::string::npos;
            if (!old && what.find("usage: lp") == std::string::npos) throw;
            if (old) s.hub_lp.reset();
            if (asked)
                warn(old ? "the hub firmware has no low power settings (lp): update the hub, anchors and tags to "
                           "dwm1001_twr 1.5.0 or later"
                         : std::format("the hub firmware does not take '{}': update the hub", c));
            if (old) return std::nullopt;
        }
    }
    return s.hub_lp;
}

static std::string lp_text(const HubLp& h, const std::optional<HubIdle>& idle = std::nullopt) {
    std::string a = h.anchors ? std::format("on, re-sync every {:g} s", h.sync_ms / 1000.0) : "off";
    std::string t = !h.has_tags ? "(hub firmware without the switch)" : h.tags ? "on" : "off";
    std::string i = !idle      ? ""
                    : idle->on ? std::format("; idle sleep on, listening every {:g} s", idle->interval_ms / 1000.0)
                               : "; idle sleep off";
    return std::format("anchor low power {}; tag low power {}{}", a, t, i);
}

std::optional<HubLp> cmd_lowpower(Session& s, const Args& a) {
    if (a.idle_ms != 0 && (a.idle_ms < 100 || a.idle_ms > 10000))
        throw Abort(std::format("--idle-ms {}: the idle listen interval must be 100-10000 ms", a.idle_ms));
    auto h = hub_lp_set(s, a.anchor_lp, a.tag_lp, a.anchor_sync_ms, a.idle, a.idle_ms);
    if (!h)
        throw Abort("the hub firmware has no low power settings (lp): update the hub, anchors and tags to dwm1001_twr "
                    "1.5.0 or later");
    say(lp_text(*h, s.hub_idle));
    say("  anchors: receive only in the tag slots while tracking; tags: radio asleep between polls. "
        "The hub keeps this until it restarts.");
    if (s.hub_idle)
        say("  idle sleep: when tracking stops the anchors and tags sleep; the next scan or track wakes them "
            "(up to one interval). The hub stores this setting.");
    return h;
}

void cmd_sleep(Session& s) {
    auto msgs = s.run("sleep", is_done('Y', "sleep"), 5.0);
    for (auto& m : msgs)
        if (auto y = as_simple(m, 'Y', "sleep"); y && y->fields.size() >= 3)
            say(std::format("{} of {} boards asleep", y->fields[1], y->fields[2]));
}

void cmd_wake(Session& s) {
    s.run("wake",
          [](const Message& m) {
              auto y = as_simple(m, 'Y', "wake");
              return y && y->fields.size() >= 2 && (y->fields[1] == "done" || y->fields[1] == "stopped");
          },
          5.0);
    say(s.asleep.empty() ? "wake-up sent: every sleeping board in range is listening again"
                         : "the wake-up was stopped: some boards may still be asleep");
}

void cmd_status(Session& s, const Args&) {
    s.identify();
    auto f = s.hub_mode();
    while (f.size() < 4) f.push_back("?");
    say(std::format("\nhub mode: {}   (hub firmware reports {} dimension(s), {} anchor(s), {} tag(s))", f[0],
                    f[1], f[2], f[3]));
    std::vector<std::string> uncal;
    for (auto& b : s.roster)
        if (!b.cal_id) uncal.push_back(s.name(b.addr));
    size_t ncal = s.roster.size() - uncal.size();
    say(std::format("bench calibration (antenna delays): {} of {} boards{}", ncal, s.roster.size(),
                    uncal.empty() ? "" : "; not calibrated: " + join(uncal, ", ")));
    auto lay = load_layout(s);
    if (!lay) {
        say("field calibration (anchor positions): none");
        return;
    }
    say(std::format("field calibration (anchor positions): {}, {}, fit rms {:.1f} cm",
                    dim_name(static_cast<int>(lay->at("dim").as_int())), lay->at("time").as_string(),
                    lay->at("rms_m").as_double() * 100));
    for (auto& [name, d] : lay->at("boards").items()) {
        Vec3 p = json_vec(d.at("pos_m"));
        std::vector<std::string> parts;
        for (int i = 0; i < 3; ++i) parts.push_back(std::format("{} {:7.3f}", AXES[i], p[i]));
        say(std::format("  {:<9} {}", name, join(parts, "  ")));
    }
}

// --------------------------------------------------------------------------
// Ranging: bench and field modes
// --------------------------------------------------------------------------

static fs::path write_ranges(Session& s, const std::vector<Range>& ranges, const std::string& name = "ranges.csv") {
    fs::path p = s.run_dir / name;
    std::ofstream f(p, std::ios::binary);
    f << "t,seq,init,resp,init_name,resp_name,mm,fp_dbm,rx_dbm,nlos_db,ra,rb,da,db\r\n";
    for (auto& r : ranges) {
        auto [fp, rx] = r.diag.powers_dbm();
        f << std::format("{:.3f},{},{:04x},{:04x},{},{},{},{:.1f},{:.1f},{:.1f}", r.t, r.seq, r.init, r.resp,
                         s.name(r.init), s.name(r.resp), r.mm, fp, rx, rx - fp);
        if (r.raw)
            f << std::format(",{},{},{},{}", (*r.raw)[0], (*r.raw)[1], (*r.raw)[2], (*r.raw)[3]);
        else
            f << ",,,,";
        f << "\r\n";
    }
    return p;
}

// Diagnostics are kept as powers in the CSV; rebuild a Diag that reproduces
// them (the solver only needs the difference).
static Diag diag_for(double nlos_db) {
    long long pacc = 100, cir = 10000;
    double rx_lin = static_cast<double>(cir) * 131072.0;
    double fp_sum = rx_lin / std::pow(10, nlos_db / 10);
    long long f = static_cast<long long>(std::sqrt(fp_sum / 3));
    return Diag{f, f, f, cir, pacc};
}

static std::vector<Range> read_ranges(const fs::path& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw Abort(std::format("cannot read {}", path.string()));
    std::string line;
    std::vector<std::string> head;
    std::vector<Range> out;
    auto col = [&](const std::vector<std::string>& row, const char* name) -> const std::string& {
        auto it = std::find(head.begin(), head.end(), name);
        if (it == head.end() || static_cast<size_t>(it - head.begin()) >= row.size())
            throw Abort(std::format("{}: no column '{}'", path.string(), name));
        return row[static_cast<size_t>(it - head.begin())];
    };
    while (std::getline(f, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty()) continue;
        auto row = split(line, ',');
        if (head.empty()) {
            head = row;
            continue;
        }
        try {
            Range r;
            r.seq = to_int(col(row, "seq"));
            r.init = to_int(col(row, "init"), 16);
            r.resp = to_int(col(row, "resp"), 16);
            r.mm = to_int(col(row, "mm"));
            r.diag = diag_for(to_double(col(row, "nlos_db")));
            r.t = to_double(col(row, "t"));
            out.push_back(r);
        } catch (const std::invalid_argument&) {
            throw Abort(std::format("{}: bad row '{}'", path.string(), line));
        }
    }
    return out;
}

static std::vector<Range> run_ranging(Session& s, const std::string& cmd, const std::string& what, const Done& done) {
    say(what + " ...");
    double t0 = now();
    std::vector<Message> msgs;
    try {
        msgs = s.run(cmd, done, 8.0);
    } catch (const Interrupted&) {
        say("interrupted: stopping the hub");
        s.stop_hub();
        throw Abort("interrupted");
    }
    std::vector<Range> ranges;
    std::vector<std::pair<std::string, int>> why;
    int nfail = 0;
    for (auto& m : msgs) {
        if (auto r = std::get_if<Range>(&m)) ranges.push_back(*r);
        if (auto f = std::get_if<Fail>(&m)) {
            ++nfail;
            auto it = std::find_if(why.begin(), why.end(), [&](auto& kv) { return kv.first == f->why(); });
            if (it == why.end())
                why.emplace_back(f->why(), 1);
            else
                ++it->second;
        }
    }
    say(std::format("  {} of {} ranges in {:.1f} s", ranges.size(), ranges.size() + nfail, now() - t0));
    if (!why.empty()) {
        std::vector<std::string> parts;
        for (auto& [k, v] : why) parts.push_back(std::format("{} {}", v, k));
        say("  failed: " + join(parts, ", "));
    }
    write_ranges(s, ranges);
    return ranges;
}

std::vector<Range> run_ring(Session& s, const std::vector<Board*>& boards, int rounds) {
    if (boards.size() < 2) throw Abort("ranging needs at least two boards");
    std::vector<std::string> lst;
    for (auto b : boards) lst.push_back(hex4(b->addr));
    return run_ranging(s, std::format("ring {} {}", rounds, join(lst, ",")),
                       std::format("ranging all pairs of {} boards ({}), {} rounds", boards.size(),
                                   names_of(s, boards), rounds),
                       is_done('D', "ring"));
}

static std::vector<Board*> all_boards(Session& s) {
    std::vector<Board*> out;
    for (auto& b : s.roster) out.push_back(&b);
    return out;
}

static std::vector<Range> run_bench(Session& s, int rounds) {
    return run_ranging(s, std::format("mode bench {}", rounds),
                       std::format("bench calibration mode: all pairs of {} boards ({}), {} rounds",
                                   s.roster.size(), names_of(s, all_boards(s)), rounds),
                       is_done('M', "idle"));
}

static std::vector<Range> run_field(Session& s, int rounds) {
    auto tags = s.tags();
    std::string t = tags.empty() ? "" : std::format(" and {} tag(s)", tags.size());
    auto fixed = s.fixed();
    return run_ranging(s, std::format("mode field {}", rounds),
                       std::format("field calibration mode: {} fixed boards ({}){}, {} rounds", fixed.size(),
                                   names_of(s, fixed), t, rounds),
                       is_done('M', "idle"));
}

static void print_stats(Session& s, const PairStats& stats) {
    // n: the ranges in the mean; out: left out as spikes or blocked (the
    // blocked ones in brackets), see pair_stats.
    say(std::format("  {:<20} {:>5} {:>9} {:>9} {:>9} {:>9}", "pair", "n", "out", "mean (m)", "std (cm)", "rx-fp dB"));
    std::vector<std::pair<Pair, PairStat>> items(stats.begin(), stats.end());
    std::stable_sort(items.begin(), items.end(), [&](auto& a, auto& b) {
        return std::make_pair(s.name(a.first.first), s.name(a.first.second)) <
               std::make_pair(s.name(b.first.first), s.name(b.first.second));
    });
    for (auto& [p, st] : items) {
        bool flag = (!std::isnan(st.std) && st.std > 0.10) || st.nlos_db > 10;
        std::string out = st.blocked ? std::format("{} ({})", st.dropped, st.blocked) : std::to_string(st.dropped);
        say(std::format("  {:<20} {:>5} {:>9} {:>9.3f} {:>9.1f} {:>9.1f}{}", s.name(p.first) + "-" + s.name(p.second),
                        st.n, out, st.mean, st.std * 100, st.nlos_db, flag ? "  multipath?" : ""));
    }
}

static std::vector<Range> pooled(const std::vector<std::vector<Range>>& sessions) {
    std::vector<Range> all;
    for (auto& s : sessions) all.insert(all.end(), s.begin(), s.end());
    return all;
}

// --------------------------------------------------------------------------
// Calibration corrections
// --------------------------------------------------------------------------

double correction_m(const std::map<int, int>& delays, int a, int b) {
    auto get = [&](int x) {
        auto it = delays.find(x);
        return it == delays.end() ? ANT_DELAY_NOMINAL : it->second;
    };
    return M_PER_DTU * ((get(a) - ANT_DELAY_NOMINAL) + (get(b) - ANT_DELAY_NOMINAL));
}

bool calibrated(const Session& s) {
    for (auto& b : s.roster)
        if (b.delay != ANT_DELAY_NOMINAL) return true;
    return false;
}

// --------------------------------------------------------------------------
// bench: antenna-delay calibration
// --------------------------------------------------------------------------

static Vec3 parse_vec(const std::string& text, const std::string& what) {
    std::vector<double> v;
    for (auto& x : split(text, ',')) {
        double d;
        if (!parse_double(x, d)) {
            v.clear();
            break;
        }
        v.push_back(d);
    }
    if (v.empty() || v.size() > 3) throw Abort(what + ": expected x[,y[,z]] in metres, e.g. 2.0 or 2.0,1.5");
    v.resize(3, 0.0);
    return {v[0], v[1], v[2]};
}

// --pos / --anchor NAME=x[,y[,z]] -> {address: position}.
static std::map<int, Vec3> parse_named(Session& s, const std::vector<std::string>& items, const std::string& opt) {
    std::map<int, Vec3> out;
    for (auto& it : items) {
        auto eq = it.find('=');
        if (eq == std::string::npos) throw Abort(std::format("{} '{}': expected name=x[,y[,z]]", opt, it));
        out[s.board(it.substr(0, eq)).addr] = parse_vec(it.substr(eq + 1), std::format("{} '{}'", opt, it));
    }
    return out;
}

// Known distances: every pair of boards with a --pos, then --dist.
static std::map<Pair, double> parse_dists(Session& s, const std::vector<std::string>& items,
                                          const std::map<int, Vec3>& pos = {}) {
    std::map<Pair, double> out;
    for (auto& [a, pa] : pos)
        for (auto& [b, pb] : pos)
            if (a < b) out[{a, b}] = dist(pa, pb);
    for (auto& it : items) {
        auto bad = [&] { return Abort(std::format("--dist '{}': expected name-name=metres, e.g. hub-anchor=2.000", it)); };
        auto parts = split(it, '=');
        if (parts.size() != 2) throw bad();
        auto names = split(parts[0], '-');
        double d;
        if (names.size() != 2 || !parse_double(parts[1], d)) throw bad();
        Board& ba = s.board(names[0]);
        Board& bb = s.board(names[1]);
        out[{std::min(ba.addr, bb.addr), std::max(ba.addr, bb.addr)}] = d;
    }
    return out;
}

// Range-offset prior per board from its factory (OTP) delay.
static Prior priors(const std::vector<Board>& boards, double sigma) {
    Prior out;
    for (auto& b : boards) {
        auto fac = b.factory_delay();
        out[b.addr] = fac ? std::make_pair(M_PER_DTU * (*fac - b.delay), sigma) : std::make_pair(0.0, 0.30);
    }
    return out;
}

// Store antenna delays on the boards (0 clears a board's calibration).
static void apply_delays(Session& s, const std::vector<std::pair<int, int>>& updates) {
    long long cal_id = std::stoll(local_time("%Y%m%d"));
    for (auto& [addr, d] : updates) {
        Board* b = nullptr;
        for (auto& x : s.roster)
            if (x.addr == addr) b = &x;
        auto msgs = s.run(std::format("setcal {:04x} {} {}", addr, d, d ? cal_id : 0), is_done('C'), 3.0);
        const Simple* res = nullptr;
        for (auto& m : msgs)
            if (auto c = as_simple(m, 'C')) res = c;
        int rc = res && res->fields.size() > 1 ? to_int(res->fields[1]) : -1;
        int in_use = res && res->fields.size() > 2 ? to_int(res->fields[2]) : 0;
        if (rc != 0) {
            warn(std::format("{}: storing the delay failed ({})", s.name(b->addr), rc));
        } else {
            b->delay = in_use;
            b->cal_id = d ? cal_id : 0;
            say(std::format("  {}: {} {}{}", s.name(b->addr), d ? "stored" : "cleared, now", in_use,
                            d ? std::format(" (cal_id {})", cal_id) : ""));
        }
    }
    s.save_roster();
}

// Links for the layout solver. Fixed boards keep one position across
// sessions; a tag gets a new position in each session (it may have moved).
// `only` limits the boards; `uncorrected` puts the antenna-delay corrections
// back, as if the boards were not bench-calibrated.
static std::vector<LayoutLink> session_links(Session& s, const std::vector<std::vector<Range>>& sessions,
                                             const std::optional<std::set<int>>& only = std::nullopt,
                                             bool uncorrected = false) {
    std::map<int, std::string> roles;
    for (auto& b : s.roster) roles[b.addr] = b.role;
    auto is_tag = [&](int a) {
        auto it = roles.find(a);
        return it != roles.end() && it->second == "tag";
    };
    auto delays = s.delays();
    std::vector<LayoutLink> links;
    for (size_t k = 0; k < sessions.size(); ++k) {
        for (auto& [p, st] : pair_stats(sessions[k])) {
            int a = p.first, c = p.second;
            if (only && (!only->count(a) || !only->count(c))) continue;
            Node ka = is_tag(a) ? Node(static_cast<int>(k), a) : Node(a);
            Node kc = is_tag(c) ? Node(static_cast<int>(k), c) : Node(c);
            double mean = st.mean + (uncorrected ? correction_m(delays, a, c) : 0.0);
            links.push_back({ka, kc, a, c, mean, st.var_mean() + 0.02 * 0.02});
        }
    }
    return links;
}

static std::vector<std::vector<Range>> load_sessions(const std::vector<std::string>& files) {
    std::vector<std::vector<Range>> sessions;
    size_t n = 0;
    for (auto& p : files) {
        sessions.push_back(read_ranges(p));
        n += sessions.back().size();
    }
    say(std::format("using {} ranges from {} file(s)", n, sessions.size()));
    return sessions;
}

std::optional<DelayResult> cmd_bench(Session& s, const Args& args) {
    identify_briefly(s);
    if (s.roster.size() < 2) throw Abort("bench calibration needs the hub and at least one identified board");
    if (args.clear) {
        say(std::format("\nclearing the stored antenna delays (back to the nominal {}):", ANT_DELAY_NOMINAL));
        std::vector<std::pair<int, int>> zero;
        for (auto& b : s.roster) zero.emplace_back(b.addr, 0);
        apply_delays(s, zero);
        return std::nullopt;
    }
    auto known = parse_dists(s, args.dist, parse_named(s, args.pos, "--pos"));
    if (known.empty() && !args.self_cal) {
        std::vector<std::string> eg;
        for (size_t i = 0; i < s.roster.size(); ++i)
            eg.push_back(std::format("--pos {}={}{}", s.roster[i].name, i, i % 2 ? ",0.5" : ""));
        throw Abort(std::format(
            "bench calibration needs tape-measured positions. Lay a tape on the floor or a long table, the hub "
            "flat at 0, the other boards flat about 1 m apart, every other one 0.5 m to the left of the tape so "
            "none lies between two others, all the same way up. Then give each board's mark and offset in "
            "metres, e.g. {}. --dist A-B=M gives a single distance instead. (--self solves without a tape, but "
            "needs many boards and is much less certain.)",
            join(eg, " ")));
    }
    std::vector<std::vector<Range>> sessions;
    if (!args.data.empty())
        sessions = load_sessions(args.data);
    else
        sessions.push_back(run_bench(s, args.rounds));
    Prior prior = priors(s.roster, args.prior_sigma);
    auto pstats = pair_stats(pooled(sessions));
    print_stats(s, pstats);

    std::optional<DelayResult> res;
    std::map<int, double> b, sig;
    if (!known.empty()) {
        res = solve_delays(pstats, known, prior);
        b = res->b;
        sig = res->sigma;
        std::string spare = res->spare >= 0 ? std::format("{} spare equation(s)", res->spare)
                                            : std::format("{} fewer equations than boards", -res->spare);
        say(std::format("\nantenna delays from {} tape-measured distance(s) ({}; the factory value fills the rest)",
                        res->used.size(), spare));
        // Each pair: the tape, the range now, and the range once the new delays are in.
        say(std::format("  {:<20} {:>9} {:>10} {:>10} {:>9}", "pair", "tape (m)", "now (m)", "after (m)", "off (cm)"));
        for (auto& [p, e] : res->residual) {
            double now_m = pstats.at(p).mean;
            double after = now_m - res->b.at(p.first) - res->b.at(p.second);
            say(std::format("  {:<20} {:>9.3f} {:>10.3f} {:>10.3f} {:>+9.1f}", s.name(p.first) + "-" + s.name(p.second),
                            known.at(p), now_m, after, e * 100));
        }
        std::vector<std::string> untied;
        for (auto& bd : s.roster) {
            bool tied = false;
            for (auto& p : res->used) tied = tied || p.first == bd.addr || p.second == bd.addr;
            if (!tied) untied.push_back(s.name(bd.addr));
        }
        if (!untied.empty())
            warn(std::format("no tape-measured distance for {}: keeps its factory delay", join(untied, ", ")));
        for (auto& [p, why] : res->dropped)
            warn(std::format("{}-{} not used: {}", s.name(p.first), s.name(p.second), why));
        if (res->spare < 0)
            warn("fewer measured distances than boards: the delays are not all determined. Give every board a "
                 "--pos (then every pair is a measured distance).");
        else if (res->spare == 0)
            warn("no spare distances, so a blocked or reflected pair cannot be found: give three or more boards "
                 "a --pos");
    } else {
        int dim = pick_dim(s, args.dim);
        say(std::format("\nno --pos or --dist given: self-calibration of delays and layout together, in {}",
                        dim_name(dim)));
        LayoutResult lay;
        try {
            std::vector<Node> order;
            for (auto f : s.fixed()) order.push_back(Node(f->addr));
            LayoutOptions o;
            o.name = [&](int a) { return s.name(a); };
            o.dim = dim;
            o.estimate_delays = true;
            o.prior = prior;
            o.side = args.side;
            lay = solve_layout(session_links(s, sessions), order, {}, o);
        } catch (const SolveError& e) {
            throw Abort(std::format("bench: {}", e.what()));
        }
        b = lay.b;
        sig = lay.sigma_b;
        for (auto& note : lay.notes) warn(note);
        say(std::format("  layout fit rms {:.1f} cm, {} links, {} unknowns", lay.rms * 100, lay.links, lay.unknowns));
    }

    std::vector<std::pair<int, int>> updates;
    say(std::format("\n  {:<9} {:>6} {:>12} {:>6} {:>6}", "board", "delay", "offset (cm)", "+-", "new"));
    for (auto& bd : s.roster) {
        if (!b.count(bd.addr)) continue;
        int nd = static_cast<int>(std::nearbyint(bd.delay + b[bd.addr] / M_PER_DTU));
        nd = std::clamp(nd, ANT_DELAY_MIN, ANT_DELAY_MAX);
        updates.emplace_back(bd.addr, nd);
        double sg = sig.count(bd.addr) ? sig[bd.addr] : NaN;
        say(std::format("  {:<9} {:>6} {:>12.1f} {:>6.1f} {:>6}", s.name(bd.addr), bd.delay, b[bd.addr] * 100, sg * 100, nd));
    }
    Json result = Json::object();
    result["time"] = local_time("%Y-%m-%d %H:%M:%S");
    Json jk = Json::object();
    for (auto& [p, d] : known) jk[s.key(p.first) + "-" + s.key(p.second)] = d;
    result["known"] = jk;
    Json jb = Json::object();
    for (auto& [a, nd] : updates) {
        Json e = Json::object();
        e["addr"] = hex4(a);
        e["offset_m"] = b[a];
        e["sigma_m"] = sig.count(a) ? Json(sig[a]) : Json();
        e["new_delay"] = nd;
        jb[s.key(a)] = e;
    }
    result["boards"] = jb;
    for (auto& p : {s.run_dir / "calibration.json", s.out / "calibration.json"}) write_text(p, result.dump(2));
    if (args.dry_run) {
        say("\n--dry-run: nothing stored");
    } else {
        say("\nstoring the new delays on the boards:");
        apply_delays(s, updates);
        if (load_layout(s)) say("the antenna delays changed: run `field` again before tracking");
        say("check with: istcal ring  (pair means should now match the true distances)");
    }
    return res;
}

// --------------------------------------------------------------------------
// field: fixed-board positions
// --------------------------------------------------------------------------

static std::map<int, double> parse_heights(Session& s, const std::vector<std::string>& items) {
    std::map<int, double> out;
    for (auto& it : items) {
        auto parts = split(it, '=');
        double v;
        if (parts.size() != 2 || !parse_double(parts[1], v)) throw Abort(std::format("--z '{}': expected name=metres", it));
        out[s.board(parts[0]).addr] = v;
    }
    return out;
}

std::optional<Json> load_layout(const Session& s) {
    fs::path p = s.out / "layout.json";
    if (!fs::exists(p)) return std::nullopt;
    Json data;
    try {
        data = Json::parse(read_text(p));
    } catch (const std::exception& e) {
        warn(std::format("{} is unreadable ({}): ignored", p.string(), e.what()));
        return std::nullopt;
    }
    if (!data.contains("dim")) data["dim"] = 2;
    return data;
}

// The fixed boards in frame order: the hub, then the anchors (the first on
// +x, the second on the y side, the third above). --x-anchor, --y-anchor and
// --order pick which anchors come first; the rest follow by address.
static std::vector<Board*> frame_order(Session& s, const Args& args) {
    std::vector<std::string> names;
    if (!args.x_anchor.empty()) names.push_back(args.x_anchor);
    if (!args.y_anchor.empty()) {
        if (names.empty()) {
            // The y anchor alone: the x anchor stays the default one.
            for (auto b : s.anchors())
                if (b != &s.board(args.y_anchor)) {
                    names.push_back(b->name);
                    break;
                }
        }
        names.push_back(args.y_anchor);
    }
    for (auto& n : args.order)
        if (std::find(names.begin(), names.end(), s.board(n).name) == names.end()) names.push_back(s.board(n).name);
    auto fixed = s.fixed();
    if (names.empty()) return fixed;
    std::vector<Board*> first;
    for (auto& n : names) {
        Board* b = &s.board(n);
        if (b->role != "anchor") throw Abort(std::format("the axes are set by anchors; {} is a {}", s.name(b->addr), b->role));
        if (std::find(first.begin(), first.end(), b) != first.end())
            throw Abort(std::format("{} cannot set both the x axis and the y side", s.name(b->addr)));
        first.push_back(b);
    }
    std::vector<Board*> out;
    if (!fixed.empty()) out.push_back(fixed[0]);
    out.insert(out.end(), first.begin(), first.end());
    for (size_t i = 1; i < fixed.size(); ++i)
        if (std::find(first.begin(), first.end(), fixed[i]) == first.end()) out.push_back(fixed[i]);
    return out;
}

static std::string off_line_note(double off) {
    // Near the line that distance is the square root of a small difference of
    // squared ranges, so a few centimetres of range noise show up as a few
    // decimetres: only a large value means something.
    if (std::isnan(off) || std::abs(off) < 0.5) return "";
    if (off > 0) return std::format(", fits {:.1f} m off the line (or the ranges read long)", off);
    return std::format(", ranges {:.1f} m short of reaching the line", -off);
}

// The flat layout as a LayoutResult, so both layouts share the reporting.
static LayoutResult plane_layout(Session& s, const std::vector<std::vector<Range>>& sessions,
                                 const std::vector<Board*>& fixed, const std::map<Pair, double>& tape, int side,
                                 int dim, bool uncorrected, std::map<Pair, double>* measured) {
    std::set<int> only;
    std::vector<int> order;
    for (auto b : fixed) {
        only.insert(b->addr);
        order.push_back(b->addr);
    }
    std::map<Pair, std::vector<std::pair<double, double>>> per;  // several sessions: pooled by weight
    for (auto& ln : session_links(s, sessions, only, uncorrected))
        per[{std::min(ln.ba, ln.bb), std::max(ln.ba, ln.bb)}].emplace_back(ln.mean, ln.var);
    std::map<Pair, PlaneLink> links;
    for (auto& [p, v] : per) {
        double w = 0, m = 0;
        for (auto& [mean, var] : v) w += 1 / var, m += mean / var;
        links[p] = {m / w, 1 / w};
    }
    if (measured)
        for (auto& [p, l] : links) (*measured)[p] = l.mean;
    for (auto& [p, d] : tape) links[p] = {d, 0.01 * 0.01};  // held in the fit
    if (links.empty()) throw Abort("no ranges between the fixed boards: check that they see each other");
    PlaneResult pr;
    try {
        pr = solve_plane(links, order, side, [&](int a) { return s.name(a); });
    } catch (const SolveError& e) {
        throw Abort(std::format("field: {}", e.what()));
    }
    LayoutResult lay;
    for (auto& [a, p] : pr.pos) lay.pos[Node(a)] = p;
    for (auto& [p, e] : pr.residual) lay.residual.emplace_back(Node(p.first), Node(p.second), e);
    lay.links = pr.links;
    lay.unknowns = pr.unknowns;
    lay.rms = pr.rms;
    lay.notes = pr.notes;
    lay.dim = dim;
    return lay;
}

std::map<std::string, Vec3> cmd_field(Session& s, const Args& args) {
    identify_briefly(s);
    auto fixed = frame_order(s, args);
    if (args.clear) {
        say("\nclearing the stored positions:");
        for (auto b : fixed) {
            s.run(std::format("setpos {:04x} 0 0 0 4", b->addr), is_done('P'), 3.0);
            b->has_pos = false;
            say(std::format("  {}: cleared", s.name(b->addr)));
        }
        s.save_roster();
        fs::remove(s.out / "layout.json");
        return {};
    }
    if (fixed.size() < 2) throw Abort("field calibration needs the hub and at least one identified anchor");
    // flat: the hub and anchors lie in one plane, placed from their ranges to
    // each other alone (tags are only a check); tracking in 2D unless --dim 3.
    // 3d: anchors at different heights, solved in up to three dimensions.
    const bool flat = args.layout != "3d";
    int dim = pick_dim(s, args.dim);
    if (flat && !args.dim) dim = std::min(dim, 2);
    if (flat && !args.z.empty()) warn("--z is for --layout 3d: in a flat layout every fixed board is at height 0");
    // On a line a tag only helps if it really is on the line; anywhere else it
    // would stretch the result, so it is left out unless the operator says so.
    // The flat solver places the fixed boards from their own ranges only, so a
    // run that uses the tags' ranges goes through the general one.
    bool use_tags = !s.tags().empty() && !args.fixed_only && (dim == 1 ? args.tags_on_line : !flat);
    const bool plane = flat && !use_tags;
    std::vector<std::vector<Range>> sessions;
    if (!args.data.empty())
        sessions = load_sessions(args.data);
    else if (args.fixed_only)
        sessions.push_back(run_ring(s, fixed, args.rounds));
    else
        sessions.push_back(run_field(s, args.rounds));
    auto stats = pair_stats(pooled(sessions));
    print_stats(s, stats);
    auto heights = flat ? std::map<int, double>{} : parse_heights(s, args.z);
    auto known_pairs = parse_dists(s, args.dist);
    std::optional<std::set<int>> only;
    if (!use_tags) {
        only.emplace();
        for (auto b : fixed) only->insert(b->addr);
    }
    std::map<int, std::string> roles;
    for (auto& b : s.roster) roles[b.addr] = b.role;
    std::vector<Node> order;
    for (auto b : fixed) order.push_back(Node(b->addr));

    std::map<Pair, double> measured;
    auto solve = [&](bool uncorrected) {
        if (plane) return plane_layout(s, sessions, fixed, known_pairs, args.side, dim, uncorrected,
                                      uncorrected ? nullptr : &measured);
        auto links = session_links(s, sessions, only, uncorrected);
        if (links.empty()) throw Abort("no ranges between the fixed boards: check that they see each other");
        std::map<Node, double> hz, hint;
        for (auto& ln : links) {
            for (auto [key, addr] : {std::make_pair(ln.a, ln.ba), std::make_pair(ln.b, ln.bb)}) {
                auto r = roles.find(addr);
                if (heights.count(addr)) {
                    hz[key] = heights[addr];
                } else if (r == roles.end() || r->second == "tag") {
                    // A tag's height: fixed in 2D, a starting value in 3D.
                    if (dim == 2) hz[key] = args.tag_z;
                    hint[key] = args.tag_z;
                }
            }
        }
        LayoutOptions o;
        o.name = [&](int a) { return s.name(a); };
        o.dim = dim;
        for (auto& [p, d] : known_pairs) o.known[{Node(p.first), Node(p.second)}] = d;
        o.side = args.side;
        o.up = args.up;
        o.z_hint = hint;
        try {
            return solve_layout(links, order, hz, o);
        } catch (const SolveError& e) {
            throw Abort(std::format("field: {}", e.what()));
        }
    };

    LayoutResult lay = solve(false);
    bool have_raw = calibrated(s);
    LayoutResult raw = have_raw ? solve(true) : lay;
    for (auto& note : lay.notes) warn(note);
    auto nth = [&](size_t i) { return s.name(fixed[std::min(i, fixed.size() - 1)]->addr); };
    std::string sidey = std::format("{}y side", args.side > 0 ? "+" : "-");
    std::string conv;
    if (flat)
        conv = fixed.size() > 2 ? std::format("{} on +x, {} on the {}, all flat", s.name(fixed[1]->addr), s.name(fixed[2]->addr), sidey)
                                : std::format("{} on +x", s.name(fixed[1]->addr));
    else if (dim == 1)
        conv = std::format("{} on +x", s.name(fixed[1]->addr));
    else if (dim == 2)
        conv = std::format("{} on +x, {} on the {}", s.name(fixed[1]->addr), nth(2), sidey);
    else
        conv = std::format("{} on +x, {} on the {}, {} {}", s.name(fixed[1]->addr), nth(2), sidey, nth(3),
                           args.up > 0 ? "above" : "below");
    say(std::format("\nfield calibration ({} layout, tracking in {}): fit rms {:.1f} cm over {} links ({:+d} spare); "
                    "hub at the origin, {}",
                    flat ? "flat" : "3d", dim_name(dim), lay.rms * 100, lay.links, lay.spare(), conv));
    if (lay.spare() <= 0)
        say("  (no spare ranges: the fit cannot show a bad range. A tape-measured distance or a tag in "
            "range adds a check.)");

    auto residual = lay.residual;
    std::stable_sort(residual.begin(), residual.end(),
                     [](auto& x, auto& y) { return std::abs(std::get<2>(x)) > std::abs(std::get<2>(y)); });
    if (plane) {
        // Every pair of fixed boards: what was measured and what the layout gives.
        say(std::format("\n  {:<20} {:>10} {:>10} {:>9}", "pair", "range (m)", "layout (m)", "off (cm)"));
        for (auto& [a, b, e] : residual) {
            Pair p{std::min(a.addr, b.addr), std::max(a.addr, b.addr)};
            double m = measured.count(p) ? measured[p] : NaN;
            say(std::format("  {:<20} {:>10.3f} {:>10.3f} {:>+9.1f}{}", s.name(a.addr) + "-" + s.name(b.addr), m,
                            dist(lay.pos.at(a), lay.pos.at(b)), e * 100,
                            known_pairs.count(p) ? "  (tape)" : std::abs(e) > 0.05 ? "  check" : ""));
        }
    } else {
        for (size_t i = 0; i < std::min<size_t>(3, residual.size()); ++i) {
            auto& [a, b, e] = residual[i];
            say(std::format("  residual {}-{}: {:+.1f} cm", s.name(a.addr), s.name(b.addr), e * 100));
        }
    }
    std::map<std::string, Vec3> out;
    std::vector<std::string> head;
    for (int i = 0; i < 3; ++i) head.push_back(std::format("{:>8}", std::string(1, AXES[i]) + " (m)"));
    say(std::format("\n  {:<9} {}", "board", join(head, "  ")));
    for (auto b : fixed) {
        Vec3 p = lay.pos.at(Node(b->addr));
        out[b->name] = p;
        say(std::format("  {:<9} {:>8.3f}  {:>8.3f}  {:>8.3f}", s.name(b->addr), p[0], p[1], p[2]));
    }
    if (have_raw) {
        double shift = 0;
        for (auto b : fixed) shift = std::max(shift, dist(lay.pos.at(Node(b->addr)), raw.pos.at(Node(b->addr))));
        say(std::format("  (without the antenna-delay corrections the layout would differ by up to {:.1f} cm)",
                        shift * 100));
    }

    // Where each tag stood: a check against a known mark.
    if (sessions.size() == 1) {
        for (auto t : s.tags()) {
            std::vector<Vec3> anc;
            std::vector<double> rng;
            for (auto f : fixed) {
                Pair key{std::min(t->addr, f->addr), std::max(t->addr, f->addr)};
                if (!stats.count(key)) continue;
                anc.push_back(lay.pos.at(Node(f->addr)));
                rng.push_back(stats.at(key).mean);
            }
            double tz = heights.count(t->addr) ? heights[t->addr] : args.tag_z;
            // As in track: over a level plane in 2D the height is solved, not assumed.
            auto fx = dim == 2 && anc.size() >= 3 && level_plane(anc) ? fix_plane(anc, rng) : fix_position(anc, rng, dim, tz);
            if (!fx) continue;
            std::vector<std::string> parts;
            for (int i = 0; i < std::max(dim, 1); ++i) parts.push_back(std::format("{} {:.3f}", AXES[i], fx->pos[i]));
            say(std::format("  {} stood at {}  (fit rms {:.1f} cm{})", s.name(t->addr), join(parts, "  "), fx->rms * 100,
                            dim == 1 ? off_line_note(fx->off) : ""));
        }
    }

    Json data = Json::object();
    data["time"] = local_time("%Y-%m-%d %H:%M:%S");
    data["dim"] = dim;
    data["layout"] = flat ? "flat" : "3d";
    if (fixed.size() > 1) data["x_anchor"] = fixed[1]->name;
    if (fixed.size() > 2) {
        data["y_anchor"] = fixed[2]->name;
        data["side"] = args.side;
    }
    data["rms_m"] = lay.rms;
    Json jd = Json::object();
    for (auto& [a, d] : s.delays()) jd[hex4(a)] = d;
    data["delays"] = jd;
    Json jb = Json::object();
    for (auto b : fixed) {
        Json e = Json::object();
        e["addr"] = hex4(b->addr);
        e["pos_m"] = vec_json(lay.pos.at(Node(b->addr)));
        e["raw_pos_m"] = vec_json(raw.pos.at(Node(b->addr)));
        jb[b->name] = e;
    }
    data["boards"] = jb;
    if (args.dry_run) {
        write_text(s.run_dir / "layout.json", data.dump(2));
        say("\n--dry-run: positions not stored");
        return out;
    }
    for (auto& p : {s.run_dir / "layout.json", s.out / "layout.json"}) write_text(p, data.dump(2));
    say("\nstoring positions on the fixed boards:");
    for (auto b : fixed) {
        Vec3 v = out[b->name];
        int x = static_cast<int>(std::nearbyint(v[0] * 1000));
        int y = static_cast<int>(std::nearbyint(v[1] * 1000));
        int zz = static_cast<int>(std::nearbyint(v[2] * 1000));
        auto msgs = s.run(std::format("setpos {:04x} {} {} {} 1", b->addr, x, y, zz), is_done('P'), 3.0);
        int rc = -1;
        for (auto& m : msgs)
            if (auto p = as_simple(m, 'P'); p && p->fields.size() > 1) rc = to_int(p->fields[1]);
        if (rc) {
            warn(std::format("{}: storing the position failed ({})", s.name(b->addr), rc));
        } else {
            b->has_pos = true;
            b->pos_mm = {x, y, zz};
            say(std::format("  {}: {} {} {} mm", s.name(b->addr), x, y, zz));
        }
    }
    s.save_roster();
    return out;
}

// --------------------------------------------------------------------------
// track
// --------------------------------------------------------------------------

namespace {

using Places = FixedPositions;

// Positions of the fixed boards for tracking. Positions given by hand
// (--anchor) win, then the saved field calibration, then what the boards
// themselves have stored.
Places anchor_positions(Session& s, const std::map<int, Vec3>& manual, bool quiet = false) {
    Places r;
    std::vector<std::string> source;
    auto lay = load_layout(s);
    std::set<int> known;
    for (auto b : s.fixed()) known.insert(b->addr);
    if (lay) {
        r.dim = static_cast<int>(lay->at("dim").as_int());
        for (auto& [name, d] : lay->at("boards").items()) {
            int a = to_int(d.at("addr").as_string(), 16);
            if (!known.count(a)) continue;
            r.on[a] = json_vec(d.at("pos_m"));
            r.off[a] = json_vec(d.contains("raw_pos_m") ? d.at("raw_pos_m") : d.at("pos_m"));
        }
        if (!r.on.empty()) {
            source.push_back("field calibration");
            auto nowd = s.delays();
            bool changed = false;
            if (lay->contains("delays"))
                for (auto& [a, v] : lay->at("delays").items()) {
                    int addr = to_int(a, 16);
                    if (nowd.count(addr) && nowd[addr] != v.as_int()) changed = true;
                }
            if (changed && !quiet) warn("the antenna delays changed since the field calibration: run `field` again");
        }
    }
    bool stored = false;
    for (auto b : s.fixed()) {
        if (r.on.count(b->addr) || !b->has_pos) continue;
        Vec3 p{b->pos_mm[0] / 1000.0, b->pos_mm[1] / 1000.0, b->pos_mm[2] / 1000.0};
        r.on[b->addr] = r.off[b->addr] = p;
        stored = true;
    }
    if (stored) source.push_back("positions stored on the boards");
    for (auto& [a, p] : manual) r.on[a] = r.off[a] = p;
    if (!manual.empty()) {
        source.push_back("--anchor");
        int h = s.hub().addr;
        if (!r.on.count(h)) r.on[h] = r.off[h] = {0.0, 0.0, 0.0};
    }
    r.source = source.empty() ? "none" : join(source, " + ");
    return r;
}

struct Estimate {
    Vec3 pos;
    std::string method;
    double rms, off;
    int n = 0;  // ranges accepted into this estimate; 0: the position is only the filter's guess
};

// Positions of one tag from its ranges, cycle by cycle. `plane`: 2D over
// fixed boards in one level plane, so the tag's height is solved and dropped
// (fix_plane, Ekf::free_height) instead of being held at z.
class Tracker {
public:
    Tracker(int dim, double z, bool use_ekf, bool plane = false)
        : dim_(dim), z_(z), use_ekf_(use_ekf), plane_(plane && dim == 2) {}

    std::optional<Estimate> step(double t, const std::vector<Vec3>& anchors, const std::vector<double>& ranges) {
        double dt = last_t_ ? t - *last_t_ : 0.0;
        last_t_ = t;
        if (ekf_) {
            Ekf& k = *ekf_;
            k.predict(dt);
            double off = NaN;
            std::string method;
            int used = 0;
            if (dim_ == 1) {
                auto fx = fix_position(anchors, ranges, 1);
                if (fx) {
                    off = fx->off;
                    used = k.update_axis(0, fx->pos[0], fx->gain * RANGE_SIGMA * RANGE_SIGMA) ? 1 : 0;
                }
                method = std::format("ekf {}/1", used);
            } else {
                for (size_t i = 0; i < anchors.size(); ++i) used += k.update(anchors[i], ranges[i], z_) ? 1 : 0;
                method = std::format("ekf {}/{}", used, ranges.size());
            }
            Vec3 pos = k.position(z_);
            if (k.rejected > 6) ekf_.reset();  // lost: start again from a fresh fix
            prev_ = pos;
            return Estimate{pos, method, NaN, off, used};
        }
        auto fx = plane_ ? fix_plane(anchors, ranges, prev_) : fix_position(anchors, ranges, dim_, z_, prev_);
        if (!fx) return std::nullopt;
        if (use_ekf_) {
            ekf_.emplace(std::vector<double>(fx->pos.begin(), fx->pos.end()), dim_, 2.0, RANGE_SIGMA);
            if (plane_) ekf_->free_height(anchors[0][2], fx->pos[2] - anchors[0][2]);
        }
        prev_ = fx->pos;
        return Estimate{fx->pos, "fix", fx->rms, dim_ == 1 ? fx->off : NaN, fx->n};
    }

private:
    int dim_;
    double z_;
    bool use_ekf_;
    bool plane_;
    std::optional<Ekf> ekf_;
    std::optional<Vec3> prev_;
    std::optional<double> last_t_;
};

std::string fmt_pos(const Vec3& pos, int dim) {
    std::vector<std::string> parts;
    for (int i = 0; i < dim; ++i) parts.push_back(std::format("{} {:7.3f}", AXES[i], pos[i]));
    return join(parts, "  ");
}

double dist_dim(const Vec3& a, const Vec3& b, int dim) {
    double s = 0;
    for (int i = 0; i < dim; ++i) s += (a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(s);
}

}  // namespace

std::optional<Target> GuideRun::target(Session& s, int tag) {
    if (!s.guide_enabled) return std::nullopt;
    auto scene = s.scenes.selected();
    if (!scene) return std::nullopt;
    for (auto& b : s.roster)
        if (b.addr == tag) return b.hwid.empty() ? std::nullopt : s.scenes.target_for(*scene, b.hwid);
    return std::nullopt;
}

bool GuideRun::placing(Session& s, int tag) const {
    if (!target(s, tag)) return false;
    auto it = off_mark_.find(tag);
    return it == off_mark_.end() || it->second;
}

void GuideRun::step(Session& s, int tag, double t_now, int dim, bool own) {
    auto tgt = target(s, tag);
    if (!tgt) {
        off_mark_.erase(tag);
        axis_.erase(tag);
        s.marked_left.erase(tag);  // "mark recorded" only for a mark that is in the file
        if (had_.erase(tag)) snap_[tag] = 2;
        if (!own) return;
        auto sn = snap_.find(tag);
        if (sn != snap_.end() && sn->second > 0) {
            --sn->second;
            send(s, tag, 0x00, t_now);
        } else {
            last_.erase(tag);
            sent_.erase(tag);
        }
        return;
    }
    had_.insert(tag);
    snap_.erase(tag);
    auto fx = s.last_fix.find(tag);
    // One dimension cannot see y: a mark is not judged, and dark must never mean "I cannot tell".
    bool trusted = dim >= 2 && fx != s.last_fix.end() && fix_trusted(fx->second, t_now, s.fix_stale_after(tag));
    if (!own && trusted) return;
    uint8_t byte;
    if (!trusted) {
        axis_[tag] = AxisState{};  // no stale hysteresis across a gap in the fix
        off_mark_[tag] = true;
        byte = GUIDE_LOST;
    } else {
        double tol = clamp_tolerance(tgt->tolerance);
        const Vec3& p = fx->second.pos;
        double ex = tgt->x - p[0];                         // target minus fix
        double ey = dim >= 2 ? tgt->y - p[1] : 0.0;  // one dimension cannot see y
        byte = guide_byte(ex, ey, tol, axis_[tag]);
        off_mark_[tag] = !on_mark(ex, ey, tol);  // not "byte == 0": a dark axis stays dark in the band
    }
    bool force = false;  // a packet can be dropped and the hub keeps only the latest byte
    if (own)
        if (auto m = s.marked_left.find(tag); m != s.marked_left.end() && m->second > 0) {
            --m->second;
            byte = GUIDE_MARKED;
            force = true;
        }
    auto last = last_.find(tag);
    if (!force && last != last_.end() && last->second == byte && t_now - sent_[tag] < 1.0 - 1e-6) return;
    send(s, tag, byte, t_now);
}

void GuideRun::send(Session& s, int tag, uint8_t byte, double t_now) {
    last_[tag] = byte;
    sent_[tag] = t_now;
    try {
        s.link->send(std::format("guide {:04x} {:02x}", tag, byte));
    } catch (const LinkError&) {
    }
}

bool fix_trusted(const TagFix& f, double now, double stale_after) {
    // A diverged filter can give a position that is not a number; nobody steers by that, nobody records it.
    return f.n > 0 && now - f.t <= stale_after && std::isfinite(f.pos[0]) && std::isfinite(f.pos[1]);
}

double fix_stale_limit(const std::map<int, bool>& gating, const std::map<int, bool>& moving, int addr) {
    auto g = gating.find(addr);
    auto mv = moving.find(addr);
    bool still_gated = g != gating.end() && g->second && mv != moving.end() && !mv->second;
    return still_gated ? FIX_STILL_PERIOD_S + FIX_STALE_S : FIX_STALE_S;
}

double Session::fix_stale_after(int addr) const { return fix_stale_limit(hub_gating, hub_moving, addr); }

void Session::request_capture(int addr) {
    std::lock_guard lk(capture_mu_);
    capture_q_.push_back(addr);
}

void Session::run_capture_requests() {
    while (true) {
        int addr;
        {
            std::lock_guard lk(capture_mu_);
            if (capture_q_.empty()) return;
            addr = capture_q_.front();
            capture_q_.pop_front();
        }
        // The window's Capture does what the tag's button does, and obeys the same mode.
        if (mark_mode != MarkMode::Record) {
            std::string who = name(addr);
            const std::string why = "the window is in Track mode: switch to Record to record a mark";
            warn(std::format("{}: mark not recorded: {}", who, why));
            if (on_capture) on_capture(CaptureEvent{addr, false, who, scenes.selected().value_or(""), 0, 0, why});
            continue;
        }
        capture_mark(*this, addr);
    }
}

// The frame the targets are coordinates in: the field calibration's layout and
// the antenna delays it was made with.
FrameStamp current_frame(Session& s) {
    FrameStamp f;
    for (auto& b : s.roster)
        if (b.role == "hub") f.cal_id = b.cal_id;
    if (auto lay = load_layout(s)) {
        if (lay->contains("time")) f.layout_time = lay->at("time").as_string();
        if (lay->contains("rms_m")) f.rms_m = lay->at("rms_m").as_double();
    }
    return f;
}

std::string frame_moved_message(const std::string& why) {
    return std::format("{}: guiding anyway, but check the marks, or run `field` again and record them afresh", why);
}

bool capture_mark(Session& s, int addr) {
    std::string who = s.name(addr);
    auto scene = s.scenes.selected();
    auto refuse = [&](const std::string& why) {
        warn(std::format("{}: mark not recorded: {}", who, why));
        if (s.on_capture) s.on_capture(CaptureEvent{addr, false, who, scene.value_or(""), 0, 0, why});
        return false;
    };
    if (!scene) return refuse("no scene is selected");
    if (!s.scenes.loaded()) return refuse("the scenes file could not be read, so nothing can be saved to it");
    std::string hwid;
    for (auto& b : s.roster)
        if (b.addr == addr) hwid = b.hwid;
    if (hwid.empty()) return refuse("the board has no hardware ID yet");
    auto fx = s.last_fix.find(addr);
    if (fx == s.last_fix.end())
        return refuse("no current position for it (tracking, with positions for the fixed boards, gives one)");
    // By the wall clock: tracking time freezes with the hub's cycle counter when it goes quiet.
    if (!fix_trusted(TagFix{fx->second.pos, fx->second.wall, fx->second.n}, now(), s.fix_stale_after(addr)))
        return refuse(fx->second.n > 0 ? "its position is stale" : "its position rests on no accepted range");
    if (s.track_dim == 1)
        return refuse("this run is one-dimensional, so there is no y to record (guidance is two-dimensional)");
    if (s.track_uncorrected)
        return refuse("this run's positions are WITHOUT the calibration corrections (--cal off), so a mark taken "
                      "from them would be wrong in the corrected frame");
    Target t = s.scenes.target_for(*scene, hwid).value_or(Target{});  // keeps a tolerance already set
    t.hwid = hwid;
    t.name = who;
    t.x = fx->second.pos[0];
    t.y = fx->second.pos[1];
    if (!s.scenes.frame()) s.scenes.stamp(current_frame(s));
    try {
        s.scenes.set_target(*scene, t);
    } catch (const Abort&) {
        return refuse(std::format("the mark could not be saved to {}", s.scenes.path().string()));
    }
    s.marked_left[addr] = 3;
    say(std::format("{}: mark recorded in scene '{}' at x {:.3f}  y {:.3f} m", who, *scene, t.x, t.y));
    if (s.on_capture) s.on_capture(CaptureEvent{addr, true, who, *scene, t.x, t.y, ""});
    return true;
}

FixedPositions fixed_positions(Session& s, const std::vector<std::string>& manual, bool quiet) {
    return anchor_positions(s, parse_named(s, manual, "--anchor"), quiet);
}

std::vector<TrackRow> cmd_track(Session& s, const Args& args) {
    // Before the hub is touched: an unknown scene stops the run here.
    if (!args.scene.empty()) s.scenes.select(args.scene);
    s.guide_enabled = !args.no_guide;
    identify_briefly(s);
    std::vector<Board*> tags;
    if (!args.tags.empty())
        for (auto& t : args.tags) tags.push_back(&s.board(t));
    else
        tags = s.tags();
    if (tags.empty()) throw Abort("no tag identified");
    if (s.anchors().empty()) throw Abort("no anchor identified: one hub, one anchor and one tag are the minimum");
    // --record belongs to this run: armed only now that it is going ahead, and put back on every way out
    // (Ctrl+C, an error, the end) -- but only if the mode is still the one this run armed. Someone who
    // switched it to Track mid-run (the window's switch) keeps what they chose.
    struct ModeScope {
        Session& s;
        std::optional<MarkMode> before;
        ~ModeScope() {
            MarkMode armed = MarkMode::Record;
            if (before) s.mark_mode.compare_exchange_strong(armed, *before);
        }
    } mode_scope{s, std::nullopt};
    if (args.record) {
        mode_scope.before = s.mark_mode;
        s.mark_mode = MarkMode::Record;
    }
    auto manual = parse_named(s, args.anchor, "--anchor");
    Places pl = anchor_positions(s, manual);
    int n_placed = static_cast<int>(pl.on.size());
    int dim = 0;
    if (n_placed >= 2) {
        int most = max_dim(n_placed - 1);
        int want = args.dim ? args.dim : (pl.dim ? *pl.dim : most);
        dim = std::min(want, most);
        if (args.dim && args.dim > most)
            throw Abort(std::format("--dim {} needs {} fixed boards with a position; {} have one", args.dim,
                                    args.dim + 1, n_placed));
    }
    std::vector<std::string> variants =
        args.cal == "both" ? std::vector<std::string>{"on", "off"} : std::vector<std::string>{args.cal};
    auto delays = s.delays();
    if (std::find(variants.begin(), variants.end(), "off") != variants.end() && !calibrated(s))
        say("note: no board has a bench calibration, so there are no corrections to take off: both results "
            "are the same");
    auto places = [&](const std::string& v) -> const std::map<int, Vec3>& { return v == "on" ? pl.on : pl.off; };
    // 2D with every fixed board in one level plane (a flat layout): the tag's
    // height is solved and ignored, so a tag held above or below the boards
    // does not shift x or y. Otherwise it is held at --tag-z.
    auto plane_of = [&](const std::string& v) {
        std::vector<Vec3> pts;
        for (auto& [a, p] : places(v)) pts.push_back(p);
        return dim == 2 && pts.size() >= 3 && level_plane(pts);
    };

    // Low power (hub firmware 1.5.0 or later): set what is asked, and say
    // what the hub will do.
    (void)hub_lp_set(s, args.anchor_lp, args.tag_lp, args.anchor_sync_ms);
    for (auto& [addr, st] : s.anchor_lp) st.synced = false;
    s.tag_lp.clear();
    auto timing = s.run("timing", is_done('G'), 3.0);
    int period_ms = to_int(std::get<Simple>(timing.back()).fields.at(3));
    int rounds = args.seconds > 0 ? std::max(1, static_cast<int>(std::ceil(args.seconds * 1000 / period_ms))) : 0;
    std::string cmd;
    Done done;
    auto fixed = s.fixed();
    if (!args.tags.empty()) {
        std::vector<std::string> ta, fa;
        for (auto t : tags) ta.push_back(hex4(t->addr));
        for (auto b : fixed) fa.push_back(hex4(b->addr));
        cmd = std::format("track {} {} {}", rounds, join(ta, ","), join(fa, ","));
        done = is_done('T');
    } else {
        cmd = std::format("mode track {}", rounds);
        done = is_done('M', "idle");
    }
    std::string how = rounds ? std::format("for {:g} s", args.seconds) : "until Ctrl+C";
    say(std::format("\ntracking mode: {} against {}, {}", names_of(s, tags), names_of(s, fixed), how));
    if (auto sc = s.scenes.selected()) {
        say(std::format("  scene '{}': {}", *sc, s.guide_enabled ? "guiding each tag with a mark to it (--no-guide to stop)"
                                                                : "guidance off (--no-guide)"));
    } else if (s.guide_enabled && !args.scene.empty()) {
        say("  no scene selected: nothing to guide to");
    }
    // Once for the run, with the scene line above it: the loop below must not repeat it each cycle.
    if (s.scenes.selected())
        if (auto why = s.scenes.frame_mismatch(current_frame(s))) warn(frame_moved_message(*why));
    if (s.mark_mode == MarkMode::Record)
        say(s.scenes.selected() ? "  record mode: a tag's button records its mark into the scene"
                                : "  record mode, but no scene is selected: a button press records nothing "
                                  "(`istcal scenes --select NAME`, or --scene NAME)");
    if (dim) {
        std::string cal = args.cal == "on"    ? "with the calibration corrections"
                          : args.cal == "off" ? "WITHOUT the calibration corrections"
                                              : "with and without the calibration corrections";
        say(std::format("  positions in {}, {}; fixed-board positions from {}", dim_name(dim), cal, pl.source));
        if (dim == 1) {
            say("  (x runs from the hub towards the anchor; the tag's distance from that line does not affect x)");
            say("  one dimension cannot see y, so no mark can be judged: every tag with a mark shows the lost "
                "pattern (all four LEDs pip once a second), and no mark can be recorded");
        }
        if (dim == 2)
            say(plane_of(variants[0])
                    ? "  (the fixed boards lie in one plane: each tag's height above or below it is solved and "
                      "left out, so it does not shift x or y; --tag-z is not needed)"
                    : std::format("  (tags held at height {:g} m (--tag-z): the fixed boards are not all at one "
                                  "height)",
                                  args.tag_z));
        if (std::find(variants.begin(), variants.end(), "on") == variants.end())
            warn("guidance and captures in this run use positions WITHOUT the calibration corrections; "
                 "marks cannot be recorded from them (use --cal on or --cal both)");
    } else {
        warn("no positions for the fixed boards, so only ranges are shown. Run `field` (field calibration), "
             "or give tape-measured positions: --anchor anchor=2.0");
    }

    std::map<std::string, std::map<int, Tracker>> trackers;
    if (dim)
        for (auto& v : variants)
            for (auto t : tags) trackers[v].emplace(t->addr, Tracker(dim, args.tag_z, !args.no_ekf, plane_of(v)));
    // What the window, the console, the LEDs and a captured mark see: each
    // fix averaged over --average seconds, because a still tag's fixes jitter
    // by centimetres. track.csv and the returned rows keep every fix as it came.
    std::map<std::string, std::map<int, PositionAverage>> averages;
    if (dim)
        for (auto& v : variants)
            for (auto t : tags) averages[v].emplace(t->addr, PositionAverage(args.average));
    s.last_fix.clear();
    s.marked_left.clear();
    s.run_capture_requests();  // a press left from before this run is refused now, not written into it
    s.track_dim = dim;
    s.track_uncorrected = dim && std::find(variants.begin(), variants.end(), "on") == variants.end();
    if (s.on_track) {
        TrackEvent ev;
        ev.kind = TrackEvent::Kind::Start;
        ev.dim = dim;
        ev.fixed = pl.on;
        ev.fixed_raw = pl.off;
        for (auto t : tags) ev.tags.push_back(t->addr);
        s.on_track(ev);
    }
    std::map<int, std::vector<Range>> pending;
    for (auto t : tags) pending[t->addr];
    GuideRun guide;
    std::map<int, double> last_print, last_push;
    std::vector<TrackRow> rows;
    fs::path csv_path = s.run_dir / "track.csv";
    std::ofstream f(csv_path, std::ios::binary);
    f << "t,cycle,tag,cal,x,y,z,ranges,rms_m,off_line_m,method\r\n";
    std::vector<Range> all_ranges;
    double period = period_ms / 1000.0;
    int cycles = 0;

    // Motion gating (devices --gating, the GUI): what each tag should have.
    // Re-read from the registry every cycle, so a change made while tracking
    // runs is applied too. The hub reports each tag's state (@X ... gating);
    // whenever the tag shows up with a different one (a new session, or a
    // reboot: the firmware comes up with gating off) it gets the hub's
    // `motion` command, at most once per second of tracking time (the hub's
    // cycle count, so the simulator behaves the same). A tag the hub reports nothing
    // for has no motion detection (or older firmware) and is left alone.
    std::map<int, double> gating_sent;
    std::set<int> gating_warned;
    auto wanted_gating = [&](int addr) {
        for (auto& b : s.roster)
            if (b.addr == addr)
                if (auto rec = s.devices.find(b.hwid)) return rec->gating;
        return false;
    };
    auto apply_gating = [&](int tag, double t_track) {
        bool devices_want = wanted_gating(tag);
        // Placing a piece needs the full 10 Hz, so a tag with a target it is
        // off goes ungated; once on its mark devices.json decides again (and
        // if the piece is knocked, the accelerometer puts it back to full rate).
        bool want = devices_want && !guide.placing(s, tag);
        auto it = s.hub_gating.find(tag);
        if (it == s.hub_gating.end()) {
            if (devices_want && gating_warned.insert(tag).second)
                warn(std::format("{}: motion gating wanted, but the hub reports no motion detection for it "
                                 "(no accelerometer, or firmware without it): not applied",
                                 s.name(tag)));
            return;
        }
        if (it->second == want) return;
        auto sent = gating_sent.find(tag);
        if (sent != gating_sent.end() && t_track - sent->second < 1.0) return;
        gating_sent[tag] = t_track;
        try {
            s.link->send(std::format("motion {:04x} {}", tag, want ? "on" : "off"));
        } catch (const LinkError&) {
        }
    };
    for (auto t : tags)
        if (wanted_gating(t->addr)) say(std::format("  {}: motion gating on (devices --gating)", s.name(t->addr)));
    if (s.hub_lp) say("  " + lp_text(*s.hub_lp));

    // Low power changed while tracking runs (the GUI's buttons): sent as the
    // hub's `lp` command at the next tag cycle, at most once a second, until
    // the hub reports it.
    std::map<int, double> lp_sent;
    auto apply_lp = [&](double t_track) {
        for (int which = 0; which < 2; ++which) {
            std::atomic<int>& want = which ? s.lp_want.tags : s.lp_want.anchors;
            int w = want.load();
            if (w < 0) continue;
            if (!s.hub_lp || (which && !s.hub_lp->has_tags)) {  // the hub cannot do it
                want.compare_exchange_strong(w, -1);
                continue;
            }
            bool cur = which ? s.hub_lp->tags : s.hub_lp->anchors;
            if (cur == (w == 1)) {
                want.compare_exchange_strong(w, -1);
                continue;
            }
            auto it = lp_sent.find(which);
            if (it != lp_sent.end() && t_track - it->second < 1.0) continue;
            lp_sent[which] = t_track;
            try {
                s.link->send(std::format("lp {} {}", which ? "tags" : "anchors", w == 1 ? "on" : "off"));
            } catch (const LinkError&) {
            }
        }
        // Idle sleep: the hub applies it when the session ends; sent once.
        if (int w = s.lp_want.idle.exchange(-1); w >= 0) {
            int ms = s.lp_want.idle_ms.exchange(0);
            try {
                s.link->send(std::format("lp idle {}{}", w == 1 ? "on" : "off", ms > 0 ? std::format(" {}", ms) : ""));
            } catch (const LinkError&) {
            }
        }
    };

    auto on_msg = [&](const Message& m) {
        s.run_capture_requests();  // the window's Capture button, on this thread
        if (auto y = as_simple(m, 'Y'); y && y->fields.size() >= 3 && y->fields[0] == "lp") {
            if (s.hub_lp) say("  " + lp_text(*s.hub_lp));
            return;
        }
        if (auto y = as_simple(m, 'Y'); y && y->fields.size() >= 3 && y->fields[1] == "sleep") {
            say(std::format("  {}: {}", s.name(to_int(y->fields[0], 16)),
                            y->fields[2] == "1" ? "low power, radio asleep between polls"
                                                : "radio idle between polls (low power off)"));
            return;
        }
        if (auto y = as_simple(m, 'Y'); y && y->fields.size() >= 3 && y->fields[1] == "sync") {
            say(std::format("  {}: {}", s.name(to_int(y->fields[0], 16)),
                            y->fields[2] == "1" ? "low power, receiving only in the hub's windows"
                                                : "receiving all the time"));
            return;
        }
        if (auto x = as_simple(m, 'X'); x && x->fields.size() >= 3 && x->fields[1] == "mark") {
            // The tag's button. Only record mode listens; the mode is the host's alone.
            int tag = to_int(x->fields[0], 16);
            if (!pending.count(tag) || x->fields[2] != "1") return;
            if (s.mark_mode == MarkMode::Record)
                capture_mark(s, tag);
            else
                say(std::format("  {}: button pressed in track mode: ignored, nothing recorded (record mode captures marks)",
                                s.name(tag)));
            return;
        }
        if (auto x = as_simple(m, 'X'); x && x->fields.size() >= 3 && x->fields[1] == "gating") {
            int tag = to_int(x->fields[0], 16);
            if (pending.count(tag))
                say(std::format("  {}: motion gating {}", s.name(tag),
                                x->fields[2] == "1" ? "on (polls once a second while still)" : "off"));
            return;
        }
        if (auto r = std::get_if<Range>(&m)) {
            if (pending.count(r->init)) {
                pending[r->init].push_back(*r);
                all_ranges.push_back(*r);
            }
            return;
        }
        if (auto a = as_simple(m, 'A')) {
            if (!a->fields.empty()) period = to_int(a->fields[0]) / 1000.0;
            return;
        }
        auto k = as_simple(m, 'K');
        if (!k || k->fields.size() < 2) return;
        int cycle = to_int(k->fields[0]);
        int tag = to_int(k->fields[1], 16);
        if (!pending.count(tag)) return;
        apply_gating(tag, cycle * period);
        apply_lp(cycle * period);
        std::vector<Range> rs = std::move(pending[tag]);
        pending[tag].clear();
        ++cycles;
        double t_now = cycle * period;
        double lp = last_print.count(tag) ? last_print[tag] : -1e9;
        bool show = t_now - lp >= args.every;
        TrackEvent ev;
        ev.kind = TrackEvent::Kind::Cycle;
        ev.dim = dim;
        ev.tag = tag;
        ev.t = t_now;
        for (auto& r : rs) ev.ranges.emplace_back(r.resp, r.m());
        // Guidance: this tag's byte, and a word for any tag whose fix has gone stale.
        auto guide_cycle = [&](const Estimate* e) {
            if (e)
                s.last_fix[tag] = TagFix{e->pos, t_now, e->n, now()};
            else
                s.last_fix.erase(tag);  // no fix this cycle: untrusted, and no stale hysteresis
            guide.step(s, tag, t_now, dim, true);
            for (auto t : tags)
                if (t->addr != tag) guide.step(s, t->addr, t_now, dim, false);
        };
        if (!dim) {
            guide_cycle(nullptr);
            if (s.on_track) s.on_track(ev);
            if (show && !rs.empty()) {
                last_print[tag] = t_now;
                std::vector<std::string> parts;
                for (auto& r : rs) parts.push_back(std::format("{} {:.3f} m", s.name(r.resp), r.m()));
                say(std::format("  {:7.1f} s  {:<6} {}", t_now, s.name(tag), join(parts, "  ")));
            }
            return;
        }
        std::vector<std::pair<std::string, Estimate>> est;
        for (auto& v : variants) {
            const auto& pv = places(v);
            std::vector<Vec3> anchors;
            std::vector<double> rng;
            for (auto& r : rs) {
                auto it = pv.find(r.resp);
                if (it == pv.end()) continue;
                anchors.push_back(it->second);
                rng.push_back(r.m() + (v == "off" ? correction_m(delays, r.init, r.resp) : 0.0));
            }
            auto got = trackers[v].at(tag).step(t_now, anchors, rng);
            if (!got) continue;
            TrackRow row{t_now, cycle, s.name(tag), v, got->pos, static_cast<int>(anchors.size()), got->rms,
                         got->off, got->method};
            rows.push_back(row);
            f << std::format("{:.3f},{},{},{},{:.3f},{:.3f},{:.3f},{},{:.3f},{:.3f},{}\r\n", row.t, row.cycle, row.tag,
                             row.cal, row.pos[0], row.pos[1], row.pos[2], row.ranges, row.rms, row.off, row.method);
            // A fix with no range accepted is only the filter's guess (untrusted, so the
            // LEDs show "lost"): shown as it is and kept out of the average.
            if (got->n > 0) got->pos = averages[v].at(tag).add(t_now, got->pos);
            est.emplace_back(v, *got);
        }
        for (auto& [v, e] : est) {
            (v == "on" ? ev.pos : ev.pos_raw) = e.pos;
            if (ev.method.empty() || v == "on") ev.method = e.method;
        }
        const Estimate* guided = est.empty() ? nullptr : &est[0].second;
        for (auto& [v, e] : est)
            if (v == "on") guided = &e;
        if (guided) ev.n = guided->n;  // the fix the LEDs steer by, and the window ticks by
        if (s.on_track) s.on_track(ev);
        guide_cycle(guided);
        if (est.empty()) return;
        auto find_est = [&](const std::string& v) -> const Estimate* {
            for (auto& [k2, e] : est)
                if (k2 == v) return &e;
            return nullptr;
        };
        if (show) {
            last_print[tag] = t_now;
            std::string first = find_est(variants[0]) ? variants[0] : est[0].first;
            const Estimate& e = *find_est(first);
            std::string text = (first == "off" && args.cal == "both" ? "uncorrected " : "") + fmt_pos(e.pos, dim) + " m";
            const Estimate* on = find_est("on");
            const Estimate* off = find_est("off");
            if (args.cal == "both" && on && off) {
                double d = dist_dim(on->pos, off->pos, dim);
                text += std::format("  | uncorrected {} m (differs {:.1f} cm)", fmt_pos(off->pos, dim), d * 100);
            }
            std::string note = std::format("{} ranges, {}{}", rs.size(), e.method, dim == 1 ? off_line_note(e.off) : "");
            say(std::format("  {:7.1f} s  {:<6} {}  ({})", t_now, s.name(tag), text, note));
        }
        const Estimate* on = find_est("on");
        double lpush = last_push.count(tag) ? last_push[tag] : 0.0;
        if (args.push && on && now() - lpush >= 0.5) {
            last_push[tag] = now();
            const Vec3& p = on->pos;
            try {
                s.link->send(std::format("setpos {:04x} {} {} {} 0", tag, static_cast<int>(p[0] * 1000),
                                         static_cast<int>(p[1] * 1000), static_cast<int>(p[2] * 1000)));
            } catch (const LinkError&) {
            }
        }
    };

    auto finish = [&] {
        s.last_fix.clear();  // nothing to capture once tracking is over
        s.track_dim = 0;
        s.run_capture_requests();  // a press that came too late is refused, not left for later
        f.close();
        write_ranges(s, all_ranges, "track_ranges.csv");
        if (s.on_track) {
            TrackEvent ev;
            ev.kind = TrackEvent::Kind::Stop;
            ev.dim = dim;
            s.on_track(ev);
        }
    };
    try {
        s.run(cmd, done, 5.0, on_msg);
    } catch (const Interrupted&) {
        say("stopping ...");
        s.stop_hub();
    } catch (...) {
        finish();
        throw;
    }
    finish();
    for (auto& [addr, st] : s.anchor_lp)
        if (st.stats)
            say(std::format("  {}: low power: {} windows, {} polls answered, last re-sync drift {} us{}{}", s.name(addr),
                            st.windows, st.polls, st.drift_us,
                            st.wake_fail ? std::format(", {} DW1000 resets", st.wake_fail) : "",
                            st.lease_exp ? std::format(", lost the hub {} time(s)", st.lease_exp) : ""));
    if (dim)
        say(std::format("{} positions from {} tag cycles written to {}", rows.size(), cycles, csv_path.string()));
    else
        say(std::format("{} ranges from {} tag cycles written to {}", all_ranges.size(), cycles,
                        (s.run_dir / "track_ranges.csv").string()));
    return rows;
}

// --------------------------------------------------------------------------
// log, idle and the console
// --------------------------------------------------------------------------

int stream(Session& s, const std::optional<std::string>& cmd, double seconds, double quiet_after) {
    s.link->drain();
    auto words = split_ws(cmd.value_or(""));
    std::string w0 = words.empty() ? "" : words[0];
    bool running = w0 == "mode" && words.size() > 1 && words[1] != "idle";
    bool long_cmd = running || w0 == "track" || w0 == "ring" || w0 == "pair" || w0 == "scan";
    int n = 0;
    try {
        if (cmd && !cmd->empty()) s.link->send(*cmd);
        double t0 = now(), last = t0;
        while (true) {
            check_interrupt();
            double tn = now();
            if (seconds && tn - t0 > seconds) break;
            if (!s.link->alive) throw Abort(std::format("the {} link to the hub was lost", s.link->name));
            auto line = s.link->read_line(0.2);
            if (!line) {
                // A single-answer command is over when the hub goes quiet.
                if (!seconds && tn - last > (long_cmd ? 8.0 : quiet_after)) break;
                continue;
            }
            auto m = parse_line(*line, now());
            if (!m) continue;
            last = now();
            ++n;
            s.note_motion(*m);  // also `motion ...` typed at the hub console
            if (s.on_message) s.on_message(*m);
            if (!s.verbose) say("  " + trim(line->substr(line->find('@'))));
            auto sm = std::get_if<Simple>(&*m);
            if (!sm) continue;
            char k = sm->kind;
            bool idle_line = k == 'M' && !sm->fields.empty() && sm->fields[0] == "idle";
            if (k == 'E' || (idle_line && running)) break;
            if ((k == 'D' || k == 'T') && !running) break;
            if ((k == 'I' || k == 'G' || k == 'C' || k == 'P' || k == 'M') && !long_cmd) break;  // the one answer line
        }
    } catch (const Interrupted&) {
        say("stopping ...");
        s.stop_hub();
        return 0;
    } catch (const LinkError& e) {
        throw Abort(e.what());
    }
    return n;
}

static void cmd_log(Session& s, const Args& a) {
    int n = stream(s, a.cmd, a.seconds);
    say(std::format("{} lines logged to {}", n, (s.run_dir / "raw.log").string()));
}

// --------------------------------------------------------------------------
// heartbeat: a Memfault heartbeat from the hub to nRF Cloud
// --------------------------------------------------------------------------

// The hub captures a heartbeat (its product metrics: power, tracking, ranges,
// position, calibration). Over Bluetooth this program then does what the
// nRF Connect Device Manager app does as a gateway: it streams the hub's
// Memfault chunks over the Memfault diagnostic service (MDS) and POSTs each
// to the URI the hub gives, which is how they reach nRF Cloud.
HeartbeatResult cmd_heartbeat(Session& s, const Args& a) {
    HeartbeatResult res;
    std::optional<MdsInfo> mds;
    try {
        mds = s.link->diagnostics();
    } catch (const LinkError& e) {
        throw Abort(e.what());
    }

    std::vector<Message> msgs;
    try {
        msgs = s.run("heartbeat", is_done('H'), 5.0);
    } catch (const Abort& e) {
        if (std::string(e.what()).find("unknown command") != std::string::npos)
            throw Abort("the hub firmware has no `heartbeat` command: update the hub, anchors and tags to dwm1001_twr 1.4.0 or later");
        throw;
    }
    auto* h = as_simple(msgs.back(), 'H');
    if (!h || h->fields.empty() || h->fields[0] != "1")
        throw Abort("the hub was built without the fleet layer (-DFLEET=OFF), so it has no Memfault heartbeat");
    res.captured = true;
    say("the hub captured a Memfault heartbeat");

    if (!mds) {
        say(std::format(
            "the {} link does not carry Memfault diagnostics, so the heartbeat waits on the hub until a Bluetooth\n"
            "gateway collects it: `istcal --ble heartbeat`, or nRF Connect Device Manager on a phone",
            s.link->name));
        return res;
    }
    res.device_id = mds->device_id;

    // Stream the chunks until none came for a moment.
    struct Inbox {
        std::mutex mu;
        std::condition_variable cv;
        std::vector<std::string> chunks;
    };
    auto inbox = std::make_shared<Inbox>();
    auto stop_stream = [&] {
        try {
            s.link->diagnostics_stream(false);
        } catch (const LinkError&) {
        }
    };
    try {
        s.link->diagnostics_stream(true, [inbox](std::string_view d) {
            std::lock_guard lk(inbox->mu);
            inbox->chunks.emplace_back(d);
            inbox->cv.notify_all();
        });
    } catch (const LinkError& e) {
        throw Abort(e.what());
    }
    double wait = a.seconds > 0 ? a.seconds : 10.0;
    double start = now(), last = start;
    size_t seen = 0;
    try {
        while (true) {
            check_interrupt();
            size_t n;
            {
                std::unique_lock lk(inbox->mu);
                inbox->cv.wait_for(lk, std::chrono::milliseconds(200));
                n = inbox->chunks.size();
            }
            if (n != seen) {
                seen = n;
                last = now();
            }
            if (seen > 0 && now() - last > 1.5) break;  // the hub has sent what it had
            if (now() - start > wait) break;
            if (!s.link->alive) break;
        }
    } catch (...) {
        stop_stream();
        throw;
    }
    stop_stream();

    std::vector<std::string> chunks;
    {
        std::lock_guard lk(inbox->mu);
        chunks = inbox->chunks;
    }
    if (chunks.empty()) {
        if (!s.link->alive) throw Abort(std::format("the {} link to the hub was lost", s.link->name));
        throw Abort(std::format("the hub sent no Memfault data within {:.0f} s (is another gateway, such as the "
                                "phone app, collecting it?)",
                                wait));
    }

    // Each notification: chunk number (5 bits), then the chunk. Keep them.
    fs::path dir = s.run_dir / "chunks";
    fs::create_directories(dir);
    std::vector<std::string> bodies;
    int expect = -1;
    for (size_t i = 0; i < chunks.size(); ++i) {
        const std::string& c = chunks[i];
        if (c.size() < 2) continue;
        int num = static_cast<unsigned char>(c[0]) & 0x1F;
        if (expect >= 0 && num != expect) res.lost += (num - expect + 32) & 0x1F;
        expect = (num + 1) & 0x1F;
        bodies.push_back(c.substr(1));
        res.bytes += c.size() - 1;
        std::ofstream(dir / std::format("chunk-{:03}.bin", i), std::ios::binary) << bodies.back();
    }
    res.chunks = static_cast<int>(bodies.size());
    Json info = Json::object();
    info["device_id"] = mds->device_id;
    info["uri"] = mds->uri;
    info["chunks"] = res.chunks;
    info["bytes"] = static_cast<long long>(res.bytes);
    write_text(dir / "mds.json", info.dump(2) + "\n");
    say(std::format("collected {} Memfault chunk(s), {} bytes, from device {}", res.chunks, res.bytes,
                    mds->device_id));
    if (res.lost) warn(std::format("{} chunk(s) were lost on the way (chunk numbers skipped)", res.lost));

    if (a.dry_run) {
        say(std::format("--dry-run: not uploaded; the chunks are in {}", dir.string()));
        return res;
    }
    Uploader up = s.uploader;
    bool simulated = !up && dynamic_cast<SimLink*>(s.link.get()) != nullptr;
    if (simulated) up = [](const MdsInfo&, const std::string&) { return UploadResult{true, 202, ""}; };
    if (!up) up = platform_uploader();
    if (!up)
        throw Abort(std::format("this build cannot upload over HTTPS; the chunks are in {}", dir.string()));
    int status = 0;
    for (auto& b : bodies) {
        check_interrupt();
        auto r = up(*mds, b);
        if (!r.ok)
            throw Abort(std::format("uploading chunk {} of {} to {} failed: {}. {} chunk(s) went up; the rest are in {}",
                                    res.uploaded + 1, res.chunks, mds->uri, r.error, res.uploaded, dir.string()));
        status = r.status;
        ++res.uploaded;
    }
    if (simulated)
        say(std::format("simulator: {} chunk(s) would go to {} (nothing sent)", res.uploaded, mds->uri));
    else
        say(std::format("uploaded {} chunk(s) to {} (HTTP {}); nRF Cloud shows the heartbeat under device {} "
                        "once Memfault has processed it, usually within a few minutes",
                        res.uploaded, mds->uri, status, mds->device_id));
    return res;
}

// --------------------------------------------------------------------------
// ota: firmware update over Bluetooth
// --------------------------------------------------------------------------

static void print_device(const DeviceReport& d) {
    say(std::format("{} {}", d.name, d.address));
    if (d.memfault)
        say(std::format("  software type {}, hardware {}, serial {}", d.memfault->software_type, d.memfault->hardware,
                        d.memfault->serial));
    for (auto& s : d.slots)
        say(std::format("  slot {}: {:<10} {}  {}", s.slot, s.version, short_hash(s.hash), slot_flags(s)));
}

void cmd_ota(const Args& a) {
    std::unique_ptr<SmpTransport> t;
    HttpFn http;
    std::shared_ptr<SimSmpWorld> world;
    if (!a.sim.empty()) {
        world = SimSmpWorld::fleet();
        t = world->transport();
        http = world->http();
        say("simulated boards: ist-hub, ist-anchor and ist-tag on 1.3.0; nRF Cloud offers 1.4.0");
    } else {
        t = make_platform_smp();
        http = platform_http();
    }

    if (a.device.empty()) {
        say("boards advertising the firmware update service (5 s) ...");
        auto list = t->scan(5.0);
        if (list.empty())
            say("none heard. A board stops advertising while something is connected to it: disconnect phones, "
                "istgui and `istcal --ble` first");
        for (auto& d : list) say(std::format("  {:<16} {}  {} dBm", d.name, d.address, d.rssi));
        return;
    }
    if (a.confirm) {
        print_device(confirm_running(*t, a.device));
        say("confirmed: the board keeps the image it runs");
        return;
    }
    std::optional<FirmwareImage> img;
    if (a.cloud) {
        say(std::format("asking nRF Cloud for the newest release for {} ...", a.device));
        auto o = cloud_offer(*t, a.device, http);
        print_device(o.device);
        say(o.check.message);
        if (!o.image) return;
        say(std::format("release {} ({}), {} bytes", o.image->version.str(), short_hash(o.image->hash),
                        o.image->size()));
        if (a.check_only) return;
        img = std::move(o.image);
    } else if (!a.file.empty()) {
        try {
            img = load_image(a.file);
        } catch (const ImageError& e) {
            throw Abort(e.what());
        }
    } else {
        print_device(read_device(*t, a.device));
        return;
    }

    std::atomic<bool> cancel{false};
    OtaHooks h;
    h.cancel = &cancel;
    h.log = [](const std::string& l) { say(l); };
    int shown = -10;
    h.progress = [&](size_t done, size_t total) {
        if (interrupt_pending()) cancel = true;
        int pct = total ? static_cast<int>(100 * done / total) : 100;
        if (pct / 10 != shown / 10 || pct == 100) {
            if (pct != shown) say(std::format("  {:3}%  {} / {} bytes", pct, done, total));
            shown = pct;
        }
    };
    h.step = [&](OtaStep) {
        if (interrupt_pending()) cancel = true;
    };
    auto after = run_update(*t, a.device, *img, *parse_mode(a.mode), h);
    print_device(after);
}

static void cmd_idle(Session& s, const Args&) {
    s.stop_hub();
    auto f = s.hub_mode();
    say(std::format("hub mode: {}", f.empty() ? "?" : f[0]));
}

static const char* CONSOLE_HELP = R"(Commands of this program (each takes the options of `istcal <command> --help`):
  scan                 identify the boards (hub, anchors, tags) in range
  status               the hub's mode and what is calibrated
  track [...]          tracking mode: tag positions (Ctrl+C stops);
                       --cal on|off|both, --anchor NAME=x[,y[,z]], --seconds N,
                       --scene NAME, --record, --no-guide
  bench [...]          bench calibration mode: antenna delays; --pos NAME=x[,y[,z]]
  field [...]          field calibration mode: positions of the hub and anchors
  ring [...]           range all pairs and print statistics
  idle                 put the hub back in idle
  heartbeat [...]      capture a Memfault heartbeat now and send it to nRF Cloud
  lowpower [...]       show or set low power: --anchors on|off, --tags on|off,
                       --idle on|off, --idle-ms N (sleep between sessions)
  sleep                put the anchors and tags to sleep now
  wake                 wake every sleeping anchor and tag now
  ota [...]            firmware update over Bluetooth (--device, --file or --cloud)
  devices [...]        every board ever identified; --name BOARD=NAME names one,
                       --gating TAG=on|off sets motion gating (applied by track)
  scenes [...]         where each tag should stand, per scene; --new, --select,
                       --capture TAG=X,Y, --clear TAG, --tolerance TAG=M, --rename, --delete
  record on|off        whether a tag's button records its mark during the next track
                       (not a running one; off: track mode, the default)
  verbose on|off       show every line to and from the hub
  help, quit

Anything else is sent to the hub as typed, and its answer lines are shown, e.g.
  mode track           start tracking (raw @R/@K lines; Ctrl+C stops)
  mode bench 20        20 all-pairs rounds     mode field 20     mode idle
  mode                 the current mode: @M <mode> <dimensions> <anchors> <tags>
  id   scan   timing   raw 1   pair <a> <b> <n>   setcal <addr> <delay>
)";

static std::optional<std::string> read_console(const std::string& prompt) {
    while (true) {
        {
            out() << prompt << std::flush;
        }
        std::string line;
        if (std::getline(std::cin, line)) {
            if (starts_with(line, "\xEF\xBB\xBF")) line.erase(0, 3);  // a BOM from a PowerShell pipe
            return line;
        }
        if (interrupt_pending()) {  // Ctrl+C at the prompt: a fresh prompt
            clear_interrupt();
            std::cin.clear();
            say("");
            continue;
        }
        return std::nullopt;
    }
}

bool console_line(Session& s, const Parser& parser, const std::string& typed) {
    std::string line = trim(typed);
    if (line.empty()) return true;
    std::vector<std::string> words;
    try {
        words = shell_split(line);
    } catch (const std::invalid_argument& e) {
        error_line(e.what());
        return true;
    }
    if (words.empty()) return true;
    std::string word = lower(words[0]);
    if (word == "quit" || word == "exit" || word == "q") return false;
    if (word == "help" || word == "?") {
        say(CONSOLE_HELP);
        return true;
    }
    if (word == "record") {
        std::string arg = words.size() > 1 ? lower(words[1]) : "";
        if (words.size() > 2 || (!arg.empty() && arg != "on" && arg != "off")) {
            error_line("record on|off: whether a tag's button records its mark into the selected scene");
            return true;
        }
        if (!arg.empty()) s.mark_mode = arg == "on" ? MarkMode::Record : MarkMode::Track;
        say(s.mark_mode == MarkMode::Record
                ? "record mode from the next `track` on: a tag's button records its mark into the selected scene "
                  "(a running track keeps the mode it started in)"
                : "track mode from the next `track` on: a tag's button is ignored; tags are guided to their marks");
        return true;
    }
    if (word == "verbose") {
        s.set_verbose(!(words.size() > 1 && words[1] == "off"));
        say(std::format("verbose {}", s.verbose ? "on" : "off"));
        return true;
    }
    try {
        if (is_command(word) && word != "console") {
            Args sub;
            try {
                sub = parser.parse(words);
            } catch (const HelpRequested& h) {
                out() << h.text << std::flush;
                return true;
            } catch (const UsageError& e) {
                err() << e.usage << "\nistcal: error: " << e.what() << "\n" << std::flush;
                return true;
            }
            if (sub.command == "devices") {
                cmd_devices(s.devices, s.roster, sub);
                return true;
            }
            if (sub.command == "scenes") {
                cmd_scenes(s.scenes, s.devices, s.roster, sub, true);
                return true;
            }
            if (sub.command == "ota") {
                try {
                    cmd_ota(sub);
                } catch (const OtaCancelled&) {
                    error_line("firmware update cancelled");
                }
                return true;
            }
            s.begin(sub.command);
            dispatch(s, sub, parser);
        } else {
            stream(s, word == "hub" ? trim(line.substr(3)) : line);
        }
    } catch (const Abort& e) {
        error_line(e.what());
    } catch (const Interrupted&) {
        say("\ninterrupted: stopping the hub");
        s.stop_hub();
    }
    return true;
}

// A wall-clock time as local "YYYY-MM-DD HH:MM:SS"; "-" for none.
static std::string clock_text(double t) {
    if (t <= 0) return "-";
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_s(&tm, &tt);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

void cmd_devices(DeviceRegistry& reg, const std::vector<Board>& roster, const Args& a) {
    bool changed = false;
    for (auto& item : a.name) {
        auto eq = item.find('=');
        if (eq == std::string::npos) throw Abort(std::format("--name '{}': expected board=name, e.g. anchor1=stage-left", item));
        std::string hw = reg.resolve(item.substr(0, eq), roster);
        reg.set_label(hw, item.substr(eq + 1));
        auto r = reg.find(hw);
        say(r->label.empty() ? std::format("{} {}: name removed", r->role, hw)
                             : std::format("{} {}: named '{}'", r->role, hw, r->label));
        changed = true;
    }
    for (auto& key : a.forget) {
        std::string hw = reg.resolve(key, roster);
        reg.forget(hw);
        say(std::format("{}: forgotten", hw));
        changed = true;
    }
    for (auto& item : a.gating) {
        auto eq = item.find('=');
        std::string val = eq == std::string::npos ? "" : lower(trim(item.substr(eq + 1)));
        if (eq == std::string::npos || (val != "on" && val != "off"))
            throw Abort(std::format("--gating '{}': expected TAG=on or TAG=off (or all=on, all=off)", item));
        bool on = val == "on";
        std::string key = trim(item.substr(0, eq));
        std::vector<std::string> hws;
        if (lower(key) == "all") {
            for (auto& r : reg.records())
                if (r.role == "tag") hws.push_back(r.hwid);
            if (hws.empty()) throw Abort("--gating all: no tag identified yet: run scan");
        } else {
            hws.push_back(reg.resolve(key, roster));
        }
        for (auto& hw : hws) {
            reg.set_gating(hw, on);
            say(std::format("tag {} ({}): motion gating {}; `track` applies it the next time the tag shows up",
                            reg.find(hw)->display(), hw, on ? "on" : "off"));
        }
        changed = true;
    }
    if (changed) reg.save();
    auto recs = reg.records();
    say(std::format("{} device(s) seen{}:", recs.size(), reg.path().empty() ? "" : " (" + reg.path().string() + ")"));
    if (recs.empty()) {
        say("  none yet: run scan");
        return;
    }
    say(std::format("  {:<16} {:<7} {:<5} {:<17} {:<9} {:<8} {:<19} {:>5}  {:<9} {}", "name", "role", "addr",
                    "hardware id", "power", "in roster", "last seen", "scans", "firmware", "gating"));
    for (auto& r : recs) {
        bool live = std::any_of(roster.begin(), roster.end(), [&](auto& b) { return b.hwid == r.hwid; });
        std::string when = clock_text(r.last_seen);
        say(std::format("  {:<16} {:<7} {:04x}  {:<17} {:<9} {:<8} {:<19} {:>5}  {:<9} {}", r.display(), r.role,
                        r.addr, r.hwid, power_name(r.power()), live ? "yes" : "no", when, r.scans,
                        r.version.empty() ? "-" : r.version, r.role == "tag" ? (r.gating ? "on" : "off") : "-"));
    }
}

// A tag named on the command line, as its hardware ID. The name goes into the
// message: the store refuses an empty ID without saying which tag, and
// clear_target would quietly do nothing.
static std::string scene_tag(const SceneStore& store, const DeviceRegistry& reg, const std::string& opt,
                             const std::string& key) {
    std::string hw;
    try {
        hw = reg.resolve(key, {});
    } catch (const Abort& e) {
        // A device the list has forgotten (or never knew) can still have a target in the selected scene:
        // accept its hardware ID or the name it carries there, so a hand-edited entry can be removed.
        if (auto sc = store.selected()) {
            std::string k = lower(trim(key));
            for (auto& sn : store.snapshot())
                if (sn.name == *sc)
                    for (auto& g : sn.targets)
                        if (!g.hwid.empty() && (lower(g.hwid) == k || lower(g.name) == k)) return g.hwid;
        }
        throw Abort(std::format("{} '{}': {}", opt, key, e.what()));
    }
    auto r = reg.find(hw);
    if (hw.empty() || !r) throw Abort(std::format("{} '{}': no such device (see `istcal devices`)", opt, key));
    if (r->role != "tag") throw Abort(std::format("{} '{}': a {} has no mark, only a tag does", opt, key, r->role));
    return hw;
}

// The tag as the user knows it: its name in the device list, else the one the scene file carries.
static std::string scene_who(const DeviceRegistry& reg, const std::string& hw, const std::string& fallback) {
    auto r = reg.find(hw);
    return r ? r->display() : fallback.empty() ? hw : fallback;
}

// KEY=VALUE; the key trimmed, the value as typed.
static std::pair<std::string, std::string> scene_pair(const std::string& opt, const std::string& item,
                                                      const char* shape) {
    auto eq = item.find('=');
    if (eq == std::string::npos || trim(item.substr(0, eq)).empty() || trim(item.substr(eq + 1)).empty())
        throw Abort(std::format("{} '{}': expected {}", opt, item, shape));
    return {trim(item.substr(0, eq)), trim(item.substr(eq + 1))};
}

static double scene_number(const std::string& opt, const std::string& item, const std::string& text) {
    char* end = nullptr;
    double v = std::strtod(text.c_str(), &end);
    if (text.empty() || end != text.c_str() + text.size() || !std::isfinite(v))
        throw Abort(std::format("{} '{}': '{}' is not a number (metres)", opt, item, text));
    return v;
}

void cmd_scenes(SceneStore& store, const DeviceRegistry& reg, const std::vector<Board>& roster, const Args& a,
                bool hub_connected) {
    bool changing = !a.new_scene.empty() || !a.rename_scene.empty() || !a.delete_scene.empty() ||
                    a.select_scene || !a.capture.empty() || !a.clear_tag.empty() || !a.tolerance.empty();
    if (changing && !store.loaded())
        throw Abort(std::format("the scenes file {} could not be read, so it is left alone: fix it first",
                                store.path().string()));
    for (auto& n : a.new_scene) {
        store.add_scene(n);
        say(std::format("scene '{}' added", n));
    }
    for (auto& item : a.rename_scene) {
        auto [from, to] = scene_pair("--rename", item, "OLD=NEW");
        store.rename_scene(from, to);
        say(std::format("scene '{}' renamed '{}'", from, to));
    }
    for (auto& n : a.delete_scene) {
        store.delete_scene(n);
        say(std::format("scene '{}' deleted", n));
    }
    if (a.select_scene) {
        store.select(*a.select_scene);
        say(a.select_scene->empty() ? "no scene selected" : std::format("scene '{}' selected", *a.select_scene));
        if (!a.select_scene->empty() && store.frame()) {
            // Warn, never refuse. With a hub the whole stamp is compared; without one only the layout
            // time can be, and the output says so, so a quiet result is not read as a full check.
            std::string time;
            try {
                fs::path lp = store.path().parent_path() / "layout.json";
                if (fs::exists(lp)) {
                    Json lay = Json::parse(read_text(lp));
                    if (lay.contains("time")) time = lay.at("time").as_string();
                }
            } catch (const std::exception&) {
            }
            if (hub_connected) {
                FrameStamp cur;
                cur.layout_time = time;
                for (auto& b : roster)
                    if (b.role == "hub") cur.cal_id = b.cal_id;
                if (auto why = store.frame_mismatch(cur)) warn(frame_moved_message(*why));
            } else if (auto why = store.layout_mismatch(time)) {
                warn(std::format("{}: check the marks, or run `field` again and record them afresh (the "
                                 "calibration id was not checked: no hub is connected)",
                                 *why));
            } else {
                say("  the layout time matches the marks' stamp; the calibration id was not checked "
                    "(no hub is connected)");
            }
        }
    }
    auto need_scene = [&](const char* opt) {
        auto sc = store.selected();
        if (!sc) throw Abort(std::format("{}: no scene is selected: give --select NAME (or --new NAME --select NAME)", opt));
        return *sc;
    };
    // Every tag is resolved before the store is touched.
    for (auto& item : a.capture) {
        auto eq = item.find('=');
        auto comma = item.find(',', eq == std::string::npos ? 0 : eq);
        if (eq == std::string::npos || comma == std::string::npos)
            throw Abort(std::format("--capture '{}': expected TAG=X,Y in metres, e.g. tag1=2.5,-1", item));
        std::string key = trim(item.substr(0, eq));
        std::string hw = scene_tag(store, reg, "--capture", key);
        double x = scene_number("--capture", item, trim(item.substr(eq + 1, comma - eq - 1)));
        double y = scene_number("--capture", item, trim(item.substr(comma + 1)));
        std::string scene = need_scene("--capture");
        Target t = store.target_for(scene, hw).value_or(Target{});  // keeps a tolerance already set
        t.hwid = hw;
        t.name = scene_who(reg, hw, t.name);
        t.x = x;
        t.y = y;
        store.set_target(scene, t);
        say(std::format("{}: mark in scene '{}' at x {:.3f}  y {:.3f} m", t.name, scene, x, y));
    }
    for (auto& key : a.clear_tag) {
        std::string hw = scene_tag(store, reg, "--clear", key);
        std::string scene = need_scene("--clear");
        auto had = store.target_for(scene, hw);
        std::string who = scene_who(reg, hw, had ? had->name : "");
        if (!had) {
            say(std::format("{}: no target in scene '{}', nothing to clear", who, scene));
            continue;
        }
        store.clear_target(scene, hw);
        say(std::format("{}: mark cleared from scene '{}'", who, scene));
    }
    for (auto& item : a.tolerance) {
        auto [key, val] = scene_pair("--tolerance", item, "TAG=M, e.g. tag1=0.1");
        double m = scene_number("--tolerance", item, val);
        std::string hw = scene_tag(store, reg, "--tolerance", key);
        std::string scene = need_scene("--tolerance");
        auto t = store.target_for(scene, hw);
        std::string who = scene_who(reg, hw, t ? t->name : "");
        if (!t) throw Abort(std::format("--tolerance '{}': {} has no target in scene '{}': --capture it first", item, who, scene));
        t->tolerance = clamp_tolerance(m);
        store.set_target(scene, *t);
        say(std::format("{}: tolerance {:.3f} m in scene '{}'{}", who, t->tolerance, scene,
                        t->tolerance != m ? " (raised to the 0.01 m floor)" : ""));
    }

    auto scenes = store.snapshot();
    auto sel = store.selected();
    say(std::format("{} scene(s){}:", scenes.size(), store.path().empty() ? "" : " (" + store.path().string() + ")"));
    if (scenes.empty()) {
        if (!store.loaded())
            say("  the file could not be read: fix it by hand; nothing is saved to it until it loads");
        else
            say("  no scenes yet: istcal scenes --new NAME --select NAME, then --capture TAG=X,Y");
        return;
    }
    for (auto& sc : scenes) {
        say(std::format("{} {}: {} target(s)", sel == sc.name ? "*" : " ", sc.name, sc.targets.size()));
        if (sc.targets.empty()) continue;
        say(std::format("      {:<16} {:<17} {:>8} {:>8} {:>6}  {}", "tag", "hardware id", "x (m)", "y (m)", "tol", "status"));
        for (auto& t : sc.targets) {
            std::optional<DeviceRecord> rec;
            if (!t.hwid.empty()) rec = reg.find(t.hwid);
            std::string who = rec ? rec->display() : t.name.empty() ? "?" : t.name;
            // Live only when the hub's roster has it: a board identified once and switched off since is not.
            bool live = !t.hwid.empty() && std::any_of(roster.begin(), roster.end(),
                                                       [&](const Board& b) { return b.hwid == t.hwid; });
            std::string status = t.hwid.empty() ? "name matches no device"
                                 : live         ? "seen"
                                 : rec && rec->last_seen > 0
                                     ? std::format("not seen (last {})", clock_text(rec->last_seen))
                                     : "never seen";
            say(std::format("      {:<16} {:<17} {:>8.3f} {:>8.3f} {:>6.3f}  {}", who, t.hwid.empty() ? "-" : t.hwid, t.x,
                            t.y, t.tolerance, status));
        }
    }
    if (sel) say(std::format("selected: '{}' (what `track` guides to)", *sel));
    else say("no scene selected: `track --scene NAME` or `scenes --select NAME` chooses one");
}

void cmd_console(Session& s, const Args& args, const Parser& parser, InputFn input) {
    if (!input) input = read_console;
    say(std::format("connected over {}. Type `help` for the commands, `quit` to leave.", s.link->name));
    try {
        cmd_status(s, args);
    } catch (const Abort& e) {
        error_line(e.what());
    }
    while (s.link->alive) {
        auto got = input("ist> ");
        if (!got) break;
        clear_interrupt();
        if (!console_line(s, parser, *got)) break;
    }
    if (!s.link->alive) error_line(std::format("the {} link to the hub was lost", s.link->name));
}

// --------------------------------------------------------------------------
// entry point
// --------------------------------------------------------------------------

std::shared_ptr<Link> open_link(const Args& a) {
    if (!a.sim.empty()) {
        std::vector<SimBoard> boards;
        try {
            std::vector<int> n;
            bool raised = false;
            for (auto& v : split(a.sim, ',')) {
                if (v == "3d")
                    raised = true;
                else
                    n.push_back(to_int(v));
            }
            if (n.size() == 2)
                boards = default_layout(std::nullopt, a.seed, n[0], n[1], raised);
            else if (n.size() == 1)
                boards = default_layout(n[0], a.seed, std::nullopt, std::nullopt, raised);
            else
                throw std::invalid_argument("too many numbers");
        } catch (const std::invalid_argument& e) {
            throw Abort(std::format(
                "--sim {}: give the number of boards (3 or more), or anchors,tags such as 2,1, and ,3d for anchors "
                "at different heights ({})",
                a.sim, e.what()));
        }
        return std::make_shared<SimLink>(std::make_shared<SimHub>(boards, a.seed + 1, !a.fast));
    }
    try {
        if (a.ble) {
            std::string target = a.ble->empty() ? "ist-hub" : *a.ble;
            say(std::format("connecting to {} over Bluetooth ...", target));
            auto link = std::make_shared<BleLink>(target);
            say(std::format("connected to {} (MTU {})", link->address, link->mtu));
            return link;
        }
        std::string port = a.port.empty() ? find_hub_port() : a.port;
        if (port.empty()) throw Abort("no hub found on any serial port; give --port COMx, or use --ble for Bluetooth");
        say(std::format("hub on {}", port));
        return std::make_shared<SerialLink>(port);
    } catch (const LinkError& e) {
        throw Abort(e.what());
    }
}

void dispatch(Session& s, const Args& a, const Parser& parser) {
    const std::string& c = a.command;
    if (c == "scan") {
        s.identify(a.rounds);
    } else if (c == "status") {
        cmd_status(s, a);
    } else if (c == "ring") {
        s.identify(3, true);
        std::vector<Board*> boards;
        if (!a.boards.empty())
            for (auto& n : a.boards) boards.push_back(&s.board(n));
        else
            boards = all_boards(s);
        print_stats(s, pair_stats(run_ring(s, boards, a.rounds)));
    } else if (c == "bench" || c == "delay") {
        cmd_bench(s, a);
    } else if (c == "field" || c == "layout") {
        cmd_field(s, a);
    } else if (c == "track") {
        cmd_track(s, a);
    } else if (c == "idle") {
        cmd_idle(s, a);
    } else if (c == "heartbeat") {
        cmd_heartbeat(s, a);
    } else if (c == "lowpower") {
        cmd_lowpower(s, a);
    } else if (c == "sleep") {
        cmd_sleep(s);
    } else if (c == "wake") {
        cmd_wake(s);
    } else if (c == "log") {
        cmd_log(s, a);
    } else if (c == "console") {
        cmd_console(s, a, parser);
    } else if (c == "devices") {
        cmd_devices(s.devices, s.roster, a);
    } else if (c == "scenes") {
        cmd_scenes(s.scenes, s.devices, s.roster, a, true);
    } else if (c == "all") {
        say("== bench calibration ==");
        if (a.pos.empty() && a.dist.empty()) {
            say("no --pos or --dist: bench calibration skipped, the boards keep the delays they have");
        } else {
            Args b = parser.defaults("bench");
            b.rounds = a.rounds;
            b.data = a.data;
            b.pos = a.pos;
            b.dist = a.dist;
            cmd_bench(s, b);
        }
        say("\n== field calibration ==");
        Args f = parser.defaults("field");
        f.rounds = a.rounds;
        f.dim = a.dim;
        f.layout = a.layout;
        f.x_anchor = a.x_anchor;
        f.y_anchor = a.y_anchor;
        f.side = a.side;
        cmd_field(s, f);
        say("\n== tracking ==");
        Args t = parser.defaults("track");
        t.seconds = a.seconds;
        t.dim = a.dim;
        t.cal = "both";
        cmd_track(s, t);
    }
}

int run_main(const std::vector<std::string>& argv) {
    Parser parser;
    Args args;
    try {
        args = parser.parse(split_ble(argv));
    } catch (const HelpRequested& h) {
        out() << h.text << std::flush;
        return 0;
    } catch (const UsageError& e) {
        err() << e.usage << "\nistcal: error: " << e.what() << "\n" << std::flush;
        return 2;
    }
    if (args.command == "ota") {  // its own Bluetooth connection: no hub link
        try {
            cmd_ota(args);
        } catch (const Abort& e) {
            error_line(e.what());
            return 1;
        } catch (const OtaCancelled&) {
            error_line("firmware update cancelled");
            return 130;
        }
        return 0;
    }
    if (args.command == "devices") {  // the saved list: no hub needed
        try {
            DeviceRegistry reg;
            reg.load(fs::path(args.out) / "devices.json");
            std::vector<Board> roster;
            fs::path rp = fs::path(args.out) / "roster.json";
            if (fs::exists(rp)) {
                try {
                    Json j = Json::parse(read_text(rp));
                    for (auto& d : j.elements()) roster.push_back(Board::from_json(d));
                } catch (const std::exception&) {
                }
            }
            cmd_devices(reg, roster, args);
        } catch (const Abort& e) {
            error_line(e.what());
            return 1;
        }
        return 0;
    }
    if (args.command == "scenes") {  // the saved scenes: no hub needed
        try {
            DeviceRegistry reg;
            reg.load(fs::path(args.out) / "devices.json");
            SceneStore store;
            store.load(fs::path(args.out) / "scenes.json", &reg);
            std::vector<Board> roster;
            fs::path rp = fs::path(args.out) / "roster.json";
            if (fs::exists(rp)) {
                try {
                    Json j = Json::parse(read_text(rp));
                    for (auto& d : j.elements()) roster.push_back(Board::from_json(d));
                } catch (const std::exception&) {
                }
            }
            cmd_scenes(store, reg, roster, args);
        } catch (const Abort& e) {
            error_line(e.what());
            return 1;
        }
        return 0;
    }
    std::shared_ptr<Link> link;
    try {
        link = open_link(args);
    } catch (const Abort& e) {
        error_line(e.what());
        return 2;
    }
    int rc = 0;
    {
        Session s(link, args.out, args.command, args.verbose);
        try {
            dispatch(s, args, parser);
            say(std::format("\nlog and results: {}", s.run_dir.string()));
        } catch (const Abort& e) {
            error_line(e.what());
            rc = 1;
        } catch (const Interrupted&) {
            s.stop_hub();
            err() << "interrupted\n" << std::flush;
            rc = 130;
        }
        s.close();
    }
    link->close();
    return rc;
}

}  // namespace ist
