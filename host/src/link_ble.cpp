// Bluetooth LE transport: WinRT (Windows 10 or later). Other platforms have
// none, and BleLink says so.
#include "link.hpp"

#if defined(_WIN32) && defined(IST_HAVE_WINRT)

#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>

#include <chrono>
#include <condition_variable>
#include <format>
#include <mutex>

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

class WinRtBle : public BleTransport {
public:
    void connect(const std::string& target, double timeout, std::function<void(std::string_view)> on_data,
                 std::function<void()> on_lost) override {
        try {
            init_apartment(apartment_type::multi_threaded);
        } catch (const hresult_error&) {
            // Already initialised on this thread: fine.
        }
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

    std::string address() const override { return address_; }
    int mtu() const override { return mtu_; }

    void write(const std::string& data) override {
        try {
            DataWriter w;
            w.WriteBytes(array_view<const uint8_t>(reinterpret_cast<const uint8_t*>(data.data()),
                                                   static_cast<uint32_t>(data.size())));
            auto op = rx_.WriteValueWithResultAsync(w.DetachBuffer(), GattWriteOption::WriteWithoutResponse);
            if (op.wait_for(std::chrono::seconds(5)) != AsyncStatus::Completed)
                throw std::runtime_error("timed out");
            auto r = op.GetResults();
            if (r.Status() != GattCommunicationStatus::Success)
                throw std::runtime_error(std::format("GATT status {}", static_cast<int>(r.Status())));
        } catch (const hresult_error& e) {
            throw std::runtime_error(hr_text(e));
        }
    }

    std::optional<MdsInfo> mds() override { return mds_info_; }

    void mds_stream(bool on, ChunkFn on_chunk) override {
        if (!export_) throw std::runtime_error("the device has no Memfault diagnostic service");
        try {
            if (on) {
                if (!export_token_)
                    export_token_ = export_.ValueChanged(
                        [on_chunk](GattCharacteristic const&, GattValueChangedEventArgs const& a) {
                            on_chunk(read_buffer(a.CharacteristicValue()));
                        });
                check(export_
                          .WriteClientCharacteristicConfigurationDescriptorAsync(
                              GattClientCharacteristicConfigurationDescriptorValue::Notify)
                          .get(),
                      "could not subscribe to the diagnostics");
                write_mode(1);
            } else {
                try {
                    write_mode(0);
                    export_.WriteClientCharacteristicConfigurationDescriptorAsync(
                               GattClientCharacteristicConfigurationDescriptorValue::None)
                        .get();
                } catch (...) {
                    // The link may be gone; the hub stops the export when it is.
                }
                if (export_token_) export_.ValueChanged(export_token_);
                export_token_ = {};
            }
        } catch (const hresult_error& e) {
            throw std::runtime_error(hr_text(e));
        }
    }

    void disconnect() override {
        try {
            if (export_ && export_token_) export_.ValueChanged(export_token_);
        } catch (...) {
        }
        export_token_ = {};
        export_ = nullptr;
        if (mds_svc_) {
            try {
                mds_svc_.Close();
            } catch (...) {
            }
            mds_svc_ = nullptr;
        }
        try {
            if (tx_ && value_token_) tx_.ValueChanged(value_token_);
            if (dev_ && status_token_) dev_.ConnectionStatusChanged(status_token_);
        } catch (...) {
        }
        value_token_ = {};
        status_token_ = {};
        tx_ = nullptr;
        rx_ = nullptr;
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

    ~WinRtBle() override { disconnect(); }

private:
    static std::string read_buffer(IBuffer const& buf) {
        std::string s(buf.Length(), '\0');
        if (!s.empty()) {
            auto rd = DataReader::FromBuffer(buf);
            rd.ReadBytes(array_view<uint8_t>(reinterpret_cast<uint8_t*>(s.data()), static_cast<uint32_t>(s.size())));
        }
        return s;
    }

    static void check(GattCommunicationStatus st, const char* what) {
        if (st != GattCommunicationStatus::Success)
            throw std::runtime_error(std::format("{} (GATT status {})", what, static_cast<int>(st)));
    }

    void write_mode(uint8_t mode) {
        DataWriter w;
        w.WriteByte(mode);
        auto r = export_.WriteValueWithResultAsync(w.DetachBuffer(), GattWriteOption::WriteWithResponse).get();
        if (r.Status() != GattCommunicationStatus::Success)
            throw std::runtime_error(std::format("the diagnostics export refused mode {} (GATT status {}, ATT error {})",
                                                 mode, static_cast<int>(r.Status()),
                                                 r.ProtocolError() ? static_cast<int>(r.ProtocolError().Value()) : 0));
    }

    // The Memfault diagnostic service, if present: read where its data goes.
    // Not having it is not an error (a build without the fleet layer).
    void find_mds() {
        auto sr = dev_.GetGattServicesForUuidAsync(to_guid(MDS_SERVICE), BluetoothCacheMode::Uncached).get();
        if (sr.Status() != GattCommunicationStatus::Success || sr.Services().Size() == 0) return;
        mds_svc_ = sr.Services().GetAt(0);
        auto cr = mds_svc_.GetCharacteristicsAsync(BluetoothCacheMode::Uncached).get();
        if (cr.Status() != GattCommunicationStatus::Success) return;
        MdsInfo info;
        for (auto const& c : cr.Characteristics()) {
            std::string* field = nullptr;
            if (c.Uuid() == to_guid(MDS_DEVICE_ID)) field = &info.device_id;
            if (c.Uuid() == to_guid(MDS_DATA_URI)) field = &info.uri;
            if (c.Uuid() == to_guid(MDS_AUTH)) field = &info.auth;
            if (c.Uuid() == to_guid(MDS_EXPORT)) export_ = c;
            if (field) {
                auto r = c.ReadValueAsync(BluetoothCacheMode::Uncached).get();
                if (r.Status() == GattCommunicationStatus::Success) *field = read_buffer(r.Value());
            }
        }
        if (export_ && !info.uri.empty() && !info.auth.empty()) mds_info_ = info;
    }

    void connect_impl(const std::string& target, double timeout, std::function<void(std::string_view)> on_data,
                      std::function<void()> on_lost) {
        // ---- scan for the advertisement (active, for the scan response's name)
        struct Found {
            std::mutex mu;
            std::condition_variable cv;
            std::optional<uint64_t> addr;
        };
        auto found = std::make_shared<Found>();
        std::string want = lower(target);
        BluetoothLEAdvertisementWatcher watcher;
        watcher.ScanningMode(BluetoothLEScanningMode::Active);
        auto token = watcher.Received([found, want](auto const&, BluetoothLEAdvertisementReceivedEventArgs const& a) {
            std::string name = to_string(a.Advertisement().LocalName());
            std::string addr = format_address(a.BluetoothAddress());
            if (ble_match(want, "", name, addr)) {
                std::lock_guard lk(found->mu);
                if (!found->addr) found->addr = a.BluetoothAddress();
                found->cv.notify_all();
            }
        });
        watcher.Start();
        {
            std::unique_lock lk(found->mu);
            found->cv.wait_for(lk, std::chrono::duration<double>(timeout), [&] { return found->addr.has_value(); });
        }
        watcher.Stop();
        watcher.Received(token);
        std::optional<uint64_t> addr;
        {
            std::lock_guard lk(found->mu);
            addr = found->addr;
        }
        if (!addr)
            throw std::runtime_error(
                "not found. Is the hub powered and in range, and is no phone or other program connected "
                "to it? (It stops advertising while connected.)");

        // ---- connect and find the Nordic UART service
        dev_ = BluetoothLEDevice::FromBluetoothAddressAsync(*addr).get();
        if (!dev_) throw std::runtime_error("the device went away before it could be connected");
        status_token_ = dev_.ConnectionStatusChanged([on_lost](BluetoothLEDevice const& d, auto const&) {
            if (d.ConnectionStatus() == BluetoothConnectionStatus::Disconnected) on_lost();
        });
        session_ = GattSession::FromDeviceIdAsync(dev_.BluetoothDeviceId()).get();
        if (session_) session_.MaintainConnection(true);
        auto sr = dev_.GetGattServicesForUuidAsync(to_guid(NUS_SERVICE), BluetoothCacheMode::Uncached).get();
        if (sr.Status() != GattCommunicationStatus::Success || sr.Services().Size() == 0)
            throw std::runtime_error(std::format(
                "no Nordic UART service on the device (GATT status {}): is it an ist hub with "
                "dwm1001_twr 1.4.0 or later?",
                static_cast<int>(sr.Status())));
        svc_ = sr.Services().GetAt(0);
        auto cr = svc_.GetCharacteristicsAsync(BluetoothCacheMode::Uncached).get();
        if (cr.Status() != GattCommunicationStatus::Success)
            throw std::runtime_error(std::format("could not read the UART characteristics (GATT status {})",
                                                 static_cast<int>(cr.Status())));
        for (auto const& c : cr.Characteristics()) {
            if (c.Uuid() == to_guid(NUS_RX)) rx_ = c;
            if (c.Uuid() == to_guid(NUS_TX)) tx_ = c;
        }
        if (!rx_ || !tx_) throw std::runtime_error("the UART service lacks its RX or TX characteristic");
        value_token_ = tx_.ValueChanged([on_data](GattCharacteristic const&, GattValueChangedEventArgs const& a) {
            on_data(read_buffer(a.CharacteristicValue()));
        });
        auto st = tx_.WriteClientCharacteristicConfigurationDescriptorAsync(
                         GattClientCharacteristicConfigurationDescriptorValue::Notify)
                      .get();
        if (st != GattCommunicationStatus::Success)
            throw std::runtime_error(std::format("could not turn on notifications (GATT status {})", static_cast<int>(st)));
        address_ = format_address(*addr);
        mtu_ = session_ ? static_cast<int>(session_.MaxPduSize()) : 23;
        if (mtu_ <= 0) mtu_ = 23;
        try {
            find_mds();
        } catch (const hresult_error&) {
            mds_info_.reset();  // diagnostics are optional
        }
    }

    BluetoothLEDevice dev_{nullptr};
    GattSession session_{nullptr};
    GattDeviceService svc_{nullptr};
    GattCharacteristic rx_{nullptr}, tx_{nullptr};
    event_token value_token_{}, status_token_{};
    GattDeviceService mds_svc_{nullptr};
    GattCharacteristic export_{nullptr};
    event_token export_token_{};
    std::optional<MdsInfo> mds_info_;
    std::string address_;
    int mtu_ = 23;
};

}  // namespace

std::unique_ptr<BleTransport> make_platform_ble() { return std::make_unique<WinRtBle>(); }

}  // namespace ist

#else

namespace ist {
std::unique_ptr<BleTransport> make_platform_ble() { return nullptr; }
}  // namespace ist

#endif
