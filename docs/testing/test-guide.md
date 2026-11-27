# ist system test guide: dwm1001_twr firmware and istcal / istgui

A step-by-step guide that covers every feature of the `dwm1001_twr` firmware (hub, anchor,
tag) and of the host programs (`istcal`, `istgui`). Sources:
[`host/README.md`](../../host/README.md),
[`docs/target-placement/target-placement-design.md`](../target-placement/target-placement-design.md)
and [`dwm1001_twr/README.md`](../../dwm1001_twr/README.md).

The guide moves from no hardware to the full system, so each part only relies on the
parts before it:

| Part | Needs | Covers |
| --- | --- | --- |
| A | PC only | Build, unit tests, the simulator through `istcal` and `istgui`, scenes offline, OTA and heartbeat on simulated boards |
| B | One board at a time on USB serial | Boot, identity, calibration store, motion, low power self-test, tag LEDs (`uwb guide`) |
| C | Hub + anchor + tag, hub on a serial terminal | Every raw hub command |
| D | Hub + anchors + tag, `istcal` | Connection, scan, devices, bench, field (1D/2D/3D), track, low power, motion gating, heartbeat, OTA |
| E | Hub + anchor(s) + tag on 1.6, `istcal` | Scenes, guidance LEDs, mark button, record and track mode, frame stamp |
| F | Same, `istgui` | Every panel of the window against real boards |
| G | PPK2 rig | Power: low power and LED cost |
| H | Any | Error handling and recovery |

**Record every result.** For each numbered step, write PASS, FAIL (with what you saw) or
SKIP (with why). Keep the `cal_out\<run>\raw.log` of every failed step. Results go to
[`results/`](results/), one file per part and date (Part A:
[`results/2026-11-25-part-a.md`](results/2026-11-25-part-a.md)); logs, scripts and
screenshots stay in `GeneratedFiles/test-guide/`.

---

## 0. Before you start

### 0.1 Equipment

- PC with Windows 10 or later, Bluetooth, the Visual Studio 2022 Build Tools, CMake and
  Ninja (see `host/README.md`, *Setup*).
- At least 5 DWM1001-DEV boards (1 hub, 3 anchors, 1 tag) for the full 3D/2D cases; 3
  boards (hub, anchor, tag) cover everything except 2D/3D and the spare-range checks. A
  second tag is needed for the multi-tag steps.
- Tape measure (at least 5 m), masking tape for marks, a stopwatch, a dark room or a
  cover for the LED steps.
- A serial terminal (PuTTY, Tera Term or the nRF Terminal), 115200 8N1.
- A phone with nRF Connect Device Manager (only to confirm it is **disconnected**, and
  for the optional OTA comparison).
- PPK2 and the rig in [`docs/hil/closed-loop-hil-plan.md`](../hil/closed-loop-hil-plan.md) for Part G.

### 0.2 Firmware versions

| Feature | Minimum on hub, anchors and tags |
| --- | --- |
| roster, `mode` | 1.3.0 |
| `heartbeat`, everything in `istcal` | 1.4.0 |
| low power (`lp`) | 1.5 |
| scenes, guidance, mark button (protocol 4) | 1.6 (anchor 1.6.1, hub 1.6.2, tag 1.6.3) |

Flashing a board is a separate decision; this guide does not flash anything. Before you
start, run `uwb id` on every COM port and write down which board runs which role and
version. Roles move between boards, and the hub holds the calibration.

### 0.3 Bench record sheet

| Board | Role | UWB addr | Hardware ID | J-Link SN | COM | Firmware | Name given |
| --- | --- | --- | --- | --- | --- | --- | --- |
| | hub | | | | | | |
| | anchor1 | | | | | | |
| | anchor2 | | | | | | |
| | anchor3 | | | | | | |
| | tag1 | | | | | | |

---

## Part A: host without hardware

### A1. Build and unit tests

1. From the repository root, in PowerShell: `host\build.cmd test`.
   **Expect:** `istcal.exe`, `istgui.exe` and `ist_tests.exe` in `host\build\`, and
   `197 passed, 0 failed` (the count on 2026-11-26; 196 on 2026-11-25, before the
   `--tags-on-line` test was added).
2. Run a subset by name: `host\build.cmd test field`, then `host\build.cmd test scenes`.
   **Expect:** only the matching tests run, all pass.
3. `host\build\istcal.exe --help`. **Expect:** every command in the *Commands* table is
   listed: `scan status track bench field ring idle lowpower heartbeat ota log console
   scenes devices all`.
4. `host\build\istgui.exe --help`. **Expect:** usage printed in the terminal.
5. Optional: configure with `-DIST_GUI=OFF`. **Expect:** only `istcal.exe` is built.

### A2. istcal on the simulator, 1D/2D/3D

Use a separate output folder so real calibrations are not overwritten:
`--out cal_sim`.

**Simulator facts that matter for these steps:**

- The simulator puts the boards at fixed places, in metres: hub (0, 0, 1), anchor1
  (4, 0, 1), anchor2 (4, 3, 1), anchor3 (0, 3, 1; 2.2 with `,3d`), the first tag starting
  at (1.2, 0) in 1D and (1.2, 1.0) in 2D/3D (z 1.3 with `,3d`). Bench `--pos` values must
  match these, or the bench solve is fed wrong distances.
- Each `istcal --sim` process starts with fresh, uncalibrated simulated boards: stored
  delays, a test image or anything else on the "boards" is gone in the next command
  (only the files in `--out` remain). Run steps that build on a calibration in one
  `console` session.
- The command line cannot simulate a tag's button press; only the unit tests and the
  window's **Capture** button reach that path.

1. **Full flow, 1D:**
   `host\build\istcal.exe --sim 1,1 --out cal_sim all --pos hub=0 --pos anchor=4 --pos tag=1.2`
   **Expect:** scan (3 boards, "1D (a line)"), bench table with `after` within about
   2 cm of `tape`, field result, 10 s of tracking with `x` positions.
2. **2D:** `--sim 2,1 all --pos hub=0 --pos anchor1=4 --pos anchor2=4,3 --pos tag=1.2,1.0`.
   **Expect:** "2D (a plane)", positions with x and y.
3. **3D:** `--sim 3,1,3d all --pos hub=0,0,1 --pos anchor1=4,0,1 --pos anchor2=4,3,1
   --pos anchor3=0,3,2.2 --pos tag=1.2,1.0,1.3 --layout 3d`. **Expect:** "3D", x, y, z.
4. **4 anchors:** `--sim 4,1 scan`. **Expect:** "3D, with spare ranges".
5. **`--dim`:** `--sim 3,1 track --dim 2 --seconds 5`. **Expect:** 2D positions.
6. Each command on its own: `scan`, `status`, `ring`, `idle`, `lowpower`, `log --cmd "mode"`.
   **Expect:** each runs and writes `cal_sim\<date>-<time>-<command>\raw.log`.
7. **Console:** `--sim 2,1 console`, then type `scan`, `status`, `track --seconds 5`,
   `mode`, `verbose on`, `mode`, `verbose off`, `quit`. **Expect:** `ist>` prompt, raw `@M`
   line for `mode`, every `@` line shown with verbose on.
8. **Output files:** after a bench and a field run, check `roster.json`, `ranges.csv`,
   `calibration.json`, `layout.json`, `track.csv`, `track_ranges.csv` in the run folders,
   and the latest `roster.json`, `calibration.json` and `layout.json` in `cal_sim\`.
   In 1D, `track.csv` has the `off_line_m` column.

### A3. Track options (simulator)

1. `track --cal on`, `--cal off`, `--cal both`. **Expect:** with `both`, each line shows
   the uncorrected position and "differs N cm".
2. `track --every 0 --seconds 3`. **Expect:** a line per cycle.
3. `track --no-ekf`. **Expect:** method `fix` on every line instead of `ekf`.
4. `track --tags tag1` with `--sim 2,2`. **Expect:** only tag1 is tracked.
5. `track --anchor anchor1=3.0 --anchor anchor2=0,2.5` after `bench --clear` and
   `field --clear` (or in a fresh `--out`). **Expect:** positions from the tape-measured
   positions, "hub is the origin".
6. With no field calibration and no `--anchor`: **Expect:** ranges only, and
   `no positions for the fixed boards, so only ranges are shown`.
7. `track --push`. **Expect:** no error; `raw.log` shows `setpos` lines to the tag.
8. `track --tag-z 1.2`. **Expect:** 2D positions computed at that height.
9. `track --anchor-lp off --tag-lp on --anchor-sync-ms 2000`. **Expect:** the `@Y lp`
   setting reported for the run.

### A4. bench and field options (simulator)

1. `bench` with no `--pos`. **Expect:** refused, with the layout instructions.
2. `bench` with 3 `--pos`: exact solve, "no check". With 4 or more: over-determined
   table.
3. Leave one board out of `--pos`. **Expect:** the tool names it as keeping its factory
   delay.
4. `bench --dist hub-anchor=2.000`, `--prior-sigma 0.02`, `--rounds 250`, `--dry-run`
   (nothing stored), `--clear` (back to uncalibrated), `--self` (with enough boards).
5. `bench --data <earlier ranges.csv>`: solves again from the file; repeat `--data` for
   two sessions.
6. `field --x-anchor anchor2 --y-anchor anchor1 --side -1`: the y anchor lands on -y.
7. `field --layout 3d --order anchor1 anchor2 anchor3 --up -1 --z hub=1 --z anchor1=1 ...`
   with `--sim 3,1,3d`.
8. `field --dist hub-anchor1=4.000`, `--fixed-only`, `--dry-run`, `--clear`, and in 1D
   `--tags-on-line` (`--sim 1,1`, after a bench run). **Expect:** without it the fit is
   `over 1 links`; with it `over 3 links` (the tag's two ranges join the fit). It did
   nothing before 2026-11-26 (Part A bug 1).
9. `status` after each: the bench and field lines match what was stored.

### A5. devices (no hub needed)

1. `istcal --out cal_sim devices`. **Expect:** every board ever scanned, status, power
   status (hub and anchors *External*, tags *battery*).
2. `devices --name anchor1=stage-left`, then `track --anchor stage-left=3.0` and
   `bench --pos stage-left=1,0.5`. **Expect:** the name is accepted everywhere except
   inside `--dist A-B=M`.
3. `devices --name anchor1=` removes the name.
4. `devices --gating tag1=on`, then `devices --gating all=off`. **Expect:** saved in
   `devices.json`.
5. `devices --forget <hwid>`. **Expect:** gone from the list; back after the next scan.

### A6. Scenes offline (no hub needed)

Use a fresh `--out cal_scenes` so you start from an empty `scenes.json`.

1. `scenes`. **Expect:** empty list, no error (a missing file is an empty store).
2. `scenes --new act1-sc2 --select act1-sc2`. **Expect:** scene listed and selected.
3. `scenes --capture tag1=2.10,-1.35`. **Expect:** mark at (2.10, -1.35); no `frame` key
   written to `scenes.json` (a hand-typed mark does not stamp the file).
4. `scenes --capture tag1` (no coordinates). **Expect:** refused: `--capture` needs
   `TAG=X,Y`.
5. `scenes --tolerance tag1=0.10`, then `scenes --tolerance tag1=0.001`. **Expect:**
   0.10, then raised to 0.01.
6. `scenes --clear tag1`, `scenes --rename act1-sc2=act1-scene2`,
   `scenes --new a --new b --delete a` (options repeat).
7. `scenes --select ""`. **Expect:** no scene selected.
8. `scenes --select nosuch`. **Expect:** `no scene named 'nosuch'`.
9. **Hand edits:** open `cal_scenes\scenes.json` and
   - add a target with only `"name": "stage-left"` (a named device). **Expect:** resolved
     through `devices.json`.
   - add a target named `nobody`. **Expect:** `no device is named 'nobody'; that target
     is kept but ignored`, and it is still in the file after the next save.
   - give a target a `hwid` and a `name` that disagree. **Expect:** the hwid wins.
   - add `"z": 1.0`. **Expect:** accepted, ignored.
   - set `direction_labels` to three names. **Expect:** the file is refused as
     unreadable and left untouched; nothing is saved to it until fixed.
   - break the JSON (delete a brace). **Expect:** `the scenes file ... could not be read,
     so it is left alone`; `scenes --new x` does not overwrite it.
10. **Atomic write:** while saving, `scenes.json.tmp` is written and renamed; after any
    command no `.tmp` is left behind.
11. **Frame warning offline:** with a `frame.layout_time` that differs from `layout.json`,
    `scenes --select act1-sc2` warns; with a matching one it still says the calibration
    id was not checked.

### A7. Scenes, record and guidance on the simulator

1. `--sim 2,1 field`, then `scenes --new s1 --select s1`.
2. In the window (`istgui --sim 2,1`), RECORD, then **Capture** on the tag's row while
   tracking (the command line cannot simulate the button). **Expect:**
   `tag1: mark recorded in scene 's1' at x ... y ... m`; `scenes.json` gets a `frame`
   stamp from this first button capture.
3. `track --scene s1` (track mode). **Expect:** `raw.log` shows `guide <addr> <byte>` lines;
   in the window, **Capture** in TRACK mode is refused.
4. `track --no-guide`. **Expect:** no `guide` lines.
5. `--sim 1,1` console: `field`, a hand mark, `track --scene s1`. **Expect:** `one
   dimension cannot see y ...`, and every `guide` byte is `ff`.
6. Console: `record on`. **Expect:** `record mode from the next track on ...`.
7. Run `field` again (new layout time), then `track --scene s1`. **Expect:** one frame
   warning at the start of the run (not per cycle), and guidance carries on.

### A8. istgui on the simulator

1. `host\build\istgui.exe --sim 2,1 --demo`. **Expect:** connects, runs a field
   calibration, then tracks; the tag moves on the isometric map with a trail.
2. `istgui.exe --sim 2,1 --screenshot cal_sim\shot.bmp --after 6`. **Expect:** a `.bmp`
   and the program quits.
3. Top bar: switch link between Bluetooth, USB and Simulator; Connect / Disconnect; the
   green dot; the hub mode text; **Stop**.
4. Left panel, one by one: **Scan**, **Status**, **Idle**, **Low power** On/Off per type,
   re-sync time, **Read from hub**, **Track** with every option (`--cal`, time 0 until
   Stop, tag height, filter, `--push`, tape-measured positions), bench (position table,
   *dry run*, *Clear stored delays*), field (flat/3D, x anchor, y anchor, +y/-y, heights,
   dry run), **Range check**, the free options field, **Send heartbeat to nRF Cloud**,
   *Output*. **Expect:** each prints its command line in the console.
5. Map: drag to pan, wheel zooms around the pointer, **Turn left/right** (stays
   isometric), **Fit**, *ranges* (circles), *uncorrected* (with `--cal both`), *Clear
   trails*, hover a board (details), click a board (selected in Devices).
6. Console: type `track --cal both --seconds 10`, Up/Down history, *Show every hub line
   (verbose)*, **Copy** (paste into Notepad).
7. Devices: status colours (online green, identified yellow, offline grey), *tags too*,
   select a board for its details, **Save name**, forget, **Motion gating** checkbox.
8. Tags table: position, fix method, age, motion column.
9. Scenes panel: TRACK / RECORD switch (red *RECORD ARMED* strip), New, Rename, Delete,
   per-tag row with mark, offset/push hint, tick (hollow while placing, dash without a
   mark), **Capture**, **Clear**, the four **Direction labels** (edit one and check the
   push hint wording changes). Switch RECORD while a `track` runs: **Expect:** it takes
   effect live. Capture in record mode: banner, chime, magenta pin (pin about 6 s,
   banner about 4 s). Capture in track mode or with no scene: red banner with the reason.
   Map: tolerance boxes with a line from each tag to its box.
10. **Firmware update ...** with Simulator as the hub link (`istgui --sim 1,1 --ota`):
    three simulated boards on 1.3.0, a simulated nRF Cloud offering 1.4.0. Run **Check
    nRF Cloud** and **Start update** in each mode (Test and Confirm, Confirm only, Test
    only + **Confirm running image**), **Cancel** during the upload, and load a real
    `.signed.bin` and a `dfu_application.zip` with **Browse ...**. **Expect:** the steps
    light up in order; an older or identical image gives a warning.

### A9. heartbeat and OTA in the terminal (simulator)

1. `--sim 1,1 heartbeat`. **Expect:** captured, chunks collected, nothing sent; chunk
   files and `mds.json` in `cal_sim\<run>\chunks\`.
2. `--sim 1 ota`, `ota --device ist-hub`, `ota --device ist-hub --cloud --check`,
   `ota --device ist-hub --cloud`, `--mode test`, `--mode confirm`. (`--confirm` after a
   test in a separate command finds a fresh simulated board; that path is covered by the
   unit tests.)

---

## Part B: firmware, one board at a time (serial console)

Connect each board by USB and open its J-Link CDC COM port at 115200 8N1. Close the
terminal before `istcal` uses the same port.

### B1. Every role

1. Reset the board. **Expect:** `*** ist <role> v1.6.x ***`, then
   `@I addr hwid otp delay reply_uus cal_id role proto` with proto `4` on 1.6 (`3` on
   1.5). Images built from the 2026-11-26 tree on no longer print the nRF Connect SDK's
   `*** Booting My Application ... ***` and `*** Using ... ***` lines before it (MCUboot
   still prints its own).
2. `uwb id` (hub: `uwb id`) prints the `@I` line again.
3. `fleet_info`. **Expect:** `software: ist-hub 1.6.2` / `ist-anchor 1.6.1` /
   `ist-tag 1.6.3`.
4. `cal show`. Then on a **spare** board only: `cal set 16450 20261125`, reset, `cal show`
   (kept across reset), `cal clear`. On a board that carries a real calibration, only run
   `cal show`.
5. Bluetooth name: with a phone or `istcal ota`, the board advertises as `ist-hub`,
   `ist-anchor` or `ist-tag`.
6. If the board prints `DW1000 was asleep at boot` after a reset of the nRF52 alone, it
   must still come up normally (the wake-through-chip-select path).

### B2. Anchor and tag: low power

1. `uwb lp`. **Expect:** `@L lp <sleeps> <wake_fail> <wake_us_last> <wake_us_max>
   <asleep_ms> <uptime_ms>`; on an anchor also `@L async ...`.
2. `uwb sleeptest`. **Expect:** `@L start`, then `@L done ...` after 20 cycles of 90 ms,
   with `wake_fail` 0.
3. `uwb sleeptest 50 200`. Same, 50 cycles of 200 ms.

### B3. Tag: motion

1. Boot line: `@X ok` (sensor present) or `@X missing`.
2. Pick the tag up and move it. **Expect:** `@X 1`, and `@X 0` about 2 s after it stops.
3. `motion`. **Expect:** `@X state <moving> <gating> <triggers> <int1_isrs>`, gating `0`
   (off at every boot).
4. Keep the board still and run `motion selftest`. **Expect:** `@X selftest 200`,
   `@X 1`, `@X selftest end`, then `@X 0`. Repeat with `motion selftest 1000`.
5. Optional, with the Saleae on J7: pin 4 (P0.27) pulses per interrupt, pin 7 (P0.23)
   follows `moving`, pin 8 (P0.13) is high while the DW1000 is awake.

### B4. Tag: LEDs by hand (bench checklist items 1 to 10)

Dark room. Send each byte with `uwb guide <byte>`; each answers `@L guide <n>`.

1. Boot: every LED dark.
2. `0x01`, `0x04`, `0x10`, `0x40` in turn. Write down which of D9 to D12 lights, its
   colour and its place in the column:

   | Byte | Expected alias / colour | Physical LED | Colour seen | Position in column |
   | --- | --- | --- | --- | --- |
   | 0x01 | led0 red (P0.14) | | | |
   | 0x04 | led1 green (P0.30) | | | |
   | 0x10 | led2 red (P0.22) | | | |
   | 0x40 | led3 blue (P0.31) | | | |

3. Decide which end of the column carries the index mark (upstage end), and record it.
   Do not print the legend before this.
4. `0x01`, `0x02`, `0x03`: slow 2 s, medium 600 ms, fast 300 ms, 50% duty. Time 10
   periods with the stopwatch. Are the three told apart at arm's length?
5. `0x30` (led2 fast). `0x0f` (both of the first pair: legal by hand, never sent by the
   host). `0xc0`, `0x0c`.
6. `0xff`: all four together, a 100 ms pip once a second, in step.
7. Cover three LEDs: compare `0x02` (even blink) with `0xff` (short pip, mostly dark).
   They must be told apart.
8. `0x00`: every LED fully off.
9. `0xfe`: one green flash of about 100 ms. `0xfe` again: no flash. `0x01`, then `0xfe`:
   one flash, then the slow red pattern resumes. `0xfe`, `0x00`, `0xfe`: flashes again.
10. A hand-sent byte stays lit with no host (no dark timeout); `uwb guide 0` clears it.
11. `uwb guide 255` and `uwb guide 0x03`: both accepted.

### B5. Tag: button outside tracking

1. Press `sw0` while idle. **Expect:** nothing on the tag's LEDs (the flash comes only
   from the host). The press is lost by design (checked in E3).

---

## Part C: the hub's raw commands (serial terminal on the hub)

Hub + 1 anchor + 1 tag powered, along a tape, clear line of sight. `istcal` **not**
running (it would hold the port). Prefix each command with `uwb `.

1. `id`: `@I ...` with role `hub`.
2. `mode`: `@M idle <dim> <anchors> <tags>`.
3. **Refusal before scan:** after a reset, `pair <hub> <anchor> 5`. **Expect:**
   `@E <addr> not identified: scan first`.
4. `scan` then `scan 5`. **Expect:** `@N ...` per board (version and proto fields),
   `@S round count`, `@D scan <boards>`.
5. `pair <hub> <anchor> 20`: `@R` lines, `@D pair <ok> 20`.
6. `ring 10 <hub>,<anchor>,<tag>`: `@R`/`@F`, `@D ring <ok> <total>`.
7. `timing`: `@G resp slot final period_ms raw`. `timing 2500 1500 1500`, then
   `timing 1500 1000 1000 200`, then back to the defaults you read first.
8. `raw 1`, then `pair ... 3`: `@R` lines carry the four DS-TWR intervals. `raw 0`.
9. `mode track 50`: `@M track ...`, `@A <period_ms> <anchors>`, `@R`, `@K <cycle> <tag>
   <ok> <n>` per cycle, `@T 50`, `@M` at the end. Also `@Y <addr> sleep 1` for the tag and
   `@Y <addr> sync 1` for the anchor (low power on by default).
10. `track 20 <tag> <anchor>`: the explicit form.
11. `mode track` (no count), then `stop`. Then `mode track`, then `mode idle`.
12. `mode bench 10`: `@D ring ...`. `mode field 10`: `@D field <ok> <total>`.
13. **Too few boards:** with only the hub identified, `mode track`. **Expect:**
    `too few identified boards`.
14. `setcal <anchor> 0`: `@C <addr> <result> <delay_in_use>` (only on a board whose delay
    you will set again, or with the value it already had).
15. `setpos <anchor> 1000 0 0 1`: `@P <addr> <result>`. `setpos <anchor> 0 0 0 4` clears.
    Do not overwrite a real field calibration unless you will rerun `field`.
16. `lp`: `@Y lp <anchors> <sync_ms> <tags>`. `lp anchors off`, `lp tags off`,
    `lp anchors on 2000`, `lp on`, `lp off`. `lp anchors on 100` and `lp foo`:
    `@E usage: lp ...`. During `mode track`, `lp tags off`: the tag reports `@Y <addr>
    sleep 0` at its next poll.
17. `motion <tag> on`: `@X <addr> gating 1`. `motion all off`. On a tag without an
    accelerometer: `@X <addr> missing`. On an absent tag: `@E motion <addr>: no answer`.
18. `scan`, `mode bench`, `mode field`, `mode idle`: each broadcasts gating off (check
    with `motion` on the tag's own console if it is also on USB).
19. `heartbeat`: `@H 1` (`@H 0` on a build without the fleet layer). Also during
    `mode track`: tracking keeps going.
20. **`guide` (checklist item 17):** `guide 1 -1`, `guide 1 +f`, `guide 1 zz`,
    `guide <tag> 100`, `guide <hub> 03`, `guide <anchor> 03`: each `@E guide: bad
    arguments`. `guide 1234 03` with an unscanned address: `@E 1234 not identified: scan
    first`. `guide <tag> 03` outside tracking: no answer (dropped).
21. **Guidance through the hub, no host:** `mode track`, then `guide <tag> 03` about once a
    second. **Expect:** led0 fast. Stop typing: the hub drops the byte after 2 s and the
    tag goes dark 2.5 s after its last byte. `stop`: the tag goes dark.
22. **Checklist item 14 (guidance on a 1 s poll):** `scan`, `motion <tag> on` (wait for
    `gating 1`), `mode track`, keep the tag still for more than 2 s so it polls once a
    second, then `guide <tag> 03` every 1 to 1.5 s. **Expect:** no drop-out between polls.
    Repeat with `lp tags off` before `mode track`. `mode idle` ends it and turns gating off.
23. **Checklist item 15:** keep item 22 going for 5 minutes. **Expect:** no momentary dark
    glitch.
24. **Mark over the air:** during `mode track`, press the tag button. **Expect:** one
    `@X <addr> mark 1`.
25. **Bluetooth link to the hub:** connect with the nRF Connect app's UART view (Nordic
    UART service), send `mode` (no `uwb ` prefix). **Expect:** `@M ...`. Disconnect during
    `mode track`: the hub stops the mode. Disconnect the phone before Part D.

---

## Part D: istcal against the boards

Start with 1 hub + 1 anchor + 1 tag (1D), then add anchors for 2D and 3D. Use the default
`cal_out\` only if you intend to replace the stored calibration; otherwise use `--out`.

### D1. Connecting

1. **USB, auto-detect:** `host\build\istcal.exe status`. **Expect:** the hub found on a
   J-Link port. (USB has not yet been run against a real hub: record this one carefully.)
2. **USB, explicit:** `istcal --port COMn status`.
3. **Bluetooth:** disconnect the phone, `istcal --ble status`. **Expect:**
   `connected to <address> (MTU 247)`. (Not yet run against a real hub.)
4. `--ble <name>` and `--ble AA:BB:CC:DD:EE:FF`.
5. With the phone connected to the hub: `--ble status`. **Expect:**
   `could not connect to 'ist-hub' over Bluetooth: not found`.
6. With another serial terminal open on the hub port: `istcal status`. **Expect:**
   `no hub found on any serial port`.
7. `-v status`: every line to and from the hub shown.

### D2. Scan and devices

1. `istcal --ble scan`. **Expect:** the roster table (name, addr, role, hardware id,
   delay, factory, bench cal, field position) and the dimension line.
2. Switch a board off, `scan`. **Expect:** missing from the roster; `devices` shows it
   offline. `scan --rounds 5` with a weak board.
3. `devices`: status and power status (*External - on (heard 2 s ago)*, *External - on at
   the last scan*, *External - off or out of range*; tags battery).
4. Name each board (`devices --name anchor1=stage-left` and so on). Use the names in
   later steps.
5. `log --cmd "mode"`: the raw `@M` line.

### D3. Track before calibration

1. `istcal --ble track --seconds 20`. **Expect:** ranges only
   (`tag  hub 1.234 m  anchor 2.345 m`), tag polling at 100 ms.
2. Tape-measure the anchor and run `track --anchor anchor=2.0 --seconds 20`. **Expect:**
   x within a few cm of the tape (before bench calibration, possibly off by a constant).
3. `ring`: mean, spread and receive minus first-path power per pair. Block one pair with
   your body: the rx-fp gap grows.

### D4. Bench calibration

1. Lay the zig-zag (hub at 0, boards about 1 m apart, every other one 0.5 m left, all
   the same way up, 1 m above the floor if possible).
2. Dry run first: `bench --pos hub=0 --pos anchor1=1,0.5 --pos anchor2=2 --pos anchor3=3,0.5
   --pos tag=4 --rounds 250 --dry-run`. **Expect:** the pair table, `after` within about
   2 cm of `tape`, nothing stored.
3. Deliberately misread one mark by 20 cm and rerun the dry run. **Expect:** that pair
   stands out (with 4+ boards).
4. Real run without `--dry-run`. **Expect:** `@C` lines, each board's new delay;
   `status` shows them calibrated; `scan` shows the bench cal column.
5. `track --cal both`: the difference line is non-zero.
6. Optional: `bench --clear`, `status` shows uncalibrated, then rerun step 4.

### D5. Field calibration

1. **1D:** hub and one anchor 3 to 15 m apart. `field --rounds 100`. **Expect:** the pair
   table, `@P` lines, `layout.json`. With a tag on the line: `field --tags-on-line`. Stand
   the tag on a taped mark: "stood at" matches the mark.
2. **2D:** hub + 3 anchors at one height, rough rectangle, hub at a corner.
   `field --x-anchor anchor1 --y-anchor anchor2` (add `--side -1` if anchor2 is to your
   right facing anchor1). **Expect:** layout matches the tape within a few cm; no
   warnings. The spare range (6 ranges, 5 unknowns) appears as the fit error.
3. Mirror check: run with the wrong `--side`. **Expect:** the layout is mirrored; rerun
   with the right one.
4. Put the y anchor within 20 cm of the hub-x line and run `--dry-run`. **Expect:**
   `... is only N cm from the line through hub and ...`.
5. Block one fixed pair. **Expect:** that pair flagged `check` / `multipath?` and left out
   while a spare remains.
6. `field --dist hub-anchor1=4.000`, `--fixed-only`, `--dry-run`.
7. **3D:** raise anchor3 by at least 1 m. `field --layout 3d --z hub=... --z anchor1=...`.
   **Expect:** anchor3 above the plane. Run `--layout 3d` with all boards flat:
   **Expect:** `the fixed boards are nearly in one plane`.
8. After a new bench run: `track` warns `the antenna delays changed since the field
   calibration`; rerun `field`.

### D6. Tracking

1. `track --seconds 30` with the tag on taped marks (still, then walked slowly).
   **Expect:** positions within a few cm of the marks; `track.csv` and `track_ranges.csv`.
2. `track --cal both`, `--cal off`.
3. `--no-ekf` vs default: with the filter on, blocking one anchor with your body does not
   pull the position (the range is rejected); with `--no-ekf` it jumps.
4. 1D: stand the tag 1 m beside the line. **Expect:** x still right; warning `fits ... off
   the line` only for a large offset.
5. 3D: `--dim 3` with three or more anchors; check z against the tape.
6. `--dim 2` on a 3D layout with `--z` heights.
7. Two tags: both tracked; `--tags tag1` tracks only one. With many tags the period
   stretches (`@A`).
8. `--push`: the tag receives its position (check the tag's heartbeat later in nRF Cloud
   for its stored position).
9. `--every 0`, `--tag-z 1.2`.
10. Ctrl+C stops; the hub returns to idle. Disconnect Bluetooth mid-run (turn off the PC's
    Bluetooth): `the Bluetooth link to the hub was lost` and the hub stops.
11. Watch for `@W dropped` lines with several tags over Bluetooth; if seen, lengthen the
    period with `timing 1500 1000 1000 200` in the console.

### D7. Low power

1. `lowpower`: the hub's setting (both on after a reset).
2. `lowpower --anchors off`, then `track --seconds 15`. **Expect:** anchors *receiving all
   the time*.
3. `lowpower --anchors on --sync-ms 2000 --tags on`, `track --seconds 30`. **Expect:**
   anchors *receiving only in the hub's windows*, `@Y <addr> stat ...` every 2 s, tags
   *radio asleep between polls*.
4. `lowpower --tags off`: tags *radio idle*.
5. `--sync-ms 100` and `--sync-ms 700000`: refused (500 to 600000).
6. `track --anchor-lp off --tag-lp on --anchor-sync-ms 3000`: set for the run.
7. Reset the hub: both back on.
8. An anchor on firmware without `CONFIG_TWR_LP_ANCHOR_SYNC` or older: *receiving all the
   time*, tracking still works.
9. On an anchor's console during tracking: `@L sync 1 <hub> <epoch>`; after tracking stops,
   `@L sync 0 ...`; `uwb lp` shows `@L async` counters rising.

### D8. Motion gating

1. `devices --gating tag1=on`, `track --seconds 60`. Keep the tag still. **Expect:** after
   about 2 s, polls once a second (`@K` per second for that tag), `@X <addr> gating 1`,
   Tags motion column still; positions not shown as stale (1.5 s threshold).
2. Move the tag: back to 10 Hz within one period, `@X <addr> moving 1`.
3. `devices --gating tag1=off` between runs. **Expect:** the next `track` sends
   `motion <addr> off`. (Changing it mid-run is done with the window's checkbox, F4.)
4. Reset the tag during `track` with gating on: when it comes back, `track` resends
   `motion <addr> on`.
5. After `track` ends: the tag's `motion` shows gating 0.
6. A tag without an accelerometer (or built with `CONFIG_TWR_MOTION=n`): left alone, with a
   warning.

### D9. Heartbeat

1. `istcal --ble heartbeat`. **Expect:** `the hub captured a Memfault heartbeat`,
   chunks collected, `uploaded ... (HTTP 202)`. Within a few minutes, nRF Cloud shows it
   under the hub's hardware ID. (Not yet run against a real hub or Memfault.)
2. `--ble heartbeat --dry-run`: collected, not uploaded; files in `chunks\`.
3. During `track` in the console: `heartbeat`; tracking continues.
4. Over USB: `istcal heartbeat`. **Expect:** captured only; collected later by
   `--ble heartbeat` or the phone.
5. No internet: `uploading chunk ... failed`, chunks kept.

### D10. Firmware update (OTA) from the PC

Only with an image you are prepared to put on that board; the guide does not decide that.
Prefer a spare board.

1. `istcal ota`: lists boards in range, strongest first.
2. `ota --device ist-anchor`: slots, versions, hashes, states, software type, hardware
   version, serial.
3. `ota --device ist-anchor --file dwm1001_twr\dist\ist-anchor-v1.6.1.signed.bin`
   (default test-confirm). **Expect:** upload 30 to 90 s, LEDs dark during the swap,
   board back on the new version and confirmed.
4. `--mode test`, then reset the board: back to the old image. Again `--mode test`, then
   `ota --device ist-tag --confirm`: kept.
5. A board with an unconfirmed test image: refused until confirmed or reset.
6. `ota --device ist-hub --cloud --check`, then `--cloud`.
7. Ctrl+C during upload: cancelled, board unchanged.
8. An image signed with another key: `the board still runs ...: MCUboot did not keep the
   new image`.

---

## Part E: scenes, guidance and the mark button on hardware (1.6)

Hub and tag on 1.6, at least hub + 2 anchors (guidance is 2D), bench and field done. Put
the x anchor on the stage's upstage axis. Tape a mark on the floor.

### E1. Recording marks

1. `istcal scenes --new test1 --select test1`.
2. `istcal --ble track --record --scene test1`. Stand the tag on the taped mark and press
   its button once.
   **Expect (checklist 18):** exactly one `@X <addr> mark 1` in `raw.log`, one console
   line `tag1: mark recorded in scene 'test1' at x ... y ... m`, one green flash on the
   tag. `scenes.json` has the mark (hwid and name) and a `frame` stamp.
3. Press again on a different spot. **Expect:** the line says it replaced the mark.
4. **Checklist 19:** hold 5 s, then 10 s; a rapid bouncing press. One report each; the tag
   keeps polling normally.
5. **Checklist 20:** two presses more than 10 s apart: two reports.
6. Block every anchor's path to the tag with your body or a metal sheet and press.
   **Expect:** refused, `rests on no accepted range` or `its position is stale`, no flash.
7. `scenes --select ""`, then press during `track --record`. **Expect:** `no scene is
   selected`.

### E2. Track mode lockout

1. **Checklist 23:** `track --scene test1` (no `--record`), press. **Expect:** `tag1:
   button pressed in track mode: ignored, nothing recorded`, no flash, `scenes.json`
   unchanged.

### E3. Button latch

1. **Checklist 21:** with no `track` running, press, wait 15 s, start `track --record`.
   **Expect:** nothing reported. Press while idle and start `track` within 10 s:
   nothing (latch cleared at session start).
2. **Checklist 22:** during tracking, take the tag out of range (or switch off the hub),
   press, wait more than 10 s, bring it back. **Expect:** no report.
3. A still, gated tag: press and note whether it is delivered at its next 1 s poll (it may
   expire; the button does not wake a gated tag).

### E4. Guidance

1. Move the tag about 1.5 m from its mark on +x. `track --scene test1`.
   **Expect (checklist 11):** led0 (push downstage, -x) slow.
2. Walk it toward the mark along x. **Expect:** medium inside 1 m, fast inside 25 cm, then
   the pair goes dark inside 5 cm, each change within one poll.
3. Move it on y only: led2 or led3 lights the right way (lit LED = the way to push).
4. Stand it on the mark. **Expect:** both pairs dark, and they stay dark (no chatter at
   the boundary for at least 2 minutes). The tick in the window agrees.
5. **Hysteresis:** creep off the mark along one axis. **Expect:** the LED lights again only
   past about 7.5 cm, not at 5 cm.
6. **Box, not circle:** put the tag about 4.5 cm off on both x and y (6.4 cm diagonal).
   **Expect:** dark.
7. `scenes --tolerance tag1=0.15`, rerun: dark over a wider box. Record whether 5 cm is
   usable against the range jitter seen.
8. **0xFF:** while guiding, block all anchors from the tag. **Expect:** all four pip once a
   second; back to a real pattern when the path clears.
9. **Gating with guidance:** with `devices --gating tag1=on`, start off the mark.
   **Expect:** the host turns gating off (10 Hz). Once on the mark, gating follows
   `devices.json`; knock it off the mark: it wakes and guidance resumes.
10. **Snap-off:** a running `track` owns the terminal, so test this in the window (F7):
    **Clear** the tag's mark, or deselect the scene, while its LEDs are lit. **Expect:**
    LEDs off at once (0x00 sent twice), not after 2.5 s.
11. `track --no-guide`: no LEDs.
12. **Checklist 12 (dark timeout):** with a steady pattern lit, kill `istcal` (Task Manager)
    or turn off the PC's Bluetooth. Start the stopwatch then. **Expect:** dark between
    2.5 s and about 4.5 s, and stays dark. Repeat while the 0xFF pip shows. Switch the hub
    off mid-run: dark within 3 s.
13. **Checklist 13:** `stop`, then a new `track` without `--scene` and with no scene
    selected. **Expect:** no LED output.
14. **Checklist 16:** if you have up to eight tags, a long `track --scene` with a mark for
    each. **Expect:** no LED flicker; no stack or heap messages on the hub console.
15. **Frame stamp:** rerun `field`, then `track --scene test1`. **Expect:** one warning at
    the start, guidance carries on. Restand a piece on a mark to check it.
16. A tag in a 1D run (hub + 1 anchor): no y to guide, capture refused
    (`this run is one-dimensional`).
17. **Old firmware:** a 1.5 tag with a 1.6 hub (if available) keeps tracking, no LEDs.

---

## Part F: istgui against the boards

1. `host\build\istgui.exe --ble`. Then also with **USB** and an empty port (search),
   **Refresh ports**.
2. Walk *Using the window, step by step* (`host/README.md`) in order: Connect, **Scan**
   (count line, Devices filled, *tags too*), name a board (**Save name**), bench
   calibration from the panel (with *dry run* first), field calibration (flat, x anchor,
   y anchor, +y/-y), **Track** (*on/off/both*, 0 = until Stop, tag height), **Stop**,
   *Hub ▸ Idle*.
3. **Low power** panel: the lit button follows the hub; Anchors Off/On with a re-sync time
   during `track` (takes effect at the next re-sync), **Read from hub**. Device details of
   a synced anchor show window and poll counts and drift.
4. **Motion gating** checkbox in a tag's device details mid-run: the hub's `motion` is sent
   right away; the motion column and the text under the checkbox follow.
5. **Devices** status colours with a board switched off (grey) and one quiet since the
   scan (yellow); forget a board.
6. **Map** on real data: trails, *ranges*, *uncorrected*, hover and click.
7. **Scenes**: switch to RECORD during a running track, press the tag button: banner,
   chime, magenta pin where the mark landed, tag flashes. Switch to TRACK, press: refused
   banner. **Capture** on a row does the same as the button. **Clear** on a row: the tag's
   LEDs snap off. Deselect the scene: all snap off. A mark whose tag is off shows *not
   here*. Edit a direction label. Rename the scene during a track (note what happens; the
   design leaves this open). After a `field` from the console, the red frame warning
   appears after the next layout read.
8. *Hub ▸ Send heartbeat to nRF Cloud*: each step in the console, chunk folder named.
9. **Range check** (`ring`) and **Output**.
10. **Firmware update ...** on a real board, and on the hub the window is connected to (the
    hub link closes for the update and reopens; a running command stops).
11. Console: raw `timing`, `lp`, `mode` lines; verbose; **Copy**.
12. Start `istgui.exe` by double-clicking: `cal_out\` is created under `host\build\`.

---

## Part G: power (PPK2)

Procedure and rig: [`docs/hil/closed-loop-hil-plan.md`](../hil/closed-loop-hil-plan.md).

1. Tag on `CONFIG_TWR_LOW_POWER=n` (baseline) vs the default, tracking at 10 Hz: average
   current.
2. Tag with `lowpower --tags off` vs on.
3. Gated, still tag (1 s polls) vs moving.
4. Anchor receiving all the time vs synced to the hub's windows (`--sync-ms 5000`, 2000).
5. **Checklist 24:** tag guiding, worst case (both pairs lit at the fast rate: off the mark
   on both axes inside 25 cm, or `uwb guide 0x33` by hand = led0 and led2 fast) vs the
   same tag on its mark with the LEDs dark. The 50 ms LED timer keeps the CPU awake while
   anything is lit, so this includes that cost.
6. Bluetooth slow advertising (`CONFIG_FLEET_BT_SLOW_ADV`): advertising interval about 1 s.

---

## Part H: errors and recovery (spot checks)

| Do | Expect |
| --- | --- |
| `track` with only the hub on | `too few identified boards` |
| A hub command to an unscanned board | `@E <addr> not identified: scan first` |
| Hub on firmware 1.3 | `the hub firmware has no mode command` / no heartbeat command |
| Hub on 1.4 | `the hub firmware has no low power settings (lp)`; no switches, a warning |
| Phone connected to the hub | `--ble` not found; OTA list does not show it |
| Many `@F ... 2` | Raise timing (`timing 2500 1500 1500`) |
| `@F ... 4` for one board | Move the hub or the board |
| Corrupt `scenes.json` | Left alone, nothing saved until fixed |
| `--capture` with no coordinates | Refused |
| Build with `-DIST_GUI=OFF` | `istcal` only |
| Wrong role argument at build | `dwm1001_twr role:` line missing or wrong |

---

## Coverage map

| Feature | Steps |
| --- | --- |
| Roster, identification, refusal of unknown boards | A2, C3-C4, D2 |
| Raw hub commands (`id mode scan pair ring track setcal setpos timing raw heartbeat motion lp guide stop`) | C1-C24 |
| Calibration store (`cal show/set/clear`, `setcal`, `setpos`) | B1, C14-C15 |
| Bench calibration | A4, D4 |
| Field calibration 1D/2D/3D, mirroring, warnings | A4, D5 |
| Tracking, `--cal`, filter, push, multi-tag, dim | A3, D6 |
| Low power (DW sleep, anchor sync, sleeptest) | B2, C16, D7, G |
| Motion detection and gating | B3, C17-C18, D8, E4.9 |
| Heartbeat / Memfault | A9, C19, D9, F8 |
| OTA | A8.10, A9, D10, F10 |
| Devices, names, power status | A5, D2, F5 |
| Scenes store and hand edits | A6 |
| Record / track mode, capture, refusals | A7, E1-E2, F7 |
| Mark button and its latch | B5, C24, E1, E3 |
| LED patterns, 0xFF, 0xFE, dark rules | B4, C21-C23, E4 |
| Frame stamp warning | A6.11, A7.7, E4.15, F7 |
| Window (every panel) | A8, F |
| Power cost | G |
