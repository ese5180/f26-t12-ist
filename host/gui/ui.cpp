#include "ui.hpp"

#include "ota_window.hpp"

#include <algorithm>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <format>

#include "imgui.h"
#include "misc/cpp/imgui_stdlib.h"

extern "C" __declspec(dllimport) int __stdcall MessageBeep(unsigned int type);

namespace ist::gui {

namespace {

ImFont* g_mono = nullptr;
float g_scale = 1.0f;

// ---- colours ----
const ImU32 C_HUB = IM_COL32(236, 178, 46, 255);
const ImU32 C_ANCHOR = IM_COL32(74, 144, 226, 255);
const ImU32 C_TAG = IM_COL32(239, 83, 80, 255);
const ImU32 C_RAW = IM_COL32(200, 200, 200, 200);
const ImU32 C_OFF = IM_COL32(130, 130, 130, 255);
const ImU32 C_GRID = IM_COL32(255, 255, 255, 22);
const ImU32 C_GRID_MAJOR = IM_COL32(255, 255, 255, 48);
const ImU32 C_X = IM_COL32(230, 90, 90, 255);
const ImU32 C_Y = IM_COL32(110, 200, 110, 255);
const ImU32 C_Z = IM_COL32(100, 150, 255, 255);
const ImVec4 V_GREEN{0.36f, 0.80f, 0.42f, 1};
const ImVec4 V_YELLOW{0.95f, 0.78f, 0.30f, 1};
const ImVec4 V_GREY{0.55f, 0.55f, 0.55f, 1};
const ImVec4 V_RED{0.95f, 0.42f, 0.40f, 1};
const ImVec4 V_CMD{0.55f, 0.75f, 1.00f, 1};
const ImVec4 V_HUBLINE{0.62f, 0.62f, 0.62f, 1};

float S(float v) { return v * g_scale; }

ImU32 role_colour(const std::string& role) {
    if (role == "hub") return C_HUB;
    if (role == "anchor") return C_ANCHOR;
    if (role == "tag") return C_TAG;
    return C_OFF;
}

ImU32 with_alpha(ImU32 c, int a) { return (c & 0x00FFFFFFu) | (static_cast<ImU32>(a) << 24); }

ImVec2 V(P2 p) { return {static_cast<float>(p.x), static_cast<float>(p.y)}; }

std::string fmt_ago(double t) {
    if (t <= 0) return "never";
    double d = now() - t;
    if (d < 0) d = 0;
    if (d < 60) return std::format("{:.0f} s ago", d);
    if (d < 3600) return std::format("{:.0f} min ago", d / 60);
    if (d < 86400) return std::format("{:.1f} h ago", d / 3600);
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_s(&tm, &tt);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

std::string fmt_time(double t) {
    if (t <= 0) return "-";
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_s(&tm, &tt);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S", &tm);
    return buf;
}

std::string num(double v) {
    std::string s = std::format("{:.3f}", v);
    while (!s.empty() && s.back() == '0') s.pop_back();
    if (!s.empty() && s.back() == '.') s.pop_back();
    return s == "-0" ? "0" : s;
}

// ---- device status ----

enum class Live { Online, Identified, Offline };

const double HEARD_RECENT = 30.0;  // seconds

int roster_addr(const Snapshot& s, const std::string& hwid) {
    for (auto& b : s.roster)
        if (b.hwid == hwid) return b.addr;
    return -1;
}

Live live_state(const Snapshot& s, const DeviceRecord& r) {
    if (!s.connected) return Live::Offline;
    if (r.role == "hub" && r.hwid == s.hub_hwid) return Live::Online;
    int a = roster_addr(s, r.hwid);
    if (a < 0) return Live::Offline;
    auto it = s.heard.find(a);
    if (it != s.heard.end() && now() - it->second < HEARD_RECENT) return Live::Online;
    return Live::Identified;
}

ImVec4 live_colour(Live l) {
    switch (l) {
        case Live::Online: return V_GREEN;
        case Live::Identified: return V_YELLOW;
        default: return V_GREY;
    }
}

const char* live_name(Live l) {
    switch (l) {
        case Live::Online: return "online";
        case Live::Identified: return "identified";
        default: return "offline";
    }
}

std::string power_status(const Snapshot& s, const DeviceRecord& r) {
    Live l = live_state(s, r);
    std::string src = r.power() == PowerSource::External  ? "External"
                      : r.power() == PowerSource::Battery ? "Battery"
                                                          : "Unknown";
    if (auto a = s.asleep.find(r.addr); a != s.asleep.end() && a->second && r.role != "hub")
        return src + " - asleep (wakes at the next Track or scan)";
    if (l == Live::Online && r.role == "hub") return src + " - on (link up)";
    if (l == Live::Online) {
        int a = roster_addr(s, r.hwid);
        return src + " - on (heard " + fmt_ago(s.heard.at(a)) + ")";
    }
    if (l == Live::Identified) return src + " - on at the last scan";
    return src + " - off or out of range";
}

void dot(ImVec4 c) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled({p.x + h * 0.4f, p.y + h * 0.55f}, h * 0.3f,
                                                ImGui::ColorConvertFloat4ToU32(c));
    ImGui::Dummy({h * 0.85f, h});
}

void help_marker(const char* text) {
    ImGui::SameLine();
    ImGui::TextDisabled("(?)");
    if (ImGui::BeginItemTooltip()) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 30.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::EndTooltip();
    }
}

// The capture chime: the Windows message beep, and the only place that makes a
// sound. A refusal sounds different.
void chime(bool recorded) {
    MessageBeep(recorded ? 0x40u /* MB_ICONASTERISK */ : 0x10u /* MB_ICONHAND */);
}

const ImU32 C_TARGET = IM_COL32(64, 200, 220, 255);   // a mark's box, not yet reached
const ImU32 C_ONMARK = IM_COL32(90, 220, 110, 255);   // ... with its tag on it
const ImU32 C_PIN = IM_COL32(255, 90, 220, 255);      // a captured point: magenta, nothing else is

bool section(const char* title, bool open = true) {
    return ImGui::CollapsingHeader(title, open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
}

// A button that is greyed out (and does nothing) when `enabled` is false.
bool button(const char* label, bool enabled, ImVec2 size = {0, 0}) {
    ImGui::BeginDisabled(!enabled);
    bool r = ImGui::Button(label, size);
    ImGui::EndDisabled();
    return r;
}

// A bar between two panes, dragged to move the split: how far the mouse moved
// along it this frame (pixels, 0 when not dragged). Double-click sets *reset.
float splitter(const char* id, bool vertical, ImVec2 size, bool* reset) {
    ImGui::InvisibleButton(id, size);
    bool hov = ImGui::IsItemHovered(), act = ImGui::IsItemActive();
    if (hov || act) ImGui::SetMouseCursor(vertical ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS);
    if (hov && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) *reset = true;
    if (hov || act) {
        // A visible grip only under the mouse: the panes keep their plain look otherwise.
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        ImU32 col = ImGui::GetColorU32(act ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered);
        float t = S(2);
        if (vertical) {
            float x = (a.x + b.x) / 2;
            ImGui::GetWindowDrawList()->AddRectFilled({x - t / 2, a.y}, {x + t / 2, b.y}, col);
        } else {
            float y = (a.y + b.y) / 2;
            ImGui::GetWindowDrawList()->AddRectFilled({a.x, y - t / 2}, {b.x, y + t / 2}, col);
        }
    }
    if (!act) return 0;
    return vertical ? ImGui::GetIO().MouseDelta.x : ImGui::GetIO().MouseDelta.y;
}

int history_cb(ImGuiInputTextCallbackData* d) {
    auto* app = static_cast<std::pair<std::vector<std::string>*, int*>*>(d->UserData);
    auto& hist = *app->first;
    int& pos = *app->second;
    if (hist.empty()) return 0;
    int prev = pos;
    if (d->EventKey == ImGuiKey_UpArrow) {
        pos = pos < 0 ? static_cast<int>(hist.size()) - 1 : std::max(0, pos - 1);
    } else if (d->EventKey == ImGuiKey_DownArrow) {
        if (pos >= 0 && ++pos >= static_cast<int>(hist.size())) pos = -1;
    }
    if (prev != pos) {
        d->DeleteChars(0, d->BufTextLen);
        if (pos >= 0) d->InsertChars(0, hist[static_cast<size_t>(pos)].c_str());
    }
    return 0;
}

}  // namespace

// --------------------------------------------------------------------------
// style
// --------------------------------------------------------------------------

float ui_scale() { return g_scale; }

void setup_style(float scale) {
    g_scale = scale;
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();
    float px = std::round(17.0f * scale);
    const char* sans[] = {"C:\\Windows\\Fonts\\segoeui.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                          "/usr/share/fonts/TTF/DejaVuSans.ttf", "/System/Library/Fonts/Helvetica.ttc"};
    const char* mono[] = {"C:\\Windows\\Fonts\\consola.ttf", "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
                          "/usr/share/fonts/TTF/DejaVuSansMono.ttf", "/System/Library/Fonts/Menlo.ttc"};
    ImFont* main = nullptr;
    for (auto p : sans)
        if (std::filesystem::exists(p) && (main = io.Fonts->AddFontFromFileTTF(p, px))) break;
    if (!main) {
        ImFontConfig cfg;
        cfg.SizePixels = std::round(13.0f * scale);
        io.Fonts->AddFontDefault(&cfg);
    }
    g_mono = nullptr;
    for (auto p : mono)
        if (std::filesystem::exists(p) && (g_mono = io.Fonts->AddFontFromFileTTF(p, std::round(15.0f * scale))))
            break;

    ImGui::StyleColorsDark();
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0;
    st.ChildRounding = 4;
    st.FrameRounding = 4;
    st.GrabRounding = 4;
    st.PopupRounding = 4;
    st.TabRounding = 4;
    st.FramePadding = {8, 4};
    st.ItemSpacing = {8, 6};
    st.CellPadding = {6, 3};
    st.ScrollbarSize = 14;
    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg] = {0.105f, 0.115f, 0.13f, 1};
    c[ImGuiCol_ChildBg] = {0.085f, 0.093f, 0.105f, 1};
    c[ImGuiCol_Header] = {0.20f, 0.30f, 0.45f, 0.70f};
    c[ImGuiCol_HeaderHovered] = {0.25f, 0.38f, 0.56f, 0.85f};
    c[ImGuiCol_HeaderActive] = {0.28f, 0.42f, 0.62f, 1};
    c[ImGuiCol_Button] = {0.20f, 0.30f, 0.45f, 0.80f};
    c[ImGuiCol_ButtonHovered] = {0.27f, 0.41f, 0.60f, 1};
    c[ImGuiCol_ButtonActive] = {0.31f, 0.47f, 0.68f, 1};
    c[ImGuiCol_FrameBg] = {0.21f, 0.23f, 0.27f, 1};
    c[ImGuiCol_FrameBgHovered] = {0.27f, 0.31f, 0.37f, 1};
    c[ImGuiCol_CheckMark] = {0.45f, 0.70f, 1.00f, 1};
    c[ImGuiCol_TitleBgActive] = {0.16f, 0.22f, 0.32f, 1};
    st.ScaleAllSizes(scale);
}

// --------------------------------------------------------------------------
// app
// --------------------------------------------------------------------------

App::App(GuiOptions opts) : opts_(std::move(opts)) {
    ctl_ = std::make_unique<Controller>(opts_.out);
    ota_ = std::make_unique<OtaWindow>(*ctl_, opts_.open_file);
    ota_->open = opts_.ota;
    t0_ = now();
    ctl_->log().add(LogLine::Kind::Out, "istgui: the window of istcal. Connect to the hub at the top; type `help` here "
                                        "for the console commands.");
    if (opts_.link) {
        link_kind_ = opts_.link->kind == LinkSpec::Kind::Ble ? 0 : opts_.link->kind == LinkSpec::Kind::Usb ? 1 : 2;
        if (link_kind_ == 0) ble_name_ = opts_.link->target;
        if (link_kind_ == 1) port_ = opts_.link->target;
        if (link_kind_ == 2) sim_ = opts_.link->target;
        ctl_->connect(*opts_.link);
        if (opts_.demo) {
            bool raised = opts_.link->kind == LinkSpec::Kind::Sim && opts_.link->target.find("3d") != std::string::npos;
            run(raised ? "field --rounds 20 --layout 3d" : "field --rounds 20");
            run("track");
            demo_queued_ = true;
        }
    }
    try {
        for (auto& p : list_serial_ports()) ports_.push_back(p.device);
    } catch (...) {
    }
}

App::~App() = default;

bool App::screenshot_due() {
    if (opts_.screenshot.empty() || shot_taken_) return false;
    if (now() - t0_ < opts_.after) return false;
    shot_taken_ = true;
    return true;
}

void App::screenshot_done(bool ok, const std::string& why) {
    if (!ok) error_line("screenshot: " + why);
    quit_ = true;
}

void App::run(const std::string& line) {
    if (!ctl_->command(line)) return;
    history_.push_back(line);
    hist_pos_ = -1;
    scroll_bottom_ = true;
}

std::optional<double> App::tolerance_input(const std::string& key, double current_m, float width) {
    ImGui::PushID(key.c_str());
    const float cur = static_cast<float>(current_m * 100);
    auto it = tol_buf_.find(key);
    float cm = it != tol_buf_.end() ? it->second : cur;
    ImGui::SetNextItemWidth(width);
    bool changed = ImGui::InputFloat("##tol", &cm, 1.0f, 5.0f, "%.0f cm");
    bool active = ImGui::IsItemActive();
    ImGui::PopID();
    // Held while typed or stepped, written once the field lets go: one save per edit, not per keystroke.
    if (changed || active) tol_buf_[key] = cm;
    if (active) return std::nullopt;
    it = tol_buf_.find(key);
    if (it == tol_buf_.end()) return std::nullopt;
    float v = std::clamp(it->second, static_cast<float>(MIN_TOLERANCE_M * 100), 500.0f);
    tol_buf_.erase(it);
    if (std::abs(v - cur) < 0.05f) return std::nullopt;
    return v / 100.0;
}

std::string App::display_name(const Snapshot& s, int addr) const {
    for (auto& b : s.roster) {
        if (b.addr != addr) continue;
        for (auto& d : s.devices)
            if (d.hwid == b.hwid && !d.label.empty()) return d.label;
        return b.name;
    }
    for (auto& d : s.devices)
        if (d.addr == addr) return d.display();
    return hex4(addr);
}

void App::frame() {
    Snapshot s = ctl_->snapshot();
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {S(8), S(8)});
    ImGui::Begin("istgui", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImGui::PopStyleVar();

    toolbar(s);
    ImGui::Separator();

    // Five panes: controls | map over console | devices over tags. Every split
    // is a bar the mouse drags (double-click: back to the default); each pane
    // keeps a minimum, the window's size wins over the stored split.
    const ImVec2 o = ImGui::GetCursorScreenPos();
    const float avail_w = ImGui::GetContentRegionAvail().x;
    const float avail_h = ImGui::GetContentRegionAvail().y;
    const float bar = std::max(S(6), ImGui::GetStyle().ItemSpacing.x);
    const float min_side = S(200), min_mid = S(260), min_h = S(80);
    const float room = std::max(avail_w - 2 * bar, 2 * min_side + min_mid);
    float left_w = std::clamp(S(left_w_), min_side, std::max(min_side, room - S(right_w_) - min_mid));
    float right_w = std::clamp(S(right_w_), min_side, std::max(min_side, room - left_w - min_mid));
    float mid_w = std::max(min_mid, room - left_w - right_w);
    auto split_h = [&](float frac) {  // the lower pane's height in a column
        return std::clamp(avail_h * frac, min_h, std::max(min_h, avail_h - bar - min_h));
    };
    const float console_h = split_h(console_frac_), tags_h = split_h(tags_frac_);
    const float x1 = o.x + left_w + bar, x2 = x1 + mid_w, x3 = x2 + bar;
    bool reset = false;

    ImGui::SetCursorScreenPos(o);
    ImGui::BeginChild("controls", {left_w, avail_h}, ImGuiChildFlags_Borders);
    controls(s);
    ImGui::EndChild();
    ImGui::SetCursorScreenPos({o.x + left_w, o.y});
    if (float d = splitter("##split_left", true, {bar, avail_h}, &reset)) left_w_ = (left_w + d) / S(1);
    if (reset) left_w_ = LEFT_W_DEFAULT, reset = false;

    ImGui::SetCursorScreenPos({x1, o.y});
    ImGui::BeginChild("map", {mid_w, avail_h - console_h - bar}, ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    map(s);
    ImGui::EndChild();
    ImGui::SetCursorScreenPos({x1, o.y + avail_h - console_h - bar});
    if (float d = splitter("##split_console", false, {mid_w, bar}, &reset)) console_frac_ = (console_h - d) / avail_h;
    if (reset) console_frac_ = CONSOLE_FRAC_DEFAULT, reset = false;
    ImGui::SetCursorScreenPos({x1, o.y + avail_h - console_h});
    ImGui::BeginChild("console", {mid_w, console_h}, ImGuiChildFlags_Borders);
    console(s);
    ImGui::EndChild();

    ImGui::SetCursorScreenPos({x2, o.y});
    if (float d = splitter("##split_right", true, {bar, avail_h}, &reset)) right_w_ = (right_w - d) / S(1);
    if (reset) right_w_ = RIGHT_W_DEFAULT, reset = false;

    ImGui::SetCursorScreenPos({x3, o.y});
    ImGui::BeginChild("devices", {right_w, avail_h - tags_h - bar}, ImGuiChildFlags_Borders);
    devices(s);
    ImGui::EndChild();
    ImGui::SetCursorScreenPos({x3, o.y + avail_h - tags_h - bar});
    if (float d = splitter("##split_tags", false, {right_w, bar}, &reset)) tags_frac_ = (tags_h - d) / avail_h;
    if (reset) tags_frac_ = TAGS_FRAC_DEFAULT, reset = false;
    ImGui::SetCursorScreenPos({x3, o.y + avail_h - tags_h});
    ImGui::BeginChild("tags", {right_w, tags_h}, ImGuiChildFlags_Borders);
    tags(s);
    ImGui::EndChild();

    ImGui::End();
    capture_banner(s);
    ota_->frame(s, link_kind_ == 2);
}

// --------------------------------------------------------------------------
// toolbar: the connection
// --------------------------------------------------------------------------

void App::toolbar(const Snapshot& s) {
    bool idle_link = !s.connected && !s.connecting;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Hub link");
    ImGui::SameLine();
    ImGui::BeginDisabled(!idle_link);
    ImGui::RadioButton("Bluetooth", &link_kind_, 0);
    ImGui::SameLine();
    ImGui::RadioButton("USB", &link_kind_, 1);
    ImGui::SameLine();
    ImGui::RadioButton("Simulator", &link_kind_, 2);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(S(190));
    if (link_kind_ == 0) {
        ImGui::InputTextWithHint("##ble", "name or address", &ble_name_);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("Advertised name (ist-hub) or Bluetooth address of the hub.\n"
                                   "Disconnect phones first: the hub serves one connection at a time.");
            ImGui::EndTooltip();
        }
    } else if (link_kind_ == 1) {
        std::string preview = port_.empty() ? "find the hub" : port_;
        if (ImGui::BeginCombo("##port", preview.c_str())) {
            if (ImGui::Selectable("find the hub", port_.empty())) port_.clear();
            for (auto& p : ports_)
                if (ImGui::Selectable(p.c_str(), p == port_)) port_ = p;
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Refresh ports")) {
            ports_.clear();
            try {
                for (auto& p : list_serial_ports()) ports_.push_back(p.device);
            } catch (...) {
            }
        }
    } else {
        ImGui::InputTextWithHint("##sim", "anchors,tags", &sim_);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("No hardware: a simulated hub with ANCHORS,TAGS boards.\n"
                                   "All boards flat: 1,1 tracks along a line, 2,1 and 3,1 in a plane.\n"
                                   "3,1,3d raises the third anchor, to track in space.");
            ImGui::EndTooltip();
        }
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (idle_link) {
        if (ImGui::Button("Connect", {S(110), 0})) {
            LinkSpec spec;
            spec.kind = link_kind_ == 0 ? LinkSpec::Kind::Ble : link_kind_ == 1 ? LinkSpec::Kind::Usb : LinkSpec::Kind::Sim;
            spec.target = link_kind_ == 0 ? trim(ble_name_) : link_kind_ == 1 ? port_ : trim(sim_);
            if (opts_.link) {
                spec.seed = opts_.link->seed;
                spec.fast = opts_.link->fast;
            }
            ctl_->connect(spec);
        }
    } else if (ImGui::Button(s.connecting ? "Cancel" : "Disconnect", {S(110), 0})) {
        ctl_->disconnect();
    }

    ImGui::SameLine(0, S(24));
    if (s.connecting) {
        dot(V_YELLOW);
        ImGui::SameLine();
        ImGui::TextUnformatted("connecting ...");
    } else if (s.connected) {
        dot(V_GREEN);
        ImGui::SameLine();
        ImGui::Text("%s: %s", s.link_name.c_str(), s.link_text.c_str());
        ImGui::SameLine(0, S(18));
        std::string mode = s.mode.empty() ? "?" : s.mode[0];
        ImGui::TextDisabled("hub mode");
        ImGui::SameLine();
        ImGui::TextColored(mode == "idle" ? V_HUBLINE : V_GREEN, "%s", mode.c_str());
        if (s.mode.size() >= 4) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%sD, %s anchor(s), %s tag(s))", s.mode[1].c_str(), s.mode[2].c_str(),
                                s.mode[3].c_str());
        }
    } else {
        dot(s.last_error.empty() ? V_GREY : V_RED);
        ImGui::SameLine();
        if (s.last_error.empty())
            ImGui::TextDisabled("not connected");
        else
            ImGui::TextColored(V_RED, "%s", s.last_error.c_str());
    }
    if (s.busy) {
        ImGui::SameLine(0, S(18));
        ImGui::TextColored(V_YELLOW, "running: %s", s.job.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) ctl_->stop();
    }
    // Firmware update, at the right end.
    const char* ota_label = "Firmware update ...";
    float w = ImGui::CalcTextSize(ota_label).x + 2 * ImGui::GetStyle().FramePadding.x;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - w));
    if (ImGui::Button(ota_label)) ota_->open = !ota_->open;
    if (ImGui::BeginItemTooltip()) {
        ImGui::TextUnformatted("Update a board's firmware over Bluetooth (OTA), from a file or nRF Cloud,\n"
                               "like nRF Connect Device Manager.");
        ImGui::EndTooltip();
    }
}

// --------------------------------------------------------------------------
// controls: the commands
// --------------------------------------------------------------------------

void App::controls(const Snapshot& s) {
    bool ready = s.connected && !s.busy;
    float full = ImGui::GetContentRegionAvail().x;
    float half = (full - ImGui::GetStyle().ItemSpacing.x) / 2;

    // The hub, then the anchors by address (the frame order), then the tags.
    std::vector<const Board*> fixed, anchors, tagsv, all;
    for (auto& b : s.roster) {
        if (b.role == "hub") fixed.push_back(&b);
        if (b.role == "anchor") anchors.push_back(&b);
        if (b.role == "tag") tagsv.push_back(&b);
    }
    auto by_addr = [](auto a, auto b) { return a->addr < b->addr; };
    std::stable_sort(anchors.begin(), anchors.end(), by_addr);
    std::stable_sort(tagsv.begin(), tagsv.end(), by_addr);
    fixed.insert(fixed.end(), anchors.begin(), anchors.end());
    all = fixed;
    all.insert(all.end(), tagsv.begin(), tagsv.end());
    auto label_of = [&](const Board* b) { return display_name(s, b->addr); };

    // ---- the big two ----
    {
        bool stoppable = s.busy;
        ImGui::PushStyleColor(ImGuiCol_Button, stoppable ? ImVec4{0.62f, 0.20f, 0.20f, 1} : ImVec4{0.30f, 0.20f, 0.20f, 1});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.75f, 0.26f, 0.26f, 1});
        if (button("Stop", stoppable, {half, S(34)})) ctl_->stop();
        ImGui::PopStyleColor(2);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("Stops the running command, like Ctrl+C in the terminal.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, {0.18f, 0.48f, 0.30f, 1});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, {0.22f, 0.58f, 0.36f, 1});
        if (button("Track", ready, {half, S(34)})) {
            std::string l = std::format("track --cal {}", cal_ == 0 ? "on" : cal_ == 1 ? "off" : "both");
            if (seconds_ > 0) l += " --seconds " + num(seconds_);
            if (tag_z_ != 0) l += " --tag-z " + num(tag_z_);
            if (no_ekf_) l += " --no-ekf";
            if (push_) l += " --push";
            if (manual_)
                for (auto b : fixed) {
                    auto& p = manual_pos_[b->name];
                    l += std::format(" --anchor {}={},{},{}", b->name, num(p[0]), num(p[1]), num(p[2]));
                }
            if (!trim(track_extra_).empty()) l += " " + trim(track_extra_);
            run(l);
        }
        ImGui::PopStyleColor(2);
    }

    scenes(s);

    // ---- low power ----
    if (section("Low power")) {
        // One row per switch: [On] [Off], the current setting lit up.
        enum Switch { Anchors, Tags, Idle };
        auto row = [&](const char* label, Switch which, std::optional<bool> cur) {
            ImGui::PushID(label);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::SameLine(S(70));
            float w = (full - S(70) - ImGui::GetStyle().ItemSpacing.x) / 2;
            for (int on = 1; on >= 0; --on) {
                bool lit = cur && *cur == (on == 1);
                if (lit) {
                    ImGui::PushStyleColor(ImGuiCol_Button, on ? ImVec4{0.18f, 0.48f, 0.30f, 1}
                                                              : ImVec4{0.45f, 0.38f, 0.18f, 1});
                    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? ImVec4{0.22f, 0.58f, 0.36f, 1}
                                                                     : ImVec4{0.55f, 0.46f, 0.22f, 1});
                }
                if (button(on ? "On" : "Off", s.connected, {w, 0}))
                    lp_msg_ = which == Idle ? ctl_->set_idle_sleep(on == 1, idle_ms_)
                                            : ctl_->set_low_power(which == Tags, on == 1, anchor_sync_s_ * 1000);
                if (lit) ImGui::PopStyleColor(2);
                if (on) ImGui::SameLine();
            }
            ImGui::PopID();
        };
        std::optional<bool> an, tg;
        if (s.hub_lp) {
            an = s.hub_lp->anchors;
            if (s.hub_lp->has_tags) tg = s.hub_lp->tags;
        }
        std::optional<bool> id;
        if (s.hub_idle) id = s.hub_idle->on;
        row("Anchors", Anchors, an);
        row("Tags", Tags, tg);
        row("Idle sleep", Idle, id);
        ImGui::SetNextItemWidth(S(90));
        ImGui::InputInt("anchor re-sync (s)", &anchor_sync_s_);
        anchor_sync_s_ = std::clamp(anchor_sync_s_, 1, 600);
        ImGui::SetNextItemWidth(S(90));
        ImGui::InputInt("idle listen interval (ms)", &idle_ms_, 100, 1000);
        idle_ms_ = std::clamp(idle_ms_, 100, 10000);
        help_marker("Anchors: while tracking they keep their radio asleep and receive only in the tag slots the hub "
                    "schedules, re-syncing to the hub every few seconds (sent with Anchors On). Tags: their radio "
                    "sleeps between polls. Both apply while tracking runs too, and the hub keeps them until it "
                    "restarts (then both are on). Needs dwm1001_twr 1.5.0 or later on the boards.\n\n"
                    "Idle sleep: when tracking stops, the anchors and tags sleep and listen for the hub once per "
                    "interval; Track wakes them first (up to one interval's delay). The hub stores it. Needs "
                    "dwm1001_twr 1.7 or later.");
        if (button("Read from hub", s.connected && !s.busy, {full - S(30), 0})) ctl_->query_low_power();
        if (!s.connected)
            ImGui::TextDisabled("connect to the hub first");
        else if (!s.hub_lp)
            ImGui::TextDisabled("the hub has not reported its settings yet");
        else
            ImGui::TextDisabled("hub: anchors %s, tags %s, idle sleep %s", s.hub_lp->anchors ? "on" : "off",
                                !s.hub_lp->has_tags ? "(no switch in this firmware)" : s.hub_lp->tags ? "on" : "off",
                                !s.hub_idle ? "(not in this firmware)"
                                : s.hub_idle->on ? std::format("on, every {} ms", s.hub_idle->interval_ms).c_str()
                                                 : "off");
        if (!lp_msg_.empty()) ImGui::TextWrapped("%s", lp_msg_.c_str());
    }

    // ---- hub ----
    if (section("Hub")) {
        float third = (full - 2 * ImGui::GetStyle().ItemSpacing.x) / 3;
        if (button("Scan", ready, {third, 0})) run(std::format("scan --rounds {}", scan_rounds_));
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("The hub identifies every anchor and tag in range.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (button("Status", ready, {third, 0})) run("status");
        ImGui::SameLine();
        if (button("Idle", ready, {third, 0})) run("idle");
        if (button("Send heartbeat to nRF Cloud", ready, {full - S(30), 0})) run("heartbeat");
        help_marker("The hub captures a Memfault heartbeat now (power, tracking, ranges, position, "
                    "calibration) instead of waiting for the hourly one. Over Bluetooth this program then "
                    "collects it through the Memfault diagnostic service and uploads it to nRF Cloud, as "
                    "the nRF Connect Device Manager app would. Over USB it only captures it; the next "
                    "Bluetooth gateway uploads it. Needs hub firmware 1.4.0 or later.");
        ImGui::SetNextItemWidth(S(110));
        ImGui::InputInt("scan rounds", &scan_rounds_);
        scan_rounds_ = std::clamp(scan_rounds_, 1, 20);
        if (ImGui::Checkbox("Show every hub line (verbose)", &verbose_)) run(verbose_ ? "verbose on" : "verbose off");
        if (!s.roster.empty()) {
            int na = 0, nt = 0;
            for (auto& b : s.roster) {
                na += b.role == "anchor";
                nt += b.role == "tag";
            }
            int dim = max_dim(na);
            ImGui::TextDisabled("%d anchor(s), %d tag(s): %s", na, nt,
                                dim == 1   ? "tracking along a line (1D)"
                                : dim == 2 ? "tracking in a plane (2D)"
                                : dim == 3 ? "tracking in space (3D)"
                                           : "an anchor is needed");
        } else if (s.connected) {
            ImGui::TextDisabled("no boards identified yet: Scan");
        }
    }

    // ---- tracking ----
    if (section("Tracking")) {
        ImGui::TextUnformatted("Calibration corrections");
        ImGui::RadioButton("on", &cal_, 0);
        ImGui::SameLine();
        ImGui::RadioButton("off", &cal_, 1);
        ImGui::SameLine();
        if (ImGui::RadioButton("both", &cal_, 2)) show_raw_ = true;
        help_marker("on: ranges with the stored antenna delays (normal).\noff: as an uncalibrated system would "
                    "report.\nboth: side by side; the map then also shows the uncorrected position.");
        ImGui::SetNextItemWidth(S(110));
        ImGui::InputFloat("seconds (0: until Stop)", &seconds_, 5, 30, "%.0f");
        seconds_ = std::max(0.0f, seconds_);
        ImGui::SetNextItemWidth(S(110));
        ImGui::InputFloat("tag height (m)", &tag_z_, 0.1f, 0.5f, "%.2f");
        help_marker("2D: the tag's fixed height. 3D: the starting value.");
        ImGui::Checkbox("no filter (independent fixes)", &no_ekf_);
        ImGui::Checkbox("push positions to the tags", &push_);
        help_marker("Sends each tag its position, which it reports to nRF Cloud (--push).");
        ImGui::Checkbox("tape-measured fixed-board positions", &manual_);
        help_marker("Track with positions you measured, instead of the field calibration (--anchor). The hub is "
                    "the origin, the first anchor on +x.");
        if (manual_) {
            if (fixed.empty()) ImGui::TextDisabled("scan first");
            if (ImGui::BeginTable("manual", 4, ImGuiTableFlags_SizingStretchSame)) {
                for (auto b : fixed) {
                    ImGui::PushID(b->name.c_str());
                    auto it = manual_pos_.find(b->name);
                    if (it == manual_pos_.end()) {
                        std::array<float, 3> init{0, 0, 0};
                        if (auto f = s.fixed.find(b->addr); f != s.fixed.end())
                            init = {static_cast<float>(f->second[0]), static_cast<float>(f->second[1]),
                                    static_cast<float>(f->second[2])};
                        it = manual_pos_.emplace(b->name, init).first;
                    }
                    ImGui::TableNextColumn();
                    ImGui::AlignTextToFramePadding();
                    ImGui::TextUnformatted(label_of(b).c_str());
                    for (int i = 0; i < 3; ++i) {
                        ImGui::TableNextColumn();
                        ImGui::SetNextItemWidth(-1);
                        ImGui::PushID(i);
                        ImGui::InputFloat("##v", &it->second[static_cast<size_t>(i)], 0, 0, "%.3f");
                        ImGui::PopID();
                    }
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##trackx", "more options, e.g. --tags tag1 --dim 2", &track_extra_);
    }

    // ---- bench ----
    if (section("Bench calibration (antenna delays)", false)) {
        ImGui::TextWrapped(
            "Once per set of boards, before the field step.\n"
            "1. Lay a tape measure on the floor or a long table; the hub goes flat at the 0 mark.\n"
            "2. Put the other boards flat at marks about 1 m apart, every other one 0.5 m to the left of the "
            "tape, so that no board lies between two others.\n"
            "3. All boards the same way up, as they will lie in the field.\n"
            "4. Tick every board and enter its mark (along) and its offset to the left (0 or 0.5).\n"
            "5. Run. The table it prints should show 'after' within about 2 cm of 'tape'.");
        if (all.empty()) ImGui::TextDisabled("scan first");
        if (!all.empty() && ImGui::BeginTable("bench", 3, ImGuiTableFlags_SizingStretchProp)) {
            ImGui::TableSetupColumn("board", ImGuiTableColumnFlags_WidthStretch, 1.6f);
            ImGui::TableSetupColumn("along (m)", ImGuiTableColumnFlags_WidthStretch, 1);
            ImGui::TableSetupColumn("left (m)", ImGuiTableColumnFlags_WidthStretch, 1);
            ImGui::TableHeadersRow();
            for (auto b : all) {
                ImGui::PushID(b->name.c_str());
                auto& e = bench_pos_[b->name];
                ImGui::TableNextColumn();
                ImGui::Checkbox(label_of(b).c_str(), &e.first);
                for (int i = 0; i < 2; ++i) {
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(!e.first);
                    ImGui::SetNextItemWidth(-1);
                    ImGui::PushID(i);
                    ImGui::InputFloat("##v", &e.second[static_cast<size_t>(i)], 0, 0, "%.3f");
                    ImGui::PopID();
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        int ticked = 0;
        for (auto b : all) ticked += bench_pos_[b->name].first ? 1 : 0;
        if (!all.empty() && ticked < 3)
            ImGui::TextColored({1.0f, 0.75f, 0.3f, 1.0f}, "Tick at least 3 boards (all of them is best).");
        ImGui::SetNextItemWidth(S(110));
        ImGui::InputInt("rounds##bench", &bench_rounds_, 10);
        bench_rounds_ = std::clamp(bench_rounds_, 1, 1000);
        ImGui::Checkbox("dry run (store nothing)##bench", &bench_dry_);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##benchx", "more options, e.g. --dist hub-anchor=2.000", &bench_extra_);
        if (button("Run bench calibration", ready && (ticked >= 2 || !trim(bench_extra_).empty()), {full, 0})) {
            std::string l = std::format("bench --rounds {}", bench_rounds_);
            for (auto b : all) {
                auto& e = bench_pos_[b->name];
                if (e.first) l += std::format(" --pos {}={},{}", b->name, num(e.second[0]), num(e.second[1]));
            }
            if (bench_dry_) l += " --dry-run";
            if (!trim(bench_extra_).empty()) l += " " + trim(bench_extra_);
            run(l);
        }
        if (button("Clear stored delays", ready, {full, 0})) ImGui::OpenPopup("clear delays?");
        if (ImGui::BeginPopupModal("clear delays?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Remove the stored antenna delays from every identified board\n"
                                   "(back to the nominal value)?");
            if (ImGui::Button("Clear", {S(120), 0})) {
                run("bench --clear");
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", {S(120), 0})) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    // ---- field ----
    if (section("Field calibration (anchor positions)", false)) {
        ImGui::TextWrapped(
            "Put the hub and anchors where they will stay. The hub is the origin. Pick the anchor that sets "
            "the +x direction, and a second anchor anywhere off that line that sets which way +y is. Every "
            "pair of boards ranges the others; the layout follows from those distances alone.");
        ImGui::RadioButton("flat (all in one plane)", &field_layout_, 0);
        ImGui::SameLine();
        ImGui::RadioButton("3D (different heights)", &field_layout_, 1);
        help_marker("Flat: the hub and anchors lie on the floor, a table or one level; tags are tracked in 2D. "
                    "3D: anchors at different heights (three or more anchors), tags tracked in 3D.");
        // Default picks: the first two anchors by address.
        auto known = [&](const std::string& n) {
            for (auto b : anchors)
                if (b->name == n) return true;
            return false;
        };
        if (!known(field_x_)) field_x_ = anchors.empty() ? "" : anchors[0]->name;
        if (!known(field_y_) || field_y_ == field_x_) {
            field_y_.clear();
            for (auto b : anchors)
                if (b->name != field_x_) {
                    field_y_ = b->name;
                    break;
                }
        }
        auto pick = [&](const char* label, std::string& v, const std::string& other) {
            const Board* cur = nullptr;
            for (auto b : anchors)
                if (b->name == v) cur = b;
            ImGui::SetNextItemWidth(S(170));
            if (ImGui::BeginCombo(label, cur ? label_of(cur).c_str() : "-")) {
                for (auto b : anchors) {
                    if (b->name == other) continue;
                    if (ImGui::Selectable(label_of(b).c_str(), b->name == v)) v = b->name;
                }
                ImGui::EndCombo();
            }
        };
        if (anchors.empty()) ImGui::TextDisabled("scan first");
        pick("anchor on +x", field_x_, "");
        if (field_y_ == field_x_) field_y_.clear();
        if (anchors.size() >= 2) {
            pick("y anchor", field_y_, field_x_);
            help_marker("Any anchor off the hub-to-x-anchor line; it does not have to be on the y axis. The farther "
                        "from that line, the better the y direction is defined.");
            ImGui::TextUnformatted("the y anchor is:");
            ImGui::SameLine();
            ImGui::RadioButton("+y (left)", &field_side_, 0);
            ImGui::SameLine();
            ImGui::RadioButton("-y (right)", &field_side_, 1);
            help_marker("Stand at the hub facing the x anchor: +y is to your left, -y to your right.");
        }
        ImGui::SetNextItemWidth(S(110));
        ImGui::InputInt("rounds##field", &field_rounds_, 10);
        field_rounds_ = std::clamp(field_rounds_, 1, 1000);
        ImGui::Checkbox("fixed boards only (no tag check)", &field_fixed_only_);
        help_marker("Tags do not move the layout; a still tag in range gets a 'stood at' position as a check.");
        if (field_layout_ == 1) {
            ImGui::Checkbox("third anchor below the others", &field_flip_z_);
            ImGui::Checkbox("measured heights", &field_heights_);
            help_marker("Heights of the fixed boards in metres (--z). Heights for every fixed board give a level, "
                        "floor-aligned frame.");
            if (field_heights_) {
                if (fixed.empty()) ImGui::TextDisabled("scan first");
                for (auto b : fixed) {
                    ImGui::PushID(b->name.c_str());
                    ImGui::SetNextItemWidth(S(110));
                    ImGui::InputFloat(label_of(b).c_str(), &field_z_[b->name], 0.1f, 0.5f, "%.3f");
                    ImGui::PopID();
                }
            }
        }
        ImGui::Checkbox("dry run (store nothing)##field", &field_dry_);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##fieldx", "more options, e.g. --dist hub-anchor1=4.0", &field_extra_);
        if (button("Run field calibration", ready, {full, 0})) {
            std::string l = std::format("field --rounds {}", field_rounds_);
            if (field_layout_ == 1) l += " --layout 3d";
            if (!field_x_.empty()) l += " --x-anchor " + field_x_;
            if (!field_y_.empty()) l += " --y-anchor " + field_y_;
            if (field_side_ == 1) l += " --side -1";
            if (field_fixed_only_) l += " --fixed-only";
            if (field_layout_ == 1) {
                if (field_flip_z_) l += " --up -1";
                if (field_heights_)
                    for (auto b : fixed) l += std::format(" --z {}={}", b->name, num(field_z_[b->name]));
            }
            if (field_dry_) l += " --dry-run";
            if (!trim(field_extra_).empty()) l += " " + trim(field_extra_);
            run(l);
        }
        if (button("Clear stored positions", ready, {full, 0})) ImGui::OpenPopup("clear positions?");
        if (ImGui::BeginPopupModal("clear positions?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextUnformatted("Remove the stored positions from the hub and anchors,\nand the saved layout?");
            if (ImGui::Button("Clear", {S(120), 0})) {
                run("field --clear");
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::Button("Cancel", {S(120), 0})) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }

    // ---- ring ----
    if (section("Range check", false)) {
        ImGui::TextWrapped("Range every pair of boards and print the statistics (mean, spread, signal) "
                           "without solving anything.");
        ImGui::SetNextItemWidth(S(110));
        ImGui::InputInt("rounds##ring", &ring_rounds_, 10);
        ring_rounds_ = std::clamp(ring_rounds_, 1, 1000);
        if (button("Range all pairs", ready, {full, 0})) run(std::format("ring --rounds {}", ring_rounds_));
    }

    // ---- files ----
    if (section("Output", false)) {
        ImGui::TextWrapped("Logs and results: %s", (s.run_dir.empty() ? ctl_->out_dir() : s.run_dir).string().c_str());
        ImGui::TextWrapped("Device list: %s", (ctl_->out_dir() / "devices.json").string().c_str());
    }
}

// --------------------------------------------------------------------------
// map
// --------------------------------------------------------------------------

void App::map(const Snapshot& s) {
    // toolbar row
    if (ImGui::Button("Fit")) fit_ = true;
    ImGui::SameLine();
    if (ImGui::Button("Turn left")) view_.rotate(1);
    ImGui::SameLine();
    if (ImGui::Button("Turn right")) view_.rotate(-1);
    ImGui::SameLine();
    if (ImGui::Button("-")) {
        ImVec2 c = ImGui::GetWindowPos();
        ImVec2 sz = ImGui::GetWindowSize();
        view_.zoom(1 / 1.25, {c.x + sz.x / 2, c.y + sz.y / 2});
    }
    ImGui::SameLine();
    if (ImGui::Button("+")) {
        ImVec2 c = ImGui::GetWindowPos();
        ImVec2 sz = ImGui::GetWindowSize();
        view_.zoom(1.25, {c.x + sz.x / 2, c.y + sz.y / 2});
    }
    ImGui::SameLine(0, S(16));
    ImGui::Checkbox("grid", &show_grid_);
    ImGui::SameLine();
    ImGui::Checkbox("labels", &show_labels_);
    ImGui::SameLine();
    ImGui::Checkbox("trails", &show_trails_);
    ImGui::SameLine();
    ImGui::Checkbox("ranges", &show_rings_);
    ImGui::SameLine();
    ImGui::Checkbox("uncorrected", &show_raw_);
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear trails")) ctl_->clear_trails();

    ImVec2 lo = ImGui::GetCursorScreenPos();
    ImVec2 sz = ImGui::GetContentRegionAvail();
    sz.x = std::max(sz.x, 50.0f);
    sz.y = std::max(sz.y, 50.0f);
    ImVec2 hi{lo.x + sz.x, lo.y + sz.y};

    ImGui::InvisibleButton("canvas", sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight |
                                             ImGuiButtonFlags_MouseButtonMiddle);
    bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActive() && (ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2) ||
                                  ImGui::IsMouseDragging(ImGuiMouseButton_Right, 2) ||
                                  ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 2))) {
        view_.origin.x += io.MouseDelta.x;
        view_.origin.y += io.MouseDelta.y;
    }
    if (hovered && io.MouseWheel != 0)
        view_.zoom(std::pow(1.15, io.MouseWheel), {io.MousePos.x, io.MousePos.y});

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(lo, hi, true);
    draw_map(dl, lo, hi, s);
    dl->PopClipRect();
}

// The capture banner and its chime: large and high-contrast, for a few seconds, in another colour when
// refused. Drawn over the whole window from frame(), not inside the map, so a collapsed or hidden map
// pane still shows it and sounds it: the operator may not be looking at the window at all.
void App::capture_banner(const Snapshot& s) {
    if (!s.banner) return;
    const Banner& b = *s.banner;
    if (b.seq != chimed_) {
        chimed_ = b.seq;
        chime(b.ok);
    }
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* f = ImGui::GetFont();
    float size = ImGui::GetFontSize() * 1.6f;
    float maxw = vp->WorkSize.x * 0.6f;
    ImVec2 ts = f->CalcTextSizeA(size, maxw, maxw - S(24), b.text.c_str());
    ImVec2 p{vp->WorkPos.x + S(350), vp->WorkPos.y + S(80)};
    dl->AddRectFilled(p, {p.x + std::max(ts.x, S(120)) + S(24), p.y + ts.y + S(16)},
                      b.ok ? IM_COL32(255, 235, 0, 255) : IM_COL32(210, 30, 30, 255), S(6));
    dl->AddText(f, size, {p.x + S(12), p.y + S(8)}, b.ok ? IM_COL32(0, 0, 0, 255) : IM_COL32(255, 255, 255, 255),
                b.text.c_str(), nullptr, maxw - S(24));
}

void App::draw_map(ImDrawList* dl, const ImVec2& lo, const ImVec2& hi, const Snapshot& s) {
    dl->AddRectFilled(lo, hi, IM_COL32(18, 21, 26, 255));

    // What goes on the map.
    struct Mark {
        int addr;
        std::string role, name, hwid;
        Vec3 pos;
        bool raw = false;
        bool live = true;
    };
    std::vector<Mark> marks;
    std::map<int, const Board*> by_addr;
    for (auto& b : s.roster) by_addr[b.addr] = &b;
    auto role_of = [&](int a) -> std::string {
        auto it = by_addr.find(a);
        if (it != by_addr.end()) return it->second->role;
        for (auto& d : s.devices)
            if (d.addr == a) return d.role;
        return "anchor";
    };
    auto hwid_of = [&](int a) -> std::string {
        auto it = by_addr.find(a);
        return it != by_addr.end() ? it->second->hwid : "";
    };
    auto heard_recent = [&](int a) {
        auto it = s.heard.find(a);
        return it != s.heard.end() && now() - it->second < HEARD_RECENT;
    };
    bool hub_placed = false;
    for (auto& [a, p] : s.fixed) {
        std::string role = role_of(a);
        hub_placed |= role == "hub";
        marks.push_back({a, role, display_name(s, a), hwid_of(a), p, false,
                         s.connected && (role == "hub" || heard_recent(a) || by_addr.count(a))});
    }
    // The hub is the origin of the frame even before any calibration.
    if (!hub_placed)
        for (auto& b : s.roster)
            if (b.role == "hub") marks.push_back({b.addr, "hub", display_name(s, b.addr), b.hwid, {0, 0, 0}, false, s.connected});
    for (auto& [a, t] : s.tags) {
        if (t.pos) marks.push_back({a, "tag", display_name(s, a), hwid_of(a), *t.pos, false, now() - t.wall < 3});
        if (show_raw_ && t.pos_raw)
            marks.push_back({a, "tag", display_name(s, a) + " (uncorrected)", hwid_of(a), *t.pos_raw, true,
                             now() - t.wall < 3});
    }

    // Fit the view when the layout changes, or on request.
    if (layout_gen_ != s.layout_gen) {
        layout_gen_ = s.layout_gen;
        fit_ = true;
    }
    if (fit_) {
        std::vector<Vec3> pts{{0, 0, 0}};
        for (auto& m : marks) {
            pts.push_back(m.pos);
            pts.push_back({m.pos[0], m.pos[1], 0});
        }
        for (auto& [a, t] : s.tags)
            for (auto& p : t.trail) pts.push_back(p);
        for (auto& [h, tv] : s.targets) pts.push_back({tv.x, tv.y, 0});
        // at least a 4 m square around the origin
        for (double x : {-1.0, 3.0})
            for (double y : {-1.0, 3.0}) pts.push_back({x, y, 0});
        // leave room for the labels (right of each mark) and the legend (top right)
        view_.fit(pts, {lo.x + S(20), lo.y + S(30)}, {hi.x - S(150), hi.y - S(30)}, S(30));
        fit_ = false;
    }

    // ---- floor grid at z = 0 ----
    double minx = -1, maxx = 3, miny = -1, maxy = 3;
    for (auto& m : marks) {
        minx = std::min(minx, m.pos[0]);
        maxx = std::max(maxx, m.pos[0]);
        miny = std::min(miny, m.pos[1]);
        maxy = std::max(maxy, m.pos[1]);
    }
    double step = nice_step(std::max(maxx - minx, maxy - miny) + 2, 12);
    minx = std::floor((minx - step) / step) * step;
    maxx = std::ceil((maxx + step) / step) * step;
    miny = std::floor((miny - step) / step) * step;
    maxy = std::ceil((maxy + step) / step) * step;
    if (show_grid_) {
        ImVec2 quad[4] = {V(view_.to_screen(minx, miny, 0)), V(view_.to_screen(maxx, miny, 0)),
                          V(view_.to_screen(maxx, maxy, 0)), V(view_.to_screen(minx, maxy, 0))};
        dl->AddConvexPolyFilled(quad, 4, IM_COL32(255, 255, 255, 8));
        int k = 0;
        for (double x = minx; x <= maxx + 1e-9; x += step, ++k) {
            bool major = std::abs(std::fmod(std::abs(x) + 1e-9, step * 5)) < 1e-6;
            dl->AddLine(V(view_.to_screen(x, miny, 0)), V(view_.to_screen(x, maxy, 0)), major ? C_GRID_MAJOR : C_GRID);
        }
        for (double y = miny; y <= maxy + 1e-9; y += step) {
            bool major = std::abs(std::fmod(std::abs(y) + 1e-9, step * 5)) < 1e-6;
            dl->AddLine(V(view_.to_screen(minx, y, 0)), V(view_.to_screen(maxx, y, 0)), major ? C_GRID_MAJOR : C_GRID);
        }
        (void)k;
    }

    // ---- axes from the hub ----
    {
        double len = step * 2;
        P2 o = view_.to_screen(0, 0, 0);
        const ImU32 cols[3] = {C_X, C_Y, C_Z};
        const char* names[3] = {"x", "y", "z"};
        for (int i = 0; i < 3; ++i) {
            if (i == 2 && s.dim < 3) continue;
            P2 e = view_.to_screen(i == 0 ? len : 0, i == 1 ? len : 0, i == 2 ? len : 0);
            if (i == 1 && s.dim < 2 && s.dim != 0) continue;
            dl->AddLine(V(o), V(e), with_alpha(cols[i], 170), S(2));
            dl->AddText({static_cast<float>(e.x) + S(4), static_cast<float>(e.y) - S(8)}, cols[i], names[i]);
        }
    }

    // ---- 1D: the hub-anchor line ----
    if (s.dim == 1 && s.fixed.size() >= 2) {
        auto it = s.fixed.begin();
        Vec3 a = it->second, b = std::next(it)->second;
        dl->AddLine(V(view_.to_screen(a[0], a[1], a[2])), V(view_.to_screen(b[0], b[1], b[2])),
                    IM_COL32(255, 255, 255, 60), S(3));
    }

    // ---- range rings: each tag's ranges around the fixed boards ----
    bool rings = show_rings_ || s.dim == 0;
    if (rings) {
        for (auto& [a, t] : s.tags) {
            if (now() - t.wall > 5) continue;
            for (auto& [resp, d] : t.ranges) {
                auto f = s.fixed.find(resp);
                if (f == s.fixed.end()) continue;
                Vec3 c = f->second;
                double h = t.pos ? (*t.pos)[2] : c[2];
                double dz = h - c[2];
                double r2 = d * d - dz * dz;
                if (r2 <= 0) continue;
                double r = std::sqrt(r2);
                ImVec2 pts[96];
                for (int i = 0; i < 96; ++i) {
                    double th = 2 * 3.14159265358979 * i / 96;
                    pts[i] = V(view_.to_screen(c[0] + r * std::cos(th), c[1] + r * std::sin(th), h));
                }
                dl->AddPolyline(pts, 96, with_alpha(role_colour(role_of(resp)), 90), ImDrawFlags_Closed, S(1.5f));
            }
        }
    }

    // ---- trails ----
    if (show_trails_) {
        for (auto& [a, t] : s.tags) {
            if (t.trail.size() < 2) continue;
            size_t n = t.trail.size();
            ImVec2 prev = V(view_.to_screen(t.trail[0]));
            for (size_t i = 1; i < n; ++i) {
                ImVec2 cur = V(view_.to_screen(t.trail[i]));
                int alpha = static_cast<int>(20 + 150.0 * i / n);
                dl->AddLine(prev, cur, with_alpha(C_TAG, alpha), S(2));
                prev = cur;
            }
        }
    }

    // ---- the selected scene: each tag's mark as a tolerance box, and a line to it ----
    // A box, not a ring: on the mark is a test per axis (on_mark), so a circle would
    // disagree with the tag and the tick at the corners.
    for (auto& [hwid, tv] : s.targets) {
        int a = tv.addr;  // -1: the tag is not here; its mark is greyed
        bool live = tv.seen;
        ImU32 col = tv.on_mark ? C_ONMARK : live ? C_TARGET : IM_COL32(130, 130, 130, 255);
        double tol = tv.tolerance;
        ImVec2 q[4] = {V(view_.to_screen(tv.x - tol, tv.y - tol, 0)), V(view_.to_screen(tv.x + tol, tv.y - tol, 0)),
                       V(view_.to_screen(tv.x + tol, tv.y + tol, 0)), V(view_.to_screen(tv.x - tol, tv.y + tol, 0))};
        ImVec2 c = V(view_.to_screen(tv.x, tv.y, 0));
        auto t = s.tags.find(a);
        if (tv.present && t != s.tags.end() && t->second.pos && now() - t->second.wall < 3) {
            const Vec3& p = *t->second.pos;
            ImVec2 g = V(view_.to_screen(p[0], p[1], 0));  // the tag's place on the floor
            dl->AddLine(g, c, with_alpha(col, 200), S(1.5f));
            float len = std::hypot(c.x - g.x, c.y - g.y);
            if (len > S(14)) {  // an arrow head at the box
                float ux = (c.x - g.x) / len, uy = (c.y - g.y) / len;
                ImVec2 base{c.x - ux * S(10), c.y - uy * S(10)};
                dl->AddTriangleFilled(c, {base.x - uy * S(4), base.y + ux * S(4)}, {base.x + uy * S(4), base.y - ux * S(4)},
                                      with_alpha(col, 220));
            }
        }
        dl->AddConvexPolyFilled(q, 4, with_alpha(col, tv.on_mark ? 90 : 55));
        dl->AddPolyline(q, 4, col, ImDrawFlags_Closed, S(2));
        dl->AddLine({c.x - S(4), c.y}, {c.x + S(4), c.y}, col, S(1.5f));  // the centre, for a box too small to see
        dl->AddLine({c.x, c.y - S(4)}, {c.x, c.y + S(4)}, col, S(1.5f));
        if (show_labels_) dl->AddText({c.x + S(8), c.y + S(4)}, col, ("mark " + (tv.present ? display_name(s, a) : tv.name)).c_str());
    }

    // ---- capture pins: a magenta map pin with a ripple, for a few seconds ----
    for (auto& pin : s.pins) {
        ImVec2 g = V(view_.to_screen(pin.x, pin.y, 0));
        double age = now() - pin.wall;
        ImVec2 head{g.x, g.y - S(26)};
        float ripple = static_cast<float>(std::fmod(age, 1.5) / 1.5);
        dl->AddEllipse(g, {S(8) + S(22) * ripple, (S(8) + S(22) * ripple) / 2}, with_alpha(C_PIN, static_cast<int>(220 * (1 - ripple))),
                       0.0f, 0, S(2));
        dl->AddLine(g, head, C_PIN, S(2.5f));
        dl->AddCircleFilled(head, S(9), C_PIN);
        dl->AddCircleFilled(head, S(3.5f), IM_COL32(255, 255, 255, 255));
        std::string text = "captured " + pin.tag;
        ImVec2 ts = ImGui::CalcTextSize(text.c_str());
        dl->AddRectFilled({head.x + S(12), head.y - ts.y / 2 - S(1)}, {head.x + S(18) + ts.x, head.y + ts.y / 2 + S(1)},
                          IM_COL32(60, 10, 50, 200), S(3));
        dl->AddText({head.x + S(15), head.y - ts.y / 2}, C_PIN, text.c_str());
    }

    // ---- boards, far to near ----
    std::stable_sort(marks.begin(), marks.end(), [&](const Mark& x, const Mark& y) {
        return view_.depth(x.pos[0], x.pos[1], x.pos[2]) < view_.depth(y.pos[0], y.pos[1], y.pos[2]);
    });
    ImVec2 mouse = ImGui::GetIO().MousePos;
    const Mark* hover = nullptr;
    float best = S(14) * S(14);
    for (auto& m : marks) {
        ImVec2 p = V(view_.to_screen(m.pos));
        ImVec2 g = V(view_.to_screen(m.pos[0], m.pos[1], 0));
        ImU32 col = m.live ? role_colour(m.role) : C_OFF;
        if (m.raw) col = C_RAW;
        // shadow on the floor and the stem up to the board
        dl->AddEllipseFilled(g, {S(9), S(4.5f)}, IM_COL32(0, 0, 0, 110));
        if (std::abs(m.pos[2]) > 1e-3) dl->AddLine(g, p, with_alpha(col, 120), S(1.5f));
        float r = S(m.role == "tag" ? 7.0f : 8.5f);
        if (m.role == "tag") {
            if (m.raw)
                dl->AddCircle(p, r, col, 0, S(2));
            else {
                dl->AddCircleFilled(p, r, col);
                dl->AddCircle(p, r, IM_COL32(255, 255, 255, 200), 0, S(1.5f));
            }
        } else {
            // a diamond for the fixed boards: the hub larger
            float q = m.role == "hub" ? r * 1.3f : r;
            ImVec2 d[4] = {{p.x, p.y - q}, {p.x + q, p.y}, {p.x, p.y + q}, {p.x - q, p.y}};
            dl->AddConvexPolyFilled(d, 4, col);
            dl->AddPolyline(d, 4, IM_COL32(255, 255, 255, 200), ImDrawFlags_Closed, S(1.5f));
        }
        if (m.addr == selected_ && !m.raw) dl->AddCircle(p, r + S(6), IM_COL32(255, 255, 255, 230), 0, S(2));
        if (show_labels_ && !m.raw) {
            std::string text = m.name;
            ImVec2 ts = ImGui::CalcTextSize(text.c_str());
            ImVec2 tp{p.x + r + S(6), p.y - ts.y / 2};
            dl->AddRectFilled({tp.x - S(3), tp.y - S(1)}, {tp.x + ts.x + S(3), tp.y + ts.y + S(1)},
                              IM_COL32(0, 0, 0, 150), S(3));
            dl->AddText(tp, IM_COL32(235, 235, 235, 255), text.c_str());
        }
        float dx = mouse.x - p.x, dy = mouse.y - p.y;
        if (ImGui::IsItemHovered() && dx * dx + dy * dy < best) {
            best = dx * dx + dy * dy;
            hover = &m;
        }
    }
    if (hover) {
        ImGui::BeginTooltip();
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(role_colour(hover->role)), "%s", hover->name.c_str());
        ImGui::Text("%s %04x%s", hover->role.c_str(), hover->addr, hover->hwid.empty() ? "" : ("  " + hover->hwid).c_str());
        int d = std::max(s.dim, 1);
        if (d == 1)
            ImGui::Text("x %.3f m", hover->pos[0]);
        else if (d == 2)
            ImGui::Text("x %.3f  y %.3f m  (z %.2f)", hover->pos[0], hover->pos[1], hover->pos[2]);
        else
            ImGui::Text("x %.3f  y %.3f  z %.3f m", hover->pos[0], hover->pos[1], hover->pos[2]);
        auto h = s.heard.find(hover->addr);
        ImGui::TextDisabled("last heard %s", h == s.heard.end() ? "-" : fmt_ago(h->second).c_str());
        if (auto t = s.tags.find(hover->addr); t != s.tags.end() && hover->role == "tag") {
            for (auto& [resp, rng] : t->second.ranges)
                ImGui::TextDisabled("  to %s: %.3f m", display_name(s, resp).c_str(), rng);
        }
        ImGui::EndTooltip();
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            selected_ = hover->addr;
            if (!hover->hwid.empty()) sel_hwid_ = hover->hwid;
        }
    }

    // ---- overlays: compass, legend, notes ----
    {
        // axis tripod, bottom left
        ImVec2 base{lo.x + S(40), hi.y - S(36)};
        const ImU32 cols[3] = {C_X, C_Y, C_Z};
        const char* names[3] = {"x", "y", "z"};
        for (int i = 0; i < 3; ++i) {
            P2 a = view_.axis(i);
            ImVec2 e{base.x + static_cast<float>(a.x) * S(22), base.y + static_cast<float>(a.y) * S(22)};
            dl->AddLine(base, e, cols[i], S(2));
            dl->AddText({e.x + S(2), e.y - S(7)}, cols[i], names[i]);
        }
        std::string note = std::format("grid {} m   view {} deg   isometric", num(step), view_.quarter * 90);
        dl->AddText({lo.x + S(80), hi.y - S(24)}, IM_COL32(170, 170, 170, 255), note.c_str());
    }
    {
        // legend, top right
        float y = lo.y + S(10);
        float x = hi.x - S(150);
        auto entry = [&](ImU32 c, const char* text, bool diamond) {
            ImVec2 p{x, y + S(8)};
            if (diamond) {
                ImVec2 d[4] = {{p.x, p.y - S(6)}, {p.x + S(6), p.y}, {p.x, p.y + S(6)}, {p.x - S(6), p.y}};
                dl->AddConvexPolyFilled(d, 4, c);
            } else {
                dl->AddCircleFilled(p, S(5.5f), c);
            }
            dl->AddText({x + S(14), y}, IM_COL32(210, 210, 210, 255), text);
            y += S(20);
        };
        dl->AddRectFilled({x - S(12), y - S(6)}, {hi.x - S(8), y + S(20) * 4 + S(2)}, IM_COL32(0, 0, 0, 120), S(4));
        entry(C_HUB, "hub (origin)", true);
        entry(C_ANCHOR, "anchor", true);
        entry(C_TAG, "tag", false);
        entry(C_OFF, "not heard", true);
    }
    const char* msg = nullptr;
    if (!s.connected && marks.empty())
        msg = "Connect to the hub (top bar) to see the boards.";
    else if (s.connected && s.fixed.size() < 2)
        msg = "No anchor positions yet: run Field calibration, or track with tape-measured positions.";
    else if (s.connected && s.tracking && s.dim == 0)
        msg = "Tracking shows ranges only: the fixed boards have no positions.";
    if (msg) {
        ImVec2 ts = ImGui::CalcTextSize(msg);
        ImVec2 p{(lo.x + hi.x - ts.x) / 2, lo.y + S(14)};
        dl->AddRectFilled({p.x - S(10), p.y - S(6)}, {p.x + ts.x + S(10), p.y + ts.y + S(6)}, IM_COL32(40, 40, 20, 220),
                          S(4));
        dl->AddText(p, IM_COL32(240, 220, 150, 255), msg);
    }
}

// --------------------------------------------------------------------------
// scenes: where each tag should stand
// --------------------------------------------------------------------------

void App::scenes(const Snapshot& s) {
    if (!section("Scenes")) return;
    ImGui::PushID("scenes");
    float full = ImGui::GetContentRegionAvail().x;
    float gap = ImGui::GetStyle().ItemSpacing.x;
    bool rec = s.mark_mode == MarkMode::Record;

    // ---- the switch: Record is unmistakable, Track plain ----
    auto segment = [&](const char* label, bool on, ImVec4 col) {
        ImGui::PushStyleColor(ImGuiCol_Button, on ? col : ImVec4{0.17f, 0.18f, 0.21f, 1});
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, on ? col : ImVec4{0.24f, 0.26f, 0.30f, 1});
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, col);
        ImGui::PushStyleColor(ImGuiCol_Text, on ? ImVec4{1, 1, 1, 1} : ImVec4{0.62f, 0.62f, 0.62f, 1});
        bool r = ImGui::Button(label, {(full - gap) / 2, S(36)});
        ImGui::PopStyleColor(4);
        return r;
    };
    if (segment("TRACK", !rec, {0.30f, 0.34f, 0.40f, 1}) && rec) ctl_->set_mark_mode(MarkMode::Track);
    ImGui::SameLine();
    if (segment("RECORD", rec, {0.86f, 0.10f, 0.10f, 1}) && !rec) ctl_->set_mark_mode(MarkMode::Record);
    if (rec) {
        // A solid red strip, blinking at its edge: visible from across the desk.
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 p = ImGui::GetCursorScreenPos();
        float h = S(50);
        dl->AddRectFilled(p, {p.x + full, p.y + h}, IM_COL32(200, 20, 20, 255), S(4));
        bool blink = std::fmod(now(), 1.0) < 0.5;
        dl->AddRect(p, {p.x + full, p.y + h}, blink ? IM_COL32(255, 255, 255, 255) : IM_COL32(255, 160, 160, 255),
                    S(4), 0, S(3));
        ImFont* f = ImGui::GetFont();
        dl->AddText(f, ImGui::GetFontSize() * 1.35f, {p.x + S(10), p.y + S(4)}, IM_COL32(255, 255, 255, 255),
                    "RECORD ARMED");
        dl->AddText({p.x + S(10), p.y + S(28)}, IM_COL32(255, 230, 230, 255), "a tag's button writes its mark");
        ImGui::Dummy({full, h});
        if (s.selected_scene.empty())
            ImGui::TextColored(V_YELLOW, "No scene selected: nothing will be recorded.");
    } else {
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("Tracking: tags are guided to their marks. A tag's button does nothing.");
        ImGui::PopTextWrapPos();
    }
    ImGui::Spacing();

    // ---- the scene list ----
    if (!s.scenes_loaded) {
        // scenes.json could not be read: nothing listed here would reach the disk.
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(V_RED, "scenes.json could not be read, so it is left alone and scenes cannot be "
                                  "changed. Fix the file, then reconnect or restart.");
        ImGui::PopTextWrapPos();
    } else if (ImGui::BeginListBox("##scenes", {full, S(86)})) {
        if (ImGui::Selectable("(no scene)", s.selected_scene.empty()) && !s.selected_scene.empty())
            scene_msg_ = ctl_->select_scene("").value_or("");
        for (auto& n : s.scene_names)
            if (ImGui::Selectable(n.c_str(), n == s.selected_scene) && n != s.selected_scene)
                scene_msg_ = ctl_->select_scene(n).value_or("");
        ImGui::EndListBox();
    }
    if (!s.frame_warning.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(V_RED, "WARNING: %s", s.frame_warning.c_str());
        ImGui::PopTextWrapPos();
    }
    bool have = !s.selected_scene.empty() && s.scenes_loaded;
    float third = (full - 2 * gap) / 3;
    if (button("New", s.scenes_loaded, {third, 0})) {
        scene_buf_.clear();
        ImGui::OpenPopup("new scene");
    }
    ImGui::SameLine();
    if (button("Rename", have, {third, 0})) {
        scene_buf_ = s.selected_scene;
        ImGui::OpenPopup("rename scene");
    }
    ImGui::SameLine();
    if (button("Delete", have, {third, 0})) ImGui::OpenPopup("delete scene?");
    auto name_popup = [&](const char* id, const char* verb, auto&& apply) {
        if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) return;
        if (ImGui::IsWindowAppearing()) ImGui::SetKeyboardFocusHere();
        bool enter = ImGui::InputTextWithHint("##name", "scene name, e.g. act 1", &scene_buf_,
                                              ImGuiInputTextFlags_EnterReturnsTrue);
        bool ok = !trim(scene_buf_).empty();
        if (button(verb, ok) || (enter && ok)) {
            scene_msg_ = apply(trim(scene_buf_)).value_or("");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    };
    name_popup("new scene", "Create", [&](const std::string& n) {
        auto err = ctl_->new_scene(n);
        return err ? err : ctl_->select_scene(n);
    });
    name_popup("rename scene", "Rename",
               [&](const std::string& n) { return ctl_->rename_scene(s.selected_scene, n); });
    if (ImGui::BeginPopupModal("delete scene?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Delete scene '%s' and all its marks?", s.selected_scene.c_str());
        if (ImGui::Button("Delete")) {
            scene_msg_ = ctl_->delete_scene(s.selected_scene).value_or("");
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!scene_msg_.empty()) {
        ImGui::PushTextWrapPos(0);
        ImGui::TextColored(V_RED, "%s", scene_msg_.c_str());
        ImGui::PopTextWrapPos();
    }

    // ---- every mark's tolerance at once ----
    if (have && !s.targets.empty()) {
        double first = s.targets.begin()->second.tolerance;
        bool mixed = false;
        for (auto& [h, t] : s.targets) mixed |= std::abs(t.tolerance - first) > 1e-6;
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("On the mark within +-");
        ImGui::SameLine();
        if (auto m = tolerance_input("*every*", first, S(118))) scene_msg_ = ctl_->set_tolerance("", *m).value_or("");
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted("Sets every mark in this scene at once. Each mark below can then differ.");
            ImGui::EndTooltip();
        }
        if (mixed) ImGui::TextDisabled("   the marks differ: a new value here sets them all");
    }

    // ---- one row per tag, then one per mark whose tag is not here ----
    ImGui::Spacing();
    std::vector<const Board*> tagsv;
    for (auto& b : s.roster)
        if (b.role == "tag") tagsv.push_back(&b);
    std::sort(tagsv.begin(), tagsv.end(), [](auto x, auto y) { return x->addr < y->addr; });
    if (tagsv.empty() && s.targets.empty()) ImGui::TextDisabled("No tags identified yet.");
    // The four labels name the way to push: +x, -x, +y, -y (the LEDs' order).
    const auto& dl = s.direction_labels;
    const ImU32 grey = IM_COL32(130, 130, 130, 255);
    auto row = [&](const std::string& label, int addr, const std::string& hwid, const TargetView* tv) {
        bool has = tv != nullptr;
        bool here = addr >= 0;
        ImGui::PushID(hwid.empty() ? std::to_string(addr).c_str() : hwid.c_str());
        // the tick: a check on the mark, a hollow ring while placing, a dash with no mark
        {
            ImDrawList* d = ImGui::GetWindowDrawList();
            ImVec2 p = ImGui::GetCursorScreenPos();
            float h = ImGui::GetTextLineHeight();
            ImVec2 c{p.x + h * 0.5f, p.y + h * 0.55f};
            if (has && tv->on_mark) {  // on_mark(), the tag's own box test: never a guide byte of 0
                d->AddCircleFilled(c, h * 0.48f, C_ONMARK);
                d->AddLine({c.x - h * 0.24f, c.y}, {c.x - h * 0.05f, c.y + h * 0.2f}, IM_COL32(10, 40, 10, 255), S(2.5f));
                d->AddLine({c.x - h * 0.05f, c.y + h * 0.2f}, {c.x + h * 0.28f, c.y - h * 0.2f}, IM_COL32(10, 40, 10, 255), S(2.5f));
            } else if (has) {
                d->AddCircle(c, h * 0.45f, tv->seen ? C_TARGET : grey, 0, S(2));
            } else {
                d->AddLine({c.x - h * 0.25f, c.y}, {c.x + h * 0.25f, c.y}, grey, S(2));
            }
            ImGui::Dummy({h * 1.1f, h});
            ImGui::SameLine();
        }
        if (here)
            ImGui::TextUnformatted(label.c_str());
        else
            ImGui::TextDisabled("%s", label.c_str());
        float bw = S(70);
        ImGui::SameLine(full - 2 * bw - gap);
        const bool recording = s.mark_mode == MarkMode::Record;
        if (button("Capture", s.connected && here && recording, {bw, 0})) ctl_->capture(addr);
        if (ImGui::BeginItemTooltip()) {
            ImGui::TextUnformatted(recording ? "Record where the tag stands now as its mark, as its button does in Record mode."
                                             : "Greyed out in Track mode, as the tag's button is ignored: switch to RECORD to record a mark.");
            ImGui::EndTooltip();
        }
        ImGui::SameLine();
        if (button("Clear", has && !hwid.empty(), {bw, 0})) scene_msg_ = ctl_->clear_target(hwid).value_or("");
        if (has) {
            const TargetView& t = *tv;
            ImGui::TextDisabled("   mark x %.2f  y %.2f m", t.x, t.y);
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("   on it within +-");
            if (!hwid.empty()) {
                ImGui::SameLine();
                if (auto m = tolerance_input(hwid, t.tolerance, S(118)))
                    scene_msg_ = ctl_->set_tolerance(hwid, *m).value_or("");
                if (ImGui::BeginItemTooltip()) {
                    ImGui::TextUnformatted("How close counts as on the mark, on each axis. Type a value or use - / +;\n"
                                           "it is saved to the scene when you leave the field, and a running track\n"
                                           "steers by it from its next cycle (the box on the map follows).");
                    ImGui::EndTooltip();
                }
            } else {
                ImGui::SameLine();
                ImGui::TextDisabled("%.0f cm", t.tolerance * 100);
            }
            if (!here) {
                ImGui::TextColored(V_GREY, "   not here: its mark is kept");
            } else if (!t.seen) {
                ImGui::TextColored(V_GREY, s.tracking && s.dim == 1
                                               ? "   one-dimensional run: no y, so the LEDs show lost for this mark"
                                               : "   no position to measure by");
            } else if (t.on_mark) {
                ImGui::TextColored(V_GREEN, "   on the mark");
            } else if (std::abs(t.ex) < GUIDE_RELIGHT_FACTOR * t.tolerance &&
                       std::abs(t.ey) < GUIDE_RELIGHT_FACTOR * t.tolerance) {
                // Not on the mark, but inside the re-light band: a tag that has gone dark stays dark here.
                ImGui::TextColored(V_YELLOW, "   within %.1f cm: the LEDs, once dark, stay dark until it drifts past that",
                                   GUIDE_RELIGHT_FACTOR * t.tolerance * 100);
            } else {
                // The error the snapshot measured (target minus fix), the same one the tick used.
                std::string push;
                auto axis = [&](double e, const std::string& pos_label, const std::string& neg_label) {
                    if (!push.empty()) push += ",  ";
                    push += std::format("{} {:.2f} m", e >= 0 ? pos_label : neg_label, std::abs(e));
                };
                bool x_out = std::abs(t.ex) > t.tolerance, y_out = std::abs(t.ey) > t.tolerance;
                if (x_out || !y_out) axis(t.ex, dl[0], dl[1]);
                if (y_out || !x_out) axis(t.ey, dl[2], dl[3]);
                ImGui::TextColored(V_YELLOW, "   push %s", push.c_str());
            }
        } else {
            ImGui::TextDisabled("   no mark in this scene");
        }
        ImGui::PopID();
    };
    for (auto b : tagsv) {
        auto it = s.targets.find(b->hwid);
        row(display_name(s, b->addr), b->addr, b->hwid, it != s.targets.end() ? &it->second : nullptr);
    }
    for (auto& [hwid, t] : s.targets)
        if (!t.present) row(t.name.empty() ? hwid : t.name, -1, hwid, &t);

    // ---- the four direction labels ----
    if (ImGui::TreeNode("Direction labels")) {
        if (!dir_active_) dir_buf_ = s.direction_labels;
        const char* what[4] = {"+x (green LED)", "-x (red LED)", "+y (blue LED)", "-y (red LED)"};
        bool any = false, commit = false;
        for (int i = 0; i < 4; ++i) {
            ImGui::PushID(i);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(what[i]);
            ImGui::SameLine(S(120));
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##label", &dir_buf_[static_cast<size_t>(i)]);
            any |= ImGui::IsItemActive();
            commit |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::PopID();
        }
        dir_active_ = any;
        if (commit) {
            bool blank = false;
            for (auto& l : dir_buf_) blank |= trim(l).empty();
            if (blank) {
                dir_active_ = false;  // an empty label names no direction: put the old ones back
            } else {
                for (auto& l : dir_buf_) l = trim(l);
                scene_msg_ = ctl_->set_direction_labels(dir_buf_).value_or("");
            }
        }
        ImGui::TextDisabled("Stored in scenes.json. Used for the push hints here.");
        ImGui::TreePop();
    }
    ImGui::PopID();
}

// --------------------------------------------------------------------------
// devices
// --------------------------------------------------------------------------

void App::devices(const Snapshot& s) {
    ImGui::TextUnformatted("Devices");
    ImGui::SameLine();
    ImGui::TextDisabled("every hub and anchor seen from this PC");
    ImGui::SameLine();
    ImGui::Checkbox("tags too", &show_tag_devices_);

    std::vector<const DeviceRecord*> recs;
    for (auto& d : s.devices)
        if (d.role != "tag" || show_tag_devices_) recs.push_back(&d);

    float detail_h = S(200);
    float table_h = std::max(S(80), ImGui::GetContentRegionAvail().y - detail_h);
    if (ImGui::BeginTable("devtable", 5,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_Resizable,
                          {0, table_h})) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed, S(18));
        ImGui::TableSetupColumn("name", ImGuiTableColumnFlags_WidthStretch, 1.3f);
        ImGui::TableSetupColumn("role", ImGuiTableColumnFlags_WidthStretch, 0.7f);
        ImGui::TableSetupColumn("power", ImGuiTableColumnFlags_WidthStretch, 2.0f);
        ImGui::TableSetupColumn("last seen", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableHeadersRow();
        if (recs.empty()) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(1);
            ImGui::TextDisabled("none yet: connect and scan");
        }
        for (auto d : recs) {
            ImGui::PushID(d->hwid.c_str());
            ImGui::TableNextRow();
            Live l = live_state(s, *d);
            ImGui::TableSetColumnIndex(0);
            dot(live_colour(l));
            ImGui::TableSetColumnIndex(1);
            bool sel = d->hwid == sel_hwid_;
            std::string nm = d->display().empty() ? d->hwid : d->display();
            if (ImGui::Selectable(nm.c_str(), sel, ImGuiSelectableFlags_SpanAllColumns)) {
                sel_hwid_ = d->hwid;
                int a = roster_addr(s, d->hwid);
                selected_ = a >= 0 ? a : d->addr;
            }
            if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                rename_for_ = d->hwid;
                rename_buf_ = d->label;
            }
            if (ImGui::BeginItemTooltip()) {
                ImGui::Text("%s  %s %04x", d->hwid.c_str(), d->role.c_str(), d->addr);
                ImGui::TextDisabled("%s. Double-click to rename.", live_name(l));
                ImGui::EndTooltip();
            }
            ImGui::TableSetColumnIndex(2);
            ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(role_colour(d->role)), "%s", d->role.c_str());
            ImGui::TableSetColumnIndex(3);
            if (auto a = s.asleep.find(d->addr); a != s.asleep.end() && a->second)
                ImGui::TextDisabled("%s", power_status(s, *d).c_str());
            else
                ImGui::TextUnformatted(power_status(s, *d).c_str());
            ImGui::TableSetColumnIndex(4);
            ImGui::TextUnformatted(l == Live::Online ? "now" : fmt_ago(d->last_seen).c_str());
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    // ---- the selected device ----
    ImGui::Separator();
    const DeviceRecord* d = nullptr;
    for (auto& r : s.devices)
        if (r.hwid == sel_hwid_) d = &r;
    if (!d) {
        ImGui::TextDisabled("Select a device to see its details and name it.");
        return;
    }
    Live l = live_state(s, *d);
    dot(live_colour(l));
    ImGui::SameLine();
    ImGui::Text("%s", d->display().c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s, %s", d->role.c_str(), live_name(l));
    if (ImGui::BeginTable("detail", 4, ImGuiTableFlags_SizingStretchProp)) {
        auto row = [&](const char* k, const std::string& v, const char* k2, const std::string& v2) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("%s", k);
            ImGui::TableSetColumnIndex(1);
            ImGui::TextUnformatted(v.c_str());
            ImGui::TableSetColumnIndex(2);
            ImGui::TextDisabled("%s", k2);
            ImGui::TableSetColumnIndex(3);
            ImGui::TextUnformatted(v2.c_str());
        };
        row("hardware id", d->hwid, "address", hex4(d->addr));
        row("firmware", d->version.empty() ? "-" : d->version, "link", d->link.empty() ? "-" : d->link);
        row("antenna delay", std::to_string(d->delay), "bench cal", d->cal_id ? std::to_string(d->cal_id) : "none");
        row("position (mm)", d->has_pos ? std::format("{} {} {}", d->pos_mm[0], d->pos_mm[1], d->pos_mm[2]) : "none",
            "scans", std::to_string(d->scans));
        row("first seen", fmt_time(d->first_seen), "last seen", fmt_time(d->last_seen));
        ImGui::EndTable();
    }
    ImGui::TextDisabled("Power: %s", power_status(s, *d).c_str());
    help_marker("The boards do not report a battery level. The hub and anchors run on external power and a tag on a "
                "battery (as the firmware reports to Memfault); whether a board is on follows from whether it "
                "answers: green = heard in the last 30 s, yellow = answered the last scan, grey = not answering.");

    if (d->role == "anchor") {
        auto lp = s.anchor_lp.find(d->addr);
        if (lp == s.anchor_lp.end())
            ImGui::TextDisabled("Low power: no report from the hub yet (track)");
        else if (lp->second.synced)
            ImGui::TextDisabled("Low power: receiving only in the hub's windows; %lld windows, %lld polls, drift %d us",
                                lp->second.windows, lp->second.polls, lp->second.drift_us);
        else
            ImGui::TextDisabled("Low power: receiving all the time%s",
                                lp->second.stats ? std::format(" ({} windows in the last session)", lp->second.windows).c_str()
                                                 : "");
    }

    if (d->role == "tag") {
        if (auto lp = s.tag_lp.find(d->addr); lp != s.tag_lp.end())
            ImGui::TextDisabled("Low power: %s", lp->second ? "radio asleep between polls" : "radio idle between polls");
        else
            ImGui::TextDisabled("Low power: no report from the hub yet (track)");
    }

    if (d->role == "tag") {
        bool on = d->gating;
        if (ImGui::Checkbox("Motion gating", &on)) {
            auto e = ctl_->set_gating(d->hwid, on);
            device_msg_ = e ? *e : (on ? "gating on: applied the next time the tag is tracked" : "gating off");
            if (!e)
                ctl_->log().add(LogLine::Kind::Command,
                                std::format("ist> devices --gating {}={}", quote(d->display()), on ? "on" : "off"));
        }
        help_marker("While the hub has motion gating on and the tag is still, the tag polls once a second instead of "
                    "ten times (saves battery), and returns to full rate as soon as it moves. The firmware turns "
                    "gating off at every boot and whenever tracking stops, so Track sends this setting to the tag "
                    "each time it shows up, also when changed while tracking runs. Same as `devices --gating`.");
        ImGui::SameLine();
        auto g = s.gating.find(d->addr);
        auto mv = s.moving.find(d->addr);
        if (g == s.gating.end())
            ImGui::TextDisabled("hub reports: no motion detection seen (scan)");
        else
            ImGui::TextDisabled("hub reports: gating %s, %s", g->second ? "on" : "off",
                                mv != s.moving.end() && mv->second ? "moving" : "still");
    }

    if (rename_for_ != d->hwid) {
        rename_for_ = d->hwid;
        rename_buf_ = d->label;
    }
    ImGui::SetNextItemWidth(S(200));
    bool enter = ImGui::InputTextWithHint("##rename", "name, e.g. stage-left", &rename_buf_,
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Save name") || enter) {
        auto e = ctl_->rename(d->hwid, rename_buf_);
        device_msg_ = e ? *e : (trim(rename_buf_).empty() ? "name removed" : "saved");
    }
    ImGui::SameLine();
    if (ImGui::Button("Forget")) ImGui::OpenPopup("forget?");
    if (ImGui::BeginPopupModal("forget?", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("Remove %s (%s) from the device list?\nIt comes back, without its name, at the next scan that "
                    "finds it.",
                    d->display().c_str(), d->hwid.c_str());
        if (ImGui::Button("Forget", {S(120), 0})) {
            auto e = ctl_->forget(d->hwid);
            device_msg_ = e ? *e : "forgotten";
            sel_hwid_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel", {S(120), 0})) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    if (!device_msg_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", device_msg_.c_str());
    }
}

// --------------------------------------------------------------------------
// tags: live positions
// --------------------------------------------------------------------------

void App::tags(const Snapshot& s) {
    ImGui::TextUnformatted("Tags");
    ImGui::SameLine();
    if (s.tracking)
        ImGui::TextColored(V_GREEN, "tracking in %s", s.dim ? std::format("{}D", s.dim).c_str() : "ranges only");
    else
        ImGui::TextDisabled("press Track to follow them");
    if (ImGui::BeginTable("tagtable", 7,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                              ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("tag", ImGuiTableColumnFlags_WidthStretch, 1.2f);
        ImGui::TableSetupColumn("x (m)", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("y (m)", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("z (m)", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("fix", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableSetupColumn("age", ImGuiTableColumnFlags_WidthStretch, 0.6f);
        ImGui::TableSetupColumn("motion", ImGuiTableColumnFlags_WidthStretch, 0.8f);
        ImGui::TableHeadersRow();
        for (auto& [a, t] : s.tags) {
            ImGui::PushID(a);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            if (ImGui::Selectable(display_name(s, a).c_str(), selected_ == a, ImGuiSelectableFlags_SpanAllColumns))
                selected_ = a;
            const std::optional<Vec3>& p = t.pos ? t.pos : t.pos_raw;
            for (int i = 0; i < 3; ++i) {
                ImGui::TableSetColumnIndex(1 + i);
                if (p && i < std::max(s.dim, 1))
                    ImGui::Text("%.3f", (*p)[static_cast<size_t>(i)]);
                else
                    ImGui::TextDisabled("-");
            }
            ImGui::TableSetColumnIndex(4);
            if (t.method.empty() && !t.ranges.empty()) {
                std::string r;
                for (auto& [resp, d] : t.ranges) r += std::format("{} {:.2f}  ", display_name(s, resp), d);
                ImGui::TextUnformatted(r.c_str());
            } else {
                ImGui::TextUnformatted(t.method.empty() ? "-" : t.method.c_str());
            }
            ImGui::TableSetColumnIndex(5);
            if (t.wall > 0) {
                double age = now() - t.wall;
                if (age <= s.stale_after(a))
                    ImGui::TextColored(V_GREEN, "%.1f s", age);
                else
                    ImGui::TextColored(V_GREY, "%.1f s stale", age);
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableSetColumnIndex(6);
            if (auto mv = s.moving.find(a); mv != s.moving.end()) {
                auto g = s.gating.find(a);
                bool gated = g != s.gating.end() && g->second;
                ImGui::TextUnformatted(mv->second ? (gated ? "moving, gated" : "moving")
                                                  : (gated ? "still, gated" : "still"));
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
}

// --------------------------------------------------------------------------
// console: the log and the `ist>` line
// --------------------------------------------------------------------------

void App::console(const Snapshot& s) {
    size_t total = 0;
    auto fresh = ctl_->log().since(log_total_, total);
    if (total < log_total_) lines_.clear();  // cleared
    for (auto& l : fresh) lines_.push_back(std::move(l));
    if (lines_.size() > 20000) lines_.erase(lines_.begin(), lines_.begin() + static_cast<long>(lines_.size() - 20000));
    log_total_ = total;

    ImGui::TextUnformatted("Console");
    ImGui::SameLine();
    ImGui::TextDisabled("the same commands as `istcal console`");
    ImGui::SameLine();
    if (ImGui::SmallButton("Copy")) {
        std::string all;
        for (auto& l : lines_) all += l.text + "\n";
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear")) {
        ctl_->log().clear();
        lines_.clear();
    }

    float input_h = ImGui::GetFrameHeightWithSpacing();
    ImGui::BeginChild("log", {0, -input_h}, ImGuiChildFlags_None, ImGuiWindowFlags_HorizontalScrollbar);
    if (g_mono) ImGui::PushFont(g_mono);
    ImGuiListClipper clip;
    clip.Begin(static_cast<int>(lines_.size()));
    while (clip.Step()) {
        for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) {
            auto& l = lines_[static_cast<size_t>(i)];
            ImVec4 c = l.kind == LogLine::Kind::Command ? V_CMD
                       : l.kind == LogLine::Kind::Hub   ? V_HUBLINE
                       : l.kind == LogLine::Kind::Err   ? (starts_with(l.text, "warning") ? V_YELLOW : V_RED)
                                                        : ImGui::GetStyleColorVec4(ImGuiCol_Text);
            ImGui::PushStyleColor(ImGuiCol_Text, c);
            ImGui::TextUnformatted(l.text.c_str());
            ImGui::PopStyleColor();
        }
    }
    if (g_mono) ImGui::PopFont();
    if (!fresh.empty() && (scroll_bottom_ || ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - S(40)))
        ImGui::SetScrollHereY(1.0f);
    scroll_bottom_ = false;
    ImGui::EndChild();

    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(V_CMD, "ist>");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-S(70));
    std::pair<std::vector<std::string>*, int*> ud{&history_, &hist_pos_};
    if (focus_input_) {
        ImGui::SetKeyboardFocusHere();
        focus_input_ = false;
    }
    bool enter = ImGui::InputTextWithHint("##input",
                                          s.connected ? (s.busy ? "a command is running (Stop ends it)"
                                                                : "scan, track --cal both, mode, help ...")
                                                      : "connect first",
                                          &input_,
                                          ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory,
                                          history_cb, &ud);
    ImGui::SameLine();
    bool send = ImGui::Button("Send", {-1, 0});
    if ((enter || send) && !trim(input_).empty()) {
        if (s.busy) {
            ctl_->log().add(LogLine::Kind::Err, "error: a command is running: Stop it first");
        } else {
            run(input_);
            input_.clear();
        }
        focus_input_ = true;
    }
}

}  // namespace ist::gui
