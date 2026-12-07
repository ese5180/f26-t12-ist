// The firmware update window's worker: scans for boards, reads them, loads
// images (file or nRF Cloud) and runs updates on its own thread, with a
// snapshot for the window to draw. When the board to update is the hub the
// window is connected to over Bluetooth, the hub link is closed for the
// update (the hub serves one connection) and opened again afterwards.
// Nothing here depends on the GUI toolkit, so the tests drive it.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "controller.hpp"
#include "ota.hpp"
#include "smp_sim.hpp"

namespace ist::gui {

struct OtaView {
    bool simulated = false;
    bool busy = false;
    std::string op;  // scan, read, cloud, update, confirm
    bool scanned = false;
    std::vector<BleDevice> found;
    std::optional<DeviceReport> device;
    std::optional<FirmwareImage> image;
    std::string image_from;  // "file" or "nRF Cloud"
    std::string image_error, cloud_msg;
    // the update
    bool updating = false;
    OtaStep step = OtaStep::Connect;
    size_t done = 0, total = 0;
    double rate = 0;  // bytes per second
    bool cancellable = false;
    bool cancelling = false;
    std::vector<std::string> log;
    std::string result;  // after an operation: what happened
    bool result_ok = false;
};

class OtaWorker {
public:
    explicit OtaWorker(Controller& ctl);
    ~OtaWorker();
    OtaWorker(const OtaWorker&) = delete;
    OtaWorker& operator=(const OtaWorker&) = delete;

    // Simulated boards and nRF Cloud (the window's Simulator link choice).
    void set_simulated(bool on);
    std::shared_ptr<SimSmpWorld> sim_world();

    // Each starts one operation on the worker thread; false while one runs.
    bool scan(double seconds = 5.0);
    bool read(const std::string& target);
    bool check_cloud(const std::string& target);
    bool update(const std::string& target, OtaMode mode);
    bool confirm(const std::string& target);
    void cancel();

    // On the caller's thread (quick).
    void load_file(const std::string& path);
    void clear_image();

    OtaView view() const;
    bool wait_idle(double timeout);  // tests
    // Is this target the hub the main window is connected to over Bluetooth?
    bool is_hub_link(const std::string& target) const;

private:
    bool start(const std::string& op, std::function<void()> job);
    std::unique_ptr<SmpTransport> transport();
    HttpFn http();
    void log(const std::string& line);
    void finish(bool ok, const std::string& text);
    // Run fn with the hub link released if `target` is the hub.
    void with_board(const std::string& target, const std::function<void()>& fn);

    Controller& ctl_;
    mutable std::mutex mu_;
    OtaView v_;
    std::shared_ptr<SimSmpWorld> world_;
    std::atomic<bool> cancel_{false};
    std::thread th_;
};

}  // namespace ist::gui
