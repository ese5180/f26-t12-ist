"""Edges per channel from a Logic 2 raw digital.csv (CH0 SDA, CH1 SCL,
CH2 accel interrupt, CH3 moving, CH4 DW1000 awake).

    python3 edges.py <digital.csv>                 summary per channel
    python3 edges.py <digital.csv> --rises 2       rising-edge times of CH2
"""
import csv
import sys

NAMES = ["SDA", "SCL", "INT", "MOVING", "DW_AWAKE"]


def load(path):
    rows = list(csv.reader(open(path)))
    head, rows = rows[0], rows[1:]
    t = [float(r[0]) for r in rows]
    chans = len(head) - 1
    v = [[int(r[c + 1]) for r in rows] for c in range(chans)]
    return t, v


def edges(t, v, c):
    """[(time, new_level)] for channel c."""
    return [(t[i], v[c][i]) for i in range(1, len(t)) if v[c][i] != v[c][i - 1]]


def rises(t, v, c):
    return [x for x, lvl in edges(t, v, c) if lvl == 1]


def falls(t, v, c):
    return [x for x, lvl in edges(t, v, c) if lvl == 0]


if __name__ == "__main__":
    t, v = load(sys.argv[1])
    if "--rises" in sys.argv:
        c = int(sys.argv[sys.argv.index("--rises") + 1])
        print("\n".join("%.6f" % x for x in rises(t, v, c)))
        sys.exit(0)
    print("capture %.3f s" % (t[-1] - t[0]))
    for c in range(len(v)):
        e = edges(t, v, c)
        print("CH%d %-8s start=%d edges=%d%s" % (c, NAMES[c] if c < len(NAMES) else "", v[c][0],
              len(e), (" first=%.4f last=%.4f" % (e[0][0], e[-1][0])) if e else ""))
