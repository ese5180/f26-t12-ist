# Anchor low power: hub-scheduled receive windows (design)

Date: 2026-11-16. Extends Part 2 of the [closed-loop HIL plan](../hil/closed-loop-hil-plan.md)
(tag low power) to anchors. Implementation plan: [`anchor-low-power-plan.md`](anchor-low-power-plan.md).

**Status: built in dwm1001_twr 1.5.** The sections *As built* and *Follow-up* at the end
record where the code differs from the design above; the current reference is
[`dwm1001_twr/README.md`](../../dwm1001_twr/README.md#low-power-mode-tags-and-anchors).

## Intent

An anchor's DW1000 receiver is on all the time (`node_run()` re-arms `uwb_rx()` forever,
about 130 mA). That is why the anchor runs much warmer than the tag or the hub. During
tracking the hub already knows exactly when every tag will poll (`trk[i].due`, a fixed grid
of `trk_period` with tags `trk_period / nt` apart). The hub should hand that schedule to the
anchors so that each anchor can deep-sleep its DW1000 and wake up only for the tag slots,
reusing Part 2's tag sleep/wake code.

## Goals

- During `mode track` / `track`, anchors receive only in windows around each tracked tag's
  slot and keep the DW1000 in DEEPSLEEP in between.
- At boot, and whenever the anchor is not synced, it behaves exactly as today (always
  listening), so any hub can find it: scan, bench, field, setcal and setpos are unchanged.
- The anchor re-syncs to the hub regularly (default every 5 s, configurable at run time),
  and falls back to always listening on its own if the syncs stop.
- No regression in tracking: same `@R`/`@F`/`@K` rate as with always-listening anchors.
- The host (CLI and GUI) can turn anchor low power on and off and shows each anchor's sync
  state and counters.

## Non-goals

- Duty cycling while the hub is idle (between sessions). The anchor is on USB; idle
  listening stays as it is.
- Tag idle listening (Part 2 known limit #1). Not addressed here.
- Leaving out the windows of slots a still, motion-gated tag skips. The anchor wakes for
  every slot either way, which is safe but wastes a little power.
- Battery-life figures. Measuring with the PPK2 comes later.

## Anti-goals (failure even if it "works")

- An anchor that stays asleep after the hub has gone, or after a reboot of the hub, and so
  cannot be found by `scan`. The fallback must bring it back within seconds.
- Anchor low power turned on by anything other than the hub (same rule as MOT-06..08):
  never at boot, and never during scan, bench or field.
- A change to the hub's tag timing that Parts 1 and 2 have already verified, beyond adding
  the sync slot.

## Approaches considered

1. **Hub sends each anchor the schedule (chosen).** When tracking starts, the hub sends a
   SCHED frame to each anchor and waits for its ACK. The anchor sleeps between the windows
   the frame describes. The hub refreshes the schedule in a sync slot every few seconds,
   and the anchor falls back if the refreshes stop. Reuses `tag_wait()`'s clock mapping
   and leaves tag timing alone.
2. Hub beacon every period: simpler sync, but one extra frame and wake-up per period, and
   it changes the hub's verified tracking timing.
3. Anchors learn the schedule by overhearing POLLs: no protocol change, but fragile. An
   anchor cannot tell a stopped tag from one skipping slots under motion gating, and has
   no clean signal to stop.

The user picked approach 1.

## Protocol

New frame type `UWB_SCHED = 0x33` (hub to anchor). `UWB_ACK` with `what = UWB_SCHED`
answers it. Frames from older firmware go unanswered, and the hub then treats that anchor
as always listening.

SCHED payload (little-endian):

| Field | Type | Meaning |
| --- | --- | --- |
| op | u8 | 1 = start/refresh, 0 = end (go back to always listening) |
| epoch | u8 | schedule generation; changes when the tag set or period changes |
| period_uus | u32 | `trk_period` |
| win_pre_uus | u16 | window opens this long before a slot (covers kick lead and guard) |
| win_post_uus | u16 | window stays open this long after a slot (covers the exchange and guard) |
| sync_every | u16 | the sync slot comes every `sync_every` periods |
| sync_off_uus | u32 | offset of the sync slot from the period start |
| lease_ms | u16 | without a valid refresh for this long the anchor falls back |
| ack_slot | u8 | this anchor's ACK slot in the sync slot (its index in the hub's anchor list) |
| resp_uus, slot_uus | u16, u16 | ACK timing in the sync slot (the hub's `tm`) |
| ref_uus | u32 | from the period start to this frame's TX time |
| n | u8 | number of tag slots |
| off_uus[n] | u32 | offset of each tag slot from the period start |

Time reference: the hub sends every SCHED as a delayed TX at a time it knows exactly.
"Period start" is that TX time minus a `ref_uus` (u32, also in the payload) back to the
current period's start on the hub's grid. The anchor uses its RX timestamp of the frame
as the hub's TX time (time of flight, under 100 ns, is ignored).

**Start (unicast).** When `cmd_track` starts and anchor low power is on, the hub sends
SCHED op=1 to each anchor before the first tag kick, while the anchors are still listening
all the time. It retries 3 times (`send_and_ack`). An ACK means the anchor is synced. An
anchor that does not answer stays always-listening, which is still correct. At every sync
slot the hub also unicasts SCHED to anchors that are not synced yet (they are listening
all the time, so they hear it). This picks up anchors that reboot mid-session, or that
are still waiting out the lease of an earlier session.

**Refresh (broadcast, sync slot).** Every `sync_every` periods the hub transmits SCHED
op=1 as a broadcast at the sync slot, which every synced anchor is awake for. Each anchor
answers with an ACK in its own `ack_slot`. The ACK value is its drift correction, and its
counters follow (see Status lines). Each refresh re-anchors the anchor's clock mapping and
extends its lease.

**End.** When the session ends (stop, rounds done, another mode), the hub broadcasts SCHED
op=0 at the next tag slot time, when every synced anchor is awake, and repeats it in the
next two slot times. Anchors that hear it go back to always listening at once. Anchors
that miss it fall back when their lease runs out. The hub also sends END before it runs
any other command, if a session left anchors synced.

## Hub (`hub.c`)

- New state: anchor low power on/off, default **on**, and `lp_sync_ms`, default 5000. New
  command `lp [on|off] [sync_ms]` prints `@Y lp <0|1> <sync_ms>`. It is accepted while
  idle; while tracking only the query works.
- `cmd_track`: after it computes `trk_period`, `phase` and `base`, it computes the tag
  slot offsets (`i * phase`) and a sync slot in the largest gap between two tag exchanges
  (each exchange takes `ex_uus`). If no gap fits SCHED plus the ACK slots, it stretches
  `trk_period` just enough, the same way it already stretches the period for many tags.
  It then unicasts SCHED to each anchor in `trk_list` (the hub itself excluded) and emits
  `@Y <addr> sync <1|0>`.
- The tracking event loop gets a third event type next to "POLL deadline" and "kick": the
  sync slot. At it the hub transmits the refresh, collects the ACKs and emits `@Y` lines.
- On every exit path from `cmd_track`, the END sequence above runs, then
  `@Y <addr> sync 0` for each anchor.
- Window sizes the hub sends: `win_pre = KICK_LEAD_UUS + guard`,
  `win_post = MISS_WIN_UUS + exchange length + guard`, where
  `guard = 200 µs + 40 ppm × 2 × sync interval`. Builder: check that the exchange length covers
  RESP, FINAL and REPORT for `trk_nl` responders.

## Anchor (`uwb_node.c`, anchor role)

- New loop `anchor_synced(const struct sched *)`, entered from `node_run()` when a valid
  SCHED op=1 arrives (ACKed first). It:
  1. Maps hub time to CPU time once per SCHED: it reads `uwb_now()` and `cpu_us()`
     together and turns the frame's RX timestamp into a CPU-clock instant. This is the
     same idea as `tag_wait()`.
  2. Computes the next wake-up: the earliest of the next tag window (`slot - win_pre`) and
     the next sync slot.
  3. Sleeps the DW1000 (`uwb_sleep()`) when the gap is over `LP_MIN_SLEEP_US`, otherwise
     just idles it. It `k_usleep()`s until `UWB_WAKE_US` before the window, then calls
     `uwb_wake()`.
  4. In a tag window: `uwb_rx()` until the window ends. It handles POLL (`handle_poll`,
     unchanged), SCHED op=0, and SETCAL/SETPOS to itself. Anything else is ignored.
  5. In the sync slot: it receives the refresh, re-maps the clock, records the measured
     drift (expected minus actual arrival, in µs), renews the lease, and sends its ACK at
     `rx_ts + resp_uus + ack_slot * slot_uus`.
  6. It leaves for always listening on op=0, on lease expiry, on a failed `uwb_wake()`
     (chip reset, which `uwb_wake()` already does), or on a `uwb lp off` shell command.
- Anchors keep using `housekeeping()` and `node_note_result()`. Like the tag, the anchor
  turns `fleet_set_tracking_active` off when no POLL arrives.
- Counters added to `struct uwb_lp_stats`: windows, polls heard, syncs, lease expiries,
  last and max drift. `uwb lp` prints them too.

## Kconfig

- `TWR_LOW_POWER`: `default y if TWR_ROLE_TAG || TWR_ROLE_ANCHOR`. `TWR_LP_DW_SLEEP`
  works for both roles. `FLEET_BT_SLOW_ADV` stays default y under it.
- New `TWR_LP_ANCHOR_SYNC` (anchor only, default y, needs `TWR_LP_DW_SLEEP`): the SCHED
  handling. With it off, an anchor never ACKs SCHED and so stays always-listening. That
  build is the "before" baseline.
- `UWB_PROTO_VERSION` goes to 3 (new frame type). Older peers keep working (see Protocol).

## Status lines (hub to host)

- `@Y lp <on> <sync_ms>`: the anchor low power setting.
- `@Y <addr> sync <0|1>`: the anchor is synced, or has gone back to always listening.
- `@Y <addr> stat <windows> <polls> <drift_us> <wake_fail> <lease_exp>`: from each refresh
  ACK.

`hub.c`'s header comment documents them with the other lines.

## Host (`host/src`, `host/gui`)

- `protocol`: `@Y` lines arrive as `Simple` messages (kind 'Y'). No new struct is needed
  unless the GUI wants typed fields.
- `Session` (`app.cpp`): `anchor_lp` (map addr to synced flag, last stat, last drift),
  updated the same way as `note_motion`. It is cleared on `@M` idle, as `hub_gating` is.
- CLI: `track --anchor-lp on|off` (default: leave the hub's setting) sends `lp on|off`
  before `mode track`. `--anchor-sync-ms N` sets the refresh interval. The track summary
  prints, per anchor, "low power: synced, drift X µs, N windows, M polls", or "always
  listening".
- `link.cpp`: allow `lp` as a side command, like `id` and `heartbeat`.
- `sim.cpp`: the simulated hub answers `lp` and emits `@Y` sync/stat lines during track,
  so the end-to-end tests and the GUI work without hardware.
- GUI: an "Anchor low power" toggle next to the gating controls, and a per-anchor state in
  the board list (synced / always listening, drift).
- Tests: `test_protocol` parses `@Y`. `test_end_to_end` covers a simulated track with anchor
  low power on and off, and checks the sync lines and that ranges keep coming.

## Verification

- All three roles build (hub, anchor, tag), with anchor low power on and off.
- The host builds and its tests pass.
- On hardware (user): `mode track` with one anchor shows `@Y <a> sync 1`, then `stat` lines
  every 5 s with a small drift, and the same `@K` rate as before. Stopping gives
  `sync 0`, and a `scan` straight after finds the anchor. Pulling the hub's USB brings the
  anchor back to always listening within `lease_ms`. The Saleae marker on P0.13 shows the
  anchor's DW1000 waking only around the tag slots.

## Builder's calls (marked as such)

- Default refresh interval 5 s, lease 3 × refresh (15 s).
- Guard 200 µs plus drift allowance for 40 ppm over two refresh intervals (one missed
  refresh is tolerated without the windows drifting off).
- Anchor low power is **on by default in the hub** (`lp off` for the baseline). The host
  leaves it alone unless `--anchor-lp` is given.
- Unsynced anchors get a unicast SCHED at every sync slot.
- Exact frame layout above; the builder may reorder fields if the code is simpler.
- The GUI layout of the toggle and per-anchor state.

## As built (2026-11-16): differences from the design above

- **Start is a broadcast, not one unicast per anchor.** The SCHED payload lists the anchors
  (`na`, `anchor[]`), and an anchor's ACK slot is its index in that list. The hub sends up to
  three rounds before the first tag slot. Because refreshes are broadcasts too, an anchor that
  is not synced (rebooted, or waiting out an old lease) syncs from the next refresh it hears.
  The separate catch-up unicast is therefore not needed. `ack_slot` is gone from the payload.
- **The anchor chooses its own guards.** The hub sends only `win_pre = KICK_LEAD_UUS` and
  `win_post = MISS_WIN_UUS`. The anchor adds 200 µs plus 100 ppm (no rate estimate yet) or
  10 ppm (after one) of the time since its last fix, capped at 20 ms. It estimates the rate
  of its CPU clock against the hub from consecutive re-syncs, and nudges the mapping by half
  the error of every POLL that arrives within 400 µs of its slot. The window closes as soon
  as the POLL has been answered, so `win_post` only covers a POLL that comes late.
- **The hub's sync schedule uses a 64-bit extension of the DW1000 clock** (`hub_now64()`), so
  re-sync intervals longer than the DW1000's 17 s wrap work (`lp` accepts 500-600000 ms).
- **Anchor console:** `@L sync 1 <hub> <epoch>` and `@L sync 0 <end|lease|dw1000> <windows> <polls>`.
  `uwb lp` also prints `@L async <windows> <polls> <syncs> <lease_exp> <drift_us_last> <drift_us_max>`.

## Follow-up (2026-11-16): runtime switches for anchors and tags

- `lp anchors on|off [sync_ms]` and `lp tags on|off`. `lp on|off` still means the anchors.
  Both also work while tracking.
- The sync slot is now reserved whenever tracking has an anchor, even with anchor low power
  off, so `lp anchors on` mid-session can start in the next period's sync slot. All anchors
  receive all the time then, so they hear it. `lp anchors off` mid-session sends "end" in the
  next re-sync slot, the one the synced anchors are awake for.
- Tags: `UWB_TRACK_LP`, an optional last byte of the TRACK CMD, sets the switch at session
  start. `UWB_RESP_LP` (u8, after the GATE fields) carries it in every hub RESP. The tag reports
  it in its POLL as `UWB_MF_LP`, and the hub prints `@Y <tag> sleep <0|1>` on change. Tags
  without the field keep their last setting (on by default).
- Host: `istcal lowpower`, `track --tag-lp`. The GUI's Low power section has On/Off buttons.
  While tracking they set `Session::lp_want`, which `track` sends at the next tag cycle.
