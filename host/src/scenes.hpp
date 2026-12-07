// Where each tracked tag should stand, per theatre scene (cal_out/scenes.json).
// Hand-editable, and written atomically because it is saved live while marks
// are captured. Targets are keyed by hardware ID; the device's name is written
// beside it, and a target that carries only a name is resolved through the
// device list when the file is loaded.
//
// Unlike devices.json, a file that cannot be parsed is never replaced: the
// store stays unloaded and refuses to save, so the user can fix the file.
#pragma once

#include <array>
#include <filesystem>
#include <mutex>
#include <optional>
#include <cstdint>
#include <string>
#include <vector>

namespace ist {

class DeviceRegistry;

constexpr double DEFAULT_TOLERANCE_M = 0.05;
constexpr double MIN_TOLERANCE_M = 0.01;

// Guidance: the LED byte sent to a tag (see guide_byte). The 2-bit code is
// the distance band on that axis; these are the thresholds. Multiples of the
// tolerance, so "near" is always just outside the box (at the default 0.05 m
// these are 1.0 m and 0.25 m). The tag pulses slower the nearer the band.
constexpr double GUIDE_SLOW_ABOVE_TOL = 20;  // farther than this many tolerances: far (1)
constexpr double GUIDE_FAST_BELOW_TOL = 5;   // closer than this: near (3); between: medium (2)
// An axis that has gone dark lights again only at this multiple of the tolerance.
constexpr double GUIDE_RELIGHT_FACTOR = 1.5;

// Reserved bytes in place of an LED pattern. These mirror UWB_GUIDE_LOST and
// UWB_GUIDE_MARKED in dwm1001_twr/src/uwb_radio.h; the firmware and the host
// share no header, so keep the two definitions in step by hand. guide_byte
// never produces either (at most one LED per pair is lit, so at most two of
// the four 2-bit fields are non-zero, and both values need all four).
constexpr uint8_t GUIDE_LOST = 0xFF;    // no trusted position fix
constexpr uint8_t GUIDE_MARKED = 0xFE;  // the mark was recorded

// The tolerance to use: absent, zero or negative gives the default (a tolerance
// of 0 would make "on the mark" unreachable, so the LEDs would blink forever),
// and anything between 0 and the 0.01 m floor is raised to the floor.
double clamp_tolerance(std::optional<double> t);

// Whether each axis is currently lit; the hysteresis a tag carries between cycles.
struct AxisState {
    bool lit_x = false, lit_y = false;
    bool seeded = false;  // false until the first guide_byte call, which sets lit_* from the error
};

// "On the mark": a box, not a circle. Each axis is tested on its own against
// the tolerance, so (0.04, 0.04) at 0.05 m is on the mark although 0.057 m
// away. The one test the tag, the GUI tick and the map share. Errors are finite.
bool on_mark(double err_x, double err_y, double tolerance);

// The four-LED byte for an error (target minus tag, so its sign is the
// direction to push). Two bits per LED, 0 off / 1 far / 2 medium / 3 near
// (the tag's pulse slows as it closes in):
//   bits 0-1 led0_red   push downstage (x error negative)
//   bits 2-3 led1_green push upstage   (x error positive)
//   bits 4-5 led2_red   push stage right (y error negative)
//   bits 6-7 led3_blue  push stage left  (y error positive)
// 0x00 means every axis is currently dark: on the mark, or inside the re-light
// band after being on it. It is not the on-mark test: call on_mark for that.
// Hysteresis: a lit axis goes dark below the tolerance and a dark one lights
// again only at 1.5x it. `st` carries that between cycles; a fresh one is
// seeded on its first call (lit exactly when outside the box). `tolerance`
// goes through clamp_tolerance. The errors must be finite; a non-finite one
// gives GUIDE_LOST, never a dark byte.
uint8_t guide_byte(double err_x, double err_y, double tolerance, AxisState& st);

struct Target {
    std::string hwid;  // "" = a name that resolved to no device (kept, not guided)
    std::string name;
    double x = 0, y = 0;
    std::optional<double> z;  // accepted and kept; guidance is 2D
    double tolerance = DEFAULT_TOLERANCE_M;
};

struct Scene {
    std::string name;
    std::vector<Target> targets;
};

// The layout the targets were captured against.
struct FrameStamp {
    long long cal_id = 0;
    std::string layout_time;
    double rms_m = 0;
};

// Mutating calls save. Thread safety: every method takes the mutex, but only
// those that return by value are safe to use while another thread mutates:
// loaded, selected, target_for, snapshot, frame, frame_mismatch,
// direction_labels, and the mutators themselves. The accessors that return a
// reference or pointer into the store (scenes, warnings, find) are for the
// session thread only; the GUI thread must use snapshot() instead.
class SceneStore {
public:
    // A missing file is an empty store. An unreadable one warns and leaves the
    // store unloaded (loaded() false), after which save() writes nothing. With
    // `devices`, targets that carry only a name are resolved through it.
    void load(const std::filesystem::path& p, const DeviceRegistry* devices = nullptr);
    void save() const;  // atomic, to the path it was loaded from; a failed write is warned about
    bool loaded() const;
    const std::filesystem::path& path() const { return path_; }

    // What load found wrong (also printed as warnings). Session thread only.
    const std::vector<std::string>& warnings() const { return warnings_; }

    // Session thread only (a mutation can invalidate it); other threads: snapshot().
    const std::vector<Scene>& scenes() const { return scenes_; }
    std::vector<Scene> snapshot() const;  // a copy, safe from any thread
    std::optional<std::string> selected() const;
    void select(const std::string& scene);  // "" deselects; throws Abort for an unknown scene
    // A mutation helper, session thread only: the pointer dies with the next change.
    Scene* find(const std::string& scene);
    // A copy; nothing when there is none. A target with no hardware ID never matches.
    std::optional<Target> target_for(const std::string& scene, const std::string& hwid) const;
    // Scene management. add_scene and rename_scene throw Abort for an empty or
    // duplicate name, rename_scene and delete_scene for an unknown one. The
    // selection follows a rename and is dropped with its scene.
    void add_scene(const std::string& scene);
    void rename_scene(const std::string& from, const std::string& to);
    void delete_scene(const std::string& scene);
    // Adds the scene when new; replaces the tag's target when it has one.
    // Throws Abort for an empty hwid (it would overwrite an unresolved target),
    // and when the file cannot be written (the store is then left as it was).
    void set_target(const std::string& scene, const Target& t);
    // Does nothing for an empty hwid (the unresolved targets are not addressable).
    void clear_target(const std::string& scene, const std::string& hwid);

    std::optional<FrameStamp> frame() const;
    void stamp(const FrameStamp& f);
    // Why the layout in use is not the one the targets were captured against,
    // or nothing (also nothing when the file carries no stamp).
    std::optional<std::string> frame_mismatch(const FrameStamp& current) const;
    // The half of that comparison that needs no hub: only the layout time. For
    // when the calibration id is unknown (nothing connected); a separate call
    // rather than a skipped field, because cal_id 0 is a real value (no bench
    // calibration). Nothing when the file carries no stamp or the times agree.
    std::optional<std::string> layout_mismatch(const std::string& layout_time) const;

    std::array<std::string, 4> direction_labels() const;
    void set_direction_labels(const std::array<std::string, 4>& labels);

private:
    bool save_() const;  // false when the file could not be written (true when there is nothing to write)
    void warn_(const std::string& msg);
    mutable std::mutex mu_;
    std::filesystem::path path_;
    bool loaded_ = false;
    std::vector<std::string> warnings_;
    std::vector<Scene> scenes_;
    std::optional<std::string> selected_;
    std::optional<FrameStamp> frame_;
    std::array<std::string, 4> labels_{"upstage", "downstage", "stage left", "stage right"};
};

}  // namespace ist
