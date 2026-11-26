# DW1000 single-board low-power validation

Tag eb31, ist tag v1.6.1. J-Link 760228432. The PPK2 used COM8 in ampere-meter mode at a nominal 3.4 V. UART used COM11 at 115200 baud.

## Programming and compatibility

The installed MCUboot matched the generated bootloader, so the NCS sysbuild flash command selected only the application domain. The signed HEX addressed 0x0C000 through 0x3849B. The primary slot ends at 0x3DFFF, with the secondary slot starting at 0x3E000. Settings (0x70000–0x73FFF) and coredump (0x7A000–0x7FFFF) SHA-256 checksums matched before and after programming. The decoded signed HEX passed RSA-PSS verification and matched the exact flash readback. The initial whole-read hash included extra bytes because J-Link interpreted the unprefixed length as hexadecimal. The decoded HEX and separately signed BIN also differed in the randomized RSA-PSS signature. The final address-by-address check matched all 181,404 bytes specified by the HEX.

The startup check identified tag eb31. The legacy smoke test returned `@L done 10 0 0 7782 7782`.

## Paired results

Each mode requested 1,000 cycles at a 100 ms period. Both modes used the same fixed schedule and checked the same three DW1000 registers. The automated tool used 99.8 s interior windows with 9,980,000 raw samples each. The charge per cycle is the window charge divided by the 998 periods in each window. Peak is the largest raw sample. Waveforms show 1 ms CSV averages. Battery life estimates use 500 mAh and apply to these bench workloads. Brief wake transients can increase peak current even while average consumption falls.

| Order | Mode | Mean current (mA) | Peak current (mA) | Mean power (mW) | Charge/cycle (µAh) | 500 mAh life (h) |
|---|---|---:|---:|---:|---:|---:|
| idle-first | idle | 13.5330 | 27.1174 | 46.012 | 0.37592 | 36.95 |
| idle-first | deep | 1.7087 | 39.2277 | 5.809 | 0.04746 | 292.62 |
| deep-first | idle | 13.5828 | 25.8054 | 46.182 | 0.37730 | 36.81 |
| deep-first | deep | 1.7209 | 39.7703 | 5.851 | 0.04780 | 290.54 |

| Order | Mode | Completed | Wake failures | Recovery resets | Wake last/max (µs) | Readiness misses | Register errors | Result |
|---|---|---:|---:|---:|---:|---:|---:|---|
| idle-first | idle | 1000 | 0 | 0 | N/A | 0 | 0 | PASS |
| idle-first | deep | 1000 | 0 | 0 | 7781/8087 | 0 | 0 | PASS |
| deep-first | idle | 1000 | 0 | 0 | N/A | 0 | 0 | PASS |
| deep-first | deep | 1000 | 0 | 0 | 7782/8087 | 0 | 0 | PASS |

- idle-first power reduction 87.38%.
- deep-first power reduction 87.33%.
- IDLE mean power changed +0.170 mW (+0.37%) between orders.
- DEEP mean power changed +0.042 mW (+0.72%) between orders.

The maximum DEEPSLEEP wake latency was 8.087 ms. The difference between the 10 ms guard and this wake plus the 0.800 ms transmit lead was 1.113 ms, before scheduler overhead. The measured deadline counters include scheduling delay. A hub and anchors are required to validate tracked poll timing and fix rate.

## Artifacts

- [idle-first waveforms](lpbench-idle-first-waveforms.svg)
- idle-first, IDLE · [csv](lpbench-20261124-172412-idle.csv) · [json](lpbench-20261124-172412-idle.json) · [uart.log](lpbench-20261124-172412-idle.uart.log)
- idle-first, DEEP · [csv](lpbench-20261124-172412-deep.csv) · [json](lpbench-20261124-172412-deep.json) · [uart.log](lpbench-20261124-172412-deep.uart.log)
- [deep-first waveforms](lpbench-deep-first-waveforms.svg)
- deep-first, IDLE · [csv](lpbench-20261124-172748-idle.csv) · [json](lpbench-20261124-172748-idle.json) · [uart.log](lpbench-20261124-172748-idle.uart.log)
- deep-first, DEEP · [csv](lpbench-20261124-172748-deep.csv) · [json](lpbench-20261124-172748-deep.json) · [uart.log](lpbench-20261124-172748-deep.uart.log)
- [lpbench-validation-preflight.log](lpbench-validation-preflight.log)
- [lpbench-validation-flash.log](lpbench-validation-flash.log)
- [lpbench-validation-smoke.uart.log](lpbench-validation-smoke.uart.log)
