#include "smp.hpp"

#include <algorithm>
#include <chrono>
#include <format>

#include "util.hpp"

namespace ist {

std::string smp_error_text(int rc, int group) {
    static const std::map<int, const char*> general = {
        {1, "unknown error"},        {2, "out of memory"},          {3, "invalid value"},
        {4, "timeout"},              {5, "no such entry"},          {6, "bad state"},
        {7, "message too large"},    {8, "not supported"},          {9, "corrupt"},
        {10, "busy"},                {11, "access denied"},
    };
    static const std::map<int, const char*> image = {
        {3, "no image in the slot"},
        {4, "no TLVs in the image"},
        {8, "no image with that hash"},
        {9, "no free slot"},
        {12, "flash write failed"},
        {13, "flash erase failed"},
        {22, "invalid image header"},
        {23, "invalid image header magic"},
        {24, "invalid hash"},
        {27, "the running version is newer"},
        {28, "an image is already pending"},
        {30, "the image is too large for the slot"},
        {32, "image confirmation denied"},
    };
    const auto& table = group == GROUP_IMAGE ? image : general;
    auto it = table.find(rc);
    std::string where = group < 0 ? "MCUmgr" : group == GROUP_IMAGE ? "image" : std::format("group {}", group);
    return it != table.end() ? std::format("{} error {}: {}", where, rc, it->second)
                             : std::format("{} error {}", where, rc);
}

SmpClient::~SmpClient() {
    try {
        disconnect();
    } catch (...) {
    }
}

void SmpClient::connect(const std::string& target, double timeout) {
    {
        std::lock_guard lk(mu_);
        rx_.clear();
        rsp_.clear();
    }
    lost_ = false;
    try {
        t_.connect(
            target, timeout, [this](std::string_view d) { on_data(d); },
            [this] {
                lost_ = true;
                cv_.notify_all();
            });
    } catch (const std::exception& e) {
        throw SmpTimeout(std::format("could not connect to {}: {}", target, e.what()));
    }
    connected_ = true;
}

void SmpClient::disconnect() {
    if (connected_) {
        connected_ = false;
        t_.disconnect();
    }
}

void SmpClient::on_data(std::string_view d) {
    std::lock_guard lk(mu_);
    rx_ += d;
    while (rx_.size() >= 8) {
        size_t len = (static_cast<uint8_t>(rx_[2]) << 8) | static_cast<uint8_t>(rx_[3]);
        if (rx_.size() < 8 + len) break;
        rsp_[static_cast<uint8_t>(rx_[6])] = rx_.substr(0, 8 + len);
        rx_.erase(0, 8 + len);
    }
    cv_.notify_all();
}

Cbor SmpClient::request(int op, int group, int id, const Cbor& body, double timeout) {
    if (!connected()) throw SmpTimeout("not connected");
    std::string payload = body.is_null() ? Cbor::map().encode() : body.encode();
    if (payload.size() > 0xFFFF) throw SmpError("request too large", 7, -1);
    uint8_t seq;
    {
        std::lock_guard lk(mu_);
        seq = seq_++;
        rsp_.erase(seq);
    }
    std::string pkt;
    pkt.push_back(static_cast<char>(0x08 | op));  // SMP version 1
    pkt.push_back(0);
    pkt.push_back(static_cast<char>(payload.size() >> 8));
    pkt.push_back(static_cast<char>(payload.size()));
    pkt.push_back(static_cast<char>(group >> 8));
    pkt.push_back(static_cast<char>(group));
    pkt.push_back(static_cast<char>(seq));
    pkt.push_back(static_cast<char>(id));
    pkt += payload;
    size_t piece = static_cast<size_t>(std::max(20, t_.mtu() - 3));
    try {
        for (size_t at = 0; at < pkt.size(); at += piece) t_.write(pkt.substr(at, piece));
    } catch (const std::exception& e) {
        throw SmpTimeout(std::format("the Bluetooth write failed: {}", e.what()));
    }
    std::string rsp;
    {
        std::unique_lock lk(mu_);
        bool got = cv_.wait_for(lk, std::chrono::duration<double>(timeout),
                                [&] { return rsp_.count(seq) > 0 || lost_.load(); });
        if (rsp_.count(seq)) {
            rsp = std::move(rsp_[seq]);
            rsp_.erase(seq);
        } else if (lost_) {
            throw SmpTimeout("the Bluetooth link was lost");
        } else if (!got) {
            throw SmpTimeout(std::format("no answer within {:.0f} s", timeout));
        }
    }
    int rgroup = (static_cast<uint8_t>(rsp[4]) << 8) | static_cast<uint8_t>(rsp[5]);
    int rop = static_cast<uint8_t>(rsp[0]) & 0x07;
    if (rgroup != group || rop != op + 1 || static_cast<uint8_t>(rsp[7]) != id)
        throw SmpError(std::format("an answer to another request (group {} id {})", rgroup,
                                   static_cast<int>(static_cast<uint8_t>(rsp[7]))),
                       1, -1);
    Cbor out;
    try {
        out = Cbor::decode(rsp.substr(8));
    } catch (const CborError& e) {
        throw SmpError(std::format("an unreadable answer: {}", e.what()), 9, -1);
    }
    if (auto err = out.get("err"); err && err->is_map()) {
        int rc = static_cast<int>(err->int_or("rc", 0));
        int g = static_cast<int>(err->int_or("group", group));
        if (rc != 0) throw SmpError(smp_error_text(rc, g), rc, g);
    }
    if (int rc = static_cast<int>(out.int_or("rc", 0)); rc != 0) throw SmpError(smp_error_text(rc, -1), rc, -1);
    return out;
}

static std::vector<SlotInfo> parse_slots(const Cbor& body) {
    std::vector<SlotInfo> out;
    auto images = body.get("images");
    if (!images || !images->is_array()) throw SmpError("the image state has no image list", 9, GROUP_IMAGE);
    for (auto& i : images->as_array()) {
        SlotInfo s;
        s.image = static_cast<int>(i.int_or("image", 0));
        s.slot = static_cast<int>(i.int_or("slot", 0));
        s.version = i.text_or("version");
        if (auto h = i.get("hash"); h && h->is_bytes()) s.hash = h->as_bytes();
        s.bootable = i.bool_or("bootable", false);
        s.pending = i.bool_or("pending", false);
        s.confirmed = i.bool_or("confirmed", false);
        s.active = i.bool_or("active", false);
        s.permanent = i.bool_or("permanent", false);
        out.push_back(s);
    }
    return out;
}

std::vector<SlotInfo> SmpClient::image_state() { return parse_slots(request(SMP_READ, GROUP_IMAGE, IMAGE_STATE, {})); }

std::vector<SlotInfo> SmpClient::set_image_state(const std::string& hash, bool confirm) {
    Cbor body = Cbor::map({{"confirm", confirm}});
    if (!hash.empty()) body.set("hash", Cbor::bytes(hash));
    return parse_slots(request(SMP_WRITE, GROUP_IMAGE, IMAGE_STATE, body, 10.0));
}

void SmpClient::erase_slot(int slot) { request(SMP_WRITE, GROUP_IMAGE, IMAGE_ERASE, Cbor::map({{"slot", slot}}), 30.0); }

void SmpClient::reset() {
    try {
        request(SMP_WRITE, GROUP_OS, OS_RESET, Cbor::map(), 3.0);
    } catch (const SmpTimeout&) {
        // The board may restart before its answer gets out.
    }
}

std::optional<MemfaultDeviceInfo> SmpClient::memfault_info() {
    Cbor r;
    try {
        r = request(SMP_READ, GROUP_MEMFAULT, MEMFAULT_DEVICE_INFO, {});
    } catch (const SmpError& e) {
        if (e.rc == 8 || e.rc == 5 || e.rc == 1) return std::nullopt;  // no such group
        throw;
    }
    return MemfaultDeviceInfo{r.text_or("device_serial"), r.text_or("hardware_version"), r.text_or("software_type"),
                              r.text_or("current_version")};
}

std::optional<std::string> SmpClient::memfault_project_key() {
    try {
        auto r = request(SMP_READ, GROUP_MEMFAULT, MEMFAULT_PROJECT_KEY, {});
        std::string k = r.text_or("project_key");
        if (!k.empty()) return k;
    } catch (const SmpError&) {
    }
    return std::nullopt;
}

int SmpClient::buffer_size() {
    try {
        return static_cast<int>(request(SMP_READ, GROUP_OS, OS_PARAMS, {}).int_or("buf_size", 0));
    } catch (const SmpError&) {
        return 0;
    }
}

void SmpClient::upload(const FirmwareImage& img, const std::function<void(size_t, size_t)>& progress,
                       const std::atomic<bool>* cancel) {
    const size_t total = img.size();
    // The largest request the board reassembles, less the header and the
    // CBOR around the data (the first request also carries len and sha).
    int buf = buffer_size();
    size_t packet = buf > 0 ? static_cast<size_t>(buf) : static_cast<size_t>(std::max(23, t_.mtu()) - 3);
    size_t chunk = packet > 8 + 96 + 32 ? (packet - 8 - 96) & ~size_t(3) : 32;
    size_t off = 0;
    int stalls = 0;
    if (progress) progress(0, total);
    while (off < total) {
        if (cancel && *cancel) throw OtaCancelled();
        size_t n = std::min(chunk, total - off);
        Cbor body = Cbor::map({{"off", static_cast<long long>(off)}});
        if (off == 0) {
            body.set("image", 0);
            body.set("len", static_cast<long long>(total));
            body.set("sha", Cbor::bytes(img.sha));
        }
        body.set("data", Cbor::bytes(img.data.substr(off, n)));
        Cbor r;
        int tries = 0;
        while (true) {
            try {
                // The first request erases the slot first: give it time.
                r = request(SMP_WRITE, GROUP_IMAGE, IMAGE_UPLOAD, body, off == 0 ? 40.0 : 10.0);
                break;
            } catch (const SmpTimeout& e) {
                if (lost_ || ++tries >= 3) throw SmpTimeout(std::format("upload stopped at {} of {} bytes: {}", off, total, e.what()));
            }
        }
        auto next = r.get("off");
        if (!next || !next->is_int()) throw SmpError("the upload answer has no offset", 9, GROUP_IMAGE);
        size_t got = static_cast<size_t>(next->as_int());
        if (got > total) throw SmpError("the board reports an offset past the end of the image", 9, GROUP_IMAGE);
        if (got <= off && !(off == 0 && got == 0 && n == 0)) {
            if (++stalls > 5) throw SmpError(std::format("the upload does not advance (offset {})", got), 6, GROUP_IMAGE);
        } else {
            stalls = 0;
        }
        off = got;  // the board's view wins (it resumes a matching earlier upload)
        if (progress) progress(off, total);
    }
}

}  // namespace ist
