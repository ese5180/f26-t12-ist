# Part A results (host without hardware), 2026-11-25

Run from WSL against the Windows build (`host\build.cmd test`, then `host\build\istcal.exe`
and `istgui.exe` with `--sim`). Branch `PC-host-GUI-application`, working tree as of commit
d804dbd plus the user's uncommitted changes. Guide: `ist-test-guide.md`, Part A.

## Summary

| Section | Result |
| --- | --- |
| A1 build and unit tests | PASS: 196 passed, 0 failed (21 s). `istgui --help` not verifiable from WSL |
| A2 simulator 1D/2D/3D, commands, console, output files | PASS (after correcting the guide's `--pos` values, see *Guide errors*) |
| A3 track options | PASS |
| A4 bench and field options | PASS except **`field --tags-on-line` (bug 1)**; one warning missed on uncalibrated boards (finding 2) |
| A5 devices | PASS |
| A6 scenes offline | PASS |
| A7 scenes and guidance on the simulator | PASS for guidance, `--no-guide`, record on/off, frame warning, 1D. Button captures NOT RUN (the command line cannot simulate a press) |
| A8 istgui | PARTIAL: `--demo` and the OTA window checked by screenshot; the interactive steps need a person at the window |
| A9 heartbeat and OTA (simulated) | PASS |

## Bugs and findings

1. **Bug: `field --tags-on-line` does nothing.** `host/src/app.cpp:1074`:
   `use_tags = !flat && ... && (dim > 1 || args.tags_on_line)`. The layout is flat by
   default, and in 1D it is the only layout that fits, so the tags' ranges are never used.
   Evidence: `--sim 1,1` after bench, `field --dry-run` and `field --tags-on-line --dry-run`
   both report `fit rms 0.0 cm over 1 links (+0 spare)`. Expected: extra links from the tag.
2. **`--layout 3d` on flat boards can miss the "nearly in one plane" warning.** Flat
   `--sim 3,1` boards before bench calibration: anchor3 was fitted 0.59 m above the plane
   (true 0), and no warning was printed. After a bench calibration the same run gives
   `the fixed boards are nearly in one plane (spread 6 cm ...)`. So the warning works
   once the ranges are good, but uncalibrated ranges push the error into z and past the
   threshold.
3. **Minor: the unreadable `scenes.json` listing still suggests `scenes --new`.** With a
   damaged file, `scenes` prints `no scenes yet: istcal scenes --new NAME ...` next to the
   "unreadable" warning, and `--new` is then refused.
4. **Minor wording:** the 1D tracking note says the lost pattern is "all four LEDs lit"; the
   `0xff` pattern is a 100 ms pip once a second.
5. **Minor: the bench warning text says `(-1 spare equations ...)`** when fewer boards
   have `--pos` than there are boards; "spare" cannot be negative in plain English.
6. **Simulator, not product:** simulated boards report firmware `1.3.0` while answering
   `lp` and `guide`; the Tags table shows the orbiting simulated tag as `still`.
7. **Output ordering:** with output redirected, `warning:` lines (stderr) land in the
   middle of stdout lines, e.g. `warning:   pair  tape (m) ...`. Probably fine in a real
   terminal; noticeable in logs.

## Guide errors found (now corrected in `ist-test-guide.md`)

- A2 2D/3D used bench `--pos` values that are not where the simulator puts the boards
  (hub 0,0; anchor1 4,0; anchor2 4,3; anchor3 0,3; tag 1.2,1.0). The first 2D run
  therefore stored nonsense delays (offsets up to 174 cm), and istcal flagged it
  (`hub-tag not used: residual -142.5 cm`). With matching positions every `after` is
  within 0.4 cm of `tape`.
- A1 expected 189 tests; there are 196.
- A7 assumed the simulator could inject a button press from the command line; it cannot
  (`Sim::press_button` is only called from the tests).
- A9 `--mode test` then `--confirm` in two commands: each `--sim` process starts with
  fresh boards, so the second command finds 1.3.0 confirmed again.

## Details

### A1

- `host\build.cmd test`: **196 passed, 0 failed in 21.1 s** (44 s with the build).
- `istcal --help`: every command listed.
- `istgui --help`: no output when started from WSL (it attaches to the parent console,
  which a WSL pipe is not). Check from a PowerShell window.
- `-DIST_GUI=OFF`: not run (it would reconfigure `host\build\`).

### A2

| Step | Result |
| --- | --- |
| 1D `all` | PASS. Bench `after` within 0.2 cm of tape; field anchor 3.991 m; tag stood at x 1.200; tracking 1D, `cal both` differences 3–14 cm |
| 2D `all` (corrected positions) | PASS. Bench `after` within 0.2 cm; layout anchor1 (4.002, 0), anchor2 (3.988, 3.005); tag stood at (1.201, 0.992) |
| 3D `all` | PASS. 10 tape distances, `after` within 0.4 cm; anchor3 z 1.234 above the hub (true 1.2); tracking x, y, z |
| `--sim 4,1 scan` | PASS: 6 boards. Text reads "tracking in 2D ... flat, in 3D with anchors at different heights" (the README's "3D, with spare ranges" wording differs) |
| `track --dim 2` on a 3-anchor layout | PASS: 2D positions |
| `scan`, `status`, `ring`, `idle`, `lowpower`, `log --cmd mode` | PASS, each with its run folder |
| console (`scan`, `status`, `track`, `mode`, `verbose on/off`, `quit`) | PASS: raw `@M idle 2 2 1`; with verbose, `hub > mode` / `hub @M ...` |
| output files | PASS: `raw.log`, `roster.json`, `ranges.csv`, `calibration.json`, `layout.json`, `track.csv` (with `off_line_m` in 1D), `track_ranges.csv`; latest copies in the out folder |

### A3 (one console, `--sim 2,2`, after bench and field)

| Option | Result |
| --- | --- |
| `--cal on/off/both` | PASS. `off` also warns that marks cannot be recorded from uncorrected positions |
| `--every 0` | PASS: a line per 0.1 s |
| `--no-ekf` | PASS: every line `fix` |
| `--tags tag1` | PASS: only tag1 |
| `--push` | PASS: `setpos <tag> x y 0 0` in `raw.log` |
| `--tag-z 1.2` | PASS: runs; positions shift |
| `--anchor-lp off --tag-lp on --anchor-sync-ms 2000` | PASS: "anchor low power off; tag low power on"; kept for later runs (as documented) |
| no field, no `--anchor` | PASS: ranges only, with the "Run `field`" message |
| `--anchor anchor1=4.0 --anchor anchor2=4,3` | PASS: "fixed-board positions from --anchor" |

### A4

| Step | Result |
| --- | --- |
| `bench` without `--pos` | PASS: refused with the tape instructions |
| a board left out | PASS: "no tape-measured distance for anchor2: keeps its factory delay" and a warning |
| `--dist`, `--prior-sigma 0.02`, `--rounds 250`, `--dry-run` | PASS |
| full bench, `status` | PASS: 4 of 4 boards, cal_id 20261125 |
| `--self --dry-run` | PASS: solves, says 6 links for 9 unknowns, delays stay near factory |
| `field --x-anchor anchor2 --y-anchor anchor1 --side -1` | PASS: anchor1 at (3.205, -2.402), correct for the simulator's geometry |
| `--dist`, `--fixed-only`, `--rounds 100`, `--clear`, `bench --clear` | PASS |
| `--layout 3d --order ... --z ...` | PASS: anchor3 z 2.200 |
| `--up -1` | PASS: anchor3 below |
| `--layout 3d` on flat boards | PASS after bench (warning printed); see finding 2 for the uncalibrated case |
| `--data` once and twice | PASS: same solve as the live run |
| `--tags-on-line` | **FAIL**: bug 1 |

### A5

All PASS: list with power and gating; `--name` used in `track --anchor` and `bench --pos`;
`--dist hub-stage-left=4.0` refused as the README says; name removed with `anchor1=`;
`--gating tag=on`, `all=off`; `--forget`, and the board is back after the next scan.

### A6

All PASS: empty store; `--new`/`--select`; hand `--capture` writes no `frame`; `--capture`
without coordinates refused; tolerance 0.10 and 0.001 raised to 0.010; `--clear`,
`--rename`, repeated `--new`/`--delete`; `--select ""`; `--select nosuch` refused. Hand
edits: name-only target resolved; unknown name kept, warned, still in the file after a
save; `hwid` wins over a disagreeing `name`; `z` accepted. Three `direction_labels` and a
broken JSON file: reported unreadable, the file's hash unchanged after `--new`. No `.tmp`
left. Frame with no hub: differing layout time warns (and says the calibration id was not
checked); matching time says the id was not checked; no `frame`, nothing said.

### A7

| Step | Result |
| --- | --- |
| `track --scene s1` | PASS: 16 `guide` lines in 6 s; every byte has at most one LED per pair (e.g. `22`, `2c`, `83`, `c8`) |
| `--no-guide` | PASS: no `guide` lines, "guidance off (--no-guide)" |
| console `record on` / `off` | PASS: "record mode from the next `track` on ...", the next `track` starts in record mode, `off` returns to track mode |
| frame warning in `track` (stamped file, new layout) | PASS: one warning at the start, guidance continues |
| 1D with a mark | PASS: note printed; every byte `ff` |
| button capture, refused press, track-mode lockout | NOT RUN from the command line (no press injection); covered by unit tests `gui_capture_*` and the end-to-end tests, which passed |

### A8

- `istgui --sim 2,1 --demo --screenshot`: PASS. Field calibration then tracking; isometric
  map with hub, anchors, tag and its trail; Devices with power status; Tags table with a
  2D fix; console with the positions. Screenshot: `partA-screens/istgui-sim-demo.png`.
- `istgui --sim 1,1 --ota --screenshot`: PASS. Firmware update window, three simulated
  boards, File / nRF Cloud, the three modes. Screenshot:
  `partA-screens/istgui-sim-ota.png`.
- Not run (needs someone to click): top-bar link switching, every left-panel button, map
  pan/zoom/turn/fit/hover, console typing and Copy, device naming, Scenes panel (RECORD
  switch, Capture, banner, chime, pins, direction labels), OTA buttons. The window's
  controller is covered by the `controller_*` and `gui_*` unit tests, which passed.

### A9

All PASS: `heartbeat` (2 chunks, "nothing sent") and `--dry-run` (chunks and `mds.json`
kept); `ota` list; `--device` read; `--cloud --check`; `--cloud` test-and-confirm to
1.4.0; `--mode test` (runs unconfirmed); `--mode confirm`; the real
`ist-anchor-v1.6.1.signed.bin` loads, uploads and is kept (171,488 bytes signed, a size
the firmware README says was not yet collected); `ist-anchor-v1.2.0.signed.bin` on a
1.3.0 board warns `1.2.0 is older than the running 1.3.0 (a downgrade)` and continues.
