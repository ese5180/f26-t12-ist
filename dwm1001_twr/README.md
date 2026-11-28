# dwm1001_twr – hub, anchor and tag firmware (DWM1001-DEV)

dwm1001_twr is one firmware for every DWM1001-DEV board in the system, built in three
roles. It ranges with asymmetric double-sided two-way ranging (DS-TWR) in a
**one poll, many responses** exchange, stores its calibration, and leaves all math to
the PC program in [`host/`](../host/README.md). It carries the [fleet layer](../fleet),
so every role image is delivered **over the air** through nRF Cloud and can itself be
updated again.

The procedure is in the [firmware guide](../docs/guides/firmware-guide.md): **Part 3** builds
the three role images (do not flash them), **Part 4** puts each board in its role's
cohort and releases and installs the images through nRF Cloud on boards that already run
overAir from **Part 2**. This file is the
reference for the firmware; the guide links here instead of repeating it.

**Status:** version 1.6 (anchor `1.6.1`, hub `1.6.2`, tag `1.6.3`, protocol 4) adds
target placement: the hub's `guide` command, four guidance LEDs and a mark button on
the tag ([below](#target-placement-leds-and-the-mark-button-tags)). It builds cleanly for
all three roles with NCS v3.4.0. **Bench checks have only started**: on 2026-11-26 a hub,
an anchor and a tag were flashed with 1.6.1 by cable and boot with protocol 4 (test
guide Part B, in progress); before that the host program's 197 tests against the
simulated hub were all that had exercised it. What is still to do at the bench is one
ordered list: [*Bench checklist: target placement*](#bench-checklist-target-placement-not-yet-run).
The PPK2 measurement of what the LEDs cost while guiding has not been taken either.
Flash is tight: the tag app image is 179,232 B of its 196,272 B slot (91.32%, RAM
87.80%) and the hub's is 178,628 B (91.01%) with **RAM at 96.41%**, the least headroom
in the project. Signed images (`.signed.bin`, 2026-11-26): hub 178,964 B, tag 179,568 B,
anchor 171,280 B ([`fleet/README.md`, *Flash budget*](../fleet/README.md#flash-budget)).

Version 1.7 (anchor `1.7.1`, hub `1.7.2`, tag `1.7.3`) adds idle sleep: when tracking
stops the hub puts the anchors and tags to sleep, and wakes them before they are used
again (`lp idle`, below). Update the hub, anchors and tags together for it; boards with
older firmware keep listening and are not put to sleep.

Version 1.5 (anchor `1.5.1`, hub `1.5.2`, tag `1.5.3`) added low power on the anchors
and tags (`lp`), on top of motion gating, the hub's `heartbeat` command (1.4.0) and the
roster and `mode` command (1.3.0). The host program needs **1.4.0 or later on the hub,
the anchors and the tags**, 1.5 for the low power switches and 1.6 for scenes and
guidance. Update the hub and the tags together for 1.6. Everything up to 1.5 runs on a
set of five boards (one hub, three anchors, one tag): `scan`, bench and field
calibration and 2D tracking work with them.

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
`ist-anchor` release; no cable and no new overAir build (guide Part 4.8 and 4.9).

The smallest set is **three boards: one hub, one anchor, one tag**. Every command works
with it, and more anchors and tags only add data: the calibration and layout solves on
the PC use every board that answers.

Every board takes its 16-bit UWB address from its factory hardware ID, so boards of the
same role need no configuration. `scan` identifies them, and the hub only works with
boards it has identified. One anchor gives one dimension, each further anchor one more,
up to three.

## Building (guide Part 3)

The version is in [`VERSION`](VERSION), and each role has its own **patch level**:
anchor `1`, hub `2`, tag `3` (for example 1.6.1, 1.6.2, 1.6.3). Major and minor are the
same for all roles of one release. The first-install releases all have Software Type
`ist`, so they need three different versions; the patch level gives them that, and it
names the role in nRF Cloud and in `tools\make_nrfcloud_csv.ps1` as well.

All three build configurations read the one `VERSION` file, so set `PATCHLEVEL` for a
role, **Pristine Build** that role, and repeat for the next. For a new release raise
`VERSION_MINOR` (never only the patch level): the version must be higher than what every
board runs (overAir 1.1.0 the first time, the previous release's `.3` after that),
because nRF Cloud does not offer downgrades. Leave `VERSION_TWEAK` at 0 and
`EXTRAVERSION` empty.

In VS Code: **APPLICATIONS → dwm1001\_twr → + Add build configuration**, one per role:

| Field | Value |
| --- | --- |
| SDK / Toolchain | nRF Connect SDK v3.4.0 / v3.4.0 |
| Board target | `decawave_dwm1001_dev` |
| Base configuration files | `prj.conf` |
| Extra Kconfig fragments, Devicetree overlays | leave empty |
| Extra CMake arguments | `-DCONFIG_TWR_ROLE_HUB=y`, `-DCONFIG_TWR_ROLE_ANCHOR=y` or `-DCONFIG_TWR_ROLE_TAG=y` |
| Build directory name | `build_hub`, `build_anchor` or `build_tag` (matching the role; keep the repository path short because of the Windows 259-character path limit) |
| System build (sysbuild) | **Use sysbuild** |

The build log shows `dwm1001_twr role: hub` (or `anchor`, `tag`). **Do not click Flash.**
Never add `-DFLEET=OFF` to these configurations, or the boards lose OTA.

Then collect the labelled files at the repository root:

```powershell
$env:TWR_COLLECT_ONLY=1
tools\build_twr.cmd
```

Collect-only reads each image's version from its build folder, so each file carries its
role's version. Without the first line, `tools\build_twr.cmd` rebuilds all three roles
from the one `VERSION` file, which gives them all the same patch level; build one role
at a time instead (`tools\build_twr.cmd tag` after setting `PATCHLEVEL = 3`). Result:
`dwm1001_twr\dist\ist-anchor-v1.6.1`, `ist-hub-v1.6.2` and `ist-tag-v1.6.3`, each as
`.signed.bin` (the single payload of that role's nRF Cloud release, whose Software
Version is the same number) and `.elf` (the symbol file).
Each image reports its role's Software Type (`ist-hub`, `ist-anchor`, `ist-tag`), but
nRF Cloud does not read it from the payload: put each file into its own role's release.

Command-line equivalent of one VS Code configuration:

```powershell
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\build_hub dwm1001_twr -- -DCONFIG_TWR_ROLE_HUB=y
```

If the hub image ever stops fitting its 200 KB slot, drop its Bluetooth link to the PC with
`-DCONFIG_TWR_HUB_BLE=n` (about 2 KB) and use the USB link.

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
half. **None of it has been run on hardware.**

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
aliases say; **neither has been checked on a board** (first item of the bench checklist).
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
enclosure's upstage end: see [*Mounting a tag*](../docs/guides/firmware-guide.md#mounting-a-tag-the-index-mark).

### Board layer

The code names no board. It finds the DW1000 through the devicetree alias `uwb0`, set in
[`boards/decawave_dwm1001_dev.overlay`](boards/decawave_dwm1001_dev.overlay), which also
keeps Zephyr's own IEEE 802.15.4 driver off the chip. Zephyr picks
`boards/<board>.overlay` automatically. A board without one stops at CMake with
`dwm1001_twr: no 'uwb0' devicetree alias`. To support another DW1000 board, add its
overlay with the alias; the node needs `reset-gpios`, and `int-gpios` (the IRQ line) lets
the radio thread sleep instead of polling. Its fleet partitions come from the fleet layer's
own board layer (`fleet/boards/`).

## Checking a board (guide Part 4.7)

After the update the board advertises as `ist-hub`, `ist-anchor` or `ist-tag`. On the
serial console (115200 8N1) the boot banner shows the role and version, followed by the
identity line once the DW1000 is up:

```text
*** ist hub v1.6.2 ***
@I 6b36 1dd877a33515cdf3 40584058 16445 1500 20261116 hub 4
```

The `@I` fields are: UWB address, hardware ID (the nRF Cloud device serial), factory
antenna-delay word from the DW1000 OTP, antenna delay in use, reply delay (UWB µs, the
first response slot), calibration ID (0 = not calibrated; here the bench calibration of
2026-11-16), role, protocol version (4 since 1.6, 3 in 1.5). `uwb id` prints the line
again; `fleet_info` prints `software: ist-hub 1.6.2` (an anchor `ist-anchor 1.6.1`, a tag
`ist-tag 1.6.3`).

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

## Testing with three boards

1. Install the role images (guide Part 4) and power all three boards. Only the hub needs
   to be connected to the PC (USB, or Bluetooth in range); the others only need power.
2. Lay them along a tape measure in a zig-zag with clear line of sight, for example hub at 0 m, anchor at 1 m and 0.5 m to the left of the tape, tag at 2 m (layout and distances: [`host/README.md`, bench](../host/README.md#bench)). With one anchor the result is a position along the hub-anchor line; each further anchor adds a dimension, up to three. Leave `--ble` out to use USB; `host\build\istcal.exe --ble console` runs the steps on one connection. The hub, anchors and tags need dwm1001\_twr 1.4.0 or later (1.5 for low power).
3. Run the steps (details in [`host/README.md`](../host/README.md)):

```powershell
host\build\istcal.exe --ble scan
host\build\istcal.exe --ble track --seconds 20
host\build\istcal.exe --ble bench --pos hub=0 --pos anchor=1,0.5 --pos tag=2
host\build\istcal.exe --ble field
host\build\istcal.exe --ble track --cal both
```

The whole flow can be rehearsed with no boards: `host\build\istcal.exe --sim 1,1 all --pos hub=0 --pos anchor=1,0.5 --pos tag=2`.

With one hub, three anchors and one tag on a floor (2D), the field step needs the axes:
`field --x-anchor anchor1 --y-anchor anchor2` (add `--side -1` if the y anchor is to the
right, seen from the hub facing the x anchor). This set-up has been run on hardware.

### Bench checklist: target placement (not yet run)

Started on 2026-11-26: the [test guide](../docs/testing/test-guide.md) walks these items
in Parts B, C, E and G, and its results go to `docs/testing/results/`. It is one ordered
session at the bench with a tag, the hub, an anchor, the PC and a stopwatch. Tick each
as it is done and write the result beside it; the answers to items 2 and 3 go into the
LED table of [the design](../docs/target-placement/target-placement-design.md).
Items 1 to 10 need only a tag on 1.6. From item 11 on the hub must run 1.6 as well, so
decide first which board is going to be the hub for the session.

*A tag alone, on its serial console (`uwb guide <byte>`):*

1. [ ] Boot: every LED is dark until something is sent.
2. [ ] **Which physical LED each alias drives.** Send `0x01`, `0x04`, `0x10`, `0x40` in
   turn (`led0` to `led3` far). Write down which of D9 to D12 lights each time, its
   colour, and its place in the column. The legend depends on this and has not been
   printed; do not print it before this is done.
3. [ ] Which end of the column the enclosure's index mark belongs at, given that answer
   (see *Mounting a tag* in the guide).
4. [ ] `0x01`, `0x02`, `0x03` on one LED: far 400 ms, medium 1 s, near 2 s, each a
   smooth fade up and down. Are the three readable as three speeds at arm's length in a
   dark room? If not, the `PERIOD_*` values in `src/leds.c` are the knob. `uwb bright 20`
   dims the pulse, `uwb bright` shows the setting.
5. [ ] `0x30` lights `led2` near (slow); `0x0f` lights both of the first pair (never produced
   by the host).
6. [ ] `0xff`: all four LEDs pulse together in step, a short pip once a second.
7. [ ] **Medium and the lost-fix pip tellable apart through one visible LED**: cover
   three, compare `0x02` (a fade) with `0xff` (a hard pip, mostly dark).
8. [ ] `0x00`: every LED fully off (they are active-low).
9. [ ] `0xfe`: one green flash of about 100 ms. Sending `uwb guide 0xfe` again does
   **not** flash again. `0x01` then `0xfe` resumes the far (quick) red pulse afterwards;
   `0xfe`, another byte, then `0xfe` again flashes again.
10. [ ] A byte sent by hand stays lit with no host (no dark timeout), and `uwb guide 0`
    clears it.

*With the hub and the PC, tracking (`istcal --ble track --scene NAME`, a scene with a
mark for the tag):*

11. [ ] The LEDs follow the bytes as the tag is walked towards its mark, within one poll
    of each change, and go dark on the mark and stay dark.
12. [ ] **The 2.5 s dark timeout.** The 2.5 s runs from the last byte the tag
    *received*. Kill the host (or its Bluetooth link) while the LEDs are lit with a
    steady pattern, then again while they show the `0xff` pip. The hub keeps re-sending
    its cached byte for up to 2 s after the host's last line, so by the stopwatch from the
    moment the host stopped, pass is **dark between 2.5 s and about 4.5 s**, and stays
    dark; dark sooner than 2.5 s, or still lit at 5 s, is a fail. Switch the hub off
    mid-run: the tag goes dark after two missed polls or 2.5 s, whichever is first
    (within 3 s of the hub going off). This item needs the host running, so run it as its
    own `track`, not in the host-free session of item 14.
13. [ ] After `stop` and a new `track`: no LED output until the host sends guidance
    again.
14. [ ] **Guidance on a 1 s poll (this is why the dark timeout is 2.5 s).** Run this
    one **without the host**. The host ungates any tag that has a mark and is off it, and
    while it tracks it re-sends `motion` to match `devices.json` about every second, so a
    gated, still tag with guidance cannot be produced from a `track` run by `istcal`.
    (Nor can it be typed to a running `istcal`: `track` has no prompt while it runs.) With
    `istcal` not running, so that nothing holds the hub's port, open a serial terminal on
    the hub's own USB port (115200 8N1) and type, each with the `uwb ` prefix; `<addr>` is
    the tag's 4-hex-digit short address, as `scan` prints it in `@N`:
    1. `uwb scan`, to identify the boards.
    2. `uwb motion <addr> on`. The hub answers `@X <addr> gating 1`; `@X <addr> missing`
       means that tag has no accelerometer and the check cannot be run. Gating is only
       accepted like this outside a session, so it comes before step 3, and nothing now
       undoes it.
    3. `uwb mode track`. Keep the tag still, so it drops to one poll a second (after about
       2 s without motion).
    4. `uwb guide <addr> 03`, then again about once a second, never more than 1.5 s apart.
       (The hub keeps a byte for 2 s, so 2 s apart is the cliff itself, with no margin for
       a human typing.)
    The LEDs must stay lit with no drop-out between polls. Repeat with tag low power off
    (`uwb lp tags off` before step 3) and on. `uwb mode idle` ends it and turns gating off.
15. [ ] Several minutes of a steady byte at 1 s polls: no momentary dark glitches.
16. [ ] **No LED flicker under sustained traffic on a full roster** (eight tags). The
    host's keepalive is 1 s against the hub's 2 s window, so one lost line is tolerated
    and two in a row blink a tag dark. Also watch for stack or heap complaints on the
    hub console during a long `track`.
17. [ ] Hub command errors: `guide 1 -1`, `guide 1 +f` and `guide 1 zz` each answer
    `@E guide: bad arguments`; so does a valid address of the hub or an anchor; an
    address the last scan did not find answers `@E <addr> not identified: scan first`.

*The button (record mode: `track --record`):*

18. [ ] **One press gives exactly one `@X <addr> mark 1`** at the PC and exactly one
    mark recorded, and the tag then flashes green once.
19. [ ] A long press (hold 5 s, then 10 s) and a rapid bouncing press: one report each,
    and the tag still sleeps and polls normally after release.
20. [ ] Two presses more than 10 s apart while tracking: two reports.
21. [ ] **A press while idle, then a 15 s wait, then `track`: nothing is reported.**
    Also press while idle and start `track` within 10 s: nothing (the latch is cleared at
    session start).
22. [ ] A press made while the tag cannot poll (radio off or hub away) is not reported
    after the 10 s are up.
23. [ ] The same press in track mode (no `--record`): the console says the press was
    ignored, nothing is recorded, the tag does not flash.

*Outstanding, needs the PPK2 rig ([`docs/hil/closed-loop-hil-plan.md`](../docs/hil/closed-loop-hil-plan.md)):*

24. [ ] The tag's current while guiding (worst case: both pairs lit at the fast rate)
    against the same tag on its mark with the LEDs dark. **This has not been measured and
    no number is claimed.** While any pattern is lit the 50 ms LED timer also keeps the
    CPU from sleeping; the timer stops when the LEDs go dark.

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
  LIS2DH12 set-up, `moving` state, gating flag and Saleae markers), `src/leds` (the tag's four guidance LEDs on one 50 ms timer), `src/mark_button` (the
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
| `Kconfig` | Role choice, role name, Bluetooth name, hub Bluetooth link, default timing and tracking period, low power (`TWR_LOW_POWER`, `TWR_LP_DW_SLEEP`, `TWR_LP_ANCHOR_SYNC`, `FLEET_BT_SLOW_ADV`), motion detection (`TWR_MOTION_*`), target placement (`TWR_GUIDE`: the LEDs and `uwb guide`; `TWR_GUIDE_PWM`, `TWR_GUIDE_BRIGHTNESS`: fading pulses and `uwb bright`; `TWR_GUIDE_MARK_BUTTON`: the mark button; both default on for tags) |
| `prj.conf` | App settings: GPIO, SPI, console, shell, stack size, hardware ID |
| `sysbuild.conf` | Builds MCUboot as well, with the same layout and key as overAir |
| `VERSION` | Image version: boot banner, MCUboot header, nRF Cloud Software Version. `PATCHLEVEL` is the role: 1 anchor, 2 hub, 3 tag |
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
