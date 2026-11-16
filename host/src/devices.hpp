// Every board this PC has ever identified, by hardware ID, with the name the
// user gave it. Kept in cal_out/devices.json and updated after every scan, so
// it outlives the roster (which only holds the boards of the last scan).
//
// Power: the boards do not report a battery voltage over UWB. What is known
// is how each role is powered (the firmware reports the same to Memfault as
// `power_source`: the hub and the anchors run on external power, a tag on a
// battery) and whether the board answered recently, which is what the power
// status shows.
#pragma once

#include <array>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "protocol.hpp"

namespace ist {

enum class PowerSource { Unknown, External, Battery };

// How a board of this role is powered (dwm1001_twr/src/main.c).
PowerSource power_source(const std::string& role);
const char* power_name(PowerSource p);  // "external", "battery", "unknown"

struct DeviceRecord {
    std::string hwid;  // the key
    std::string role;
    int addr = 0;
    std::string label;  // the user's name for it; "" = none
    std::string name;   // its roster name at the last scan (hub, anchor1, ...)
    std::string version;
    int delay = 0;
    long long cal_id = 0;
    bool has_pos = false;
    std::array<int, 3> pos_mm{0, 0, 0};
    double first_seen = 0;  // seconds since the epoch
    double last_seen = 0;
    int scans = 0;     // scans it answered
    std::string link;  // the link it was last seen over (Bluetooth, USB, simulator)
    // Tags: motion gating wanted (dwm1001_twr MOT-09). The firmware turns it
    // off at every boot and at the end of every tracking session, so `track`
    // applies it each time the tag shows up, through the hub's `motion`.
    bool gating = false;

    // The label, else the roster name.
    std::string display() const { return label.empty() ? name : label; }
    PowerSource power() const { return power_source(role); }
};

// Safe to use from several threads (the GUI renames while a scan runs).
class DeviceRegistry {
public:
    // A missing file is an empty registry; an unreadable one warns.
    void load(const std::filesystem::path& p);
    void save() const;  // to the path it was loaded from (nothing if none)
    const std::filesystem::path& path() const { return path_; }

    // The boards of a scan answered at time t: new ones are added, known ones
    // updated, and every one counts one more scan.
    void seen(const std::vector<Board>& roster, double t, const std::string& link);
    // Delays, positions and roster names changed (no new sighting).
    void refresh(const std::vector<Board>& roster);

    // Name a device ("" removes the name). Throws Abort when the label is
    // unusable or another device has it.
    void set_label(const std::string& hwid, const std::string& label);
    bool forget(const std::string& hwid);
    // Motion gating wanted for a tag; throws Abort for other roles.
    void set_gating(const std::string& hwid, bool on);

    std::optional<DeviceRecord> find(const std::string& hwid) const;
    std::optional<DeviceRecord> by_label(const std::string& label) const;  // case does not matter
    // The hardware ID meant by a label, a roster name, an address or a hardware
    // ID (or a unique prefix of one); throws Abort.
    std::string resolve(const std::string& key, const std::vector<Board>& roster) const;

    // Hub first, then anchors, then tags, each by address.
    std::vector<DeviceRecord> records() const;

private:
    DeviceRecord& upsert(const Board& b);
    void sort();
    const DeviceRecord* find_(const std::string& hwid) const;
    const DeviceRecord* by_label_(const std::string& label) const;
    mutable std::mutex mu_;
    std::filesystem::path path_;
    std::vector<DeviceRecord> records_;
};

// Why a label cannot be used, or nothing.
std::optional<std::string> label_problem(const std::string& label);

}  // namespace ist
