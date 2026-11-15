#!/usr/bin/env python3
"""istcal: identify, calibrate and track the ist UWB boards from a PC.

The hub board does the radio work in the mode this program selects and
forwards raw ranges; this program does all the math (antenna delays, anchor
positions, tag positions in 1, 2 or 3 dimensions) and logs everything to
cal_out/. Run `python host/istcal.py --help`, or see host/README.md.

    python host/istcal.py --ble console        # interactive, over Bluetooth
    python host/istcal.py --ble scan           # identify the boards
    python host/istcal.py --ble track          # tracking mode (Ctrl+C stops)
    python host/istcal.py --ble bench --pos hub=0 --pos anchor=2.0 --pos tag=1.0
    python host/istcal.py --ble field          # field calibration mode
    python host/istcal.py --sim 1,1 all        # no hardware needed
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from ist.app import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
