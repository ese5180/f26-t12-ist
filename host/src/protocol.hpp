// Hub line protocol: parsing of the `@` lines and radio constants.
//
// The hub (dwm1001_twr, role hub) answers every command with lines that start
// with `@` and a letter. Anything else on the link (shell prompt, echo, boot
// messages) is ignored. See dwm1001_twr/src/hub.c for the authoritative list.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "json.hpp"

namespace ist {

// Speed of light in air and the DW1000 time unit (1 / (128 * 499.2 MHz)).
constexpr double C_AIR = 299'702'547.0;
constexpr double DTU_S = 1.0 / (128 * 499.2e6);
constexpr double M_PER_DTU = C_AIR * DTU_S;  // 4.690 mm of range per DW1000 time unit

constexpr int ANT_DELAY_NOMINAL = 16436;
constexpr int ANT_DELAY_MIN = 15000;
constexpr int ANT_DELAY_MAX = 18000;

// DW1000 receive-power constant for 64 MHz PRF (User Manual 4.7).
constexpr double A_PRF64 = 121.74;

using Pair = std::pair<int, int>;  // two board addresses, lower first

std::string fail_reason(int reason);

struct Identity {
    int addr = 0;
    std::string hwid;
    uint32_t otp = 0;
    int delay = 0;
    int reply_uus = 0;
    long long cal_id = 0;
    std::string role;
    int proto = 0;
};

struct Board {
    int addr = 0;
    std::string hwid;
    uint32_t otp = 0;
    int delay = 0;
    long long cal_id = 0;
    std::string role;
    bool has_pos = false;
    std::array<int, 3> pos_mm{0, 0, 0};
    std::string version;
    int proto = 0;
    std::string name;

    // Factory antenna delay from the OTP word, or nothing if blank.
    std::optional<int> factory_delay() const;
    Json to_json() const;
    static Board from_json(const Json& d);
};

struct Diag {
    long long fp1 = 0, fp2 = 0, fp3 = 0, cir = 0, pacc = 0;
    // (first-path power, total receive power) in dBm.
    std::pair<double, double> powers_dbm() const;
    // Receive minus first-path power: < 6 dB clear path, > 10 dB likely blocked.
    double nlos_db() const;
};

struct Range {
    int seq = 0;
    int init = 0;
    int resp = 0;
    int mm = 0;
    Diag diag;
    std::optional<std::array<long long, 4>> raw;  // ra rb da db (raw mode)
    double t = 0.0;

    double m() const { return mm / 1000.0; }
    std::optional<double> tof_m() const;  // range from the raw intervals
    Pair pair() const { return {std::min(init, resp), std::max(init, resp)}; }
};

struct Fail {
    int seq = 0;
    int init = 0;
    int resp = 0;
    int reason = 0;
    double t = 0.0;
    std::string why() const { return fail_reason(reason); }
};

// Any other @ line: kind letter plus its fields.
struct Simple {
    char kind = 0;
    std::vector<std::string> fields;
    double t = 0.0;
};

using Message = std::variant<Identity, Board, Range, Fail, Simple>;

// Parse one line from the hub; nothing if it carries no @ message.
std::optional<Message> parse_line(std::string_view line, double t = 0.0);

// The Simple message of the given kind (and first field), or nullptr.
const Simple* as_simple(const Message& m, char kind = 0, const char* first = nullptr);

}  // namespace ist
