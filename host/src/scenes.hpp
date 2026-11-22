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
#include <string>
#include <vector>

namespace ist {

class DeviceRegistry;

constexpr double DEFAULT_TOLERANCE_M = 0.05;
constexpr double MIN_TOLERANCE_M = 0.01;

// The tolerance to use: absent, zero or negative gives the default (a tolerance
// of 0 would make "on the mark" unreachable, so the LEDs would blink forever),
// and anything between 0 and the 0.01 m floor is raised to the floor.
double clamp_tolerance(std::optional<double> t);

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
    void save() const;  // atomic, to the path it was loaded from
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
    // Adds the scene when new; replaces the tag's target when it has one.
    // Throws Abort for an empty hwid (it would overwrite an unresolved target).
    void set_target(const std::string& scene, const Target& t);
    // Does nothing for an empty hwid (the unresolved targets are not addressable).
    void clear_target(const std::string& scene, const std::string& hwid);

    std::optional<FrameStamp> frame() const;
    void stamp(const FrameStamp& f);
    // Why the layout in use is not the one the targets were captured against,
    // or nothing (also nothing when the file carries no stamp).
    std::optional<std::string> frame_mismatch(const FrameStamp& current) const;

    std::array<std::string, 4> direction_labels() const;
    void set_direction_labels(const std::array<std::string, 4>& labels);

private:
    void save_() const;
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
