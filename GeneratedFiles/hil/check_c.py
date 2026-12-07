"""Check C (MOT-04, MOT-10): one line per self-test cycle and a verdict.

    python3 check_c.py <i2c.csv> <digital.csv> [more pairs ...]

Per cycle: the CTRL_REG4 self-test write (ST bits on), the first CH2 pulse
after it, CH3 rising (must be <= 20 ms after CH2), the INT1_SRC value read,
and CH3 falling 2.0 s +/- 0.1 s after the self-test ends (the plan's
criterion; the time after the last CH2 pulse is printed too).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import edges  # noqa: E402
import i2c_txn  # noqa: E402

ST_MASK = 0x06


def cycles(i2c_csv, raw_csv):
    acc = i2c_txn.accesses(i2c_csv)
    t, v = edges.load(raw_csv)
    int_r = edges.rises(t, v, 2)
    mov_r = edges.rises(t, v, 3)
    mov_f = edges.falls(t, v, 3)
    on = [a["t"] for a in acc if a["op"] == "W" and a["reg"] == 0x23 and a["values"][0] & ST_MASK]
    off = [a["t"] for a in acc if a["op"] == "W" and a["reg"] == 0x23 and not a["values"][0] & ST_MASK]
    srcs = [a for a in acc if a["op"] == "R" and a["reg"] == 0x31]
    out = []
    for i, t_on in enumerate(on):
        t_end = on[i + 1] if i + 1 < len(on) else t[-1]
        t_off = next((x for x in off if t_on < x < t_end), None)
        ints = [x for x in int_r if t_on < x < t_end]
        rise = next((x for x in mov_r if t_on < x < t_end), None)
        fall = next((x for x in mov_f if t_on < x < t_end), None)
        src = [a["values"][0] for a in srcs if t_on < a["t"] < t_end and a["values"]]
        c = {"on": t_on, "off": t_off, "ints": ints, "rise": rise, "fall": fall, "src": src}
        lat = (rise - ints[0]) if ints and rise else None
        hold = (fall - ints[-1]) if ints and fall else None
        after_off = (fall - t_off) if fall and t_off else None
        c.update(lat=lat, hold=hold, after_off=after_off)
        c["ok"] = bool(ints and lat is not None and 0 <= lat <= 0.020 and
                       after_off is not None and abs(after_off - 2.0) <= 0.1 and
                       any(s & 0x40 and s & 0x2A for s in src))
        out.append(c)
    return out


if __name__ == "__main__":
    allc = []
    args = sys.argv[1:]
    for k in range(0, len(args), 2):
        allc += cycles(args[k], args[k + 1])
    for n, c in enumerate(allc, 1):
        fmt = lambda x, s=1e3: "-" if x is None else "%.2f" % (x * s)
        print("%2d ST-on %8.4f s  INT pulses %d  CH2->CH3 %s ms  INT1_SRC %s  "
              "CH3 fall: %s s after last INT, %s s after ST off  %s"
              % (n, c["on"], len(c["ints"]), fmt(c["lat"]),
                 ",".join("0x%02X" % s for s in c["src"]) or "-", fmt(c["hold"], 1),
                 fmt(c["after_off"], 1), "PASS" if c["ok"] else "FAIL"))
    ok = sum(c["ok"] for c in allc)
    lats = [c["lat"] for c in allc if c["lat"] is not None]
    holds = [c["hold"] for c in allc if c["hold"] is not None]
    print("\nCheck C: %d/%d cycles pass" % (ok, len(allc)))
    if lats:
        print("CH2->CH3 latency ms: min %.2f max %.2f" % (min(lats) * 1e3, max(lats) * 1e3))
    offs = [c["after_off"] for c in allc if c["after_off"] is not None]
    if offs:
        print("CH3 fall after self-test end s: min %.3f max %.3f" % (min(offs), max(offs)))
    if holds:
        print("CH3 hold after last INT s: min %.3f max %.3f" % (min(holds), max(holds)))
