#include "link.hpp"

#include <chrono>
#include <format>

#include "sim.hpp"
#include "util.hpp"

namespace ist {

// ---- base ----

void Link::set_log(std::ostream* log) {
    std::lock_guard lk(log_mu_);
    log_ = log;
}

void Link::set_echo(std::function<void(const std::string&)> echo) {
    std::lock_guard lk(log_mu_);
    echo_ = std::move(echo);
}

void Link::got(std::string line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    {
        std::lock_guard lk(log_mu_);
        if (log_) *log_ << std::format("{:.3f} < {}\n", now(), line);
        auto at = line.find('@');
        if (echo_ && at != std::string::npos) echo_(line.substr(at));
    }
    {
        std::lock_guard lk(mu_);
        q_.push_back(std::move(line));
    }
    cv_.notify_one();
}

void Link::send(const std::string& cmd) {
    if (!alive) throw LinkError(std::format("the {} link to the hub is lost", name));
    {
        std::lock_guard lk(log_mu_);
        if (log_) *log_ << std::format("{:.3f} > {}\n", now(), cmd);
        if (echo_) echo_("> " + cmd);
    }
    do_send(cmd);
}

std::optional<std::string> Link::read_line(double timeout) {
    std::unique_lock lk(mu_);
    if (q_.empty() && timeout > 0)
        cv_.wait_for(lk, std::chrono::duration<double>(timeout), [&] { return !q_.empty(); });
    if (q_.empty()) return std::nullopt;
    std::string line = std::move(q_.front());
    q_.pop_front();
    return line;
}

void Link::drain() {
    std::lock_guard lk(mu_);
    q_.clear();
}

// ---- simulator ----

SimLink::SimLink(std::shared_ptr<SimHub> h) : Link("simulator"), hub(std::move(h)) {}

// Fetch the running command's next line; the command is over (and the hub
// free for the next one) as soon as there is none.
void SimLink::advance() {
    auto l = gen_->next();
    if (l) {
        peek_ = std::move(l);
    } else {
        gen_.reset();
        peek_.reset();
    }
}

void SimLink::do_send(const std::string& cmd) {
    auto f = split_ws(cmd);
    std::string word = f.empty() ? "" : f[0];
    if (gen_) {
        // A command is running: the hub takes only these in the meantime.
        if (word == "setpos" || word == "id" || word == "heartbeat" || word == "motion" || word == "lp" || word == "guide" ||
            (word == "mode" && f.size() == 1)) {
            auto g = hub->handle(cmd);
            while (auto l = g.next()) got(*l);
            export_chunks();
            return;
        }
        if (word != "stop" && word != "mode") {
            got("@E busy");
            return;
        }
        // stop, or a new mode: the running command winds down and prints its
        // closing lines.
        hub->stop = true;
        while (gen_) {
            got(*peek_);
            advance();
        }
        hub->stop = false;
        if (word == "stop" || (f.size() > 1 && f[1] == "idle")) return;
    }
    if (word == "stop") return;
    gen_.emplace(hub->handle(cmd));
    advance();
    if (word == "heartbeat") {
        // Finish it at once, as the hub does, then export like MDS would.
        while (gen_) {
            got(*peek_);
            advance();
        }
        export_chunks();
    }
}

// The simulated board's Memfault data: each captured heartbeat becomes two
// chunks, sent while the export is on, as MDS does.
std::optional<MdsInfo> SimLink::diagnostics() {
    const std::string& id = hub->hub().hwid;
    return MdsInfo{id, "https://chunks.memfault.com/api/v0/chunks/" + id, "Memfault-Project-Key:simulated"};
}

void SimLink::diagnostics_stream(bool on, ChunkFn on_chunk) {
    {
        std::lock_guard lk(mds_mu_);
        mds_fn_ = on ? std::move(on_chunk) : ChunkFn{};
        if (!on) mds_seq_ = 0;
    }
    if (on) export_chunks();
}

void SimLink::export_chunks() {
    std::lock_guard lk(mds_mu_);
    if (!mds_fn_) return;
    for (; hub->heartbeats > 0; --hub->heartbeats) {
        for (int part = 0; part < 2; ++part) {
            std::string n(1, static_cast<char>(mds_seq_));
            mds_seq_ = (mds_seq_ + 1) & 0x1F;
            mds_fn_(n + std::format("simulated heartbeat chunk {}", part));
        }
    }
}

std::optional<std::string> SimLink::read_line(double timeout) {
    if (gen_) {
        std::string line = *peek_;
        advance();
        got(line);
    }
    return Link::read_line(timeout);
}

// ---- Bluetooth ----

bool ble_match(const std::string& want, const std::string& dev_name, const std::string& local_name,
               const std::string& address) {
    std::string w = lower(want);
    return (!w.empty() && (lower(dev_name) == w || lower(local_name) == w)) || lower(address) == w;
}

BleLink::BleLink(const std::string& target_, double timeout, std::unique_ptr<BleTransport> transport)
    : Link("Bluetooth"), target(target_), t_(std::move(transport)) {
    if (!t_) t_ = make_platform_ble();
    if (!t_) {
        alive = false;
        throw LinkError(
            "Bluetooth is not available in this build (it needs Windows 10 or later); use --port "
            "for USB, or --sim");
    }
    try {
        t_->connect(
            target, timeout, [this](std::string_view d) { on_data(d); }, [this] { alive = false; });
    } catch (const std::exception& e) {
        alive = false;
        throw LinkError(std::format("could not connect to '{}' over Bluetooth: {}", target, e.what()));
    }
    address = t_->address();
    mtu = t_->mtu();
}

BleLink::~BleLink() { close(); }

// Lines end with '\n'; a notification may hold several lines or a part of one.
void BleLink::on_data(std::string_view data) {
    std::vector<std::string> lines;
    {
        std::lock_guard lk(buf_mu_);
        buf_ += data;
        size_t p;
        while ((p = buf_.find('\n')) != std::string::npos) {
            lines.push_back(buf_.substr(0, p));
            buf_.erase(0, p + 1);
        }
    }
    for (auto& l : lines) got(l);
}

void BleLink::do_send(const std::string& cmd) {
    std::string data = cmd + "\n";
    // One command must fit one write: the hub takes a write without a line
    // end as a complete line. (An MTU of 23 may just mean "not reported";
    // then the write itself decides.)
    if (mtu > 23 && static_cast<int>(data.size()) > mtu - 3)
        throw LinkError(std::format(
            "command too long for this Bluetooth connection ({} bytes, limit {}): '{}'", data.size(),
            mtu - 3, cmd));
    try {
        t_->write(data);
    } catch (const std::exception& e) {
        alive = false;
        throw LinkError(std::format("Bluetooth write failed: {}", e.what()));
    }
}

std::optional<MdsInfo> BleLink::diagnostics() { return t_ ? t_->mds() : std::nullopt; }

void BleLink::diagnostics_stream(bool on, ChunkFn on_chunk) {
    try {
        t_->mds_stream(on, std::move(on_chunk));
    } catch (const std::exception& e) {
        throw LinkError(std::format("Memfault diagnostics: {}", e.what()));
    }
}

void BleLink::close() {
    if (!closed_ && t_) {
        closed_ = true;
        try {
            t_->disconnect();
        } catch (...) {
        }
    }
    alive = false;
}

// ---- finding the hub on a serial port ----

std::string find_hub_port() {
    std::vector<std::string> ports;
    for (auto& p : list_serial_ports()) {
        auto& d = p.description;
        bool jlink = d.find("JLink") != std::string::npos || d.find("J-Link") != std::string::npos ||
                     d.find("SEGGER") != std::string::npos;
        if (jlink)
            ports.insert(ports.begin(), p.device);
        else
            ports.push_back(p.device);
    }
    for (auto& dev : ports) {
        std::unique_ptr<SerialLink> link;
        try {
            link = std::make_unique<SerialLink>(dev);
        } catch (...) {
            continue;
        }
        bool found = false;
        try {
            link->send("id");
            double end = now() + 1.5;
            while (now() < end) {
                auto line = link->read_line(end - now());
                if (!line || line->find("@I ") == std::string::npos) continue;
                auto w = split_ws(*line);
                if (w.size() >= 2 && w[w.size() - 2] == "hub") {
                    found = true;
                    break;
                }
            }
        } catch (...) {
        }
        link->close();
        if (found) return dev;
    }
    return "";
}

}  // namespace ist
