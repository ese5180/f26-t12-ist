#include "devices.hpp"

#include <algorithm>
#include <format>
#include <fstream>
#include <sstream>

#include "json.hpp"
#include "util.hpp"

namespace ist {

namespace fs = std::filesystem;

PowerSource power_source(const std::string& role) {
    if (role == "hub" || role == "anchor") return PowerSource::External;
    if (role == "tag") return PowerSource::Battery;
    return PowerSource::Unknown;
}

const char* power_name(PowerSource p) {
    switch (p) {
        case PowerSource::External: return "external";
        case PowerSource::Battery: return "battery";
        default: return "unknown";
    }
}

std::optional<std::string> label_problem(const std::string& label) {
    if (label.empty()) return std::nullopt;  // removes the name
    if (label.size() > 24) return "a name has at most 24 characters";
    if (label.front() == '-') return "a name cannot start with '-'";
    for (unsigned char c : label) {
        if (c < 0x20 || c == 0x7f) return "a name cannot contain control characters";
        if (c == '=' || c == ',' || c == '"' || c == '\'')
            return "a name cannot contain = , or quotes (they separate the values of --pos and --anchor)";
    }
    return std::nullopt;
}

static int role_rank(const std::string& r) {
    if (r == "hub") return 0;
    if (r == "anchor") return 1;
    if (r == "tag") return 2;
    return 3;
}

void DeviceRegistry::sort() {
    std::stable_sort(records_.begin(), records_.end(), [](const DeviceRecord& a, const DeviceRecord& b) {
        return std::make_pair(role_rank(a.role), a.addr) < std::make_pair(role_rank(b.role), b.addr);
    });
}

void DeviceRegistry::load(const fs::path& p) {
    std::lock_guard lk(mu_);
    path_ = p;
    records_.clear();
    if (!fs::exists(p)) return;
    try {
        std::ifstream f(p, std::ios::binary);
        std::stringstream ss;
        ss << f.rdbuf();
        Json j = Json::parse(ss.str());
        for (auto& d : j.at("devices").elements()) {
            DeviceRecord r;
            r.hwid = d.at("hwid").as_string();
            r.role = d.at("role").as_string();
            r.addr = to_int(d.at("addr").as_string(), 16);
            if (d.contains("label")) r.label = d.at("label").as_string();
            if (d.contains("name")) r.name = d.at("name").as_string();
            if (d.contains("version")) r.version = d.at("version").as_string();
            if (d.contains("delay")) r.delay = static_cast<int>(d.at("delay").as_int());
            if (d.contains("cal_id")) r.cal_id = d.at("cal_id").as_int();
            if (d.contains("has_pos")) r.has_pos = d.at("has_pos").as_bool();
            if (d.contains("pos_mm"))
                for (size_t i = 0; i < 3; ++i) r.pos_mm[i] = static_cast<int>(d.at("pos_mm")[i].as_int());
            if (d.contains("first_seen")) r.first_seen = d.at("first_seen").as_double();
            if (d.contains("last_seen")) r.last_seen = d.at("last_seen").as_double();
            if (d.contains("scans")) r.scans = static_cast<int>(d.at("scans").as_int());
            if (d.contains("link")) r.link = d.at("link").as_string();
            if (d.contains("gating")) r.gating = d.at("gating").as_bool();
            if (!find_(r.hwid)) records_.push_back(r);
        }
        sort();
    } catch (const std::exception& e) {
        warn(std::format("{} is unreadable ({}): starting a new device list", p.string(), e.what()));
        records_.clear();
    }
}

void DeviceRegistry::save() const {
    std::lock_guard lk(mu_);
    if (path_.empty()) return;
    Json a = Json::array();
    for (auto& r : records_) {
        Json d = Json::object();
        d["hwid"] = r.hwid;
        d["role"] = r.role;
        d["addr"] = hex4(r.addr);
        d["label"] = r.label;
        d["name"] = r.name;
        d["version"] = r.version;
        d["delay"] = r.delay;
        d["cal_id"] = r.cal_id;
        d["has_pos"] = r.has_pos;
        Json p = Json::array();
        for (int v : r.pos_mm) p.push_back(v);
        d["pos_mm"] = p;
        d["power"] = power_name(r.power());
        d["first_seen"] = r.first_seen;
        d["last_seen"] = r.last_seen;
        d["scans"] = r.scans;
        d["link"] = r.link;
        d["gating"] = r.gating;
        a.push_back(d);
    }
    Json j = Json::object();
    j["devices"] = a;
    std::error_code ec;
    if (path_.has_parent_path()) fs::create_directories(path_.parent_path(), ec);
    // Write a new file and swap it in, so a crash never leaves half a list.
    fs::path tmp = path_;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        f << j.dump(2);
        if (!f) {
            warn(std::format("cannot write {}", tmp.string()));
            return;
        }
    }
    fs::rename(tmp, path_, ec);
    if (ec) warn(std::format("cannot write {} ({})", path_.string(), ec.message()));
}

DeviceRecord& DeviceRegistry::upsert(const Board& b) {
    auto it = std::find_if(records_.begin(), records_.end(), [&](auto& r) { return r.hwid == b.hwid; });
    if (it == records_.end()) {
        records_.push_back({});
        it = records_.end() - 1;
        it->hwid = b.hwid;
    }
    it->role = b.role;
    it->addr = b.addr;
    it->name = b.name;
    if (!b.version.empty()) it->version = b.version;
    it->delay = b.delay;
    it->cal_id = b.cal_id;
    it->has_pos = b.has_pos;
    it->pos_mm = b.pos_mm;
    return *it;
}

void DeviceRegistry::seen(const std::vector<Board>& roster, double t, const std::string& link) {
    std::lock_guard lk(mu_);
    for (auto& b : roster) {
        if (b.hwid.empty()) continue;
        DeviceRecord& r = upsert(b);
        if (!r.first_seen) r.first_seen = t;
        r.last_seen = t;
        ++r.scans;
        r.link = link;
    }
    sort();
}

void DeviceRegistry::refresh(const std::vector<Board>& roster) {
    std::lock_guard lk(mu_);
    for (auto& b : roster) {
        if (b.hwid.empty() || !find_(b.hwid)) continue;
        upsert(b);
    }
    sort();
}

void DeviceRegistry::set_label(const std::string& hwid, const std::string& label_) {
    std::string label = trim(label_);
    if (auto why = label_problem(label)) throw Abort(std::format("name '{}': {}", label, *why));
    std::lock_guard lk(mu_);
    auto it = std::find_if(records_.begin(), records_.end(), [&](auto& r) { return r.hwid == hwid; });
    if (it == records_.end()) throw Abort(std::format("no device with hardware ID {}", hwid));
    if (!label.empty())
        for (auto& r : records_)
            if (r.hwid != hwid && lower(r.label) == lower(label))
                throw Abort(std::format("the name '{}' is already used by the {} {}", label, r.role, r.hwid));
    it->label = label;
}

void DeviceRegistry::set_gating(const std::string& hwid, bool on) {
    std::lock_guard lk(mu_);
    auto it = std::find_if(records_.begin(), records_.end(), [&](auto& r) { return r.hwid == hwid; });
    if (it == records_.end()) throw Abort(std::format("no device with hardware ID {}", hwid));
    if (it->role != "tag")
        throw Abort(std::format("{} {} is a {}: motion gating is for tags", it->display(), hwid, it->role));
    it->gating = on;
}

bool DeviceRegistry::forget(const std::string& hwid) {
    std::lock_guard lk(mu_);
    auto n = records_.size();
    std::erase_if(records_, [&](auto& r) { return r.hwid == hwid; });
    return records_.size() != n;
}

std::vector<DeviceRecord> DeviceRegistry::records() const {
    std::lock_guard lk(mu_);
    return records_;
}

std::optional<DeviceRecord> DeviceRegistry::find(const std::string& hwid) const {
    std::lock_guard lk(mu_);
    auto r = find_(hwid);
    return r ? std::optional<DeviceRecord>(*r) : std::nullopt;
}

std::optional<DeviceRecord> DeviceRegistry::by_label(const std::string& label) const {
    std::lock_guard lk(mu_);
    auto r = by_label_(label);
    return r ? std::optional<DeviceRecord>(*r) : std::nullopt;
}

const DeviceRecord* DeviceRegistry::find_(const std::string& hwid) const {
    for (auto& r : records_)
        if (r.hwid == hwid) return &r;
    return nullptr;
}

const DeviceRecord* DeviceRegistry::by_label_(const std::string& label) const {
    std::string k = lower(trim(label));
    if (k.empty()) return nullptr;
    for (auto& r : records_)
        if (lower(r.label) == k) return &r;
    return nullptr;
}

std::string DeviceRegistry::resolve(const std::string& key_, const std::vector<Board>& roster) const {
    std::lock_guard lk(mu_);
    std::string key = lower(trim(key_));
    if (auto r = by_label_(key)) return r->hwid;
    for (auto& b : roster)
        if (key == b.name || key == hex4(b.addr) || key == lower(b.hwid)) return b.hwid;
    for (auto& r : records_)
        if (key == lower(r.hwid) || key == hex4(r.addr)) return r.hwid;
    std::vector<const DeviceRecord*> named;
    for (auto& r : records_)
        if (key == lower(r.name)) named.push_back(&r);
    if (named.size() == 1) return named[0]->hwid;
    std::vector<const DeviceRecord*> pre;
    for (auto& r : records_)
        if (key.size() >= 4 && starts_with(lower(r.hwid), key)) pre.push_back(&r);
    if (pre.size() == 1) return pre[0]->hwid;
    if (pre.size() > 1) throw Abort(std::format("'{}' matches {} devices: give more of the hardware ID", key, pre.size()));
    throw Abort(std::format("no device '{}': give a name, an address or a hardware ID (see `istcal devices`)", key));
}

}  // namespace ist
