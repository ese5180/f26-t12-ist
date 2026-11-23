#include "util.hpp"

#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <ctime>
#include <fstream>
#include <iostream>
#include <mutex>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#else
#include <csignal>
#endif

namespace ist {

namespace {
std::ostream* g_out = nullptr;
std::ostream* g_err = nullptr;
std::mutex g_print;
std::atomic<bool> g_interrupt{false};
}  // namespace

std::ostream& out() { return g_out ? *g_out : std::cout; }
std::ostream& err() { return g_err ? *g_err : std::cerr; }

std::pair<std::ostream*, std::ostream*> set_output(std::ostream* o, std::ostream* e) {
    std::lock_guard lk(g_print);
    auto prev = std::make_pair(g_out, g_err);
    g_out = o;
    g_err = e;
    return prev;
}

void say(const std::string& msg) {
    std::lock_guard lk(g_print);
    out() << msg << '\n' << std::flush;
}

void warn(const std::string& msg) {
    std::lock_guard lk(g_print);
    err() << "warning: " << msg << '\n' << std::flush;
}

void error_line(const std::string& msg) {
    std::lock_guard lk(g_print);
    err() << "error: " << msg << '\n' << std::flush;
}

// ---- Ctrl+C ----

#ifdef _WIN32
static BOOL WINAPI on_ctrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT) {
        g_interrupt = true;
        return TRUE;
    }
    return FALSE;
}
void install_interrupt_handler() { SetConsoleCtrlHandler(on_ctrl, TRUE); }
#else
static void on_sigint(int) { g_interrupt = true; }
void install_interrupt_handler() {
    struct sigaction sa {};
    sa.sa_handler = on_sigint;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // no SA_RESTART: a blocking read returns
    sigaction(SIGINT, &sa, nullptr);
}
#endif

bool interrupt_pending() { return g_interrupt.load(); }
void clear_interrupt() { g_interrupt = false; }
void raise_interrupt() { g_interrupt = true; }

void check_interrupt() {
    if (g_interrupt.exchange(false)) throw Interrupted();
}

// ---- time ----

double now() {
    using namespace std::chrono;
    return duration<double>(system_clock::now().time_since_epoch()).count();
}

std::string local_time(const char* fmt) {
    std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[128];
    size_t n = std::strftime(buf, sizeof buf, fmt, &tm);
    return std::string(buf, n);
}

void sleep_s(double seconds) {
    if (seconds > 0) std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
}

// ---- strings ----

std::string lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool is_space(char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; }

std::string trim(std::string_view s) {
    size_t a = 0, b = s.size();
    while (a < b && is_space(s[a])) ++a;
    while (b > a && is_space(s[b - 1])) --b;
    return std::string(s.substr(a, b - a));
}

std::vector<std::string> split_ws(std::string_view s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && is_space(s[i])) ++i;
        size_t j = i;
        while (j < s.size() && !is_space(s[j])) ++j;
        if (j > i) out.emplace_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

std::vector<std::string> split(std::string_view s, char sep) {
    std::vector<std::string> out;
    size_t start = 0;
    while (true) {
        size_t p = s.find(sep, start);
        if (p == std::string_view::npos) {
            out.emplace_back(s.substr(start));
            return out;
        }
        out.emplace_back(s.substr(start, p - start));
        start = p + 1;
    }
}

std::string join(const std::vector<std::string>& parts, std::string_view sep) {
    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i) out += sep;
        out += parts[i];
    }
    return out;
}

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.substr(0, prefix.size()) == prefix;
}

std::string hex4(long long addr) { return std::format("{:04x}", addr); }

bool parse_int(std::string_view s, long long& v, int base) {
    std::string t = trim(s);
    std::string_view sv = t;
    if (!sv.empty() && sv[0] == '+') sv.remove_prefix(1);
    if (sv.empty() || sv[0] == '+') return false;
    auto [p, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), v, base);
    return ec == std::errc() && p == sv.data() + sv.size();
}

bool parse_double(std::string_view s, double& v) {
    std::string t = trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    v = std::strtod(t.c_str(), &end);
    return end == t.c_str() + t.size();
}

int to_int(std::string_view s, int base) {
    long long v;
    if (!parse_int(s, v, base)) throw std::invalid_argument(std::string(s));
    return static_cast<int>(v);
}

double to_double(std::string_view s) {
    double v;
    if (!parse_double(s, v)) throw std::invalid_argument(std::string(s));
    return v;
}

std::vector<std::string> shell_split(std::string_view s) {
    std::vector<std::string> out;
    std::string cur;
    bool have = false;
    size_t i = 0;
    while (i < s.size()) {
        char c = s[i];
        if (is_space(c)) {
            if (have) out.push_back(cur);
            cur.clear();
            have = false;
            ++i;
        } else if (c == '\'') {
            size_t j = s.find('\'', i + 1);
            if (j == std::string_view::npos) throw std::invalid_argument("No closing quotation");
            cur += s.substr(i + 1, j - i - 1);
            have = true;
            i = j + 1;
        } else if (c == '"') {
            ++i;
            bool closed = false;
            while (i < s.size()) {
                if (s[i] == '"') {
                    closed = true;
                    ++i;
                    break;
                }
                if (s[i] == '\\' && i + 1 < s.size() &&
                    (s[i + 1] == '"' || s[i + 1] == '\\' || s[i + 1] == '$' || s[i + 1] == '`')) {
                    cur += s[i + 1];
                    i += 2;
                    continue;
                }
                cur += s[i++];
            }
            if (!closed) throw std::invalid_argument("No closing quotation");
            have = true;
        } else if (c == '\\') {
            if (i + 1 >= s.size()) throw std::invalid_argument("No escaped character");
            cur += s[i + 1];
            have = true;
            i += 2;
        } else {
            cur += c;
            have = true;
            ++i;
        }
    }
    if (have) out.push_back(cur);
    return out;
}

bool write_file_atomic(const std::filesystem::path& path, const std::string& text) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);
    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        f << text;
        f.flush();
        if (!f) {
            f.close();
            std::error_code rm;
            if (fs::is_regular_file(tmp, rm)) fs::remove(tmp, rm);  // our half-written scratch, not someone's folder
            warn(std::format("cannot write {}", tmp.string()));
            return false;
        }
        f.close();
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        warn(std::format("cannot write {} ({})", path.string(), ec.message()));
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

}  // namespace ist
