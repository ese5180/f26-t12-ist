// The GUI's side of istcal: one Session on a worker thread, fed with the same
// command lines the console takes, and a snapshot of what it knows for the
// window to draw. Nothing here depends on the GUI toolkit, so the tests drive
// it against the simulator.
#pragma once

#include <condition_variable>
#include <array>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <streambuf>
#include <string>
#include <thread>
#include <vector>

#include "app.hpp"

namespace ist::gui {

constexpr size_t MAX_PINS = 64;  // pins kept at most, whatever their lifetime

namespace fs = std::filesystem;

// ---- the log pane ----

struct LogLine {
    enum class Kind { Out, Err, Command, Hub };
    Kind kind = Kind::Out;
    std::string text;
};

class LogSink {
public:
    void add(LogLine::Kind kind, std::string text);
    // Lines after `from` (a count returned before), and the new count.
    std::vector<LogLine> since(size_t from, size_t& total) const;
    void clear();

private:
    mutable std::mutex mu_;
    std::deque<LogLine> lines_;
    size_t dropped_ = 0;  // lines removed from the front
};

// An ostream buffer that hands complete lines to a LogSink.
class LineBuf : public std::streambuf {
public:
    LineBuf(LogSink& sink, LogLine::Kind kind) : sink_(sink), kind_(kind) {}

protected:
    int_type overflow(int_type c) override;
    std::streamsize xsputn(const char* s, std::streamsize n) override;
    int sync() override;

private:
    void put(char c);
    LogSink& sink_;
    LogLine::Kind kind_;
    std::mutex mu_;
    std::string cur_;
};

// ---- the program's options ----

struct LinkSpec {
    enum class Kind { Ble, Usb, Sim };
    Kind kind = Kind::Ble;
    std::string target;  // Bluetooth name or address, COM port ("" = find it), simulator boards
    int seed = 1;
    bool fast = false;
};

struct GuiOptions {
    std::optional<LinkSpec> link;  // connect at start
    std::string out = "cal_out";
    bool demo = false;             // after connecting: field calibration, then tracking
    std::string screenshot;        // save the window to this file and quit
    std::function<std::string()> open_file;  // a file dialog for firmware images ("" if cancelled), if any
    bool ota = false;              // open the firmware update window at start
    double after = 6.0;            // ... after this many seconds
    bool help = false;
};
// Throws UsageError.
GuiOptions parse_gui_args(const std::vector<std::string>& argv);
std::string gui_usage();

// `track --cal both` and so on, from parts; values with blanks are quoted.
std::string quote(const std::string& word);

// ---- what the window shows ----

struct TagView {
    int addr = 0;
    std::optional<Vec3> pos, pos_raw;
    std::deque<Vec3> trail;
    std::vector<std::pair<int, double>> ranges;  // responder, metres
    std::string method;
    double t = 0;      // tracking time of the last cycle
    double wall = 0;   // when it came in
    // The position tracking steers and captures by: nothing when the last
    // cycle gave none. Whether it can be trusted is Snapshot::fix_pos.
    std::optional<TagFix> fix;
};

// Where one tag should stand in the selected scene, and whether it does.
struct TargetView {
    double x = 0, y = 0, tolerance = DEFAULT_TOLERANCE_M;
    bool on_mark = false;  // the tag's own test (on_mark), from a trusted fix
    bool seen = false;     // there is a trusted fix to measure by; otherwise nobody knows
    // The push vector, target minus fix (the LEDs' error); only meaningful when seen. Computed
    // once, from the same fix as on_mark, so the tick and the text cannot disagree.
    double ex = 0, ey = 0;
    // The tag itself: in the roster of the connected hub (an absent one is a prop not on stage
    // yet; it keeps its mark and shows greyed), its address then, and the name the file carries.
    bool present = false;
    int addr = -1;
    std::string name;
};

// A captured point, drawn on the map for a few seconds.
struct CapturePin {
    double x = 0, y = 0, wall = 0;
    std::string tag;
};

// What the last capture came to, for the window's banner.
struct Banner {
    std::string text;
    bool ok = true;      // recorded; false: refused
    double wall = 0;
    unsigned seq = 0;    // changes with every capture, so the window can chime once
};

// The tick and the offset for one target. `fix` is a trusted position (Snapshot::fix_pos)
// or nothing. The error is target minus fix and the test is on_mark's box, as on the
// tag; one dimension cannot see y.
TargetView target_view(const Target& t, const std::optional<Vec3>& fix, int dim);

struct Snapshot {
    bool connected = false;
    bool connecting = false;
    std::string link_name;   // Bluetooth, USB, simulator
    std::string link_text;   // what it is connected to
    std::optional<LinkSpec> link_spec;  // how (to connect again)
    std::string ble_address;            // the hub's, over Bluetooth
    bool busy = false;
    std::string job;         // the running command line
    std::vector<std::string> mode{"?"};  // the hub's @M fields: mode dim anchors tags
    std::vector<Board> roster;
    double roster_time = 0;
    std::vector<DeviceRecord> devices;
    std::map<int, double> heard;  // address -> when a line last involved it
    std::string hub_hwid;         // the hub this link talks to
    // What the hub reports of each tag's motion detection (@X lines), by
    // address; a tag without an entry has none (or the hub has not said).
    std::map<int, bool> moving, gating;
    // Anchor low power as the hub reports it (@Y lines), by anchor address.
    std::map<int, AnchorLp> anchor_lp;
    std::optional<HubLp> hub_lp;  // the hub's low-power settings, once it has said
    std::map<int, bool> tag_lp;   // tracked tags: radio asleep between polls
    std::optional<HubIdle> hub_idle;  // idle sleep between sessions, once the hub has said
    std::map<int, bool> asleep;       // boards the hub put to sleep, until the next wake-up
    // SRS-03: how old a tag's position may get before it is stale (the
    // session's rule, fix_stale_limit: 0.5 s; 1.5 s for a still gated tag).
    double stale_after(int addr) const;
    // The tag's position when it can be trusted (fix_trusted, as the LEDs and
    // Capture judge it: from an accepted range, and not stale at `now`, the
    // wall clock), else nothing.
    std::optional<Vec3> fix_pos(int addr, double now) const;

    // Map: positions of the fixed boards and tags.
    int dim = 0;
    std::map<int, Vec3> fixed, fixed_raw;
    std::string fixed_source;
    unsigned layout_gen = 0;  // changes when the fixed positions change
    bool tracking = false;
    std::map<int, TagView> tags;
    std::string last_error;
    fs::path run_dir;
    // The marks of the selected scene were captured against another calibration
    // than the one in use (empty: they were not, or the file has no stamp to say).
    // A warning; guidance carries on.
    std::string frame_warning;

    // Scenes: the names, the selected one's marks by hardware ID (every target
    // with one, whether or not its tag is present), what the tag's button does,
    // the capture pins and banner still on show, and the four direction labels.
    // scenes_loaded false: scenes.json could not be read, so nothing can be
    // saved; the panel says so instead of listing scenes that exist nowhere.
    bool scenes_loaded = true;
    std::vector<std::string> scene_names;
    std::string selected_scene;
    MarkMode mark_mode = MarkMode::Track;
    std::map<std::string, TargetView> targets;
    std::deque<CapturePin> pins;
    std::optional<Banner> banner;
    std::array<std::string, 4> direction_labels{"upstage", "downstage", "stage left", "stage right"};
};

class Controller {
public:
    explicit Controller(fs::path out, bool capture_output = true);
    ~Controller();
    Controller(const Controller&) = delete;
    Controller& operator=(const Controller&) = delete;

    const Parser parser;
    LogSink& log() { return log_; }
    const fs::path& out_dir() const { return out_; }

    void connect(const LinkSpec& spec);
    void disconnect();
    // Run one console line (a command of this program or a raw hub command).
    // False when busy or not connected.
    bool command(const std::string& line);
    // Stop the running command (Ctrl+C in the terminal).
    void stop();
    // Re-read the fixed-board positions (after a field calibration).
    void refresh_layout();
    void clear_trails();

    // Name or forget a device; the error, if any.
    std::optional<std::string> rename(const std::string& hwid, const std::string& label);
    std::optional<std::string> forget(const std::string& hwid);
    // Motion gating wanted for a tag (devices --gating); `track` applies it
    // the next time the tag shows up, also while tracking runs.
    std::optional<std::string> set_gating(const std::string& hwid, bool on);
    // Low power on the anchors (tags = false) or the tags: while tracking it
    // goes to the hub at the next tag cycle, otherwise as `lowpower --anchors|--tags
    // on|off` (sync_ms > 0: also the anchors' re-sync interval). What happens, for
    // the window.
    std::string set_low_power(bool tags, bool on, int sync_ms = 0);
    // Idle sleep: when tracking stops the boards sleep until the next scan or
    // track wakes them. While tracking it goes to the hub at the next tag cycle
    // (applied when the session ends), otherwise as `lowpower --idle on|off`
    // (interval_ms > 0: also the listen interval). What happens, for the window.
    std::string set_idle_sleep(bool on, int interval_ms = 0);
    // Ask the hub for its low-power settings (`lowpower`), if nothing runs.
    void query_low_power();

    // ---- scenes. Each returns the error, if any. Safe while tracking runs: they
    // change the scene store (which locks itself), never the session's own state.
    std::optional<std::string> new_scene(const std::string& name);
    std::optional<std::string> rename_scene(const std::string& from, const std::string& to);
    std::optional<std::string> delete_scene(const std::string& name);
    std::optional<std::string> select_scene(const std::string& name);  // "": none
    std::optional<std::string> clear_target(const std::string& hwid);
    // How close counts as on the mark (metres; under the 0.01 m floor is raised
    // to it), for one tag's mark in the selected scene, or with hwid "" for
    // every mark in it. A running track steers by it from its next cycle.
    std::optional<std::string> set_tolerance(const std::string& hwid, double metres);
    std::optional<std::string> set_direction_labels(const std::array<std::string, 4>& labels);
    // What the tag's button does: record a mark, or not. Takes effect at once on
    // a running track (the session's mode is atomic), and sticks across connects.
    void set_mark_mode(MarkMode mode);
    // Record where the tag stands as its mark, as its button does (and refused
    // for the same reasons). Handed to the session thread: while tracking runs
    // its loop does it, otherwise a job does. The result is a pin and a banner.
    void capture(int tag);

    Snapshot snapshot() const;
    bool busy() const;
    // Waits until no command runs (tests); false on timeout.
    bool wait_idle(double timeout);

    size_t trail_length = 400;
    double pin_lifetime = 6.0, banner_lifetime = 4.0;  // seconds on show

private:
    void worker();
    void post(std::string name, std::function<void()> job);
    void attach(Session& s);
    void update_layout_locked(Session& s);
    void teardown();
    DeviceRegistry& registry();
    SceneStore& scene_store();  // the session's, or the file's while not connected; mu_ held
    std::optional<std::string> scenes_unwritable();  // why scenes cannot be changed, mu_ held
    void expire_locked(double t) const;
    void banner_locked(std::string text, bool ok);

    fs::path out_;
    LogSink log_;
    LineBuf out_buf_{log_, LogLine::Kind::Out}, err_buf_{log_, LogLine::Kind::Err};
    std::ostream out_stream_{&out_buf_}, err_stream_{&err_buf_};
    std::pair<std::ostream*, std::ostream*> prev_out_{nullptr, nullptr};
    bool captured_ = false;

    mutable std::mutex mu_;  // the snapshot and the session pointer
    std::condition_variable cv_;
    std::deque<std::pair<std::string, std::function<void()>>> jobs_;
    bool quit_ = false;
    bool running_ = false;
    std::string layout_time_locked() const;  // offline frame check; mu_ held
    mutable std::string layout_time_;
    mutable std::filesystem::file_time_type layout_mtime_{};
    mutable Snapshot snap_;  // mutable: snapshot() expires the pins and banner in it
    std::shared_ptr<Link> link_;
    std::unique_ptr<Session> session_;
    DeviceRegistry offline_;  // the device list while not connected
    SceneStore offline_scenes_;
    MarkMode mark_mode_ = MarkMode::Track;  // for the next session
    unsigned banner_seq_ = 0;
    std::optional<FrameStamp> frame_;  // the frame in use, as of the last layout read; mu_
    std::thread thread_;
};

}  // namespace ist::gui
