#include "protocol.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <format>

#include "util.hpp"

namespace ist {

std::string fail_reason(int reason) {
    switch (reason) {
        case 1: return "no poll";
        case 2: return "no response at initiator";
        case 3: return "no final";
        case 4: return "no report";
        case 5: return "inconsistent timestamps";
        default: return std::format("reason {}", reason);
    }
}

std::optional<int> Board::factory_delay() const {
    for (uint32_t half : {(otp >> 16) & 0xFFFFu, otp & 0xFFFFu}) {
        int h = static_cast<int>(half);
        if (h >= ANT_DELAY_MIN && h <= ANT_DELAY_MAX) return h;
    }
    return std::nullopt;
}

Json Board::to_json() const {
    Json d = Json::object();
    d["addr"] = hex4(addr);
    d["hwid"] = hwid;
    d["otp"] = std::format("{:08x}", otp);
    d["delay"] = delay;
    d["cal_id"] = cal_id;
    d["role"] = role;
    d["has_pos"] = has_pos;
    Json p = Json::array();
    for (int v : pos_mm) p.push_back(v);
    d["pos_mm"] = p;
    d["version"] = version;
    d["proto"] = proto;
    d["name"] = name;
    return d;
}

Board Board::from_json(const Json& d) {
    Board b;
    b.addr = to_int(d.at("addr").as_string(), 16);
    b.hwid = d.at("hwid").as_string();
    long long otp;
    if (!parse_int(d.at("otp").as_string(), otp, 16)) throw std::runtime_error("bad otp");
    b.otp = static_cast<uint32_t>(otp);
    b.delay = static_cast<int>(d.at("delay").as_int());
    b.cal_id = d.at("cal_id").as_int();
    b.role = d.at("role").as_string();
    b.has_pos = d.at("has_pos").as_bool();
    for (size_t i = 0; i < 3; ++i) b.pos_mm[i] = static_cast<int>(d.at("pos_mm")[i].as_int());
    if (d.contains("version")) b.version = d.at("version").as_string();
    if (d.contains("proto")) b.proto = static_cast<int>(d.at("proto").as_int());
    if (d.contains("name")) b.name = d.at("name").as_string();
    return b;
}

std::pair<double, double> Diag::powers_dbm() const {
    double n2 = std::pow(static_cast<double>(std::max<long long>(pacc, 1)), 2);
    double fp = static_cast<double>(fp1) * fp1 + static_cast<double>(fp2) * fp2 +
                static_cast<double>(fp3) * fp3;
    double fp_dbm = 10 * std::log10(std::max(fp, 1.0) / n2) - A_PRF64;
    double rx_dbm =
        10 * std::log10(static_cast<double>(std::max<long long>(cir, 1)) * 131072.0 / n2) - A_PRF64;
    return {fp_dbm, rx_dbm};
}

double Diag::nlos_db() const {
    auto [fp, rx] = powers_dbm();
    return rx - fp;
}

std::optional<double> Range::tof_m() const {
    if (!raw) return std::nullopt;
    double ra = static_cast<double>((*raw)[0]), rb = static_cast<double>((*raw)[1]);
    double da = static_cast<double>((*raw)[2]), db = static_cast<double>((*raw)[3]);
    return (ra * rb - da * db) / (ra + rb + da + db) * M_PER_DTU;
}

// Remove ANSI escape sequences: ESC [ [0-9;?]* letter.
static std::string strip_ansi(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '\x1b' && i + 1 < s.size() && s[i + 1] == '[') {
            size_t j = i + 2;
            while (j < s.size() && (std::isdigit(static_cast<unsigned char>(s[j])) || s[j] == ';' ||
                                    s[j] == '?'))
                ++j;
            if (j < s.size() && std::isalpha(static_cast<unsigned char>(s[j]))) {
                i = j + 1;
                continue;
            }
        }
        out += s[i++];
    }
    return out;
}

namespace {
struct Bad {};
long long num(const std::string& s, int base = 10) {
    long long v;
    if (!parse_int(s, v, base)) throw Bad{};
    return v;
}
int inum(const std::string& s, int base = 10) { return static_cast<int>(num(s, base)); }
}  // namespace

std::optional<Message> parse_line(std::string_view raw_line, double t) {
    std::string line = strip_ansi(raw_line);
    size_t at = line.find('@');
    if (at == std::string::npos) return std::nullopt;
    std::string body = trim(std::string_view(line).substr(at));
    if (body.size() < 2 || !std::isupper(static_cast<unsigned char>(body[1]))) return std::nullopt;
    char kind = body[1];
    std::vector<std::string> f;
    // Fields follow the letter after white space; "@Rxyz" has none.
    if (body.size() == 2 || std::isspace(static_cast<unsigned char>(body[2])))
        f = split_ws(std::string_view(body).substr(2));
    try {
        if (kind == 'I' && f.size() >= 8) {
            Identity i;
            i.addr = inum(f[0], 16);
            i.hwid = f[1];
            i.otp = static_cast<uint32_t>(num(f[2], 16));
            i.delay = inum(f[3]);
            i.reply_uus = inum(f[4]);
            i.cal_id = num(f[5]);
            i.role = f[6];
            i.proto = inum(f[7]);
            return i;
        }
        if (kind == 'N' && f.size() >= 10) {
            Board b;
            b.addr = inum(f[0], 16);
            b.hwid = f[1];
            b.otp = static_cast<uint32_t>(num(f[2], 16));
            b.delay = inum(f[3]);
            b.cal_id = num(f[4]);
            b.role = f[5];
            b.has_pos = f[6] == "1";
            b.pos_mm = {inum(f[7]), inum(f[8]), inum(f[9])};
            if (f.size() > 10) b.version = f[10];
            if (f.size() > 11) b.proto = inum(f[11]);
            return b;
        }
        if (kind == 'R' && f.size() >= 9) {
            Range r;
            r.seq = inum(f[0]);
            r.init = inum(f[1], 16);
            r.resp = inum(f[2], 16);
            r.mm = inum(f[3]);
            r.diag = Diag{num(f[4]), num(f[5]), num(f[6]), num(f[7]), num(f[8])};
            if (f.size() >= 13) r.raw = std::array<long long, 4>{num(f[9]), num(f[10]), num(f[11]), num(f[12])};
            r.t = t;
            return r;
        }
        if (kind == 'F' && f.size() >= 4) {
            return Fail{inum(f[0]), inum(f[1], 16), inum(f[2], 16), inum(f[3]), t};
        }
    } catch (const Bad&) {
        return std::nullopt;
    }
    return Simple{kind, std::move(f), t};
}

const Simple* as_simple(const Message& m, char kind, const char* first) {
    auto s = std::get_if<Simple>(&m);
    if (!s) return nullptr;
    if (kind && s->kind != kind) return nullptr;
    if (first && (s->fields.empty() || s->fields[0] != first)) return nullptr;
    return s;
}

}  // namespace ist
