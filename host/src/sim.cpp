#include "sim.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <stdexcept>

#include "util.hpp"

namespace ist {

// ---- random numbers ----

double Rng::random() { return static_cast<double>(e_() >> 11) * (1.0 / 9007199254740992.0); }

double Rng::uniform(double a, double b) { return a + (b - a) * random(); }

double Rng::gauss(double mu, double sigma) {
    if (spare_) {
        double z = *spare_;
        spare_.reset();
        return mu + sigma * z;
    }
    double u1;
    do u1 = random();
    while (u1 <= 0.0);
    double u2 = random();
    double r = std::sqrt(-2.0 * std::log(u1));
    spare_ = r * std::sin(2 * 3.14159265358979323846 * u2);
    return mu + sigma * r * std::cos(2 * 3.14159265358979323846 * u2);
}

int Rng::randint(int a, int b) {
    return a + static_cast<int>(random() * (static_cast<double>(b) - a + 1));
}

// ---- boards ----

Vec3 SimBoard::where(std::optional<double> t) const {
    if (!motion || !t) return pos;
    auto [cx, cy, rx, ry, w] = *motion;
    return {cx + rx * std::cos(w * *t), cy + ry * std::sin(w * *t), pos[2]};
}

// Anchor places, in the order they are used. One anchor: a line along x. Two:
// a plane. Raised (3D), the third is higher, so three span all three dimensions.
static const Vec3 ANCHOR_SPOTS[] = {{4.0, 0.0, 1.0}, {4.0, 3.0, 1.0}, {0.0, 3.0, 2.2},
                                    {2.0, 4.5, 1.6}, {5.5, 1.5, 1.0}, {-1.5, 1.5, 2.0}};

std::vector<SimBoard> default_layout(std::optional<int> n, int seed, std::optional<int> anchors,
                                     std::optional<int> tags, bool raised) {
    if (!anchors || !tags) {
        if (!n || *n < 3) throw std::invalid_argument("simulate at least 3 boards (hub, anchor, tag)");
        tags = std::max(1, (*n - 1) / 2);
        anchors = *n - 1 - *tags;
    }
    if (*anchors < 1 || *tags < 1)
        throw std::invalid_argument("simulate at least one anchor and one tag");
    Rng rng(static_cast<uint64_t>(seed));
    std::vector<SimBoard> boards;
    const int na = *anchors, total = 1 + *anchors + *tags;
    for (int i = 0; i < total; ++i) {
        SimBoard b;
        b.role = i == 0 ? "hub" : (i <= na ? "anchor" : "tag");
        if (b.role == "hub") {
            b.pos = {0.0, 0.0, 1.0};
        } else if (b.role == "anchor") {
            b.pos = ANCHOR_SPOTS[(i - 1) % 6];
            if (!raised) b.pos[2] = 1.0;
        } else {
            int k = i - na - 1;
            double w = 0.6 + 0.1 * i;
            if (na == 1) {
                b.pos = {1.2 + 0.9 * k, 0.0, 1.0};
                b.motion = std::array<double, 5>{2.0, 0.0, 1.2 + 0.2 * (i % 3), 0.0, w};
            } else {
                b.pos = {1.2 + 0.9 * k, 1.0 + 0.6 * (k % 2), raised && na > 2 ? 1.3 : 1.0};
                double rad = 0.8 + 0.2 * (i % 3);
                b.motion = std::array<double, 5>{2.0, 1.5, rad, rad, w};
            }
        }
        int factory = 16460 + rng.randint(-15, 15);
        b.true_delay = factory + rng.uniform(-8, 8);
        // Addresses rise in placement order, so anchor1 (lowest anchor address)
        // is the one on +x and the simulator frame matches the layout convention.
        b.addr = 0x1000 + 0x0400 * i + rng.randint(0, 0x3FF);
        b.hwid = std::format("{:016x}", rng.bits64());
        b.otp = (static_cast<uint32_t>(factory) << 16) | static_cast<uint32_t>(factory);
        boards.push_back(b);
    }
    return boards;
}

// ---- hub ----

namespace {
struct NotIdentified {
    int addr;
};
struct BadArgs {};

int arg_int(const std::vector<std::string>& a, size_t i, int base = 10) {
    if (i >= a.size()) throw BadArgs{};
    long long v;
    if (!parse_int(a[i], v, base)) throw BadArgs{};
    return static_cast<int>(v);
}

const char* const MODES[] = {"idle", "track", "bench", "field"};

// Restores a value when the scope ends (Python's try/finally).
template <class T>
struct Restore {
    T& ref;
    T value;
    ~Restore() { ref = value; }
};
}  // namespace

SimHub::SimHub(std::vector<SimBoard> b, int seed, bool pace_)
    : boards(std::move(b)), pace(pace_), rng_(static_cast<uint64_t>(seed)) {}

SimBoard& SimHub::board(int addr) {
    for (auto& b : boards)
        if (b.addr == addr) return b;
    throw std::out_of_range(std::format("no simulated board {:04x}", addr));
}

double SimHub::truth(int a, int b) const {
    const SimBoard *pa = nullptr, *pb = nullptr;
    for (auto& x : boards) {
        if (x.addr == a) pa = &x;
        if (x.addr == b) pb = &x;
    }
    if (!pa || !pb) throw std::out_of_range("no such simulated board");
    return dist(pa->pos, pb->pos);
}

std::string SimHub::id_line() {
    auto& h = hub();
    return std::format("@I {:04x} {} {:08x} {} 1500 {} hub {}", h.addr, h.hwid, h.otp, h.delay, h.cal_id, SIM_PROTO);
}

std::string SimHub::hello(const SimBoard& b) {
    auto pos = b.stored.value_or(std::array<int, 3>{0, 0, 0});
    int patch = b.role == "anchor" ? 1 : b.role == "hub" ? 2 : 3;
    return std::format("@N {:04x} {} {:08x} {} {} {} {} {} {} {} {}.{} {}", b.addr, b.hwid, b.otp, b.delay,
                       b.cal_id, b.role, b.stored ? 1 : 0, pos[0], pos[1], pos[2], SIM_FW_RELEASE, patch, SIM_PROTO);
}

std::string SimHub::diag(double d, bool nlos) {
    const double pacc = 118;
    double rx = -62 - 20 * std::log10(std::max(d, 0.3)) + rng_.gauss(0, 0.5);
    double fp = rx - (nlos ? rng_.uniform(11, 16) : rng_.uniform(1.5, 4));
    long long cir = static_cast<long long>(std::pow(10, (rx + A_PRF64) / 10) * pacc * pacc / 131072);
    long long f = static_cast<long long>(std::sqrt(std::pow(10, (fp + A_PRF64) / 10) * pacc * pacc / 3));
    return std::format("{} {} {} {} {}", f, f, f, std::max(cir, 1LL), 118);
}

std::pair<double, bool> SimHub::measure(const SimBoard& a, const SimBoard& b) {
    std::optional<double> tt;
    if (moving) tt = t;
    double d = dist(a.where(tt), b.where(tt));
    double offset = M_PER_DTU * ((a.true_delay - a.delay) + (b.true_delay - b.delay));
    bool nlos = rng_.random() < outlier_rate;
    double extra = nlos ? rng_.uniform(0.2, 0.8) : 0.0;
    return {d + offset + rng_.gauss(0, noise) + extra, nlos};
}

std::pair<std::vector<std::string>, int> SimHub::exchange(const SimBoard& init,
                                                          const std::vector<SimBoard*>& resp) {
    seq = (seq + 1) & 0xFF;
    std::vector<std::string> lines;
    int ok = 0;
    for (auto r : resp) {
        if (rng_.random() < fail_rate) {
            lines.push_back(std::format("@F {} {:04x} {:04x} 4", seq, init.addr, r->addr));
            continue;
        }
        auto [m, nlos] = measure(init, *r);
        std::string extra;
        if (raw) {
            long long db = 1500LL * 65536, da = 1000LL * 65536 + 7;
            double tof = m / M_PER_DTU;
            long long ra = std::llround(2 * tof + static_cast<double>(db));
            long long rb = std::llround(2 * tof + static_cast<double>(da));
            extra = std::format(" {} {} {} {}", ra, rb, da, db);
        }
        lines.push_back(std::format("@R {} {:04x} {:04x} {} {}{}", seq, init.addr, r->addr,
                                    std::llround(m * 1000), diag(m, nlos), extra));
        ++ok;
    }
    t += 0.004 + 0.002 * static_cast<double>(resp.size());
    return {lines, ok};
}

// A board the hub may use: itself, or one it has identified.
SimBoard* SimHub::use_board(const std::string& s) {
    long long a;
    if (!parse_int(s, a, 16)) throw BadArgs{};
    SimBoard* b = nullptr;
    for (auto& x : boards)
        if (x.addr == a) b = &x;
    if (!b || (b != &hub() && !identified.count(b->addr))) throw NotIdentified{static_cast<int>(a)};
    return b;
}

std::vector<SimBoard*> SimHub::use_boards(const std::string& s) {
    std::vector<SimBoard*> out;
    for (auto& x : split(s, ',')) out.push_back(use_board(x));
    return out;
}

// (fixed boards: hub then anchors, tags) among the identified ones.
std::pair<std::vector<SimBoard*>, std::vector<SimBoard*>> SimHub::roster() {
    std::vector<SimBoard*> fixed{&hub()}, tags;
    for (size_t i = 1; i < boards.size(); ++i) {
        auto& b = boards[i];
        if (!identified.count(b.addr)) continue;
        if (b.role == "anchor") fixed.push_back(&b);
        if (b.role == "tag") tags.push_back(&b);
    }
    return {fixed, tags};
}

std::string SimHub::status() {
    auto [fixed, tags] = roster();
    int na = static_cast<int>(fixed.size()) - 1;
    return std::format("@M {} {} {} {}", mode, std::min(na, 3), na, tags.size());
}

Generator<std::string> SimHub::handle(std::string line) {
    auto f = split_ws(line);
    if (!f.empty() && f[0] == "uwb") f.erase(f.begin());
    if (f.empty()) co_return;
    std::string cmd = f[0];
    std::vector<std::string> args(f.begin() + 1, f.end());
    auto g = dispatch(cmd, args);
    while (true) {
        std::optional<std::string> l;
        std::string error;
        try {
            l = g.next();
        } catch (const NotIdentified& e) {
            error = std::format("@E {:04x} not identified: scan first", e.addr);
        } catch (const BadArgs&) {
            error = std::format("@E {}: bad arguments", cmd);
        }
        if (!error.empty()) {
            co_yield error;
            co_return;
        }
        if (!l) co_return;
        co_yield std::move(*l);
    }
}

// Idle sleep, as the hub firmware does it: a wake burst before a command that
// needs the boards (scan, mode track|bench|field, track, pair, ring, setcal,
// setpos, motion) when it put any to sleep, or once after a reboot.
Generator<std::string> SimHub::wake_burst(int ms) {
    int burst = ms + 7 + 2 + 5 + ms / 10;
    for (int left = burst; left > 0; left -= 1000) {
        co_yield std::format("@Y wake {}", left);
        if (pace) sleep_s(std::min(left, 1000) / 1000.0);
    }
    for (auto& b : boards) b.asleep = false;
    hub_asleep.clear();
    woke_since_boot = true;
    co_yield "@Y wake done";
}

Generator<std::string> SimHub::wake_if_needed() {
    if (!hub_asleep.empty()) {
        IST_YIELD_FROM(wake_burst(idle_ms));
    } else if (!woke_since_boot && idle_on) {
        IST_YIELD_FROM(wake_burst(10000));  // no stored setting in the simulator
    }
}

// SLEEP to the identified anchors and tags; boards before 1.7 do not answer.
Generator<std::string> SimHub::sleep_boards() {
    int listed = 0, acked = 0;
    for (auto& b : boards) {
        if (&b == &hub() || !identified.count(b.addr) || hub_asleep.count(b.addr)) continue;
        ++listed;
        if (!b.idle) continue;
        b.asleep = true;
        hub_asleep.insert(b.addr);
        ++acked;
        co_yield std::format("@Y {:04x} asleep 1", b.addr);
    }
    co_yield std::format("@Y sleep {} {}", acked, listed);
}

Generator<std::string> SimHub::dispatch(std::string cmd, std::vector<std::string> args) {
    static const std::set<std::string> uses_boards{"scan", "track", "pair", "ring", "setcal", "setpos", "motion"};
    if (uses_boards.count(cmd) || (cmd == "mode" && !args.empty() && args[0] != "idle"))
        IST_YIELD_FROM(wake_if_needed());
    if (cmd == "id") {
        co_yield id_line();
    } else if (cmd == "scan") {
        IST_YIELD_FROM(cmd_scan(args));
    } else if (cmd == "mode") {
        IST_YIELD_FROM(cmd_mode(args));
    } else if (cmd == "pair") {
        IST_YIELD_FROM(cmd_pair(args));
    } else if (cmd == "ring") {
        IST_YIELD_FROM(cmd_ring(args));
    } else if (cmd == "track") {
        IST_YIELD_FROM(cmd_track(args));
    } else if (cmd == "setcal") {
        IST_YIELD_FROM(cmd_setcal(args));
    } else if (cmd == "setpos") {
        IST_YIELD_FROM(cmd_setpos(args));
    } else if (cmd == "motion") {
        IST_YIELD_FROM(cmd_motion(args));
    } else if (cmd == "guide") {
        IST_YIELD_FROM(cmd_guide(args));
    } else if (cmd == "lp") {
        IST_YIELD_FROM(cmd_lp(args));
    } else if (cmd == "timing") {
        co_yield std::format("@G 1500 1000 1000 {} {}", period_ms, raw ? 1 : 0);
    } else if (cmd == "raw") {
        if (args.empty()) throw BadArgs{};
        raw = args[0] != "0";
        co_yield std::format("@G 1500 1000 1000 {} {}", period_ms, raw ? 1 : 0);
    } else if (cmd == "heartbeat") {
        if (fleet) ++heartbeats;
        co_yield std::format("@H {}", fleet ? 1 : 0);
    } else if (cmd == "sleep") {
        IST_YIELD_FROM(sleep_boards());
    } else if (cmd == "wake") {
        IST_YIELD_FROM(wake_burst(idle_ms));
    } else if (cmd == "stop") {
        co_return;
    } else {
        co_yield std::format("@E unknown command '{}'", cmd);
    }
}

Generator<std::string> SimHub::cmd_scan(std::vector<std::string> args) {
    int rounds = args.empty() ? 3 : arg_int(args, 0);
    gating_off();
    identified.clear();
    for (size_t i = 1; i < boards.size(); ++i)
        if (!silent.count(boards[i].addr) && !boards[i].asleep) identified.insert(boards[i].addr);
    co_yield hello(hub());
    for (int r = 0; r < rounds; ++r) {
        if (r == 0)
            for (size_t i = 1; i < boards.size(); ++i)
                if (identified.count(boards[i].addr)) {
                    SimBoard& b = boards[i];
                    co_yield hello(b);
                    if (b.role == "tag" && b.sensor) {
                        // The hub's first sighting of a tag with motion detection.
                        b.reported = b.gated;
                        co_yield std::format("@X {:04x} moving 0", b.addr);
                        co_yield std::format("@X {:04x} gating {}", b.addr, b.gated ? 1 : 0);
                    }
                }
        co_yield std::format("@S {} {}", r, identified.size());
    }
    co_yield std::format("@D scan {}", identified.size() + 1);
}

Generator<std::string> SimHub::cmd_mode(std::vector<std::string> args) {
    if (args.empty()) {
        co_yield status();
        co_return;
    }
    std::string m = args[0];
    int rounds = args.size() > 1 ? arg_int(args, 1) : 0;
    if (std::find(std::begin(MODES), std::end(MODES), m) == std::end(MODES) || rounds < 0)
        throw BadArgs{};
    auto [fixed, tags] = roster();
    if ((m == "track" && (fixed.size() < 2 || tags.empty())) || (m == "field" && fixed.size() < 2) ||
        (m == "bench" && fixed.size() + tags.size() < 2)) {
        co_yield std::format("@E mode {}: too few identified boards (scan)", m);
        co_return;
    }
    if (m != "track") gating_off();
    mode = m;
    co_yield status();
    if (m == "idle") co_return;
    {
        Restore<std::string> back{mode, "idle"};
        if (m == "track") {
            IST_YIELD_FROM(track(rounds, tags, fixed));
        } else if (m == "bench") {
            std::vector<SimBoard*> all = fixed;
            all.insert(all.end(), tags.begin(), tags.end());
            IST_YIELD_FROM(ring(rounds, all, "ring", {}));
        } else {
            IST_YIELD_FROM(ring(rounds, fixed, "field", tags));
        }
    }
    co_yield status();
}

Generator<std::string> SimHub::cmd_pair(std::vector<std::string> args) {
    if (args.size() < 3) throw BadArgs{};
    SimBoard* a = use_board(args[0]);
    SimBoard* b = use_board(args[1]);
    int n = arg_int(args, 2);
    int ok = 0;
    for (int i = 0; i < n; ++i) {
        auto [lines, k] = exchange(*a, {b});
        ok += k;
        for (auto& l : lines) co_yield l;
    }
    co_yield std::format("@D pair {} {}", ok, n);
}

// All pairs of `bs`, then (field mode) every tag to all of them. rounds 0: until stopped.
Generator<std::string> SimHub::ring(int rounds, std::vector<SimBoard*> bs, std::string name,
                                    std::vector<SimBoard*> tags) {
    int ok = 0, total = 0, r = 0;
    while ((rounds == 0 || r < rounds) && !stop) {
        ++r;
        for (size_t i = 0; i < bs.size(); ++i) {
            std::vector<SimBoard*> others;
            for (size_t j = 0; j < bs.size(); ++j)
                if (j != i) others.push_back(bs[j]);
            auto [lines, k] = exchange(*bs[i], others);
            ok += k;
            total += static_cast<int>(others.size());
            for (auto& l : lines) co_yield l;
        }
        for (auto tag : tags) {
            auto [lines, k] = exchange(*tag, bs);
            ok += k;
            total += static_cast<int>(bs.size());
            for (auto& l : lines) co_yield l;
        }
        if (rounds == 0 && pace) sleep_s(0.05);
    }
    co_yield std::format("@D {} {} {}", name, ok, total);
}

Generator<std::string> SimHub::cmd_ring(std::vector<std::string> args) {
    int rounds = arg_int(args, 0);
    if (rounds < 1 || args.size() < 2) throw BadArgs{};
    IST_YIELD_FROM(ring(rounds, use_boards(args[1]), "ring", {}));
}

Generator<std::string> SimHub::track(int rounds, std::vector<SimBoard*> tags,
                                     std::vector<SimBoard*> anchors) {
    // A tag drops a press made before the session; it cannot land in a later scene.
    for (auto& b : boards) b.pressed = false;
    co_yield std::format("@A {} {}", period_ms, anchors.size());
    // Anchor low power: the anchors that answer the hub's schedule, then a
    // re-sync (with their counters) every lp_sync_ms of tracking time.
    // `lp anchors on|off` while tracking takes effect at the next re-sync.
    std::vector<SimBoard*> lp_anchors;
    bool lp_now = false;
    auto lp_switch = [&](bool on) {
        std::vector<std::string> out;
        lp_now = on;
        if (on) {
            for (auto a : anchors)
                if (a->role == "anchor") {
                    out.push_back(std::format("@Y {:04x} sync {}", a->addr, a->lp ? 1 : 0));
                    if (a->lp) lp_anchors.push_back(a);
                }
        } else {
            for (auto a : lp_anchors) out.push_back(std::format("@Y {:04x} sync 0", a->addr));
            lp_anchors.clear();
        }
        return out;
    };
    if (lp_on)
        for (auto& l : lp_switch(true)) co_yield l;
    std::map<int, int> slept;  // tag -> last reported sleep state
    int sync_every = std::max(1, lp_sync_ms / std::max(1, period_ms));
    int cyc = 0;
    {
        moving = true;
        Restore<bool> back{moving, false};
        while ((rounds == 0 || cyc < rounds) && !stop) {
            t = cyc * period_ms / 1000.0;
            for (auto tag : tags) {
                auto [lines, ok] = exchange(*tag, anchors);
                for (auto& l : lines) co_yield l;
                int sl = (tag->lp && lp_tags) ? 1 : 0;  // the tag's POLL says it
                if (!slept.count(tag->addr) || slept[tag->addr] != sl) {
                    slept[tag->addr] = sl;
                    co_yield std::format("@Y {:04x} sleep {}", tag->addr, sl);
                }
                if (tag->sensor && tag->gated != tag->reported) {
                    // The tag's POLL confirms the gating the hub sent it.
                    tag->reported = tag->gated;
                    co_yield std::format("@X {:04x} gating {}", tag->addr, tag->gated ? 1 : 0);
                }
                if (tag->pressed) {
                    // The tag's POLL carries its button press; the latch clears.
                    tag->pressed = false;
                    co_yield std::format("@X {:04x} mark 1", tag->addr);
                }
                co_yield std::format("@K {} {:04x} {} {}", cyc, tag->addr, ok, anchors.size());
            }
            ++cyc;
            if (cyc % sync_every == 0) {
                for (auto a : lp_anchors)
                    co_yield std::format("@Y {:04x} stat {} {} {} 0 0", a->addr, cyc * tags.size(),
                                         cyc * tags.size(), rng_.randint(-30, 30));
                if (lp_on != lp_now)
                    for (auto& l : lp_switch(lp_on)) co_yield l;
            }
            if (pace) sleep_s(period_ms / 1000.0);
        }
    }
    for (auto tag : tags) tag->gated = false;  // the tracking session ended
    for (auto a : lp_anchors) co_yield std::format("@Y {:04x} sync 0", a->addr);
    if (idle_on) IST_YIELD_FROM(sleep_boards());  // session over: the boards sleep
    co_yield std::format("@T {}", cyc);
}

Generator<std::string> SimHub::cmd_track(std::vector<std::string> args) {
    int rounds = arg_int(args, 0);
    if (args.size() < 3) throw BadArgs{};
    auto tags = use_boards(args[1]);
    std::vector<SimBoard*> anchors{&hub()};
    for (auto b : use_boards(args[2]))
        if (b != &hub()) anchors.push_back(b);
    IST_YIELD_FROM(track(rounds, tags, anchors));
}

Generator<std::string> SimHub::cmd_setcal(std::vector<std::string> args) {
    if (args.size() < 2) throw BadArgs{};
    SimBoard* b = use_board(args[0]);
    int delay = arg_int(args, 1);
    b->delay = delay ? delay : ANT_DELAY_NOMINAL;
    b->cal_id = (args.size() > 2 && delay) ? arg_int(args, 2) : 0;
    co_yield std::format("@C {:04x} 0 {}", b->addr, b->delay);
}

void SimHub::gating_off() {
    for (auto& b : boards) b.gated = false;
}

// motion <addr|all> <on|off>. While tracking, the tag takes it with the hub's
// next response and the track loop reports it; otherwise it answers at once.
Generator<std::string> SimHub::cmd_motion(std::vector<std::string> args) {
    if (args.size() != 2 || (args[1] != "on" && args[1] != "off")) throw BadArgs{};
    bool on = args[1] == "on";
    std::vector<SimBoard*> targets;
    if (args[0] == "all") {
        for (auto& b : boards)
            if (b.role == "tag" && identified.count(b.addr)) targets.push_back(&b);
    } else {
        SimBoard* b = use_board(args[0]);
        if (b->role != "tag") {
            co_yield std::format("@E {:04x} is not an identified tag (scan)", b->addr);
            co_return;
        }
        targets.push_back(b);
    }
    for (auto b : targets) {
        if (!b->sensor) {
            if (!moving) co_yield std::format("@X {:04x} missing", b->addr);
            continue;
        }
        b->gated = on;
        if (!moving) {
            b->reported = on;
            co_yield std::format("@X {:04x} gating {}", b->addr, on ? 1 : 0);
        }
    }
}

// guide <addr> <byte>: the LED state for a tag, two hex digits. The hub holds
// it for the tag's next POLL and answers nothing.
Generator<std::string> SimHub::cmd_guide(std::vector<std::string> args) {
    long long byte;
    if (args.size() != 2 || args[1].size() > 2 || !parse_int(args[1], byte, 16) || byte < 0 || byte > 0xff)
        throw BadArgs{};
    SimBoard* b = use_board(args[0]);
    if (b->role != "tag") throw BadArgs{};
    b->guide = static_cast<int>(byte);
    co_return;
}

// lp [anchors|tags|idle] [on|off] [ms]: low power while tracking, idle sleep
// after it. Every form answers @Y idle first and @Y lp last, as the hub does.
Generator<std::string> SimHub::cmd_lp(std::vector<std::string> args) {
    if (!args.empty() && args[0] == "idle") {
        if (args.size() > 1) {
            if ((args[1] != "on" && args[1] != "off") || args.size() > 3) throw BadArgs{};
            int ms = args.size() > 2 ? arg_int(args, 2) : idle_ms;
            if (ms < 100 || ms > 10000) throw BadArgs{};
            idle_on = args[1] == "on";
            idle_ms = ms;
        }
        co_yield std::format("@Y idle {} {}", idle_on ? 1 : 0, idle_ms);
        co_yield std::format("@Y lp {} {} {}", lp_on ? 1 : 0, lp_sync_ms, lp_tags ? 1 : 0);
        co_return;
    }
    size_t a = 0;
    bool tags = false;
    if (!args.empty() && (args[0] == "anchors" || args[0] == "tags")) {
        tags = args[0] == "tags";
        a = 1;
    }
    if (args.size() > a) {
        if (args[a] != "on" && args[a] != "off") throw BadArgs{};
        bool on = args[a] == "on";
        if (tags) {
            if (args.size() > a + 1) throw BadArgs{};
            lp_tags = on;
        } else {
            int ms = args.size() > a + 1 ? arg_int(args, a + 1) : lp_sync_ms;
            if (ms < 500 || ms > 600000) throw BadArgs{};
            lp_on = on;
            lp_sync_ms = ms;  // a running session keeps its interval
        }
    } else if (a == 1) {
        throw BadArgs{};
    }
    co_yield std::format("@Y idle {} {}", idle_on ? 1 : 0, idle_ms);
    co_yield std::format("@Y lp {} {} {}", lp_on ? 1 : 0, lp_sync_ms, lp_tags ? 1 : 0);
}

Generator<std::string> SimHub::cmd_setpos(std::vector<std::string> args) {
    if (args.size() < 4) throw BadArgs{};
    SimBoard* b = use_board(args[0]);
    std::array<int, 3> xyz{arg_int(args, 1), arg_int(args, 2), arg_int(args, 3)};
    int flags = args.size() > 4 ? arg_int(args, 4) : 0;
    if (flags & 4) {
        b->stored.reset();
    } else if (flags & 1) {
        if (b->role == "tag") {
            co_yield std::format("@P {:04x} -1", b->addr);
            co_return;
        }
        b->stored = xyz;
    }
    if (flags & 5) co_yield std::format("@P {:04x} 0", b->addr);
}

}  // namespace ist
