"""Group a Logic 2 I2C data-table CSV into LIS2DH12 register accesses.

    python3 i2c_txn.py <i2c.csv>            one line per access
    python3 i2c_txn.py <i2c.csv> --json     the same as JSON (for checks)

A write frame names the register (bit 7 = auto-increment); a read that
follows with a repeated START returns its value(s).
"""
import csv
import json
import sys

REGS = {0x0F: "WHO_AM_I", 0x1E: "CTRL_REG0", 0x1F: "TEMP_CFG", 0x20: "CTRL_REG1",
        0x21: "CTRL_REG2", 0x22: "CTRL_REG3", 0x23: "CTRL_REG4", 0x24: "CTRL_REG5",
        0x25: "CTRL_REG6", 0x26: "REFERENCE", 0x27: "STATUS", 0x28: "OUT_X_L",
        0x30: "INT1_CFG", 0x31: "INT1_SRC", 0x32: "INT1_THS", 0x33: "INT1_DURATION",
        0x34: "INT2_CFG", 0x35: "INT2_SRC", 0x36: "INT2_THS", 0x37: "INT2_DURATION",
        0x38: "CLICK_CFG", 0x39: "CLICK_SRC", 0x3A: "CLICK_THS", 0x3B: "TIME_LIMIT"}


def frames(path):
    """START..STOP frames: (time, addr, read, addr_ack, [bytes], errors)."""
    out, cur = [], None
    for r in csv.DictReader(open(path)):
        t = r["type"]
        if t == "start":
            if cur:
                out.append(cur)
            cur = {"t": float(r["start_time"]), "addr": None, "read": False, "ack": None,
                   "data": [], "err": 0}
        elif cur is None:
            continue
        elif t == "address":
            cur["addr"] = int(r["address"], 16)
            cur["read"] = r["read"] == "true"
            cur["ack"] = r["ack"] == "true"
        elif t == "data":
            cur["data"].append(int(r["data"], 16))
            cur["err"] += 1 if r.get("error") else 0
        elif t == "stop":
            out.append(cur)
            cur = None
    if cur:
        out.append(cur)
    return out


def accesses(path):
    """Register accesses: {t, op, reg, name, values, nack}."""
    acc, last_reg = [], None
    for f in frames(path):
        if f["addr"] is None:
            continue
        if not f["ack"]:
            acc.append({"t": f["t"], "op": "NACK", "reg": None, "name": "", "values": [],
                        "addr": f["addr"]})
            continue
        if not f["read"]:
            if not f["data"]:
                continue
            reg = f["data"][0] & 0x7F
            last_reg = reg
            if len(f["data"]) > 1:
                acc.append({"t": f["t"], "op": "W", "reg": reg, "name": REGS.get(reg, "?"),
                            "values": f["data"][1:], "addr": f["addr"]})
        else:
            acc.append({"t": f["t"], "op": "R", "reg": last_reg,
                        "name": REGS.get(last_reg, "?"), "values": f["data"], "addr": f["addr"]})
    return acc


if __name__ == "__main__":
    a = accesses(sys.argv[1])
    if "--json" in sys.argv:
        print(json.dumps(a))
    else:
        t0 = a[0]["t"] if a else 0
        for x in a:
            reg = "--" if x["reg"] is None else "0x%02X" % x["reg"]
            print("%9.4f s  %-4s 0x%02X %s %-13s %s" % (x["t"] - t0, x["op"], x["addr"], reg,
                  x["name"], " ".join("0x%02X" % v for v in x["values"])))
