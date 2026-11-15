#include "ota.hpp"

#include <format>

#include "sha256.hpp"
#include "util.hpp"

namespace ist {

const char* mode_name(OtaMode m) {
    switch (m) {
        case OtaMode::TestAndConfirm: return "Test and Confirm";
        case OtaMode::ConfirmOnly: return "Confirm only";
        case OtaMode::TestOnly: return "Test only";
    }
    return "?";
}

std::optional<OtaMode> parse_mode(const std::string& s) {
    std::string m = lower(s);
    if (m == "test-confirm" || m == "test-and-confirm") return OtaMode::TestAndConfirm;
    if (m == "confirm" || m == "confirm-only") return OtaMode::ConfirmOnly;
    if (m == "test" || m == "test-only") return OtaMode::TestOnly;
    return std::nullopt;
}

const char* step_name(OtaStep s) {
    switch (s) {
        case OtaStep::Connect: return "connect";
        case OtaStep::Check: return "check";
        case OtaStep::Upload: return "upload";
        case OtaStep::Mark: return "mark";
        case OtaStep::Reset: return "reset";
        case OtaStep::Restart: return "restart";
        case OtaStep::Verify: return "verify";
        case OtaStep::Confirm: return "confirm";
        case OtaStep::Done: return "done";
    }
    return "?";
}

std::string short_hash(const std::string& raw) { return to_hex(raw.substr(0, 4)); }

std::string slot_flags(const SlotInfo& s) {
    std::vector<std::string> f;
    if (s.active) f.push_back("active");
    if (s.confirmed) f.push_back("confirmed");
    if (s.pending) f.push_back("pending");
    if (s.permanent) f.push_back("permanent");
    if (!s.bootable) f.push_back("not bootable");
    return join(f, ", ");
}

const SlotInfo* DeviceReport::running() const {
    for (auto& s : slots)
        if (s.active) return &s;
    for (auto& s : slots)
        if (s.slot == 0) return &s;
    return nullptr;
}

const SlotInfo* DeviceReport::secondary() const {
    auto r = running();
    for (auto& s : slots)
        if (&s != r && s.image == (r ? r->image : 0)) return &s;
    return nullptr;
}

DeviceReport read_device(SmpClient& c) {
    DeviceReport d;
    d.name = c.transport().name();
    d.address = c.transport().address();
    d.mtu = c.transport().mtu();
    d.slots = c.image_state();
    d.memfault = c.memfault_info();
    return d;
}

DeviceReport read_device(SmpTransport& t, const std::string& target, double timeout) {
    SmpClient c(t);
    try {
        c.connect(target, timeout);
        auto d = read_device(c);
        c.disconnect();
        return d;
    } catch (const SmpTimeout& e) {
        throw Abort(e.what());
    } catch (const SmpError& e) {
        throw Abort(std::format("{} answered: {}", target, e.what()));
    }
}

namespace {

void say_to(const OtaHooks& h, const std::string& s) {
    if (h.log) h.log(s);
}
void step_to(const OtaHooks& h, OtaStep s) {
    if (h.step) h.step(s);
}
void check_cancel(const OtaHooks& h) {
    if (h.cancel && *h.cancel) throw OtaCancelled();
}

std::string describe(const SlotInfo* s) {
    return s ? std::format("{} ({})", s->version, short_hash(s->hash)) : std::string("nothing");
}

}  // namespace

DeviceReport run_update(SmpTransport& t, const std::string& target, const FirmwareImage& img, OtaMode mode,
                        OtaHooks h) {
    SmpClient c(t);
    std::string address;
    try {
        // ---- connect and check
        step_to(h, OtaStep::Connect);
        say_to(h, std::format("connecting to {} ...", target));
        c.connect(target, 15.0);
        address = t.address();
        say_to(h, std::format("connected to {} {} (MTU {})", t.name(), address, t.mtu()));
        step_to(h, OtaStep::Check);
        DeviceReport before = read_device(c);
        const SlotInfo* run = before.running();
        const SlotInfo* sec = before.secondary();
        say_to(h, std::format("running {}{}", describe(run),
                              before.memfault ? std::format(", software type {}", before.memfault->software_type)
                                              : std::string()));
        say_to(h, std::format("new image {} ({}), {} bytes, {}", img.version.str(), short_hash(img.hash), img.size(),
                              mode_name(mode)));
        if (run && run->hash == img.hash)
            throw Abort(std::format("{} already runs this image ({})", target, img.version.str()));
        if (run && !run->confirmed)
            throw Abort(std::format(
                "{} runs a test image ({}) that is not confirmed yet. Confirm it first (or reset the board to go "
                "back to the previous image); uploading now would overwrite the image it reverts to",
                target, run->version));
        if (run) {
            if (auto rv = parse_version(run->version); rv && img.version < *rv)
                say_to(h, std::format("warning: {} is older than the running {} (a downgrade)", img.version.str(),
                                      run->version));
        }
        check_cancel(h);

        // ---- upload (unless the image is already in the secondary slot)
        bool have = sec && sec->hash == img.hash;
        if (sec && !have && sec->pending) {
            say_to(h, std::format("slot {} holds a pending image {}: erasing it first", sec->slot, sec->version));
            c.erase_slot(sec->slot);
        }
        step_to(h, OtaStep::Upload);
        if (have) {
            say_to(h, "the image is already in the secondary slot: no upload needed");
            if (h.progress) h.progress(img.size(), img.size());
        } else {
            say_to(h, "uploading ...");
            double t0 = now();
            c.upload(img, h.progress, h.cancel);
            double dt = std::max(now() - t0, 1e-3);
            say_to(h, std::format("uploaded {} bytes in {:.1f} s ({:.1f} kB/s)", img.size(), dt,
                                  static_cast<double>(img.size()) / 1024.0 / dt));
        }

        // ---- mark it: test, or confirm at once
        step_to(h, OtaStep::Mark);
        bool permanent = mode == OtaMode::ConfirmOnly;
        auto slots = c.set_image_state(img.hash, permanent);
        bool pending = false;
        for (auto& s : slots)
            if (s.hash == img.hash && s.pending) pending = true;
        if (!pending) throw Abort("the board did not mark the new image for the next start");
        say_to(h, permanent ? "marked to be kept (confirm)" : "marked for one test run");

        // ---- reset; MCUboot swaps the slots
        step_to(h, OtaStep::Reset);
        say_to(h, "resetting the board");
        c.reset();
        c.disconnect();
    } catch (const SmpTimeout& e) {
        throw Abort(e.what());
    } catch (const SmpError& e) {
        throw Abort(std::format("{} answered: {}", target, e.what()));
    }

    // ---- wait for it to come back
    step_to(h, OtaStep::Restart);
    say_to(h, "waiting for the board to swap the images and restart (its LEDs stay dark meanwhile) ...");
    double end = now() + h.restart_timeout;
    while (true) {
        if (h.cancel && *h.cancel)
            throw Abort("stopped waiting for the board; it finishes the update by itself. Connect to it later to "
                        "check (and confirm) the image");
        try {
            c.connect(address, std::min(h.restart_poll * 4, std::max(0.5, end - now())));
            break;
        } catch (const SmpTimeout&) {
            if (now() >= end)
                throw Abort(std::format(
                    "{} did not come back within {:.0f} s. It may still be swapping: connect to it later to check the "
                    "image{}",
                    address, h.restart_timeout,
                    mode == OtaMode::TestAndConfirm ? " and confirm it (until then the next reset reverts it)" : ""));
            sleep_s(h.restart_poll);
        }
    }

    try {
        step_to(h, OtaStep::Verify);
        DeviceReport after = read_device(c);
        const SlotInfo* run = after.running();
        say_to(h, std::format("{} now runs {}", address, describe(run)));
        if (!run || run->hash != img.hash)
            throw Abort(std::format(
                "the board still runs {}: MCUboot did not keep the new image. It was signed with another key, or it "
                "did not start and was reverted",
                describe(run)));
        if (mode == OtaMode::TestAndConfirm) {
            step_to(h, OtaStep::Confirm);
            c.set_image_state("", true);
            after = read_device(c);
            run = after.running();
            if (!run || !run->confirmed) throw Abort("the board did not confirm the new image");
            say_to(h, "confirmed: the board keeps the new image");
        } else if (mode == OtaMode::TestOnly) {
            say_to(h, "the new image runs as a test: the next reset reverts it unless it is confirmed");
        } else {
            say_to(h, "the new image is kept (confirmed before the reset)");
        }
        c.disconnect();
        step_to(h, OtaStep::Done);
        return after;
    } catch (const SmpTimeout& e) {
        throw Abort(e.what());
    } catch (const SmpError& e) {
        throw Abort(std::format("{} answered: {}", address, e.what()));
    }
}

DeviceReport confirm_running(SmpTransport& t, const std::string& target) {
    SmpClient c(t);
    try {
        c.connect(target, 15.0);
        c.set_image_state("", true);
        auto d = read_device(c);
        c.disconnect();
        return d;
    } catch (const SmpTimeout& e) {
        throw Abort(e.what());
    } catch (const SmpError& e) {
        throw Abort(std::format("{} answered: {}", target, e.what()));
    }
}

ReleaseCheck check_release(const HttpFn& http, const MemfaultDeviceInfo& info, const std::string& project_key) {
    if (!http) throw Abort("this build cannot reach nRF Cloud (no HTTPS)");
    HttpRequest req;
    req.url = std::format(
        "https://device.memfault.com/api/v0/releases/latest/url?device_serial={}&hardware_version={}&software_type={}"
        "&current_version={}",
        url_encode(info.serial), url_encode(info.hardware), url_encode(info.software_type),
        url_encode(info.version));
    req.headers = {{"Memfault-Project-Key", project_key}};
    auto r = http(req);
    ReleaseCheck c;
    if (r.status == 200) {
        c.url = trim(r.body);
        c.available = !c.url.empty();
        c.message = c.available ? "nRF Cloud offers a newer release" : "nRF Cloud answered without a download URL";
    } else if (r.status == 204) {
        c.message = std::format("up to date: nRF Cloud offers {} {} nothing newer than {}", info.software_type,
                                info.hardware, info.version);
    } else if (r.status == 0) {
        throw Abort(std::format("cannot reach nRF Cloud: {}", r.error));
    } else if (r.status == 401 || r.status == 403) {
        throw Abort(std::format("nRF Cloud refused the board's project key (HTTP {})", r.status));
    } else if (r.status == 404) {
        c.message = std::format("nRF Cloud does not know this board or its software type {} (HTTP 404): it has to "
                                "upload once (Diagnostics), and a release must be activated for its cohort",
                                info.software_type);
    } else {
        throw Abort(std::format("nRF Cloud answered HTTP {} {}", r.status, trim(r.body).substr(0, 200)));
    }
    return c;
}

FirmwareImage download_release(const HttpFn& http, const std::string& url) {
    if (!http) throw Abort("this build cannot reach nRF Cloud (no HTTPS)");
    HttpRequest req;
    req.url = url;
    req.timeout = 120.0;
    auto r = http(req);
    if (!r.ok())
        throw Abort(r.status ? std::format("downloading the release failed: HTTP {}", r.status)
                             : std::format("downloading the release failed: {}", r.error));
    try {
        return parse_image(std::move(r.body), "nRF Cloud release");
    } catch (const ImageError& e) {
        throw Abort(std::format("the release from nRF Cloud is not an image this tool can upload: {}", e.what()));
    }
}

CloudOffer cloud_offer(SmpTransport& t, const std::string& target, const HttpFn& http) {
    CloudOffer o;
    std::string key;
    {
        SmpClient c(t);
        try {
            c.connect(target, 15.0);
            o.device = read_device(c);
            auto k = c.memfault_project_key();
            c.disconnect();
            if (!o.device.memfault)
                throw Abort(std::format("{} has no Memfault group (not a fleet image), so nRF Cloud cannot pick a "
                                        "release for it: use a file",
                                        target));
            if (!k) throw Abort(std::format("{} did not give its Memfault project key", target));
            key = *k;
        } catch (const SmpTimeout& e) {
            throw Abort(e.what());
        } catch (const SmpError& e) {
            throw Abort(std::format("{} answered: {}", target, e.what()));
        }
    }
    o.check = check_release(http, *o.device.memfault, key);
    if (o.check.available) o.image = download_release(http, o.check.url);
    return o;
}

}  // namespace ist
