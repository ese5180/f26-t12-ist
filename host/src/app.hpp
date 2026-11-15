// istcal: identify the boards, calibrate them and track tags through the hub.
//
// The hub board does the radio work in the mode this program selects (track,
// bench, field) and forwards raw ranges; this program does the math. The hub
// plus one anchor work in one dimension, plus two anchors in two, plus three
// in three.
//
// Every command writes to cal_out/<time>-<command>/ (raw.log with every line
// sent and received, plus CSV/JSON results) and keeps the latest roster,
// calibration and layout in cal_out/ itself, so later steps find them.
#pragma once

#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "cli.hpp"
#include "json.hpp"
#include "link.hpp"
#include "protocol.hpp"
#include "solve.hpp"
#include "util.hpp"

namespace ist {

namespace fs = std::filesystem;

using Done = std::function<bool(const Message&)>;
using OnMsg = std::function<void(const Message&)>;

Done is_done(char kind, const char* first = nullptr);

// A link, the roster and the output folder.
class Session {
public:
    Session(std::shared_ptr<Link> link, fs::path out, const std::string& command, bool verbose = false);
    ~Session();

    std::shared_ptr<Link> link;
    fs::path out;
    fs::path run_dir;
    bool verbose = false;
    std::vector<Board> roster;

    void begin(const std::string& command);  // a new output folder
    void set_verbose(bool on);
    void close();

    void load_roster();
    void save_roster();
    Board& board(const std::string& key);  // by name, address or (unique) role
    std::string name(int addr) const;
    Board& hub();
    std::vector<Board*> anchors();
    std::vector<Board*> fixed();  // the hub, then the anchors
    std::vector<Board*> tags();
    std::map<int, int> delays() const;

    // Send one command and collect its @ messages until done(msg).
    std::vector<Message> run(const std::string& cmd, const Done& done, double idle = 5.0,
                             const OnMsg& on_msg = {});
    void stop_hub(double wait = 3.0);
    std::vector<Board>& identify(int rounds = 3, bool quiet = false);
    std::vector<std::string> hub_mode();

private:
    std::ofstream log_;
};

void assign_names(std::vector<Board>& boards);
void print_roster(Session& s);
int pick_dim(Session& s, int requested, std::optional<int> n_anchors = std::nullopt);

std::vector<Range> run_ring(Session& s, const std::vector<Board*>& boards, int rounds);
double correction_m(const std::map<int, int>& delays, int a, int b);
bool calibrated(const Session& s);
std::optional<Json> load_layout(const Session& s);

// One row of track.csv.
struct TrackRow {
    double t = 0;
    int cycle = 0;
    std::string tag, cal;
    Vec3 pos{};
    int ranges = 0;
    double rms = 0, off = 0;
    std::string method;
};

void cmd_status(Session& s, const Args& a);
std::optional<DelayResult> cmd_bench(Session& s, const Args& a);
std::map<std::string, Vec3> cmd_field(Session& s, const Args& a);
std::vector<TrackRow> cmd_track(Session& s, const Args& a);
int stream(Session& s, const std::optional<std::string>& cmd, double seconds = 0.0,
           double quiet_after = 2.0);

// Reads one console line; nothing at the end of input.
using InputFn = std::function<std::optional<std::string>(const std::string& prompt)>;
void cmd_console(Session& s, const Args& a, const Parser& parser, InputFn input = {});

void dispatch(Session& s, const Args& a, const Parser& parser);
std::shared_ptr<Link> open_link(const Args& a);

int run_main(const std::vector<std::string>& argv);

}  // namespace ist
