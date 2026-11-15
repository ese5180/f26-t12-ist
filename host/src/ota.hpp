// Firmware updates over Bluetooth, as nRF Connect Device Manager does them:
// upload the image to the board's secondary slot over SMP, mark it, reset,
// and (Test and Confirm) confirm it once it runs. The image comes from a
// file or, like the app's nRF Cloud update, from the latest release nRF
// Cloud (Memfault) offers the board.
#pragma once

#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "mcuboot.hpp"
#include "smp.hpp"
#include "upload.hpp"

namespace ist {

enum class OtaMode {
    TestAndConfirm,  // run it once, confirm it after it started (MCUboot can still revert)
    ConfirmOnly,     // keep it at once (no revert)
    TestOnly,        // run it once; reverts at the next reset unless confirmed later
};
const char* mode_name(OtaMode m);
std::optional<OtaMode> parse_mode(const std::string& s);  // test-confirm, confirm, test

struct DeviceReport {
    std::string name, address;
    int mtu = 0;
    std::vector<SlotInfo> slots;
    std::optional<MemfaultDeviceInfo> memfault;
    const SlotInfo* running() const;   // the active slot
    const SlotInfo* secondary() const;
};

// Connect, read what the board runs, disconnect.
DeviceReport read_device(SmpTransport& t, const std::string& target, double timeout = 15.0);
// On a connected client.
DeviceReport read_device(SmpClient& c);

enum class OtaStep { Connect, Check, Upload, Mark, Reset, Restart, Verify, Confirm, Done };
const char* step_name(OtaStep s);

struct OtaHooks {
    std::function<void(OtaStep)> step;
    std::function<void(size_t done, size_t total)> progress;
    std::function<void(const std::string&)> log;
    const std::atomic<bool>* cancel = nullptr;
    double restart_timeout = 120.0;  // swap and restart (seconds)
    double restart_poll = 2.0;       // between reconnection attempts
};

// The whole update. Throws Abort (with what to do) on failure, OtaCancelled
// when cancelled. Returns what the board runs afterwards.
DeviceReport run_update(SmpTransport& t, const std::string& target, const FirmwareImage& img, OtaMode mode,
                        OtaHooks hooks = {});

// Confirm the running image (after a Test only update).
DeviceReport confirm_running(SmpTransport& t, const std::string& target);

// nRF Cloud: the newest release for this board, as the app asks for it.
struct ReleaseCheck {
    bool available = false;
    std::string url;      // where to download it
    std::string message;  // what the answer means
};
ReleaseCheck check_release(const HttpFn& http, const MemfaultDeviceInfo& info, const std::string& project_key);
FirmwareImage download_release(const HttpFn& http, const std::string& url);

// Connect, read the Memfault identity and project key, check nRF Cloud and
// download the release if there is one.
struct CloudOffer {
    DeviceReport device;
    ReleaseCheck check;
    std::optional<FirmwareImage> image;
};
CloudOffer cloud_offer(SmpTransport& t, const std::string& target, const HttpFn& http);

std::string short_hash(const std::string& raw);  // first 8 hex digits
std::string slot_flags(const SlotInfo& s);       // "active, confirmed"

}  // namespace ist
