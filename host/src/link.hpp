// Links to the hub: Bluetooth (Nordic UART service), USB serial, or the
// simulator. Each link sends command lines and yields received lines.
#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "generator.hpp"

namespace ist {

class SimHub;

constexpr const char* NUS_SERVICE = "6e400001-b5a3-f393-e0a9-e50e24dcca9e";
constexpr const char* NUS_RX = "6e400002-b5a3-f393-e0a9-e50e24dcca9e";  // PC -> hub (write)
constexpr const char* NUS_TX = "6e400003-b5a3-f393-e0a9-e50e24dcca9e";  // hub -> PC (notify)

// Memfault diagnostic service (MDS): how a Bluetooth gateway collects the
// board's Memfault data (heartbeats, coredumps) and where it uploads them.
constexpr const char* MDS_SERVICE = "54220000-f6a5-4007-a371-722f4ebd8436";
constexpr const char* MDS_DEVICE_ID = "54220002-f6a5-4007-a371-722f4ebd8436";  // read
constexpr const char* MDS_DATA_URI = "54220003-f6a5-4007-a371-722f4ebd8436";   // read
constexpr const char* MDS_AUTH = "54220004-f6a5-4007-a371-722f4ebd8436";       // read: "Header:value"
constexpr const char* MDS_EXPORT = "54220005-f6a5-4007-a371-722f4ebd8436";     // write 1/0, notify chunks

struct MdsInfo {
    std::string device_id;  // the board's Memfault serial
    std::string uri;        // where each chunk is POSTed
    std::string auth;       // one HTTP header, "Name:value" (the project key)
};

// Called for each diagnostics notification: one byte of chunk number (low 5
// bits), then one Memfault chunk. May be called on another thread.
using ChunkFn = std::function<void(std::string_view)>;

// The link could not be opened, or went away.
struct LinkError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Base: a line queue filled by a reader.
class Link {
public:
    explicit Link(std::string name) : name(std::move(name)) {}
    virtual ~Link() = default;
    Link(const Link&) = delete;
    Link& operator=(const Link&) = delete;

    const std::string name;
    std::atomic<bool> alive{true};  // false once the link is lost

    // Every line sent and received goes to the log with a timestamp; every
    // `@` line (and every command sent) to the echo.
    void set_log(std::ostream* log);
    void set_echo(std::function<void(const std::string&)> echo);

    void send(const std::string& cmd);  // throws LinkError
    virtual std::optional<std::string> read_line(double timeout);
    void drain();
    virtual void close() {}

    // The board's Memfault diagnostics, where the link carries them
    // (Bluetooth and the simulator; USB does not). Throws LinkError.
    virtual std::optional<MdsInfo> diagnostics() { return std::nullopt; }
    // Start (chunks go to on_chunk) or stop the diagnostics export.
    virtual void diagnostics_stream(bool on, ChunkFn on_chunk = {}) {
        (void)on;
        (void)on_chunk;
    }

protected:
    void got(std::string line);
    virtual void do_send(const std::string& cmd) = 0;

private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<std::string> q_;
    std::mutex log_mu_;
    std::ostream* log_ = nullptr;
    std::function<void(const std::string&)> echo_;
};

// In-process simulated hub.
class SimLink : public Link {
public:
    explicit SimLink(std::shared_ptr<SimHub> hub);
    std::shared_ptr<SimHub> hub;
    std::optional<std::string> read_line(double timeout) override;
    std::optional<MdsInfo> diagnostics() override;
    void diagnostics_stream(bool on, ChunkFn on_chunk = {}) override;

protected:
    void do_send(const std::string& cmd) override;

private:
    void advance();
    void export_chunks();
    std::mutex mds_mu_;
    ChunkFn mds_fn_;
    int mds_seq_ = 0;
    std::optional<Generator<std::string>> gen_;
    std::optional<std::string> peek_;  // the running command's next line
};

// The hub's USB serial port (J-Link virtual COM port, 115200 8N1).
class SerialLink : public Link {
public:
    explicit SerialLink(const std::string& port, int baud = 115200);
    ~SerialLink() override;
    void close() override;

protected:
    void do_send(const std::string& cmd) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// One Bluetooth LE connection to a device with the Nordic UART service.
// The real one uses WinRT on Windows; the tests use a stand-in.
class BleTransport {
public:
    virtual ~BleTransport() = default;
    // Find the device advertising `target` (a name or an address) and
    // connect; throws std::exception with the reason on failure.
    virtual void connect(const std::string& target, double timeout,
                         std::function<void(std::string_view)> on_data,
                         std::function<void()> on_lost) = 0;
    virtual std::string address() const = 0;
    virtual int mtu() const = 0;
    virtual void write(const std::string& data) = 0;  // throws std::exception
    virtual void disconnect() = 0;
    // The Memfault diagnostic service, if the device has it (read at connect).
    virtual std::optional<MdsInfo> mds() { return std::nullopt; }
    // Subscribe and start the export, or stop it and unsubscribe; throws
    // std::exception.
    virtual void mds_stream(bool on, ChunkFn on_chunk) {
        (void)on;
        (void)on_chunk;
        throw std::runtime_error("no Memfault diagnostic service");
    }
};

// Does an advertisement (device name, advertised local name, address) match
// the wanted name or address? Case does not matter.
bool ble_match(const std::string& want, const std::string& dev_name, const std::string& local_name,
               const std::string& address);

// The platform's transport, or nullptr where there is none.
std::unique_ptr<BleTransport> make_platform_ble();

// The hub's Nordic UART service. `target` is the advertised name (default
// ist-hub) or a Bluetooth address. The hub serves one central at a time, and
// the connection is unauthenticated, so no pairing is needed.
class BleLink : public Link {
public:
    explicit BleLink(const std::string& target = "ist-hub", double timeout = 15.0,
                     std::unique_ptr<BleTransport> transport = nullptr);
    ~BleLink() override;
    void close() override;
    std::optional<MdsInfo> diagnostics() override;
    void diagnostics_stream(bool on, ChunkFn on_chunk = {}) override;

    std::string target;
    std::string address;
    int mtu = 23;

protected:
    void do_send(const std::string& cmd) override;

private:
    void on_data(std::string_view data);
    std::unique_ptr<BleTransport> t_;
    std::mutex buf_mu_;
    std::string buf_;
    bool closed_ = false;
};

struct PortInfo {
    std::string device;       // COM7, /dev/ttyACM0
    std::string description;  // friendly name and manufacturer
};
std::vector<PortInfo> list_serial_ports();

// The serial port whose board answers `uwb id` as a hub, or "".
std::string find_hub_port();

}  // namespace ist
