# Closed-loop HIL plan (assignment 3.7): Saleae feature + PPK2 low-power mode

Hardware: 3 × DWM1001-DEV (nRF52832 + DW1000 + on-module LIS2DH12 accelerometer),
Saleae Logic (Logic 2 automation, reached by Claude through the `logic2` MCP server),
Nordic PPK2 (on a second computer, later). Firmware: `dwm1001_twr` (hub / anchor / tag
roles, NCS v3.4.0).

| Part | Feature                                                                                            | Verified with                                                                                | Status                                                                                                                                                                                                                                    |
| ---- | -------------------------------------------------------------------------------------------------- | -------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1    | LIS2DH12 motion detection on the tag; motion gating **off at boot, enabled only by the hub** | Saleae: I2C decode + marker timing; accelerometer self-test; operator wiggle on notification | **done**: Saleae checks A, B, C (50/50), E pass; D detects real motion (hold 2.3 s after the last pulse, by design: it follows the INT1 level). Results: [`GeneratedFiles/saleae/RESULTS.md`](../GeneratedFiles/saleae/RESULTS.md) |
| 2    | Tag low-power mode: DW1000 deep sleep between polls, slow BLE advertising                          | PPK2 before/after; Saleae for the poll timing                                                | **firmware done and builds** (commit `3b370ab`), run on hardware. Average tag current decreased from 17.10 mA to 4.46 mA                                                                                                          |

---

## Where to connect: DWM1001-DEV pinout

![DWM1001-DEV photo with the Saleae channels on J7 and GND on J10](img/closed-loop/dwm1001-dev-saleae-photo.png)

The photo is the board as seen from the component side (datasheet Figure 11; the red
boxes are the datasheet's own J-Link markings). Orientation comes from the square pads:
**J7 pin 1 is the square pad at the top right of J7**, and **J10 pin 1 is the square pad
at the top of J10's inner column**. Pin numbers assume the usual two-row order, with odd
pins in the square-pad row. Saleae check A confirms it: if CH0/CH1 decode as I2C, the
order is right; if not, swap the two rows.

![DWM1001-DEV Saleae and PPK2 connection points](img/closed-loop/dwm1001-dev-hil-wiring.png)

The source is the schematic in the *DWM1001 Module Development Board Datasheet* v1.4
(Decawave/Qorvo, 2021), page 14. The highlighted excerpts are below. Green is the
accelerometer I2C bus, orange the module GPIOs used as firmware markers, purple the
module-current measurement point, and red the pins **not** to use.

![Schematic excerpt: J7, J4/J2 and the DWM1001 module pins](img/closed-loop/schematic-u6-j7-j2.png)

![Schematic excerpt: J10 Raspberry Pi header](img/closed-loop/schematic-j10.png)

| Connect               | Board point                                                          | Module pin   | nRF52832 | Notes                                                                   |
| --------------------- | -------------------------------------------------------------------- | ------------ | -------- | ----------------------------------------------------------------------- |
| Saleae CH0            | **J7 pin 5**                                                   | 14 (I2C_SDA) | P0.29    | LIS2DH12 data, address 0x19                                             |
| Saleae CH1            | **J7 pin 6**                                                   | 15 (I2C_SCL) | P0.28    | LIS2DH12 clock, 100 kHz (400 kHz was marginal on the internal pull-ups) |
| Saleae CH2            | **J7 pin 4**                                                   | 13 (GPIO_27) | P0.27    | firmware marker: pulse on every accelerometer interrupt                 |
| Saleae CH3            | **J7 pin 7**                                                   | 16 (GPIO_23) | P0.23    | firmware marker: tag's `moving` state                                 |
| Saleae CH4 / PPK2 D0  | **J7 pin 8**                                                   | 17 (GPIO_13) | P0.13    | firmware marker: high while the DW1000 is awake                         |
| Saleae GND / PPK2 GND | **J10 pin 9**                                                  | GND          |          | also J10 pins 6, 14, 20, 25                                             |
| PPK2 VIN / VOUT       | **J2 pin 2 / pin 1**, after opening solder bridge **J4** | 12 (VCC)     |          | module current only (3V4 rail, about 3.4 V)                             |

Things to know before clipping on:

- **J10 pins 3 and 5 are not the accelerometer bus.** They are labelled SDA/SCL for the
  Raspberry Pi, but they go to module pins 23/25 (P0.15/P0.08). The LIS2DH12 bus comes
  out only on **J7**.
- **J7 and J2 are marked DNF** (not fitted) in the schematic. Expect bare 0.1" pads: solder
  a 2×4 pin header on J7 and a 2-pin header on J2, or use micro-grabbers. Pin 1 is the
  square pad. The photos in the datasheet are too small to show where J7 and J2 are, so
  find them by silkscreen. If you're unsure, send Claude a photo of the board to check.
- **LIS2DH12 INT1 (P0.25) is inside the module** and can't be probed. The firmware
  copies it to the CH2 marker in its interrupt handler, so the timing chain starts at CH2.
- The marker pins (P0.27, P0.23, P0.13) are unused by the board and the current
  firmware. Part 1 added them (`CONFIG_TWR_MOTION_MARKERS`, `zephyr,user` `twr-mark-gpios` in the overlay).
- Logic level is 3.4 V (3V4 rail). Set the Saleae digital threshold to 3.3 V.
- **J4 is a solder bridge, closed at the factory.** Open it only for PPK2 work. With a
  header on J2, a jumper shunt on J2 restores normal operation without re-soldering.

Label each board with its UWB address (from `uwb id`, e.g. `7715`) on a sticker, so the
notifications in the tests below can name the board to pick up.

---

## Part 1: motion detection, verified with the Saleae

### Why this feature

Every DWM1001 module already has an ST LIS2DH12 accelerometer on the nRF52's I2C bus,
so no extra parts are needed. It serves the product two ways:

- **Calibration quality:** bench and field calibration assume the boards are still. A
  tag that reports motion lets the PC throw out samples taken while someone bumped it.
- **Power:** a tag on a still performer or a prop on its mark can range less often.

That second use must never interfere with calibration, where every board sits still on
a table or the floor and must keep answering. So **detection is always on, but gating
(changing the tag's radio behaviour because it is still) is off at every boot.** Only an
explicit hub command turns it on, and nothing else does.

### Requirements (the prompt starts from these)

| ID     | Requirement                                                                                                                                                                                                                                                                                                   |
| ------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| MOT-01 | On boot the tag shall identify the LIS2DH12 (WHO_AM_I = 0x33 at I2C address 0x19) and print `@X ok` or `@X missing`. A missing sensor shall not stop ranging.                                                                                                                                             |
| MOT-02 | The tag shall configure the LIS2DH12 for low-power 10 Hz sampling, ±2 g, with the **high-pass filter on the interrupt path** (so gravity does not trip it), and INT1 asserting when any axis exceeds a configurable threshold (default 0.25 g, `CONFIG_TWR_MOTION_THS_MG`).                          |
| MOT-03 | The CPU shall not poll the accelerometer: between motion events there shall be no I2C traffic.                                                                                                                                                                                                                |
| MOT-04 | The firmware shall set the tag's `moving` state within 20 ms of the accelerometer interrupt and clear it after `CONFIG_TWR_MOTION_HOLD_MS` (default 2000 ms) without motion. Markers: CH2 pulses on each interrupt, CH3 follows `moving`.                                                               |
| MOT-05 | Motion detection shall run in every mode, gated or not. The tag shall report `moving` to the hub in its RESP/HELLO frames and in the Memfault heartbeat, and print `@X 1` / `@X 0` on change, so the PC can reject calibration samples taken while a board moved.                                       |
| MOT-06 | **Motion gating shall be disabled at every boot and reset.** The setting shall not be stored in flash or settings, and an OTA update or reboot shall always come up disabled.                                                                                                                           |
| MOT-07 | Gating shall be enabled or disabled **only by a hub command** addressed to the tag: hub shell `motion <addr\|all> on\|off`, carried over UWB and acknowledged by the tag (`@X <addr> gating <0\|1>`). No local event (motion, stillness, timeout, BLE) shall enable it.                                |
| MOT-08 | The hub shall send `motion all off` when it starts `mode bench`, `mode field`, `mode idle` or `scan`. A tag shall also drop back to disabled when its tracking session ends (hub's `next = 0`, or two missed hub answers).                                                                        |
| MOT-09 | While gating is enabled and the tag is still, it shall keep tracking at a reduced rate (default 1 Hz, `CONFIG_TWR_MOTION_STILL_PERIOD_MS`) rather than stop, flag its polls as "still", and return to the hub's full rate within one period of the next interrupt. It shall keep answering every hub frame. |
| MOT-10 | `motion selftest [ms]` (tag shell, test builds) shall turn on the LIS2DH12 self-test for `ms` milliseconds so the interrupt chain can be exercised without anyone moving the board.                                                                                                                       |

Host-side consequence (not firmware): **SRS-03** marks a position stale after 500 ms.
With gating enabled, a still tag reports only once a second, so the host must treat a
position flagged "still" as valid until the next report or motion. Update SRS-03 and the
host program in the same change as MOT-09.

### Closed-loop steps (one Claude/Hapimatic session, commit after each step)

1. **Prompt:** "Implement MOT-01..10 in dwm1001_twr for the tag role, and the
   `motion` command plus MOT-08 on the hub. Use Zephyr's LIS2DH driver (`st,lis2dh12`,
   alias `accel0`) with a trigger on INT1, add the three marker GPIOs (P0.27, P0.23,
   P0.13) in `boards/decawave_dwm1001_dev.overlay`, and keep everything under
   `CONFIG_TWR_MOTION`. Build hub, anchor and tag and check each fits its slot."
2. Flash **one tag board only** (never the hub you're using) over J-Link:
   `tools\ncs.cmd west flash -d dwm1001_twr\b_<tag build>` (no `--erase`, so the stored
   calibration survives). Flash the hub only if step 1 changed it.
3. Run the checks below. Save every capture (`.sal`) and CSV under
   `GeneratedFiles/saleae/` and commit them with the code.

Step 1 build results (NCS v3.4.0, slot 196,272 B, `CONFIG_TWR_MOTION` default on for tag and hub):

| Build                    | Command (extra CMake args)                                 | Flash     | Before    |
| ------------------------ | ---------------------------------------------------------- | --------- | --------- |
| tag (low power + motion) | `-DCONFIG_TWR_ROLE_TAG=y` → `dwm1001_twr\b_tag`       | 177,544 B | 167,536 B |
| hub                      | `-DCONFIG_TWR_ROLE_HUB=y` → `dwm1001_twr\b_hub`       | 175,732 B | 174,116 B |
| anchor (no motion)       | `-DCONFIG_TWR_ROLE_ANCHOR=y` → `dwm1001_twr\b_anchor` | 166,632 B |           |

(Sizes after the fixes from steps 2-3.) Steps 2-3 were run on 2026-11-15: tag 6b36 and,
because step 1 added the `motion` command, hub 7715 were flashed without `--erase`
(calibration kept). The checks found four firmware defects, all fixed and re-tested:
LIS2DH12 missing at boot, an I2C interrupt storm that could disable detection, a
marginal 400 kHz bus, and a low-power tag losing its DW1000 after a reboot during
tracking. Details and every capture: `GeneratedFiles/saleae/RESULTS.md`; the analysis
scripts are in `GeneratedFiles/hil/`.

### Saleae checks

All captures: CH0–CH4 as in the pinout table, 3.3 V threshold, digital 10 MS/s (I2C at
400 kHz needs at least 4 MS/s), I2C analyzer SDA = CH0, SCL = CH1.

| Check                                                       | How it runs                                                                                                                                                                                                      | Pass                                                                                                                                                                                                                                                                                                                                                                     |
| ----------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| **A. Configuration** (MOT-01, MOT-02)                 | Capture triggered on the first CH1 falling edge, then reset the tag with `nrfutil device reset` / `west flash` reset; 2 s. Export the I2C table.                                                             | read of 0x0F returns 0x33; writes to CTRL_REG1 (0x20), CTRL_REG2 (0x21, HP filter on IA1), CTRL_REG3 (0x22), CTRL_REG4 (0x23), INT1_CFG (0x30), INT1_THS (0x32), INT1_DURATION (0x33) carry the expected values; SCL 100 kHz ±10 % (was 400 kHz; see the results)                                                                                                       |
| **B. Still and quiet** (MOT-03)                       | 60 s timed capture; nobody touches the board (see notification below).                                                                                                                                           | no I2C frames after start-up, no CH2 pulses, CH3 stays low                                                                                                                                                                                                                                                                                                               |
| **C. Self-test, unattended** (MOT-04, MOT-10)         | Capture triggered on CH2 rising; Claude sends `motion selftest 200` on the tag console; repeat 50 times.                                                                                                       | the CTRL_REG4 self-test write is followed by a CH2 pulse; CH3 rises within 20 ms of CH2; INT1_SRC read shows the axis flags; CH3 falls 2.0 s ±0.1 s after self-test ends; 50/50                                                                                                                                                                                         |
| **D. Real motion, operator on notification** (MOT-04) | See procedure below.                                                                                                                                                                                             | at least one CH2 pulse while you wiggle; CH3 rises within 20 ms of the first pulse and falls 2.0 s ±0.1 s after the motion ends, i.e. after INT1 drops. INT1 is inside the module and a real motion holds it high past its last rising edge, so on the Saleae this shows as CH3 falling at least 2.0 s after the last CH2 pulse (2.0 s + however long INT1 stayed high) |
| **E. Gating is hub-controlled** (MOT-06..09)          | Hub tracking the tag; CH4 (DW1000 awake) shows each poll. Sequence: boot, still 20 s → `motion <addr> on` → still 20 s → wiggle (notification) → `mode bench` → still 20 s → reboot tag → still 20 s. | CH4 at 10 Hz in every phase **except** "on + still" (1 Hz); back at 10 Hz within 1 s of the wiggle; 10 Hz again after `mode bench` and after the reboot (gating came up disabled)                                                                                                                                                                                |

Check C uses the LIS2DH12's built-in self-test: it moves the sensor's proof mass
electrostatically, so the real MEMS-to-firmware chain is exercised with no one present.
It proves the chain and that the threshold sits below the self-test step (the step size
varies by part; check the datasheet's min/max). It can't show how sensitive the tag is
to a real body, which is what check D covers.

### Operator-in-the-loop: notification when to move the tag

There is no motor rig. When a check needs real motion (D, and the wiggle step of E) or
guaranteed stillness (B, and the "still" phases of E), Claude asks you through a push
notification and waits for the Saleae to see it:

1. Claude arms the capture first: for a wiggle, a digital trigger on CH2 rising with
   `afterTriggerSeconds` 5; for stillness, a timed capture.
2. Claude sends a notification (Claude Code `PushNotification`; it also reaches your phone
   when Remote Control is connected), naming the board by its sticker, for example:
   - `Wiggle tag 7715 now for ~5 s, then set it down. Saleae is armed (2 min window).`
   - `Keep tag 7715 still and untouched for the next 60 s (stillness check B).`
3. Claude waits on the capture (`wait_capture`). If nothing triggers within 2 minutes it
   sends one reminder; after 2 more minutes it stops the capture, records the check as
   **skipped: operator not available**, and carries on with the unattended checks.
4. When the capture completes, Claude sends `Done, tag 7715 can be left alone`, analyses
   the capture, and reports the pass/fail in the session.

Stillness checks can't detect a bump, but motion detection can: any CH2 pulse during a
"still" window invalidates that window, and Claude re-runs it.

### What was done (2026-11-15)

| Step             | Commit      | What                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                  |
| ---------------- | ----------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1. Implement     | `9f9ecdc` | MOT-01..10 on the tag (`dwm1001_twr/src/motion.c`, `uwb_node.c`), the `motion` command and MOT-08 on the hub (`hub.c`), marker GPIOs and `accel0` in the overlay, all under `CONFIG_TWR_MOTION`. Tag, hub and anchor build and fit the 196,272 B slot.                                                                                                                                                                                                                                                    |
| 2. Flash         | `e2d42a7` | Tag 6b36 (J-Link 760228289, COM6) and, because step 1 changed it, hub 7715 (J-Link 760228277, COM5), both without `--erase`; stored calibration kept.                                                                                                                                                                                                                                                                                                                                                               |
| 3. Saleae checks | `e2d42a7` | A, B, C (50/50) and E pass. They found four defects, fixed and re-tested in the same commit: LIS2DH12 missing at boot (first I2C transfer NACKed; now deferred init plus WHO_AM_I retries), an I2C interrupt storm that could disable detection for good (now not latched, rising edge, hold follows the INT1 level, re-arm safety net), a marginal 400 kHz bus (now 100 kHz), and a low-power tag losing its DW1000 when rebooted while tracking (now woken through chip select at boot). SRS-03 updated for MOT-09. |
| 3. Check D       | `9feea96` | Operator wiggled tag 6b36 for 2-3 s: 3 interrupts, CH3 up 0.62 ms after the first, down 2.30 s after the last (INT1 held high about 0.3 s past its last edge; criterion above reworded accordingly).                                                                                                                                                                                                                                                                                                                  |

Every capture, CSV and the pass/fail details: [`GeneratedFiles/saleae/RESULTS.md`](../GeneratedFiles/saleae/RESULTS.md);
analysis and bench scripts: `GeneratedFiles/hil/`. Host program: motion gating per tag
(`devices --gating`, the window's **Motion gating** checkbox), applied by `track` through
the hub's `motion` command each time a tag shows up, and the SRS-03 "still" rule in the
window's Tags table (see `host/README.md`, *Motion gating*).

---

## Part 2: low-power mode, verified with the PPK2

### What was implemented (commit `3b370ab`)

Kconfig `CONFIG_TWR_LOW_POWER` (default **y on tags**, never on the hub, n on anchors),
with two switches that can be turned off one at a time for A/B measurements:

| Option                       | What it does                                                                                                                                                                                                                                                                                                                                                                                                                                | Expected saving (datasheet figures, to be measured)              |
| ---------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------------- |
| `CONFIG_TWR_LP_DW_SLEEP`   | While tracking, the DW1000 goes into **DEEPSLEEP** (~1 µA) between the hub-scheduled polls instead of **IDLE** (~13 mA). The tag wakes it 7 ms before its slot through SPI chip select, restores the PHY configuration and antenna delay, and maps the next poll time from the CPU's 32 kHz clock back onto the DW1000's restarted clock, so the hub's schedule is kept. Falls back to a full chip reset if the wake-up fails. | ~10 mA at 10 Hz (DW1000 idle ~13 % of the time instead of ~95 %) |
| `CONFIG_FLEET_BT_SLOW_ADV` | Bluetooth advertising every 1–1.2 s instead of every 30–60 ms (the fleet layer reads this option; overAir and the hub are unchanged). OTA and Device Manager still work, they just take up to ~1 s longer to find the board.                                                                                                                                                                                                              | a few hundred µA                                                |

New tag shell commands, all printing machine-readable `@L` lines:

- `uwb lp` → `@L lp <sleeps> <wake_fail> <wake_us_last> <wake_us_max> <asleep_ms> <uptime_ms>`
- `uwb sleeptest [cycles] [sleep_ms]` → runs deep-sleep/wake cycles on a **single board**
  (no hub needed) and checks the chip ID, channel configuration and antenna delay after
  every wake-up: `@L done <cycles> <bad> <resets> <wake_us_last> <wake_us_max>`.
  `bad` and `resets` must be 0.

The DW1000-awake marker on P0.13 (J7 pin 8, PPK2 D0) was not in this commit; it came
with Part 1's marker GPIOs, so the PPK2 CSV now shows each wake-up directly.

Build results (NCS v3.4.0, tag role, slot 196,272 B):

| Build       | Command (extra CMake args)                                                        | Flash                 |
| ----------- | --------------------------------------------------------------------------------- | --------------------- |
| baseline    | `-DCONFIG_TWR_ROLE_TAG=y -DCONFIG_TWR_LOW_POWER=n` → `dwm1001_twr\b_basetag` | 166,376 B             |
| low power   | `-DCONFIG_TWR_ROLE_TAG=y` → `dwm1001_twr\b_lptag`                            | 167,536 B             |
| hub (check) | `-DCONFIG_TWR_ROLE_HUB=y`                                                       | 174,116 B (unchanged) |

```powershell
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_basetag dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y -DCONFIG_TWR_LOW_POWER=n
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_lptag   dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y
```

`VERSION` is still 1.4.0. To ship the low-power build over the air instead of J-Link,
raise it (for example 1.5.0) first, because nRF Cloud does not offer the same version again.

### What the measurements must show

| Requirement                            | Pass condition                                                                              |
| -------------------------------------- | ------------------------------------------------------------------------------------------- |
| HRS-05: tag runs ≥ 4 h on one battery | mean current × 4 h ≤ battery capacity (the script prints PASS/FAIL for `--battery-mah`) |
| No regression of SRS-01 (10 fixes/s)   | hub still reports one `@K` per tag cycle; `@F` rate not higher than baseline            |
| Sleep is safe                          | `uwb sleeptest 1000 90` → `bad 0 resets 0`                                             |

### PPK2 session runbook (for the other computer)

**Set-up, done once with Claude in that session:**

1. `git pull`, then rebuild both tag variants (commands above).
2. `pip install ppk2-api pyserial`; connect the PPK2 (USB "DATA/POWER" port). Check it is
   found: `python -c "from ppk2_api.ppk2_api import PPK2_API; print(PPK2_API.list_devices())"`.
3. **Wiring** (see the pinout diagram above). The DEV board also has the J-Link chip,
   regulator and LEDs, which would swamp the module's current, so measure only the
   module's supply:
   - Open solder bridge **J4** and fit a 2-pin header on **J2** (marked DNF).
   - **Ampere-meter mode (recommended):** PPK2 **VIN → J2 pin 2** (3V4 rail from the board
     regulator), **VOUT → J2 pin 1** (module VCC), **GND → J10 pin 9**. The board stays on
     USB, so the console and J-Link still work. Pass `--mode ampere --voltage-mv 3400`
     (the voltage is used only for the power figure).
   - Source-meter mode (alternative): PPK2 **VOUT 3400 mV → J2 pin 1**, GND → J10 pin 9,
     J2 pin 2 left open. Pass `--mode source --voltage-mv 3400`. The script's default is
     3300 mV, so set it explicitly: the module normally runs at 3.4 V.
   - Logic port (once the Part 1 markers exist): **D0 ← J7 pin 8** (DW1000 awake),
     logic-port VCC reference → 3V4, GND → GND.
   - The J-Link UART lines stay connected to the module through J14/J15 and may leak a
     little current. That's fine for before/after comparisons. For absolute figures,
     repeat one run with the USB unplugged (source-meter mode).
   - Put a jumper shunt on J2 when you're done, so the board works without the PPK2.
4. Hub and one anchor on their usual power, hub on USB (its COM port is `--hub`). The board
   measured is a **tag**. Flash it over J-Link: `tools\ncs.cmd west flash -d dwm1001_twr\b_basetag`.

**Measurement matrix (each run 30 s, `--battery-mah` = your battery):**

| Run label               | Tag build                                    | Scenario                                | Command                                                                                                                                                  |
| ----------------------- | -------------------------------------------- | --------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `base-idle`           | baseline                                     | tag listening, hub idle                 | `python tools/ppk2_profile.py measure --label base-idle --mode ampere --voltage-mv 3400`                                                               |
| `base-track`          | baseline                                     | hub tracking at 10 Hz                   | `... --label base-track --mode ampere --voltage-mv 3400 --hub COMx --hub-cmd "uwb scan 3" --hub-cmd "uwb mode track" --settle 5 --hub-stop "uwb stop"` |
| —                      | flash `b_lptag`                            |                                         | `tools\ncs.cmd west flash -d dwm1001_twr\b_lptag`                                                                                                      |
| `lp-idle`             | low power                                    | as base-idle                            |                                                                                                                                                          |
| `lp-track`            | low power                                    | as base-track                           | (also logs `uwb lp` via `--dut COMy`)                                                                                                                |
| `lp-sleeptest`        | low power                                    | DW1000 sleeping 90 ms per cycle, no hub | `... --label lp-sleeptest --dut COMy --dut-cmd "uwb sleeptest 300 90"`                                                                                 |
| `lp-noadv` (optional) | low power + `-DCONFIG_FLEET_BT_SLOW_ADV=n` | as lp-track                             | isolates the advertising saving                                                                                                                          |

Then `python tools/ppk2_profile.py compare GeneratedFiles/ppk2/base-track.json GeneratedFiles/ppk2/lp-track.json --md GeneratedFiles/ppk2/track.md`
(and the same for idle). Commit `GeneratedFiles/ppk2/` with the results and paste the
tables into the README for the assignment's before/after metrics.

A prompt for that session: *"Read docs/closed-loop-hil-plan.md, Part 2 runbook. Run the
measurement matrix with the PPK2, check the pass conditions, commit the results, and if
lp-track does not beat base-track by at least 30 %, find out why from the CSV (wake-up
length, missed polls) and iterate on the firmware."*

### Anchor low power (2026-11-16)

Anchors used to receive all the time (about 130 mA, the warmest board). Now, while the hub
tracks, it broadcasts a schedule (`UWB_SCHED`) with every tag's slot. Each anchor keeps its
DW1000 in deep sleep and wakes only for those slots and for a re-sync every 5 s. It goes back
to receiving all the time when tracking ends, or within 15 s if the hub disappears. At boot
it always receives, as before. Design: `docs/superpowers/specs/2026-11-16-anchor-low-power-design.md`.

- Firmware: `CONFIG_TWR_LOW_POWER` is now on for anchors too. `CONFIG_TWR_LP_ANCHOR_SYNC=n` is
  the "always listening" baseline.
- Hub: `lp [anchors|tags] [on|off] [sync_ms]`, both on by default (re-sync every 5000 ms), and
  both switchable while tracking too. Tags follow at their next poll, anchors at the next sync
  slot. The tag switch travels in the TRACK command and in every hub RESP (`UWB_RESP_LP`). Tags
  report it back in their POLL (`UWB_MF_LP`), so a tag built without deep sleep shows up as
  "idle". Status lines: `@Y lp <anchors> <sync_ms> <tags>`, `@Y <addr> sync <0|1>`,
  `@Y <addr> stat <windows> <polls> <drift_us> <wake_fail> <lease_exp>` and
  `@Y <tag> sleep <0|1>`.
- Host: `istcal lowpower [--anchors on|off] [--tags on|off] [--sync-ms N]`, and the same as
  `track --anchor-lp/--tag-lp/--anchor-sync-ms`. The GUI has a **Low power** section with
  On/Off buttons for the anchors and the tags; the hub's current setting is lit up. Pressed while
  tracking, they take effect within one re-sync. Device details show each anchor's and tag's
  state.
- A/B measurements no longer need two builds: `lowpower --tags off` is the baseline tag,
  `--anchors off` the baseline anchor.

Hardware check (all three boards flashed with the new firmware):

1. `istcal track --seconds 30`. Each anchor prints "low power, receiving only in the hub's
   windows", and its summary shows windows ≈ polls and a re-sync drift of a few tens of µs.
   The @K rate matches `--anchor-lp off`.
2. On the anchor console: `@L sync 1 ...` at the start and `@L sync 0 end ...` at the end. A
   `scan` straight afterwards finds the anchor.
3. Unplug the hub mid-track: the anchor prints `@L sync 0 lease ...` within 15 s and answers
   the next scan.
4. Saleae on P0.13 of the anchor (DW1000 awake): high only around each tag slot (about
   15 ms per slot at 10 Hz) instead of all the time. PPK2 on the anchor: compare
   `--anchor-lp on` with `off`.



### Tag Low-Power Hardware Validation (2026-11-25)

The low-power feature was validated using two DWM1001-DEV boards configured as a hub and a tag. The PPK2 measured the tag current.

The hub was used as the sole ranging responder.

**Measured Results**

|                           | Low Power OFF | Low Power ON |
| ------------------------- | ------------- | ------------ |
| Average current           | 17.10 mA      | 4.46 mA      |
| Peak current              | 192.47 mA     | 191.70 mA    |
| Time                      | 10 s          | 10 s         |
| Charge                    | 171.03 mC     | 44.62 mC     |
| Average current reduction | —            | 73.92%       |

The tag automatically enters deep sleep between scheduled ranging cycles and wakes before the next measurement. The hub continued reporting successful ranging cycles after low-power mode was enabled.

### Known limits and next steps (for the iteration loop)

1. **Idle listening dominates.** A tag that is not being tracked keeps its receiver on
   (~130 mA) so the hub can reach it. `lp-idle` will be no better than `base-idle`.
   Fixing that needs a protocol change: the hub repeats TRACK/DISCOVER for ~1 s and the
   tag listens with a low duty cycle (DW1000 sniff mode or sleep/listen windows). Like
   motion gating, any such idle duty cycling must follow MOT-06..08: off at boot, enabled
   only by the hub, and never during `scan`, `bench` or `field`.
2. **Wake-up length.** `dwt_spicswakeup()` waits a fixed 5 ms for the crystal. Waiting
   for the PLL-lock status instead may cut the awake time per poll by ~3 ms; `uwb lp`
   reports the measured wake-up time.
3. **UART console.** The nRF52's UART receiver keeps its high-frequency clock running
   (~0.5–1 mA). Turning the console off on production tags is a candidate, but suspending
   it at runtime needs care so printk cannot block. Measure first.
