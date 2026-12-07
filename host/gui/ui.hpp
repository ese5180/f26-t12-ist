// The window of istgui, drawn with Dear ImGui each frame. main_win32.cpp opens
// the window (Win32 + Direct3D 11) and calls frame().
#pragma once

#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "controller.hpp"
#include "iso.hpp"

struct ImFont;
struct ImDrawList;
struct ImVec2;

namespace ist::gui {

// Fonts and colours for a display scale (1.0 = 96 dpi). Call before the
// first frame, with the ImGui context current.
void setup_style(float scale);
float ui_scale();  // the display scale given to setup_style

class OtaWindow;

class App {
public:
    explicit App(GuiOptions opts);
    ~App();

    void frame();  // between ImGui::NewFrame() and ImGui::Render()
    bool want_quit() const { return quit_; }

    // --screenshot: true once, in the frame after which the window is to be saved.
    bool screenshot_due();
    const std::string& screenshot_path() const { return opts_.screenshot; }
    void screenshot_done(bool ok, const std::string& why = "");

private:
    // panels
    void toolbar(const Snapshot& s);
    void controls(const Snapshot& s);
    void scenes(const Snapshot& s);  // the Scenes section of the left column
    void map(const Snapshot& s);
    void devices(const Snapshot& s);
    void tags(const Snapshot& s);
    void console(const Snapshot& s);

    void capture_banner(const Snapshot& s);
    void draw_map(ImDrawList* dl, const ImVec2& lo, const ImVec2& hi, const Snapshot& s);
    void run(const std::string& line);
    std::string display_name(const Snapshot& s, int addr) const;
    // A mark tolerance field in cm (-/+ step 1 cm, ctrl-click 5 cm): the new value in
    // metres once an edit is finished and differs, otherwise nothing. `key` names the field.
    std::optional<double> tolerance_input(const std::string& key, double current_m, float width);

    GuiOptions opts_;
    std::unique_ptr<Controller> ctl_;
    std::unique_ptr<OtaWindow> ota_;
    bool quit_ = false;
    double t0_ = 0;
    bool shot_taken_ = false;

    // connection
    int link_kind_ = 0;  // 0 Bluetooth, 1 USB, 2 simulator
    std::string ble_name_ = "ist-hub";
    std::string port_;
    std::string sim_ = "2,1";
    std::vector<std::string> ports_;

    // track
    int cal_ = 0;  // on, off, both
    float seconds_ = 0;
    float tag_z_ = 0;
    bool no_ekf_ = false;
    int anchor_sync_s_ = 5;
    int idle_ms_ = 1000;  // idle sleep listen interval, sent with Idle sleep On
    std::string lp_msg_;
    bool push_ = false;
    bool manual_ = false;
    std::map<std::string, std::array<float, 3>> manual_pos_;
    std::string track_extra_;

    // bench
    int bench_rounds_ = 50;
    bool bench_dry_ = false;
    std::map<std::string, std::pair<bool, std::array<float, 3>>> bench_pos_;
    std::string bench_extra_;

    // field
    int field_rounds_ = 50;
    int field_layout_ = 0;     // 0 flat, 1 3d
    std::string field_x_;      // the +x anchor ("" until picked)
    std::string field_y_;      // the anchor that sets the y side
    int field_side_ = 0;       // 0: y anchor on +y, 1: on -y
    bool field_flip_z_ = false;
    bool field_fixed_only_ = false;
    bool field_dry_ = false;
    bool field_heights_ = false;
    std::map<std::string, float> field_z_;
    std::string field_extra_;

    // the panes' split, dragged by the bars between them: widths in unscaled
    // pixels, the console's and the tag table's height as a share of the window
    static constexpr float LEFT_W_DEFAULT = 330, RIGHT_W_DEFAULT = 470;
    static constexpr float CONSOLE_FRAC_DEFAULT = 0.32f, TAGS_FRAC_DEFAULT = 0.30f;
    float left_w_ = LEFT_W_DEFAULT, right_w_ = RIGHT_W_DEFAULT;
    float console_frac_ = CONSOLE_FRAC_DEFAULT, tags_frac_ = TAGS_FRAC_DEFAULT;

    // scenes
    std::map<std::string, float> tol_buf_;  // a tolerance being edited (cm), by tag hardware ID
    std::string scene_buf_;       // the name being typed in the New / Rename popups
    std::string scene_msg_;       // the last refusal, in red
    std::array<std::string, 4> dir_buf_;  // the direction labels being edited
    bool dir_active_ = false;     // one of them has the keyboard: do not overwrite it
    unsigned chimed_ = 0;         // the banner (Banner::seq) already chimed for

    // ring and scan
    int ring_rounds_ = 50;
    int scan_rounds_ = 3;

    // map
    IsoView view_;
    unsigned layout_gen_ = ~0u;
    bool fit_ = true;
    bool show_trails_ = true;
    bool show_raw_ = false;
    bool show_rings_ = false;
    bool show_labels_ = true;
    bool show_grid_ = true;
    int selected_ = -1;  // a board's address on the map

    // devices
    bool show_tag_devices_ = false;
    std::string sel_hwid_;
    std::string rename_buf_;
    std::string rename_for_;
    std::string device_msg_;

    // console
    std::vector<LogLine> lines_;
    size_t log_total_ = 0;
    std::string input_;
    std::vector<std::string> history_;
    int hist_pos_ = -1;
    bool scroll_bottom_ = true;
    bool focus_input_ = false;
    bool verbose_ = false;
    bool demo_queued_ = false;
};

}  // namespace ist::gui
