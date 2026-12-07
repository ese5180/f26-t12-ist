// The Bluetooth link against a stand-in transport (no adapter needed), and
// the simulator link's command handling.
#include <memory>

#include "check.hpp"
#include "link.hpp"
#include "sim.hpp"

using namespace ist;

namespace {

struct FakeDevice {
    std::string name, local_name, address;
};

// Enough of a BLE connection for BleLink. The state is shared with the test.
struct FakeState {
    std::vector<FakeDevice> devices{{"", "ist-tag", "AA:BB:CC:00:00:01"}, {"ist-hub", "ist-hub", "AA:BB:CC:00:00:02"}};
    int mtu = 247;
    bool connected = false;
    std::vector<std::string> writes;
    std::function<void(std::string_view)> notify;
    std::function<void()> lost;
    std::string address;
    std::optional<MdsInfo> mds;
    ChunkFn chunk;  // set while the diagnostics export is on

    void drop() {
        connected = false;
        lost();
    }
};

class FakeTransport : public BleTransport {
public:
    explicit FakeTransport(std::shared_ptr<FakeState> s) : s_(std::move(s)) {}
    void connect(const std::string& target, double, std::function<void(std::string_view)> on_data,
                 std::function<void()> on_lost) override {
        for (auto& d : s_->devices)
            if (ble_match(target, d.name, d.local_name, d.address)) {
                s_->connected = true;
                s_->notify = on_data;
                s_->lost = on_lost;
                s_->address = d.address;
                return;
            }
        throw std::runtime_error("not found. Is the hub powered and in range?");
    }
    std::string address() const override { return s_->address; }
    int mtu() const override { return s_->mtu; }
    void write(const std::string& data) override {
        if (!s_->connected) throw std::runtime_error("not connected");
        s_->writes.push_back(data);
    }
    void disconnect() override { s_->connected = false; }
    std::optional<MdsInfo> mds() override { return s_->mds; }
    void mds_stream(bool on, ChunkFn on_chunk) override {
        if (!s_->mds) throw std::runtime_error("no Memfault diagnostic service");
        s_->chunk = on ? on_chunk : ChunkFn{};
    }

private:
    std::shared_ptr<FakeState> s_;
};

std::unique_ptr<BleLink> ble(const std::string& target, std::shared_ptr<FakeState> s) {
    return std::make_unique<BleLink>(target, 1.0, std::make_unique<FakeTransport>(s));
}

}  // namespace

TEST(ble_connects_by_name_and_reassembles_lines) {
    auto st = std::make_shared<FakeState>();
    auto lk = ble("ist-hub", st);
    CHECK(lk->address == "AA:BB:CC:00:00:02" && lk->mtu == 247 && lk->alive);
    lk->send("mode track 0");
    CHECK((st->writes == std::vector<std::string>{"mode track 0\n"}));
    // One line split over notifications, and several lines in one.
    st->notify("@M track 1 ");
    st->notify("1 1\n@A 100 2\n@R 1 1a2b 3c4d 2034 8");
    st->notify("12 790 770 9500 118\n");
    CHECK(lk->read_line(1.0) == "@M track 1 1 1");
    CHECK(lk->read_line(1.0) == "@A 100 2");
    CHECK(lk->read_line(1.0) == "@R 1 1a2b 3c4d 2034 812 790 770 9500 118");
    lk->close();
    CHECK(!st->connected && !lk->alive);
}

TEST(ble_connects_by_address_or_advertised_name) {
    auto st = std::make_shared<FakeState>();
    auto lk = ble("aa:bb:cc:00:00:01", st);
    CHECK(lk->address == "AA:BB:CC:00:00:01");
    lk->close();
    lk = ble("IST-TAG", st);  // name only in the advertisement
    CHECK(lk->address == "AA:BB:CC:00:00:01");
    lk->close();
}

TEST(ble_not_found_and_lost_link) {
    auto st = std::make_shared<FakeState>();
    CHECK_THROWS(ble("ist-nobody", st), LinkError, "not found");
    auto lk = ble("ist-hub", st);
    st->drop();
    CHECK(!lk->alive);
    CHECK_THROWS(lk->send("id"), LinkError, "lost");
    lk->close();
}

TEST(ble_refuses_a_command_longer_than_one_write) {
    auto st = std::make_shared<FakeState>();
    st->mtu = 40;
    auto lk = ble("ist-hub", st);
    lk->send("setcal 1a2b 16460 20261114");  // 27 bytes: fits 37
    CHECK_THROWS(lk->send("track 0 1a2b,1a2c,1a2d 3c4d,3c4e,3c4f,3c50"), LinkError, "too long");
    lk->close();
}

TEST(ble_match_rules) {
    CHECK(ble_match("ist-hub", "IST-HUB", "", "11:22:33:44:55:66"));
    CHECK(ble_match("ist-hub", "", "ist-hub", ""));
    CHECK(ble_match("11:22:33:44:55:66", "", "", "11:22:33:44:55:66"));
    CHECK(!ble_match("ist-hub", "", "ist-tag", "11:22:33:44:55:66"));
    CHECK(!ble_match("", "", "", "11:22:33:44:55:66"));
}

TEST(sim_link_is_free_as_soon_as_a_command_ends) {
    auto hub = std::make_shared<SimHub>(default_layout(std::nullopt, 1, 1, 1));
    SimLink lk(hub);
    lk.send("scan 1");
    std::vector<std::string> got;
    while (auto line = lk.read_line(0)) got.push_back(*line);
    CHECK(!got.empty() && got.back() == "@D scan 3");
    lk.send("id");  // not "busy": the scan is over
    auto l = lk.read_line(0);
    CHECK(l && starts_with(*l, "@I "));
}

TEST(ble_link_passes_on_memfault_diagnostics) {
    auto st = std::make_shared<FakeState>();
    {
        auto lk = ble("ist-hub", st);
        CHECK(!lk->diagnostics());
        CHECK_THROWS(lk->diagnostics_stream(true, [](std::string_view) {}), LinkError, "Memfault diagnostics");
    }
    st->mds = MdsInfo{"c386bbc4cd613e30", "https://chunks.memfault.com/api/v0/chunks/c386bbc4cd613e30",
                      "Memfault-Project-Key:abc"};
    auto lk = ble("ist-hub", st);
    CHECK(lk->diagnostics()->device_id == "c386bbc4cd613e30");
    std::string got;
    lk->diagnostics_stream(true, [&](std::string_view d) { got = d; });
    st->chunk("\x03payload");
    CHECK(got == "\x03payload");
    lk->diagnostics_stream(false);
    CHECK(!st->chunk);
}
