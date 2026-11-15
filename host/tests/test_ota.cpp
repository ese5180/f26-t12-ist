// Firmware updates: CBOR, SHA-256, MCUboot images, the SMP client and the
// whole update flow against simulated boards and a simulated nRF Cloud.
#include <atomic>
#include <fstream>

#include "cbor.hpp"
#include "check.hpp"
#include "mcuboot.hpp"
#include "ota.hpp"
#include "sha256.hpp"
#include "smp_sim.hpp"
#include "util.hpp"

using namespace ist;
using check::contains;
using check::TempDir;

namespace {

void put(std::string& d, uint32_t v, int n) {
    for (int i = 0; i < n; ++i) d.push_back(static_cast<char>(v >> (8 * i)));
}

// A stored (uncompressed) zip, as west builds dfu_application.zip.
std::string stored_zip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string z, cd;
    for (auto& [name, data] : files) {
        size_t local = z.size();
        put(z, 0x04034b50, 4);
        put(z, 20, 2), put(z, 0, 2), put(z, 0, 2), put(z, 0, 2), put(z, 0, 2);
        put(z, 0, 4), put(z, static_cast<uint32_t>(data.size()), 4), put(z, static_cast<uint32_t>(data.size()), 4);
        put(z, static_cast<uint32_t>(name.size()), 2), put(z, 0, 2);
        z += name + data;
        put(cd, 0x02014b50, 4);
        put(cd, 20, 2), put(cd, 20, 2), put(cd, 0, 2), put(cd, 0, 2), put(cd, 0, 2), put(cd, 0, 2);
        put(cd, 0, 4), put(cd, static_cast<uint32_t>(data.size()), 4), put(cd, static_cast<uint32_t>(data.size()), 4);
        put(cd, static_cast<uint32_t>(name.size()), 2), put(cd, 0, 2), put(cd, 0, 2), put(cd, 0, 2), put(cd, 0, 2);
        put(cd, 0, 4), put(cd, static_cast<uint32_t>(local), 4);
        cd += name;
    }
    size_t cd_at = z.size();
    z += cd;
    put(z, 0x06054b50, 4);
    put(z, 0, 2), put(z, 0, 2), put(z, static_cast<uint32_t>(files.size()), 2),
        put(z, static_cast<uint32_t>(files.size()), 2);
    put(z, static_cast<uint32_t>(cd.size()), 4), put(z, static_cast<uint32_t>(cd_at), 4), put(z, 0, 2);
    return z;
}

FirmwareImage image(ImageVersion v, size_t size = 9000, uint32_t seed = 7) {
    return parse_image(build_image(v, size, seed), "test");
}

const char* HUB = "ist-hub";

}  // namespace

TEST(cbor_round_trips_smp_bodies) {
    Cbor m = Cbor::map({{"off", 70000}, {"len", -3}, {"data", Cbor::bytes(std::string("\x00\x01\xff", 3))},
                        {"confirm", true}, {"version", "1.4.0"}});
    m.set("images", Cbor(Cbor::Array{Cbor::map({{"slot", 1}}), Cbor()}));
    Cbor d = Cbor::decode(m.encode());
    CHECK(d.int_or("off", 0) == 70000 && d.int_or("len", 0) == -3);
    CHECK(d.get("data")->as_bytes() == std::string("\x00\x01\xff", 3));
    CHECK(d.bool_or("confirm", false) && d.text_or("version") == "1.4.0");
    CHECK(d.get("images")->as_array()[0].int_or("slot", 0) == 1 && d.get("images")->as_array()[1].is_null());
    // Indefinite-length map and text, as some encoders write them.
    Cbor ind = Cbor::decode(std::string("\xbf\x62rc\x00\x63msg\x7f\x61h\x61i\xff\xff", 16));
    CHECK(ind.int_or("rc", 1) == 0 && ind.text_or("msg") == "hi");
    CHECK_THROWS(Cbor::decode(std::string("\xa1\x62rc", 4)), CborError, "truncated");
}

TEST(sha256_matches_known_digests) {
    CHECK(to_hex(Sha256::of("")) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    CHECK(to_hex(Sha256::of("abc")) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string m(1000, 'a');
    Sha256 s;
    for (size_t i = 0; i < m.size(); i += 37) s.update(std::string_view(m).substr(i, 37));
    CHECK(s.digest() == Sha256::of(m));
}

TEST(mcuboot_images_are_checked) {
    auto img = image({1, 4, 0, 3});
    CHECK(img.version.str() == "1.4.0+3" && img.hash.size() == 32 && !img.signed_);
    const ImageVersion v1403{1, 4, 0, 3};
    CHECK(parse_version("1.4.0.3") == v1403);
    CHECK(!parse_version("1.4") && !parse_version("x.1.2"));
    const ImageVersion v139{1, 3, 9, 0}, v140{1, 4, 0, 0};
    CHECK(v139 < v140);
    std::string bad = build_image({1, 4, 0, 0}, 500);
    bad[100] ^= 1;
    CHECK_THROWS(parse_image(bad), ImageError, "damaged");
    CHECK_THROWS(parse_image("hello, not an image at all......"), ImageError, "not an MCUboot image");
}

TEST(images_load_from_bin_and_dfu_zip) {
    TempDir tmp;
    std::string bin = build_image({1, 4, 0, 0}, 3000);
    {
        std::ofstream(tmp / "app.signed.bin", std::ios::binary) << bin;
        std::string manifest = R"({"format-version":1,"files":[{"type":"application","file":"dwm1001_twr.signed.bin"}]})";
        std::ofstream(tmp / "dfu_application.zip", std::ios::binary)
            << stored_zip({{"dwm1001_twr.signed.bin", bin}, {"manifest.json", manifest}});
    }
    auto a = load_image(tmp / "app.signed.bin");
    auto b = load_image(tmp / "dfu_application.zip");
    CHECK(a.hash == b.hash && b.version.str() == "1.4.0" && contains(b.source, "dwm1001_twr.signed.bin"));
    CHECK_THROWS(load_image(tmp / "missing.bin"), ImageError, "cannot open");
}

TEST(smp_client_reads_a_board) {
    auto w = SimSmpWorld::fleet();
    auto t = w->transport();
    auto d = read_device(*t, HUB);
    CHECK(d.name == "ist-hub" && d.address == "5A:1D:00:00:00:01");
    CHECK(d.running() && d.running()->version == "1.3.0" && d.running()->confirmed && !d.secondary());
    CHECK(d.memfault && d.memfault->software_type == "ist-hub" && d.memfault->hardware == "dwm1001c-rev1");
    CHECK(t->scan(1.0).size() == 3);
    CHECK_THROWS(read_device(*t, "ist-nothing", 0.2), Abort, "not found");
}

TEST(ota_test_and_confirm) {
    auto w = SimSmpWorld::fleet();
    w->mtu = 100;  // requests span several writes
    auto t = w->transport();
    auto img = image({1, 4, 0, 0}, 20000);
    std::vector<OtaStep> steps;
    size_t last = 0;
    std::vector<std::string> log;
    OtaHooks h;
    h.step = [&](OtaStep s) { steps.push_back(s); };
    h.progress = [&](size_t done, size_t) { last = done; };
    h.log = [&](const std::string& l) { log.push_back(l); };
    h.restart_poll = 0.05;
    auto after = run_update(*t, HUB, img, OtaMode::TestAndConfirm, h);
    CHECK(after.running()->hash == img.hash && after.running()->confirmed);
    CHECK(last == img.size() && steps.back() == OtaStep::Done);
    CHECK(std::find(steps.begin(), steps.end(), OtaStep::Confirm) != steps.end());
    // It stays after another reset.
    std::lock_guard lk(w->mu);
    auto& b = *w->find(HUB);
    w->boot(b);
    CHECK(b.slot0.hash == img.hash && b.resets == 2);
}

TEST(ota_confirm_only_and_test_only) {
    auto w = SimSmpWorld::fleet();
    auto t = w->transport();
    OtaHooks h;
    h.restart_poll = 0.05;
    auto img = image({1, 4, 0, 0});
    auto a = run_update(*t, "ist-anchor", img, OtaMode::ConfirmOnly, h);
    CHECK(a.running()->hash == img.hash && a.running()->confirmed);

    auto t2 = image({1, 4, 1, 0}, 5000, 9);
    auto b = run_update(*t, "ist-tag", t2, OtaMode::TestOnly, h);
    CHECK(b.running()->hash == t2.hash && !b.running()->confirmed);
    // Not confirmed: another update is refused, and a reset reverts.
    CHECK_THROWS(run_update(*t, "ist-tag", image({1, 5, 0, 0}), OtaMode::TestAndConfirm, h), Abort, "not confirmed");
    auto c = confirm_running(*t, "ist-tag");
    CHECK(c.running()->confirmed && c.running()->hash == t2.hash);
}

TEST(ota_reports_a_reverted_or_rejected_image) {
    auto w = SimSmpWorld::fleet();
    {
        std::lock_guard lk(w->mu);
        w->find(HUB)->new_image_fails = true;
        w->find("ist-anchor")->rejects_new_image = true;
    }
    auto t = w->transport();
    OtaHooks h;
    h.restart_poll = 0.05;
    CHECK_THROWS(run_update(*t, HUB, image({1, 4, 0, 0}), OtaMode::TestAndConfirm, h), Abort, "did not keep");
    CHECK_THROWS(run_update(*t, "ist-anchor", image({1, 4, 0, 0}), OtaMode::ConfirmOnly, h), Abort, "did not keep");
    std::lock_guard lk(w->mu);
    CHECK(w->find(HUB)->slot0.version.str() == "1.3.0");
}

TEST(ota_refuses_the_running_image_and_can_be_cancelled) {
    auto w = SimSmpWorld::fleet();
    auto t = w->transport();
    FirmwareImage running;
    {
        std::lock_guard lk(w->mu);
        running = w->find(HUB)->slot0;
    }
    CHECK_THROWS(run_update(*t, HUB, running, OtaMode::TestAndConfirm), Abort, "already runs");

    std::atomic<bool> cancel{false};
    OtaHooks h;
    h.cancel = &cancel;
    h.progress = [&](size_t done, size_t) {
        if (done > 0) cancel = true;
    };
    w->buf_size = 600;  // many small requests
    auto img = image({1, 4, 0, 0}, 20000);
    CHECK_THROWS(run_update(*t, HUB, img, OtaMode::TestAndConfirm, h), OtaCancelled, "cancelled");
    // The board is free again, and a new attempt completes.
    cancel = false;
    h.progress = {};
    h.restart_poll = 0.05;
    CHECK(run_update(*t, HUB, img, OtaMode::TestAndConfirm, h).running()->hash == img.hash);
}

TEST(ota_from_nrf_cloud) {
    auto w = SimSmpWorld::fleet({1, 3, 0, 0}, {1, 4, 0, 0});
    auto t = w->transport();
    auto http = w->http();
    auto offer = cloud_offer(*t, HUB, http);
    CHECK(offer.check.available && offer.image && offer.image->version.str() == "1.4.0");
    OtaHooks h;
    h.restart_poll = 0.05;
    run_update(*t, HUB, *offer.image, OtaMode::TestAndConfirm, h);
    // Now up to date.
    auto again = cloud_offer(*t, HUB, http);
    CHECK(!again.check.available && !again.image && contains(again.check.message, "up to date"));
    // A wrong project key, and a board without the Memfault group.
    w->cloud_key = "another-project";
    CHECK_THROWS(cloud_offer(*t, "ist-anchor", http), Abort, "refused the board's project key");
    {
        std::lock_guard lk(w->mu);
        w->find("ist-tag")->memfault = false;
    }
    CHECK_THROWS(cloud_offer(*t, "ist-tag", http), Abort, "no Memfault group");
}
