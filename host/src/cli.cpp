#include "cli.hpp"

#include <algorithm>
#include <format>
#include <functional>

#include "util.hpp"

namespace ist {

namespace {

const char* PROG = "istcal";
const char* DESCRIPTION = "istcal: identify, calibrate and track the ist UWB boards from a PC.";

enum class Kind {
    Flag,      // store_true
    Value,     // one value
    Append,    // one value, repeatable
    Multi,     // one or more values (nargs="+")
    Optional,  // zero or one value (nargs="?")
};

struct ConvError {
    std::string msg;
};

struct Opt {
    std::vector<std::string> names;
    Kind kind;
    std::string metavar;
    std::string help;
    bool hidden = false;
    std::function<void(Args&, const std::string&)> set;  // Flag: called with ""
};

struct Cmd {
    std::string name;
    std::vector<std::string> aliases;
    std::string help;
    std::vector<Opt> opts;
    std::function<void(Args&)> defaults;
};

// ---- value converters ----

int as_int(const std::string& v) {
    long long x;
    if (!parse_int(v, x)) throw ConvError{std::format("invalid int value: '{}'", v)};
    return static_cast<int>(x);
}
double as_float(const std::string& v) {
    double x;
    if (!parse_double(v, x)) throw ConvError{std::format("invalid float value: '{}'", v)};
    return x;
}
template <class T>
void choose(const T& v, std::initializer_list<T> choices, const std::string& text) {
    if (std::find(choices.begin(), choices.end(), v) != choices.end()) return;
    std::vector<std::string> c;
    for (auto& x : choices) {
        if constexpr (std::is_same_v<T, std::string>)
            c.push_back("'" + x + "'");
        else
            c.push_back(std::to_string(x));
    }
    throw ConvError{std::format("invalid choice: '{}' (choose from {})", text, join(c, ", "))};
}

// ---- option builders ----

Opt flag(std::string name, bool Args::*field, std::string help, bool hidden = false) {
    return {{std::move(name)}, Kind::Flag, "", std::move(help), hidden,
            [field](Args& a, const std::string&) { a.*field = true; }};
}
Opt int_opt(std::string name, int Args::*field, std::string metavar, std::string help,
            std::initializer_list<int> choices = {}, bool hidden = false) {
    std::vector<int> ch(choices);
    return {{std::move(name)}, Kind::Value, std::move(metavar), std::move(help), hidden,
            [field, ch](Args& a, const std::string& v) {
                int x = as_int(v);
                if (!ch.empty() && std::find(ch.begin(), ch.end(), x) == ch.end()) {
                    std::vector<std::string> c;
                    for (int y : ch) c.push_back(std::to_string(y));
                    throw ConvError{std::format("invalid choice: {} (choose from {})", x, join(c, ", "))};
                }
                a.*field = x;
            }};
}
Opt float_opt(std::string name, double Args::*field, std::string metavar, std::string help) {
    return {{std::move(name)}, Kind::Value, std::move(metavar), std::move(help), false,
            [field](Args& a, const std::string& v) { a.*field = as_float(v); }};
}
Opt append(std::string name, std::vector<std::string> Args::*field, std::string metavar, std::string help) {
    return {{std::move(name)}, Kind::Append, std::move(metavar), std::move(help), false,
            [field](Args& a, const std::string& v) { (a.*field).push_back(v); }};
}
Opt multi(std::string name, std::vector<std::string> Args::*field, std::string metavar, std::string help) {
    return {{std::move(name)}, Kind::Multi, std::move(metavar), std::move(help), false,
            [field](Args& a, const std::string& v) { (a.*field).push_back(v); }};
}

Opt dim_opt() {
    return int_opt("--dim", &Args::dim, "{1,2,3}",
                   "dimensions to solve in (default: one per anchor, up to 3)", {1, 2, 3});
}
std::vector<Opt> ranging_opts() {
    return {int_opt("--rounds", &Args::rounds, "ROUNDS", "ranging rounds (each pair is ranged twice per round)"),
            append("--data", &Args::data, "CSV",
                   "use ranges.csv from an earlier run instead of ranging; repeat for several "
                   "sessions (tags moved in between)")};
}

std::vector<Opt> global_opts() {
    return {
        {{"--ble"}, Kind::Optional, "NAME",
         "connect to the hub over Bluetooth (name or address; default ist-hub)", false,
         [](Args& a, const std::string& v) { a.ble = v; }},
        {{"--port"}, Kind::Value, "PORT", "the hub's USB serial port (default: find it)", false,
         [](Args& a, const std::string& v) { a.port = v; }},
        {{"--sim"}, Kind::Value, "N",
         "no hardware: simulate N boards, or ANCHORS,TAGS (1,1 is 1D; 2,1 is 2D), all flat; add ,3d for "
         "anchors at different heights (3,1,3d is 3D)", false,
         [](Args& a, const std::string& v) { a.sim = v; }},
        {{"-v", "--verbose"}, Kind::Flag, "", "show every line sent to and received from the hub", false,
         [](Args& a, const std::string&) { a.verbose = true; }},
        int_opt("--seed", &Args::seed, "SEED", "", {}, true),
        flag("--fast", &Args::fast, "", true),
        {{"--out"}, Kind::Value, "OUT", "output folder (default cal_out)", false,
         [](Args& a, const std::string& v) { a.out = v; }},
    };
}

std::vector<Cmd> build_commands() {
    std::vector<Cmd> c;
    auto set_rounds = [](int r) { return [r](Args& a) { a.rounds = r; }; };

    c.push_back({"scan", {}, "identify the boards in range (always the first step)",
                 {int_opt("--rounds", &Args::rounds, "ROUNDS", "discovery rounds (default 3)")}, set_rounds(3)});
    c.push_back({"status", {}, "the hub's mode, the boards and what is calibrated", {}, {}});

    c.push_back({"track", {}, "tracking mode: follow the tags",
                 {float_opt("--seconds", &Args::seconds, "SECONDS", "how long (default 0: until Ctrl+C)"),
                  {{"--cal"}, Kind::Value, "{on,off,both}",
                   "apply the calibration corrections, leave them out, or show both", false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"on", "off", "both"}, v);
                       a.cal = v;
                   }},
                  {{"--scene"}, Kind::Value, "NAME",
                   "guide each tag to its mark in this scene (see `scenes`): its LEDs show the way to push",
                   false, [](Args& a, const std::string& v) { a.scene = v; }},
                  flag("--record", &Args::record,
                       "start in record mode: a tag's button records its mark into the scene "
                       "(the console's `record on|off` switches it; the default is track mode)"),
                  flag("--no-guide", &Args::no_guide, "do not light the tags' LEDs, whatever the scene holds"),
                  append("--anchor", &Args::anchor, "NAME=X[,Y[,Z]]",
                         "tape-measured position of a fixed board in metres, instead of the field "
                         "calibration (the hub is the origin unless given); repeat"),
                  dim_opt(),
                  multi("--tags", &Args::tags, "NAME", "only these tags"),
                  float_opt("--tag-z", &Args::tag_z, "TAG_Z", "tag height in metres (2D: fixed, unless the fixed boards lie in one plane, when it is "
                            "solved and ignored; 3D: starting value)"),
                  flag("--no-ekf", &Args::no_ekf, "independent fixes, no filter"),
                  float_opt("--every", &Args::every, "EVERY",
                            "seconds between printed positions per tag (default 1; 0: all)"),
                  float_opt("--average", &Args::average, "SECONDS",
                            "average each tag's position over this many seconds before it is shown, "
                            "steers the LEDs or is captured as a mark (default 1; 0: every fix as it "
                            "comes; track.csv always has every fix)"),
                  flag("--push", &Args::push, "send each tag its position (reported to nRF Cloud)"),
                  {{"--anchor-lp"}, Kind::Value, "{on,off}",
                   "anchor low power: anchors receive only in the tag slots the hub schedules (hub default: on)",
                   false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"on", "off"}, v);
                       a.anchor_lp = v;
                   }},
                  {{"--tag-lp"}, Kind::Value, "{on,off}",
                   "tag low power: tags deep-sleep their radio between polls (hub default: on)", false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"on", "off"}, v);
                       a.tag_lp = v;
                   }},
                  int_opt("--anchor-sync-ms", &Args::anchor_sync_ms, "MS",
                          "how often the hub re-syncs the low-power anchors (500-600000, hub default 5000)")},
                 {}});
    c.push_back({"lowpower", {}, "show or set low power on the anchors and tags (kept by the hub until it restarts)",
                 {{{"--anchors"}, Kind::Value, "{on,off}",
                   "anchors receive only in the tag slots the hub schedules while tracking", false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"on", "off"}, v);
                       a.anchor_lp = v;
                   }},
                  {{"--tags"}, Kind::Value, "{on,off}", "tags deep-sleep their radio between polls", false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"on", "off"}, v);
                       a.tag_lp = v;
                   }},
                  int_opt("--sync-ms", &Args::anchor_sync_ms, "MS",
                          "how often the hub re-syncs the anchors (500-600000, default 5000)"),
                  {{"--idle"}, Kind::Value, "{on,off}",
                   "idle sleep: when tracking stops the anchors and tags sleep, listening for the hub once "
                   "per interval; the next scan or track wakes them (hub default: on)",
                   false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"on", "off"}, v);
                       a.idle = v;
                   }},
                  int_opt("--idle-ms", &Args::idle_ms, "MS",
                          "idle sleep: time between listens (100-10000, default 1000; the hub stores it); "
                          "waking takes up to this long")},
                 {}});
    c.push_back({"sleep", {}, "put the identified anchors and tags to sleep now (idle sleep)", {}, {}});
    c.push_back({"wake", {}, "wake every sleeping anchor and tag in range now", {}, {}});

    {
        Cmd b{"bench", {"delay"}, "bench calibration mode: each board's antenna delay", ranging_opts(), {}};
        b.opts.push_back(append("--pos", &Args::pos, "NAME=X[,Y[,Z]]",
                                "tape-measured position of a board on the bench in metres, e.g. "
                                "hub=0 anchor=2.0 tag=1.0 along a tape (repeat)"));
        b.opts.push_back(append("--dist", &Args::dist, "A-B=M",
                                "tape-measured distance, e.g. hub-anchor=2.000 (repeat)"));
        b.opts.push_back(float_opt("--prior-sigma", &Args::prior_sigma, "PRIOR_SIGMA",
                                   "trust in the factory delay, as range in metres (default 0.05)"));
        b.opts.push_back(flag("--self", &Args::self_cal,
                              "no tape: solve the delays and the bench layout together (needs many boards; "
                              "a tape layout is far better)"));
        b.opts.push_back(dim_opt());
        b.opts.push_back(int_opt("--side", &Args::side, "{1,-1}", "", {1, -1}, true));
        b.opts.push_back(flag("--dry-run", &Args::dry_run, "solve but store nothing"));
        b.opts.push_back(flag("--clear", &Args::clear, "remove the stored delays (back to uncalibrated)"));
        c.push_back(b);
    }
    {
        Cmd f{"field", {"layout"}, "field calibration mode: where the hub and anchors are", ranging_opts(), {}};
        f.opts.push_back({{"--layout"}, Kind::Value, "{flat,3d}",
                          "flat (default): the hub and anchors lie in one plane, e.g. flat on a floor or "
                          "table; 3d: anchors at different heights",
                          false, [](Args& a, const std::string& v) {
                              choose<std::string>(v, {"flat", "3d"}, v);
                              a.layout = v;
                          }});
        f.opts.push_back({{"--x-anchor"}, Kind::Value, "NAME",
                          "the anchor that sets the +x axis (default: the lowest address)", false,
                          [](Args& a, const std::string& v) { a.x_anchor = v; }});
        f.opts.push_back({{"--y-anchor"}, Kind::Value, "NAME",
                          "the anchor that sets the y direction: anywhere off the x axis, on the +y side "
                          "(--side -1: the -y side). Default: the next anchor by address",
                          false, [](Args& a, const std::string& v) { a.y_anchor = v; }});
        f.opts.push_back(int_opt("--side", &Args::side, "{1,-1}",
                                 "1: the y anchor is on the +y side (default); -1: on the -y side", {1, -1}));
        f.opts.push_back(dim_opt());
        f.opts.push_back(multi("--order", &Args::order, "ANCHOR",
                               "the anchors that set the axes, in order: +x, the y side, (3d) above. "
                               "--x-anchor and --y-anchor are the same for the first two"));
        f.opts.push_back(append("--z", &Args::z, "NAME=M", "3d: measured height of a board (repeat)"));
        f.opts.push_back(float_opt("--tag-z", &Args::tag_z, "TAG_Z",
                                   "tag height in metres above the hub (2D: fixed; 3D: starting value)"));
        f.opts.push_back(append("--dist", &Args::dist, "A-B=M", "tape-measured distance to hold in the fit (repeat)"));
        f.opts.push_back(int_opt("--up", &Args::up, "{1,-1}",
                                 "3d: the third anchor is above (default) or below the others", {1, -1}));
        f.opts.push_back(flag("--fixed-only", &Args::fixed_only, "range and use only the hub and anchors"));
        f.opts.push_back(flag("--tags-on-line", &Args::tags_on_line,
                              "1D: the tags stand on the hub-anchor line, so use their ranges"));
        f.opts.push_back(flag("--dry-run", &Args::dry_run, "solve but store nothing"));
        f.opts.push_back(flag("--clear", &Args::clear, "remove the stored positions"));
        c.push_back(f);
    }
    c.push_back({"ring", {}, "range every pair of boards and print statistics",
                 {int_opt("--rounds", &Args::rounds, "ROUNDS", "ranging rounds (default 50)"),
                  multi("--boards", &Args::boards, "NAME", "only these boards")},
                 {}});
    c.push_back({"idle", {}, "stop the running mode", {}, {}});
    c.push_back({"heartbeat", {}, "capture a Memfault heartbeat on the hub now and send it to nRF Cloud",
                 {flag("--dry-run", &Args::dry_run,
                       "collect the hub's Memfault chunks and keep them in the run folder, but upload nothing"),
                  float_opt("--seconds", &Args::seconds, "SECONDS",
                            "how long to wait for the diagnostics (default 10)")},
                 [](Args& a) { a.seconds = 10; }});
    c.push_back({"log", {}, "send one hub command as typed and show its answer lines",
                 {{{"--cmd"}, Kind::Value, "CMD", "e.g. \"mode track\" or \"pair 1a2b 3c4d 100\"", false,
                   [](Args& a, const std::string& v) { a.cmd = v; }},
                  float_opt("--seconds", &Args::seconds, "SECONDS",
                            "stop after this long (default: when the command ends)")},
                 {}});
    c.push_back({"devices", {}, "every board this PC has identified, with its name, power and last sighting",
                 {append("--name", &Args::name, "BOARD=NAME",
                         "name a board (by roster name, address, hardware ID or its current name); "
                         "BOARD= removes the name (repeat)"),
                  append("--forget", &Args::forget, "BOARD", "remove a board from the list (repeat)"),
                  append("--gating", &Args::gating, "TAG=on|off",
                         "motion gating for a tag (or all=on|off for every tag): a still tag then polls "
                         "once a second. Applied by `track` each time the tag shows up (repeat)")},
                 {}});
    c.push_back({"scenes", {}, "where each tag should stand, per scene (no hub needed); no option: list them",
                 {append("--new", &Args::new_scene, "SCENE", "add an empty scene (repeat)"),
                  append("--rename", &Args::rename_scene, "OLD=NEW", "rename a scene (repeat)"),
                  append("--delete", &Args::delete_scene, "SCENE", "delete a scene and its marks (repeat)"),
                  {{"--select"}, Kind::Value, "SCENE", "the scene `track` guides to, and --capture, --clear and "
                   "--tolerance act on; \"\" selects none", false,
                   [](Args& a, const std::string& v) { a.select_scene = v; }},
                  append("--capture", &Args::capture, "TAG=X,Y",
                         "record the tag's mark at this position, in metres, in the selected scene; a position given by "
                         "hand carries no calibration frame stamp (repeat)"),
                  append("--clear", &Args::clear_tag, "TAG", "remove the tag's mark from the selected scene (repeat)"),
                  append("--tolerance", &Args::tolerance, "TAG=M",
                         "how close, in metres, counts as on the mark (default 0.05, at least 0.01) (repeat)")},
                 {}});
    c.push_back({"ota", {}, "firmware update over Bluetooth, as nRF Connect Device Manager does it",
                 {{{"--device"}, Kind::Value, "NAME",
                   "the board: advertised name (ist-hub, ist-anchor, overAir, ...) or Bluetooth address; "
                   "without it, list the boards in range",
                   false, [](Args& a, const std::string& v) { a.device = v; }},
                  {{"--file"}, Kind::Value, "FILE", "the image: a .signed.bin, or a build's dfu_application.zip", false,
                   [](Args& a, const std::string& v) { a.file = v; }},
                  flag("--cloud", &Args::cloud, "the newest release nRF Cloud offers this board, instead of a file"),
                  flag("--check", &Args::check_only, "with --cloud: only say whether there is a newer release"),
                  {{"--mode"}, Kind::Value, "{test-confirm,confirm,test}",
                   "test-confirm (default): run once, confirm after it started; confirm: keep at once; "
                   "test: run once, revert at the next reset",
                   false,
                   [](Args& a, const std::string& v) {
                       choose<std::string>(v, {"test-confirm", "confirm", "test"}, v);
                       a.mode = v;
                   }},
                  flag("--confirm", &Args::confirm, "confirm the image the board runs (after a test-only update)")},
                 {}});
    c.push_back({"console", {}, "interactive: run commands on one connection and watch the hub's lines", {}, {}});
    {
        Cmd a{"all", {}, "scan, bench, field and track in one go", ranging_opts(),
              [](Args& x) { x.seconds = 10; }};
        a.opts.push_back(append("--pos", &Args::pos, "NAME=X[,Y[,Z]]", "as for bench"));
        a.opts.push_back(append("--dist", &Args::dist, "A-B=M", "as for bench"));
        a.opts.push_back({{"--layout"}, Kind::Value, "{flat,3d}", "as for field", false,
                          [](Args& x, const std::string& v) {
                              choose<std::string>(v, {"flat", "3d"}, v);
                              x.layout = v;
                          }});
        a.opts.push_back({{"--x-anchor"}, Kind::Value, "NAME", "as for field", false,
                          [](Args& x, const std::string& v) { x.x_anchor = v; }});
        a.opts.push_back({{"--y-anchor"}, Kind::Value, "NAME", "as for field", false,
                          [](Args& x, const std::string& v) { x.y_anchor = v; }});
        a.opts.push_back(int_opt("--side", &Args::side, "{1,-1}", "as for field", {1, -1}));
        a.opts.push_back(dim_opt());
        a.opts.push_back(float_opt("--seconds", &Args::seconds, "SECONDS", "tracking time (default 10)"));
        c.push_back(a);
    }
    return c;
}

const std::vector<Cmd>& cmds() {
    static const std::vector<Cmd> c = build_commands();
    return c;
}

const Cmd* find_cmd(const std::string& word) {
    for (auto& c : cmds()) {
        if (c.name == word) return &c;
        for (auto& a : c.aliases)
            if (a == word) return &c;
    }
    return nullptr;
}

bool looks_like_option(const std::string& t) {
    if (t.size() < 2 || t[0] != '-') return false;
    double x;
    return !parse_double(t, x);  // a negative number is a value
}

std::string opt_usage(const Opt& o) {
    const std::string& n = o.names.back();
    switch (o.kind) {
        case Kind::Flag: return std::format("[{}]", o.names.front());
        case Kind::Value:
        case Kind::Append: return std::format("[{} {}]", n, o.metavar);
        case Kind::Multi: return std::format("[{} {} [{} ...]]", n, o.metavar, o.metavar);
        case Kind::Optional: return std::format("[{} [{}]]", n, o.metavar);
    }
    return "";
}

std::string opt_names(const Opt& o) {
    std::vector<std::string> parts;
    for (auto& n : o.names) {
        switch (o.kind) {
            case Kind::Flag: parts.push_back(n); break;
            case Kind::Optional: parts.push_back(std::format("{} [{}]", n, o.metavar)); break;
            case Kind::Multi: parts.push_back(std::format("{} {} [{} ...]", n, o.metavar, o.metavar)); break;
            default: parts.push_back(std::format("{} {}", n, o.metavar));
        }
    }
    return join(parts, ", ");
}

std::string opts_help(const std::vector<Opt>& opts) {
    std::string out = "  -h, --help            show this help message and exit\n";
    for (auto& o : opts) {
        if (o.hidden) continue;
        std::string names = opt_names(o);
        if (names.size() <= 20)
            out += std::format("  {:<20}  {}\n", names, o.help);
        else
            out += std::format("  {}\n                        {}\n", names, o.help);
    }
    return out;
}

// Parse the options of one level. Returns the index of the first positional
// token (global level), or throws on one (command level).
size_t parse_opts(const std::vector<Opt>& opts, const std::vector<std::string>& argv, size_t i, Args& a,
                  bool stop_at_positional, const std::string& usage_line, const std::string& help_text) {
    auto fail = [&](const std::string& msg) { throw UsageError(msg, usage_line); };
    while (i < argv.size()) {
        std::string tok = argv[i];
        if (!looks_like_option(tok)) {
            if (stop_at_positional) return i;
            std::vector<std::string> rest(argv.begin() + static_cast<long>(i), argv.end());
            fail("unrecognized arguments: " + join(rest, " "));
        }
        if (tok == "-h" || tok == "--help") throw HelpRequested{help_text};
        std::optional<std::string> inline_val;
        if (auto eq = tok.find('='); eq != std::string::npos && starts_with(tok, "--")) {
            inline_val = tok.substr(eq + 1);
            tok = tok.substr(0, eq);
        }
        // Exact name, or a unique prefix of a long name.
        const Opt* opt = nullptr;
        std::vector<const Opt*> pre;
        for (auto& o : opts)
            for (auto& n : o.names) {
                if (n == tok) opt = &o;
                else if (starts_with(tok, "--") && starts_with(n, tok)) pre.push_back(&o);
            }
        if (!opt && pre.size() == 1) opt = pre[0];
        if (!opt) {
            if (pre.size() > 1) fail(std::format("ambiguous option: {}", tok));
            std::vector<std::string> rest(argv.begin() + static_cast<long>(i), argv.end());
            fail("unrecognized arguments: " + join(rest, " "));
        }
        const std::string& name = opt->names.back();
        ++i;
        auto apply = [&](const std::string& v) {
            try {
                opt->set(a, v);
            } catch (const ConvError& e) {
                fail(std::format("argument {}: {}", opt_names(*opt), e.msg));
            }
        };
        switch (opt->kind) {
            case Kind::Flag:
                if (inline_val) fail(std::format("argument {}: ignored explicit argument '{}'", name, *inline_val));
                apply("");
                break;
            case Kind::Optional:
                if (inline_val)
                    apply(*inline_val);
                else if (i < argv.size() && !looks_like_option(argv[i]))
                    apply(argv[i++]);
                else
                    apply("");
                break;
            case Kind::Value:
            case Kind::Append:
                if (inline_val)
                    apply(*inline_val);
                else if (i < argv.size() && !looks_like_option(argv[i]))
                    apply(argv[i++]);
                else
                    fail(std::format("argument {}: expected one argument", opt_names(*opt)));
                break;
            case Kind::Multi: {
                int n = 0;
                if (inline_val) {
                    apply(*inline_val);
                    ++n;
                }
                while (i < argv.size() && !looks_like_option(argv[i])) {
                    apply(argv[i++]);
                    ++n;
                }
                if (!n) fail(std::format("argument {}: expected at least one argument", opt_names(*opt)));
                break;
            }
        }
    }
    return i;
}

}  // namespace

const std::vector<std::string>& commands() {
    static const std::vector<std::string> words = [] {
        std::vector<std::string> w;
        for (auto& c : cmds()) {
            w.push_back(c.name);
            for (auto& a : c.aliases) w.push_back(a);
        }
        return w;
    }();
    return words;
}

bool is_command(const std::string& word) { return find_cmd(word) != nullptr; }

std::string Parser::usage(const std::string& command) const {
    if (const Cmd* c = find_cmd(command)) {
        std::string u = std::format("usage: {} {}", PROG, command);
        for (auto& o : c->opts)
            if (!o.hidden) u += " " + opt_usage(o);
        return u;
    }
    return std::format("usage: {} [-h] [--ble [NAME] | --port PORT | --sim N] [-v] [--out OUT] command ...", PROG);
}

std::string Parser::help(const std::string& command) const {
    if (const Cmd* c = find_cmd(command)) {
        return std::format("{}\n\n{}\n\noptions:\n{}", usage(command), c->help, opts_help(c->opts));
    }
    std::string out = std::format("{}\n\n{}\n\ncommands:\n", usage(), DESCRIPTION);
    for (auto& c : cmds()) {
        std::string n = c.name;
        if (!c.aliases.empty()) n += " (" + join(c.aliases, ", ") + ")";
        out += std::format("  {:<18}  {}\n", n, c.help);
    }
    out += "\noptions:\n" + opts_help(global_opts());
    out += std::format("\n`{} <command> --help` shows a command's options.\n", PROG);
    return out;
}

Args Parser::defaults(const std::string& command) const {
    Args a;
    a.command = command;
    if (const Cmd* c = find_cmd(command))
        if (c->defaults) c->defaults(a);
    return a;
}

Args Parser::parse(const std::vector<std::string>& argv) const {
    Args a;
    auto gopts = global_opts();
    size_t i = parse_opts(gopts, argv, 0, a, true, usage(), help());
    int links = (a.ble ? 1 : 0) + (a.port.empty() ? 0 : 1) + (a.sim.empty() ? 0 : 1);
    if (links > 1) throw UsageError("only one of --ble, --port and --sim may be given", usage());
    if (i >= argv.size()) throw UsageError("the following arguments are required: command", usage());
    const Cmd* c = find_cmd(argv[i]);
    if (!c) {
        std::vector<std::string> q;
        for (auto& w : commands()) q.push_back("'" + w + "'");
        throw UsageError(
            std::format("argument command: invalid choice: '{}' (choose from {})", argv[i], join(q, ", ")),
            usage());
    }
    Args global = a;
    a = defaults(argv[i]);
    a.ble = global.ble;
    a.port = global.port;
    a.sim = global.sim;
    a.verbose = global.verbose;
    a.seed = global.seed;
    a.fast = global.fast;
    a.out = global.out;
    parse_opts(c->opts, argv, i + 1, a, false, usage(argv[i]), help(argv[i]));
    return a;
}

std::vector<std::string> split_ble(std::vector<std::string> argv) {
    for (size_t i = 0; i + 1 < argv.size(); ++i)
        if (argv[i] == "--ble" && is_command(argv[i + 1])) argv[i] = "--ble=";
    return argv;
}

}  // namespace ist
