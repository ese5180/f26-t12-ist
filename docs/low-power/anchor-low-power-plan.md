# Anchor low power Implementation Plan

> **Status: implemented 2026-11-16 (dwm1001_twr 1.5).** Kept as the record of
> the plan. The code differs from it where the design's *As built* and
> *Follow-up* sections say (broadcast start instead of unicast, anchor-chosen
> guards, `lp anchors|tags`); the current reference is
> [`dwm1001_twr/README.md`](../../dwm1001_twr/README.md#low-power-mode-tags-and-anchors)
> and, for the host, [`host/README.md`](../../host/README.md#low-power-anchors-and-tags).

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** During tracking, anchors keep their DW1000 asleep except in windows around the tag slots the hub schedules, re-syncing to the hub every few seconds.

**Architecture:** New `UWB_SCHED` frame. The hub unicasts it at the start of tracking and broadcasts refreshes in a sync slot. A new anchor loop in `uwb_node.c` maps hub time to the CPU clock (like `tag_wait()`) and sleeps between windows. The host gets an `lp` command, `@Y` lines, CLI flags, sim support and a GUI toggle.

**Tech Stack:** Zephyr/NCS v3.4.0 C (nRF52832 + DW1000), C++20 host (CMake, Dear ImGui).

**Spec:** [`anchor-low-power-design.md`](anchor-low-power-design.md)

## Global Constraints

- Anchor low power never at boot. Only a hub's SCHED turns it on. scan, bench and field run with anchors always listening.
- An anchor falls back to always listening on SCHED op=0, on lease expiry (`lease_ms`, default 3 × 5000 ms), or on a failed wake.
- Hub default: anchor low power on, `sync_ms` 5000. `lp [on|off] [sync_ms]` sets them and prints `@Y lp <0|1> <sync_ms>`.
- `UWB_SCHED = 0x33`, `UWB_PROTO_VERSION = 3`.
- Status lines: `@Y <addr> sync <0|1>` and `@Y <addr> stat <windows> <polls> <drift_us> <wake_fail> <lease_exp>`.
- Window: `win_pre = KICK_LEAD_UUS + guard`, `win_post = MISS_WIN_UUS + exchange + guard`, `guard = 200 µs + 40 ppm × 2 × sync_ms`.

## Review Focus

1. A hub reset or USB pull mid-session: the anchor must be back to always listening within `lease_ms` (lease check in the anchor loop).
2. `stop`, then `scan` straight away: END must reach the anchors before the DISCOVER (END runs on every `cmd_track` exit).
3. Many tags at a short period, so there is no gap for the sync slot: the hub stretches the period instead of overlapping it.
4. Old anchor firmware (no ACK): the hub keeps tracking with that anchor as always listening, and no error spam.
5. Windows that overlap (tags close together): the anchor merges them and does not sleep for less than `LP_MIN_SLEEP_US`.

---

### Task 1: Protocol constants and Kconfig

**Files:** `dwm1001_twr/src/uwb_radio.h`, `dwm1001_twr/Kconfig`

- [ ] Add `UWB_SCHED = 0x33` to `enum uwb_type`, set `UWB_PROTO_VERSION 3`, and add `#define UWB_SCHED_LEN(n) (31 + 4 * (n))`, documented with the payload table from the spec.
- [ ] Extend `struct uwb_lp_stats` with `windows, polls, syncs, lease_exp` (u32) and `drift_us_last, drift_us_max` (i32 / u32).
- [ ] Kconfig: `TWR_LOW_POWER` `default y if TWR_ROLE_TAG || TWR_ROLE_ANCHOR`. Add `TWR_LP_ANCHOR_SYNC` (bool, default y, `depends on TWR_ROLE_ANCHOR && TWR_LP_DW_SLEEP`).
- [ ] Commit.

### Task 2: Anchor synced loop

**Files:** `dwm1001_twr/src/uwb_node.c`, `uwb_node.h`, `main.c` (`uwb lp` prints the new counters)

**Interfaces:** Produces `struct uwb_sched { op, epoch, period_uus, win_pre_uus, win_post_uus, sync_every, sync_off_uus, lease_ms, ack_slot, resp_uus, slot_uus, ref_uus, n, off_uus[TRK slots ≤ 8] }`, `bool sched_parse(const uint8_t *p, uint16_t len, struct uwb_sched *s)` and `uint8_t *sched_put(uint8_t *p, const struct uwb_sched *s)`, both shared with the hub (declared in `uwb_node.h`).

- [ ] `node_run()`: on `UWB_SCHED` to this board with op=1 (anchor build with `TWR_LP_ANCHOR_SYNC` only), ACK it (`what = UWB_SCHED`, value 0), then call `anchor_synced(&s, rx.ts)`. Without the option, ignore SCHED.
- [ ] `anchor_synced()`: keep `period_start_cpu_us` (int64, CPU µs) computed from `rx_ts - ref_uus`, using `cpu_us()` and `uwb_now()` read together. Loop: pick the next event (tag window `start + k*period + off_i - win_pre`, or the sync slot `start + m*sync_every*period + sync_off - win_pre`), sleep or idle, wake, receive until the window ends, then handle the frame:
  - POLL: `handle_poll()`, `polls++`.
  - SCHED op=1 broadcast: re-map, drift = expected minus actual (µs), renew the lease, ACK at `rx_ts + resp_uus + ack_slot*slot_uus` carrying value = drift (i16) and the counters as an extended ACK payload (`windows u16, polls u16, wake_fail u8, lease_exp u8`).
  - SCHED op=0: return.
  - SETCAL/SETPOS to self: existing handlers.
- [ ] Exit on lease expiry (`lease_exp++`), a failed `uwb_wake()`, or op=0. Always leave the DW1000 awake and idle, then `print_identity()`-free return to the listen loop.
- [ ] Builds for anchor and tag (Task 5 runs the builds).

### Task 3: Hub scheduling

**Files:** `dwm1001_twr/src/hub.c`

- [ ] State `lp_on = true`, `lp_sync_ms = 5000`, per-anchor `synced`, a sync event in the `cmd_track` loop. `lp` command in `exec()` and, query-only, in `cmd_side()`. Header comment documents `lp` and `@Y`.
- [ ] `cmd_track`: compute slot offsets and the sync slot (largest gap after a tag exchange, at least `SCHED tx + n_anchors ACK slots`; otherwise stretch `trk_period`). Unicast SCHED (3 tries) to each anchor in `trk_list[1..]` and emit `@Y <a> sync <0|1>`.
- [ ] Sync event: broadcast SCHED op=1 at an exact delayed TX, collect ACKs until the last ACK slot ends, emit `@Y <a> stat ...`. Then unicast SCHED to unsynced anchors. Anchors that miss 3 refreshes in a row become unsynced (`@Y <a> sync 0`).
- [ ] Exit path: if any anchor is synced, broadcast SCHED op=0 at the next 3 slot times, then emit `@Y <a> sync 0` for each.

### Task 4: Host

**Files:** `host/src/app.cpp`, `app.hpp`, `cli.cpp`, `link.cpp`, `sim.cpp`, `sim.hpp`, `host/gui/*`, `host/tests/test_protocol.cpp`, `test_end_to_end.cpp`

- [ ] Test: `@Y 1a2b stat 50 48 -12 0 0` parses as Simple 'Y' with 6 fields.
- [ ] `Session::anchor_lp` (map addr to `{synced, windows, polls, drift_us}`), fed from `note_messages` next to `note_motion` and cleared on `@M idle`.
- [ ] CLI: `--anchor-lp on|off` and `--anchor-sync-ms N`. `track` sends `lp <on|off> <ms>` before `mode track` and prints a per-anchor summary at the end.
- [ ] `link.cpp`: `lp` is a side command.
- [ ] sim: `lp` command, `@Y` sync/stat lines during track (stat every `sync_ms` of simulated time), sync 0 at the end.
- [ ] End-to-end test: sim track with `--anchor-lp on` shows `sync 1` for every anchor and ranges keep coming. With `off`, no `sync 1`.
- [ ] GUI: an "Anchor low power" checkbox (sends `lp`) and per-anchor state in the board list.

### Task 5: Build, test, docs

- [ ] Firmware builds: hub, anchor, tag (`tools\ncs.cmd west build ... -d dwm1001_twr\build_<role>`). Flash sizes noted.
- [ ] Host build and `ist_tests` pass.
- [ ] [`docs/hil/closed-loop-hil-plan.md`](../hil/closed-loop-hil-plan.md) Part 2 gets an "Anchor low power" subsection with the hardware check steps from the spec.
- [ ] Commit and push.
