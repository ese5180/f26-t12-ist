# Idle sleep: boards sleep between sessions, the hub wakes them (design)

Date: 2026-11-27. Follows on from the [anchor low power design](anchor-low-power-design.md),
which covers power *during* tracking. This one covers the time *between* sessions: known
limit #1 of the [closed-loop HIL plan, Part 2](../hil/closed-loop-hil-plan.md#known-limits-and-next-steps-for-the-iteration-loop).

**Status: built in dwm1001_twr 1.7 (2026-11-28), not yet run on hardware.** Plan:
[`idle-sleep-plan.md`](idle-sleep-plan.md); hardware steps in the
[HIL plan](../hil/closed-loop-hil-plan.md#idle-sleep-between-sessions-2026-11-28-dwm1001_twr-17).
As built: `UWB_PROTO_VERSION` is 5 (it was already 4 before this change); each listen is a
plain 2 ms receive instead of a preamble-detect timeout (equivalent, since 2 ms holds at
least two wake frames, which the hub sends about 1 ms apart, the smart TX power duty
limit). After the final review: the hub keeps a flash record "boards may be asleep" plus the
longest interval given, written before SLEEP goes out and cleared only by a completed
burst, instead of "always burst after boot" (which cost about 11 s on every connect and
missed boards when idle sleep was then switched off). A burst cut short by `stop` prints
`@Y wake stopped`, keeps the record and skips the command. SLEEP goes only to boards whose
HELLO reports protocol 5 or later. If boards that were asleep still do not answer a scan,
the host sends `wake` and scans once more.

## Intent

When nothing is being tracked, every anchor and tag keeps its DW1000 receiver on all the time
(`node_run()` re-arms `uwb_rx()` forever, about 130 mA), only so that the hub can reach it.
That is the largest power draw in the system and does no useful work. Instead, when a
tracking session ends, the hub puts the boards to sleep. A sleeping board keeps its DW1000 in
deep sleep and wakes it briefly at an interval the host chooses, just long enough to hear
whether the hub is calling. To wake the boards, the hub sends a burst of wake-up frames that
lasts longer than one sleep interval, so no board can miss it. Once awake, a board behaves
exactly as it does today, and tracking or recording starts as usual.

For the user this is invisible: **Stop** in the GUI puts the boards to sleep, and **Track**
wakes them before it starts.

## Goals

- **Power target: average draw while asleep ≤ 5 % of an always-listening anchor**, about
  6.5 mA of 130 mA. The same absolute target applies to tags and anchors.
- When a tracking session ends (Stop, the run's time is up, or another mode), the hub puts every
  identified anchor and tag to sleep, if idle sleep is on.
- Before any command that needs the boards (`scan`, `mode`, `track`, `pair`, `ring`, `setcal`,
  `setpos`, `motion`), the hub wakes them, if it has put them to sleep. The host's Track
  therefore works unchanged: its scan is what wakes the boards.
- The host sets the listen interval. A longer interval saves more power but adds delay to
  waking up.
- The host (CLI and GUI) can turn idle sleep on and off and set the interval, and it shows
  which boards are asleep.
- Without a PPK2: the firmware reports enough (awake time, listens, frames heard) for the duty
  cycle and an estimated current to be computed and checked against the target.

## Non-goals

- Measuring the current. That waits for a PPK2; this design gives an estimate and the counters
  to check it.
- Turning off Bluetooth or the UART console. With the 6.5 mA target they fit in the budget (see
  Power budget). Bluetooth slow advertising stays on, so OTA and nRF Cloud still reach a
  sleeping board.
- Idle sleep for the hub. It is on USB and does the waking.
- Waking one board on its own. A wake burst wakes every sleeping board in range.
- Sleeping after `scan`, `bench` or `field`. Only the end of a tracking session puts boards to sleep.

## Anti-goals (failure even if it "works")

- **A board the hub cannot find.** That must not happen after a hub reboot or a USB pull, or
  while the hub does not know the board is asleep. The first board-using command after the hub
  boots always sends a wake burst (see Hub), and a power cycle of the board itself always
  brings it up listening.
- **Sleep turned on by anything but the hub** (the MOT-06..08 rule). Never at boot. Never
  during `scan`, `bench` or `field`: sleep only starts on the hub's SLEEP frame after a track
  session, and every board-using command wakes the boards first.
- **A change to tracking timing or the anchor schedule that is already verified.** Waking
  returns a board to plain always-listening `node_run()`, and tracking then starts exactly as
  today.
- **A Track press that silently runs with half the boards still asleep.** The host reports
  any board that was asleep and did not answer the scan after the wake burst.

## Approaches considered

1. **The CPU times the listens (chosen).** The nRF52 sleeps on its RTC timer. Every interval it
   wakes the DW1000 with the existing `uwb_wake()`, listens with a preamble-detect timeout for
   just over one wake-frame spacing, and puts it back to sleep. Each wake frame says when the
   burst ends, so a board that hears it early sleeps until then and all boards come up together.
   This reuses the tag's deep-sleep code, which has already been verified on hardware
   (`uwb sleeptest`, Saleae check E).
2. **The DW1000 listens on its own.** The DW1000's low-power listening mode wakes itself on its
   own sleep counter, and the nRF52 wakes only when a frame arrives. It saves almost nothing,
   because a CPU wake-up costs microamps. It also needs the DW1000's slow oscillator calibrated,
   and that driver path is untested.
3. **Bluetooth as the wake channel.** A listen costs about 20× less (nRF radio receive ≈ 6 mA).
   But the hub's Bluetooth already carries the host link, every board would need a new
   Bluetooth role, and option 1 already meets the target with UWB.

The user picked approach 1, and set the target as 5 % of an anchor's always-listening draw for
both roles.

## Power budget (datasheet and code figures, not measured)

Radio settings in use (`uwb_radio.c`): channel 5, 64 MHz PRF, 128-symbol preamble, PAC 8,
6.8 Mb/s. A short wake frame (header + 8-byte payload) is about 0.2 ms on air.

| Item | Cost |
| --- | --- |
| DW1000 wake-up (`UWB_WAKE_US` 7 ms, assume 13 mA idle throughout, pessimistic) | ≈ 91 µC per listen |
| Listen window (`listen_us`, default 2 ms at 130 mA) | ≈ 260 µC per listen |
| **Per listen** | **≈ 350 µC** |
| DW1000 deep sleep | ≈ 1 µA |
| nRF52 System ON idle + RTC | ≈ 3 µA |
| Bluetooth slow advertising (1–1.2 s) | ≈ 20–50 µA |
| Accelerometer (tags, low-power mode) | ≈ 10 µA |
| UART console receiver (HF clock) | ≈ 0.5–1 mA |

Average ≈ 350 µC / interval + about 1.1 mA floor:

| Interval | Average (estimate) | vs. 130 mA |
| --- | --- | --- |
| 100 ms | ≈ 4.6 mA | 3.5 % |
| 250 ms | ≈ 2.5 mA | 1.9 % |
| **1000 ms (default)** | **≈ 1.5 mA** | **1.1 %** |
| 5000 ms | ≈ 1.2 mA | 0.9 % |

Below about 70 ms the target is no longer met, so the minimum interval is 100 ms. With the UART
console suspended the floor drops to about 70 µA, which would be the next step if a PPK2 later
shows the floor is higher than estimated.

## Protocol

Two new frame types. `UWB_PROTO_VERSION` goes to 5. Boards with older firmware ignore both:
they never sleep, and the hub reports them as awake.

**`UWB_SLEEP = 0x34` (hub → broadcast).** "Go to sleep." Payload (little-endian):

| Field | Type | Meaning |
| --- | --- | --- |
| interval_ms | u16 | time between listens (100–10000) |
| listen_us | u16 | how long each listen stays open after the DW1000 is awake |
| na | u8 | number of boards listed |
| addr[na] | u16 | the boards that should sleep, in ACK-slot order |
| resp_uus, slot_uus | u16, u16 | ACK timing, the same as the SCHED ACKs |

A board listed in `addr[]` answers `UWB_ACK` (`what = UWB_SLEEP`) in its slot, then goes to
sleep. The hub sends SLEEP up to 3 times, the later rounds listing only the boards that have
not yet ACKed. Boards that sleep are no longer listening, so the retries cannot be answered
twice.

**`UWB_WAKE = 0x35` (hub → broadcast).** "Wake up." Payload:

| Field | Type | Meaning |
| --- | --- | --- |
| burst_id | u8 | changes for every burst |
| left_us | u32 | time from this frame's TX to the end of the burst |

The hub sends WAKE frames back to back for `interval_ms + UWB_WAKE_US + listen_us + margin`,
where margin = 5 ms + 10 % of the interval (to cover a slow RTC and the CPU wake-up). The burst
therefore spans every board's next listen, whatever their clocks have drifted to.

## Board (`uwb_node.c`, anchor and tag)

- **Entry.** `node_run()` gets a case for `UWB_SLEEP`. If the board is listed, it ACKs in its
  slot and calls `idle_sleep(interval_ms, listen_us)`. It is only built with a new Kconfig
  option `TWR_LP_IDLE_SLEEP` (default y under `TWR_LP_DW_SLEEP`, both roles). Without it,
  SLEEP is ignored, which gives the "before" baseline.
- **Loop `idle_sleep()`:**
  1. `uwb_sleep()`, then sleep the CPU (`k_sleep`) until `UWB_WAKE_US` before the next listen.
     Listens are scheduled on the CPU clock at a fixed `interval_ms` grid, not "interval after
     the last one ended", so the timing does not creep.
  2. `uwb_wake()`. If it fails (chip reset), leave for always listening and count `wake_fail`.
     This is the safe direction.
  3. Receive with a preamble-detect timeout and an overall timeout of `listen_us`. No preamble
     means no burst, so go back to step 1.
  4. On a WAKE frame, map `left_us` onto the CPU clock from the frame's RX time. If the
     remainder is longer than `LP_MIN_SLEEP_US`, deep-sleep until the burst ends. Then leave.
  5. Any other frame (another hub's traffic, a stray POLL) is ignored, and the board goes back
     to step 1.
  6. A `uwb idle off` shell command, or a `uwb lp` query, works while asleep (the shell runs
     in its own thread). `idle off` leaves the loop at the next listen.
- **Leaving** returns to `node_run()`'s always-listening loop with the DW1000 awake. The
  board prints `@L idle 0 <why> <listens> <heard>` (why = `wake`, `dw1000`, `shell`). On entry it
  prints `@L idle 1 <interval_ms>`.
- **Tags:** motion gating is turned off on entry (gating is off at boot and outside track, as
  today). A button press while asleep is lost, as a press while idle already is.
  `fleet_set_tracking_active(false)` on entry.
- **Counters** (`struct uwb_lp_stats`, printed by `uwb lp` as a new line
  `@L idle <listens> <heard> <wakes> <asleep_ms> <awake_ms>`): listens, frames heard during
  listens, completed wake-ups, time with the DW1000 asleep, and time awake while in idle sleep.
  The duty cycle and the estimated current come from these.
- The P0.13 marker (DW1000 awake) already follows `uwb_sleep()`/`uwb_wake()`, so the Saleae
  shows every listen.

## Hub (`hub.c`)

- **Setting:** `idle_on` (default **on**) and `idle_ms` (default 1000). Command
  `lp idle [on|off] [interval_ms]` prints `@Y idle <0|1> <interval_ms>`. It is accepted while
  idle and while tracking, and takes effect at the end of the session. `lp` alone prints this
  line as well as the existing one.
- **Sleep:** on every exit path from tracking, after the anchors' END sequence (so synced
  anchors are back to always listening), and if `idle_on` is set, the hub sends SLEEP to the
  roster's anchors and tags. It emits `@Y <addr> asleep 1` per ACK, then
  `@Y sleep <acked> <listed>`. It remembers which boards are asleep and the interval it gave them.
  An anchor that missed the END frames is still in its synced loop and does not hear SLEEP. It
  gets no ACK, so it is reported awake, and it returns to always listening when its lease
  runs out. That is safe: it just misses sleep for this session. The next Stop catches it.
- **Wake:** before any board-using command (Goals), if any board is marked asleep, **or if this
  is the first such command since the hub booted**, the hub sends a wake burst sized from the
  largest interval it might have given out (`idle_ms`, or `IDLE_MS_MAX` = 10000 after a
  boot). It emits `@Y wake <ms>` when the burst starts and `@Y wake done` at the end, then
  clears the asleep marks and runs the command. During the burst it handles side commands
  through `cmd_side()` between frames, so `stop` aborts it.
- New commands: `sleep` (put the roster to sleep now) and `wake` (send a burst now), for the
  CLI and for testing.
- **Hub reboot:** the first scan after boot takes up to 10 s longer, because of the
  `IDLE_MS_MAX` burst. Builder's call: persist `idle_ms` in the hub's settings so the first
  burst after a reboot is only as long as needed. If that is awkward, keep the 10 s burst.

## Host (`host/src`, `host/gui`)

- `protocol`: `@Y idle`, `@Y sleep`, `@Y wake` and `@Y <addr> asleep` arrive as `Simple` 'Y'
  messages.
- `Session`: `hub_idle` (on, interval), and per-board `asleep`. These are set from
  `@Y <addr> asleep 1` and cleared by `@Y wake done`, or by the board's `@N` in a scan.
- Track (CLI and GUI) needs no new step. Its `identify()` scan triggers the hub's wake burst.
  `identify()` allows for the extra burst time in its timeout. After the scan, it lists any
  board that was asleep and did not answer ("still asleep or out of range").
- Stop (GUI) and Ctrl+C (CLI) need no new step either: the hub sleeps the boards at the end of
  the session, and the host shows `@Y sleep` in the console and log.
- CLI: `istcal lowpower --idle on|off --idle-ms N`, plus `istcal sleep` and `istcal wake`.
- GUI, **Low power** section: a third row "Idle sleep" with On/Off (the current setting lit
  up, as for Anchors/Tags), and an "idle listen interval (ms)" field (100–10000). The board
  list and the device details show "asleep" for sleeping boards.
- `sim.cpp`: the simulated hub answers `lp idle`, `sleep` and `wake`, emits the `@Y` lines at the
  end of a track, and makes a scan take `idle_ms` longer when the boards are asleep.
- Tests: `test_protocol` parses the new lines. `test_end_to_end`: a sim track ends with
  `@Y sleep n n`, and the next track wakes the boards, finds all of them and gets ranges. With
  `lp idle off`, there is no sleep line.

## Kconfig

- `TWR_LP_IDLE_SLEEP`: bool, `default y`, `depends on TWR_LP_DW_SLEEP` (tag and anchor roles).
- `UWB_PROTO_VERSION` 4. Firmware patch versions are bumped per role, with a new
  `VERSION_MINOR` for an OTA release.

## Verification (without a PPK2)

1. All three roles build, with `TWR_LP_IDLE_SLEEP` on and off. Host builds and `ist_tests` pass.
2. Bench, all boards on new firmware: Track for 10 s, then Stop. Each board's console shows
   `@L idle 1 1000`, and the hub shows `@Y sleep n n`. Track again: `@Y wake ...`, the scan finds
   every board, ranges come in, and each board shows `@L idle 0 wake`.
3. `uwb lp` on a sleeping board after 60 s: listens ≈ 60, `awake_ms` / (`asleep_ms` +
   `awake_ms`) ≈ 0.9 % at 1000 ms. The estimated current (the duty cycle × 130 mA, plus the
   floor) is printed by a small host-side helper, or computed by hand, and is ≤ 6.5 mA.
4. Saleae on P0.13 of an anchor and a tag: one pulse of about 9 ms per interval while asleep,
   and the pulses line up with the counters.
5. Reset the hub while the boards sleep, then Track: the first scan wakes them (longer burst)
   and finds them all.
6. Power-cycle a sleeping board: it comes up listening, and a scan finds it without a burst
   being needed.
7. `lp idle off`, Track, Stop: no sleep; the boards keep listening, as today.
8. Later, with a PPK2: compare an asleep board with an always-listening one, to replace the
   estimate.

## Calls made in this design (check these)

- Bluetooth slow advertising and the UART console stay on while asleep. Both fit in the 6.5 mA
  budget, and OTA keeps working.
- Default interval 1000 ms; range 100–10000 ms.
- Listen window 2 ms after wake-up, with a preamble-detect timeout. The hub sends WAKE
  frames back to back. The builder measures the real frame spacing on the Saleae and sets
  `listen_us` to at least 2× that spacing.
- Idle sleep is **on by default** in the hub, so Stop sleeps the boards without any setup.
- Boards sleep only after a tracking session, not after scan, bench or field.
- The first board-using command after a hub boot always sends a wake burst (10 s, or the
  stored interval).
- Wake is fleet-wide. There is no per-board wake.
- SLEEP is ACKed per board, so the host knows who is asleep. WAKE is not ACKed; the scan that
  follows is the check.
