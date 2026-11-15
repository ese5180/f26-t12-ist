// istcal: identify, calibrate and track the ist UWB boards from a PC.
//
// The hub board does the radio work in the mode this program selects and
// forwards raw ranges; this program does all the math (antenna delays, anchor
// positions, tag positions in 1, 2 or 3 dimensions) and logs everything to
// cal_out/. Run `istcal --help`, or see host/README.md.
//
//     istcal --ble console        interactive, over Bluetooth
//     istcal --ble scan           identify the boards
//     istcal --ble track          tracking mode (Ctrl+C stops)
//     istcal --ble bench --pos hub=0 --pos anchor=2.0 --pos tag=1.0
//     istcal --ble field          field calibration mode
//     istcal --sim 1,1 all        no hardware needed
#include <string>
#include <vector>

#include "app.hpp"

int main(int argc, char** argv) {
    ist::install_interrupt_handler();
    std::vector<std::string> args(argv + 1, argv + argc);
    return ist::run_main(args);
}
