#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <random>

#include "check.hpp"
#include "protocol.hpp"
#include "link.hpp"
#include "sim.hpp"

using namespace ist;

TEST(parse_range_with_prompt_and_ansi) {
    auto m = parse_line("\x1b[1;32muart:~$ \x1b[m@R 17 1a2b 3c4d 2034 812 790 770 9500 118", 1.5);
    CHECK(m);
    auto r = std::get_if<Range>(&*m);
    CHECK(r);
    CHECK(r->seq == 17 && r->init == 0x1A2B && r->resp == 0x3C4D && r->mm == 2034);
    CHECK(r->pair() == Pair(0x1A2B, 0x3C4D) && r->t == 1.5 && !r->raw);
}

TEST(parse_raw_range_and_tof) {
    double tof = 2.5 / M_PER_DTU;
    long long db = 98'304'000, da = 65'536'007;
    long long ra = std::llround(2 * tof + db), rb = std::llround(2 * tof + da);
    auto m = parse_line(std::format("@R 3 0001 0002 2500 1 1 1 1 1 {} {} {} {}", ra, rb, da, db));
    auto r = std::get_if<Range>(&*m);
    CHECK(r && r->tof_m());
    CHECK(std::abs(*r->tof_m() - 2.5) < 0.005);
}

TEST(parse_other_lines) {
    auto f = parse_line("@F 9 1a2b 3c4d 2");
    CHECK(f && std::get_if<Fail>(&*f));
    CHECK(std::get<Fail>(*f).why() == "no response at initiator");
    auto i = parse_line("@I 1a2b c386bbc4cd613e30 404c404c 16436 1500 0 hub 2");
    CHECK(i && std::get_if<Identity>(&*i));
    CHECK(std::get<Identity>(*i).role == "hub" && std::get<Identity>(*i).otp == 0x404C404C);
    auto n = parse_line("@N 3c4d 0011223344556677 404c404c 16436 20261109 anchor 1 4000 0 1000 1.2.0 2");
    CHECK(n && std::get_if<Board>(&*n));
    auto& b = std::get<Board>(*n);
    CHECK(b.role == "anchor" && b.has_pos);
    CHECK((b.pos_mm == std::array<int, 3>{4000, 0, 1000}) && b.factory_delay() == 0x404C);
    auto k = parse_line("@K 4 1a2b 3 4");
    auto ks = k ? as_simple(*k, 'K') : nullptr;
    CHECK(ks && (ks->fields == std::vector<std::string>{"4", "1a2b", "3", "4"}));
    CHECK(!parse_line("random boot text"));
}

TEST(factory_delay_blank_otp) {
    auto b = parse_line("@N 3c4d 0011223344556677 00000000 16436 0 tag 0 0 0 0");
    CHECK(b && !std::get<Board>(*b).factory_delay());
}

TEST(diag_powers) {
    // Equal first-path and total power gives about 0 dB difference.
    double pacc = 120, rx = -80.0;
    long long cir = static_cast<long long>(std::pow(10, (rx + 121.74) / 10) * pacc * pacc / 131072);
    long long f = static_cast<long long>(std::sqrt(std::pow(10, (rx + 121.74) / 10) * pacc * pacc / 3));
    auto [fp_dbm, rx_dbm] = Diag{f, f, f, cir, 120}.powers_dbm();
    CHECK(std::abs(rx_dbm - rx) < 0.1 && std::abs(fp_dbm - rx) < 0.1);
}

// ---- the firmware's integer DS-TWR formula (dwm1001_twr/src/uwb_radio.c) ----

static const int64_t MM_PER_DTU_E5 = 469036;

// Line-by-line port of uwb_dstwr_mm().
static std::optional<int64_t> dstwr_mm_firmware(int64_t ra, int64_t rb, int64_t da, int64_t db) {
    if ((ra | rb | da | db) & 0x80000000LL) return std::nullopt;
    int64_t num = ra * rb - da * db;
    int64_t den = ra + rb + da + db;
    if (den == 0) return std::nullopt;
    bool neg = num < 0;
    uint64_t mag = static_cast<uint64_t>(neg ? -num : num);
    uint64_t q = mag / static_cast<uint64_t>(den), r = mag % static_cast<uint64_t>(den);
    if (q >= (1ULL << 31)) return std::nullopt;
    uint64_t mm_e5 = q * MM_PER_DTU_E5 + (r * MM_PER_DTU_E5) / static_cast<uint64_t>(den);
    int64_t v = static_cast<int64_t>((mm_e5 + 50000) / 100000);
    if (v > 1'000'000) return std::nullopt;
    return neg ? -v : v;
}

TEST(firmware_integer_range_matches_float) {
    std::mt19937_64 rng(4);
    auto uni = [&](double a, double b) { return std::uniform_real_distribution<double>(a, b)(rng); };
    for (int i = 0; i < 2000; ++i) {
        double d = uni(-0.5, 40.0);
        double tof = d / M_PER_DTU;
        double drift_a = 1 + uni(-20e-6, 20e-6);  // crystal error of each board
        double drift_b = 1 + uni(-20e-6, 20e-6);
        double db_true = uni(1.5e-3, 10e-3) / 15.65e-12;
        double da_true = uni(1.0e-3, 10e-3) / 15.65e-12;
        int64_t ra = std::llround((2 * tof + db_true) * drift_a);
        int64_t da = std::llround(da_true * drift_a);
        int64_t rb = std::llround((2 * tof + da_true) * drift_b);
        int64_t db = std::llround(db_true * drift_b);
        auto mm = dstwr_mm_firmware(ra, rb, da, db);
        double exact = (static_cast<double>(ra) * rb - static_cast<double>(da) * db) /
                       static_cast<double>(ra + rb + da + db) * M_PER_DTU * 1000;
        CHECK(mm && std::abs(*mm - exact) <= 0.6);
        // +-20 ppm clock drift adds well under a millimetre; the rest is the
        // integer timestamps (+-0.5 unit = 2.3 mm each).
        CHECK(std::abs(*mm - d * 1000) < 3.0);
    }
}

TEST(firmware_constant) { CHECK(std::abs(MM_PER_DTU_E5 / 1e5 - M_PER_DTU * 1000) < 1e-4); }

TEST(parse_mode_line) {
    auto m = parse_line("@M track 2 2 1");
    auto s = m ? as_simple(*m, 'M') : nullptr;
    CHECK(s && (s->fields == std::vector<std::string>{"track", "2", "2", "1"}));
}

TEST(parse_anchor_low_power_lines) {
    auto st = parse_line("@Y 1a2b stat 50 48 -12 0 1");
    auto y = st ? as_simple(*st, 'Y') : nullptr;
    CHECK(y && y->fields.size() == 7 && y->fields[1] == "stat" && y->fields[4] == "-12");
    auto lp = parse_line("@Y lp 1 5000");
    CHECK(lp && as_simple(*lp, 'Y', "lp"));
}

TEST(parse_idle_sleep_lines) {
    auto i = parse_line("@Y idle 1 1000");
    auto y = i ? as_simple(*i, 'Y', "idle") : nullptr;
    CHECK(y && y->fields.size() == 3 && y->fields[2] == "1000");
    auto w = parse_line("@Y wake done");
    CHECK(w && as_simple(*w, 'Y', "wake"));
}

TEST(protocol_parses_mark_line) {
    auto m = parse_line("@X 1be7 mark 1", 2.0);
    CHECK(m);
    auto s = std::get_if<Simple>(&*m);
    CHECK(s && s->kind == 'X');
    CHECK(s->fields.size() == 3 && s->fields[0] == "1be7" && s->fields[1] == "mark" && s->fields[2] == "1");
}

namespace {

std::vector<std::string> drain(SimHub& hub, const std::string& cmd) {
    std::vector<std::string> out;
    auto g = hub.handle(cmd);
    while (auto l = g.next()) out.push_back(*l);
    return out;
}

int count_lines(const std::vector<std::string>& v, const std::string& want) {
    int n = 0;
    for (auto& l : v) n += l == want;
    return n;
}

// A hub with one anchor and one tag, scanned.
std::pair<SimHub, int> scanned_hub() {
    SimHub hub(default_layout(std::nullopt, 1, 1, 1), 2);
    drain(hub, "scan");
    int tag = 0;
    for (auto& b : hub.boards)
        if (b.role == "tag") tag = b.addr;
    return {std::move(hub), tag};
}

}  // namespace

TEST(sim_accepts_guide_and_reports_it) {
    auto [hub, tag] = scanned_hub();
    CHECK(!hub.guide_of(tag));
    auto out = drain(hub, std::format("guide {:04x} 2a", tag));
    CHECK(out.empty());
    CHECK(hub.guide_of(tag) == 0x2a);
    drain(hub, std::format("guide {:04x} ff", tag));
    CHECK(hub.guide_of(tag) == 0xff);
    // Malformed lines are refused and leave the byte alone.
    for (auto bad : {"guide", "guide zz 2a", "guide {:04x}", "guide {:04x} 2a 3", "guide {:04x} 100",
                     "guide {:04x} xx"}) {
        auto out2 = drain(hub, std::vformat(bad, std::make_format_args(tag)));
        CHECK(out2.size() == 1 && out2[0].starts_with("@E guide: bad arguments"));
    }
    CHECK(hub.guide_of(tag) == 0xff);
}

TEST(sim_button_press_emits_mark_line) {
    auto [hub, tag] = scanned_hub();
    std::string mark = std::format("@X {:04x} mark 1", tag);
    std::string anchor;
    for (auto& b : hub.boards)
        if (b.role == "anchor") anchor = std::format("{:04x}", b.addr);
    std::string track = std::format("track 3 {:04x} {}", tag, anchor);
    CHECK(count_lines(drain(hub, track), mark) == 0);
    // Press once tracking is under way (after the session's @A line; the
    // boards slept after the first track, so a wake burst comes first).
    std::vector<std::string> out;
    auto g = hub.handle(track);
    do out.push_back(*g.next());
    while (!out.back().starts_with("@A"));
    hub.press_button(tag);
    while (auto l = g.next()) out.push_back(*l);
    CHECK(count_lines(out, mark) == 1);
    CHECK(count_lines(drain(hub, track), mark) == 0);
}

TEST(sim_press_before_tracking_is_not_delivered) {
    auto [hub, tag] = scanned_hub();
    std::string mark = std::format("@X {:04x} mark 1", tag);
    std::string anchor;
    for (auto& b : hub.boards)
        if (b.role == "anchor") anchor = std::format("{:04x}", b.addr);
    hub.press_button(tag);  // idle: the session start clears it
    CHECK(count_lines(drain(hub, std::format("track 3 {:04x} {}", tag, anchor)), mark) == 0);
}

TEST(sim_link_takes_guide_while_a_mode_runs) {
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, 1, 1, 1), 2);
    SimLink lk(hub);
    lk.send("scan 1");
    while (lk.read_line(0)) {}
    int tag = 0;
    for (auto& b : hub->boards)
        if (b.role == "tag") tag = b.addr;
    lk.send("mode track 0");
    lk.send(std::format("guide {:04x} 05", tag));
    CHECK(hub->guide_of(tag) == 5);
    auto l = lk.read_line(1.0);
    CHECK(l && !l->starts_with("@E"));
    lk.send("stop");
}
