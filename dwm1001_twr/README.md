# dwm1001_twr – hub, anchor and tag firmware (DWM1001-DEV)

dwm1001_twr is one firmware for every DWM1001-DEV board in the system, built in three
roles. It ranges with asymmetric double-sided two-way ranging (DS-TWR) in a
**one poll, many responses** exchange, stores its calibration, and leaves all math to
the PC program in [`host/`](../host/README.md). It carries the [fleet layer](../fleet),
so every role image is delivered **over the air** through nRF Cloud and can itself be
updated again.

Building, flashing and releasing the images, and testing them, are step by step in the
[ist guide](../docs/guides/ist-guide.md) (section 1 and section 3). This file is the
reference for the firmware; the guide links here instead of repeating it.

**Status:** version 1.7 (anchor `1.7.1`, hub `1.7.2`, tag `1.7.3`, **protocol 5**) adds
idle sleep: when tracking stops the hub puts the anchors and tags to sleep and wakes them
before they are used again (`lp idle`, below). It builds for all three roles with NCS
v3.4.0 and the host's 226 tests pass against the simulated hub; **it has not been run on
hardware yet** (ist guide D8, HIL plan). Update the hub, anchors and tags together; boards
with older firmware keep listening and are never put to sleep.

Flash is tight. 1.7 app images: tag 182,432 B, hub 180,468 B (**RAM 96.63%**, the least
headroom in the project), anchor 171,952 B, of the 196,272 B slot
([`fleet/README.md`, *Flash budget*](../fleet/README.md#flash-budget) has the 1.6 signed
sizes).

Earlier versions: 1.6 (`1.6.1`/`.2`/`.3`, protocol 4) added target placement: the hub's
`guide` command, four guidance LEDs and a mark button on the tag
([below](#target-placement-leds-and-the-mark-button-tags)); bench checks of it started on
2026-11-26 (boot, protocol, motion). 1.5 added low power on the anchors and tags (`lp`),
1.4.0 the hub's `heartbeat`, 1.3.0 the roster and `mode`. The host program needs **1.4.0 or
later on the hub, the anchors and the tags**, 1.5 for the low power switches, 1.6 for scenes
and guidance and 1.7 for idle sleep. Up to 1.5, a set of five boards (one hub, three
anchors, one tag) has run `scan`, bench and field calibration and 2D tracking.

## Roles

| Role | How many | What it does | Bluetooth name | Power metric |
| --- | --- | --- | --- | --- |
| **hub** | 1 | Anchor at the origin of the coordinate frame. Takes commands from the PC over USB or Bluetooth, runs every exchange, forwards the raw results to the PC, and passes the PC's results (antenna delays, positions) back to the boards over UWB. | `ist-hub` | external |
| **anchor** | 1 or more | Fixed board. Listens; ranges when the hub asks; stores its antenna delay and position. | `ist-anchor` | external |
| **tag** | 1 or more | Tracked board. Same UWB behaviour as an anchor while idle. During tracking it starts the exchanges on the hub's schedule and **sleeps between them**, and reports the position the PC computes for it to nRF Cloud. | `ist-tag` | battery |

Each role reports its own Memfault Software Type, `ist-hub`, `ist-anchor` or `ist-tag`
(set in `CMakeLists.txt`), so `fleet_info`, nRF Cloud and the host program can tell
which role a board runs. Every board starts on plain overAir, which reports `ist`. Each
board is in its role's **cohort** in the nRF Cloud project (`hubs`, `anchors`, `tags`),
and each release holds only one role's `.signed.bin` as its single payload:

| Release | Software Type | Activated for |
| --- | --- | --- |
| First install, on boards still running overAir | `ist` | the role's cohort |
| Every later release | the role's type (`ist-hub`, ...) | the role's cohort |

After the first install a board reports its role's type, so it is only offered that
role's releases, and a hub image is never offered to a tag. Changing a board's role (a
tag into an anchor, say) means moving it to the new cohort and installing the new role's
`.signed.bin` once by hand, because a board that reports `ist-tag` is not offered an
`ist-anchor` release; no cable and no new overAir build ([ist guide, 1.6](../docs/guides/ist-guide.md#16-later-releases-role-changes-and-rollback)).

The smallest set is **three boards: one hub, one anchor, one tag**. Every command works
with it, and more anchors and tags only add data: the calibration and layout solves on
the PC use every board that answers.

Every board takes its 16-bit UWB address from its factory hardware ID, so boards of the
same role need no configuration. `scan` identifies them, and the hub only works with
boards it has identified. One anchor gives one dimension, each further anchor one more,
up to three.

## Building

Step by step: [ist guide, 1.3](../docs/guides/ist-guide.md#13-build-the-role-images). In
short: one sysbuild build per role (`-DCONFIG_TWR_ROLE_HUB=y`, `_ANCHOR=y`, `_TAG=y`) from
the same [`VERSION`](VERSION), whose `PATCHLEVEL` names the role (anchor `1`, hub `2`, tag
`3`); `tools\build_twr.cmd` with `TWR_COLLECT_ONLY=1` copies them to `dwm1001_twr\dist`
as `ist-<role>-v<version>.signed.bin` and `.elf`. A new release raises `VERSION_MINOR`.
Never add `-DFLEET=OFF` to a release build (the board would lose OTA). If the hub image
ever stops fitting its slot, `-DCONFIG_TWR_HUB_BLE=n` drops its Bluetooth link to the PC
(about 2 KB); use USB then.

### Low-power mode (tags and anchors)

Tags and anchors build with `CONFIG_TWR_LOW_POWER=y` by default (the hub has no low-power
build). Add `-DCONFIG_TWR_LOW_POWER=n` for the baseline of a power measurement
(`tools/ppk2_profile.py`). It turns on:

| Option | Role | What it does |
| --- | --- | --- |
| `CONFIG_TWR_LP_DW_SLEEP` | tag, anchor | Tag: while tracking, the DW1000 deep-sleeps (about 1 µA instead of 13 mA idle) between the hub-scheduled polls; the schedule is carried across the sleep on the CPU clock. Wake-up takes about 7 ms, so it only sleeps in gaps longer than about 12 ms |
| `CONFIG_TWR_LP_ANCHOR_SYNC` | anchor | While the hub tracks, it broadcasts a receive-window schedule (`UWB_SCHED` frame) with every tag's slot. An anchor that answers keeps its DW1000 asleep and wakes only for those windows and for the hub's re-sync every `sync_ms` (default 5 s), instead of receiving all the time. Off at boot; the anchor goes back to receiving all the time when the hub ends the session, or once 3 × `sync_ms` pass without a re-sync. An anchor built without it never answers a schedule and the hub treats it as always listening |
| `CONFIG_TWR_LP_IDLE_SLEEP` | tag, anchor | Between sessions: when tracking ends the hub broadcasts `UWB_SLEEP`; a listed board answers in its slot, then keeps its DW1000 in deep sleep and listens for 2 ms once per interval (100-10000 ms, default 1000, set by the host). Before the next command that needs the boards the hub sends `UWB_WAKE` frames back to back for a little longer than one interval; a board that hears one sleeps until the burst ends and then receives all the time again. Off at boot; a board whose DW1000 fails to wake also goes back to receiving all the time. Estimated average about 1.5 mA at 1 s against about 130 mA receiving (not measured). `=n` never answers SLEEP |
| `CONFIG_FLEET_BT_SLOW_ADV` | tag, anchor | Bluetooth advertises every 1-1.2 s instead of every 30-60 ms; Device Manager and the OTA take up to about a second longer to find the board |

Both radio savings are switched at run time by the hub's `lp` command (below), and both
are on by default. The hub keeps the setting until it restarts; it applies while a
session runs too (tags at their next poll, anchors at the next re-sync).

Shell on tags and anchors: `uwb lp` prints the counters, `@L lp <sleeps> <wake_fail>
<wake_us_last> <wake_us_max> <asleep_ms> <uptime_ms>`, and on anchors also `@L async
<windows> <polls> <syncs> <lease_exp> <drift_us_last> <drift_us_max>`. `uwb sleeptest
[cycles] [sleep_ms]` (default 20 cycles of 90 ms) runs a deep-sleep/wake self-test while
the board is idle (`@L start`, then `@L done ...`). An anchor prints `@L sync 1 <hub>
<epoch>` when it starts following a schedule and `@L sync 0 <why> ...` when it stops.
With idle sleep, `uwb lp` also prints `@L idle <listens> <heard> <wakes> <asleep_ms>
<awake_ms>` (awake_ms / (asleep_ms + awake_ms) is the DW1000's duty cycle while asleep), a
board prints `@L idle 1 <interval_ms>` when it goes to sleep and `@L idle 0 <wake|dw1000|shell>
<listens> <heard>` when it wakes, and `uwb idle off` wakes it at its next listen.

A reset of the nRF52 alone can catch the DW1000 in deep sleep, where its reset pin does
nothing; at boot the firmware then wakes it through chip select (`DW1000 was asleep at
boot`). The PPK2 measurement procedure is in
[`docs/hil/closed-loop-hil-plan.md`](../docs/hil/closed-loop-hil-plan.md).

### Motion detection (tags) and motion gating

`CONFIG_TWR_MOTION` (default on for tags and the hub, off on anchors) uses the
DWM1001's LIS2DH12 through Zephyr's LIS2DH driver (devicetree alias `accel0`): 10 Hz,
low power, ±2 g, high-pass filter on the interrupt path, any-motion interrupt on INT1
above `CONFIG_TWR_MOTION_THS_MG` (250 mg), not latched, on the rising edge. The CPU never
polls the sensor; between interrupts there is no I2C traffic. A tag is `moving` from the
first interrupt until `CONFIG_TWR_MOTION_HOLD_MS` (2 s) after INT1 was last high. The bus
runs at 100 kHz: on the DEV board only the nRF52's internal pull-ups hold it up, and
400 kHz produced glitches and NACKs. If an interrupt is ever not followed by the driver's
callback (a failed read), the trigger is re-armed (`@X rearm <rc>`). Saleae results:
[`docs/hil/saleae-results-2026-11-15.md`](../docs/hil/saleae-results-2026-11-15.md). It prints `@X ok` / `@X missing` at boot
(a missing sensor does not stop ranging) and `@X 1` / `@X 0` when `moving` changes, sends
the state to the hub in its POLL, RESP and HELLO frames, and reports `uwb_moving` and
`motion_events` in the Memfault heartbeat.

**Motion gating** (a still tag polls only every `CONFIG_TWR_MOTION_STILL_PERIOD_MS`, 1 s,
instead of every period) is off at every boot and is never stored. Only the hub's
`motion <addr|all> on|off` turns it on. The hub broadcasts "gating off" when `scan`,
`mode bench`, `mode field` or `mode idle` starts, and a tag turns it off itself when its
tracking session ends (`next = 0` or two missed hub answers). A still, gated tag keeps
answering the hub, flags its POLL "still", and comes back in the first reachable slot
after an interrupt (within one period). The hub expects no POLL in the slots it agreed
to leave out, so they produce no `@F` or `@K`.

Tag shell: `motion` prints `@X state <moving> <gating> <triggers> <int1_isrs>`, and `motion selftest
[ms]` turns on the LIS2DH12 self-test for `ms` (default 200) so the interrupt chain runs
without anyone moving the board (`@X selftest <ms>`, then `@X selftest end`).

Saleae markers (`CONFIG_TWR_MOTION_MARKERS`, pins in the overlay's `zephyr,user`
`twr-mark-gpios`): P0.27 (J7 pin 4) pulses on each accelerometer interrupt, P0.23 (J7 pin 7)
follows `moving`, P0.13 (J7 pin 8) is high while the DW1000 is awake (always high on a
tag built without `CONFIG_TWR_LP_DW_SLEEP`).

### Target placement: LEDs and the mark button (tags)

Version 1.6 lets the PC store where each tag should stand (a *scene*) and lets whoever
is pushing a stage flat onto its mark read the way from the tag's own four LEDs. The
PC works everything out; the board does no floating point and never knows where it is.
The host side (scenes, record and track mode, `scenes.json`) is in
[`host/README.md`](../host/README.md#scenes-and-target-placement); this is the firmware's
half. **The LEDs and the button have not been checked on hardware yet** (ist guide B4, Part E).

`CONFIG_TWR_GUIDE` (the LEDs and `uwb guide`) and `CONFIG_TWR_GUIDE_MARK_BUTTON` (the
button) are on by default for tags and not built into the hub or anchors. A tag built
without them behaves as 1.5 does.

**Protocol 4** (was 3) adds two flags. The hub's RESP to a tracking tag can carry
`UWB_RESP_GUIDE` (0x20) with one LED byte, appended after the low power byte. A tag's
POLL can carry `UWB_MF_MARK` (0x20): the button was pressed since the last poll. Nothing
else changes on the air.

**The LED byte.** Two bits per LED, `led0` in bits 0-1 up to `led3` in bits 6-7: 0 off,
1 far, 2 medium, 3 near (the distance band on that axis). All four LEDs are active-low, on the nRF52's P0.14, P0.30,
P0.22 and P0.31. The host lights at most one LED of each pair:

| LED | Pin | Colour | Means | Example byte |
| --- | --- | --- | --- | --- |
| `led0` | P0.14 | red | push downstage (-x) | `0x01` far, `0x03` near |
| `led1` | P0.30 | green | push upstage (+x) | `0x04`, `0x0c` |
| `led2` | P0.22 | red | push stage right (-y) | `0x10`, `0x30` |
| `led3` | P0.31 | blue | push stage left (+y) | `0x40`, `0xc0` |

The colours and which physical LED (D9 to D12) each alias drives are what the Zephyr
aliases say; **neither has been checked on a board** (ist guide, test B4).
An axis that is within tolerance has its LED dark, so both pairs dark is "on the mark".

| Pattern | What it looks like | Byte |
| --- | --- | --- |
| Far | Quick pulse, 400 ms period | 1 for that LED |
| Medium | 1 s period | 2 |
| Near | Slow pulse, 2 s period | 3 |
| No trusted fix | **All four LEDs together**, a hard 100 ms pip once a second (10% duty, no fade) | `0xff` |
| Mark recorded | One 100 ms flash of `led1` (green) only, on the edge into the value; the same byte again does not flash again | `0xfe` |
| Dark | Every LED off | `0x00` |

The pulse slows as the tag closes in, so the last few centimetres are a calm breath
rather than a frantic blink. With `CONFIG_TWR_GUIDE_PWM` (on for the DWM1001-DEV) the
LEDs are on PWM0, channel n on `led`n at 1 kHz, and an axis pulse fades up and down
(the duty follows a triangle, squared for the eye's response) up to the peak brightness:
`CONFIG_TWR_GUIDE_BRIGHTNESS` (default 100%) at boot, `uwb bright <1..100>` until the
next reboot. The pip and the mark flash switch hard at that peak. Without PWM (a board
with no `pwm-led0..3` aliases) the same periods are even 50% on/off blinks.

The pip is deliberately short and hard so it cannot be taken for an axis pulsing at a
single visible LED: the medium rate fades up and down, the lost-fix pip snaps on and is
mostly dark. Both are meant to be told apart through one LED; that has not been looked
at on a board.

One 20 ms `k_timer` drives all four LEDs. Its expiry function runs in the system timer
interrupt (RTC1, which also runs in sleep, so no high-frequency clock is held for it),
every period is a whole number of ticks so the LEDs never drift against each other, and
a changed byte restarts the phase on a clean edge. It never runs on the radio thread,
and stops when everything is dark; the PWM peripheral stops whenever every channel is
at 0%.

**Dark is the resting state.** The tag shows nothing at boot, and goes dark when:

- no guidance byte has arrived for **2.5 s** (a delayable work item re-armed by every
  byte, so it fires whether or not the DW1000 is asleep);
- the tracking session ends or two polls in a row go unanswered.

The 2.5 s is set by motion gating: a still, gated tag polls once a second, and guidance
only rides in the answer to a poll, so 1 s would let the LEDs drop out between polls.
The hub holds the latest byte per tag, drops one the host has not refreshed within 2 s,
and clears them all when the session ends, so a host that crashes leaves the tag dark in
about 2.5 s rather than re-sending an old "push upstage" for ever. `uwb guide <byte>` by
hand is a debugging aid: it has no dark timeout and stays lit until the next byte or the
end of a session.

**The button** (`sw0`, P0.2, active-low) is a raw GPIO interrupt with a 30 ms delayable
debounce, polled every 150 ms while held, so a held or bouncing press is one press. A
press is latched; the next POLL carries `UWB_MF_MARK`, and the latch is cleared when
that POLL has gone out. The hub prints `@X <addr> mark 1` for it. The latch **expires
after 10 s and is cleared when a tracking session starts**, so a press made while idle
cannot be delivered into a later scene. A tag only polls while tracking, so a press
made while idle is simply lost. The button does not wake a still, gated tag: its press
can expire before its next poll at the top of `CONFIG_TWR_MOTION_STILL_PERIOD_MS`. The
tag does not know whether the host is recording, on purpose, so a lost link can never
leave a tag able to record; the host decides, and the tag's confirmation flash (`0xfe`)
comes from the host once the mark is in the file. A press whose POLL the hub misses is
lost and gets no flash.

**The hub's `guide <addr> <byte>`** takes two hex digits and is accepted while a mode
runs, like `lp`. It is silent when it works. A malformed line (`guide 1 -1`, `guide 1
+f`, `guide 1 zz`, a value above `ff`) or an address that is the hub or an anchor
answers `@E guide: bad arguments`; an address the last `scan` did not identify answers
`@E <addr> not identified: scan first`. Outside a tracking session, or for a tag that is
not tracked, it is dropped without an answer, because the host's last lines can cross
the end of a session. The hub code is not behind `CONFIG_TWR_GUIDE`: it is inert until
a host sends `guide`.

On the tag, `uwb guide <byte>` (0 to 255, `0x` accepted) drives the LEDs by hand and
prints `@L guide <n>`.

**Mounting.** Two of the four LEDs are red, so the pairs are told apart by their
position in the column, not by colour. A tag must carry a physical index mark on its
enclosure's upstage end: see [*Mount a tag*](../docs/guides/ist-guide.md#211-mount-a-tag-the-index-mark).

### Board layer

The code names no board. It finds the DW1000 through the devicetree alias `uwb0`, set in
[`boards/decawave_dwm1001_dev.overlay`](boards/decawave_dwm1001_dev.overlay), which also
keeps Zephyr's own IEEE 802.15.4 driver off the chip. Zephyr picks
`boards/<board>.overlay` automatically. A board without one stops at CMake with
`dwm1001_twr: no 'uwb0' devicetree alias`. To support another DW1000 board, add its
overlay with the alias; the node needs `reset-gpios`, and `int-gpios` (the IRQ line) lets
the radio thread sleep instead of polling. Its fleet partitions come from the fleet layer's
own board layer (`fleet/boards/`).

## Checking a board

After the update the board advertises as `ist-hub`, `ist-anchor` or `ist-tag`. The boot
banner and the identity line (115200 8N1):

```text
*** ist hub v1.7.2 ***
@I 6b36 1dd877a33515cdf3 40584058 16445 1500 20261116 hub 5
```

`@I` fields: UWB address, hardware ID (the nRF Cloud device serial), factory antenna-delay
word (DW1000 OTP), antenna delay in use, reply delay (UWB µs, the first response slot),
calibration ID (0 = not calibrated; here the bench calibration of 2026-11-16), role,
protocol version (5 since 1.7, 4 in 1.6, 3 in 1.5). `uwb id` prints it again; `fleet_info`
prints `software: ist-hub 1.7.2`.

## How a measurement works

One exchange: an initiator I and up to 8 responders R0..Rn-1.

```text
I  -> all    POLL     names R0..Rn-1 and the slot timing
Rk -> I      RESP     at poll_rx  + resp + k * slot
I  -> all    FINAL    at poll_tx  + resp + n * slot + final, with I's POLL and
                      FINAL TX times and every RESP RX time
Rk -> hub    REPORT   at final_rx + resp + k * slot, with Rk's POLL RX, RESP TX
                      and FINAL RX times and its FINAL RX diagnostics
```

All transmissions are delayed TX at absolute DW1000 times, so CPU latency (SPI, Bluetooth
interrupts) only decides whether a slot is met, never the timestamps. The hub takes part
in or overhears every exchange, so it holds all four DS-TWR intervals for each pair: it
prints the integer range and the responder's signal diagnostics as one `@R` line, and the
PC does the rest. With n responders an exchange is 2n + 2 frames instead of 3n for n
separate exchanges; with four anchors, about 12 ms.

Default timing (UWB µs, 1 UWB µs = 1.026 µs): resp 1500, slot 1000, final 1000. The hub
sends its current values in every exchange, so `uwb timing` retunes all boards at run
time. Raise them if `@F ... 2` (late responses) shows up.

Other frames: DISCOVER / HELLO (who is there: role, hardware ID, factory and current
delay, calibration ID, stored position, firmware version, motion flags), CMD (hub tells a
board to run an exchange), SETCAL (store this antenna delay), SETPOS (this is your
position), MOTION (motion gating on or off), SCHED (the anchors' receive-window schedule)
and ACK. Radio
settings are channel 5, 64 MHz PRF, 6.8 Mbps, preamble 128, the same as the factory
firmware.

### Tracking and tag power

`track` makes each tag the initiator of one exchange per period (default 100 ms) with
the hub (always slot 0) and the listed anchors. The hub's RESP tells the tag when to poll
next, so the hub sets every tag's phase and corrects clock drift each cycle, and the tags'
exchanges never overlap. Between its polls a tag keeps the CPU asleep and the DW1000 in
deep sleep (tag low power on, the default) or idle (about 13 mA, low power off), instead
of receiving all the time (134 mA). The hub's RESP also carries the tag low power switch,
and the hub reports each tag's state as `@Y <addr> sleep <0|1>`. Two polls in a row
without the hub's answer, or the hub's stop, return the tag to listening. With many tags
the hub stretches the period so their exchanges fit, and with anchor low power on it
also leaves room after the last tag's exchange for the anchors' re-sync.

## The hub's commands

The PC program sends these. By hand: `uwb <command>` on the hub's USB serial port, or
the bare command line over the Nordic UART service. Answers go back on the link the
command came from. Addresses are the 4-digit hex addresses of `@I` and `@N`.

Every address given to `pair`, `ring`, `track`, `setcal` or `setpos` must be the hub's own or one the last `scan` identified; otherwise the answer is `@E <addr> not identified: scan first`. No command depends on a board being calibrated. A command with wrong arguments answers `@E <command>: bad arguments`.

| Command | Effect | Answer |
| --- | --- | --- |
| `id` | This board's identity | `@I ...` |
| `mode [idle\|track\|bench\|field] [rounds]` | Put the system in a mode, over the identified boards. `track`: every tag against the hub and every anchor. `bench`: every board ranges every other (antenna delays). `field`: hub and anchors range each other, then every tag ranges to them (anchor positions). Rounds 0 or none runs until `stop` or the next mode. Without arguments: the current mode | `@M <mode> <dim> <anchors> <tags>` at the start and end (dim = anchors, at most 3), with the lines of `track` or `ring` in between; `field` ends with `@D field <ok> <total>` |
| `scan [rounds]` | Identify every listening board. The hub keeps the answers as its roster (rebuilt by each scan) and works only with boards in it | `@N addr hwid otp delay cal_id role has_pos x y z version proto` per board, `@S round count` per round, `@D scan <boards>` |
| `pair <a> <b> <n>` | n exchanges, a initiates to b | `@R` or `@F` per exchange, then `@D pair <ok> <n>` |
| `ring <rounds> <a,b,c,...>` | All-to-all: each listed board initiates once per round, all others respond (each pair is ranged twice per round) | `@R` / `@F`, then `@D ring <ok> <total>` |
| `track <rounds> <tags> <anchors>` | Hub-scheduled tracking; rounds 0 runs until `stop` | `@A <period_ms> <anchors>`, `@R` / `@F`, `@K <cycle> <tag> <ok> <n>` per tag cycle, `@T <cycles>` |
| `setcal <addr> <delay\|0> [cal_id]` | Store a board's antenna delay (0 clears it) | `@C addr result delay_in_use` |
| `setpos <addr> <x> <y> <z> [flags]` | Send a board its position in mm. Flags: 1 store in flash, 2 capture a heartbeat, 4 clear, 8 keep (tags: no 5 s expiry). During `track`, a tag's position rides in the hub's next response to it | `@P addr result` when stored or cleared |
| `timing [resp slot final [period_ms]]` | Show or set the exchange timing | `@G resp slot final period_ms raw` |
| `raw <0\|1>` | Append the four DS-TWR intervals to `@R` lines | `@G ...` |
| `heartbeat` | Capture a Memfault heartbeat now instead of at the hourly interval; also accepted while a mode runs. The Memfault diagnostic service (MDS) sends it to the Bluetooth central that streams diagnostics (`istcal heartbeat` over `--ble`, or nRF Connect Device Manager), which uploads it to nRF Cloud | `@H 1` (`@H 0`: built without the fleet layer) |
| `motion <addr\|all> <on\|off>` | Motion gating of a tag, or of every identified tag (`all off` also broadcasts). Also accepted during `track`: the setting then rides in the hub's next response to the tag | `@X addr gating <0\|1>` when the tag confirms; `@X addr missing` (no accelerometer); `@E motion addr: no answer` |
| `lp [anchors\|tags] [on\|off] [sync_ms]` | Low power while tracking, both on by default: `anchors` receive only in the scheduled tag slots, re-synced every `sync_ms` (500-600000, default 5000); `tags` deep-sleep their DW1000 between polls. `lp on\|off` means the anchors; `lp` alone shows the setting. Also accepted while a mode runs: tags follow at their next poll, anchors at the next re-sync (a new `sync_ms` waits for the next session). Kept until the hub restarts | `@Y idle <0\|1> <ms>`, then `@Y lp <anchors> <sync_ms> <tags>` |
| `lp idle [on\|off] [ms]` | Idle sleep between sessions, on by default every 1000 ms (100-10000): when tracking ends (unless another mode is waiting) the anchors and tags sleep; before `scan`, `mode track\|bench\|field`, `track`, `pair`, `ring`, `setcal`, `setpos` or `motion` the hub wakes them; a stop during the wake-up cancels the command. **Stored in flash**, together with a record that boards may be asleep, so a restarted hub still wakes them | `@Y idle <0\|1> <ms>`, `@Y lp ...` |
| `sleep` | Put the identified anchors and tags to sleep now | `@Y <addr> asleep 1` per board, `@Y sleep <acked> <listed>` |
| `wake` | Send a wake burst now | `@Y wake <ms_left>` every second, `@Y wake done` (or `stopped`) |
| `guide <addr> <byte>` | Hand a tag its LED byte (two hex digits, see *Target placement*). It rides in the hub's next response to that tag. Also accepted during `track`; the hub drops a byte the host has not refreshed within 2 s and clears them when the session ends | none; `@E guide: bad arguments`, `@E <addr> not identified: scan first` |
| `stop` | Abort the running command |  |

Result lines:

```text
@R <seq> <init> <resp> <mm> <fp1> <fp2> <fp3> <cir> <pacc> [<Ra> <Rb> <Da> <Db>]
@F <seq> <init> <resp> <reason>     1 no poll, 2 no response, 3 no final,
                                    4 no report, 5 inconsistent timestamps
```

`mm` is the DS-TWR range with the delays in use; `fp1..pacc` are the responder's raw
receive diagnostics, which the PC turns into first-path and total receive power (a gap
above about 10 dB flags a blocked path). Other lines: `@E` error (`@E busy` for a command
that arrives while another runs; `stop`, `mode`, `id`, `heartbeat`, `lp` and `guide`, and
during tracking `setpos` and `motion`, are still accepted, and a new `mode` ends the running
one), `@W dropped <n> lines`
(the link was slower than the results), `@X <addr> moving <0|1>` (a tag's motion state
changed; the PC can drop calibration samples taken while it moved), `@X <addr> gating
<0|1>`, and while tracking with low power: `@Y <addr> sync <0|1>` (an anchor follows the
hub's schedule, or receives all the time again), `@Y <addr> stat <windows> <polls>
<drift_us> <wake_fail> <lease_exp>` (a synced anchor's counters, at every re-sync) and
`@Y <addr> sleep <0|1>` (a tag's DW1000 sleeps between polls, or idles); with idle sleep,
`@Y <addr> asleep 1`, `@Y sleep <acked> <listed>`, `@Y wake <ms_left>` and `@Y wake done`. During `track`, a tag whose button was pressed gives `@X <addr> mark 1`, once per press; the PC decides what to do with it (the hub does not know whether the PC is recording).

On every board, `cal show`, `cal set <delay> [id]` and `cal clear` show and change the
stored calibration, and the `fleet_*` commands are unchanged. Anchors and tags also have
`uwb id`, and with low power `uwb lp`, `uwb sleeptest` and `uwb idle off`; tags have `motion` and `uwb guide <byte>`.

## Testing

Every test, from the simulator to the full system, is in the
[ist guide, section 3](../docs/guides/ist-guide.md#3-test-procedures): one board on its
console (Part B, including the tag's LEDs by hand), the hub's raw commands (Part C), the PC
program against the boards (Part D), scenes, guidance and the mark button (Part E). Power
measurements (including what the LEDs cost while guiding) are in the
[HIL plan](../docs/hil/closed-loop-hil-plan.md). The smallest set is one hub, one anchor and
one tag; `host\build\istcal.exe --sim 1,1 all --pos hub=0 --pos anchor=1,0.5 --pos tag=2`
rehearses the flow with no boards.

## Implementation notes

- **One radio thread.** `main` owns the DW1000. The DW1000 interrupt (P0.19) only gives a
  semaphore that wakes it; it never touches the chip, so the vendor driver's critical
  sections stay empty on this single-core nRF52832. On the hub, command lines from the
  shell or Bluetooth reach the radio thread through a message queue, and its answers
  leave through a single-producer, single-consumer line queue drained by a low-priority
  output thread, so a slow UART (about 4 ms per line) never delays a UWB slot. Every
  board has one core, so a value shared between threads with one writer is a plain
  `volatile` word (the tag's motion state in `src/motion.c`, the sleep-test request, the
  hub's queue indices). The only atomic is the tag's button latch (`src/mark_button.c`),
  which two threads clear and set; the LED renderer and the guidance dark timeout use a
  spinlock, which on one core only masks interrupts for a few instructions.
- **Anchor low power** (`src/uwb_node`): a synced anchor sets its wake-ups from the hub's
  schedule on the CPU clock, measures the drift at each re-sync and widens its windows by
  a guard; the hub's `@Y ... stat` lines carry its counters.
- **No floating point on the boards.** Responders compute their own range for the fleet
  metrics with integer math (one 64-bit division); the hub does the same for `@R`.
  Calibration and positions are solved on the PC.
- Source layout: `src/main.c` (boot, role, the anchor/tag `uwb` shell),
  `src/uwb_radio` (frames, transmit, receive, timestamps, DW1000 sleep and wake),
  `src/uwb_node` (the exchange engine, the anchor/tag loop, tag deep sleep and the
  anchors' receive-window schedule), `src/hub` (command set, scheduling, low power,
  output queue), `src/hub_ble` (the Nordic UART service link), `src/motion` (the tag's
  LIS2DH12 set-up, `moving` state, gating flag and Saleae markers), `src/leds` (the tag's four guidance LEDs on one 20 ms timer), `src/mark_button` (the
  tag's button and its 10 s latch), `src/dw_port` (SPI, reset
  and IRQ port for the vendored driver). Every function is described at its declaration.
- Antenna delay: a board uses its stored calibration, or the nominal 16436 without one.
  A change (`setcal`, `cal set`, BLE settings) takes effect at once, without a reboot.
- Positions: the hub and anchors keep theirs in flash (`cal/pos`); a tag's is held in RAM
  and expires 5 s after the last update unless flag 8 is set.
- Ranging stalls during an OTA upload: nRF52 flash erases halt the CPU. Stop tracking
  before updating a board.
- A tag in tracking does not hear SETCAL, SETPOS or MOTION frames (positions, the gating
  state, the low power switch and the LED byte ride in the hub's response instead); stop tracking
  first for SETCAL.
- The Bluetooth link is unauthenticated, like the OTA service it shares the connection
  with. Anyone in range can command the hub.
- Next steps not done yet: TX power from OTP, and anchors re-ranging each other during
  tracking to detect a moved anchor.

## Files

| File | Purpose |
| --- | --- |
| `CMakeLists.txt` | Picks the role and its Software Type (`ist-<role>`), checks the `uwb0` alias, pulls in `../fleet/fleet.cmake` |
| `Kconfig` | Role choice, role name, Bluetooth name, hub Bluetooth link, default timing and tracking period, low power (`TWR_LOW_POWER`, `TWR_LP_DW_SLEEP`, `TWR_LP_ANCHOR_SYNC`, `TWR_LP_IDLE_SLEEP`, `FLEET_BT_SLOW_ADV`), motion detection (`TWR_MOTION_*`), target placement (`TWR_GUIDE`: the LEDs and `uwb guide`; `TWR_GUIDE_PWM`, `TWR_GUIDE_BRIGHTNESS`: fading pulses and `uwb bright`; `TWR_GUIDE_MARK_BUTTON`: the mark button; both default on for tags) |
| `prj.conf` | App settings: GPIO, SPI, console, shell, stack size, hardware ID |
| `sysbuild.conf` | Builds MCUboot as well, with the same layout and key as overAir |
| `VERSION` | Image version: boot banner, MCUboot header, nRF Cloud Software Version. `PATCHLEVEL` is the role: 1 anchor, 2 hub, 3 tag (0 matches no role: set it before each build) |
| `boards/decawave_dwm1001_dev.overlay` | Board layer: the `uwb0` and `accel0` aliases, Zephyr's DW1000 driver off, LIS2DH12 any-motion on INT1, the Saleae marker pins |
| `src/` | See *Implementation notes*; `leds.c`, `mark_button.c` are the tag's guidance LEDs and button |
| `vendor/decadriver/` | Decawave DW1000 driver (unchanged) |

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| `dwm1001_twr: no 'uwb0' devicetree alias` | The board target has no `boards/<board>.overlay`. Use `decawave_dwm1001_dev`, or add an overlay for the new board |
| `dwm1001_twr role:` line missing or wrong in the build log | Check the Extra CMake argument (`-DCONFIG_TWR_ROLE_<ROLE>=y`) and do a **Pristine Build** |
| `UWB unavailable (...)` at boot | The DW1000 did not come up. The board still runs Bluetooth and OTA. Power-cycle it |
| `scan` misses a board | It is off, out of range, or tracking. Run `scan 5`; a board that never answers is not running a role image |
| Many `@F ... 2` (no response) | Responses miss their slots. Raise the timing: `uwb timing 2500 1500 1500` |
| `@F ... 4` (no report) for one board | The hub does not hear that board well. Move the hub or the board |
| `@W dropped` lines during `track` | The link is slower than the results (UART: about 11 KB/s). Track fewer tags, or use a longer period (`uwb timing 1500 1000 1000 200`) |
| Ranges too long by a constant | Uncalibrated antenna delay: run `istcal bench` |
| `@Y <addr> sync 0` right after tracking starts, for every anchor | The anchors were built without `CONFIG_TWR_LP_ANCHOR_SYNC` or run older firmware: they keep receiving all the time, which works. Or the hub's schedule did not reach them: check `uwb lp` (`@L async`) on the anchor |
| `@E usage: lp ...` | `lp` takes `anchors` or `tags`, `on` or `off`, and for anchors a `sync_ms` of 500-600000 |
| A range reads tens of cm long, with a large rx-fp gap | Blocked path or reflection; clear the line of sight |
| `@E guide: bad arguments` | `guide` takes a tag's address and **two hex digits** (`guide 1a2b 03`); a sign, a space, a value above `ff`, or the address of the hub or an anchor is refused |
| A tag's LEDs stay dark during `track --scene` | Check, in this order: the scene has a mark for that tag (`istcal scenes`); `--no-guide` was not given; hub and tag both run 1.6; the tag is not simply on its mark (both pairs dark is the answer then). A tag that goes dark a couple of seconds after the host stopped is the 2.5 s rule working |
| All four LEDs give a short pip once a second | No trusted fix: the host has no position newer than 0.5 s (1.5 s on a still, gated tag), or the fix has no accepted range, for example because the piece blocks an anchor. This is not "on the mark" |
| A board does not answer the scan after Stop | It is asleep (idle sleep): the scan's wake-up takes up to one interval. If it still does not answer, its console shows `@L idle 1 ...` while asleep; `uwb idle off` on it, or `wake` on the hub, brings it back; power-cycling the board always does |
| Pressing the button records nothing | The host must be in record mode (`track --record`, or the window's Record switch) with a scene selected and a trusted 2D fix; a press only travels with a POLL and expires after 10 s; a press made while idle is lost by design. The console says why a press was refused |

## Source

The bundled driver is copied from [foldedtoad/dwm1001](https://github.com/foldedtoad/dwm1001),
commit 9c652504a0bd4794786e56f00b5408d8c45a411d, directory `decadriver`. Vendor source
files are unchanged and retain original notices; see `LICENSE` and `vendor/disclaimer.txt`.
The ranging exchange adapts that repository's Decawave/RTLOC examples 05a/05b. The
calibration design follows [`docs/research/uwb-calibration-algorithms.md`](../docs/research/uwb-calibration-algorithms.md)
and [`docs/research/self-calibrating-uwb-network.md`](../docs/research/self-calibrating-uwb-network.md).
