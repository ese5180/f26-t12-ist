# Closed-loop HIL plan (assignment 3.7): Saleae and PPK2

The instrumented checks: motion detection on the Saleae, low power on the PPK2. The
functional tests without instruments are in the [ist guide, section 3](../guides/ist-guide.md#3-test-procedures).

Hardware: DWM1001-DEV boards (nRF52832 + DW1000 + LIS2DH12), a Saleae Logic 8 (driven by
Claude through the `logic2` MCP server), a Nordic PPK2. Firmware: `dwm1001_twr` 1.7.

| Part | Feature | Instrument | Status |
| --- | --- | --- | --- |
| 1 | Tag motion detection; gating off at boot, on only by hub command | Saleae | **Done** 2026-11-15: checks A, B, C (50/50), D, E pass ([results](saleae-results-2026-11-15.md)) |
| 2 | Low power: tag DW1000 deep sleep, slow advertising, anchor sync, idle sleep, LED cost | PPK2 (+ Saleae) | Firmware done; deep sleep seen on the Saleae (check E). **No current measured yet** |

Rules for every session: never flash a board without asking whoever owns the bench (the hub
holds the calibration); flash without `--erase`; `uwb id` every port first, because roles
move between boards.

---

## Wiring: DWM1001-DEV

![DWM1001-DEV photo with the Saleae channels on J7 and GND on J10](img/dwm1001-dev-saleae-photo.png)

Component side up. **J7 pin 1** is the square pad at the top right of J7; **J10 pin 1** the
square pad at the top of J10's inner column; odd pins are in the square-pad row. If CH0/CH1
do not decode as I2C in check A, swap the rows.

![DWM1001-DEV Saleae and PPK2 connection points](img/dwm1001-dev-hil-wiring.png)

| Connect | Board point | nRF52832 | Signal |
| --- | --- | --- | --- |
| Saleae CH0 | J7 pin 5 | P0.29 | LIS2DH12 SDA (address 0x19) |
| Saleae CH1 | J7 pin 6 | P0.28 | LIS2DH12 SCL, 100 kHz |
| Saleae CH2 | J7 pin 4 | P0.27 | Marker: pulse per accelerometer interrupt |
| Saleae CH3 | J7 pin 7 | P0.23 | Marker: `moving` |
| Saleae CH4 / PPK2 D0 | J7 pin 8 | P0.13 | Marker: high while the DW1000 is awake |
| Saleae GND / PPK2 GND | J10 pin 9 | | Also J10 pins 6, 14, 20, 25 |
| PPK2 VIN / VOUT | J2 pin 2 / pin 1, with solder bridge **J4 opened** | | Module current only (3V4 rail) |

- **The markers exist on tags only** (`CONFIG_TWR_MOTION_MARKERS` depends on the tag role).
  On an anchor P0.13 does not move; measure anchors with the PPK2, or build the anchor with
  the marker code enabled first.
- J10 pins 3/5 are *not* the accelerometer bus (they are P0.15/P0.08). The bus is only on J7.
- J7 and J2 are not fitted: solder headers or use micro-grabbers. INT1 (P0.25) is inside the
  module; CH2 copies it.
- Logic level 3.4 V. The Logic 8 has a fixed threshold: use a 200 ns glitch filter on
  CH0/CH1. Sample digital at 10 MS/s.
- J4 is closed at the factory. Open it only for PPK2 work; a jumper on J2 restores normal
  operation.

Put a sticker with each board's UWB address (`uwb id`, e.g. `7715`) on it, so prompts can
name the board.

![Schematic excerpt: J7, J4/J2 and the DWM1001 module pins](img/schematic-u6-j7-j2.png)

![Schematic excerpt: J10 Raspberry Pi header](img/schematic-j10.png)

Source: *DWM1001 Module Development Board Datasheet* v1.4, page 14.

---

## Part 1: motion detection with the Saleae

Every DWM1001 has a LIS2DH12, so motion costs no parts. It lets the PC drop calibration
samples taken while a board was bumped, and lets a still tag poll less often. That must
never disturb calibration, so **detection always runs, but gating is off at every boot and
only a hub command turns it on.**

### Requirements

| ID | Requirement |
| --- | --- |
| MOT-01 | At boot, read WHO_AM_I (0x33 at 0x19) and print `@X ok` or `@X missing`; a missing sensor does not stop ranging |
| MOT-02 | 10 Hz low-power sampling, ±2 g, high-pass filter on the interrupt path, INT1 above `CONFIG_TWR_MOTION_THS_MG` (250 mg) |
| MOT-03 | No CPU polling: no I2C traffic between motion events |
| MOT-04 | `moving` set within 20 ms of the interrupt, cleared `CONFIG_TWR_MOTION_HOLD_MS` (2 s) after it; CH2 pulses per interrupt, CH3 follows `moving` |
| MOT-05 | Detection in every mode; `moving` sent in POLL/RESP/HELLO and the Memfault heartbeat; `@X 1` / `@X 0` on change |
| MOT-06 | Gating off at every boot and reset; never stored |
| MOT-07 | Gating changed only by the hub's `motion <addr\|all> on\|off`, acknowledged as `@X <addr> gating <0\|1>` |
| MOT-08 | The hub sends gating off when `scan`, `mode bench`, `mode field` or `mode idle` starts; a tag drops gating when its session ends |
| MOT-09 | Gated and still: keep tracking at 1 Hz (`CONFIG_TWR_MOTION_STILL_PERIOD_MS`), flag polls "still", back to full rate within one period of motion |
| MOT-10 | `motion selftest [ms]` runs the LIS2DH12 self-test, so the chain is exercised with nobody present |

Host side (SRS-03): a still, gated tag's position stays valid for 1.5 s, not 0.5 s.

### Checks

Capture CH0-CH4 as wired, I2C analyzer SDA = CH0, SCL = CH1. Save every `.sal` and CSV in
`GeneratedFiles/saleae/`; analysis scripts are in `GeneratedFiles/hil/`.

| Check | How | Pass |
| --- | --- | --- |
| A. Configuration (MOT-01, 02) | Trigger on the first CH1 falling edge, reset the tag, 2 s; export the I2C table | 0x0F reads 0x33; CTRL_REG1-4, INT1_CFG, INT1_THS, INT1_DURATION written as expected; SCL 100 kHz ±10% |
| B. Still and quiet (MOT-03) | 60 s timed capture, nobody touches the board | No I2C after start-up, no CH2 pulse, CH3 low |
| C. Self-test (MOT-04, 10) | Trigger on CH2 rising; send `motion selftest 200`; 50 times | CH2 pulse after the self-test write; CH3 up within 20 ms; CH3 down 2.0 s ±0.1 s after the self-test ends; 50/50 |
| D. Real motion (MOT-04) | Operator wiggles the tag (below) | CH3 up within 20 ms of the first CH2 pulse, down at least 2.0 s after the last (INT1 can stay high past its last edge) |
| E. Gating is hub-controlled (MOT-06..09) | Hub tracking the tag, CH4 shows each poll: boot, still 20 s → `motion <addr> on` → still 20 s → wiggle → `mode bench` → still 20 s → reboot tag → still 20 s | CH4 at 10 Hz in every phase except "on + still" (1 Hz); 10 Hz within 1 s of the wiggle, after `mode bench` and after the reboot |

### Operator on notification

There is no motor rig. For motion (D, E's wiggle) or guaranteed stillness (B, E's still
phases):

1. Claude arms the capture first (wiggle: trigger on CH2 rising, 5 s after; stillness: a
   timed capture).
2. Claude sends a push notification naming the board by its sticker: `Wiggle tag 7715 now
   for ~5 s, then set it down. Saleae is armed (2 min window).` or `Keep tag 7715 still for
   the next 60 s.`
3. No trigger in 2 minutes: one reminder. 2 more minutes: stop, mark the check **skipped:
   operator not available**, carry on.
4. When done: `Done, tag 7715 can be left alone`, then analyse and report.

Any CH2 pulse in a "still" window invalidates it; rerun.

### What was done (2026-11-15)

Implemented in `9f9ecdc` (`motion.c`, `uwb_node.c`, `hub.c`, overlay); flashed tag 6b36 and
hub 7715 without `--erase`; checks A, B, C, E passed in `e2d42a7`, D in `9feea96` (3
interrupts, CH3 up 0.62 ms after the first, down 2.30 s after the last). The checks found
and fixed four defects: LIS2DH12 missing at boot (first I2C transfer NACKed), an I2C
interrupt storm that could disable detection, a marginal 400 kHz bus (now 100 kHz), and a
low-power tag losing its DW1000 after a reboot during tracking (now woken through chip
select at boot). Details: [`saleae-results-2026-11-15.md`](saleae-results-2026-11-15.md).

---

## Part 2: low power with the PPK2

### What is built

`CONFIG_TWR_LOW_POWER` is on by default for **tags and anchors** (never the hub). Each
option can be turned off alone for A/B runs, and most are also switched at run time by the
hub (`lowpower ...` on the host), so A/B often needs no second build.

| Option | What it does | Run-time switch |
| --- | --- | --- |
| `CONFIG_TWR_LP_DW_SLEEP` | Tag: DW1000 in deep sleep (~1 µA) instead of idle (~13 mA) between polls; woken 7 ms before its slot | `lowpower --tags on\|off` |
| `CONFIG_TWR_LP_ANCHOR_SYNC` | Anchor: receives only in the tag slots, re-synced every 5 s, instead of all the time (~130 mA) | `lowpower --anchors on\|off` |
| `CONFIG_TWR_LP_IDLE_SLEEP` | Between sessions: anchors and tags sleep and listen 2 ms per interval (default 1 s) for the hub's wake burst | `lowpower --idle on\|off` |
| `CONFIG_FLEET_BT_SLOW_ADV` | Bluetooth advertising every 1-1.2 s instead of 30-60 ms | build only |

Board shell: `uwb lp` prints `@L lp <sleeps> <wake_fail> <wake_us_last> <wake_us_max>
<asleep_ms> <uptime_ms>`, `@L idle <listens> <heard> <wakes> <asleep_ms> <awake_ms>` and on
anchors `@L async ...`. `uwb sleeptest [cycles] [sleep_ms]` runs sleep/wake cycles on one
board: `@L done <cycles> <bad> <resets> ...`, with `bad` and `resets` 0.

### Pass conditions

| Requirement | Pass |
| --- | --- |
| HRS-05: a tag runs 4 h or more on one battery | Mean current × 4 h ≤ battery capacity (`--battery-mah`; the script prints PASS/FAIL) |
| SRS-01 not regressed (10 fixes/s) | One `@K` per tag cycle; no more `@F` than the baseline |
| Sleep is safe | `uwb sleeptest 1000 90`: `bad 0 resets 0` |
| Idle sleep target | An asleep board at 5% of an always-listening anchor or less (about 6.5 mA) |
| Low power worth having | `lp-track` at least 30% below `base-track`; if not, find out why from the CSV (wake-up length, missed polls) |

### Set-up (once)

1. `git pull`. Build the two tag variants:

   ```powershell
   tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_basetag dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y -DCONFIG_TWR_LOW_POWER=n
   tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_lptag   dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y
   ```

2. `pip install ppk2-api pyserial`; connect the PPK2 (DATA/POWER port); check it with
   `python -c "from ppk2_api.ppk2_api import PPK2_API; print(PPK2_API.list_devices())"`.
3. Wire the measured board (a tag): open J4, header on J2.
   - **Ampere-meter mode (recommended):** PPK2 VIN → J2 pin 2, VOUT → J2 pin 1, GND → J10
     pin 9. The board stays on USB. Pass `--mode ampere --voltage-mv 3400`.
   - Source-meter mode: VOUT 3400 mV → J2 pin 1, GND → J10 pin 9, J2 pin 2 open. Pass
     `--mode source --voltage-mv 3400` (the script defaults to 3300).
   - Logic port D0 ← J7 pin 8 (DW1000 awake), VCC reference → 3V4.
   - The J-Link UART leaks a little: fine for before/after; for absolute figures repeat one
     run with USB unplugged (source mode).
4. Hub and one anchor on their usual power, hub on USB (`--hub COMx`). Flash the tag:
   `tools\ncs.cmd west flash -d dwm1001_twr\b_basetag`.
5. Afterwards: jumper on J2.

### Measurement matrix

Each run 30 s. `measure` below is `python tools/ppk2_profile.py measure --mode ampere
--voltage-mv 3400 --battery-mah <your battery>`.

| Run | Tag build | Scenario | Command |
| --- | --- | --- | --- |
| `base-idle` | baseline | hub idle, tag listening | `measure --label base-idle` |
| `base-track` | baseline | hub tracking at 10 Hz | `measure --label base-track --hub COMx --hub-cmd "uwb scan 3" --hub-cmd "uwb mode track" --settle 5 --hub-stop "uwb stop"` |
| | flash `b_lptag` | | `tools\ncs.cmd west flash -d dwm1001_twr\b_lptag` |
| `lp-idle` | low power | hub idle, idle sleep off (`uwb lp idle off` on the hub first), tag listening | as `base-idle` |
| `lp-track` | low power | as `base-track` | add `--dut COMy` to log `uwb lp` |
| `lp-asleep` | low power | after a tracking session ended with idle sleep on (`uwb lp idle on`, track, stop) | as `base-idle` |
| `lp-sleeptest` | low power | 90 ms sleep cycles, no hub | `measure --label lp-sleeptest --dut COMy --dut-cmd "uwb sleeptest 300 90"` |
| `lp-noadv` (optional) | low power + `-DCONFIG_FLEET_BT_SLOW_ADV=n` | as `lp-track` | isolates the advertising saving |

Then `python tools/ppk2_profile.py compare GeneratedFiles/ppk2/base-track.json
GeneratedFiles/ppk2/lp-track.json --md GeneratedFiles/ppk2/track.md` (and the same for idle
and asleep). Commit `GeneratedFiles/ppk2/` and put the tables in the root README.

Further A/B runs on the low-power build, no reflash needed:

1. `lowpower --tags off` against on, tracking at 10 Hz.
2. A gated, still tag (1 s polls, `devices --gating tag1=on`) against a moving one.
3. Anchor (PPK2 on the anchor): `lowpower --anchors off` against on, at `--sync-ms 5000`
   and 2000.
4. **Guidance LEDs:** the tag guiding with both pairs lit (`uwb guide 0x11` by hand: led0
   and led2 at the far rate; also `0x33`, near) against the same tag on its mark with the
   LEDs dark. While any LED is
   lit the 20 ms LED timer and the PWM keep the CPU and its clock awake. No number is
   claimed until this is measured.
5. Slow advertising: advertising interval about 1 s on the Logic port or a phone.

### Anchor low power (dwm1001_twr 1.5): instrumented check

Functional steps are in the ist guide (D7). With instruments: PPK2 on the anchor,
`--anchor-lp on` against `off` while tracking. (The Saleae P0.13 marker is tag-only; see
*Wiring*.)

### Idle sleep between sessions (2026-11-28, dwm1001_twr 1.7)

When tracking stops the hub puts every identified anchor and tag to sleep; each listens
for 2 ms once per interval and wakes on the hub's burst. Estimate: about 1.5 mA at 1 s.
Functional steps are in the ist guide (D8). With instruments:

1. [ ] Saleae on P0.13 (J7 pin 8) of a sleeping **tag**: one pulse of about 9 ms per second,
   matching `uwb lp`'s `@L idle` counters. During a wake-up, `@L idle 0 wake <listens>
   <heard>` shows at least one frame heard. Missed wake-ups mean the 2 ms listen is shorter
   than twice the hub's WAKE spacing (`IDLE_LISTEN_US`, `IDLE_FRAME_US` in `hub.c`).
2. [ ] PPK2 (`lp-asleep` above): an asleep tag, and an asleep anchor, against an
   always-listening one. Pass at 6.5 mA or less.

### Known limits and next steps (for the iteration loop)

1. **Idle listening** was the largest draw (~130 mA per board); idle sleep in 1.7 addresses
   it, not yet measured. Any idle duty cycling must follow MOT-06..08: off at boot, enabled
   only by the hub, never during `scan`, `bench` or `field`.
2. **Wake-up length:** `dwt_spicswakeup()` waits a fixed 5 ms for the crystal; waiting for
   PLL lock may save about 3 ms per poll. `uwb lp` reports the measured wake-up time.
3. **UART console:** its receiver keeps the high-frequency clock on (~0.5-1 mA). Measure
   before turning it off on production tags.
4. **Nothing measured yet.** Run `uwb sleeptest` on a tag before anything else in the PPK2
   session.

Prompt for that session: *"Read docs/hil/closed-loop-hil-plan.md, Part 2. Run the
measurement matrix with the PPK2, check the pass conditions, commit the results, and if
lp-track does not beat base-track by at least 30 %, find out why from the CSV and iterate on
the firmware."*
