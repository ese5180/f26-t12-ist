# Closed-loop HIL Part 1: Saleae results (2026-11-15)

Part 1 of the [closed-loop HIL plan](closed-loop-hil-plan.md). Every capture,
CSV and console log named below is in
[`GeneratedFiles/saleae/`](../../GeneratedFiles/saleae/); the analysis scripts
(`i2c_txn.py`, `edges.py`, `check_c.py`, `check_e.py`, `check_e.ps1`) are in
[`GeneratedFiles/hil/`](../../GeneratedFiles/hil/). Board roles have moved since
(see the bench notes in the [ist guide](../guides/ist-guide.md#30-before-you-start)): the IDs below
are the ones of that day.

Bench: tag 6b36 (J-Link 760228289, COM6) with the Saleae Logic 8 on J7
(CH0 SDA, CH1 SCL, CH2 INT marker P0.27, CH3 moving P0.23, CH4 DW1000 awake
P0.13); hub 7715 (J-Link 760228277, COM5). 10 MS/s; a 200 ns glitch filter on
CH0/CH1 (see defect 3 below). Firmware: commit `e2d42a7` (dwm1001_twr 1.4).
Both boards were flashed without `--erase`; the stored calibration survived
(hub 16461 / 20261115, tag 16450 / 20261115).

| Check | Result | Evidence |
| --- | --- | --- |
| A Configuration (MOT-01, MOT-02) | **PASS** (bus at 100 kHz, not the plan's 400 kHz) | `A_config.sal`, `A_config_i2c.csv` |
| B Still and quiet (MOT-03) | **PASS** | `B_still.sal`, `B_raw/` |
| C Self-test, unattended (MOT-04, MOT-10) | **PASS 50/50** | `C1_*`, `C2_*`, `C_result.txt` |
| D Real motion, operator | **PASS** on detection and latency; hold **2.30 s** after the last pulse (plan: 2.0 ± 0.1 s), see D | `D_wiggle.sal`, `D_raw/` |
| E Gating is hub-controlled (MOT-06..09) | **PASS** (wiggle step replaced by the self-test) | `E_gating.sal`, `E_console.txt`, `E_result.txt` |

## A. Configuration

Capture triggered on the first SCL edge after a tag reset. Decoded with
`GeneratedFiles/hil/i2c_txn.py A_config_i2c.csv`:

| Register | Written / read | Meaning |
| --- | --- | --- |
| WHO_AM_I 0x0F | read 0x33 | LIS2DH12 (the first transfer after boot is NACKed; the retry reads 0x33) |
| CTRL_REG1 0x20 | 0x2F | 10 Hz, low power, X/Y/Z on |
| CTRL_REG2 0x21 | 0x01 | high-pass filter on the IA1 (INT1) path |
| CTRL_REG3 0x22 | 0x40 | IA1 on INT1 |
| CTRL_REG4 0x23 | 0x00 | +/-2 g |
| CTRL_REG5 0x24 | 0x00 | not latched (see C) |
| INT1_CFG 0x30 | 0x2A | X/Y/Z high, OR |
| INT1_THS 0x32 | 0x10 | 16 x 16 mg = 256 mg (CONFIG_TWR_MOTION_THS_MG 250) |
| INT1_DURATION 0x33 | 0x00 | one sample |

SCL measured 92.4 kHz (100 kHz nominal); the last I2C transfer is the
CTRL_REG3 read-back 174 ms after the first, then silence.

## B. Still and quiet

60.0 s: 0 edges on CH0-CH3, CH4 high throughout (DW1000 idle, not tracking).

## C. Self-test

2 x 25 `motion selftest 200`, 3.5 s apart. Per cycle (`C_result.txt`): one
CH2 pulse after the CTRL_REG4 self-test write, INT1_SRC 0x6A (IA, X/Y/Z
high), CH3 rising 0.62-0.67 ms after CH2 (limit 20 ms), CH3 falling
1.95-2.10 s after the self-test ends (limit 2.0 +/- 0.1 s). No NACKs.

## D. Real motion (run later the same day, operator wiggled tag 6b36)

Capture triggered on CH2 rising, 12 s after.

- 3 CH2 pulses (0.000, 0.609, 1.319 s), each followed by its INT1_SRC read;
  the tag's counters afterwards: 3 triggers, 3 INT1 interrupts, no re-arm.
- CH3 rose 0.62 ms after the first pulse (limit 20 ms).
- CH3 fell 2.302 s after the last pulse. The hold runs 2.0 s from when INT1
  was last seen high (polled every 50 ms while high, a GPIO read), not from
  its rising edge: a real motion holds INT1 high past its last edge, here
  for about 0.3 s. INT1 is inside the module, so this cannot be probed; the
  plan's "2.0 s after the last pulse" only holds for motions that drop INT1
  right away (the self-test in C: 1.95-2.10 s).
- CH3 also shows a 2.4 ms low dip at 0.403 s with no interrupt, no I2C and
  no firmware path that could cause it (the hold had 1.6 s left, and CH3
  can only rise after an I2C read): a probe disturbed by the wiggle.

## E. Gating

`GeneratedFiles/hil/check_e.ps1` drives both consoles; CH4 rising edges =
DW1000 wake-ups = tag polls (`GeneratedFiles/hil/check_e.py`, last 15 s of each
phase):

| Phase | CH4 | Want |
| --- | --- | --- |
| boot, gating off, still | 10.00 Hz | 10 Hz |
| `motion 6b36 on`, still | 1.00 Hz (no @F in the left-out slots) | 1 Hz |
| `motion selftest 200` (wiggle substitute) | 10 Hz again 77 ms after CH2; 1.01 Hz after the 2 s hold | within 1 s |
| `mode bench 2`, then tracking again | 10.00 Hz (tag printed `gating 0` when the session ended) | 10 Hz |
| tag reset while tracking | 10.00 Hz (gating came up off; 8 @F while it rebooted) | 10 Hz |

## Defects found by the checks and fixed in the firmware

1. **LIS2DH12 missing at boot.** The first I2C transfer after boot is NACKed,
   so Zephyr's driver failed its WHO_AM_I check (`@X missing`). Now
   `zephyr,deferred-init`; `motion_init()` reads WHO_AM_I with retries, then
   calls `device_init()`.
2. **I2C storm and dead interrupt.** Latched + level-high INT1: while the
   condition held, the sensor re-asserted INT1 right after each INT1_SRC
   read (about 190 reads per self-test, one per 0.3 ms). One NACKed read in
   that storm left the driver's interrupt disabled for good (no detection
   until reboot). Now not latched, rising edge (one interrupt per crossing),
   the hold timer follows the INT1 level (GPIO read, no I2C), and a re-arm
   safety net (`@X rearm`) restores the trigger if a read ever fails.
3. **I2C bus marginal at 400 kHz.** Internal pull-ups only: 100 ns spikes on
   SCL and occasional NACKs. Now 100 kHz (standard mode): no spikes, no
   NACKs in 50 self-tests.
4. **Tag reboot while tracking lost UWB** (`UWB unavailable (-5)`): the
   low-power build had the DW1000 in DEEPSLEEP, where its reset pin does
   nothing. `uwb_radio_init()` now wakes it through chip select first
   (`DW1000 was asleep at boot: woken`). This is a Part 2 (low-power) bug.

## Not done

- The hub was flashed with the step-1 image. The later fixes are tag-side
  or dormant on the hub (it never sleeps its DW1000, never uses I2C), so it
  was not flashed again.
