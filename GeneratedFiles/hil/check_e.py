"""Check E (MOT-06..09): DW1000 wake-up rate (CH4 rising edges) per phase.

    python3 check_e.py <digital.csv> <E_console.txt>

The console log (check_e.ps1) and the capture are aligned on the self-test
step: its CH2 pulse is matched to the tag's "@X 1" line. Each phase is
measured over its last 15 s (the first seconds hold the transition), plus
the time from the CH2 pulse back to 10 Hz polling.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import edges  # noqa: E402


def console(path):
    ev = []
    for line in open(path):
        m = re.match(r"\s*([\d.]+) (\S+) (.*)", line)
        if m:
            ev.append((float(m.group(1)), m.group(2), m.group(3)))
    return ev


def main():
    t, v = edges.load(sys.argv[1])
    ev = console(sys.argv[2])
    wake = edges.rises(t, v, 4)
    ch2 = edges.rises(t, v, 2)
    st = next(x for x, src, s in ev if src == "tag" and s.endswith("@X 1"))
    off = ch2[0] - st  # capture time = console time + off
    step = {s[4:].strip(): x + off for x, src, s in ev if src == ">>>"}
    # >>> lines carry "hub cmd" / "tag cmd" / "reset"
    steps = [(x + off, s) for x, src, s in ev if src == ">>>"]

    def rate(a, b):
        n = [w for w in wake if a <= w < b]
        return len(n) / (b - a) if b > a else 0.0, len(n)

    def at(prefix):
        return next(x for x, s in steps if s.startswith(prefix))

    t_track1 = at("hub uwb track")
    t_on = at("hub uwb motion")
    t_st = at("tag motion selftest")
    t_bench = at("hub uwb mode bench")
    t_track2 = [x for x, s in steps if s.startswith("hub uwb track")][1]
    t_reset = at("reset")
    t_stop = at("hub uwb stop")
    phases = [
        ("1 boot, gating off, still", t_on - 15, t_on, "10"),
        ("2 motion on, still", t_st - 15, t_st, "1"),
        ("4 after mode bench, tracking again", t_reset - 15, t_reset, "10"),
        ("5 after tag reboot", t_stop - 15, t_stop, "10"),
    ]
    print("alignment: capture = console %+.3f s" % off)
    ok = True
    for name, a, b, want in phases:
        r, n = rate(a, b)
        good = abs(r - float(want)) <= 0.15 * float(want)
        ok &= good
        print("phase %-36s %6.2f Hz (%d wake-ups in %.0f s) want %s Hz  %s"
              % (name, r, n, b - a, want, "PASS" if good else "FAIL"))
    # Return to full rate after the interrupt: first 100 ms gap after CH2.
    after = [w for w in wake if w > ch2[0]]
    gaps = [(after[i], after[i + 1] - after[i]) for i in range(len(after) - 1)]
    first_fast = next((g[0] for g in gaps if g[1] < 0.15), None)
    back = (first_fast - ch2[0]) if first_fast else None
    good = back is not None and back <= 1.0
    ok &= good
    print("phase 3 self-test (wiggle substitute): 10 Hz again %.3f s after the CH2 pulse  %s"
          % (back if back is not None else -1, "PASS" if good else "FAIL"))
    r, n = rate(ch2[0] + 0.2, ch2[0] + 2.0)
    print("        while moving (2 s hold): %.2f Hz" % r)
    r, n = rate(ch2[0] + 4.0, t_bench)
    print("        still again after the hold: %.2f Hz" % r)
    print("\nCheck E: %s" % ("PASS" if ok else "FAIL"))


if __name__ == "__main__":
    main()
