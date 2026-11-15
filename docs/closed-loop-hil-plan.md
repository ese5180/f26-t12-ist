# Closed-loop HIL plan (assignment 3.7): Saleae feature + PPK2 low-power mode

Hardware: 3 × DWM1001-DEV (nRF52832 + DW1000 + on-module LIS2DH12 accelerometer),
Saleae Logic (Logic 2 automation, reached by Claude through the `logic2` MCP server),
Nordic PPK2 (on a second computer, later). Firmware: `dwm1001_twr` (hub / anchor / tag
roles, NCS v3.4.0).

| Part | Feature | Verified with | Status |
| --- | --- | --- | --- |
| 1 | LIS2DH12 motion detection on the tag (wake-on-motion interrupt) | Saleae: I2C decode + interrupt timing | **plan** (below) |
| 2 | Tag low-power mode: DW1000 deep sleep between polls, slow BLE advertising | PPK2 before/after; Saleae for the poll timing | **firmware done and builds**, not yet run on hardware |

---

## Part 1: peripheral feature, verified with the Saleae

### Why this feature

Every DWM1001 module already has an ST LIS2DH12 accelerometer on the nRF52's I2C bus,
so no extra wiring or parts are needed. It also serves the product: a tag that is not
moving (prop on its mark, performer standing still) does not need 10 position fixes per
second. Motion gating is the natural next power step after Part 2.

### Requirements (the prompt starts from these)

| ID | Requirement |
| --- | --- |
| MOT-01 | On boot the tag shall identify the LIS2DH12 (WHO_AM_I = 0x33 at I2C address 0x19) and report `@X ok` or `@X missing` on the console. |
| MOT-02 | The tag shall configure the LIS2DH12 for low-power 10 Hz sampling, ±2 g, with the INT1 pin asserting when any axis exceeds a configurable threshold (default 0.25 g, `CONFIG_TWR_MOTION_THS_MG`). |
| MOT-03 | The CPU shall not poll the accelerometer: between motion events there shall be no I2C traffic. |
| MOT-04 | The firmware shall set the tag's `moving` state within 20 ms of the INT1 edge and clear it after `CONFIG_TWR_MOTION_HOLD_MS` (default 2000 ms) without motion. |
| MOT-05 | `moving` shall be reported in the Memfault heartbeat and on the console (`@X 1` / `@X 0`). |

### Pins (from the Zephyr board devicetree, `decawave_dwm1001_dev.dts`)

| Signal | nRF52832 pin | Saleae channel |
| --- | --- | --- |
| I2C SDA (LIS2DH12) | P0.29 | CH0 |
| I2C SCL (LIS2DH12) | P0.28 | CH1 |
| LIS2DH12 INT1 | P0.25 | CH2 |
| Debug marker (new, firmware drives it on each `moving` change) | spare pin on the header, e.g. P0.12 | CH3 |
| Ground | GND on the header | GND |

The board's 26-pin Raspberry-Pi-style header (J10) carries the I2C pair and spare GPIOs.
**First step of the session:** have Claude read the DWM1001-DEV schematic and give you
the exact header pin numbers for P0.29, P0.28, P0.25 and the marker pin. Confirm them
with a continuity check before clipping on. If P0.25 is not on the header, use the
marker pin alone for MOT-04. Set the Saleae threshold to 3.3 V.

### Closed-loop steps (one Claude/Hapimatic session, commit after each)

1. **Prompt:** "Implement MOT-01..05 in dwm1001_twr for the tag role using Zephyr's
   LIS2DH driver (`st,lis2dh12`, alias `accel0`) with a trigger on INT1. Add the marker
   GPIO in `boards/decawave_dwm1001_dev.overlay`. Keep it under
   `CONFIG_TWR_MOTION` (default y for tags). Build the tag image and check it still
   fits the 196 KB slot."
2. Flash **one tag board only** (not the hub) over J-Link:
   `tools\ncs.cmd west flash -d dwm1001_twr\b_lptag` (no `--erase`, so the stored
   calibration survives).
3. **Saleae check A, configuration (MOT-01, MOT-02).** Claude runs, through the `logic2`
   MCP: a capture triggered on the first SCL falling edge after reset (CH1, 10 MS/s,
   2 s), adds an I2C analyzer (SDA=CH0, SCL=CH1), exports the data table, and asserts:
   - read of 0x0F returns 0x33;
   - writes to CTRL_REG1 (0x20), CTRL_REG3 (0x22), CTRL_REG4 (0x23), INT1_CFG (0x30),
     INT1_THS (0x32), INT1_DURATION (0x33) carry the values the driver should write for
     10 Hz low-power mode, IA1 on INT1, ±2 g, OR of XH/YH/ZH, and the threshold;
   - SCL measures 400 kHz ±10 % (the devicetree asks for I2C fast mode).
4. **Saleae check B, no polling (MOT-03).** 10 s timed capture with the board still:
   zero I2C frames after start-up.
5. **Saleae check C, latency (MOT-04).** Capture triggered on INT1 rising (CH2); tap the
   board. Measure INT1 rise → marker edge (CH3): must be under 20 ms. Then measure the
   marker's fall 2.0 s ±0.1 s after the last INT1 pulse.
6. Save each capture (`.sal`) and CSV under `GeneratedFiles/saleae/` and commit them with
   the code, so the next session (or another tool) can re-open the evidence.

Expected friction (from the course example): wrong header pin, a driver default that
differs from the assumed register value, or the interrupt latched until INT1_SRC is
read. The Saleae data shows which one; let Claude iterate until checks A–C pass.

---

## Part 2: low-power mode, verified with the PPK2

### What was implemented (this commit)

Kconfig `CONFIG_TWR_LOW_POWER` (default **y on tags**, never on the hub, n on anchors),
with two switches that can be turned off one at a time for A/B measurements:

| Option | What it does | Expected saving (datasheet figures, to be measured) |
| --- | --- | --- |
| `CONFIG_TWR_LP_DW_SLEEP` | While tracking, the DW1000 goes into **DEEPSLEEP** (~1 µA) between the hub-scheduled polls instead of **IDLE** (~13 mA). The tag wakes it 7 ms before its slot through SPI chip select, restores the PHY configuration and antenna delay, and maps the next poll time from the CPU's 32 kHz clock back onto the DW1000's restarted clock, so the hub's schedule is kept. Falls back to a full chip reset if the wake-up fails. | ~10 mA at 10 Hz (DW1000 idle ~13 % of the time instead of ~95 %) |
| `CONFIG_FLEET_BT_SLOW_ADV` | Bluetooth advertising every 1–1.2 s instead of every 30–60 ms (the fleet layer reads this option; overAir and the hub are unchanged). OTA and Device Manager still work, they just take up to ~1 s longer to find the board. | a few hundred µA |

New tag shell commands, all printing machine-readable `@L` lines:

- `uwb lp` → `@L lp <sleeps> <wake_fail> <wake_us_last> <wake_us_max> <asleep_ms> <uptime_ms>`
- `uwb sleeptest [cycles] [sleep_ms]` → runs deep-sleep/wake cycles on a **single board**
  (no hub needed) and checks the chip ID, channel configuration and antenna delay after
  every wake-up: `@L done <cycles> <bad> <resets> <wake_us_last> <wake_us_max>`.
  `bad` and `resets` must be 0.

Build results (NCS v3.4.0, tag role, slot 196,272 B):

| Build | Command (extra CMake args) | Flash |
| --- | --- | --- |
| baseline | `-DCONFIG_TWR_ROLE_TAG=y -DCONFIG_TWR_LOW_POWER=n` → `dwm1001_twr\b_basetag` | 166,376 B |
| low power | `-DCONFIG_TWR_ROLE_TAG=y` → `dwm1001_twr\b_lptag` | 167,536 B |
| hub (check) | `-DCONFIG_TWR_ROLE_HUB=y` | 174,116 B (unchanged) |

```powershell
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_basetag dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y -DCONFIG_TWR_LOW_POWER=n
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_lptag   dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y
```

`VERSION` is still 1.4.0. To ship the low-power build over the air instead of J-Link,
raise it (for example 1.5.0) first, because nRF Cloud does not offer the same version again.

### What the measurements must show

| Requirement | Pass condition |
| --- | --- |
| HRS-05: tag runs ≥ 4 h on one battery | mean current × 4 h ≤ battery capacity (the script prints PASS/FAIL for `--battery-mah`) |
| No regression of SRS-01 (10 fixes/s) | hub still reports one `@K` per tag cycle; `@F` rate not higher than baseline |
| Sleep is safe | `uwb sleeptest 1000 90` → `bad 0 resets 0` |

### PPK2 session runbook (for the other computer)

**Set-up, done once with Claude in that session:**

1. `git pull`, then rebuild both tag variants (commands above).
2. `pip install ppk2-api pyserial`; connect the PPK2 (USB "DATA/POWER" port). Check it is
   found: `python -c "from ppk2_api.ppk2_api import PPK2_API; print(PPK2_API.list_devices())"`.
3. **Wiring.** The DEV board also has the J-Link chip, regulator and LEDs, which would
   swamp the module's current. Measure only the module's 3.3 V rail: have Claude find the
   module-supply jumper or 0 Ω link on the DWM1001-DEV schematic and confirm it with you
   before cutting or lifting anything.
   - Preferred: **ampere-meter mode**, PPK2 VIN/VOUT in series with that link, board on
     USB as usual (keeps the console and J-Link).
   - Otherwise: **source-meter mode**, PPK2 VOUT 3.3 V into the module rail with USB
     unplugged (no console; use `--settle` delays instead of DUT commands).
   - Optionally wire a spare GPIO to PPK2 digital input D0 so the CSV shows when the DW1000 is
     awake (not in the firmware yet; a one-line follow-up).
4. Hub and one anchor on their usual power, hub on USB (its COM port is `--hub`). The board
   measured is a **tag**. Flash it over J-Link: `tools\ncs.cmd west flash -d dwm1001_twr\b_basetag`.

**Measurement matrix (each run 30 s, `--battery-mah` = your battery):**

| Run label | Tag build | Scenario | Command |
| --- | --- | --- | --- |
| `base-idle` | baseline | tag listening, hub idle | `python tools/ppk2_profile.py measure --label base-idle --mode ampere` |
| `base-track` | baseline | hub tracking at 10 Hz | `... --label base-track --mode ampere --hub COMx --hub-cmd "uwb scan 3" --hub-cmd "uwb mode track" --settle 5 --hub-stop "uwb stop"` |
| — | flash `b_lptag` | | `tools\ncs.cmd west flash -d dwm1001_twr\b_lptag` |
| `lp-idle` | low power | as base-idle | |
| `lp-track` | low power | as base-track | (also logs `uwb lp` via `--dut COMy`) |
| `lp-sleeptest` | low power | DW1000 sleeping 90 ms per cycle, no hub | `... --label lp-sleeptest --dut COMy --dut-cmd "uwb sleeptest 300 90"` |
| `lp-noadv` (optional) | low power + `-DCONFIG_FLEET_BT_SLOW_ADV=n` | as lp-track | isolates the advertising saving |

Then `python tools/ppk2_profile.py compare GeneratedFiles/ppk2/base-track.json GeneratedFiles/ppk2/lp-track.json --md GeneratedFiles/ppk2/track.md`
(and the same for idle). Commit `GeneratedFiles/ppk2/` with the results and paste the
tables into the README for the assignment's before/after metrics.

A prompt for that session: *"Read docs/closed-loop-hil-plan.md, Part 2 runbook. Run the
measurement matrix with the PPK2, check the pass conditions, commit the results, and if
lp-track does not beat base-track by at least 30 %, find out why from the CSV (wake-up
length, missed polls) and iterate on the firmware."*

### Known limits and next steps (for the iteration loop)

1. **Idle listening dominates.** A tag that is not being tracked keeps its receiver on
   (~130 mA) so the hub can reach it. `lp-idle` will be no better than `base-idle`.
   Fixing that needs a protocol change: the hub repeats TRACK/DISCOVER for ~1 s and the
   tag listens with a low duty cycle (DW1000 sniff mode or sleep/listen windows), or
   Part 1's motion gating keeps a still tag asleep. This is the largest remaining win
   and the first thing to try after the measurements.
2. **Wake-up length.** `dwt_spicswakeup()` waits a fixed 5 ms for the crystal. Waiting
   for the PLL-lock status instead may cut the awake time per poll by ~3 ms; `uwb lp`
   reports the measured wake-up time.
3. **UART console.** The nRF52's UART receiver keeps its high-frequency clock running
   (~0.5–1 mA). Turning the console off on production tags is a candidate, but suspending
   it at runtime needs care so printk cannot block. Measure first.
4. **Not yet run on hardware.** Both builds compile; the deep-sleep path has not been
   exercised yet. Run `uwb sleeptest` on a tag before anything else in the PPK2 session.
