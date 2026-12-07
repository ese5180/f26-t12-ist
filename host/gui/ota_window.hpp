// The firmware update window: pick a board, pick the image (a file, or the
// release nRF Cloud offers the board), pick the mode, and watch the update,
// like the Image screen of nRF Connect Device Manager.
#pragma once

#include <memory>
#include <string>

#include "ota_worker.hpp"

namespace ist::gui {

class OtaWindow {
public:
    OtaWindow(Controller& ctl, std::function<std::string()> open_file);

    bool open = false;
    // Draw (when open). `simulated`: the main window's link choice is the simulator.
    void frame(const Snapshot& s, bool simulated);
    OtaWorker& worker() { return w_; }

private:
    void board_section(const Snapshot& s, const OtaView& v);
    void image_section(const OtaView& v);
    void update_section(const OtaView& v);

    OtaWorker w_;
    std::function<std::string()> open_file_;
    std::string target_;   // name or address
    std::string file_;
    int source_ = 0;       // 0 file, 1 nRF Cloud
    int mode_ = 0;         // OtaMode
    bool scanned_once_ = false;
    size_t log_seen_ = 0;
};

}  // namespace ist::gui
