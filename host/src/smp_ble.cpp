// SMP over Bluetooth LE through WinRT (Windows 10 or later). Other
// platforms have none.
#include "smp.hpp"

#if defined(_WIN32) && defined(IST_HAVE_WINRT)

#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <format>
#include <map>
#include <mutex>

#include "link.hpp"
#include "util.hpp"

namespace ist {

namespace {

using namespace winrt;
using namespace winrt::Windows::Devices::Bluetooth;
using namespace winrt::Windows::Devices::Bluetooth::Advertisement;
using namespace winrt::Windows::Devices::Bluetooth::GenericAttributeProfile;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage::Streams;

guid to_guid(const char* s) { return guid(std::string_view(s)); }

std::string format_address(uint64_t a) {
    return std::format("{:02X}:{:02X}:{:02X}:{:02X}:{:02X}:{:02X}", (a >> 40) & 0xFF, (a >> 32) & 0xFF,
                       (a >> 24) & 0xFF, (a >> 16) & 0xFF, (a >> 8) & 0xFF, a & 0xFF);
}

std::string hr_text(const hresult_error& e) {
    return std::format("{} (0x{:08x})", to_string(e.message()), static_cast<uint32_t>(e.code().value));
}

void init_mta() {
    try {
        init_apartment(apartment_type::multi_threaded);
    } catch (const hresult_error&) {
        // Already initialised on this thread: fine.
    }
}

// What a scan heard, per address (an advertisement and its scan response
// arrive separately: one has the service UUID, the other the name).
struct Heard {
    std::string name;
    bool smp = false;
    int rssi = -127;
    uint64_t raw = 0;
};

class WinRtSmp : public SmpTransport {
public:
    ~WinRtSmp() override { disconnect(); }

    std::vector<BleDevice> scan(double seconds, const std::atomic<bool>* cancel) override {
        init_mta();
        auto heard = listen(seconds, cancel, {});
        std::vector<BleDevice> out;
        for (auto& [addr, h] : heard)
            if (h.smp) out.push_back({h.name.empty() ? std::string("(no name)") : h.name, addr, h.rssi});
        std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.rssi > b.rssi; });
        return out;
    }

    void connect(const std::string& target, double timeout, std::function<void(std::string_view)> on_data,
                 std::function<void()> on_lost) override {
        init_mta();
        disconnect();
        try {
            connect_impl(target, timeout, std::move(on_data), std::move(on_lost));
        } catch (const hresult_error& e) {
            disconnect();
            throw std::runtime_error(hr_text(e));
        } catch (...) {
            disconnect();
            throw;
        }
    }

    void disconnect() override {
        try {
            if (chr_ && value_token_) chr_.ValueChanged(value_token_);
            if (dev_ && status_token_) dev_.ConnectionStatusChanged(status_token_);
        } catch (...) {
        }
        value_token_ = {};
        status_token_ = {};
        chr_ = nullptr;
        try {
            if (svc_) svc_.Close();
            if (session_) session_.Close();
            if (dev_) dev_.Close();
        } catch (...) {
        }
        svc_ = nullptr;
        session_ = nullptr;
        dev_ = nullptr;
    }

    std::string name() const override { return name_; }
    std::string address() const override { return address_; }
    int mtu() const override {
        try {
            if (session_) return std::max(23, static_cast<int>(session_.MaxPduSize()));
        } catch (...) {
        }
        return 23;
    }

    void write(const std::string& data) override {
        if (!chr_) throw std::runtime_error("not connected");
        try {
            DataWriter w;
            w.WriteBytes(array_view<const uint8_t>(reinterpret_cast<const uint8_t*>(data.data()),
                                                   static_cast<uint32_t>(data.size())));
            auto op = chr_.WriteValueWithResultAsync(w.DetachBuffer(), GattWriteOption::WriteWithoutResponse);
            if (op.wait_for(std::chrono::seconds(5)) != AsyncStatus::Completed) throw std::runtime_error("timed out");
            auto r = op.GetResults();
            if (r.Status() != GattCommunicationStatus::Success)
                throw std::runtime_error(std::format("GATT status {}", static_cast<int>(r.Status())));
        } catch (const hresult_error& e) {
            throw std::runtime_error(hr_text(e));
        }
    }

private:
    // Listen to advertisements; stop early once `want` (name or address) is heard.
    std::map<std::string, Heard> listen(double seconds, const std::atomic<bool>* cancel, const std::string& want) {
        struct Shared {
            std::mutex mu;
            std::condition_variable cv;
            std::map<std::string, Heard> heard;
            bool found = false;
        };
        auto sh = std::make_shared<Shared>();
        guid smp = to_guid(SMP_SERVICE);
        BluetoothLEAdvertisementWatcher watcher;
        watcher.ScanningMode(BluetoothLEScanningMode::Active);
        auto token = watcher.Received([sh, smp, want](auto const&, BluetoothLEAdvertisementReceivedEventArgs const& a) {
            std::string addr = format_address(a.BluetoothAddress());
            std::lock_guard lk(sh->mu);
            auto& h = sh->heard[addr];
            h.raw = a.BluetoothAddress();
            h.rssi = std::max(h.rssi, static_cast<int>(a.RawSignalStrengthInDBm()));
            std::string n = to_string(a.Advertisement().LocalName());
            if (!n.empty()) h.name = n;
            for (auto const& u : a.Advertisement().ServiceUuids())
                if (u == smp) h.smp = true;
            if (!want.empty() && ble_match(want, "", h.name, addr)) {
                sh->found = true;
                sh->cv.notify_all();
            }
        });
        watcher.Start();
        double end = now() + seconds;
        {
            std::unique_lock lk(sh->mu);
            while (!sh->found && now() < end && !(cancel && *cancel))
                sh->cv.wait_for(lk, std::chrono::milliseconds(100));
        }
        watcher.Stop();
        watcher.Received(token);
        std::lock_guard lk(sh->mu);
        return sh->heard;
    }

    void connect_impl(const std::string& target, double timeout, std::function<void(std::string_view)> on_data,
                      std::function<void()> on_lost) {
        auto heard = listen(timeout, nullptr, target);
        std::optional<uint64_t> raw;
        for (auto& [addr, h] : heard)
            if (ble_match(target, "", h.name, addr)) {
                raw = h.raw;
                name_ = h.name;
                break;
            }
        if (!raw)
            throw std::runtime_error("not found. Is it powered and in range, and is no phone or other program "
                                     "connected to it? (It stops advertising while connected.)");
        dev_ = BluetoothLEDevice::FromBluetoothAddressAsync(*raw).get();
        if (!dev_) throw std::runtime_error("the device went away before it could be connected");
        status_token_ = dev_.ConnectionStatusChanged([on_lost](BluetoothLEDevice const& d, auto const&) {
            if (d.ConnectionStatus() == BluetoothConnectionStatus::Disconnected && on_lost) on_lost();
        });
        session_ = GattSession::FromDeviceIdAsync(dev_.BluetoothDeviceId()).get();
        if (session_) session_.MaintainConnection(true);
        auto sr = dev_.GetGattServicesForUuidAsync(to_guid(SMP_SERVICE), BluetoothCacheMode::Uncached).get();
        if (sr.Status() != GattCommunicationStatus::Success || sr.Services().Size() == 0)
            throw std::runtime_error(std::format("no SMP (firmware update) service on the device (GATT status {})",
                                                 static_cast<int>(sr.Status())));
        svc_ = sr.Services().GetAt(0);
        auto cr = svc_.GetCharacteristicsForUuidAsync(to_guid(SMP_CHAR), BluetoothCacheMode::Uncached).get();
        if (cr.Status() != GattCommunicationStatus::Success || cr.Characteristics().Size() == 0)
            throw std::runtime_error("the SMP service lacks its characteristic");
        chr_ = cr.Characteristics().GetAt(0);
        value_token_ = chr_.ValueChanged([on_data](GattCharacteristic const&, GattValueChangedEventArgs const& a) {
            auto buf = a.CharacteristicValue();
            std::string s(buf.Length(), '\0');
            if (!s.empty()) {
                auto rd = DataReader::FromBuffer(buf);
                rd.ReadBytes(array_view<uint8_t>(reinterpret_cast<uint8_t*>(s.data()), static_cast<uint32_t>(s.size())));
            }
            on_data(s);
        });
        auto st = chr_.WriteClientCharacteristicConfigurationDescriptorAsync(
                          GattClientCharacteristicConfigurationDescriptorValue::Notify)
                      .get();
        if (st != GattCommunicationStatus::Success)
            throw std::runtime_error(std::format("could not turn on notifications (GATT status {})", static_cast<int>(st)));
        address_ = format_address(*raw);
        if (name_.empty()) name_ = to_string(dev_.Name());
    }

    BluetoothLEDevice dev_{nullptr};
    GattSession session_{nullptr};
    GattDeviceService svc_{nullptr};
    GattCharacteristic chr_{nullptr};
    event_token value_token_{}, status_token_{};
    std::string name_, address_;
};

}  // namespace

std::unique_ptr<SmpTransport> make_platform_smp() { return std::make_unique<WinRtSmp>(); }

}  // namespace ist

#else

namespace ist {
std::unique_ptr<SmpTransport> make_platform_smp() { return nullptr; }
}  // namespace ist

#endif
