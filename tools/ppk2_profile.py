#!/usr/bin/env python3
"""Measure a DWM1001-DEV's current with a Nordic PPK2, unattended.

Part of the closed-loop (HIL) low-power workflow; see
docs/closed-loop-hil-plan.md. One run measures one scenario of one firmware
build and writes:

  <out>/<label>.csv    1 ms averages: t_s, current_uA[, digital bits]
  <out>/<label>.json   summary: mean/median/p99/max current, charge,
                       battery-life estimate, scenario and firmware notes

`compare` puts two or more summaries side by side (before/after) and writes
a Markdown table for the README.

Requirements (host PC):  pip install ppk2-api pyserial

Examples (Windows, PPK2 in source-meter mode powering the module at 3.3 V):

  # Baseline tag, idle (listening), 30 s
  python tools/ppk2_profile.py measure --label base-idle --duration 30

  # Low-power tag while the hub tracks it at 10 Hz: start tracking on the
  # hub's console first, measure, then stop it
  python tools/ppk2_profile.py measure --label lp-track --duration 30 ^
      --hub COM7 --hub-cmd "uwb scan 3" --hub-cmd "uwb mode track" --settle 5 ^
      --hub-stop "uwb stop"

  # DW1000 deep-sleep self-test on one board, no hub needed
  python tools/ppk2_profile.py measure --label lp-sleeptest --duration 20 ^
      --dut COM4 --dut-cmd "uwb sleeptest 200 90"

  python tools/ppk2_profile.py compare out/base-track.json out/lp-track.json
"""
import argparse
import json
import statistics
import sys
import time
from pathlib import Path

PPK2_RATE_HZ = 100_000  # PPK2 sample rate
BIN = 100               # 100 samples = 1 ms bins in the CSV


def open_serial(port, baud=115200):
    import serial  # pyserial

    return serial.Serial(port, baud, timeout=0.2)


def send_lines(port, cmds, wait_s=1.0):
    """Send shell commands to a board console; return what it printed."""
    if not port or not cmds:
        return ""
    out = []
    with open_serial(port) as s:
        s.write(b"\r\n")
        time.sleep(0.2)
        s.reset_input_buffer()
        for c in cmds:
            s.write(c.encode() + b"\r\n")
            end = time.time() + wait_s
            while time.time() < end:
                out.append(s.read(4096).decode(errors="replace"))
    return "".join(out)


def find_ppk2(port):
    from ppk2_api.ppk2_api import PPK2_API

    if port:
        return port
    devs = PPK2_API.list_devices()
    if not devs:
        sys.exit("No PPK2 found. Connect it (USB DATA/POWER port) or pass --port.")
    d = devs[0]
    return d[0] if isinstance(d, (tuple, list)) else d


def measure(a):
    from ppk2_api.ppk2_api import PPK2_API

    port = find_ppk2(a.port)
    ppk = PPK2_API(port, timeout=1, write_timeout=1, exclusive=True)
    ppk.get_modifiers()
    if a.mode == "source":
        ppk.use_source_meter()
        ppk.set_source_voltage(a.voltage_mv)
    else:
        ppk.use_ampere_meter()
        ppk.current_vdd = a.voltage_mv
    ppk.toggle_DUT_power("ON")
    print(f"PPK2 {port}: {a.mode} meter, {a.voltage_mv} mV; waiting {a.boot}s for boot")
    time.sleep(a.boot)

    console = send_lines(a.hub, a.hub_cmd, wait_s=a.cmd_wait)
    console += send_lines(a.dut, a.dut_cmd, wait_s=0.5)
    if a.settle:
        time.sleep(a.settle)

    samples, digital = [], []
    ppk.start_measuring()
    t_end = time.time() + a.duration
    while time.time() < t_end:
        raw = ppk.get_data()
        if raw:
            got = ppk.get_samples(raw)
            if isinstance(got, tuple):  # ppk2-api >= 0.9: (samples, digital)
                samples.extend(got[0])
                digital.extend(got[1])
            else:
                samples.extend(got)
        time.sleep(0.001)
    ppk.stop_measuring()

    if a.dut and a.dut_read:
        console += send_lines(a.dut, a.dut_read, wait_s=0.5)
    console += send_lines(a.hub, a.hub_stop, wait_s=0.5)
    if a.power_off:
        ppk.toggle_DUT_power("OFF")

    if not samples:
        sys.exit("No samples received from the PPK2.")
    write_results(a, samples, digital, console)


def write_results(a, samples, digital, console):
    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    n = len(samples)
    dur = n / PPK2_RATE_HZ
    mean = sum(samples) / n
    srt = sorted(samples)
    p = lambda q: srt[min(n - 1, int(q * n))]

    with open(out / f"{a.label}.csv", "w") as f:
        f.write("t_s,current_uA" + (",digital" if digital else "") + "\n")
        for i in range(0, n - BIN + 1, BIN):
            chunk = samples[i:i + BIN]
            line = f"{i / PPK2_RATE_HZ:.3f},{sum(chunk) / BIN:.1f}"
            if digital:
                line += f",{digital[i]}"
            f.write(line + "\n")

    summary = {
        "label": a.label,
        "note": a.note,
        "mode": a.mode,
        "voltage_mV": a.voltage_mv,
        "duration_s": round(dur, 3),
        "samples": n,
        "mean_uA": round(mean, 1),
        "median_uA": round(statistics.median(samples), 1),
        "p01_uA": round(p(0.01), 1),
        "p99_uA": round(p(0.99), 1),
        "max_uA": round(srt[-1], 1),
        "charge_uAh": round(mean * dur / 3600.0, 3),
        "mean_power_mW": round(mean * a.voltage_mv / 1e6, 3),
        "battery_mAh": a.battery_mah,
        "battery_life_h": round(a.battery_mah * 1000.0 / mean, 2) if mean > 0 else None,
        "hub_cmds": a.hub_cmd,
        "dut_cmds": a.dut_cmd,
        "console": console[-4000:],
        "time": time.strftime("%Y-%m-%d %H:%M:%S"),
    }
    (out / f"{a.label}.json").write_text(json.dumps(summary, indent=2))
    print(json.dumps({k: v for k, v in summary.items() if k != "console"}, indent=2))
    if a.battery_mah and summary["battery_life_h"] is not None:
        ok = summary["battery_life_h"] >= 4.0
        print(f"HRS-05 (>= 4 h on {a.battery_mah} mAh): {'PASS' if ok else 'FAIL'}")


def compare(a):
    runs = [json.loads(Path(p).read_text()) for p in a.files]
    keys = ["mean_uA", "median_uA", "p99_uA", "max_uA", "mean_power_mW", "battery_life_h"]
    base = runs[0]
    hdr = "| metric | " + " | ".join(r["label"] for r in runs) + " | change |"
    rows = [hdr, "|" + "---|" * (len(runs) + 2)]
    for k in keys:
        vals = [r.get(k) for r in runs]
        ch = ""
        if base.get(k) and vals[-1] is not None:
            ch = f"{(vals[-1] - base[k]) / base[k] * 100:+.1f}%"
        rows.append(f"| {k} | " + " | ".join(str(v) for v in vals) + f" | {ch} |")
    md = "\n".join(rows)
    print(md)
    if a.md:
        Path(a.md).write_text(md + "\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    m = sub.add_parser("measure", help="power the DUT and record its current")
    m.add_argument("--label", required=True, help="run name, e.g. base-track or lp-track")
    m.add_argument("--note", default="", help="free text: firmware build, wiring")
    m.add_argument("--port", help="PPK2 serial port (default: first found)")
    m.add_argument("--mode", choices=["source", "ampere"], default="source",
                   help="source: PPK2 powers the DUT; ampere: in series with its supply")
    m.add_argument("--voltage-mv", type=int, default=3300)
    m.add_argument("--duration", type=float, default=30.0, help="seconds to record")
    m.add_argument("--boot", type=float, default=3.0, help="seconds after power-on before anything else")
    m.add_argument("--settle", type=float, default=2.0, help="seconds after the commands before recording")
    m.add_argument("--hub", help="hub console port, to start/stop tracking")
    m.add_argument("--hub-cmd", action="append", default=[], help="hub command before recording (repeatable)")
    m.add_argument("--hub-stop", action="append", default=[], help="hub command after recording")
    m.add_argument("--cmd-wait", type=float, default=3.0, help="seconds to wait after each hub command")
    m.add_argument("--dut", help="DUT console port (only if its UART is not being measured)")
    m.add_argument("--dut-cmd", action="append", default=[], help="DUT command before recording")
    m.add_argument("--dut-read", action="append", default=["uwb lp"], help="DUT command after recording")
    m.add_argument("--battery-mah", type=float, default=500.0, help="for the battery-life estimate")
    m.add_argument("--power-off", action="store_true", help="switch DUT power off afterwards")
    m.add_argument("--out", default="GeneratedFiles/ppk2")
    m.set_defaults(func=measure)

    c = sub.add_parser("compare", help="before/after table from summaries")
    c.add_argument("files", nargs="+")
    c.add_argument("--md", help="also write the table to this Markdown file")
    c.set_defaults(func=compare)

    a = ap.parse_args()
    a.func(a)


if __name__ == "__main__":
    main()
