#include "ota_worker.hpp"

#include <format>

#include "util.hpp"

namespace ist::gui {

OtaWorker::OtaWorker(Controller& ctl) : ctl_(ctl) {}

OtaWorker::~OtaWorker() {
    cancel_ = true;
    if (th_.joinable()) th_.join();
}

void OtaWorker::set_simulated(bool on) {
    std::lock_guard lk(mu_);
    if (v_.busy || v_.simulated == on) return;
    v_ = OtaView{};
    v_.simulated = on;
    if (on && !world_) {
        // Paced like the real thing: about 20 kB/s and a few seconds to swap.
        world_ = SimSmpWorld::fleet({1, 3, 0, 0}, {1, 4, 0, 0}, 150000);
        world_->seconds_per_kb = 0.05;
        world_->reboot_s = 4.0;
    }
}

std::shared_ptr<SimSmpWorld> OtaWorker::sim_world() {
    std::lock_guard lk(mu_);
    return world_;
}

OtaView OtaWorker::view() const {
    std::lock_guard lk(mu_);
    return v_;
}

bool OtaWorker::wait_idle(double timeout) {
    double end = now() + timeout;
    while (now() < end) {
        if (!view().busy) return true;
        sleep_s(0.01);
    }
    return false;
}

std::unique_ptr<SmpTransport> OtaWorker::transport() {
    std::lock_guard lk(mu_);
    if (v_.simulated) return world_->transport();
    auto t = make_platform_smp();
    if (!t) throw Abort("Bluetooth is not available in this build (it needs Windows 10 or later); pick Simulator to try it");
    return t;
}

HttpFn OtaWorker::http() {
    std::lock_guard lk(mu_);
    return v_.simulated ? world_->http() : platform_http();
}

void OtaWorker::log(const std::string& line) {
    {
        std::lock_guard lk(mu_);
        v_.log.push_back(line);
        if (v_.log.size() > 500) v_.log.erase(v_.log.begin());
    }
    ctl_.log().add(LogLine::Kind::Out, "ota: " + line);
}

void OtaWorker::finish(bool ok, const std::string& text) {
    if (!text.empty()) log(ok ? text : "error: " + text);
    std::lock_guard lk(mu_);
    v_.result = text;
    v_.result_ok = ok;
}

bool OtaWorker::start(const std::string& op, std::function<void()> job) {
    {
        std::lock_guard lk(mu_);
        if (v_.busy) return false;
        v_.busy = true;
        v_.op = op;
        v_.result.clear();
        v_.cancelling = false;
    }
    if (th_.joinable()) th_.join();
    cancel_ = false;
    th_ = std::thread([this, job = std::move(job)] {
        try {
            job();
        } catch (const OtaCancelled&) {
            finish(false, "cancelled");
        } catch (const Abort& e) {
            finish(false, e.what());
        } catch (const std::exception& e) {
            finish(false, e.what());
        }
        std::lock_guard lk(mu_);
        v_.busy = false;
        v_.updating = false;
        v_.cancellable = false;
    });
    return true;
}

void OtaWorker::cancel() {
    cancel_ = true;
    std::lock_guard lk(mu_);
    if (v_.busy) v_.cancelling = true;
}

bool OtaWorker::is_hub_link(const std::string& target) const {
    {
        std::lock_guard lk(mu_);
        if (v_.simulated) return false;
    }
    auto s = ctl_.snapshot();
    if (!s.connected || s.ble_address.empty()) return false;
    std::string t = lower(trim(target));
    return t == lower(s.ble_address) || (s.link_spec && t == lower(s.link_spec->target)) || t == "ist-hub";
}

void OtaWorker::with_board(const std::string& target, const std::function<void()>& fn) {
    std::optional<LinkSpec> restore;
    if (is_hub_link(target)) {
        auto s = ctl_.snapshot();
        restore = s.link_spec;
        log("closing the hub link: the hub serves one Bluetooth connection at a time");
        ctl_.disconnect();
        double end = now() + 10;
        while (ctl_.snapshot().connected && now() < end) sleep_s(0.05);
        sleep_s(1.0);  // the hub advertises again
    }
    auto reconnect = [&] {
        if (restore) {
            log("opening the hub link again");
            ctl_.connect(*restore);
        }
    };
    try {
        fn();
    } catch (...) {
        reconnect();
        throw;
    }
    reconnect();
}

bool OtaWorker::scan(double seconds) {
    return start("scan", [this, seconds] {
        auto t = transport();
        auto found = t->scan(seconds, &cancel_);
        {
            std::lock_guard lk(mu_);
            v_.found = found;
            v_.scanned = true;
        }
        finish(true, std::format("{} board(s) advertise the firmware update service", found.size()));
    });
}

bool OtaWorker::read(const std::string& target) {
    return start("read", [this, target] {
        with_board(target, [&] {
            auto t = transport();
            log(std::format("reading {} ...", target));
            auto d = read_device(*t, target);
            {
                std::lock_guard lk(mu_);
                v_.device = d;
            }
            auto r = d.running();
            finish(true, std::format("{} runs {}{}", d.name, r ? r->version : "?",
                                     r && !r->confirmed ? " (a test, not confirmed)" : ""));
        });
    });
}

bool OtaWorker::check_cloud(const std::string& target) {
    return start("cloud", [this, target] {
        with_board(target, [&] {
            auto t = transport();
            log(std::format("asking nRF Cloud for the newest release for {} ...", target));
            auto o = cloud_offer(*t, target, http());
            {
                std::lock_guard lk(mu_);
                v_.device = o.device;
                v_.cloud_msg = o.check.message;
                if (o.image) {
                    v_.image = o.image;
                    v_.image_from = "nRF Cloud";
                    v_.image_error.clear();
                }
            }
            if (o.image)
                finish(true, std::format("nRF Cloud release {} downloaded ({} bytes)", o.image->version.str(),
                                         o.image->size()));
            else
                finish(true, o.check.message);
        });
    });
}

bool OtaWorker::update(const std::string& target, OtaMode mode) {
    std::optional<FirmwareImage> img;
    {
        std::lock_guard lk(mu_);
        img = v_.image;
    }
    if (!img) return false;
    return start("update", [this, target, mode, img] {
        {
            std::lock_guard lk(mu_);
            v_.updating = true;
            v_.cancellable = true;
            v_.done = 0;
            v_.total = img->size();
            v_.rate = 0;
            v_.log.clear();
        }
        with_board(target, [&] {
            auto t = transport();
            OtaHooks h;
            h.cancel = &cancel_;
            h.log = [this](const std::string& l) { log(l); };
            if (view().simulated) h.restart_poll = 0.3;
            double t0 = now();
            h.step = [this, &t0](OtaStep s) {
                std::lock_guard lk(mu_);
                v_.step = s;
                if (s == OtaStep::Upload) t0 = now();
                // Once the image is marked the board finishes by itself.
                v_.cancellable = s <= OtaStep::Upload || s == OtaStep::Restart;
            };
            h.progress = [this, &t0](size_t done, size_t total) {
                std::lock_guard lk(mu_);
                v_.done = done;
                v_.total = total;
                double dt = now() - t0;
                if (dt > 0.2) v_.rate = static_cast<double>(done) / dt;
            };
            auto after = run_update(*t, target, *img, mode, h);
            {
                std::lock_guard lk(mu_);
                v_.device = after;
            }
            auto r = after.running();
            finish(true, std::format("{} runs {}{}", after.name.empty() ? target : after.name,
                                     r ? r->version : img->version.str(),
                                     r && r->confirmed ? ", confirmed" : ", as a test (not confirmed)"));
        });
    });
}

bool OtaWorker::confirm(const std::string& target) {
    return start("confirm", [this, target] {
        with_board(target, [&] {
            auto t = transport();
            auto d = confirm_running(*t, target);
            {
                std::lock_guard lk(mu_);
                v_.device = d;
            }
            finish(true, std::format("{} keeps {} (confirmed)", d.name, d.running() ? d.running()->version : "?"));
        });
    });
}

void OtaWorker::load_file(const std::string& path) {
    std::string p = trim(path);
    if (p.size() >= 2 && p.front() == '"' && p.back() == '"') p = p.substr(1, p.size() - 2);
    try {
        auto img = load_image(p);
        std::lock_guard lk(mu_);
        v_.image = std::move(img);
        v_.image_from = "file";
        v_.image_error.clear();
    } catch (const ImageError& e) {
        std::lock_guard lk(mu_);
        v_.image.reset();
        v_.image_error = e.what();
    }
}

void OtaWorker::clear_image() {
    std::lock_guard lk(mu_);
    v_.image.reset();
    v_.image_error.clear();
    v_.cloud_msg.clear();
}

}  // namespace ist::gui
