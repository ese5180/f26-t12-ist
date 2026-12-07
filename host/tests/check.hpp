// A tiny test framework: TEST(name) { CHECK(...); }, run by test_main.cpp.
#pragma once

#include <cmath>
#include <filesystem>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

#include "util.hpp"

namespace check {

struct Failure {
    std::string where;
    std::string what;
};

struct Case {
    const char* name;
    void (*fn)();
};

std::vector<Case>& registry();

struct Register {
    Register(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

// Captures what the program prints (pytest's capsys).
class Capture {
public:
    Capture() { prev_ = ist::set_output(&o_, &e_); }
    ~Capture() { ist::set_output(prev_.first, prev_.second); }
    // Everything printed since the last call, then forget it.
    std::pair<std::string, std::string> read() {
        auto r = std::make_pair(o_.str(), e_.str());
        o_.str("");
        e_.str("");
        return r;
    }
    std::string out() { return read().first; }
    std::string err() { return read().second; }

private:
    std::ostringstream o_, e_;
    std::pair<std::ostream*, std::ostream*> prev_;
};

// A fresh, empty folder that is removed again (pytest's tmp_path).
class TempDir {
public:
    TempDir();
    ~TempDir();
    const std::filesystem::path& path() const { return p_; }
    operator const std::filesystem::path&() const { return p_; }
    std::filesystem::path operator/(const std::string& s) const { return p_ / s; }

private:
    std::filesystem::path p_;
};

inline bool contains(const std::string& s, const std::string& sub) { return s.find(sub) != std::string::npos; }

double median(std::vector<double> v);

}  // namespace check

#define CHECK_CAT2(a, b) a##b
#define CHECK_CAT(a, b) CHECK_CAT2(a, b)

#define TEST(name)                                                    \
    static void name();                                               \
    static check::Register CHECK_CAT(reg_, name)(#name, &name);       \
    static void name()

#define CHECK(cond)                                                                                  \
    do {                                                                                             \
        if (!(cond)) throw check::Failure{std::string(__FILE__) + ":" + std::to_string(__LINE__), #cond}; \
    } while (0)

#define CHECK_MSG(cond, msg)                                                                         \
    do {                                                                                             \
        if (!(cond))                                                                                 \
            throw check::Failure{std::string(__FILE__) + ":" + std::to_string(__LINE__),             \
                                 std::string(#cond) + " -- " + (msg)};                               \
    } while (0)

// The expression throws Type, whose what() contains `text`.
#define CHECK_THROWS(expr, Type, text)                                                               \
    do {                                                                                             \
        bool thrown_ = false;                                                                        \
        try {                                                                                        \
            (void)(expr);                                                                            \
        } catch (const Type& e_) {                                                                   \
            thrown_ = true;                                                                          \
            CHECK_MSG(check::contains(e_.what(), text), std::string("message: ") + e_.what());       \
        }                                                                                            \
        CHECK_MSG(thrown_, "expected " #Type " from " #expr);                                        \
    } while (0)
