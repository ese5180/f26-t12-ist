// Small helpers shared by the whole host program: errors, terminal output,
// Ctrl+C, time and string handling.
#pragma once

#include <filesystem>
#include <format>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace ist {

// A command cannot go on; the message is shown as "error: ...".
struct Abort : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Ctrl+C was pressed while a hub command was running.
struct Interrupted : std::exception {
    const char* what() const noexcept override { return "interrupted"; }
};

// ---- terminal output (redirectable, for the tests) ----

std::ostream& out();
std::ostream& err();
// nullptr restores std::cout / std::cerr. Returns the previous pair.
std::pair<std::ostream*, std::ostream*> set_output(std::ostream* o, std::ostream* e);

void say(const std::string& msg = "");
void warn(const std::string& msg);       // "warning: ..." on stderr
void error_line(const std::string& msg); // "error: ..." on stderr

// ---- Files ----

// Write `text` to `<path>.tmp` and rename it over `path`, so a crash or a power
// cut never leaves half a file, and a failed write leaves the old file as it
// was. Creates the folder. Warns and returns false when it cannot.
bool write_file_atomic(const std::filesystem::path& path, const std::string& text);

// ---- Ctrl+C ----

void install_interrupt_handler();
bool interrupt_pending();
void clear_interrupt();
void raise_interrupt();       // as if Ctrl+C was pressed (tests)
void check_interrupt();       // throws Interrupted (and clears) if pending

// ---- time ----

double now();                                   // seconds since the epoch
std::string local_time(const char* fmt);        // strftime on the local time
void sleep_s(double seconds);

// ---- strings ----

std::string lower(std::string s);
std::string trim(std::string_view s);
std::vector<std::string> split_ws(std::string_view s);
std::vector<std::string> split(std::string_view s, char sep);
std::string join(const std::vector<std::string>& parts, std::string_view sep);
bool starts_with(std::string_view s, std::string_view prefix);
std::string hex4(long long addr);                // "1a2b"

// Strict number parsing, like Python's int() / float(): the whole text
// (surrounding blanks allowed) must be the number.
bool parse_int(std::string_view s, long long& v, int base = 10);
bool parse_double(std::string_view s, double& v);
int to_int(std::string_view s, int base = 10);     // throws std::invalid_argument
double to_double(std::string_view s);              // throws std::invalid_argument

// POSIX shell-like splitting (shlex.split); throws std::invalid_argument on
// an unclosed quote.
std::vector<std::string> shell_split(std::string_view s);

}  // namespace ist
