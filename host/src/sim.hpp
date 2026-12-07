// A simulated hub and boards that speak the hub's `@` line protocol.
//
// Used by `istcal --sim ...` and the tests, so the whole host flow (identify,
// bench calibration, field calibration, tracking) runs without hardware. Each
// simulated board has a true position and a true antenna delay; measured
// ranges follow the same model as the firmware's: true distance plus both
// boards' delay errors, Gaussian noise and occasional multipath outliers.
//
// Like the real hub, the simulated one only works with boards it has
// identified (`scan`) and has the `mode` command.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "generator.hpp"
#include "protocol.hpp"
#include "solve.hpp"

namespace ist {

// What the simulated boards report in @I and @N: dwm1001_twr 1.6 (patch level
// per role: anchor 1, hub 2, tag 3) and its protocol version.
constexpr const char* SIM_FW_RELEASE = "1.6";
constexpr int SIM_PROTO = 4;

class Rng {
public:
    explicit Rng(uint64_t seed) : e_(seed) {}
    double random();                          // [0, 1)
    double uniform(double a, double b);
    double gauss(double mu, double sigma);
    int randint(int a, int b);                // a..b inclusive
    uint64_t bits64() { return e_(); }

private:
    std::mt19937_64 e_;
    std::optional<double> spare_;
};

struct SimBoard {
    int addr = 0;
    std::string hwid;
    std::string role;
    Vec3 pos{};
    double true_delay = 0;                 // per-direction delay that would be exact
    int delay = ANT_DELAY_NOMINAL;         // programmed
    long long cal_id = 0;
    uint32_t otp = 0;
    std::optional<std::array<int, 3>> stored;
    // While tracking: an ellipse (cx, cy, rx, ry, rad/s). ry = 0 moves the tag
    // back and forth along x, for the one-dimensional setup.
    std::optional<std::array<double, 5>> motion;
    // Tags: motion detection (dwm1001_twr CONFIG_TWR_MOTION). gated is the
    // tag's motion gating, reported the state the hub last printed (@X).
    bool sensor = true;
    bool gated = false;
    bool reported = false;
    // Tags: the LED byte the hub last sent (guide), and a button press the
    // tag has yet to report. A POLL carries the press once, then clears it.
    std::optional<int> guide;
    bool pressed = false;
    // Anchors: firmware with anchor low power (CONFIG_TWR_LP_ANCHOR_SYNC);
    // tags: with DW1000 deep sleep (CONFIG_TWR_LP_DW_SLEEP).
    bool lp = true;
    bool idle = true;    // answers the hub's SLEEP (false: firmware before 1.7)
    bool asleep = false; // in idle sleep: does not answer until a wake burst

    // Position at time t; no t (calibration) means standing still.
    Vec3 where(std::optional<double> t) const;
};

// One hub, then anchors, then tags. Give the counts, or just the total n (at
// least 3), which is split about evenly. The hub, anchors and tags lie flat
// in one plane; `raised` puts the third and later anchors at other heights
// (tags a little above the others), for 3D. Throws std::invalid_argument.
std::vector<SimBoard> default_layout(std::optional<int> n, int seed = 1,
                                     std::optional<int> anchors = std::nullopt,
                                     std::optional<int> tags = std::nullopt, bool raised = false);

class SimHub {
public:
    explicit SimHub(std::vector<SimBoard> boards, int seed = 2, bool pace = false);

    std::vector<SimBoard> boards;
    double noise = 0.02;
    double outlier_rate = 0.02;
    double fail_rate = 0.01;
    int period_ms = 100;
    double t = 0.0;
    int seq = 0;
    bool raw = false;
    bool moving = false;   // tags move only while tracking
    bool pace = false;     // run tracking in real time (interactive use)
    bool stop = false;     // set by the link: end the running command
    std::string mode = "idle";
    std::set<int> identified;  // filled by scan
    std::set<int> silent;      // boards that do not answer a scan
    bool fleet = true;         // built with the fleet layer (Memfault)
    int heartbeats = 0;        // captured, not yet exported over MDS
    bool lp_on = true;         // anchor low power while tracking (`lp anchors`)
    int lp_sync_ms = 5000;
    bool lp_tags = true;       // tag low power (`lp tags`)
    bool idle_on = true;       // idle sleep when tracking ends (`lp idle`)
    int idle_ms = 1000;
    std::set<int> hub_asleep;     // the boards the hub put to sleep (kept in its flash)

    // The hub restarts: its flash record survives, so it still wakes the boards.
    void reboot() {}
    // The hub loses its record (another hub, an erased one): the boards keep
    // sleeping and this hub does not know.
    void forget() { hub_asleep.clear(); }

    SimBoard& hub() { return boards[0]; }
    SimBoard& board(int addr);
    double truth(int a, int b) const;   // true distance between two still boards

    // The latest guide byte the hub was given for a tag, if any.
    std::optional<int> guide_of(int addr) { return board(addr).guide; }
    // The button on a tag is pressed: the next tracking cycle reports it once.
    void press_button(int addr) { board(addr).pressed = true; }

    // The answer lines of one command, produced as they are read.
    Generator<std::string> handle(std::string line);

private:
    Rng rng_;

    std::string id_line();
    std::string hello(const SimBoard& b);
    std::string diag(double dist, bool nlos);
    std::pair<double, bool> measure(const SimBoard& a, const SimBoard& b);
    std::pair<std::vector<std::string>, int> exchange(const SimBoard& init,
                                                      const std::vector<SimBoard*>& resp);
    SimBoard* use_board(const std::string& s);
    std::vector<SimBoard*> use_boards(const std::string& s);
    std::pair<std::vector<SimBoard*>, std::vector<SimBoard*>> roster();
    std::string status();

    Generator<std::string> dispatch(std::string cmd, std::vector<std::string> args);
    Generator<std::string> wake_burst(int ms);
    Generator<std::string> wake_if_needed();
    Generator<std::string> sleep_boards();
    Generator<std::string> cmd_scan(std::vector<std::string> args);
    Generator<std::string> cmd_mode(std::vector<std::string> args);
    Generator<std::string> cmd_pair(std::vector<std::string> args);
    Generator<std::string> cmd_ring(std::vector<std::string> args);
    Generator<std::string> cmd_track(std::vector<std::string> args);
    Generator<std::string> cmd_setcal(std::vector<std::string> args);
    Generator<std::string> cmd_setpos(std::vector<std::string> args);
    Generator<std::string> cmd_motion(std::vector<std::string> args);
    Generator<std::string> cmd_lp(std::vector<std::string> args);
    Generator<std::string> cmd_guide(std::vector<std::string> args);
    void gating_off();  // what the hub's broadcast "gating off" does
    Generator<std::string> ring(int rounds, std::vector<SimBoard*> bs, std::string name,
                                std::vector<SimBoard*> tags);
    Generator<std::string> track(int rounds, std::vector<SimBoard*> tags,
                                 std::vector<SimBoard*> anchors);
};

}  // namespace ist
