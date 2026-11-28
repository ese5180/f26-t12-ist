// Command line of istcal: global options, then a command and its options.
#pragma once

#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace ist {

struct Args {
    // global
    std::optional<std::string> ble;  // given: name or address ("" = default ist-hub)
    std::string port;
    std::string sim;
    bool verbose = false;
    int seed = 1;
    bool fast = false;
    std::string out = "cal_out";

    std::string command;  // as typed (bench or its old name delay, ...)

    // command options (each command uses some of them)
    int rounds = 50;
    std::vector<std::string> data, pos, dist, anchor, tags, order, z, boards;
    double prior_sigma = 0.05;
    int dim = 0;  // 0: not given
    int side = 1;
    int up = 1;
    bool dry_run = false;
    bool clear = false;
    double seconds = 0;
    std::string cal = "on";
    double tag_z = 0.0;
    bool no_ekf = false;
    double every = 1.0;
    double average = 1.0;  // track: seconds of fixes averaged into each shown position (0: none)
    bool push = false;
    bool fixed_only = false;
    bool tags_on_line = false;
    std::string layout = "flat";        // field: "flat" (one plane) or "3d"
    std::string x_anchor, y_anchor;     // field: the anchors that set the axes
    bool self_cal = false;              // bench: no tape, delays and layout together
    std::optional<std::string> cmd;
    std::vector<std::string> name, forget, gating;  // devices
    // track: the scene to guide to, record mode from the start, no LED guidance
    std::string scene;
    bool record = false, no_guide = false;
    // scenes
    std::vector<std::string> new_scene, rename_scene, delete_scene, capture, clear_tag, tolerance;
    std::optional<std::string> select_scene;  // "" deselects
    std::string anchor_lp;   // track, lowpower: "on", "off" or "" (leave the hub's setting)
    std::string tag_lp;      // track, lowpower: the same for the tags
    int anchor_sync_ms = 0;  // track, lowpower: re-sync interval, 0: leave it
    std::string idle;        // lowpower: idle sleep "on", "off" or "" (leave it)
    int idle_ms = 0;         // lowpower: idle listen interval (100-10000), 0: leave it
    // ota
    std::string device, file, mode = "test-confirm";
    bool cloud = false, confirm = false, check_only = false;
};

// A bad command line; what() is the problem, usage the line to show.
struct UsageError : std::runtime_error {
    UsageError(const std::string& msg, std::string usage_)
        : std::runtime_error(msg), usage(std::move(usage_)) {}
    std::string usage;
};

// --help: text is the help to print.
struct HelpRequested {
    std::string text;
};

class Parser {
public:
    // Throws UsageError or HelpRequested.
    Args parse(const std::vector<std::string>& argv) const;
    // The defaults of one command's options.
    Args defaults(const std::string& command) const;
    std::string usage(const std::string& command = "") const;
    std::string help(const std::string& command = "") const;
};

// The command words (with the old names delay and layout).
const std::vector<std::string>& commands();
bool is_command(const std::string& word);

// `--ble console` means the default hub, not a hub named "console": spell a
// bare --ble as --ble= when a command word follows it.
std::vector<std::string> split_ble(std::vector<std::string> argv);

}  // namespace ist
