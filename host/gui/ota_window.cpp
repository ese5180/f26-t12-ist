#include "ota_window.hpp"

#include <algorithm>
#include <format>

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"
#include "sha256.hpp"
#include "ui.hpp"
#include "util.hpp"

namespace ist::gui {

namespace {

const ImVec4 GREEN{0.36f, 0.80f, 0.42f, 1};
const ImVec4 YELLOW{0.95f, 0.78f, 0.30f, 1};
const ImVec4 RED{0.95f, 0.42f, 0.40f, 1};
const ImVec4 GREY{0.55f, 0.55f, 0.55f, 1};

float S(float v) { return v * ui_scale(); }

void help(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

bool button(const char* label, bool enabled, ImVec2 size = {0, 0}) {
    ImGui::BeginDisabled(!enabled);
    bool r = ImGui::Button(label, size);
    ImGui::EndDisabled();
    return r;
}

void heading(const char* text) {
    ImGui::Spacing();
    ImGui::SeparatorText(text);
}

std::string bytes_text(size_t n) {
    return n >= 10240 ? std::format("{:.1f} kB", static_cast<double>(n) / 1024.0) : std::format("{} bytes", n);
}

const char* MODE_HELP =
    "Test and Confirm: the board runs the new image once; this program confirms it after it started. If it does "
    "not start, MCUboot goes back to the old image at the next reset. Recommended.\n\n"
    "Confirm only: the new image is kept at once, with no way back if it does not start.\n\n"
    "Test only: the board runs the new image until its next reset, then goes back. Confirm it later with "
    "'Confirm running image'.";

}  // namespace

OtaWindow::OtaWindow(Controller& ctl, std::function<std::string()> open_file)
    : w_(ctl), open_file_(std::move(open_file)) {}

void OtaWindow::frame(const Snapshot& s, bool simulated) {
    if (!open) return;
    w_.set_simulated(simulated);
    OtaView v = w_.view();
    ImGui::SetNextWindowSize({S(760), S(720)}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_FirstUseEver, {0.5f, 0.5f});
    if (!ImGui::Begin("Firmware update (OTA)", &open, ImGuiWindowFlags_NoCollapse)) {
        ImGui::End();
        return;
    }
    if (v.simulated) {
        ImGui::TextColored(YELLOW, "Simulator: three simulated boards on 1.3.0; simulated nRF Cloud offers 1.4.0.");
    } else {
        ImGui::TextDisabled("Over Bluetooth, like nRF Connect Device Manager: the update goes straight to the board, "
                            "not through the hub.");
    }
    if (!scanned_once_ && !v.busy) {
        scanned_once_ = true;
        w_.scan(v.simulated ? 0.3 : 5.0);
    }
    board_section(s, v);
    image_section(v);
    update_section(v);
    ImGui::End();
}

void OtaWindow::board_section(const Snapshot& s, const OtaView& v) {
    heading("1. Board");
    bool idle = !v.busy;
    if (button(v.busy && v.op == "scan" ? "Scanning ..." : "Scan", idle, {S(110), 0})) w_.scan(v.simulated ? 0.3 : 5.0);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(230));
    ImGui::InputTextWithHint("##target", "name or address", &target_);
    ImGui::SameLine();
    if (button("Read", idle && !trim(target_).empty(), {S(80), 0})) w_.read(trim(target_));
    help("Boards that advertise the firmware update (SMP) service. A board stops advertising while something is "
         "connected to it: disconnect phones first. The hub this window is connected to over Bluetooth is listed "
         "too; its link is closed for the update and opened again afterwards.");

    // The list: the connected hub first, then what the scan heard.
    std::vector<BleDevice> rows;
    if (!v.simulated && s.connected && !s.ble_address.empty())
        rows.push_back({(s.link_spec ? s.link_spec->target : std::string("ist-hub")) + "  (hub link)", s.ble_address, 0});
    for (auto& d : v.found) rows.push_back(d);
    float h = S(24) * static_cast<float>(std::clamp<size_t>(rows.size(), 2, 5)) + S(30);
    if (ImGui::BeginTable("boards", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY,
                          {0, h})) {
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("address", ImGuiTableColumnFlags_WidthFixed, S(170));
        ImGui::TableSetupColumn("signal", ImGuiTableColumnFlags_WidthFixed, S(80));
        ImGui::TableHeadersRow();
        for (auto& d : rows) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            bool sel = lower(target_) == lower(d.address);
            if (ImGui::Selectable((d.name + "##" + d.address).c_str(), sel,
                                  ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick)) {
                target_ = d.address;
                if (ImGui::IsMouseDoubleClicked(0) && idle) w_.read(target_);
            }
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(d.address.c_str());
            ImGui::TableNextColumn();
            if (d.rssi)
                ImGui::Text("%d dBm", d.rssi);
            else
                ImGui::TextDisabled("connected");
        }
        if (rows.empty()) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled(v.scanned ? "no board heard" : "scan to list the boards in range");
        }
        ImGui::EndTable();
    }

    // What the selected board runs.
    if (v.device) {
        auto& d = *v.device;
        ImGui::Text("%s  %s", d.name.c_str(), d.address.c_str());
        if (d.memfault) {
            ImGui::SameLine();
            ImGui::TextDisabled("software type %s, hardware %s, serial %s", d.memfault->software_type.c_str(),
                                d.memfault->hardware.c_str(), d.memfault->serial.c_str());
        }
        if (ImGui::BeginTable("slots", 4, ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("slot", ImGuiTableColumnFlags_WidthFixed, S(50));
            ImGui::TableSetupColumn("version", ImGuiTableColumnFlags_WidthFixed, S(110));
            ImGui::TableSetupColumn("hash", ImGuiTableColumnFlags_WidthFixed, S(110));
            ImGui::TableSetupColumn("state", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableHeadersRow();
            for (auto& sl : d.slots) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::Text("%d", sl.slot);
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(sl.version.c_str());
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(short_hash(sl.hash).c_str());
                ImGui::TableNextColumn();
                std::string f = slot_flags(sl);
                if (sl.active && !sl.confirmed)
                    ImGui::TextColored(YELLOW, "%s (a test: reverts at the next reset)", f.c_str());
                else
                    ImGui::TextUnformatted(f.empty() ? "-" : f.c_str());
            }
            ImGui::EndTable();
        }
        if (auto r = d.running(); r && !r->confirmed) {
            if (button("Confirm running image", idle)) w_.confirm(d.address);
            help("Keep the image the board runs now (after a Test only update).");
        }
    }
}

void OtaWindow::image_section(const OtaView& v) {
    heading("2. Firmware");
    bool idle = !v.busy;
    ImGui::BeginDisabled(!idle);
    if (ImGui::RadioButton("File", &source_, 0)) w_.clear_image();
    ImGui::SameLine();
    if (ImGui::RadioButton("nRF Cloud: the newest release for this board", &source_, 1)) w_.clear_image();
    ImGui::EndDisabled();
    if (source_ == 0) {
        float bw = open_file_ ? S(90) : 0;
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - S(80) - 2 * ImGui::GetStyle().ItemSpacing.x);
        bool enter = ImGui::InputTextWithHint("##file", "path to a .signed.bin or dfu_application.zip", &file_,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (button("Load", idle && !trim(file_).empty(), {S(80), 0}) || (enter && idle)) w_.load_file(file_);
        if (open_file_) {
            ImGui::SameLine();
            if (button("Browse ...", idle, {bw, 0})) {
                std::string p = open_file_();
                if (!p.empty()) {
                    file_ = p;
                    w_.load_file(file_);
                }
            }
        }
        ImGui::TextDisabled("Build output: dwm1001_twr\\dist\\ist-<role>-v<version>.signed.bin, or "
                            "dwm1001_twr\\build_<role>\\dfu_application.zip");
    } else {
        bool can = idle && !trim(target_).empty();
        if (button(v.busy && v.op == "cloud" ? "Checking ..." : "Check nRF Cloud", can, {S(150), 0}))
            w_.check_cloud(trim(target_));
        help("Asks nRF Cloud (Memfault) for the newest release activated for this board's software type, hardware "
             "version and current version, as the phone app does, and downloads it. The board's identity and project "
             "key are read from the board. Needs internet access.");
        if (!v.cloud_msg.empty()) {
            ImGui::SameLine();
            ImGui::TextWrapped("%s", v.cloud_msg.c_str());
        }
    }
    if (!v.image_error.empty()) ImGui::TextColored(RED, "%s", v.image_error.c_str());
    if (v.image && ((source_ == 0) == (v.image_from == "file"))) {
        auto& im = *v.image;
        ImGui::TextColored(GREEN, "%s", im.version.str().c_str());
        ImGui::SameLine();
        ImGui::Text("hash %s, %s, %s", short_hash(im.hash).c_str(), bytes_text(im.size()).c_str(),
                    im.signed_ ? "signed" : "not signed");
        ImGui::TextDisabled("%s", im.source.c_str());
        if (v.device) {
            if (auto r = v.device->running()) {
                auto rv = parse_version(r->version);
                if (r->hash == im.hash)
                    ImGui::TextColored(YELLOW, "The board already runs this image.");
                else if (rv && im.version < *rv)
                    ImGui::TextColored(YELLOW, "Older than the %s the board runs: a downgrade.", r->version.c_str());
                if (v.device->memfault && im.source.find(v.device->memfault->software_type) == std::string::npos &&
                    v.image_from == "file")
                    ImGui::TextDisabled("Check that the file is for this board's role (%s).",
                                        v.device->memfault->software_type.c_str());
            }
        }
        if (!im.signed_)
            ImGui::TextColored(YELLOW, "The image has no signature: MCUboot on the boards will refuse it.");
    }
}

void OtaWindow::update_section(const OtaView& v) {
    heading("3. Update");
    bool idle = !v.busy;
    ImGui::SetNextItemWidth(S(220));
    const char* modes[] = {"Test and Confirm", "Confirm only", "Test only"};
    ImGui::BeginDisabled(!idle);
    ImGui::Combo("mode", &mode_, modes, 3);
    ImGui::EndDisabled();
    help(MODE_HELP);
    bool ready = idle && v.image && !trim(target_).empty() && (source_ == 0) == (v.image_from == "file");
    ImGui::SameLine(0, S(24));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4{0.20f, 0.45f, 0.25f, 1});
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4{0.25f, 0.55f, 0.30f, 1});
    if (button("Start update", ready, {S(150), 0})) ImGui::OpenPopup("start update?");
    ImGui::PopStyleColor(2);
    ImGui::SameLine();
    if (button(v.cancelling ? "Cancelling ..." : v.step == OtaStep::Restart && v.updating ? "Stop waiting" : "Cancel",
               v.busy && (v.op != "update" || v.cancellable) && !v.cancelling, {S(120), 0}))
        w_.cancel();

    if (ImGui::BeginPopupModal("start update?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        std::string t = trim(target_);
        ImGui::Text("Update %s to %s with %s?", t.c_str(), v.image ? v.image->version.str().c_str() : "?",
                    modes[mode_]);
        if (w_.is_hub_link(t))
            ImGui::TextColored(YELLOW, "This is the hub the main window is connected to: its link is closed for the "
                                       "update\nand opened again afterwards. A running command stops.");
        ImGui::TextDisabled("Keep the board powered and in range until it is done (about 30-90 s for 190 KB).");
        if (ImGui::Button("Start", {S(120), 0})) {
            w_.update(t, static_cast<OtaMode>(mode_));
            log_seen_ = 0;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {S(120), 0})) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }

    // Steps and progress.
    if (v.updating || (v.op == "update" && !v.result.empty())) {
        const OtaStep steps[] = {OtaStep::Connect, OtaStep::Upload, OtaStep::Mark,   OtaStep::Reset,
                                 OtaStep::Restart, OtaStep::Verify, OtaStep::Confirm, OtaStep::Done};
        for (size_t i = 0; i < std::size(steps); ++i) {
            if (i) {
                ImGui::SameLine();
                ImGui::TextDisabled(">");
                ImGui::SameLine();
            }
            OtaStep st = steps[i];
            bool past = v.step > st || (!v.updating && v.result_ok);
            bool now_ = v.step == st && v.updating;
            ImVec4 c = now_ ? YELLOW : past ? GREEN : GREY;
            ImGui::TextColored(c, "%s", step_name(st));
        }
        float frac = v.total ? static_cast<float>(v.done) / static_cast<float>(v.total) : 0.f;
        std::string over = std::format("{:.0f}%  {} / {}", frac * 100, bytes_text(v.done), bytes_text(v.total));
        if (v.rate > 0 && v.done < v.total)
            over += std::format("   {:.1f} kB/s, {:.0f} s left", v.rate / 1024.0,
                                static_cast<double>(v.total - v.done) / v.rate);
        ImGui::ProgressBar(frac, {-1, 0}, over.c_str());
    }
    if (!v.result.empty()) ImGui::TextColored(v.result_ok ? GREEN : RED, "%s", v.result.c_str());
    else if (v.busy) ImGui::TextColored(YELLOW, "%s ...", v.op.c_str());

    // The log of the last operations.
    ImGui::BeginChild("otalog", {0, 0}, ImGuiChildFlags_Borders);
    for (auto& l : v.log) {
        if (starts_with(l, "error:"))
            ImGui::TextColored(RED, "%s", l.c_str());
        else if (starts_with(l, "warning:"))
            ImGui::TextColored(YELLOW, "%s", l.c_str());
        else
            ImGui::TextUnformatted(l.c_str());
    }
    if (v.log.size() != log_seen_) {
        log_seen_ = v.log.size();
        ImGui::SetScrollHereY(1.0f);
    }
    ImGui::EndChild();
}

}  // namespace ist::gui
