// Simulated boards for firmware updates: each answers SMP like MCUmgr on a
// fleet image (image state, upload, test/confirm, reset, the Memfault
// group) and boots like MCUboot with swap-using-move: a test image runs once
// and is reverted unless confirmed. Also a simulated nRF Cloud that offers
// one release per software type. For the tests and the GUI's simulator.
#pragma once

#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "mcuboot.hpp"
#include "smp.hpp"
#include "upload.hpp"

namespace ist {

struct SimSmpBoard {
    std::string name, address, serial;
    std::string hardware = "dwm1001c-rev1";
    std::string software_type;
    int rssi = -60;
    bool memfault = true;
    // Slot 0 runs; slot 1 receives uploads.
    FirmwareImage slot0;
    std::optional<FirmwareImage> slot1;
    bool slot0_confirmed = true;
    bool slot1_pending = false, slot1_permanent = false;
    bool rejects_new_image = false;  // MCUboot refuses it (e.g. another signing key)
    bool new_image_fails = false;    // the new image does not start: MCUboot reverts at the next boot
    // runtime
    bool connected = false;
    double down_until = 0;  // restarting until then
    int resets = 0;
    std::string upload;      // the upload in progress
    size_t upload_len = 0;
};

class SimSmpWorld : public std::enable_shared_from_this<SimSmpWorld> {
public:
    // ist-hub, ist-anchor and ist-tag on version `v`, and nRF Cloud releases
    // of `release` for each.
    static std::shared_ptr<SimSmpWorld> fleet(const ImageVersion& v = {1, 3, 0, 0},
                                              const ImageVersion& release = {1, 4, 0, 0}, size_t image_size = 4096);

    std::mutex mu;
    std::vector<SimSmpBoard> boards;
    std::map<std::string, FirmwareImage> releases;  // software type -> image
    std::string project_key = "simulated-project-key";  // what the boards report
    std::string cloud_key;                              // what nRF Cloud accepts (empty: the same)
    double reboot_s = 0.2;          // time to swap and restart
    double seconds_per_kb = 0.0;    // upload pace (0: as fast as possible)
    int mtu = 247;
    int buf_size = 2475;

    SimSmpBoard* find(const std::string& target);  // by name or address (lock held)
    std::unique_ptr<SmpTransport> transport();
    HttpFn http();  // the simulated nRF Cloud (Memfault device API and downloads)

    // What the board answers to one SMP request (lock held).
    std::string handle(SimSmpBoard& b, const std::string& packet, bool& reset_after);
    void boot(SimSmpBoard& b);  // MCUboot at reset (lock held)
};

}  // namespace ist
