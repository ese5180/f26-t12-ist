// Runs every TEST. Arguments: substrings of the test names to run (default all).
#include <algorithm>
#include <chrono>
#include <exception>
#include <iostream>
#include <random>

#include "check.hpp"

namespace check {

std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}

TempDir::TempDir() {
    static std::mt19937_64 rng(std::random_device{}());
    auto base = std::filesystem::temp_directory_path() / "ist-tests";
    do p_ = base / std::to_string(rng());
    while (std::filesystem::exists(p_));
    std::filesystem::create_directories(p_);
}

TempDir::~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(p_, ec);
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    size_t n = v.size();
    if (!n) return NAN;
    return n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

}  // namespace check

int main(int argc, char** argv) {
    std::vector<std::string> filters(argv + 1, argv + argc);
    int passed = 0, failed = 0;
    auto t0 = std::chrono::steady_clock::now();
    for (auto& c : check::registry()) {
        if (!filters.empty() &&
            std::none_of(filters.begin(), filters.end(), [&](auto& f) { return check::contains(c.name, f); }))
            continue;
        std::string problem;
        {
            check::Capture quiet;  // a test's own output is not shown
            try {
                c.fn();
            } catch (const check::Failure& f) {
                problem = f.where + ": CHECK(" + f.what + ") failed";
            } catch (const std::exception& e) {
                problem = std::string("unexpected exception: ") + e.what();
            } catch (...) {
                problem = "unexpected exception";
            }
        }
        if (problem.empty()) {
            ++passed;
            std::cout << "PASS " << c.name << "\n";
        } else {
            ++failed;
            std::cout << "FAIL " << c.name << "\n     " << problem << "\n";
        }
    }
    double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::cout << "\n" << passed << " passed, " << failed << " failed in " << s << " s\n";
    return failed ? 1 : 0;
}
