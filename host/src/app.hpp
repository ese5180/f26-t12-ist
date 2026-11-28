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

#include <atomic>
#include <filesystem>
#include <fstream>
#include <functional>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "cli.hpp"
#include "devices.hpp"
#include "json.hpp"
#include "link.hpp"
#include "protocol.hpp"
#include "scenes.hpp"
#include "solve.hpp"
#include "upload.hpp"
#include "util.hpp"

namespace ist {

namespace fs = std::filesystem;

using Done = std::function<bool(const Message&)>;

// What the hub reports of an anchor's low power (@Y lines, dwm1001_twr
// 1.5.0 or later): synced = it receives only in the hub's windows while
// tracking; the counters come from its last re-sync answer.
struct AnchorLp {
    bool synced = false;
    bool stats = false;  // at least one @Y ... stat line
    long long windows = 0, polls = 0;
    int drift_us = 0;
    int wake_fail = 0, lease_exp = 0;
};

// The hub's low-power settings (@Y lp <anchors> <sync_ms> [<tags>]).
struct HubLp {
    bool anchors = true;
    int sync_ms = 5000;
    bool tags = true;
    bool has_tags = false;  // hubs before the tag switch send only two fields
};

// The hub's idle sleep setting (@Y idle <on> <interval_ms>, dwm1001_twr
// 1.7 or later): when tracking ends the boards sleep and listen once per
// interval for the hub's wake burst.
struct HubIdle {
    bool on = true;
    int interval_ms = 1000;
};

// Low-power settings to apply while a command runs (the GUI's buttons):
// -1 leave, 0 off, 1 on. `track` sends them to the hub at the next tag cycle.
struct LpWant {
    std::atomic<int> anchors{-1}, tags{-1};
    std::atomic<int> idle{-1}, idle_ms{0};  // idle sleep, sent as `lp idle on|off [ms]`
};
using OnMsg = std::function<void(const Message&)>;

// What tracking reports as it runs, for a live display (the GUI).
struct TrackEvent {
    enum class Kind { Start, Cycle, Stop };
    Kind kind = Kind::Start;
    // Start: the dimension (0: no fixed-board positions, ranges only), the
    // fixed boards' positions with and without the corrections, the tags.
    int dim = 0;
    std::map<int, Vec3> fixed, fixed_raw;
    std::vector<int> tags;
    // Cycle: one tag's ranges (responder, metres) and its estimates.
    int tag = 0;
    double t = 0;
    std::vector<std::pair<int, double>> ranges;
    std::optional<Vec3> pos, pos_raw;  // with and without the corrections
    std::optional<int> n;              // ranges the filter accepted into pos (0: only its guess)
    std::string method;
};

// Whether a tag's marks (its button) are recorded into the selected scene. The
// mode is the host's alone: nothing about it reaches the firmware, so a tag
// cannot be tricked into recording by a lost link.
enum class MarkMode { Track, Record };

// A tag's latest position fix while tracking: where, when (tracking time, s)
// and from how many accepted ranges.
struct TagFix {
    Vec3 pos{};
    double t = 0;
    int n = 0;
    double wall = 0;  // the wall clock then (now()): tracking time freezes when the hub goes quiet
};

// SRS-03: how old a tag's fix may get (0.5 s; while the hub reports gating on
// and the tag still, its polling period plus 0.5 s). The one definition: the
// session (guidance, capture) and the window (Snapshot::stale_after) both call
// it with the hub's @X reports, by tag address.
constexpr double FIX_STALE_S = 0.5, FIX_STILL_PERIOD_S = 1.0;
double fix_stale_limit(const std::map<int, bool>& gating, const std::map<int, bool>& moving, int addr);

// A fix to steer or record by: from at least one accepted range (the filter
// still produces a position when every range was rejected, as when a flat
// being pushed blocks an anchor) and no older than `stale_after`.
bool fix_trusted(const TagFix& f, double now, double stale_after);

// What one capture came to, for a display: the written mark (ok, at x y) or
// the refusal and why. Called on the session thread.
struct CaptureEvent {
    int tag = 0;
    bool ok = false;
    std::string who, scene;
    double x = 0, y = 0;
    std::string why;  // when refused
};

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
    DeviceRegistry devices;  // every board ever identified (devices.json)
    // What the hub last reported of each tag's motion detection (@X <addr>
    // moving|gating <0|1>), by address. Only hubs and tags with motion
    // detection (dwm1001_twr CONFIG_TWR_MOTION) send these lines; a scan
    // starts them over (the hub turns gating off when it scans); @T and
    // @M bench|field|idle set every gating entry to off, as the hub does.
    std::map<int, bool> hub_moving, hub_gating;
    // Anchor low power: the hub's setting (@Y lp <on> <sync_ms>) and each
    // anchor's state (@Y <addr> sync|stat ...). note_motion() feeds these too.
    std::optional<HubLp> hub_lp;
    std::map<int, AnchorLp> anchor_lp;
    std::map<int, bool> tag_lp;  // @Y <tag> sleep <0|1>: its DW1000 sleeps between polls
    std::optional<HubIdle> hub_idle;
    std::map<int, bool> asleep;  // @Y <addr> asleep 1, until @Y wake done
    LpWant lp_want;
    // Target placement. The scenes (cal_out/scenes.json) and the mode, which
    // is Track until asked otherwise. Session thread only.
    SceneStore scenes;
    // Atomic: the window's Record/Track switch writes it while a track runs.
    std::atomic<MarkMode> mark_mode{MarkMode::Track};
    bool guide_enabled = true;  // track --no-guide turns the LED guidance off for the run
    // While tracking: each tag's latest fix and the cycles of "mark recorded" (GUIDE_MARKED) still to send.
    std::map<int, TagFix> last_fix;
    int track_dim = 0;  // the dimension of the run (0: no positions)
    // The run steers by, and would record, positions without the antenna-delay corrections (--cal off).
    bool track_uncorrected = false;
    std::map<int, int> marked_left;
    // How old the tag's fix may get before it is stale (see FIX_STALE_S).
    double fix_stale_after(int addr) const;
    // The window's Capture button. Any thread asks; the session thread (the
    // track loop, or run_capture_requests when nothing tracks) does it with
    // capture_mark, which is session-thread-only.
    void request_capture(int addr);
    void run_capture_requests();
    void note_motion(const Message& m);
    void note_lp(const Message& m);

    // Observers, all called on the thread running the session: every @
    // message received, the roster after every change, tracking as it runs.
    OnMsg on_message;
    std::function<void(const std::vector<Board>&)> on_roster;
    std::function<void(const TrackEvent&)> on_track;
    // Every capture, written or refused, whoever asked (a tag's button, Capture).
    std::function<void(const CaptureEvent&)> on_capture;
    // How `heartbeat` uploads Memfault chunks; empty: HTTPS through the
    // platform (a stand-in on the simulator).
    Uploader uploader;

    void begin(const std::string& command);  // a new output folder
    void set_verbose(bool on);
    void close();

    void load_roster();
    void save_roster();
    Board& board(const std::string& key);  // by name, address, (unique) role or the user's label
    // What the console shows for a board: the user's label (devices --name, or
    // Save name in the window), else its roster name (hub, anchor1, ...).
    std::string name(int addr) const;
    // The roster name only: the key in the saved files.
    std::string key(int addr) const;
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
    std::mutex capture_mu_;
    std::deque<int> capture_q_;
};

void assign_names(std::vector<Board>& boards);
void print_roster(Session& s);
int pick_dim(Session& s, int requested, std::optional<int> n_anchors = std::nullopt);

std::vector<Range> run_ring(Session& s, const std::vector<Board*>& boards, int rounds);
double correction_m(const std::map<int, int>& delays, int a, int b);
bool calibrated(const Session& s);
std::optional<Json> load_layout(const Session& s);

// The frame the scene marks are coordinates in: the field calibration's layout
// and the hub's calibration id. Session thread only.
FrameStamp current_frame(Session& s);
// What to tell the operator when the marks were captured against another
// frame (`why` is SceneStore::frame_mismatch). A warning, never a refusal.
std::string frame_moved_message(const std::string& why);

// Positions of the fixed boards as tracking would use them: --anchor
// positions, else the field calibration, else what the boards have stored.
struct FixedPositions {
    std::map<int, Vec3> on, off;  // with and without the calibration corrections
    std::optional<int> dim;       // of the field calibration
    std::string source;
};
FixedPositions fixed_positions(Session& s, const std::vector<std::string>& manual = {}, bool quiet = false);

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
// `lowpower`: show or set the hub's low-power settings; the hub's answer.
std::optional<HubLp> cmd_lowpower(Session& s, const Args& a);
// `sleep` / `wake`: put the identified anchors and tags to sleep now, or wake
// every sleeping board in range (idle sleep, dwm1001_twr 1.7 or later).
void cmd_sleep(Session& s);
void cmd_wake(Session& s);

// `heartbeat`: what the hub captured and where it went.
struct HeartbeatResult {
    bool captured = false;
    int chunks = 0, uploaded = 0;
    size_t bytes = 0;
    int lost = 0;  // chunk numbers skipped (notifications lost)
    std::string device_id;
};
HeartbeatResult cmd_heartbeat(Session& s, const Args& a);

// `ota`: firmware update over Bluetooth (its own connection to the board,
// not through the hub). --sim uses simulated boards and nRF Cloud.
void cmd_ota(const Args& a);
std::optional<DelayResult> cmd_bench(Session& s, const Args& a);
std::map<std::string, Vec3> cmd_field(Session& s, const Args& a);
std::vector<TrackRow> cmd_track(Session& s, const Args& a);

// What the track loop tells each tag's LEDs (the hub's `guide` command), one
// byte per tag cycle, from the selected scene's target for that tag.
//
// The error is the push vector, target minus fix, so the lit LED is the way to
// push. A byte goes out when it changes and after 1.0 s whatever happens (the
// tag goes dark after 2.5 s of silence). A fix that cannot be trusted gets
// GUIDE_LOST instead: the filter keeps producing a position even when every
// range was rejected, as when the flat being pushed blocks an anchor, so this
// is the safety property of the feature. Losing the target (cleared, scene
// deselected) sends 0x00 for two cycles and then nothing: the tag's 2.5 s
// timeout is a safety net for a lost link, not how guidance normally ends.
class GuideRun {
public:
    // The target of the selected scene for this tag, if there is one.
    static std::optional<Target> target(Session& s, int tag);
    // Placement needs the full 10 Hz: true while the tag has a target and is
    // not on it (or has no trusted position, so nobody knows). A tag on its
    // mark keeps whatever devices.json wants.
    bool placing(Session& s, int tag) const;
    // One tag's turn. `own`: the tag's own cycle just ended (a fresh fix, or
    // none); otherwise another tag's cycle did, and this tag only hears
    // something if its fix has since gone stale.
    void step(Session& s, int tag, double t_now, int dim, bool own);

private:
    void send(Session& s, int tag, uint8_t byte, double t_now);
    std::map<int, double> sent_;     // tracking time of the last byte sent
    std::map<int, uint8_t> last_;    // the last byte sent
    std::map<int, AxisState> axis_;  // hysteresis, reset whenever the fix is lost
    std::map<int, bool> off_mark_;   // from the last cycle's on_mark
    std::map<int, int> snap_;        // 0x00 cycles still owed after the target went
    std::set<int> had_;              // tags that had a target last cycle
};

// Records where a tag stands now as its target in the selected scene (the
// tag's button in record mode, the window's Capture): refused, with the reason
// on the console, with no scene selected, no current fix, or a fix that is not
// trustworthy. Returns whether it was written. The first capture into a file
// without a frame stamps it. Sends "mark recorded" (GUIDE_MARKED) for three
// cycles. Session thread only. It does not look at the mark mode: both callers
// do (the tag's button, and Session::run_capture_requests for the window's
// Capture, which obeys the mode as the button does). Also refused for a
// one-dimensional run, an uncorrected one (--cal off), a non-finite fix, and a
// scenes file that cannot be written.
bool capture_mark(Session& s, int addr);
int stream(Session& s, const std::optional<std::string>& cmd, double seconds = 0.0,
           double quiet_after = 2.0);

// Reads one console line; nothing at the end of input.
using InputFn = std::function<std::optional<std::string>(const std::string& prompt)>;
void cmd_console(Session& s, const Args& a, const Parser& parser, InputFn input = {});
// One console line, as typed at `ist>`; false when it asks to leave.
bool console_line(Session& s, const Parser& parser, const std::string& line);

// `scenes`: the per-scene tag marks. Works on the files alone (no hub): --new,
// --rename, --delete, --select, --capture TAG=X,Y, --clear TAG and
// --tolerance TAG=M change them, and the scenes are then listed. A tag is
// named as everywhere (name, address, hardware ID) and resolved here, so a
// name that matches nothing is refused with the tag in the message. A target
// whose tag is not in the roster lists as "not seen (last <time>)", or "never
// seen" when the device list has no record of it, and stays in the file. A tag
// the list has forgotten can still be cleared or retuned by the hardware ID or
// name its target carries in the selected scene.
void cmd_scenes(SceneStore& store, const DeviceRegistry& reg, const std::vector<Board>& roster, const Args& a,
                bool hub_connected = false);

// `devices`: the boards ever identified; --name and --forget change the list.
void cmd_devices(DeviceRegistry& reg, const std::vector<Board>& roster, const Args& a);

void dispatch(Session& s, const Args& a, const Parser& parser);
std::shared_ptr<Link> open_link(const Args& a);

int run_main(const std::vector<std::string>& argv);

}  // namespace ist
