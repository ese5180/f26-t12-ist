# Tag Target Placement Implementation Plan

> **Status: implemented (dwm1001_twr 1.6, host).** Tasks 1 to 12 were carried out;
> the boxes below were left as written. Where the code went another way, the design's
> [*As built*](target-placement-design.md#as-built-dwm1001_twr-16-host-as-of-2026-11-26)
> section says so. The bench steps of Tasks 8 to 11 (LEDs, button, three-board run)
> and the PPK2 step of Task 12 are tracked in the
> [bench tests](../guides/ist-guide.md#3-test-procedures) (B4, C18-C21, Part E).
> `README_USER_GUIDE.md` is now [`docs/guides/ist-guide.md`](../guides/ist-guide.md) (the firmware guide was merged into it on 2026-11-29).

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Store per-scene target positions on the host, capture a mark with the button on a tag, and guide a prop onto that mark with the tag's four LEDs.

**Architecture:** The host owns every decision. Each tracking cycle it computes a tag's error against its target in the selected scene, applies tolerance and hysteresis per axis, and hands the hub a one-byte LED state that rides in the hub's response to that tag. The tag renders the byte on four pins and knows nothing else. The tag's button sets a bit in its next POLL; the hub reports it as `@X <addr> mark 1`; the host, in record mode, writes the tag's current fix into the selected scene.

**Tech Stack:** Zephyr / NCS v3.4.0, C (nRF52832, `dwm1001_twr`); C++20 (`host/`, Dear ImGui for `istgui`); the project's own `check.hpp` test framework.

**Spec:** [`target-placement-design.md`](target-placement-design.md)

## Global Constraints

- Protocol version `UWB_PROTO_VERSION` 3 → **4**. `VERSION` 1.5 → **1.6**; patch level per role, anchor 1.6.1, hub 1.6.2, tag 1.6.3.
- Default tolerance **0.05 m**, per target. Hysteresis: dark at the tolerance, lit again at **1.5 ×** it. On the mark is a **±tolerance box per axis**, never a radius.
- Tag dark timeout **2.5 s**. Host keepalive at least every **1.0 s**.
- Reserved guidance bytes: **0xFF** = no trusted fix (all four pulsing ~1 Hz), **0xFE** = mark recorded (one 100 ms flash of `led1_green`, edge-triggered). Otherwise 2 bits per LED: 0 off, 1 slow, 2 medium, 3 fast.
- Host holds 0xFE for **three cycles (~250 ms)**; the tag flashes once on the transition into it.
- LED pins (all active low): `led0_red` P0.14 = push downstage (−x), `led1_green` P0.30 = push upstage (+x), `led2_red` P0.22 = push stage right (−y), `led3_blue` P0.31 = push stage left (+y). Button `sw0` P0.2, pull-up, active low.
- All four LEDs run off **one 50 ms master tick**; phase resets whenever the state byte changes.
- Guidance is 2D (x, y). `z` is accepted in files and ignored.
- `scenes.json` is written atomically (`scenes.json.tmp` then `rename()`).
- Track mode is the default at start; the tag buttons are live only in record mode.
- No floating point in firmware. The tag image has ~18 KB of slot headroom; `gpio-keys` only if `CONFIG_INPUT` costs under 2 KB.
- Host builds and tests: `cmd.exe /c "host\build.cmd test"` from WSL, or `host\build.cmd test <name>` for a subset. Firmware builds: `cmd.exe /c "tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\b_<role> dwm1001_twr -- -DCONFIG_TWR_ROLE_<ROLE>=y"`. There is no firmware unit-test framework in this repo; firmware tasks are verified by a clean build plus the `uwb guide` shell command.

## Review Focus

Five things the spec implies but no task's own deliverable would exercise. Each has a test added to the task that owns the code.

1. **A target naming a tag that is not powered on or not in the roster.** Most scenes will have one. It must be skipped silently for guidance and shown as absent in the panel, never crash the track loop or drop the target from the file. (Task 6)
2. **A hand-edited `scenes.json` with a nonsense tolerance** — `0`, negative, or absent. Zero would make the on-mark test unreachable and the LEDs blink forever. Clamp to a sane floor and warn. (Task 2)
3. **An unreadable or half-written `scenes.json`.** The store must refuse to load and warn rather than start empty, because starting empty and then saving destroys a production's marks. (Task 2)
4. **Two targets for the same tag in one scene, or two scenes with the same name.** Hand-editing makes both easy. Last one wins is fine; silently guiding to the wrong one of two is not. (Task 2)
5. **A scene selected when there is no field calibration**, so no tag ever gets a fix. Every tag should read "no trusted fix" rather than the host sitting silent. (Task 5)

---

### Task 1: Protocol contract

**Files:**
- Modify: `dwm1001_twr/src/uwb_radio.h:35` (version), `:66-83` (flags)
- Modify: `dwm1001_twr/src/uwb_node.c:148-152` (the `UWB_RESP_LP` parse branch)

**Interfaces:**
- Produces: `UWB_RESP_GUIDE` 0x20, `UWB_MF_MARK` 0x20, `UWB_GUIDE_LOST` 0xFF, `UWB_GUIDE_MARKED` 0xFE, `UWB_PROTO_VERSION` 4; `struct uwb_exch` gains `uint8_t guide; bool have_guide;`

- [ ] **Step 1: Add the constants to `uwb_radio.h`**

`UWB_RESP_GUIDE 0x20` (u8 LED state follows, last field), `UWB_MF_MARK 0x20` (POLL only: the button was pressed since the last poll), `UWB_GUIDE_LOST 0xFF`, `UWB_GUIDE_MARKED 0xFE`. Bump `UWB_PROTO_VERSION` to 4. Comment each the way the neighbouring flags are commented.

- [ ] **Step 2: Fix the `UWB_RESP_LP` parse branch so it advances**

`uwb_node.c:148` currently reads `p[0]` without `p += 1; left -= 1;`, because LP is the last field today. Make it advance like every branch above it, then add the `UWB_RESP_GUIDE` branch after it, storing into `x->guide` / `x->have_guide` for `k == 0`. **A guidance byte appended after LP is silently misparsed without this change.**

- [ ] **Step 3: Add `guide` and `have_guide` to `struct uwb_exch`**

In `dwm1001_twr/src/uwb_node.h`, beside `lp_sleep` / `have_lp`.

- [ ] **Step 4: Build all three roles**

Run the three `west build` lines from Global Constraints with `-d dwm1001_twr\b_hub|b_anchor|b_tag`.
Expected: three clean builds; each log line reads `dwm1001_twr role: <role>`.

- [ ] **Step 5: Commit**

```bash
git add dwm1001_twr/src/uwb_radio.h dwm1001_twr/src/uwb_node.h dwm1001_twr/src/uwb_node.c
git commit -m "twr: protocol 4, guidance and mark flags"
```

---

### Task 2: The scene store

**Files:**
- Create: `host/src/scenes.hpp`, `host/src/scenes.cpp`
- Create: `host/tests/test_scenes.cpp`
- Modify: `host/CMakeLists.txt` (both new sources)

**Interfaces:**
- Produces:
  - `struct Target { std::string hwid, name; double x = 0, y = 0; std::optional<double> z; double tolerance = 0.05; };`
  - `struct Scene { std::string name; std::vector<Target> targets; };`
  - `struct FrameStamp { long long cal_id = 0; std::string layout_time; double rms_m = 0; };`
  - `class SceneStore` with `void load(const std::filesystem::path&)`, `void save() const`, `bool loaded() const`, `const std::vector<Scene>& scenes() const`, `std::optional<std::string> selected() const`, `void select(const std::string&)`, `Scene* find(const std::string&)`, `const Target* target_for(const std::string& scene, const std::string& hwid) const`, `void set_target(const std::string& scene, const Target&)`, `void clear_target(const std::string& scene, const std::string& hwid)`, `std::optional<FrameStamp> frame() const`, `void stamp(const FrameStamp&)`, and the warning list `const std::vector<std::string>& warnings() const`. Mutating calls save.
  - `double clamp_tolerance(double)` — the floor rule, public so Task 3 can use the same value.
  - `std::array<std::string, 4> direction_labels() const` / `void set_direction_labels(const std::array<std::string, 4>&)`, stored at the top level of the file, defaulting to `{"upstage", "downstage", "stage left", "stage right"}`. The spec puts them in `scenes.json`, so the store owns them; Task 7 only edits them.

- [ ] **Step 1: Write the failing tests** in `host/tests/test_scenes.cpp`

```cpp
TEST(scenes_round_trip) {
    // write two scenes, one tag in both, reload, compare every field
}
TEST(scenes_missing_file_is_empty_and_loaded) {
    // load() on a nonexistent path: loaded() true, scenes() empty, no warning
}
TEST(scenes_corrupt_file_refuses) {
    // half-written JSON: loaded() false, one warning, save() writes nothing
}
TEST(scenes_name_only_target_resolves_through_devices) {
    // a target with "name" and no "hwid" resolves; hwid wins when both disagree;
    // an unresolvable name is kept, warned about, and skipped for guidance
}
TEST(scenes_duplicate_target_and_scene_names) {
    // two targets for one hwid in a scene and two scenes of one name:
    // the last wins, each produces a warning
}
TEST(scenes_bad_tolerance_is_clamped) {
    // tolerance 0, -1 and absent all become 0.05 (floor), each non-absent one warns
}
TEST(scenes_atomic_save_keeps_previous_on_failure) {
    // a save into an unwritable directory leaves the old file byte-identical
}
TEST(scenes_frame_stamp_optional_and_set_on_first_capture) {
    // no "frame" loads clean; stamp() then save() writes it; a mismatch is reported
}
TEST(scenes_direction_labels_default_and_round_trip) {
    // absent -> the four defaults; set, save, reload -> the edited four
}
```

- [ ] **Step 2: Run them to verify they fail**

Run: `cmd.exe /c "host\build.cmd test scenes"`
Expected: FAIL — `scenes.hpp` not found.

- [ ] **Step 3: Implement `scenes.hpp` / `scenes.cpp`**

Follow `host/src/devices.*` for shape: a mutex, `load` tolerating a missing file, `save` to the loaded path, JSON through `host/src/json.*`. Two things differ from `devices.*`: the save is atomic (write `<path>.tmp`, `std::filesystem::rename` over the target), and a parse error sets `loaded() == false` and refuses to save, so a corrupt file is never overwritten with an empty one. `clamp_tolerance` floors at 0.01 m and returns 0.05 for absent. Schema exactly as the spec's *Keys* and *Frame stamp* sections.

- [ ] **Step 4: Run tests to verify they pass**

Run: `cmd.exe /c "host\build.cmd test scenes"`
Expected: PASS, all nine.

- [ ] **Step 5: Give `DeviceRegistry::save` the same atomic write**

`host/src/devices.cpp` — reuse the helper from `scenes.cpp` (declare it in `scenes.hpp` or `util.hpp`; do not copy it).

- [ ] **Step 6: Run the whole suite**

Run: `cmd.exe /c "host\build.cmd test"`
Expected: PASS, previous count + 9.

- [ ] **Step 7: Commit**

```bash
git add host/src/scenes.hpp host/src/scenes.cpp host/src/devices.cpp host/tests/test_scenes.cpp host/CMakeLists.txt
git commit -m "host: scene target store with atomic writes"
```

---

### Task 3: The guidance mapping

**Files:**
- Modify: `host/src/scenes.hpp`, `host/src/scenes.cpp`
- Modify: `host/tests/test_scenes.cpp`

**Interfaces:**
- Consumes: `Target`, `clamp_tolerance` (Task 2)
- Produces:
  - `struct AxisState { bool lit_x = false, lit_y = false; };` — the hysteresis carried per tag between cycles
  - `uint8_t guide_byte(double err_x, double err_y, double tolerance, AxisState& st)` — the axis pad byte; `0x00` when both axes are inside
  - `constexpr uint8_t GUIDE_LOST = 0xFF, GUIDE_MARKED = 0xFE;`
  - `bool on_mark(double err_x, double err_y, double tolerance)` — the box test the tag, the tick and the map all use

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(guide_byte_on_mark_is_zero) {
    // |ex|,|ey| < tol -> 0x00
}
TEST(guide_byte_picks_the_lit_led_by_sign) {
    // +x lights led1_green, -x led0_red, +y led3_blue, -y led2_red;
    // never both LEDs of a pair
}
TEST(guide_byte_rate_rises_as_it_closes) {
    // 2 m -> slow, mid -> medium, just outside tol -> fast, per axis independently
}
TEST(guide_byte_hysteresis) {
    // lit at 0.20 stays lit at 0.06 (above tol, below 1.5x) and goes dark at 0.04;
    // dark at 0.04 stays dark at 0.06 and lights again at 0.08
}
TEST(guide_byte_axes_are_independent) {
    // x inside tol, y outside: only the y pair is lit
}
TEST(on_mark_is_a_box_not_a_circle) {
    // ex = ey = 0.04 with tol 0.05 is on the mark (0.057 m away), ex = 0.06 is not
}
```

- [ ] **Step 2: Run to verify they fail**

Run: `cmd.exe /c "host\build.cmd test guide"`
Expected: FAIL — `guide_byte` not declared.

- [ ] **Step 3: Implement `guide_byte` and `on_mark`**

Pure functions, no I/O. Rate thresholds are the implementer's to pick within the spec's shape (slow far out, fast just outside tolerance); pin them as named constants at the top of the file so Task 10's documentation can quote them.

- [ ] **Step 4: Run to verify they pass**

Run: `cmd.exe /c "host\build.cmd test guide"`
Expected: PASS, all six.

- [ ] **Step 5: Commit**

```bash
git add host/src/scenes.hpp host/src/scenes.cpp host/tests/test_scenes.cpp
git commit -m "host: axis-pad guidance byte with per-axis hysteresis"
```

---

### Task 4: `@X ... mark` and the simulator

**Files:**
- Modify: `host/src/protocol.cpp` (if `@X` needs a field-count change), `host/src/sim.cpp:274-290`, `host/src/sim.hpp`
- Modify: `host/src/link.cpp:84` (the mid-command whitelist)
- Modify: `host/tests/test_protocol.cpp`

**Interfaces:**
- Produces: the simulated hub accepts `guide <addr> <byte>` and records the latest byte per tag, readable as `SimHub::guide_of(int addr)`; `SimHub::press_button(int addr)` emits `@X <addr> mark 1` on that tag's next cycle.

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(protocol_parses_mark_line) {
    // "@X 1be7 mark 1" parses as Simple with fields {"1be7","mark","1"}
}
TEST(sim_accepts_guide_and_reports_it) {
    // "guide 1be7 2a" -> guide_of(0x1be7) == 0x2a
}
TEST(sim_button_press_emits_mark_line) {
    // press_button then run a cycle: exactly one "@X 1be7 mark 1"
}
```

- [ ] **Step 2: Run to verify they fail**

Run: `cmd.exe /c "host\build.cmd test protocol"`
Expected: FAIL.

- [ ] **Step 3: Implement**

`@X` already parses as `Simple`; add the case only if the existing parser rejects three fields. Add `guide` to the simulator's command dispatch beside `motion` (`sim.cpp:274`) and to the mid-command whitelist in `link.cpp:84`, so it is accepted while a mode runs — the way `motion` and `lp` are.

- [ ] **Step 4: Run to verify they pass**

Run: `cmd.exe /c "host\build.cmd test protocol"`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add host/src/sim.cpp host/src/sim.hpp host/src/link.cpp host/src/protocol.cpp host/tests/test_protocol.cpp
git commit -m "host: simulate the guide command and the mark line"
```

---

### Task 5: Record mode, capture, and the track loop

**Files:**
- Modify: `host/src/app.hpp`, `host/src/app.cpp:1471-1600` (the track loop, beside `apply_gating`)
- Modify: `host/tests/test_end_to_end.cpp`

**Interfaces:**
- Consumes: `SceneStore`, `guide_byte`, `on_mark`, `AxisState` (Tasks 2-3); `@X ... mark` (Task 4)
- Produces: `enum class MarkMode { Track, Record };` on `Session`, with `Session::mark_mode`; `bool capture_mark(Session&, int addr)` returning whether it was written

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(track_sends_guidance_for_a_tag_with_a_target) {
    // simulated tag walked toward its target: bytes go fast -> slow -> 0x00
}
TEST(track_sends_lost_byte_when_the_fix_is_untrusted) {
    // fix goes stale mid-run -> 0xFF; recovers -> a real byte again
}
TEST(track_snap_off_sends_zero_twice_then_stops) {
    // clear the target mid-run: exactly two 0x00 bytes, then no more guide lines
}
TEST(track_keepalive_at_least_every_second) {
    // a tag held still off-mark for 3 s gets a guide line at least every 1.0 s
}
TEST(track_turns_gating_off_for_an_off_mark_tag) {
    // a tag with gating wanted and a target it is off: "motion <addr> off" is sent;
    // once on the mark, gating goes back to what devices.json wants
}
TEST(capture_in_record_mode_writes_the_fix) {
    // mark line in record mode -> target in the selected scene at the tag's fix
}
TEST(capture_in_track_mode_changes_nothing) {
    // mark line in track mode -> scene unchanged, one console line reporting it
}
TEST(capture_refused_without_scene_or_fix) {
    // no selected scene, no fix, and an untrusted fix: each refused with its reason
}
TEST(capture_stamps_an_unstamped_file) {
    // first capture into a file with no "frame" writes the current frame
}
TEST(no_field_calibration_gives_every_tag_the_lost_byte) {  // Review Focus 5
    // scene selected, no fixed positions: every tag with a target gets 0xFF
}
```

- [ ] **Step 2: Run to verify they fail**

Run: `cmd.exe /c "host\build.cmd test track"`
Expected: FAIL.

- [ ] **Step 3: Implement the per-cycle guidance**

In the track loop beside `apply_gating` (`app.cpp:1487`), which is the pattern to copy: a `std::map<int, double> guide_sent` for the keepalive and a `std::map<int, uint8_t> guide_last` so a byte is sent on change or after 1.0 s, whichever first. Untrusted means: no fix this cycle, the fix older than the SRS-03 stale threshold (`Snapshot::stale_after`), or `Fix::n == 0`. Send with `s.link->send(std::format("guide {:04x} {:02x}", tag, byte))`.

- [ ] **Step 4: Implement `capture_mark` and the mode**

`mark_mode` defaults to `MarkMode::Track`. On an `@X ... mark 1` line, in record mode write the tag's current fix through `SceneStore::set_target` and send `GUIDE_MARKED` for three cycles; otherwise report and leave the scene alone.

- [ ] **Step 5: Run to verify they pass**

Run: `cmd.exe /c "host\build.cmd test track"`
Expected: PASS, all ten.

- [ ] **Step 6: Run the whole suite**

Run: `cmd.exe /c "host\build.cmd test"`
Expected: PASS.

- [ ] **Step 7: Commit**

```bash
git add host/src/app.hpp host/src/app.cpp host/tests/test_end_to_end.cpp
git commit -m "host: guidance in the track loop, record mode and mark capture"
```

---

### Task 6: The `scenes` command and `track` options

**Files:**
- Modify: `host/src/cli.hpp`, `host/src/cli.cpp`, `host/src/app.cpp` (`dispatch`, the console)
- Modify: `host/tests/test_devices.cpp` (the file that already covers `devices`)

**Interfaces:**
- Consumes: `SceneStore` (Task 2), `Session::mark_mode` (Task 5)
- Produces: `void cmd_scenes(SceneStore&, const DeviceRegistry&, const Args&)`

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(scenes_command_lists_creates_selects_and_clears) {
    // --new, --select, --capture, --clear, --rename, --delete, --tolerance
}
TEST(scenes_command_works_without_a_hub) {
    // like `devices`: no link, no throw
}
TEST(scenes_command_reports_a_target_whose_tag_is_absent) {  // Review Focus 1
    // a target for a hwid not in the roster lists as "not seen", is not dropped,
    // and does not throw
}
TEST(track_scene_and_record_flags_parse) {
    // --scene NAME, --record, --no-guide; and console "record on|off"
}
```

- [ ] **Step 2: Run to verify they fail**

Run: `cmd.exe /c "host\build.cmd test scenes_command"`
Expected: FAIL.

- [ ] **Step 3: Implement**

`cmd_scenes` mirrors `cmd_devices` (`app.cpp:2117-2165`) for argument shape and table output. Add `--scene`, `--record` and `--no-guide` to `Args` and the `track` help, and `record on|off` to the console dispatch.

- [ ] **Step 4: Run to verify they pass**

Run: `cmd.exe /c "host\build.cmd test scenes_command"`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add host/src/cli.hpp host/src/cli.cpp host/src/app.cpp host/tests/test_devices.cpp
git commit -m "host: scenes command and track scene options"
```

---

### Task 7: The Scenes panel and the map

**Files:**
- Modify: `host/gui/controller.hpp`, `host/gui/controller.cpp`, `host/gui/ui.cpp`
- Modify: `host/tests/test_gui.cpp`

**Interfaces:**
- Consumes: `SceneStore`, `on_mark`, `MarkMode`, `capture_mark`
- Produces: on `Snapshot` — `std::vector<std::string> scene_names; std::string selected_scene; MarkMode mark_mode; std::map<int, TargetView> targets; std::deque<CapturePin> pins; std::optional<Banner> banner; std::array<std::string, 4> direction_labels;` where `struct TargetView { double x, y, tolerance; bool on_mark; bool seen; }` and `struct CapturePin { double x, y, wall; std::string tag; }`

- [ ] **Step 1: Write the failing tests**

```cpp
TEST(gui_scene_selection_updates_the_snapshot) {
    // selecting a scene fills targets[] with its tags and clears the previous set
}
TEST(gui_capture_drops_a_pin_and_raises_a_banner) {
    // a capture adds one pin at the fix and one banner; a refusal banners differently
}
TEST(gui_pins_and_banners_expire) {
    // both are gone after their lifetime
}
TEST(gui_mark_mode_switch_round_trips) {
    // Record/Track switch sets Session::mark_mode and shows in the snapshot
}
TEST(gui_on_mark_uses_the_box_test) {
    // the tick agrees with on_mark() at the corner case ex = ey = 0.04, tol 0.05
}
```

- [ ] **Step 2: Run to verify they fail**

Run: `cmd.exe /c "host\build.cmd test gui"`
Expected: FAIL.

- [ ] **Step 3: Implement the controller state**

Only the controller is tested; follow how `anchor_lp` and `tag_lp` already flow from the session into `Snapshot`.

- [ ] **Step 4: Implement the panel and the map drawing in `ui.cpp`**

A **Scenes** section in the left column: the Record/Track switch at its head (track mode visually plain, record mode unmistakable), then the scene list with New / Rename / Delete, then a row per tag with target, offset, tick, **Capture** and **Clear**. On the map, draw each target as a tolerance **box** with a line from its tag, plus capture pins. Direction labels are edited here. The chime may be the platform beep; keep it behind one function so the GLFW build can no-op it.

- [ ] **Step 5: Run the tests and build the window**

Run: `cmd.exe /c "host\build.cmd test"`
Expected: PASS. Then `host\build\istgui.exe --sim 2,1` opens with the Scenes panel.

- [ ] **Step 6: Commit**

```bash
git add host/gui/controller.hpp host/gui/controller.cpp host/gui/ui.cpp host/tests/test_gui.cpp
git commit -m "istgui: scenes panel, target boxes and capture pins"
```

---

### Task 8: The tag's LED renderer

**Files:**
- Create: `dwm1001_twr/src/leds.c`, `dwm1001_twr/src/leds.h`
- Modify: `dwm1001_twr/CMakeLists.txt`, `dwm1001_twr/Kconfig`, `dwm1001_twr/src/main.c` (the `uwb` shell)

**Interfaces:**
- Consumes: `UWB_GUIDE_LOST`, `UWB_GUIDE_MARKED` (Task 1)
- Produces: `void leds_init(void)`, `void leds_set(uint8_t state)`, `void leds_off(void)`

- [ ] **Step 1: Add `CONFIG_TWR_GUIDE` to `Kconfig`**

Default y on tags, n elsewhere, with help text naming the four LEDs and what each means.

- [ ] **Step 2: Implement `leds.c`**

Claim the four `gpio-leds` nodes by `DT_ALIAS(led0..led3)`. One `k_timer` at 50 ms drives everything; slow / medium / fast are whole multiples of it. `leds_set` stores the byte and **resets the phase**, so a new pattern starts on a clean edge. `UWB_GUIDE_LOST` renders as all four together at about 1 Hz. `UWB_GUIDE_MARKED` renders as a single 100 ms flash of `led1_green` **only on the transition into that value** — a repeat of the same byte does nothing — after which the previous state resumes. Nothing in this file touches the radio thread.

- [ ] **Step 3: Add the `uwb guide <byte>` shell command in `main.c`**

Beside the existing `uwb id` / `uwb lp`, guarded by `CONFIG_TWR_GUIDE`. It calls `leds_set` and prints `@L guide <byte>`.

- [ ] **Step 4: Build the tag and drive the LEDs by hand**

Run the tag build line, flash a **tag** (never the hub — board 7715 is the calibrated hub), then on its console:
`uwb guide 0x01`, `0x02`, `0x03`, `0x30`, `0xff`, `0xfe`, `0x00`.
Expected: the right LED at the right rate each time; 0xff all four in step; 0xfe one green flash, and a second `uwb guide 0xfe` does **not** flash again; 0x00 dark.

- [ ] **Step 5: Confirm the physical LED order**

While the board is on the bench, note which physical LED (D9..D12) each alias drives, and record it in the spec's LED table. The direction legend depends on it.

- [ ] **Step 6: Commit**

```bash
git add dwm1001_twr/src/leds.c dwm1001_twr/src/leds.h dwm1001_twr/src/main.c dwm1001_twr/CMakeLists.txt dwm1001_twr/Kconfig docs/superpowers/specs/2026-11-22-tag-target-placement-design.md
git commit -m "twr: LED renderer for the axis pad"
```

---

### Task 9: The tag applies the guidance byte

**Files:**
- Modify: `dwm1001_twr/src/uwb_node.c:802-930` (the tag's tracking loop)

**Interfaces:**
- Consumes: `x->guide` / `x->have_guide` (Task 1), `leds_set` / `leds_off` (Task 8)

- [ ] **Step 1: Apply the byte and run the dark timeout**

On each hub response carrying `have_guide`, call `leds_set(x->guide)` and record the uptime. A work item or the existing tag loop checks it: **2.5 s** with no guidance byte, or the end of the tracking session, calls `leds_off()`. `leds_off()` at boot as well.

- [ ] **Step 2: Build the tag**

Expected: clean build.

- [ ] **Step 3: Verify against the simulator-driven host**

With a real tag tracking and the host sending `guide` by hand from the console (`guide <addr> 03`), the LED follows; stop the host and the tag goes dark within 2.5 s.

- [ ] **Step 4: Commit**

```bash
git add dwm1001_twr/src/uwb_node.c
git commit -m "twr: tag renders the hub's guidance byte, dark after 2.5 s"
```

---

### Task 10: The button

**Files:**
- Modify: `dwm1001_twr/src/main.c`, `dwm1001_twr/src/uwb_node.c` (POLL flags), `dwm1001_twr/Kconfig`

**Interfaces:**
- Produces: `mark_peek()` (a token for the latched press, 0 if none or expired) and `mark_consume(token)` (clears the latch only if that press is still the latched one), plus `mark_init()` and `mark_clear()`. `tag_track` stamps `UWB_MF_MARK` on a POLL when `mark_peek()` is nonzero and consumes the token once the POLL has gone out. (`mark_take()` was removed as dead code.)

- [ ] **Step 1: Measure the driver choice**

Build the tag with and without `CONFIG_INPUT` / `gpio-keys`. Take `gpio-keys` only if the difference is under 2 KB; otherwise a raw GPIO interrupt on the `sw0` node with a `k_work_delayable` debounce. Record the measured numbers in the commit message.

- [ ] **Step 2: Implement the latch**

An atomic set from the interrupt (the way `src/motion.c` handles its state across threads), a **10 s expiry**, and a clear when a tracking session starts. `CONFIG_TWR_GUIDE_MARK_BUTTON`, default y on tags.

- [ ] **Step 3: Set `UWB_MF_MARK` in the tag's POLL**

In the POLL flags beside `UWB_MF_LP` / `UWB_MF_STILL`; clear the latch once the POLL is sent.

- [ ] **Step 4: Build and check on hardware**

Press the button while tracking: the hub prints `@X <addr> mark 1` exactly once. Press it while idle, wait 15 s, start tracking: nothing is reported.

- [ ] **Step 5: Commit**

```bash
git add dwm1001_twr/src/main.c dwm1001_twr/src/uwb_node.c dwm1001_twr/Kconfig
git commit -m "twr: tag mark button with a 10 s latch"
```

---

### Task 11: The hub's `guide` command

**Files:**
- Modify: `dwm1001_twr/src/hub.c:1150-1195` (the tracking RESP), the command table, `struct trk`

**Interfaces:**
- Consumes: `UWB_RESP_GUIDE`, `UWB_MF_MARK` (Task 1)
- Produces: the hub command `guide <addr> <byte>`; the line `@X <addr> mark 1`

- [ ] **Step 1: Add the per-tag cache**

`struct trk` gains `uint8_t guide; int64_t guide_at;`. `guide <addr> <byte>` sets both, accepted while a mode runs (like `motion` and `lp`), answering `@E guide: bad arguments` on a malformed line.

- [ ] **Step 2: Append the field to the tracking RESP**

At `hub.c:1172`, add `UWB_RESP_GUIDE` to the flag word when the cache is live, and write the byte **after** the LP byte, which must stay the documented field order. The `pl[]` buffer grows by one byte.

- [ ] **Step 3: Expire the cache**

Drop a byte not refreshed within **2 s** (append nothing after that) and clear every cache when the session ends. Without this a crashed host leaves the hub re-sending a stale instruction forever.

- [ ] **Step 4: Report the button**

When a tag's POLL carries `UWB_MF_MARK`, print `@X %04x mark 1`.

- [ ] **Step 5: Build the hub and run the three-board test**

Expected: clean build; `istcal --ble track` with a scene selected drives the tag's LEDs, and pressing the tag's button in record mode writes the mark.

- [ ] **Step 6: Commit**

```bash
git add dwm1001_twr/src/hub.c
git commit -m "twr: hub guide command, cache expiry and mark reporting"
```

---

### Task 12: Versions and documentation

**Files:**
- Modify: `dwm1001_twr/VERSION`, `dwm1001_twr/README.md`, `host/README.md`, `README_USER_GUIDE.md`

- [ ] **Step 1: Bump `VERSION` to 1.6**

Patch level per role as the README's *Building* section describes: anchor 1, hub 2, tag 3.

- [ ] **Step 2: Document the firmware side**

In `dwm1001_twr/README.md`: `guide` in the hub command table, `@X <addr> mark 1` in the result lines, the LED and button sections beside *Motion detection*, protocol 4, and the new Kconfig options in the *Files* table.

- [ ] **Step 3: Document the host side**

In `host/README.md`: a *Scenes and target placement* section (the workflow, record versus track mode, the LED legend, `scenes.json` with its schema), the `scenes` command in the command table, the new `track` options, `scenes.json` in the *Output* table, the Scenes panel in *The window*, and troubleshooting rows for a frame mismatch, an unresolvable target name, and a tag that stays on 0xFF.

- [ ] **Step 4: Measure what the LEDs cost**

With the PPK2 rig from `docs/hil/closed-loop-hil-plan.md`, measure a tag's current while
guiding (worst case: both pairs lit at the fast rate) against the same tag on the
mark with the LEDs dark. Record both numbers in `host/README.md` beside the
low-power section, so the battery cost of guidance is on record rather than assumed.

- [ ] **Step 5: Document the enclosure index mark**

The spec makes the physical index mark on the enclosure's upstage end a build
requirement, because two of the four LEDs are red and an upside-down board sends a
backdrop the wrong way. Write it into `README_USER_GUIDE.md` where the tag is
mounted, with the LED legend printed relative to that mark.

- [ ] **Step 6: Update the status sections**

Both READMEs carry an honest *Status*. Say what has run on hardware and what has not, in the style already there.

- [ ] **Step 7: Run the whole suite one more time**

Run: `cmd.exe /c "host\build.cmd test"`
Expected: PASS.

- [ ] **Step 8: Commit**

```bash
git add dwm1001_twr/VERSION dwm1001_twr/README.md host/README.md README_USER_GUIDE.md
git commit -m "docs: scenes, target placement and the tag LED legend"
```
