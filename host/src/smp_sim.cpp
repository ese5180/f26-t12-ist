#include "smp_sim.hpp"

#include <algorithm>
#include <format>

#include "link.hpp"
#include "util.hpp"

namespace ist {

namespace {

Cbor slot_cbor(int slot, const FirmwareImage& img, bool active, bool confirmed, bool pending, bool permanent) {
    return Cbor::map({{"image", 0},
                      {"slot", slot},
                      {"version", img.version.str()},
                      {"hash", Cbor::bytes(img.hash)},
                      {"bootable", true},
                      {"pending", pending},
                      {"confirmed", confirmed},
                      {"active", active},
                      {"permanent", permanent}});
}

Cbor state(const SimSmpBoard& b) {
    Cbor::Array a{slot_cbor(0, b.slot0, true, b.slot0_confirmed, false, false)};
    if (b.slot1) a.push_back(slot_cbor(1, *b.slot1, false, false, b.slot1_pending, b.slot1_permanent));
    return Cbor::map({{"images", Cbor(std::move(a))}, {"splitStatus", 0}});
}

Cbor img_err(int rc) { return Cbor::map({{"err", Cbor::map({{"group", GROUP_IMAGE}, {"rc", rc}})}}); }

class SimTransport : public SmpTransport {
public:
    explicit SimTransport(std::shared_ptr<SimSmpWorld> w) : w_(std::move(w)) {}
    ~SimTransport() override { disconnect(); }

    std::vector<BleDevice> scan(double seconds, const std::atomic<bool>* cancel) override {
        double end = now() + std::min(seconds, 0.3);
        while (now() < end && !(cancel && *cancel)) sleep_s(0.02);
        std::vector<BleDevice> out;
        std::lock_guard lk(w_->mu);
        for (auto& b : w_->boards)
            if (!b.connected && now() >= b.down_until) out.push_back({b.name, b.address, b.rssi});
        std::sort(out.begin(), out.end(), [](auto& x, auto& y) { return x.rssi > y.rssi; });
        return out;
    }

    void connect(const std::string& target, double timeout, std::function<void(std::string_view)> on_data,
                 std::function<void()> on_lost) override {
        double end = now() + timeout;
        while (true) {
            {
                std::lock_guard lk(w_->mu);
                auto* b = w_->find(target);
                if (b && !b->connected && now() >= b->down_until) {
                    b->connected = true;
                    addr_ = b->address;
                    name_ = b->name;
                    on_data_ = std::move(on_data);
                    on_lost_ = std::move(on_lost);
                    return;
                }
            }
            if (now() >= end)
                throw std::runtime_error(std::format("{} not found (off, out of range, restarting, or connected to "
                                                     "another device)",
                                                     target));
            sleep_s(0.05);
        }
    }

    void disconnect() override {
        std::lock_guard lk(w_->mu);
        if (auto* b = addr_.empty() ? nullptr : w_->find(addr_)) b->connected = false;
        addr_.clear();
        rx_.clear();
    }

    std::string name() const override { return name_; }
    std::string address() const override { return addr_; }
    int mtu() const override { return w_->mtu; }

    void write(const std::string& data) override {
        if (static_cast<int>(data.size()) > w_->mtu - 3) throw std::runtime_error("write longer than the MTU");
        std::string rsp;
        bool reset = false;
        {
            std::lock_guard lk(w_->mu);
            auto* b = addr_.empty() ? nullptr : w_->find(addr_);
            if (!b || !b->connected) throw std::runtime_error("not connected");
            rx_ += data;
            if (rx_.size() < 8) return;
            size_t len = (static_cast<uint8_t>(rx_[2]) << 8) | static_cast<uint8_t>(rx_[3]);
            if (rx_.size() < 8 + len) return;
            if (static_cast<int>(8 + len) > w_->buf_size) {
                rx_.clear();
                return;  // dropped, as an overflowing reassembly buffer is
            }
            std::string pkt = rx_.substr(0, 8 + len);
            rx_.erase(0, 8 + len);
            rsp = w_->handle(*b, pkt, reset);
            if (w_->seconds_per_kb > 0) {
                double pace = w_->seconds_per_kb * static_cast<double>(len) / 1024.0;
                w_->mu.unlock();
                sleep_s(pace);
                w_->mu.lock();
            }
        }
        size_t piece = static_cast<size_t>(w_->mtu - 3);
        for (size_t at = 0; at < rsp.size(); at += piece) on_data_(std::string_view(rsp).substr(at, piece));
        if (reset) {
            {
                std::lock_guard lk(w_->mu);
                if (auto* b = w_->find(addr_)) {
                    b->connected = false;
                    w_->boot(*b);
                }
                addr_.clear();
            }
            if (on_lost_) on_lost_();
        }
    }

private:
    std::shared_ptr<SimSmpWorld> w_;
    std::string addr_, name_, rx_;
    std::function<void(std::string_view)> on_data_;
    std::function<void()> on_lost_;
};

}  // namespace

std::shared_ptr<SimSmpWorld> SimSmpWorld::fleet(const ImageVersion& v, const ImageVersion& release, size_t image_size) {
    auto w = std::make_shared<SimSmpWorld>();
    const char* roles[] = {"hub", "anchor", "tag"};
    uint32_t seed = 1;
    for (int i = 0; i < 3; ++i) {
        SimSmpBoard b;
        b.name = std::format("ist-{}", roles[i]);
        b.address = std::format("5A:1D:00:00:00:{:02X}", i + 1);
        b.serial = std::format("{:016x}", 0xc386bbc4cd613e30ull + static_cast<unsigned>(i) * 0x1111);
        b.software_type = b.name;
        b.rssi = -50 - 8 * i;
        b.slot0 = parse_image(build_image(v, image_size, seed++), "factory");
        w->boards.push_back(b);
        w->releases[b.software_type] =
            parse_image(build_image(release, image_size + 512, seed++), std::format("nRF Cloud {}", b.software_type));
    }
    return w;
}

SimSmpBoard* SimSmpWorld::find(const std::string& target) {
    for (auto& b : boards)
        if (ble_match(target, b.name, b.name, b.address)) return &b;
    return nullptr;
}

std::unique_ptr<SmpTransport> SimSmpWorld::transport() { return std::make_unique<SimTransport>(shared_from_this()); }

void SimSmpWorld::boot(SimSmpBoard& b) {
    ++b.resets;
    b.down_until = now() + reboot_s;
    b.upload.clear();
    b.upload_len = 0;
    if (b.slot1 && b.slot1_pending) {
        b.slot1_pending = false;
        if (b.rejects_new_image) return;  // MCUboot: bad signature, keeps slot 0
        std::swap(b.slot0, *b.slot1);
        b.slot0_confirmed = b.slot1_permanent;
        b.slot1_permanent = false;
        return;
    }
    if (!b.slot0_confirmed && b.slot1) {  // a test image not confirmed: revert
        std::swap(b.slot0, *b.slot1);
        b.slot0_confirmed = true;
    }
}

std::string SimSmpWorld::handle(SimSmpBoard& b, const std::string& pkt, bool& reset_after) {
    int op = static_cast<uint8_t>(pkt[0]) & 7;
    int group = (static_cast<uint8_t>(pkt[4]) << 8) | static_cast<uint8_t>(pkt[5]);
    int id = static_cast<uint8_t>(pkt[7]);
    Cbor req;
    Cbor rsp;
    try {
        req = Cbor::decode(pkt.substr(8));
    } catch (const CborError&) {
        rsp = Cbor::map({{"rc", 3}});
    }
    bool write = op == SMP_WRITE;
    if (!rsp.is_null()) {
        // malformed
    } else if (group == GROUP_IMAGE && id == IMAGE_STATE && !write) {
        rsp = state(b);
    } else if (group == GROUP_IMAGE && id == IMAGE_STATE) {
        bool confirm = req.bool_or("confirm", false);
        auto h = req.get("hash");
        std::string hash = h && h->is_bytes() ? h->as_bytes() : "";
        if ((hash.empty() && confirm) || hash == b.slot0.hash) {
            if (!confirm) rsp = img_err(33);  // setting the running image to test
            else b.slot0_confirmed = true;
        } else if (b.slot1 && hash == b.slot1->hash) {
            b.slot1_pending = true;
            b.slot1_permanent = confirm;
        } else {
            rsp = img_err(8);
        }
        if (rsp.is_null()) rsp = state(b);
    } else if (group == GROUP_IMAGE && id == IMAGE_ERASE && write) {
        b.slot1.reset();
        b.slot1_pending = b.slot1_permanent = false;
        rsp = Cbor::map();
    } else if (group == GROUP_IMAGE && id == IMAGE_UPLOAD && write) {
        long long off = req.int_or("off", -1);
        auto data = req.get("data");
        if (off < 0 || !data || !data->is_bytes()) {
            rsp = Cbor::map({{"rc", 3}});
        } else if (off == 0) {
            long long len = req.int_or("len", -1);
            if (len <= 0) {
                rsp = Cbor::map({{"rc", 3}});
            } else if (b.slot1_pending) {
                rsp = img_err(28);
            } else if (!b.slot0_confirmed) {
                rsp = img_err(32);  // would erase the image a test reverts to
            } else {
                b.slot1.reset();
                b.upload = data->as_bytes();
                b.upload_len = static_cast<size_t>(len);
            }
        } else if (static_cast<size_t>(off) == b.upload.size() && b.upload_len) {
            b.upload += data->as_bytes();
        }
        if (rsp.is_null()) {
            if (b.upload_len && b.upload.size() >= b.upload_len) {
                try {
                    b.slot1 = parse_image(b.upload.substr(0, b.upload_len), "upload");
                } catch (const ImageError&) {
                    rsp = img_err(22);
                }
                size_t done = b.upload.size();
                b.upload.clear();
                b.upload_len = 0;
                if (rsp.is_null()) rsp = Cbor::map({{"off", static_cast<long long>(done)}, {"match", true}});
            } else {
                rsp = Cbor::map({{"off", static_cast<long long>(b.upload.size())}});
            }
        }
    } else if (group == GROUP_OS && id == OS_RESET && write) {
        rsp = Cbor::map();
        reset_after = true;
        // A test image that does not start: MCUboot reverts at once.
        if (b.new_image_fails && b.slot1_pending && !b.slot1_permanent) b.rejects_new_image = true;
    } else if (group == GROUP_OS && id == OS_PARAMS && !write) {
        rsp = Cbor::map({{"buf_size", buf_size}, {"buf_count", 4}});
    } else if (group == GROUP_MEMFAULT && b.memfault && id == MEMFAULT_DEVICE_INFO && !write) {
        rsp = Cbor::map({{"device_serial", b.serial},
                         {"hardware_version", b.hardware},
                         {"software_type", b.software_type},
                         {"current_version", b.slot0.version.str()}});
    } else if (group == GROUP_MEMFAULT && b.memfault && id == MEMFAULT_PROJECT_KEY && !write) {
        rsp = Cbor::map({{"project_key", project_key}});
    } else {
        rsp = Cbor::map({{"rc", 8}});
    }
    std::string body = rsp.encode();
    std::string out;
    out.push_back(static_cast<char>((pkt[0] & 0x18) | (op + 1)));
    out.push_back(0);
    out.push_back(static_cast<char>(body.size() >> 8));
    out.push_back(static_cast<char>(body.size()));
    out.push_back(pkt[4]);
    out.push_back(pkt[5]);
    out.push_back(pkt[6]);
    out.push_back(pkt[7]);
    return out + body;
}

HttpFn SimSmpWorld::http() {
    std::weak_ptr<SimSmpWorld> weak = shared_from_this();
    return [weak](const HttpRequest& req) {
        HttpResponse r;
        auto w = weak.lock();
        if (!w) {
            r.error = "offline";
            return r;
        }
        std::lock_guard lk(w->mu);
        const std::string api = "https://device.memfault.com/api/v0/releases/latest/url?";
        const std::string dl = "https://sim.invalid/releases/";
        if (starts_with(req.url, api)) {
            bool key_ok = false;
            for (auto& [k, v] : req.headers)
                if (lower(k) == "memfault-project-key" && v == (w->cloud_key.empty() ? w->project_key : w->cloud_key))
                    key_ok = true;
            if (!key_ok) {
                r.status = 401;
                r.body = "{\"error\":\"invalid project key\"}";
                return r;
            }
            std::map<std::string, std::string> q;
            for (auto& kv : split(req.url.substr(api.size()), '&')) {
                auto eq = kv.find('=');
                if (eq != std::string::npos) q[kv.substr(0, eq)] = kv.substr(eq + 1);
            }
            auto it = w->releases.find(q["software_type"]);
            auto cur = parse_version(q["current_version"]);
            if (it == w->releases.end() || (cur && !(*cur < it->second.version))) {
                r.status = 204;
                return r;
            }
            r.status = 200;
            r.body = dl + it->first + ".bin";
            return r;
        }
        if (starts_with(req.url, dl)) {
            std::string type = req.url.substr(dl.size());
            if (type.size() > 4) type = type.substr(0, type.size() - 4);
            auto it = w->releases.find(type);
            if (it == w->releases.end()) {
                r.status = 404;
                return r;
            }
            r.status = 200;
            r.body = it->second.data;
            return r;
        }
        r.status = 404;
        return r;
    };
}

}  // namespace ist
