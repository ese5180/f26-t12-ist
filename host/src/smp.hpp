// SMP (the MCUmgr protocol) over Bluetooth LE: what nRF Connect Device
// Manager speaks to the boards for firmware updates. Requests and responses
// are an 8-byte header and a CBOR map, carried by one GATT characteristic
// (writes without response to the board, notifications back). The board
// reassembles a request that spans several writes.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "cbor.hpp"
#include "mcuboot.hpp"

namespace ist {

constexpr const char* SMP_SERVICE = "8d53dc1d-1db7-4cd3-868b-8a527460aa84";
constexpr const char* SMP_CHAR = "da2e7828-fbce-4e01-ae9e-261174997c48";

// SMP groups and commands used here.
enum SmpOp { SMP_READ = 0, SMP_READ_RSP = 1, SMP_WRITE = 2, SMP_WRITE_RSP = 3 };
constexpr int GROUP_OS = 0, GROUP_IMAGE = 1, GROUP_MEMFAULT = 128;
constexpr int OS_RESET = 5, OS_PARAMS = 6;
constexpr int IMAGE_STATE = 0, IMAGE_UPLOAD = 1, IMAGE_ERASE = 5;
constexpr int MEMFAULT_DEVICE_INFO = 0, MEMFAULT_PROJECT_KEY = 1;

// A device heard advertising.
struct BleDevice {
    std::string name;
    std::string address;
    int rssi = 0;
};

// One Bluetooth LE connection to a device's SMP service. The real one uses
// WinRT on Windows; the tests and the GUI's simulator use SimSmp.
class SmpTransport {
public:
    virtual ~SmpTransport() = default;
    // Devices advertising the SMP service within `seconds` (strongest first).
    virtual std::vector<BleDevice> scan(double seconds, const std::atomic<bool>* cancel = nullptr) = 0;
    // Connect to a name or address; throws std::exception with the reason.
    virtual void connect(const std::string& target, double timeout, std::function<void(std::string_view)> on_data,
                         std::function<void()> on_lost) = 0;
    virtual void disconnect() = 0;
    virtual std::string name() const = 0;
    virtual std::string address() const = 0;
    virtual int mtu() const = 0;
    virtual void write(const std::string& data) = 0;  // one write, at most mtu() - 3 bytes
};

// The platform's transport, or nullptr where there is none.
std::unique_ptr<SmpTransport> make_platform_smp();

// The board answered with an error code.
struct SmpError : std::runtime_error {
    SmpError(const std::string& what, int rc_, int group_) : std::runtime_error(what), rc(rc_), group(group_) {}
    int rc;
    int group;  // -1: a general MCUmgr error
};

// No answer, or the link went away.
struct SmpTimeout : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct OtaCancelled : std::runtime_error {
    OtaCancelled() : std::runtime_error("cancelled") {}
};

// One image slot as the board reports it.
struct SlotInfo {
    int image = 0, slot = 0;
    std::string version;
    std::string hash;  // 32 raw bytes
    bool bootable = false, pending = false, confirmed = false, active = false, permanent = false;
};

// The Memfault MCUmgr group: what nRF Cloud matches releases against.
struct MemfaultDeviceInfo {
    std::string serial, hardware, software_type, version;
};

class SmpClient {
public:
    explicit SmpClient(SmpTransport& t) : t_(t) {}
    ~SmpClient();
    SmpClient(const SmpClient&) = delete;
    SmpClient& operator=(const SmpClient&) = delete;

    void connect(const std::string& target, double timeout);  // throws SmpTimeout
    void disconnect();
    bool connected() const { return connected_ && !lost_; }
    SmpTransport& transport() { return t_; }

    // One request; the response body. Throws SmpError or SmpTimeout.
    Cbor request(int op, int group, int id, const Cbor& body, double timeout = 5.0);

    std::vector<SlotInfo> image_state();
    // Mark an image: test (confirm false) or keep; an empty hash means the
    // running image. Returns the new state.
    std::vector<SlotInfo> set_image_state(const std::string& hash, bool confirm);
    void erase_slot(int slot);
    void reset();  // the board restarts; the link drops
    std::optional<MemfaultDeviceInfo> memfault_info();     // nothing if the board has no Memfault group
    std::optional<std::string> memfault_project_key();
    int buffer_size();  // the largest request the board takes; 0 if it does not say

    // Upload to the secondary slot; progress(bytes done, total).
    void upload(const FirmwareImage& img, const std::function<void(size_t, size_t)>& progress,
                const std::atomic<bool>* cancel = nullptr);

private:
    void on_data(std::string_view d);
    SmpTransport& t_;
    std::mutex mu_;
    std::condition_variable cv_;
    std::string rx_;
    std::map<int, std::string> rsp_;  // seq -> whole packet
    uint8_t seq_ = 0;
    std::atomic<bool> lost_{false};
    bool connected_ = false;
};

std::string smp_error_text(int rc, int group);

}  // namespace ist
