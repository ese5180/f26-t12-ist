"""Run equivalent idle/deep tag workloads with a PPK2 in ampere mode."""
import argparse
import re
import time
from array import array
from pathlib import Path
from types import SimpleNamespace

from ppk2_profile import PPK2_RATE_HZ, open_serial, write_results

ANSI = re.compile(rb"\x1b\[[0-?]*[ -/]*[@-~]")
START = re.compile(rb"@L bench-start (idle|deep) (\d+) (\d+) (\d+) (\d+)")
DONE = re.compile(rb"@L bench-done (idle|deep)((?: \d+){7})\r?$", re.MULTILINE)
IDENTITY = re.compile(rb"@I [0-9a-fA-F]{4} ")


def send(uart, log, command):
    log.write(f"\n>>> {command}\n".encode())
    log.flush()
    uart.write((command + "\r\n").encode())


def receive(uart, log):
    data = uart.read(uart.in_waiting)
    if data:
        log.write(data)
        log.flush()
    return data


def verify_identity(ppk, uart, log):
    for _ in range(3):
        ppk.toggle_DUT_power("ON")
        time.sleep(4)
        receive(uart, log)
        send(uart, log, "uwb id")
        deadline = time.monotonic() + 2
        reply = bytearray()
        while time.monotonic() < deadline:
            reply.extend(receive(uart, log))
            if IDENTITY.search(ANSI.sub(b"", reply)):
                print(ANSI.sub(b"", reply).decode(errors="replace").strip(), flush=True)
                return
            time.sleep(0.01)
    raise RuntimeError("No tag identity after three DUT power-enable attempts")


def capture(ppk, uart, log, mode, cycles, period_ms):
    command = f"uwb lpbench {mode} {cycles} {period_ms}"
    cycle_samples = period_ms * PPK2_RATE_HZ // 1000
    count = (cycles - 2) * cycle_samples
    duration = cycles * period_ms / 1000
    expected = (mode.encode(), str(cycles).encode(), str(period_ms).encode())
    samples, digital = array("f"), array("H")
    reply = bytearray()
    start_index = start = done = None
    ppk.start_measuring()
    try:
        time.sleep(0.1)
        send(uart, log, command)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            raw = ppk.get_data()
            if raw:
                batch = ppk.get_samples(raw)
                if isinstance(batch, tuple):
                    samples.extend(batch[0])
                    digital.extend(batch[1])
                else:
                    samples.extend(batch)
            reply.extend(receive(uart, log))
            clean = ANSI.sub(b"", reply)
            if start is None:
                match = START.search(clean)
                if match and b"\n" in clean[match.end():]:
                    start = match
                    if start.groups()[:3] != expected:
                        raise RuntimeError(f"Unexpected benchmark start: {start.group()!r}")
                    # Drop edge cycles to keep UART and post-test RX transitions
                    # outside the fixed window despite USB polling skew.
                    start_index = len(samples) + cycle_samples
                    deadline = time.monotonic() + duration + 5
                    print(start.group().decode(), flush=True)
            if done is None:
                match = DONE.search(clean)
                if match and b"\n" in clean[match.end():]:
                    done = match
                    print(done.group().decode().strip(), flush=True)
            if done and start and len(samples) >= start_index + count:
                break
            time.sleep(0.002)
    finally:
        ppk.stop_measuring()

    if not start or not done:
        raise RuntimeError("Missing benchmark start or completion marker; see UART log")
    stop_index = start_index + count
    if len(samples) < stop_index or done[1] != expected[0]:
        raise RuntimeError("Incomplete current window or unexpected completion mode; see UART log")
    completed, failures, resets, _, _, misses, bad = map(int, done[2].split())
    if completed != cycles:
        raise RuntimeError(f"Benchmark stopped after {completed}/{cycles} cycles; see UART log")
    note = (
        f"{count / PPK2_RATE_HZ:g} s interior window, aligned to USB-polled UART start; "
        f"{start.group().decode()}; {done.group().decode().strip()}"
    )
    passed = not any((failures, resets, misses, bad))
    return command, note, samples[start_index:stop_index], digital[start_index:stop_index], passed


def main():
    from ppk2_api.ppk2_api import PPK2_API

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="COM8")
    parser.add_argument("--dut", default="COM11")
    parser.add_argument("--voltage-mv", type=int, default=3400)
    parser.add_argument("--battery-mah", type=float, default=500)
    parser.add_argument("--cycles", type=int, default=1000)
    parser.add_argument("--period-ms", type=int, default=100)
    parser.add_argument("--order", choices=("idle-first", "deep-first"), default="idle-first")
    parser.add_argument("--out", type=Path, default=Path("GeneratedFiles/ppk2"))
    args = parser.parse_args()
    if not 3 <= args.cycles <= 10000 or not 6 <= args.period_ms <= 1000:
        parser.error("expected 3..10000 cycles and a 6..1000 ms period above the firmware minimum")
    if args.cycles * args.period_ms > 180_000:
        parser.error("maximum capture is 180 s per mode")
    args.out.mkdir(parents=True, exist_ok=True)
    stamp = time.strftime("%Y%m%d-%H%M%S")
    modes = ("idle", "deep") if args.order == "idle-first" else ("deep", "idle")
    ppk = PPK2_API(args.port, timeout=1, write_timeout=1, exclusive=True)
    all_passed = True
    try:
        ppk.get_modifiers()
        ppk.use_ampere_meter()
        ppk.current_vdd = args.voltage_mv
        ppk.toggle_DUT_power("ON")
        with open_serial(args.dut) as uart:
            uart.timeout = 0
            for mode in modes:
                label = f"lpbench-{stamp}-{mode}"
                path = args.out / f"{label}.uart.log"
                with path.open("xb") as log:
                    verify_identity(ppk, uart, log)
                    command, note, samples, digital, passed = capture(
                        ppk, uart, log, mode, args.cycles, args.period_ms
                    )
                profile = SimpleNamespace(
                    out=args.out, label=label, mode="ampere", note=note,
                    voltage_mv=args.voltage_mv, battery_mah=args.battery_mah,
                    hub_cmd=[], dut_cmd=[command],
                )
                write_results(profile, samples, digital, path.read_text(errors="replace"))
                print(f"{mode}: {'PASS' if passed else 'FAIL'} (benchmark counters)", flush=True)
                all_passed &= passed
                del samples, digital
    finally:
        ppk.ser.close()
    if not all_passed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
