#include "scenes.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>

#include "devices.hpp"
#include "json.hpp"
#include "util.hpp"

namespace ist {

namespace fs = std::filesystem;

double clamp_tolerance(std::optional<double> t) {
    if (!t || !(*t > 0)) return DEFAULT_TOLERANCE_M;  // also catches NaN
    return std::max(*t, MIN_TOLERANCE_M);
}

bool on_mark(double err_x, double err_y, double tolerance) {
    const double tol = clamp_tolerance(tolerance);
    return std::abs(err_x) < tol && std::abs(err_y) < tol;
}

// Advance one axis's hysteresis, then give its 2-bit rate (0 when dark).
static unsigned axis_rate(double err, double tol, bool& lit, bool seeded) {
    const bool inside = on_mark(err, 0, tol);
    if (!seeded) {
        lit = !inside;  // a first sighting has no history: dark only if on the mark
    } else if (lit) {
        if (inside) lit = false;
    } else if (std::abs(err) >= GUIDE_RELIGHT_FACTOR * tol) {
        lit = true;
    }
    if (!lit) return 0;
    const double d = std::abs(err);
    return d > GUIDE_SLOW_ABOVE_TOL * tol ? 1u : d < GUIDE_FAST_BELOW_TOL * tol ? 3u : 2u;
}

uint8_t guide_byte(double err_x, double err_y, double tolerance, AxisState& st) {
    const double tol = clamp_tolerance(tolerance);
    if (!std::isfinite(err_x) || !std::isfinite(err_y)) return GUIDE_LOST;  // NaN would read as a medium push
    const unsigned rx = axis_rate(err_x, tol, st.lit_x, st.seeded);
    const unsigned ry = axis_rate(err_y, tol, st.lit_y, st.seeded);
    st.seeded = true;
    // x: negative -> led0 (bits 0-1), positive -> led1 (bits 2-3); y: negative -> led2, positive -> led3.
    const unsigned x_shift = err_x < 0 ? 0 : 2;
    const unsigned y_shift = err_y < 0 ? 4 : 6;
    return static_cast<uint8_t>((rx << x_shift) | (ry << y_shift));
}

void SceneStore::warn_(const std::string& msg) {
    warnings_.push_back(msg);
    warn(msg);
}

// The hardware ID a device name means: a user's name for it, else its roster
// name when only one device has it. "" when it means nothing.
static std::string resolve_name(const DeviceRegistry& devs, const std::string& name) {
    if (auto r = devs.by_label(name)) return r->hwid;
    std::string hwid;
    int n = 0;
    for (auto& r : devs.records())
        if (lower(r.name) == lower(trim(name))) {
            hwid = r.hwid;
            ++n;
        }
    return n == 1 ? hwid : "";
}

void SceneStore::load(const fs::path& p, const DeviceRegistry* devices) {
    std::lock_guard lk(mu_);
    path_ = p;
    loaded_ = true;
    warnings_.clear();
    scenes_.clear();
    selected_.reset();
    frame_.reset();
    labels_ = {"upstage", "downstage", "stage left", "stage right"};
    if (!fs::exists(p)) return;
    try {
        std::ifstream f(p, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        Json j = Json::parse(ss.str());
        if (j.contains("selected") && j.at("selected").is_string()) selected_ = j.at("selected").as_string();
        if (j.contains("frame")) {
            const Json& fr = j.at("frame");
            FrameStamp s;
            s.cal_id = fr.at("cal_id").as_int();
            if (fr.contains("layout_time")) s.layout_time = fr.at("layout_time").as_string();
            if (fr.contains("rms_m")) s.rms_m = fr.at("rms_m").as_double();
            frame_ = s;
        }
        if (j.contains("direction_labels")) {
            const Json& d = j.at("direction_labels");
            if (d.size() != 4) throw std::runtime_error("direction_labels needs four names");
            for (size_t i = 0; i < 4; ++i) labels_[i] = d[i].as_string();
        }
        for (auto& sj : j.at("scenes").elements()) {
            Scene sc;
            sc.name = sj.at("name").as_string();
            for (auto& tj : sj.at("targets").elements()) {
                Target t;
                if (tj.contains("hwid")) t.hwid = lower(tj.at("hwid").as_string());
                if (tj.contains("name")) t.name = tj.at("name").as_string();
                t.x = tj.at("x").as_double();
                t.y = tj.at("y").as_double();
                if (tj.contains("z")) t.z = tj.at("z").as_double();
                std::optional<double> tol;
                if (tj.contains("tolerance")) tol = tj.at("tolerance").as_double();
                t.tolerance = clamp_tolerance(tol);
                if (tol && t.tolerance != *tol)
                    warn_(std::format("{}: scene '{}', target '{}': tolerance {} m is not usable, using {} m", p.string(),
                                      sc.name, t.hwid.empty() ? t.name : t.hwid, *tol, t.tolerance));
                // A name-only target is resolved; a hardware ID wins over a name.
                if (t.hwid.empty()) {
                    if (t.name.empty()) throw std::runtime_error("a target needs a hwid or a name");
                    if (devices) t.hwid = resolve_name(*devices, t.name);
                    if (t.hwid.empty())
                        warn_(std::format("{}: scene '{}': no device is named '{}'; that target is kept but ignored", p.string(),
                                          sc.name, t.name));
                }
                auto dup = std::find_if(sc.targets.begin(), sc.targets.end(),
                                        [&](const Target& o) { return !t.hwid.empty() && o.hwid == t.hwid; });
                if (dup != sc.targets.end()) {
                    warn_(std::format("{}: scene '{}' has two targets for {}; using the last", p.string(), sc.name, t.hwid));
                    *dup = t;
                } else {
                    sc.targets.push_back(t);
                }
            }
            auto dup = std::find_if(scenes_.begin(), scenes_.end(), [&](const Scene& o) { return o.name == sc.name; });
            if (dup != scenes_.end()) {
                warn_(std::format("{}: two scenes are named '{}'; using the last", p.string(), sc.name));
                *dup = sc;
            } else {
                scenes_.push_back(sc);
            }
        }
    } catch (const std::exception& e) {
        // Keep the file as it is: saving now would replace the user's work with nothing.
        scenes_.clear();
        selected_.reset();
        frame_.reset();
        warnings_.clear();
        loaded_ = false;
        warn_(std::format("{} is unreadable ({}): leaving it untouched, and not saving scenes until it is fixed",
                          p.string(), e.what()));
    }
}

bool SceneStore::save_() const {
    if (!loaded_ || path_.empty()) return true;
    Json j = Json::object();
    j["version"] = 1;
    if (selected_) j["selected"] = *selected_;
    if (frame_) {
        Json f = Json::object();
        f["cal_id"] = frame_->cal_id;
        f["layout_time"] = frame_->layout_time;
        f["rms_m"] = frame_->rms_m;
        j["frame"] = f;
    }
    Json lab = Json::array();
    for (auto& l : labels_) lab.push_back(l);
    j["direction_labels"] = lab;
    Json sa = Json::array();
    for (auto& s : scenes_) {
        Json sj = Json::object();
        sj["name"] = s.name;
        Json ta = Json::array();
        for (auto& t : s.targets) {
            Json tj = Json::object();
            if (!t.hwid.empty()) tj["hwid"] = t.hwid;
            tj["name"] = t.name;
            tj["x"] = t.x;
            tj["y"] = t.y;
            if (t.z) tj["z"] = *t.z;
            if (t.tolerance != DEFAULT_TOLERANCE_M) tj["tolerance"] = t.tolerance;
            ta.push_back(tj);
        }
        sj["targets"] = ta;
        sa.push_back(sj);
    }
    j["scenes"] = sa;
    return write_file_atomic(path_, j.dump(2));
}

void SceneStore::save() const {
    std::lock_guard lk(mu_);
    save_();
}

bool SceneStore::loaded() const {
    std::lock_guard lk(mu_);
    return loaded_;
}

std::optional<std::string> SceneStore::selected() const {
    std::lock_guard lk(mu_);
    return selected_;
}

void SceneStore::select(const std::string& scene) {
    std::lock_guard lk(mu_);
    if (scene.empty()) {
        selected_.reset();
    } else {
        bool known = std::any_of(scenes_.begin(), scenes_.end(), [&](const Scene& s) { return s.name == scene; });
        if (!known) throw Abort(std::format("no scene named '{}'", scene));
        selected_ = scene;
    }
    save_();
}

void SceneStore::add_scene(const std::string& scene) {
    std::lock_guard lk(mu_);
    if (scene.empty()) throw Abort("a scene needs a name");
    if (std::any_of(scenes_.begin(), scenes_.end(), [&](const Scene& s) { return s.name == scene; }))
        throw Abort(std::format("a scene named '{}' already exists", scene));
    scenes_.push_back({scene, {}});
    save_();
}
void SceneStore::rename_scene(const std::string& from, const std::string& to) {
    std::lock_guard lk(mu_);
    auto s = std::find_if(scenes_.begin(), scenes_.end(), [&](const Scene& o) { return o.name == from; });
    if (s == scenes_.end()) throw Abort(std::format("no scene named '{}'", from));
    if (to.empty()) throw Abort("a scene needs a name");
    if (to != from && std::any_of(scenes_.begin(), scenes_.end(), [&](const Scene& o) { return o.name == to; }))
        throw Abort(std::format("a scene named '{}' already exists", to));
    s->name = to;
    if (selected_ == from) selected_ = to;
    save_();
}
void SceneStore::delete_scene(const std::string& scene) {
    std::lock_guard lk(mu_);
    auto n = std::erase_if(scenes_, [&](const Scene& s) { return s.name == scene; });
    if (!n) throw Abort(std::format("no scene named '{}'", scene));
    if (selected_ == scene) selected_.reset();
    save_();
}
Scene* SceneStore::find(const std::string& scene) {
    std::lock_guard lk(mu_);
    for (auto& s : scenes_)
        if (s.name == scene) return &s;
    return nullptr;
}

std::optional<Target> SceneStore::target_for(const std::string& scene, const std::string& hwid) const {
    std::lock_guard lk(mu_);
    if (hwid.empty()) return std::nullopt;
    for (auto& s : scenes_)
        if (s.name == scene)
            for (auto& t : s.targets)
                if (t.hwid == hwid) return t;
    return std::nullopt;
}

std::vector<Scene> SceneStore::snapshot() const {
    std::lock_guard lk(mu_);
    return scenes_;
}

void SceneStore::set_target(const std::string& scene, const Target& t_) {
    if (t_.hwid.empty()) throw Abort("a target needs a hardware ID");
    std::lock_guard lk(mu_);
    Target t = t_;
    t.tolerance = clamp_tolerance(t.tolerance);
    auto s = std::find_if(scenes_.begin(), scenes_.end(), [&](const Scene& o) { return o.name == scene; });
    if (s == scenes_.end()) {
        scenes_.push_back({scene, {}});
        s = scenes_.end() - 1;
    }
    const std::vector<Scene> before = scenes_;
    auto old = std::find_if(s->targets.begin(), s->targets.end(), [&](const Target& o) { return o.hwid == t.hwid; });
    if (old != s->targets.end())
        *old = t;
    else
        s->targets.push_back(t);
    if (!save_()) {
        scenes_ = before;  // what is not in the file is not a mark
        throw Abort(std::format("the scenes file {} could not be written", path_.string()));
    }
}

void SceneStore::clear_target(const std::string& scene, const std::string& hwid) {
    if (hwid.empty()) return;
    std::lock_guard lk(mu_);
    for (auto& s : scenes_)
        if (s.name == scene) std::erase_if(s.targets, [&](const Target& t) { return t.hwid == hwid; });
    save_();
}

std::optional<FrameStamp> SceneStore::frame() const {
    std::lock_guard lk(mu_);
    return frame_;
}

void SceneStore::stamp(const FrameStamp& f) {
    std::lock_guard lk(mu_);
    frame_ = f;
    save_();
}

std::optional<std::string> SceneStore::frame_mismatch(const FrameStamp& cur) const {
    std::lock_guard lk(mu_);
    if (!frame_) return std::nullopt;
    if (frame_->cal_id == cur.cal_id && frame_->layout_time == cur.layout_time) return std::nullopt;
    return std::format("the targets were captured against calibration {} (layout {}), but calibration {} (layout {}) is "
                       "in use; the marks may have moved",
                       frame_->cal_id, frame_->layout_time, cur.cal_id, cur.layout_time);
}

std::optional<std::string> SceneStore::layout_mismatch(const std::string& layout_time) const {
    std::lock_guard lk(mu_);
    if (!frame_ || frame_->layout_time == layout_time) return std::nullopt;
    return std::format("the targets were captured against layout {}, but layout {} is in use; the marks may have moved",
                       frame_->layout_time, layout_time.empty() ? "(none)" : layout_time);
}

std::array<std::string, 4> SceneStore::direction_labels() const {
    std::lock_guard lk(mu_);
    return labels_;
}

void SceneStore::set_direction_labels(const std::array<std::string, 4>& labels) {
    std::lock_guard lk(mu_);
    labels_ = labels;
    save_();
}

}  // namespace ist
