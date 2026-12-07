# Idle Sleep Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** When a tracking session ends, the hub puts every anchor and tag into a deep sleep
that listens briefly once per interval. Before the next board-using command, the hub wakes
them with a burst of wake frames that is longer than one interval. The GUI's Stop and Track
therefore sleep and wake the boards.

**Architecture:** There are two new UWB frames, `UWB_SLEEP` (ACKed per board in slots) and
`UWB_WAKE` (a back-to-back burst, each frame carrying the time left). Boards run a new loop,
`idle_sleep()`, in `uwb_node.c` that reuses `uwb_sleep()`/`uwb_wake()`. The hub sends SLEEP
at the end of `cmd_track()` and a wake burst in `exec()` before any board-using command. It
persists its idle setting in Zephyr settings. The host parses the new `@Y` lines, the
simulator models them, and the CLI and GUI get switches.

**Tech Stack:** Zephyr/NCS v3.4.0 C (nRF52832 + DW1000), C++20 host (MSVC, CMake, Dear ImGui), the tests' own `TEST`/`CHECK` framework (`host/tests/check.hpp`).

**Spec:** [`idle-sleep-design.md`](idle-sleep-design.md)

## Global Constraints

- Sleep only on the hub's SLEEP frame after a tracking session. Never at boot, never during or after `scan`, `bench` or `field` (MOT-06..08).
- Idle interval 100–10000 ms, default 1000 ms. `IDLE_MS_MAX` = 10000. `listen_us` default 2000.
- Wake burst length = `interval_ms` + `UWB_WAKE_US` + `listen_us` + 5 ms + `interval_ms` / 10.
- Idle sleep is **on by default** in the hub.
- The first board-using command after a hub boot always sends a wake burst, sized from the stored `idle_ms` (Zephyr settings key `hub/idle`), or from `IDLE_MS_MAX` if nothing is stored.
- Board-using commands: `scan`, `mode track|bench|field`, `track`, `pair`, `ring`, `setcal`, `setpos`, `motion`.
- Status lines (hub): `@Y idle <0|1> <interval_ms>`, `@Y <addr> asleep 1`, `@Y sleep <acked> <listed>`, `@Y wake <ms_left>` (at the start and then every 1000 ms), `@Y wake done`.
- Board console: `@L idle 1 <interval_ms>`, `@L idle 0 <wake|dw1000|shell> <listens> <heard>`, and `uwb lp` adds `@L idle <listens> <heard> <wakes> <asleep_ms> <awake_ms>`.
- `UWB_SLEEP = 0x34`, `UWB_WAKE = 0x35`. `UWB_PROTO_VERSION` goes from 4 (current) to **5**. The design doc says 4 because it was written before the last bump; 5 is right.
- Kconfig `TWR_LP_IDLE_SLEEP`: bool, default y, `depends on TWR_LP_DW_SLEEP`.
- Firmware version: `VERSION_MINOR = 7`. Build one role at a time with its `PATCHLEVEL` (1 anchor, 2 hub, 3 tag), as `dwm1001_twr/README.md` explains.
- Bluetooth slow advertising and the UART console stay on while asleep.
- Single-core firmware: a flag between the shell and the radio thread is a plain `volatile` word (no atomics).
- Commits: stage only your own files (many files in the tree have line-ending-only changes that belong to the user). Use the user's Windows git identity (`cmd.exe /c "git config --get user.name"` / `user.email`).

## Review Focus

1. **The hub reboots while the boards sleep.** The next Track must still find every board. Pinned by `sim_hub_reboot_while_asleep_wakes_on_first_scan` (Task 3).
2. **Stop, then straight into another mode** (the GUI's Field or Bench right after Track). The boards must take part. Pinned by `bench_right_after_track_finds_every_board` (Task 3); the firmware skips SLEEP when `have_pending` (Task 2).
3. **A board with old firmware** never ACKs SLEEP. It must not be marked asleep, it stays reachable, and the count shows the gap. Pinned by `idle_sleep_with_old_board_firmware` (Task 3).
4. **A long interval (10 s) exceeds the host's 5 s quiet timeout during the burst.** The hub's `@Y wake <ms_left>` every second keeps the host waiting. Pinned by `sim_wake_burst_reports_progress_every_second` (Task 3); on hardware, Task 5 step 4.
5. **`lp idle off`:** Stop leaves every board listening, exactly as before. Pinned by `idle_sleep_off_keeps_boards_listening` (Task 3).

---

### Task 1: Board side: frames, Kconfig and the `idle_sleep()` loop

**Files:**
- Modify: `dwm1001_twr/src/uwb_radio.h` (frame types, `UWB_PROTO_VERSION`, `struct uwb_lp_stats`)
- Modify: `dwm1001_twr/src/uwb_node.h` (SLEEP/WAKE payload helpers shared with the hub)
- Modify: `dwm1001_twr/src/uwb_node.c` (`node_run()` case, `idle_sleep()`, the shell request)
- Modify: `dwm1001_twr/src/main.c` (`uwb lp` line, `uwb idle off`)
- Modify: `dwm1001_twr/Kconfig`

**Interfaces:**
- Produces (in `uwb_node.h`, used by the hub in Task 2):
  - `#define UWB_SLEEP_MAX_BOARDS 32`
  - `struct uwb_sleep_req { uint16_t interval_ms, listen_us, resp_uus, slot_uus; uint8_t na; uint16_t addr[UWB_SLEEP_MAX_BOARDS]; };`
  - `uint8_t *sleep_put(uint8_t *p, const struct uwb_sleep_req *s);` and `bool sleep_parse(const uint8_t *p, uint16_t len, struct uwb_sleep_req *s);`. Layout (LE): `interval_ms u16, listen_us u16, resp_uus u16, slot_uus u16, na u8, addr[na] u16`. Parse rejects `interval_ms` outside 100–10000, `na == 0`, `na > UWB_SLEEP_MAX_BOARDS`, or a short length.
  - `#define UWB_WAKE_LEN 5`. Payload: `burst_id u8, left_us u32`.
  - `void node_request_idle_exit(void);` (shell → radio thread)
- Produces (in `uwb_radio.h`): `struct uwb_lp_stats` gains `uint32_t idle_listens, idle_heard, idle_wakes; uint64_t idle_awake_ms;`. The existing `asleep_ms` keeps counting the deep-sleep time.

These helpers are shared by both sides, so build them **outside** the `CONFIG_TWR_LP_*` guards (the hub builds without low power).

- [ ] **Step 1: Frame types and version.** In `uwb_radio.h`, add `UWB_SLEEP = 0x34` ("hub -> all: sleep between sessions, listening every interval") and `UWB_WAKE = 0x35` ("hub -> all: wake burst; time left to its end"), and set `UWB_PROTO_VERSION 5`. Extend `struct uwb_lp_stats` as in Interfaces.
- [ ] **Step 2: Kconfig.** Add `config TWR_LP_IDLE_SLEEP` after `TWR_LP_ANCHOR_SYNC`: bool "Sleep between sessions, woken by the hub's wake burst", `default y`, `depends on TWR_LP_DW_SLEEP`. The help text gives the behaviour in two sentences, plus "=n is the always-listening baseline".
- [ ] **Step 3: `sleep_put()` / `sleep_parse()`** in `uwb_node.c`, next to `sched_put()`/`sched_parse()`, with the declarations in `uwb_node.h`.
- [ ] **Step 4: `node_run()` entry** (under `CONFIG_TWR_LP_IDLE_SLEEP`): `case UWB_SLEEP:` → `handle_sleep(&rx)`. If the frame is a broadcast, parses, and lists `uwb_self.addr` at index `k`, the board sends an ACK (`what = UWB_SLEEP`, rc 0, value 0) as a **delayed** TX at `uwb_add_uus(rx.ts, resp_uus + k * slot_uus)`. It uses the same 4-byte ACK body as `send_ack()`, so factor out a `send_ack_at(rx, what, rc, value, at)` rather than duplicating it. Then it calls `idle_sleep(&s)`. A board not in the list ignores the frame.
- [ ] **Step 5: `static void idle_sleep(const struct uwb_sleep_req *s)`.** Algorithm (the parts the signature does not fix):
  - On entry: `motion_set_gating(false, false)` and `fleet_set_tracking_active(false)`, then print `@L idle 1 <interval_ms>`. `int64_t next = cpu_us() + interval_ms * 1000`.
  - Loop: `housekeeping()`. If `idle_exit_req` is set, clear it and leave with why = `shell`. `uwb_sleep()`, then `k_usleep(next - UWB_WAKE_US - cpu_us())` (skip the sleep if that is ≤ 0). If `uwb_wake() != 0`, leave with why = `dw1000`. `idle_listens++`, then open the listen window: call `uwb_rx(&rx, remaining, true)` repeatedly until `listen_us` has passed since the wake. Only `rx.type == UWB_WAKE` with `pl_len >= UWB_WAKE_LEN` counts (`idle_heard++` for every frame received). On a WAKE: `end = cpu_us() + get32(rx.pl + 1)`. If `end - cpu_us() > LP_MIN_SLEEP_US`, `uwb_sleep()`, `k_usleep` until `end - UWB_WAKE_US`, then `uwb_wake()` (a failure there is why = `dw1000`). Then `idle_wakes++` and leave with why = `wake`. Otherwise `uwb_idle()`, add the awake time of this listen to `idle_awake_ms`, set `next += interval_ms * 1000`, and if `next` is already in the past, step it forward by whole intervals (a fixed grid, so the timing does not creep).
  - On leaving: the DW1000 is awake and idle. Print `@L idle 0 <why> <listens> <heard>` (this session's counts), then return to `node_run()`.
- [ ] **Step 6: Shell.** `node_request_idle_exit()` sets `static volatile bool idle_exit_req`. In `main.c`, add `uwb idle off` (it calls it and prints `@L idle exit requested`), and add the `@L idle ...` line (Global Constraints) to `cmd_uwb_lp`, under `CONFIG_TWR_LP_IDLE_SLEEP`.
- [ ] **Step 7: Build anchor and tag, then the baseline.**
  Run (from WSL): `cmd.exe /c "tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_idle_anchor dwm1001_twr -- -DCONFIG_TWR_ROLE_ANCHOR=y"`, the same with `b_idle_tag` and `-DCONFIG_TWR_ROLE_TAG=y`, and `b_idle_tag_off` with `-DCONFIG_TWR_ROLE_TAG=y -DCONFIG_TWR_LP_IDLE_SLEEP=n`.
  Expected: all three link, with no new warnings. Note the flash sizes for Task 5.
- [ ] **Step 8: Commit.** `git add` the five files and run `git commit -m "firmware: boards sleep between sessions on the hub's SLEEP and wake on its burst"`.

### Task 2: Hub: idle setting, SLEEP at the end of tracking, wake burst before board use

**Files:**
- Modify: `dwm1001_twr/src/hub.c`

**Interfaces:**
- Consumes: `struct uwb_sleep_req`, `sleep_put()`, `UWB_WAKE_LEN`, `UWB_SLEEP`, `UWB_WAKE` (Task 1).
- Produces: the hub commands `lp idle [on|off] [interval_ms]`, `sleep` and `wake`, and the `@Y` lines in Global Constraints (used by Task 3).

- [ ] **Step 1: State.** `static bool idle_on = true; static uint16_t idle_ms = 1000; static bool idle_stored;` (true when settings held a value), `static bool idle_woke_since_boot;`, plus `bool asleep;` in `struct node`. `#define IDLE_MS_MIN 100`, `IDLE_MS_MAX 10000`, `IDLE_LISTEN_US 2000`.
- [ ] **Step 2: Persistence.** Add `SETTINGS_STATIC_HANDLER_DEFINE(hub_idle, "hub", NULL, idle_set, NULL, NULL)`. `idle_set` reads the 3-byte value `on u8, ms u16` for the key `idle` and sets `idle_stored = true`. Call `settings_load_subtree("hub")` once at the top of `hub_run()` (the fleet layer's `SYS_INIT` has already mounted the settings). `lp idle ...` saves with `settings_save_one("hub/idle", buf, 3)`. Guard everything with `IS_ENABLED(CONFIG_SETTINGS)`. Without settings, the first burst after boot uses `IDLE_MS_MAX`.
- [ ] **Step 3: `cmd_lp`.** Accept `lp idle` (query), `lp idle on|off`, and `lp idle on|off <ms>`, with ms in 100–10000. The usage error becomes `@E usage: lp [anchors|tags|idle] [on|off] [ms]`. **Every** `lp` form prints `@Y idle <0|1> <ms>` first and then the existing `@Y lp ...` line last, so the host's `is_done('Y', "lp")` still ends the command. `lp idle` is accepted while tracking too (it is already routed through `cmd_side()`), and the new setting takes effect at the session's end.
- [ ] **Step 4: `static void idle_sleep_roster(void)`.** List the anchors and tags from `roster` (role ≠ hub, at most `UWB_SLEEP_MAX_BOARDS`). Use `resp_uus = tm.resp_uus`, `slot_uus = tm.slot_uus`, `interval_ms = idle_ms`, `listen_us = IDLE_LISTEN_US`. Send the SLEEP frame up to 3 rounds: an immediate `uwb_tx(..., expect_resp = true)`, then collect ACKs (`what == UWB_SLEEP`, matching seq) until `tx_ts + resp_uus + na * slot_uus + 1000` UUS, in the same loop shape as `lp_send()`. Rounds 2 and 3 list only the boards that have not answered. For each ACK: `node.asleep = true` and `@Y <addr> asleep 1`. At the end: `@Y sleep <acked> <listed>`. Remember `idle_given_ms = idle_ms` for the wake.
- [ ] **Step 5: Call it at the end of `cmd_track()`**, after the `lp_stop()` block and before `out("@T %u", cycles)`: `if (idle_on && !have_pending) idle_sleep_roster();`. `have_pending` is set when another mode was requested, so going straight into bench or field skips the sleep.
- [ ] **Step 6: `static void idle_wake_burst(uint32_t ms)`.** `end = k_uptime_get() + ms_burst`, where `ms_burst` follows the burst-length formula in Global Constraints. Then loop: build a WAKE frame (broadcast, `burst_id` = a static counter, `left_us = (end - now) * 1000`) and send it with an immediate `uwb_tx` and `uwb_tx_done(NULL, 2000)`, back to back. Every 64 frames, call `cmd_side()` and stop if it returns true. Every 1000 ms, print `@Y wake <ms_left>` (also once at the start). At the end: clear `asleep` on every roster node, set `idle_woke_since_boot = true`, and print `@Y wake done`.
- [ ] **Step 7: `static void idle_wake_if_needed(void)`.** If any roster node is `asleep`, call `idle_wake_burst(idle_given_ms)`. Otherwise, if `!idle_woke_since_boot && idle_on`, call `idle_wake_burst(idle_stored ? idle_ms : IDLE_MS_MAX)`. Call it at the top of the `exec()` branches for the board-using commands listed in Global Constraints, after their argument checks pass. For `mode`, call it only for track, bench and field, not for idle or a query.
- [ ] **Step 8: Commands.** In `exec()`: `sleep` → `idle_sleep_roster()` (even with `idle_on` off: it is explicit). `wake` → `idle_wake_burst(MAX(idle_ms, idle_given_ms))`. Document `lp idle`, `sleep`, `wake` and the four `@Y` lines in the header comment, next to `lp`.
- [ ] **Step 9: Build the hub.** `cmd.exe /c "tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_idle_hub dwm1001_twr -- -DCONFIG_TWR_ROLE_HUB=y"` should link with no new warnings.
- [ ] **Step 10: Commit.** Run `git commit -m "hub: put boards to sleep when tracking ends, wake them before they are used"`.

### Task 3: Host: protocol and session state, simulator, end-to-end tests

**Files:**
- Modify: `host/src/app.hpp`, `host/src/app.cpp` (`Session::note_lp`, `Session::identify`)
- Modify: `host/src/sim.hpp`, `host/src/sim.cpp`
- Test: `host/tests/test_protocol.cpp`, `host/tests/test_end_to_end.cpp`

**Interfaces:**
- Consumes: the hub's lines and commands from Task 2.
- Produces (used by Task 4):
  - `struct HubIdle { bool on = true; int interval_ms = 1000; };`, then in `Session`: `std::optional<HubIdle> hub_idle;` and `std::map<int, bool> asleep;` (addr → asleep).
  - `SimBoard::idle = true` (false = old firmware: never ACKs SLEEP) and `SimBoard::asleep = false`.
  - `SimHub`: `bool idle_on = true; int idle_ms = 1000; bool woke_since_boot = true;` and `void reboot();`, which forgets the hub's asleep marks, sets `woke_since_boot = false`, and leaves the boards' own `asleep` as it was.

- [ ] **Step 1: Write the failing tests.**

```cpp
// test_protocol.cpp
TEST(parse_idle_sleep_lines) {
    auto i = parse_line("@Y idle 1 1000");
    auto y = i ? as_simple(*i, 'Y', "idle") : nullptr;
    CHECK(y && y->fields.size() == 3 && y->fields[2] == "1000");
    auto w = parse_line("@Y wake done");
    CHECK(w && as_simple(*w, 'Y', "wake"));
}

// test_end_to_end.cpp
TEST(session_follows_idle_sleep_reports) {   // note_lp: idle, asleep, wake done
    // feed "@Y idle 0 2500" -> hub_idle {false, 2500}; "@Y 0042 asleep 1" -> asleep[0x42];
    // "@Y sleep 1 1" changes nothing; "@Y wake 900" changes nothing; "@Y wake done" -> asleep empty
}
TEST(track_end_puts_boards_to_sleep_and_scan_wakes_them) {
    // session(tmp, 2, 1); identify; cmd_track --seconds 1
    // CHECK every anchor and tag: r.s->asleep.at(addr) && r.hub->board(addr).asleep
    // CHECK a "@Y sleep 3 3" message was seen
    // identify(3, true) again: CHECK r.s->asleep.empty(), roster has all 3, no board asleep in the sim
}
TEST(idle_sleep_off_keeps_boards_listening) {
    // r.s->run("lp idle off", is_done('Y', "lp"), 3.0); track 1 s
    // CHECK r.s->asleep.empty() and no "@Y sleep" line was seen
}
TEST(idle_sleep_with_old_board_firmware) {
    // set r.hub->board(tag).idle = false; track 1 s
    // CHECK "@Y sleep 2 3"; !r.s->asleep.count(tag); the anchors are asleep
}
TEST(bench_right_after_track_finds_every_board) {
    // track 1 s (boards asleep), then cmd_bench / "mode bench 1": CHECK ranges between every pair
}
TEST(sim_hub_reboot_while_asleep_wakes_on_first_scan) {
    // track 1 s; r.hub->reboot(); identify: CHECK a "@Y wake 10000" line (no stored interval
    // in the sim after a reboot) and the roster has every board
}
TEST(sim_wake_burst_reports_progress_every_second) {
    // "lp idle on 5000"; track 1 s; identify, collecting "@Y wake <n>" lines:
    // CHECK at least 5 progress lines before "@Y wake done"
}
```

  Fill in each body with the existing helpers (`session()`, `args()`, `Capture`, `contains`) and put the exact values from the comments in its `CHECK`s.
- [ ] **Step 2: Run them and see them fail.** Run `cmd.exe /c "host\build.cmd test"`. Expected: build errors (no `asleep`, `hub_idle` or `reboot`), then the new tests FAIL.
- [ ] **Step 3: Session.** In `Session::note_lp`, before the address parsing, handle `f[0] == "idle"` (sets `hub_idle`), `f[0] == "wake"` (`asleep.clear()` when `f[1] == "done"`) and `f[0] == "sleep"` (ignored). After the parsing, handle `f[1] == "asleep"` (sets `asleep[addr]`). In `identify()`, copy `asleep` before the scan. Afterwards, for each address that was asleep and is not in the roster, `warn("<name>: was asleep and did not answer after the wake-up (still asleep, out of range or off)")`. Do **not** clear `asleep` at the top of `identify()` (`anchor_lp` and `tag_lp` are cleared there, but `asleep` must survive until `@Y wake done`).
- [ ] **Step 4: Simulator.** `lp idle ...` follows the firmware's `cmd_lp` (Task 2, Step 3), including `@Y idle` before `@Y lp`. At the end of `SimHub::track()`, before `@T`, if `idle_on` is set: each listed board with `idle` true gets `asleep = true` and `@Y <addr> asleep 1`, then `@Y sleep <acked> <listed>`. Every board-using command (`scan`, `mode track|bench|field`, `track`, `pair`, `ring`, `setcal`, `setpos`, `motion`) first runs `wake_if_needed()`. That is a burst when any board is asleep or `!woke_since_boot`: its size is `idle_ms` (or 10000 when `!woke_since_boot`), it prints `@Y wake <ms>` and then one line per remaining second, sleeps that long only when `pace` is set, then clears every `asleep`, sets `woke_since_boot = true`, and prints `@Y wake done`. The sim's `sleep` and `wake` commands map to the same functions. A board that is asleep in the sim does not answer a scan, which is how the Review Focus tests can fail. The burst wakes every sleeping board, including the ones the hub has forgotten after a `reboot()`.
- [ ] **Step 5: Run the tests and see them pass.** Run `cmd.exe /c "host\build.cmd test"`. Expected: every test PASSES, including the existing low-power tests. If an existing test counted exact lines of a second track, adjust it only by the new `@Y` lines.
- [ ] **Step 6: Commit.** Run `git commit -m "host: follow idle sleep (@Y idle/asleep/wake), simulate it, end-to-end tests"`.

### Task 4: Host: CLI and GUI switches, asleep state shown

**Files:**
- Modify: `host/src/cli.hpp`, `host/src/cli.cpp` (options), `host/src/app.cpp` (`hub_lp_set`, `lp_text`, `lowpower`, the new `sleep`/`wake` commands, `LpWant` in the track loop), `host/src/app.hpp` (`LpWant`)
- Modify: `host/gui/controller.hpp`, `host/gui/controller.cpp`, `host/gui/ui.cpp`
- Test: `host/tests/test_end_to_end.cpp`, `host/tests/test_gui.cpp`
- Modify: `host/README.md` (low power section)

**Interfaces:**
- Consumes: `Session::hub_idle`, `Session::asleep` (Task 3).
- Produces: `Args::idle` (`"on"`, `"off"` or `""`) and `Args::idle_ms` (0 = leave it); `LpWant::idle{-1}` and `LpWant::idle_ms{0}` (`std::atomic<int>`); `std::string Controller::set_idle_sleep(bool on, int interval_ms = 0);`; and `Snapshot` carries `hub_idle` and `asleep`, copied the same way as `hub_lp`/`tag_lp`.

- [ ] **Step 1: Write the failing tests.**

```cpp
// test_end_to_end.cpp
TEST(lowpower_command_sets_idle_sleep) {
    // cli lowpower --idle off -> r.hub->idle_on == false, out contains "idle sleep off"
    // cli lowpower --idle on --idle-ms 2000 -> idle_on && idle_ms == 2000,
    //   out contains "idle sleep on, listening every 2 s"
    // --idle-ms 50 -> exit code != 0 (range 100-10000)
}
TEST(sleep_and_wake_commands) {
    // identify; cli sleep -> every board asleep in sim and session; cli wake -> none asleep
}
// test_gui.cpp
TEST(controller_idle_sleep_buttons) {
    // connect sim("2,1"); set_idle_sleep(false) -> snapshot hub_idle && !on
    // set_idle_sleep(true, 2000) -> on && interval_ms == 2000
    // command("track --seconds 1"); wait_idle -> snapshot asleep has 3 entries, all true
    // command("scan") -> snapshot asleep empty
}
```

- [ ] **Step 2: Run them and see them fail.** Run `cmd.exe /c "host\build.cmd test"`. Expected: build errors on `idle`, `idle_ms` and `set_idle_sleep`.
- [ ] **Step 3: CLI.** Add `lowpower --idle on|off` and `--idle-ms MS` (100–10000, with an error message otherwise). `hub_lp_set()` gets `idle` and `idle_ms` parameters and sends `lp idle on|off [ms]`. `lp_text()` adds `; idle sleep on, listening every {:g} s` or `; idle sleep off` (nothing if the hub never sent `@Y idle`). Add the commands `sleep` (runs `sleep`, done on `@Y sleep`, quiet timeout 5 s) and `wake` (runs `wake`, done on a `Y` message whose `fields[0] == "wake" && fields[1] == "done"`, quiet timeout 5 s). Add both to the help text and the GUI console's command list next to `lowpower`. In the track loop, where `lp_want.anchors`/`tags` are sent, also send `lp idle on|off [ms]` from `lp_want.idle`/`idle_ms`.
- [ ] **Step 4: Controller.** Write `set_idle_sleep()` in the same shape as `set_low_power()`. While tracking, set `lp_want.idle`/`idle_ms` and return `"idle sleep on: the boards sleep when tracking stops"` (or `"idle sleep off: the boards keep listening when tracking stops"`). Otherwise run `lowpower --idle on|off [--idle-ms N]`.
- [ ] **Step 5: UI.** In the **Low power** section, add a third row "Idle sleep" with On/Off. Make the `row` lambda take which switch it controls (anchors, tags or idle) instead of `bool tags`. Lit = `s.hub_idle->on`. Below the anchor re-sync field, add `ImGui::InputInt("idle listen interval (ms)", &idle_ms_)`, clamped to 100–10000, default 1000 (sent with Idle sleep On). Extend the help marker: "Idle sleep: when tracking stops, the anchors and tags sleep and listen for the hub once per interval; Track wakes them first (up to one interval's delay)." In the device details, for anchors and tags, when `s.asleep[addr]` is set, show `Asleep: wakes at the next Track or scan`. In the board list, show the status as "asleep" in grey instead of its usual colour.
- [ ] **Step 6: Run the tests and see them pass.** Run `cmd.exe /c "host\build.cmd test"`. Expected: all tests PASS.
- [ ] **Step 7: Docs.** In `host/README.md`, under "Low power: anchors and tags", add `--idle`, `--idle-ms`, `sleep`, `wake` and what Stop/Track do now.
- [ ] **Step 8: Commit.** Run `git commit -m "host: idle sleep switch and interval in CLI and GUI, asleep boards shown"`.

### Task 5: Version, docs, full build and hardware check list

**Files:**
- Modify: `dwm1001_twr/VERSION` (`VERSION_MINOR = 7`)
- Modify: `dwm1001_twr/README.md` (the low-power table gets a `CONFIG_TWR_LP_IDLE_SLEEP` row, the hub command table gets `lp idle`/`sleep`/`wake`, the `@Y`/`@L` lines go in, the troubleshooting table gets "a board does not answer the scan after Stop": wait one interval, or check its console for `@L idle 1`)
- Modify: `docs/hil/closed-loop-hil-plan.md` (Known limit #1: "addressed by idle sleep", with a link to the design, plus an "Idle sleep" subsection holding the hardware steps below)
- Modify: `docs/low-power/idle-sleep-design.md` (the status line at the top, and `UWB_PROTO_VERSION` 5)

- [ ] **Step 1: Build all three roles at 1.7** with their patch levels. Set `PATCHLEVEL = 1` and run `cmd.exe /c "tools\build_twr.cmd anchor"`, then 2 for `hub` and 3 for `tag`, then restore `PATCHLEVEL = 3`. Expected: `dwm1001_twr\dist\ist-anchor-v1.7.1`, `ist-hub-v1.7.2` and `ist-tag-v1.7.3` all exist. Note the flash sizes against the slot (196,272 B).
- [ ] **Step 2: Host build and tests.** Run `cmd.exe /c "host\build.cmd test"`. Expected: all PASS.
- [ ] **Step 3: Write the hardware steps into the HIL plan** (the user runs them, and Claude never flashes without asking):
  1. Track for 10 s in the GUI, then Stop. The hub shows `@Y sleep n n`, and every board's console shows `@L idle 1 1000`.
  2. Wait 60 s, then `uwb lp` on an anchor and on a tag. `@L idle` should show listens ≈ 60 and `idle_awake_ms / 60000` ≈ 0.9 %. Estimated current = duty × 130 mA + 1.1 mA floor ≤ 6.5 mA.
  3. Saleae on P0.13 (J7 pin 8): one pulse of about 9 ms per second while asleep.
  4. Press Track: `@Y wake ...` lines, then `@Y wake done`. The scan finds every board, ranges come in, and each board shows `@L idle 0 wake`. Repeat with `lowpower --idle-ms 10000`: the host does not time out.
  5. Reset the hub while the boards sleep, then press Track. The first scan sends a long burst and finds them all.
  6. Power-cycle a sleeping tag: it comes back listening and is found without a burst.
  7. `lowpower --idle off`, Track, Stop: no `@Y sleep`, and the boards keep listening.
  8. Later, with a PPK2: asleep against always listening, to replace the estimate.
- [ ] **Step 4: Commit and push.** Run `git commit -m "dwm1001_twr 1.7: idle sleep; docs and HIL steps"`, then `git push`.
