#include "controller.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>

#include "json.hpp"
#include "util.hpp"

namespace ist::gui {

// --------------------------------------------------------------------------
// log
// --------------------------------------------------------------------------

namespace {
const size_t LOG_MAX = 20000;
}

void LogSink::add(LogLine::Kind kind, std::string text) {
    if (kind == LogLine::Kind::Out && (starts_with(text, "    hub ") || starts_with(text, "  @")))
        kind = LogLine::Kind::Hub;
    std::lock_guard lk(mu_);
    lines_.push_back({kind, std::move(text)});
    while (lines_.size() > LOG_MAX) {
        lines_.pop_front();
        ++dropped_;
    }
}

std::vector<LogLine> LogSink::since(size_t from, size_t& total) const {
    std::lock_guard lk(mu_);
    total = dropped_ + lines_.size();
    size_t start = from < dropped_ ? 0 : from - dropped_;
    std::vector<LogLine> out;
    for (size_t i = start; i < lines_.size(); ++i) out.push_back(lines_[i]);
    return out;
}

void LogSink::clear() {
    std::lock_guard lk(mu_);
    dropped_ += lines_.size();
    lines_.clear();
}

void LineBuf::put(char c) {
    if (c == '\r') return;
    if (c == '\n') {
        sink_.add(kind_, std::move(cur_));
        cur_.clear();
    } else {
        cur_ += c;
    }
}

LineBuf::int_type LineBuf::overflow(int_type c) {
    if (c == traits_type::eof()) return traits_type::not_eof(c);
    std::lock_guard lk(mu_);
    put(static_cast<char>(c));
    return c;
}

std::streamsize LineBuf::xsputn(const char* s, std::streamsize n) {
    std::lock_guard lk(mu_);
    for (std::streamsize i = 0; i < n; ++i) put(s[i]);
    return n;
}

int LineBuf::sync() { return 0; }  // partial lines wait for their end

// --------------------------------------------------------------------------
// options
// --------------------------------------------------------------------------

std::string gui_usage() {
    return "usage: istgui [--ble [NAME] | --port PORT | --sim N] [--out OUT] [--demo] [--ota]\n"
           "              [--screenshot FILE [--after SECONDS]]\n"
           "\n"
           "istgui: the window of istcal. Map of the hub, anchors and tags, buttons for\n"
           "scan, tracking and calibration, the devices seen so far, and the same console\n"
           "as `istcal console`.\n"
           "\n"
           "  --ble [NAME]       connect over Bluetooth at start (default ist-hub)\n"
           "  --port PORT        connect over USB at start (the hub's serial port)\n"
           "  --sim N            connect to the simulator at start (ANCHORS,TAGS, e.g. 2,1)\n"
           "  --out OUT          output folder (default cal_out, shared with istcal)\n"
           "  --demo             after connecting: field calibration, then tracking\n"
           "  --ota              open the firmware update window\n"
           "  --screenshot FILE  save the window as a .bmp and quit (after --after seconds, default 6)\n";
}

GuiOptions parse_gui_args(const std::vector<std::string>& argv) {
    GuiOptions o;
    auto fail = [](const std::string& m) { throw UsageError(m, gui_usage()); };
    auto set_link = [&](LinkSpec::Kind k, std::string target) {
        if (o.link) fail("only one of --ble, --port and --sim may be given");
        LinkSpec s;
        s.kind = k;
        s.target = std::move(target);
        o.link = s;
    };
    int seed = 1;
    bool fast = false;
    for (size_t i = 0; i < argv.size(); ++i) {
        std::string a = argv[i];
        std::optional<std::string> inl;
        if (auto eq = a.find('='); eq != std::string::npos && starts_with(a, "--")) {
            inl = a.substr(eq + 1);
            a = a.substr(0, eq);
        }
        auto value = [&]() -> std::string {
            if (inl) return *inl;
            if (i + 1 >= argv.size()) fail(std::format("argument {}: expected one argument", a));
            return argv[++i];
        };
        if (a == "-h" || a == "--help") {
            o.help = true;
        } else if (a == "--ble") {
            std::string t = inl ? *inl : "";
            if (!inl && i + 1 < argv.size() && !starts_with(argv[i + 1], "-")) t = argv[++i];
            set_link(LinkSpec::Kind::Ble, t.empty() ? "ist-hub" : t);
        } else if (a == "--port") {
            set_link(LinkSpec::Kind::Usb, value());
        } else if (a == "--sim") {
            set_link(LinkSpec::Kind::Sim, value());
        } else if (a == "--out") {
            o.out = value();
        } else if (a == "--demo") {
            o.demo = true;
        } else if (a == "--ota") {
            o.ota = true;
        } else if (a == "--screenshot") {
            o.screenshot = value();
        } else if (a == "--after") {
            double d;
            if (!parse_double(value(), d) || d < 0) fail("argument --after: expected seconds");
            o.after = d;
        } else if (a == "--seed") {
            long long v;
            if (!parse_int(value(), v)) fail("argument --seed: expected a number");
            seed = static_cast<int>(v);
        } else if (a == "--fast") {
            fast = true;
        } else {
            fail("unrecognized arguments: " + argv[i]);
        }
    }
    if (o.link) {
        o.link->seed = seed;
        o.link->fast = fast;
    }
    if (o.demo && !o.link) fail("--demo needs --ble, --port or --sim");
    return o;
}

std::string quote(const std::string& w) {
    if (w.empty()) return "\"\"";
    bool plain = std::none_of(w.begin(), w.end(), [](char c) { return c == ' ' || c == '\t' || c == '"' || c == '\''; });
    if (plain) return w;
    std::string out = "\"";
    for (char c : w) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

// --------------------------------------------------------------------------
// controller
// --------------------------------------------------------------------------

Controller::Controller(fs::path out, bool capture_output) : out_(std::move(out)) {
    std::error_code ec;
    fs::create_directories(out_, ec);
    offline_.load(out_ / "devices.json");
    offline_scenes_.load(out_ / "scenes.json", &offline_);
    if (capture_output) {
        prev_out_ = set_output(&out_stream_, &err_stream_);
        captured_ = true;
    }
    thread_ = std::thread([this] { worker(); });
}

Controller::~Controller() {
    {
        std::lock_guard lk(mu_);
        quit_ = true;
        jobs_.clear();
        if (running_) raise_interrupt();
    }
    cv_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (captured_) set_output(prev_out_.first, prev_out_.second);
}

void Controller::post(std::string name, std::function<void()> job) {
    {
        std::lock_guard lk(mu_);
        jobs_.emplace_back(std::move(name), std::move(job));
    }
    cv_.notify_all();
}

bool Controller::busy() const {
    std::lock_guard lk(mu_);
    return running_ || !jobs_.empty();
}

bool Controller::wait_idle(double timeout) {
    double end = now() + timeout;
    while (now() < end) {
        if (!busy()) return true;
        sleep_s(0.02);
    }
    return false;
}

void Controller::stop() {
    std::lock_guard lk(mu_);
    jobs_.clear();
    // The clear may have dropped a posted capture drain; put one back so a press is still answered.
    if (session_)
        jobs_.emplace_back("capture", [this] {
            if (session_) session_->run_capture_requests();
        });
    if (running_) raise_interrupt();
    cv_.notify_all();
}

DeviceRegistry& Controller::registry() { return session_ ? session_->devices : offline_; }

void Controller::worker() {
    std::unique_lock lk(mu_);
    while (true) {
        cv_.wait_for(lk, std::chrono::milliseconds(250), [&] { return quit_ || !jobs_.empty(); });
        if (quit_) break;
        if (jobs_.empty()) {
            // A link that went away while nothing ran.
            if (session_ && link_ && !link_->alive) {
                snap_.last_error = std::format("the {} link to the hub was lost", link_->name);
                lk.unlock();
                error_line(snap_.last_error);
                teardown();
                lk.lock();
            }
            continue;
        }
        auto [name, job] = std::move(jobs_.front());
        jobs_.pop_front();
        running_ = true;
        snap_.busy = true;
        snap_.job = name;
        lk.unlock();
        clear_interrupt();
        try {
            job();
        } catch (const Abort& e) {
            error_line(e.what());
        } catch (const Interrupted&) {
            say("interrupted");
        } catch (const std::exception& e) {
            error_line(e.what());
        }
        clear_interrupt();
        if (session_ && link_ && !link_->alive) {
            error_line(std::format("the {} link to the hub was lost", link_->name));
            teardown();
        }
        lk.lock();
        running_ = false;
        snap_.busy = !jobs_.empty();
        snap_.job.clear();
    }
    lk.unlock();
    teardown();
}

void Controller::attach(Session& s) {
    s.on_message = [this, &s](const Message& m) {
        std::lock_guard lk(mu_);
        double t = now();
        // The session keeps the hub's motion reports (note_motion, called
        // before this); the window shows the same.
        snap_.moving = s.hub_moving;
        snap_.gating = s.hub_gating;
        snap_.anchor_lp = s.anchor_lp;
        snap_.hub_lp = s.hub_lp;
        snap_.tag_lp = s.tag_lp;
        snap_.hub_idle = s.hub_idle;
        snap_.asleep = s.asleep;
        if (auto r = std::get_if<Range>(&m)) {
            snap_.heard[r->init] = t;
            snap_.heard[r->resp] = t;
        } else if (auto b = std::get_if<Board>(&m)) {
            snap_.heard[b->addr] = t;
        } else if (auto x = as_simple(m, 'X'); x && !x->fields.empty()) {
            snap_.heard[to_int(x->fields[0], 16)] = t;
        } else if (auto id = std::get_if<Identity>(&m)) {
            snap_.heard[id->addr] = t;
            snap_.hub_hwid = id->hwid;
        } else if (auto sm = as_simple(m, 'M')) {
            snap_.mode = sm->fields.empty() ? std::vector<std::string>{"?"} : sm->fields;
        }
    };
    s.on_roster = [this](const std::vector<Board>& roster) {
        std::lock_guard lk(mu_);
        snap_.roster = roster;
        snap_.roster_time = now();
        for (auto& b : roster)
            if (b.role == "hub") snap_.hub_hwid = b.hwid;
    };
    s.on_track = [this, &s](const TrackEvent& ev) {
        std::lock_guard lk(mu_);
        switch (ev.kind) {
            case TrackEvent::Kind::Start:
                frame_ = current_frame(s);
                snap_.tracking = true;
                snap_.dim = ev.dim;
                if (ev.fixed != snap_.fixed) ++snap_.layout_gen;
                snap_.fixed = ev.fixed;
                snap_.fixed_raw = ev.fixed_raw;
                snap_.tags.clear();
                for (int t : ev.tags) snap_.tags[t].addr = t;
                break;
            case TrackEvent::Kind::Cycle: {
                TagView& v = snap_.tags[ev.tag];
                v.addr = ev.tag;
                v.ranges = ev.ranges;
                v.t = ev.t;
                v.wall = now();
                v.method = ev.method;
                if (ev.pos) v.pos = ev.pos;
                if (ev.pos_raw) v.pos_raw = ev.pos_raw;
                // The fix the LEDs steer by: the corrected position, else the uncorrected
                // one, with the accepted-range count (no count, or none: untrusted).
                auto fixed_at = ev.pos ? ev.pos : ev.pos_raw;
                if (fixed_at && ev.n)
                    v.fix = TagFix{*fixed_at, ev.t, *ev.n, v.wall};
                else
                    v.fix.reset();
                if (auto p = ev.pos ? ev.pos : ev.pos_raw) {
                    v.trail.push_back(*p);
                    while (v.trail.size() > trail_length) v.trail.pop_front();
                }
                break;
            }
            case TrackEvent::Kind::Stop:
                snap_.tracking = false;
                for (auto& [a, t] : snap_.tags) t.fix.reset();  // nobody steers or captures after the run
                break;
        }
    };
    s.on_capture = [this](const CaptureEvent& ev) {
        std::lock_guard lk(mu_);
        if (ev.ok) {
            expire_locked(now());
            snap_.pins.push_back({ev.x, ev.y, now(), ev.who});
            while (snap_.pins.size() > MAX_PINS) snap_.pins.pop_front();
            banner_locked(std::format("MARK RECORDED   {}   x {:.2f}  y {:.2f} m   scene {}", ev.who, ev.x, ev.y,
                                      ev.scene),
                          true);
        } else {
            banner_locked(std::format("NOT RECORDED   {}: {}", ev.who, ev.why), false);
        }
    };
}

void Controller::expire_locked(double t) const {
    while (!snap_.pins.empty() && t - snap_.pins.front().wall > pin_lifetime) snap_.pins.pop_front();
    if (snap_.banner && t - snap_.banner->wall > banner_lifetime) snap_.banner.reset();
}

void Controller::banner_locked(std::string text, bool ok) {
    snap_.banner = Banner{std::move(text), ok, now(), ++banner_seq_};
}

void Controller::update_layout_locked(Session& s) {
    frame_ = current_frame(s);
    FixedPositions fp;
    try {
        fp = fixed_positions(s, {}, true);
    } catch (const std::exception&) {
        return;
    }
    if (fp.on != snap_.fixed) ++snap_.layout_gen;
    snap_.fixed = fp.on;
    snap_.fixed_raw = fp.off;
    snap_.fixed_source = fp.source;
    int n = static_cast<int>(fp.on.size());
    int most = n >= 2 ? max_dim(n - 1) : 0;
    snap_.dim = fp.dim ? std::min(*fp.dim, most) : most;
}

void Controller::refresh_layout() {
    post("refresh", [this] {
        std::lock_guard lk(mu_);
        if (session_) update_layout_locked(*session_);
    });
}

void Controller::clear_trails() {
    std::lock_guard lk(mu_);
    for (auto& [a, t] : snap_.tags) t.trail.clear();
}

void Controller::teardown() {
    std::unique_ptr<Session> s;
    std::shared_ptr<Link> l;
    {
        std::lock_guard lk(mu_);
        s = std::move(session_);
        l = std::move(link_);
        bool was = snap_.connected;
        snap_.connected = false;
        snap_.connecting = false;
        snap_.tracking = false;
        snap_.ble_address.clear();
        snap_.mode = {"?"};
        if (s) mark_mode_ = s->mark_mode;
        offline_.load(out_ / "devices.json");
        offline_scenes_.load(out_ / "scenes.json", &offline_);
        if (!was && !s) return;
    }
    if (s) {
        s->run_capture_requests();  // a press still waiting is refused (no fix now), not left for a later run
        s->on_message = {};
        s->on_roster = {};
        s->on_track = {};
        s->on_capture = {};
        s->close();
    }
    if (l) l->close();
    say("disconnected");
}

void Controller::connect(const LinkSpec& spec) {
    {
        std::lock_guard lk(mu_);
        snap_.connecting = true;
        snap_.last_error.clear();
    }
    std::string what = spec.kind == LinkSpec::Kind::Ble   ? "Bluetooth " + spec.target
                       : spec.kind == LinkSpec::Kind::Usb ? "USB " + (spec.target.empty() ? std::string("(find the hub)") : spec.target)
                                                          : "simulator " + spec.target;
    log_.add(LogLine::Kind::Command, "connect " + what);
    post("connect", [this, spec, what] {
        if (session_) teardown();
        Args a = parser.defaults("console");
        a.out = out_.string();
        a.seed = spec.seed;
        a.fast = spec.fast;
        if (spec.kind == LinkSpec::Kind::Ble) a.ble = spec.target.empty() ? std::string("ist-hub") : spec.target;
        if (spec.kind == LinkSpec::Kind::Usb) a.port = spec.target;
        if (spec.kind == LinkSpec::Kind::Sim) a.sim = spec.target.empty() ? std::string("2,1") : spec.target;
        std::shared_ptr<Link> link;
        try {
            link = open_link(a);
        } catch (const std::exception& e) {
            std::lock_guard lk(mu_);
            snap_.connecting = false;
            snap_.last_error = e.what();
            throw;
        }
        auto s = std::make_unique<Session>(link, out_, "gui", false);
        attach(*s);
        {
            std::lock_guard lk(mu_);
            s->mark_mode = mark_mode_;
            link_ = link;
            session_ = std::move(s);
            snap_.connected = true;
            snap_.connecting = false;
            snap_.link_name = link->name;
            snap_.link_spec = spec;
            snap_.ble_address.clear();
            if (auto b = std::dynamic_pointer_cast<BleLink>(link)) {
                snap_.link_text = std::format("{} ({})", b->target, b->address);
                snap_.ble_address = b->address;
            } else {
                snap_.link_text = what;
            }
            snap_.roster.clear();
            snap_.tags.clear();
            snap_.heard.clear();
            snap_.run_dir = session_->run_dir;
        }
        say(std::format("connected over {}", link->name));
        cmd_status(*session_, a);
        std::lock_guard lk(mu_);
        update_layout_locked(*session_);
    });
}

void Controller::disconnect() {
    stop();
    post("disconnect", [this] {
        Session* s = nullptr;
        std::string mode;
        {
            std::lock_guard lk(mu_);
            s = session_.get();
            mode = snap_.mode.empty() ? "?" : snap_.mode[0];
        }
        if (s && link_ && link_->alive && mode != "idle") s->stop_hub(1.0);
        teardown();
    });
}

bool Controller::command(const std::string& line_) {
    std::string line = trim(line_);
    if (line.empty()) return false;
    {
        std::lock_guard lk(mu_);
        if (!snap_.connected && !snap_.connecting) {
            log_.add(LogLine::Kind::Err, "error: not connected: connect to the hub first");
            return false;
        }
    }
    log_.add(LogLine::Kind::Command, "ist> " + line);
    post(line, [this, line] {
        if (!session_) throw Abort("not connected");
        auto words = split_ws(line);
        std::string w0 = words.empty() ? "" : lower(words[0]);
        if (w0 == "quit" || w0 == "exit" || w0 == "q") {
            teardown();
            return;
        }
        console_line(*session_, parser, line);
        std::lock_guard lk(mu_);
        snap_.run_dir = session_ ? session_->run_dir : fs::path();
        // After a track the map keeps the positions the tracking used (they
        // may come from --anchor); after anything else, re-read them.
        if (session_ && w0 != "track") update_layout_locked(*session_);
    });
    return true;
}

std::optional<std::string> Controller::rename(const std::string& hwid, const std::string& label) {
    std::lock_guard lk(mu_);
    try {
        DeviceRegistry& r = registry();
        r.set_label(hwid, label);
        r.save();
    } catch (const std::exception& e) {
        return e.what();
    }
    return std::nullopt;
}

double Snapshot::stale_after(int addr) const { return fix_stale_limit(gating, moving, addr); }

std::optional<Vec3> Snapshot::fix_pos(int addr, double now_wall) const {
    auto t = tags.find(addr);
    if (t == tags.end() || !t->second.fix) return std::nullopt;
    const TagFix& f = *t->second.fix;
    // The wall clock goes where the session's capture puts it: tracking time freezes when the hub goes quiet.
    if (!fix_trusted(TagFix{f.pos, f.wall, f.n, f.wall}, now_wall, stale_after(addr))) return std::nullopt;
    return f.pos;
}

TargetView target_view(const Target& t, const std::optional<Vec3>& fix, int dim) {
    TargetView v;
    v.x = t.x;
    v.y = t.y;
    v.tolerance = clamp_tolerance(t.tolerance);
    // One dimension cannot see y: the LEDs show lost for it, so the window knows no more than they do.
    if (!fix || dim < 2) return v;
    v.seen = true;
    double ex = t.x - (*fix)[0];  // target minus fix, as the LEDs see it
    double ey = t.y - (*fix)[1];
    v.ex = ex;
    v.ey = ey;
    v.on_mark = on_mark(ex, ey, v.tolerance);
    return v;
}


std::optional<std::string> Controller::set_gating(const std::string& hwid, bool on) {
    std::lock_guard lk(mu_);
    try {
        DeviceRegistry& r = registry();
        r.set_gating(hwid, on);
        r.save();
    } catch (const std::exception& e) {
        return e.what();
    }
    return std::nullopt;
}

std::string Controller::set_low_power(bool tags, bool on, int sync_ms) {
    const char* who = tags ? "tags" : "anchors";
    {
        std::lock_guard lk(mu_);
        if (!snap_.connected) return "connect to the hub first";
        if (snap_.tracking && session_) {
            (tags ? session_->lp_want.tags : session_->lp_want.anchors) = on ? 1 : 0;
            log_.add(LogLine::Kind::Command, std::format("ist> (while tracking) lp {} {}", who, on ? "on" : "off"));
            return tags ? std::format("tag low power {}: the tags follow at their next poll", on ? "on" : "off")
                        : std::format("anchor low power {}: the anchors follow at the next re-sync", on ? "on" : "off");
        }
    }
    std::string l = std::format("lowpower --{} {}", who, on ? "on" : "off");
    if (!tags && on && sync_ms > 0) l += std::format(" --sync-ms {}", sync_ms);
    command(l);
    return std::format("{} low power {}{}", tags ? "tag" : "anchor", on ? "on" : "off",
                       busy() ? " (after the running command)" : "");
}

std::string Controller::set_idle_sleep(bool on, int interval_ms) {
    const char* state = on ? "on" : "off";
    {
        std::lock_guard lk(mu_);
        if (!snap_.connected) return "connect to the hub first";
        if (snap_.tracking && session_) {
            session_->lp_want.idle_ms = interval_ms;
            session_->lp_want.idle = on ? 1 : 0;
            log_.add(LogLine::Kind::Command, std::format("ist> (while tracking) lp idle {}", state));
            return on ? "idle sleep on: the boards sleep when tracking stops"
                      : "idle sleep off: the boards keep listening when tracking stops";
        }
    }
    std::string l = std::format("lowpower --idle {}", state);
    if (on && interval_ms > 0) l += std::format(" --idle-ms {}", interval_ms);
    command(l);
    return std::format("idle sleep {}{}", state, busy() ? " (after the running command)" : "");
}

void Controller::query_low_power() {
    if (!busy()) command("lowpower");
}

std::optional<std::string> Controller::forget(const std::string& hwid) {
    std::lock_guard lk(mu_);
    DeviceRegistry& r = registry();
    if (!r.forget(hwid)) return "no such device";
    r.save();
    return std::nullopt;
}

SceneStore& Controller::scene_store() { return session_ ? session_->scenes : offline_scenes_; }

static std::optional<std::string> scene_error(const std::function<void()>& change) {
    try {
        change();
    } catch (const std::exception& e) {
        return e.what();
    }
    return std::nullopt;
}

std::optional<std::string> Controller::scenes_unwritable() {
    if (scene_store().loaded()) return std::nullopt;
    return std::format("{} could not be read, so it is left alone: fix it first", scene_store().path().string());
}

std::optional<std::string> Controller::new_scene(const std::string& name) {
    std::lock_guard lk(mu_);
    if (auto why = scenes_unwritable()) return why;
    return scene_error([&] { scene_store().add_scene(trim(name)); });
}

std::optional<std::string> Controller::rename_scene(const std::string& from, const std::string& to) {
    std::lock_guard lk(mu_);
    if (auto why = scenes_unwritable()) return why;
    return scene_error([&] { scene_store().rename_scene(from, trim(to)); });
}

std::optional<std::string> Controller::delete_scene(const std::string& name) {
    std::lock_guard lk(mu_);
    if (auto why = scenes_unwritable()) return why;
    return scene_error([&] { scene_store().delete_scene(name); });
}

std::optional<std::string> Controller::select_scene(const std::string& name) {
    std::lock_guard lk(mu_);
    return scene_error([&] { scene_store().select(name); });
}

std::optional<std::string> Controller::clear_target(const std::string& hwid) {
    std::lock_guard lk(mu_);
    if (auto why = scenes_unwritable()) return why;
    SceneStore& st = scene_store();
    auto sel = st.selected();
    if (!sel) return "no scene is selected";
    return scene_error([&] { st.clear_target(*sel, hwid); });
}

std::optional<std::string> Controller::set_tolerance(const std::string& hwid, double metres) {
    std::lock_guard lk(mu_);
    if (auto why = scenes_unwritable()) return why;
    if (!(metres > 0) || !std::isfinite(metres)) return "the tolerance must be a positive distance";
    SceneStore& st = scene_store();
    auto sel = st.selected();
    if (!sel) return "no scene is selected";
    std::vector<Target> todo;
    for (auto& sc : st.snapshot())
        if (sc.name == *sel)
            for (auto& t : sc.targets)
                if (!t.hwid.empty() && (hwid.empty() || t.hwid == hwid)) todo.push_back(t);
    if (todo.empty()) return hwid.empty() ? "this scene has no marks yet" : "that tag has no mark in this scene";
    return scene_error([&] {
        for (auto& t : todo) {
            t.tolerance = clamp_tolerance(metres);
            st.set_target(*sel, t);
        }
    });
}

std::optional<std::string> Controller::set_direction_labels(const std::array<std::string, 4>& labels) {
    std::lock_guard lk(mu_);
    if (auto why = scenes_unwritable()) return why;
    return scene_error([&] { scene_store().set_direction_labels(labels); });
}

void Controller::set_mark_mode(MarkMode mode) {
    {
        std::lock_guard lk(mu_);
        mark_mode_ = mode;
        if (session_) session_->mark_mode = mode;  // the track loop reads it at each button press
    }
    log_.add(LogLine::Kind::Out, mode == MarkMode::Record
                                     ? "record mode: a tag's button records its mark into the selected scene"
                                     : "track mode: a tag's button is ignored");
}

void Controller::capture(int tag) {
    {
        std::lock_guard lk(mu_);
        if (!session_) {
            banner_locked("NOT RECORDED   connect to the hub first", false);
            return;
        }
        session_->request_capture(tag);
    }
    // A running track picks the request up at its next message. The job is always posted: it
    // answers the press when no track is draining (one that is stopping, or none), and on an
    // empty queue it does nothing.
    post("capture", [this] {
        if (session_) session_->run_capture_requests();
    });
}

// The time stamped into layout.json, "" when there is none. Re-read only when the file changes.
std::string Controller::layout_time_locked() const {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p = out_ / "layout.json";
    auto mt = fs::last_write_time(p, ec);
    if (ec) {
        layout_time_.clear();
        layout_mtime_ = {};
        return layout_time_;
    }
    if (mt == layout_mtime_) return layout_time_;
    layout_mtime_ = mt;
    layout_time_.clear();
    try {
        std::ifstream f(p, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        Json lay = Json::parse(ss.str());
        if (lay.contains("time")) layout_time_ = lay.at("time").as_string();
    } catch (const std::exception&) {
    }
    return layout_time_;
}

Snapshot Controller::snapshot() const {
    std::lock_guard lk(mu_);
    Snapshot s = snap_;
    s.busy = running_ || !jobs_.empty();
    s.devices = (session_ ? session_->devices : offline_).records();
    double t = now();
    expire_locked(t);
    s.pins = snap_.pins;
    s.banner = snap_.banner;

    const SceneStore& st = session_ ? session_->scenes : offline_scenes_;
    s.mark_mode = session_ ? session_->mark_mode.load() : mark_mode_;
    s.direction_labels = st.direction_labels();
    s.scenes_loaded = st.loaded();
    auto sel = st.selected();
    s.selected_scene = sel.value_or("");
    s.frame_warning.clear();
    if (sel && session_ && frame_) {
        if (auto why = st.frame_mismatch(*frame_)) s.frame_warning = frame_moved_message(*why);
    } else if (sel && !session_ && st.frame()) {
        // No hub: only the layout time can be compared, as `scenes --select` does.
        if (auto why = st.layout_mismatch(layout_time_locked()))
            s.frame_warning = frame_moved_message(*why + " (the calibration id was not checked: no hub is connected)");
    }
    std::map<std::string, int> addr_of;  // the tags the connected hub has, by hardware ID
    if (s.connected)
        for (auto& b : s.roster)
            if (b.role == "tag" && !b.hwid.empty()) addr_of[b.hwid] = b.addr;
    for (auto& sc : st.snapshot()) {
        s.scene_names.push_back(sc.name);
        if (!sel || sc.name != *sel) continue;
        for (auto& tgt : sc.targets) {
            if (tgt.hwid.empty()) continue;  // a name that matched no device: kept in the file, not addressable
            auto at = addr_of.find(tgt.hwid);
            bool here = at != addr_of.end();
            TargetView v = target_view(tgt, here ? s.fix_pos(at->second, t) : std::nullopt, s.dim);
            v.present = here;
            v.addr = here ? at->second : -1;
            v.name = tgt.name;
            s.targets[tgt.hwid] = v;
        }
    }
    return s;
}

}  // namespace ist::gui
