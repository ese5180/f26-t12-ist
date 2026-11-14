#!/usr/bin/env python3
"""istcal: calibrate and track the ist UWB boards from a PC.

The hub board does the radio work and forwards raw ranges; this program does
all the math (antenna delays, layout, tag positions) and logs everything to
cal_out/. Run `python host/istcal.py --help`, or see host/README.md.

    python host/istcal.py scan
    python host/istcal.py delay --dist hub-anchor=2.000 --dist hub-tag=1.500 --dist anchor-tag=1.800
    python host/istcal.py layout
    python host/istcal.py track --seconds 30
    python host/istcal.py --sim 3 all          # no hardware needed
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from ist.app import main  # noqa: E402

if __name__ == "__main__":
    sys.exit(main())
