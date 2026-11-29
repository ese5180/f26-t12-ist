# ist guide: build, use and test

One guide for the ist stage tracker: flash the boards, run the PC program, test every
feature. Updated 2026-11-29 for **dwm1001_twr 1.7** (anchor `1.7.1`, hub `1.7.2`, tag
`1.7.3`, protocol 5) and the host program as of the same date.

Reference material (every command, protocol and file) stays next to the code:
[`dwm1001_twr/`](../../dwm1001_twr/README.md), [`host/`](../../host/README.md),
[`fleet/`](../../fleet/README.md), [`overAir/`](../../overAir/README.md). Saleae and PPK2
work is in its own file: [HIL plan](../hil/closed-loop-hil-plan.md).

## Contents

1. [Build and flash the firmware](#1-build-and-flash-the-firmware)
   1. [Set up the tools](#11-set-up-the-tools)
   2. [Flash overAir on every board (cable, once)](#12-flash-overair-on-every-board-cable-once)
   3. [Build the role images](#13-build-the-role-images)
   4. [Release and install through nRF Cloud](#14-release-and-install-through-nrf-cloud)
   5. [Check each board](#15-check-each-board)
   6. [Later releases, role changes and rollback](#16-later-releases-role-changes-and-rollback)
   7. [Command-line and cable-only builds](#17-command-line-and-cable-only-builds)
   8. [Fleet checkoff (Memfault)](#18-fleet-checkoff-memfault)
   9. [Manual OTA demo (overAir only)](#19-manual-ota-demo-overair-only)
   10. [Firmware troubleshooting](#110-firmware-troubleshooting)
2. [Use the host application](#2-use-the-host-application)
   1. [Build and start](#21-build-and-start)
   2. [The window at a glance](#22-the-window-at-a-glance)
   3. [Connect and scan](#23-connect-and-scan)
   4. [Devices: names and status](#24-devices-names-and-status)
   5. [Bench calibration (antenna delays)](#25-bench-calibration-antenna-delays)
   6. [Field calibration (anchor positions)](#26-field-calibration-anchor-positions)
   7. [Track](#27-track)
   8. [Low power and idle sleep](#28-low-power-and-idle-sleep)
   9. [Motion gating](#29-motion-gating)
   10. [Scenes: record marks, guide pieces](#210-scenes-record-marks-guide-pieces)
   11. [Mount a tag: the index mark](#211-mount-a-tag-the-index-mark)
   12. [Heartbeat to nRF Cloud](#212-heartbeat-to-nrf-cloud)
   13. [Firmware update from the PC](#213-firmware-update-from-the-pc)
   14. [Console, terminal and output files](#214-console-terminal-and-output-files)
   15. [Host troubleshooting](#215-host-troubleshooting)
3. [Test procedures](#3-test-procedures)
   0. [Before you start](#30-before-you-start)
   1. [Part A: host without hardware](#31-part-a-host-without-hardware)
   2. [Part B: one board at a time](#32-part-b-one-board-at-a-time)
   3. [Part C: the hub's raw commands](#33-part-c-the-hubs-raw-commands)
   4. [Part D: istcal against the boards](#34-part-d-istcal-against-the-boards)
   5. [Part E: scenes, guidance and the mark button](#35-part-e-scenes-guidance-and-the-mark-button)
   6. [Part F: istgui against the boards](#36-part-f-istgui-against-the-boards)
   7. [Part G: errors and recovery](#37-part-g-errors-and-recovery)
   8. [Coverage map](#38-coverage-map)

---

## 1. Build and flash the firmware

The cable is needed once per board, for MCUboot and the small **overAir** app. After that
the hub, anchor and tag images (**dwm1001_twr**) arrive over Bluetooth through nRF Cloud.
Everything is built with nRF Connect SDK **v3.4.0** for board target
`decawave_dwm1001_dev`.

| Step | Result |
| --- | --- |
| 1.1 Set up the tools | Ready to build |
| 1.2 Flash overAir on every board | Every board reports Software Type `ist` and accepts OTA |
| 1.3 Build the three role images (do not flash) | Signed images and symbol files in `dwm1001_twr\dist` |
| 1.4 Release them through nRF Cloud | Each board runs its cohort's role and reports `ist-hub`, `ist-anchor` or `ist-tag` |

### 1.1 Set up the tools

Once per PC:

1. Install [VS Code](https://code.visualstudio.com/) and the **nRF Connect for VS Code
   Extension Pack**.
2. In the **nRF Connect** sidebar: **Manage toolchains → Install Toolchain** v3.4.0, then
   **Manage SDKs → Install SDK** v3.4.0 (default `C:\ncs\v3.4.0`).
3. Install [SEGGER J-Link Software](https://www.segger.com/downloads/jlink/).
4. **File → Open Folder** on the repository root. `overAir` and `dwm1001_twr` appear under
   **APPLICATIONS**.
5. On your phone, install **nRF Connect Device Manager**.
6. Set the nRF Cloud project key: copy **Settings → General → Memfault Project Key** (32
   characters) from nRF Cloud into `CONFIG_MEMFAULT_NCS_PROJECT_KEY` in
   `fleet/fleet.conf`. Every image compiles it in. Never paste a password or API token
   there.

Keep the repository path short (for example `C:\Users\<you>\git\f26-t12-ist` or
`C:\git\ist`): Windows' 259-character path limit breaks the link step with
`fatal error: opening dependency file ... No such file or directory`.

### 1.2 Flash overAir on every board (cable, once)

Every board gets the **same** build: MCUboot plus overAir, Software Type `ist`. The role
comes later, from the board's nRF Cloud cohort.

1. **Pick roles.** Smallest set: one hub, one anchor, one tag. Exactly one hub. Label each
   board; until 1.4 every board advertises as `overAir` and blinks green.
2. **Build once.** **APPLICATIONS → overAir → + Add build configuration**: SDK/toolchain
   v3.4.0, board `decawave_dwm1001_dev`, `prj.conf`, **Use sysbuild**, no extra CMake
   arguments, build directory `build`. **Generate and Build**.
3. **Flash each board.** In **CONNECTED DEVICES**, find the board's J-Link. **Erase and
   Flash to Board** the first time (this also clears a stored calibration), **Flash** after
   that. Command line: `tools\ncs.cmd west flash -d overAir\build --dev-id <J-Link serial>`.
4. **Confirm.** Close every serial terminal, then run
   `powershell -ExecutionPolicy Bypass -File tools\make_nrfcloud_csv.ps1`.
   **Expect:** one line per port, e.g. `COM4: 1dd877a33515cdf3  ist 1.1.0  dwm1001c-rev1`
   (marked `<- no role`, expected now). Write each hardware ID (second field) next to the
   board's role. The script also writes `nrfcloud_devices.csv` for 1.4.

On a serial console (115200 8N1): `*** overAir firmware v1.1.0 (LED2) ... ***`, the green
LED blinks, and `fleet_info` shows `software: ist 1.1.0`. A Software Type other than `ist`
means the build had an `-DoverAir_FLEET_SOFTWARE_TYPE` argument: remove it, Pristine
Build, flash again.

### 1.3 Build the role images

**Versions.** All roles share `VERSION_MAJOR`/`VERSION_MINOR`; `PATCHLEVEL` names the role:

| Role | `PATCHLEVEL` | Version now | Software Type |
| --- | --- | --- | --- |
| anchor | 1 | 1.7.1 | `ist-anchor` |
| hub | 2 | 1.7.2 | `ist-hub` |
| tag | 3 | 1.7.3 | `ist-tag` |

For a new release raise `VERSION_MINOR` (never only the patch level): nRF Cloud offers no
downgrades and the version must beat what every board runs. Keep `VERSION_TWEAK = 0` and
`EXTRAVERSION` empty.

**Build one role at a time** (all three configurations read the same `VERSION` file):

1. **APPLICATIONS → dwm1001_twr → + Add build configuration**, one per role: v3.4.0,
   `decawave_dwm1001_dev`, `prj.conf`, **Use sysbuild**, extra CMake argument
   `-DCONFIG_TWR_ROLE_HUB=y` / `_ANCHOR=y` / `_TAG=y`, build directory `build_hub` /
   `build_anchor` / `build_tag`.
2. Set that role's `PATCHLEVEL`, then **Pristine Build**. Check the log for
   `dwm1001_twr role: <role>` and the `FLASH:` line (1.7: tag 182,432 B, hub 180,468 B with
   RAM at 96.6%, anchor 171,952 B of the 196,272 B slot).
3. Repeat for the next role. Do **not** rebuild a role after changing `PATCHLEVEL` for
   another. **Do not click Flash.** Never add `-DFLEET=OFF` here (the board would lose OTA).
4. Collect the labelled files without rebuilding (PowerShell, repository root):

   ```powershell
   $env:TWR_COLLECT_ONLY=1
   tools\build_twr.cmd
   ```

   **Expect** in `dwm1001_twr\dist`: `ist-anchor-v1.7.1`, `ist-hub-v1.7.2`,
   `ist-tag-v1.7.3`, each as `.signed.bin` (the OTA payload) and `.elf` (symbols). A file
   with the wrong patch level was built with another role's `PATCHLEVEL`: rebuild it.
   Without `TWR_COLLECT_ONLY`, `build_twr.cmd` rebuilds all three from one `VERSION`
   (same patch level for all). `tools\build_twr.cmd tag` builds one role.

Never upload `zephyr.bin`: it is unsigned. The build's `dfu_application.zip` is an
alternative payload if the `.signed.bin` is rejected.

### 1.4 Release and install through nRF Cloud

A board is offered a release only when its Software Type, Hardware Version
(`dwm1001c-rev1`, not the Zephyr board name) and a lower Software Version match, and the
release is activated for the board's **cohort**. On overAir every board says `ist`, so for
the first install the cohort is the only thing that keeps a hub image off a tag.

1. **Bring the boards in.** In Device Manager, connect to each board, open **Diagnostics**
   (type `fleet_heartbeat` on its console if nothing is queued). In nRF Cloud,
   **Fleet → Devices** shows it by hardware ID with `ist 1.1.0`. To add all at once:
   **Create Devices using CSV** with `nrfcloud_devices.csv`.
2. **Cohorts.** Create `hubs`, `anchors`, `tags`; move each board into its role's cohort
   (`hubs` holds exactly one). A board left in `default` is offered nothing. Optional: a
   test cohort per role (`tags-test`). Turn on **Server-Side Developer Mode** per board
   while setting up (lifts the 100 checks per 24 h limit).
3. **Symbols.** **Software → Symbol Files**: upload `overAir\build\overAir\zephyr\zephyr.elf`
   and the three `dist\*.elf`.
4. **One release per role.** **OTA Releases → Create Release → Full release**: Software
   Version exactly as the file name (`1.7.1` / `1.7.2` / `1.7.3`); Software Type `ist` for
   the first install, the role's type for every later release; Hardware Version
   `dwm1001c-rev1`; Must-pass-through off. Then **Add OTA payload** with **only** that
   role's `.signed.bin`.
5. **Activate** each release for its own cohort only, **Normal** rollout. Never for
   `default` or another role's cohort.
6. **Install.** Activating pushes nothing. Per board, in Device Manager: connect, **Image →
   Check for Updates → Download → Start**, choose **Test and Confirm**. About 30-90 s; the
   LEDs are dark while MCUboot swaps. The board now advertises as its role
   (`ist-hub`, ...); **Check for Updates** again says up to date.

From the PC instead of the phone: [2.13](#213-firmware-update-from-the-pc).

### 1.5 Check each board

On the serial console (115200 8N1):

```text
*** ist hub v1.7.2 ***
@I 6b36 1dd877a33515cdf3 40584058 16445 1500 0 hub 5
```

`@I` fields: UWB address (from the hardware ID; nothing to configure), hardware ID,
factory antenna-delay word (OTP), delay in use, reply delay (UWB µs), calibration ID (0 =
not calibrated), role, protocol (5 since 1.7). `uwb id` prints it again;
`fleet_info` prints `software: ist-hub 1.7.2`. In Device Manager, **Diagnostics** uploads a
heartbeat; the device page then shows the role's Software Type. A Software Type that does
not match the cohort means the board runs the wrong role.

### 1.6 Later releases, role changes and rollback

- **Next release:** raise `VERSION_MINOR`, repeat 1.3 and 1.4 steps 3-6 with each role's
  own Software Type. A new board still on overAir needs an `ist`-type release.
- **Change a board's role** (no cable): move it to the new cohort, then install the new
  role's `.signed.bin` by hand (Device Manager **Image → Select File → Start → Test and
  Confirm**, or `host\build\istcal.exe ota --device <board> --file <file>`). **Check for
  Updates** cannot offer it, because the board still reports its old role. Then `scan` on
  the hub. A former tag that is now an anchor needs a position (`field`).
- **Stop a release:** **Abort** its activation. Updated boards stay updated.
- **Go back:** rebuild the old code with a higher minor version and release it. For a true
  downgrade use a separate cohort with **Disable Version Checking**, or upload the old
  `.signed.bin` by hand.
- The hub takes one Bluetooth connection: disconnect the host program before the phone,
  and the other way round. Ranging stops during an upload. Calibration survives updates.

### 1.7 Command-line and cable-only builds

`tools\ncs.cmd` runs any command inside the SDK toolchain (it sets `ZEPHYR_BASE` and calls
`nrfutil sdk-manager toolchain launch`). Without VS Code: install nRF Util, then
`nrfutil install sdk-manager` and `nrfutil sdk-manager install v3.4.0`. From WSL, wrap a
command in `cmd.exe /c "..."`.

| Build | Command (repository root) |
| --- | --- |
| overAir | `tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir` |
| one role | `tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\build_hub dwm1001_twr -- -DCONFIG_TWR_ROLE_HUB=y` (`ANCHOR`, `TAG`) |
| collect or build roles | `tools\build_twr.cmd` (see 1.3) |
| flash by cable | `tools\ncs.cmd west flash -d <build dir> --dev-id <J-Link serial>` |

**Cable-only development builds** leave out MCUboot, OTA and Memfault, and overwrite
MCUboot when flashed (redo 1.2 afterwards):

```powershell
tools\ncs.cmd west build -p always --no-sysbuild -b decawave_dwm1001_dev -d dwm1001_twr\b_dev dwm1001_twr -- -DFLEET=OFF -DCONFIG_TWR_ROLE_HUB=y
```

Useful build switches: `-DCONFIG_TWR_LOW_POWER=n` (power baseline for the PPK2),
`-DCONFIG_TWR_LP_IDLE_SLEEP=n` (no idle sleep), `-DCONFIG_TWR_HUB_BLE=n` (hub without its
Bluetooth link, if the image ever stops fitting; about 2 KB).

### 1.8 Fleet checkoff (Memfault)

Every image reports reboots, coredumps, power source, CPU and BLE metrics, and product
data (`tracking_active`, `uwb_range_samples`, `uwb_range_failures`, `last_uwb_range_mm`,
motion, position, calibration). On a board's console:

```text
fleet_info
fleet_sample 4250
fleet_heartbeat
```

Open Device Manager **Diagnostics** to upload, then check the values in nRF Cloud.
`fleet_crash` faults and reboots the board on purpose: reconnect, open **Diagnostics**, and
find the reboot and the symbolicated crash under the device's timeline / Issues.

### 1.9 Manual OTA demo (overAir only)

Shows MCUboot test, confirm and revert by hand, without nRF Cloud. The overAir minor
version picks the LED: 1.0 red (P0.14), 1.1 green (P0.30), 1.2 red (P0.22), 1.3 blue
(P0.31).

1. Set `VERSION_MINOR = 0` in `overAir/VERSION`, build `overAir\build`, flash it by cable.
   Red LED.
2. Set `VERSION_MINOR = 1`, build into `overAir\build-v1.1` (do not flash).
3. Upload `overAir\build-v1.1\overAir\zephyr\zephyr.signed.bin` with Device Manager
   (**Image → Select File → Start → Test and Confirm**) or `smpmgr --ble overAir upgrade
   <file>`. Green LED, console `overAir firmware v1.1.0 (LED2)`.
4. Rollback: build 1.3 into `build-v1.3`, upload with **Test only**. Blue LED. Reset the
   board: MCUboot reverts, green again.
5. **Put `VERSION` back to 1.1.0.** The role images must stay newer than overAir.

### 1.10 Firmware troubleshooting

| Symptom | Fix |
| --- | --- |
| `fatal error: opening dependency file ...` | Path too long: move the repository to a shorter path |
| `fleet: no board layer for '...'` / `dwm1001_twr: no 'uwb0' devicetree alias` | Use board `decawave_dwm1001_dev` (or add the board's overlays) |
| `dwm1001_twr role:` line missing or wrong | Fix the extra CMake argument and Pristine Build |
| Board target missing in the VS Code form | Show all boards, not only Nordic kits |
| Board missing in **CONNECTED DEVICES** | Install J-Link Software, `JLink.exe` on `PATH`, replug |
| `unknown command "build"` | `west` ran without `ZEPHYR_BASE`: use `tools\ncs.cmd` |
| Python `_type_` errors | Another Python mixed in (Git Bash): build from PowerShell or cmd |
| `UWB unavailable (...)` at boot | DW1000 did not start; Bluetooth and OTA still work. Power-cycle |
| **Check for Updates** says up to date | Compare Software Type, Hardware Version (`dwm1001c-rev1`), version and cohort with `fleet_info` and the release |
| Same update offered again | Release version differs from the image's (an `EXTRAVERSION`, a non-pristine build, wrong `PATCHLEVEL`) |
| Upload fails at the end | Not a signed image, or signed with another key: use `.signed.bin` or `dfu_application.zip` |
| Update checks stop | 100 checks in 24 h: turn on Server-Side Developer Mode |
| Phone cannot connect to the hub | The host program holds the hub's only connection |
| Board does not boot (no LED) | `nrfutil device recover`, then flash again |

---

## 2. Use the host application

`istgui` (the window) and `istcal` (the terminal) are the PC side: they connect to the hub,
run calibration and tracking, and do all the math. The window runs the same commands as
the terminal and prints each command line it runs, so everything here has a terminal
equivalent (2.14). The hub, anchors and tags need dwm1001_twr **1.4** or later, **1.5**
for low power, **1.6** for scenes, **1.7** for idle sleep.

| Fixed boards | Tracks in |
| --- | --- |
| hub + 1 anchor | 1D, along the hub-anchor line |
| hub + 2 anchors | 2D |
| hub + 3 anchors | 3D |
| hub + 4 or more | 3D with spare ranges |

### 2.1 Build and start

Needs Windows 10 or later and the **Visual Studio 2022 Build Tools** (C++ workload), CMake
and Ninja:

```powershell
winget install Microsoft.VisualStudio.2022.BuildTools --override "--passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
host\build.cmd test
```

The first build downloads Dear ImGui (internet once). Output: `host\build\istcal.exe`,
`istgui.exe`, `ist_tests.exe`; **expect** `226 passed, 0 failed`. From WSL:
`cmd.exe /c "host\build.cmd test"`.

| Start | What it does |
| --- | --- |
| `host\build\istgui.exe` | Opens unconnected |
| `istgui.exe --ble` / `--port COM7` / `--sim 2,1` | Connects at start (Bluetooth `ist-hub`, USB, or a simulated hub with 2 anchors, 1 tag) |
| `istgui.exe --sim 2,1 --demo` | No hardware: field calibration, then tracking |
| `istgui.exe --ota` | Opens the firmware update window |
| `--out DIR`, `--screenshot FILE --after S` | Output folder (default `cal_out`); save a `.bmp` and quit |

Start it from the repository root so it shares `cal_out\` with `istcal`
(double-clicking writes `host\build\cal_out\`).

**Try it first without boards:** `host\build\istgui.exe --sim 2,1 --demo`.

### 2.2 The window at a glance

| Area | Contents |
| --- | --- |
| Top bar | Link (Bluetooth / USB / Simulator), **Connect**, the hub's mode, **Stop**, **Firmware update ...** |
| Left | **Low power**, **Hub** (Scan, Status, Idle, heartbeat, verbose), **Tracking**, **Bench calibration**, **Field calibration**, **Range check**, **Output**, **Scenes** |
| Map | Isometric view: drag to pan, wheel to zoom, **Turn left/right**, **Fit**, *ranges*, *uncorrected*, *Clear trails*. Hover a board for details, click to select it |
| Console | Everything printed, plus an `ist>` prompt (Up/Down history), *Show every hub line (verbose)*, **Copy** |
| Devices / Tags | Every board ever seen, with status; each tag's position, fix method, age and motion |

Drag the bars between panes to resize; double-click a bar to reset it.

### 2.3 Connect and scan

1. Power the hub, anchors and tags. Only the hub needs to be in Bluetooth range.
   **Disconnect any phone from the hub first** (it takes one connection).
2. Top bar: choose **Bluetooth** (`ist-hub`), **USB** (a port, or empty to search; **Refresh
   ports**) or **Simulator** (`anchors,tags`), press **Connect**. The green dot shows the
   link; the hub's mode follows.
3. **Hub → Scan**. The boards appear in **Devices** (tick *tags too*), and the line under the
   buttons gives the count and the dimension. The hub works only with boards it has
   identified; tracking and calibration scan first by themselves.

### 2.4 Devices: names and status

Select a board in **Devices** for its hardware ID, address, firmware, delay, position and
sightings. Type a name and **Save name**; names work in every field that takes a board
(except inside `--dist A-B=M`). **Forget** removes it until the next scan.

| Status | Meaning |
| --- | --- |
| online (green) | Heard in the last 30 s (the hub: link up) |
| identified (yellow) | Answered the last scan, quiet since |
| offline (grey) | Not in the last scan |
| *asleep* (grey text) | Put to sleep by idle sleep; wakes at the next Track or scan |

Power status shows the role's source (hub and anchors external, tags battery); the boards
report no battery level.

### 2.5 Bench calibration (antenna delays)

Once per set of boards, before the field step. Each board's antenna delay is stored on the
board.

1. Lay a tape on the floor or a long table. Hub flat at 0 m; the other boards flat about
   1 m apart; every other one 0.5 m to the left of the tape (a zig-zag, so no board sits
   between two others). All the same way up, ideally 1 m above the floor, clear line of
   sight.
2. Open **Bench calibration (antenna delays)**. Tick each board and enter its mark
   (*along*) and offset (*left*, 0 or 0.5).
3. Tick *dry run*, **Run bench calibration**. **Expect:** a pair table where `after` is
   within about 2 cm of `tape`. A pair far off is a misread mark or a blocked path.
4. Untick *dry run* and run it again to store. *Clear stored delays* undoes it.

Pairs 3-6 m apart are best in theory; 0.3-10 m works. Use 250 or more rounds for a good
result. With 4 or more boards the table shows a bad mark; with 3 there is no check.

### 2.6 Field calibration (anchor positions)

Each time the hub or anchors are set up or moved.

1. Place the anchors around the tracking area (a rough rectangle with the hub at a corner
   for hub + 3 anchors), 3-15 m apart, every pair in clear line of sight. Put the **x
   anchor on the stage's upstage axis** if you will use scenes.
2. Open **Field calibration (anchor positions)**. Keep *flat* if all fixed boards are at one
   height (*3D* only for different heights, with each board's height).
3. Pick the **anchor on +x** and the **y anchor** (well off the hub-to-x line), and whether
   the y anchor is **+y (left)** or **-y (right)**, seen from the hub facing the x anchor.
4. **Run field calibration** (*dry run* to try first). The map redraws with the layout.
   **Expect:** no warnings; a mirrored layout means the wrong side.

Run field again after every new bench calibration. A tag standing still in range gets a
"stood at" position: put it on a known mark to check.

### 2.7 Track

1. Open **Tracking**. Choose the calibration corrections: *on*, *off*, or *both* (shows
   what the calibration is worth). Set the seconds (0 = until **Stop**) and the tag height.
2. Press **Track**. Tags move on the map with a trail; the **Tags** table shows position,
   fix method (`ekf` or `fix`) and age.
3. Without a field calibration, tick *tape-measured fixed-board positions* and enter them,
   or the map shows range circles only.
4. **Stop** ends it (like Ctrl+C). **Hub → Idle** stops the hub's mode.

The shown position is the mean of the last second of fixes (`--average`), so a still tag
does not jitter. A position is stale after 0.5 s (1.5 s for a still, gated tag). *Range
check* ranges every pair without solving, to check line of sight.

### 2.8 Low power and idle sleep

All three switches are on by default and set from the **Low power** section (the hub's
current setting is lit; **Read from hub** refreshes it).

| Row | What the boards do | Kept |
| --- | --- | --- |
| **Anchors** | While tracking, receive only in the tag slots, re-syncing every *anchor re-sync (s)* (default 5 s, sent with **On**) | Until the hub restarts |
| **Tags** | Radio in deep sleep between polls | Until the hub restarts |
| **Idle sleep** (1.7) | When tracking stops, anchors and tags sleep and listen for 2 ms once per *idle listen interval (ms)* (default 1000, 100-10000) | Stored in the hub's flash |

With idle sleep on, **Stop** puts the boards to sleep (the board list shows them as
*asleep*), and the next Track or Scan first sends a wake-up, so it starts up to one interval
later. Estimated draw while asleep: about 1.5 mA instead of about 130 mA (not measured
yet). A change while tracking reaches tags at their next poll and anchors at their next
re-sync. Boards with older firmware keep listening and are never shown as asleep.

### 2.9 Motion gating

With gating on, a still tag polls once a second instead of ten times and returns to full
rate as soon as it moves. Tick **Motion gating** in a tag's device details (works mid-run).
It is saved in `devices.json` and only applies while tracking: the firmware turns gating
off at every boot, at the end of tracking and when scan, bench, field or idle starts, so
**Track** sends it again each time. The Tags table's *motion* column shows `moving` /
`still`.

### 2.10 Scenes: record marks, guide pieces

A scene stores where each tag (piece) should stand. The tag's four LEDs then show the
stagehand which way to push, and go **dark on the mark**. Guidance is 2D (needs hub + 2
anchors or more, bench and field done). It is a two-person job: one at the PC, one at the
pieces.

**Record marks (rehearsal):**

1. In **Scenes**, **New**, name the scene, select it.
2. Switch the head of the panel to **RECORD** (a red *RECORD ARMED* strip shows) and press
   **Track**.
3. Stand each piece on its mark and press its tag's button (or **Capture** on its row).
   **Expect:** a banner, a chime, a magenta pin on the map and one green flash on the tag.
   A refused press shows a red banner with the reason (no scene, stale or untrusted fix,
   a 1D layout, an unreadable `scenes.json`).

**Guide (show):**

1. Switch to **TRACK** (the default; a button press then records nothing). Select the
   scene, press **Track**.
2. Read the tag's LEDs. The lit LED is the way to push:

   | LED | Colour | Push |
   | --- | --- | --- |
   | `led0` | red | downstage (-x) |
   | `led1` | green | upstage (+x) |
   | `led2` | red | stage right (-y) |
   | `led3` | blue | stage left (+y) |

   | You see | Meaning |
   | --- | --- |
   | Quick fading pulse (400 ms) | Far: more than 20 tolerances off on that axis (1 m at 5 cm) |
   | Medium pulse (1 s) | 5-20 tolerances (25 cm to 1 m) |
   | Slow pulse (2 s) | Nearly there: within 5 tolerances (25 cm) |
   | A pair dark / both pairs dark | That axis on its mark / **on the mark** |
   | All four, a hard 100 ms pip once a second | **No trusted fix** (for example the piece blocks an anchor). Not "on the mark" |
   | One short green flash | Mark recorded |
   | Everything dark although the piece is off | No guidance arriving (host stopped, link lost, no mark). A tag goes dark 2.5 s after its last byte |

3. Work one axis to dark, then the other. Each row shows a tick (hollow while placing),
   the offset as a push hint, and the tolerance.

**Tolerance:** default ±5 cm per axis (a box, not a circle); an axis relights only at 1.5×
it. Change it per row (*on it within ±*, **-** / **+**, Ctrl-click for 5 cm) or for the
whole scene (*On the mark within ±*). The default is tight against about 3 cm of range
jitter; expect to loosen it on hardware.

**Good to know:** **Clear** on a row or deselecting the scene turns the LEDs off at once.
The four **Direction labels** change the words of the push hints only. After a new `field`
or `bench`, a red warning says the marks were captured in another frame; guidance carries
on, but check a mark by standing a piece on it. While a scene is selected, the host turns
gating off for a tag that is off its mark. `uwb bright <1..100>` on a tag's console dims
the LEDs until it reboots.

### 2.11 Mount a tag: the index mark

Two LEDs are red, so the axes are told apart by **position in the column**, not colour. A
tag read upside down sends a piece the wrong way:

- Put a physical index mark (findable by touch) on the enclosure's **upstage end**.
- Print the legend (table in 2.10) relative to that mark, never relative to "the top of
  the board".
- Mount every tag with the mark upstage, and put the x anchor on the upstage axis.

**Do not print the legend yet.** Which physical LED (D9-D12) each alias drives has not been
checked on a board; test [B4](#b4-tag-leds-by-hand) settles it.

### 2.12 Heartbeat to nRF Cloud

**Hub → Send heartbeat to nRF Cloud** (or `istcal --ble heartbeat`): the hub captures a
Memfault heartbeat now and the PC uploads it (the PC is the Bluetooth gateway while it is
connected). Needs internet. Over USB the heartbeat is only captured; the next Bluetooth
gateway collects it. Chunks are kept in `cal_out\<run>\chunks\`. Only the hub; anchors and
tags send theirs through the phone.

### 2.13 Firmware update from the PC

The PC updates any board over Bluetooth directly (not through the hub), like Device
Manager.

1. **Firmware update ...** (top right). The list shows boards in range, strongest first
   (**Scan** looks again). Pick one and **Read**: slots, versions, software type.
2. Choose the firmware: **Browse ...** a `.signed.bin` or `dfu_application.zip`, or
   **Check nRF Cloud** for the release activated for that board.
3. Pick the mode (**Test and Confirm**, the default; Confirm only; Test only, then **Confirm
   running image** to keep it) and **Start update**. 30-90 s; **Cancel** works until the
   image is marked.

Close Device Manager first. Updating the hub the window is connected to closes the hub
link and reopens it afterwards. A board with an unconfirmed test image is refused until it
is confirmed or reset. Terminal: `istcal ota --device ist-anchor --file <file>`.

### 2.14 Console, terminal and output files

The window's console and `istcal console` take the same lines: this program's commands and
raw hub commands (`mode`, `timing ...`). In the terminal, every command also runs on its
own: `host\build\istcal.exe [--ble [NAME] | --port COMn | --sim A,T] <command> [options]`
(no link option = USB auto-detect).

| Window | Terminal |
| --- | --- |
| Scan / Status / Idle | `scan`, `status`, `idle` |
| Track | `track [--seconds S] [--cal on\|off\|both] [--anchor NAME=X[,Y[,Z]]] [--scene S] [--record] [--no-guide]` |
| Bench calibration | `bench --pos hub=0 --pos anchor1=1,0.5 ... [--rounds 250] [--dry-run] [--clear]` |
| Field calibration | `field --x-anchor A --y-anchor B [--side -1] [--layout 3d --z NAME=M] [--dry-run]` |
| Low power | `lowpower [--anchors on\|off] [--tags on\|off] [--sync-ms MS] [--idle on\|off] [--idle-ms MS]`; `sleep`, `wake` |
| Device details | `devices [--name B=NAME] [--forget B] [--gating TAG=on\|off]` |
| Scenes | `scenes [--new S] [--select S] [--capture TAG=X,Y] [--tolerance TAG=M] [--clear TAG] [--rename A=B] [--delete S]` |
| Range check | `ring` |
| Heartbeat / Firmware update | `heartbeat`, `ota` |
| (none) | `all` (scan, bench, field, track), `log --cmd "..."`, `console` |

Every run writes `cal_out\<date>-<time>-<command>\` with `raw.log` (every line),
`roster.json`, and per command `ranges.csv`, `calibration.json`, `layout.json`,
`track.csv`, `track_ranges.csv` or `chunks\`. `cal_out\` itself holds the latest
`roster.json`, `calibration.json`, `layout.json`, plus `devices.json` and `scenes.json`.

### 2.15 Host troubleshooting

| Symptom | Fix |
| --- | --- |
| `could not connect to 'ist-hub' over Bluetooth: not found` | Hub off or out of range, PC Bluetooth off, or a phone connected to the hub |
| `no hub found on any serial port` | Close other serial terminals, give `--port`, or use Bluetooth |
| `... not identified: scan first` / a board missing from the scan | Check its power; `scan --rounds 5`. After Stop it may be waking up (idle sleep) |
| `... was asleep and did not answer after the wake-up` | Out of range or off; `wake`, then scan again; power-cycling the board always works |
| `too few identified boards` | Tracking needs an anchor and a tag; field needs an anchor |
| `no positions for the fixed boards, so only ranges are shown` | Run field calibration, or give tape-measured positions |
| Positions off by a constant; `--cal both` shows no difference | Run bench calibration |
| `the antenna delays changed since the field calibration` | Run field again |
| Layout mirrored | Wrong side: *+y (left)* / *-y (right)* (`--side`) |
| Pairs flagged `multipath?` or `check` | Clear the line of sight, raise the boards |
| `@W dropped` lines | Link slower than the results: fewer tags or a longer period (`timing 1500 1000 1000 200`) |
| `the hub firmware has no ...` | Update hub, anchors and tags (1.4 for `mode`/`heartbeat`, 1.5 for `lp`) |
| A tag stays on the all-four pip | No trusted fix: clear its line of sight; in 1D there is no y to guide |
| A tag's LEDs never light | No mark in the selected scene, `--no-guide`, no scene selected, or firmware before 1.6 |
| `button pressed in track mode: ignored` | Switch to RECORD (`track --record`) |
| `the scenes file ... could not be read, so it is left alone` | Fix `scenes.json` by hand (`direction_labels` needs exactly four names) |
| OTA: `MCUboot did not keep the new image` | Signed with another key, or it did not start and was reverted |

---

## 3. Test procedures

The parts build on each other: A needs only the PC, B one board, C the hub and two other
boards, D calibration, E a 2D calibration, F everything. Saleae and PPK2 measurements are
in the [HIL plan](../hil/closed-loop-hil-plan.md).

**Record every result:** PASS, FAIL (what you saw) or SKIP (why) per step. Keep the
`raw.log` of every failure. Results go to [`docs/testing/results/`](../testing/results/), one
file per part and date; logs and screenshots to `GeneratedFiles/test-guide/`.

### 3.0 Before you start

- **Equipment:** the PC (2.1), 5 boards for 2D/3D (1 hub, 3 anchors, 1 tag; 3 boards cover
  1D), a second tag for multi-tag steps, a 5 m tape, masking tape, a stopwatch, a dark room
  for the LED steps, a serial terminal (115200 8N1), a phone with Device Manager.
- **Firmware:** 1.7 on every board for the full guide (1.6 is enough except idle sleep).
- **Never flash a board as part of a test.** Run `uwb id` on every COM port first and fill
  in the record sheet: roles move between boards, and the hub holds the calibration.

| Board | Role | UWB addr | Hardware ID | J-Link SN | COM | Firmware | Name |
| --- | --- | --- | --- | --- | --- | --- | --- |
| | hub | | | | | | |
| | anchor1..3 | | | | | | |
| | tag1 | | | | | | |

### 3.1 Part A: host without hardware

Use `--out cal_sim` so real calibrations are untouched. The simulator places hub (0,0,1),
anchor1 (4,0,1), anchor2 (4,3,1), anchor3 (0,3,1; 2.2 with `,3d`), tag at (1.2,0) in 1D,
(1.2,1.0) in 2D/3D (z 1.3 with `,3d`). Each `--sim` process starts with fresh boards, so run
steps that build on each other in one `console`. Below, `istcal` means
`host\build\istcal.exe --out cal_sim`.

#### A1. Build and unit tests

1. `host\build.cmd test`. **Expect:** three `.exe` files and `226 passed, 0 failed`.
2. `host\build.cmd test field`, then `test scenes`: only matching tests run, all pass.
3. `istcal --help`. **Expect:** `scan status track lowpower sleep wake bench field ring idle
   heartbeat log devices scenes ota console all`.
4. `istgui.exe --help`: usage. Optional: configure with `-DIST_GUI=OFF`: only `istcal`.

#### A2. Calibrate and track on the simulator

1. 1D: `istcal --sim 1,1 all --pos hub=0 --pos anchor=4 --pos tag=1.2`. **Expect:** 3 boards
   "1D (a line)", bench `after` within about 2 cm of `tape`, 10 s of `x` positions.
2. 2D: `--sim 2,1 all --pos hub=0 --pos anchor1=4 --pos anchor2=4,3 --pos tag=1.2,1.0`.
3. 3D: `--sim 3,1,3d all --pos hub=0,0,1 --pos anchor1=4,0,1 --pos anchor2=4,3,1 --pos
   anchor3=0,3,2.2 --pos tag=1.2,1.0,1.3 --layout 3d`.
4. `--sim 4,1 scan`: "3D, with spare ranges". `--sim 3,1 track --dim 2 --seconds 5`: 2D.
5. `scan`, `status`, `ring`, `idle`, `lowpower`, `log --cmd "mode"`: each writes
   `cal_sim\<date>-<time>-<command>\raw.log`.
6. `--sim 2,1 console`: `scan`, `status`, `track --seconds 5`, `mode`, `verbose on`, `mode`,
   `verbose off`, `quit`. **Expect:** `ist>` prompt, the raw `@M` line, every `@` line in
   verbose.
7. Output files after bench and field: `roster.json`, `ranges.csv`, `calibration.json`,
   `layout.json`, `track.csv` (1D: `off_line_m` column), `track_ranges.csv`.

#### A3. Track options

1. `track --cal both`: each line shows the uncorrected position and "differs N cm".
2. `--every 0` (a line per cycle), `--no-ekf` (method `fix`), `--sim 2,2 track --tags tag1`
   (only tag1), `--tag-z 1.2`, `--average 0`.
3. After `bench --clear` and `field --clear`: `track --anchor anchor1=3.0 --anchor
   anchor2=0,2.5` gives positions ("hub is the origin"); with no `--anchor`: ranges only and
   `no positions for the fixed boards, so only ranges are shown`.
4. `track --push`: `raw.log` shows `setpos` lines.
5. `track --anchor-lp off --tag-lp on --anchor-sync-ms 2000`: the setting is reported.

#### A4. Bench and field options

1. `bench` with no `--pos`: refused with the layout instructions. 3 `--pos`: exact, no
   check. 4 or more: a pair table. One board left out: named as keeping its factory delay.
2. `bench --dist hub-anchor=2.000`, `--prior-sigma 0.02`, `--rounds 250`, `--dry-run`
   (nothing stored), `--clear`, `--self`, `--data <ranges.csv>` (repeatable).
3. `field --x-anchor anchor2 --y-anchor anchor1 --side -1`: the y anchor on -y.
4. `--sim 3,1,3d` `field --layout 3d --order anchor1 anchor2 anchor3 --up -1 --z hub=1 ...`.
5. `field --dist hub-anchor1=4.000`, `--fixed-only`, `--dry-run`, `--clear`. 1D after a
   bench: `field --tags-on-line --dry-run` fits `over 3 links` (`over 1 links` without it).
6. `status` after each: the bench and field lines match.

#### A5. Devices (no hub needed)

1. `istcal devices`: every board scanned so far, status and power status.
2. `devices --name anchor1=stage-left`; the name works in `track --anchor` and `bench
   --pos`, not inside `--dist`. `devices --name anchor1=` removes it.
3. `devices --gating tag1=on`, `--gating all=off`: saved in `devices.json`.
4. `devices --forget <hwid>`: gone, back after the next scan.

#### A6. Scenes offline (no hub needed)

Use a fresh `--out cal_scenes`.

1. `scenes`: empty list, no error.
2. `scenes --new act1-sc2 --select act1-sc2`; `--capture tag1=2.10,-1.35` (no `frame` key is
   written); `--capture tag1` alone: refused (`expected TAG=X,Y`).
3. `--tolerance tag1=0.10`, then `0.001` (raised to 0.01); `--clear tag1`; `--rename
   act1-sc2=act1-scene2`; `--new a --new b --delete a`; `--select ""`; `--select nosuch`
   (`no scene named 'nosuch'`).
4. Hand edits to `cal_scenes\scenes.json`: a target with only `"name": "stage-left"`
   (resolved via `devices.json`); a target named `nobody` (`no device is named 'nobody';
   that target is kept but ignored`, still in the file after the next save); a `hwid` and
   `name` that disagree (hwid wins); `"z": 1.0` (ignored); three `direction_labels` or a
   broken brace (file refused, left alone, `scenes --new x` does not overwrite it).
5. No `scenes.json.tmp` is left after any command.
6. A `frame.layout_time` that differs from `layout.json`: `scenes --select` warns; a matching
   one says the calibration id was not checked.

#### A7. Scenes and guidance on the simulator

1. `--sim 2,1` console: `field`, `scenes --new s1 --select s1`.
2. Window `istgui --sim 2,1`: RECORD, **Track**, **Capture** on the tag's row. **Expect:**
   `tag1: mark recorded in scene 's1' at x ... y ... m` and a `frame` stamp in
   `scenes.json`. (The command line cannot simulate the button.)
3. `track --scene s1`: `raw.log` has `guide <addr> <byte>` lines; **Capture** in TRACK is
   refused. `track --no-guide`: no `guide` lines.
4. `--sim 1,1` console: `field`, a hand mark, `track --scene s1`: `one dimension cannot see y
   ...`, every byte `ff`.
5. Console `record on`: `record mode from the next track on ...`.
6. `field` again, then `track --scene s1`: one frame warning at the start, guidance goes on.

#### A8. Idle sleep on the simulator

In one `--sim 2,1 console`, with `verbose on`:

1. `track --seconds 2`. **Expect:** at the end `@Y <addr> asleep 1` per anchor and tag and
   `@Y sleep 3 3`.
2. `scan`: `@Y wake <ms>` lines, `@Y wake done`, then all 4 boards.
3. `lowpower --idle on --idle-ms 2000`: `... idle sleep on, listening every 2 s`.
   `lowpower --idle-ms 50`: refused (100-10000).
4. `sleep`: `3 of 3 boards asleep`. `wake`: `wake-up sent: every sleeping board in range is
   listening again`.
5. `lowpower --idle off`, `track --seconds 2`: no `@Y sleep` line.
6. Window `istgui --sim 2,1`: **Idle sleep** On/Off follows the hub; after **Track** then
   **Stop**, the board list shows *asleep* until the next Scan.

#### A9. istgui on the simulator

1. `istgui.exe --sim 2,1 --demo`: connects, calibrates, tracks; the tag moves on the map.
2. `istgui.exe --sim 2,1 --screenshot cal_sim\shot.bmp --after 6`: a `.bmp`, then it quits.
3. Top bar: switch links, Connect/Disconnect, **Stop**. Left panel: every button and option
   of 2.2-2.8 once. **Expect:** each prints its command line in the console.
4. Map: pan, zoom around the pointer, **Turn left/right**, **Fit**, *ranges*,
   *uncorrected* (with *both*), *Clear trails*, hover and click a board.
5. Console: `track --cal both --seconds 10`, Up/Down history, verbose, **Copy**.
6. Devices: status colours, *tags too*, **Save name**, **Forget**, **Motion gating**. Tags
   table: position, method, age, motion.
7. Scenes: TRACK/RECORD (live during a track), New/Rename/Delete, Capture/Clear, tolerance
   fields, **Direction labels** (the push hint wording changes), tolerance boxes on the map.
   A capture in RECORD gives banner (about 4 s), chime and pin (about 6 s); in TRACK or with
   no scene, a red banner.
8. `istgui --sim 1,1 --ota`: three simulated boards on 1.3.0, simulated nRF Cloud on 1.4.0.
   **Check nRF Cloud** and **Start update** in each mode, **Cancel** during upload, load a
   real `.signed.bin` and a `dfu_application.zip`. **Expect:** steps light in order; an
   older or identical image warns.

#### A10. Heartbeat and OTA in the terminal

1. `--sim 1,1 heartbeat`: captured, chunks and `mds.json` in `cal_sim\<run>\chunks\`, nothing
   sent.
2. `--sim 1 ota`, `ota --device ist-hub`, `ota --device ist-hub --cloud --check`, `--cloud`,
   `--mode test`, `--mode confirm`.

### 3.2 Part B: one board at a time

Open each board's J-Link COM port at 115200 8N1. Close it before `istcal` uses the port.

#### B1. Every role

1. Reset. **Expect:** `*** ist <role> v1.7.x ***`, then `@I ... <role> 5` (no nRF Connect
   SDK boot lines; MCUboot still prints its own).
2. `uwb id` (hub too): the `@I` line again. `fleet_info`: `software: ist-<role> 1.7.<n>`.
3. `cal show`. On a **spare** board only: `cal set 16450 20261125`, reset, `cal show` (kept),
   `cal clear`.
4. Bluetooth name (phone or `istcal ota`): `ist-hub`, `ist-anchor` or `ist-tag`.
5. After a reset of the nRF52 alone, `DW1000 was asleep at boot` may print; the board must
   still come up normally.

#### B2. Anchor and tag: low power counters

1. `uwb lp`: `@L lp <sleeps> <wake_fail> <wake_us_last> <wake_us_max> <asleep_ms>
   <uptime_ms>`, `@L idle <listens> <heard> <wakes> <asleep_ms> <awake_ms>`, and on an
   anchor `@L async ...`.
2. `uwb sleeptest`: `@L start`, then `@L done ...` after 20 cycles of 90 ms, `bad` and
   `resets` 0. Again with `uwb sleeptest 50 200`.
3. `uwb idle off` on an awake board: `@L idle exit requested`, nothing else changes.

#### B3. Tag: motion

1. Boot line `@X ok` (or `@X missing`: no accelerometer).
2. Pick it up and move it: `@X 1`; `@X 0` about 2 s after it stops.
3. `motion`: `@X state <moving> <gating> <triggers> <int1_isrs>`, gating `0`.
4. Still, `motion selftest`: `@X selftest 200`, `@X 1`, `@X selftest end`, then `@X 0`.
   Again with `motion selftest 1000`.

#### B4. Tag: LEDs by hand

Dark room, tag on its own console. `uwb guide <byte>` answers `@L guide <n>`.

1. Boot: every LED dark.
2. `0x01`, `0x04`, `0x10`, `0x40`. Record which of D9-D12 lights, its colour and its place
   in the column:

   | Byte | Expected | Physical LED | Colour seen | Position |
   | --- | --- | --- | --- | --- |
   | 0x01 | led0 red (P0.14) | | | |
   | 0x04 | led1 green (P0.30) | | | |
   | 0x10 | led2 red (P0.22) | | | |
   | 0x40 | led3 blue (P0.31) | | | |

3. Decide which end of the column gets the index mark (upstage end) and record it (2.11).
4. `0x01`, `0x02`, `0x03`: far 400 ms, medium 1 s, near 2 s, each a smooth fade. Time 10
   periods. Are the three told apart at arm's length? `uwb bright 20`: same pulse, dimmer;
   `uwb bright` shows the setting; `uwb bright 100` back.
5. `0x30` (led2 near), `0x0f` (both of the first pair: legal by hand only), `0xc0`, `0x0c`.
6. `0xff`: all four together, a hard 100 ms pip once a second, in step.
7. Cover three LEDs: `0x02` (a fade) and `0xff` (a hard pip, mostly dark) must be told apart.
8. `0x00`: all fully off.
9. `0xfe`: one green flash (about 100 ms); `0xfe` again: no flash. `0x01`, `0xfe`: one flash,
   then the quick red pulse resumes. `0xfe`, `0x00`, `0xfe`: flashes again.
10. A hand-sent byte stays lit with no host (no dark timeout); `uwb guide 0` clears it.
11. `uwb guide 255` and `uwb guide 0x03`: both accepted.

#### B5. Tag: button while idle

1. Press `sw0` while not tracking. **Expect:** no LED change (the flash comes from the host).

### 3.3 Part C: the hub's raw commands

Hub + 1 anchor + 1 tag along a tape, clear line of sight, `istcal` **not** running. On the
hub's console, prefix each command with `uwb `. With idle sleep on (the default), every
tracking session ends with the boards asleep, and the next board command first prints
`@Y wake ...` lines; that is expected.

1. `id`: `@I ... hub 5`. `mode`: `@M idle <dim> <anchors> <tags>`.
2. After a reset, `pair <hub> <anchor> 5`: `@E <anchor> not identified: scan first`.
3. `scan`, `scan 5`: `@N ...` per board (version and proto fields), `@S ...`, `@D scan
   <boards>`.
4. `pair <hub> <anchor> 20`: `@R` lines, `@D pair <ok> 20`. `ring 10 <hub>,<anchor>,<tag>`:
   `@D ring <ok> <total>`.
5. `timing`: `@G resp slot final period_ms raw`. Set `timing 2500 1500 1500`, then
   `timing 1500 1000 1000 200`, then the values you read first.
6. `raw 1`, `pair ... 3`: `@R` lines carry four extra intervals. `raw 0`.
7. `mode track 50`: `@M track ...`, `@A <period_ms> <anchors>`, `@R`, `@K` per cycle,
   `@Y <tag> sleep 1`, `@Y <anchor> sync 1`, at the end `@Y <addr> asleep 1` per board,
   `@Y sleep 2 2`, `@T 50`, `@M idle ...`.
8. `track 20 <tag> <anchor>` (explicit form). `mode track`, then `stop`; `mode track`, then
   `mode idle`.
9. `mode bench 10`: `@D ring ...`. `mode field 10`: `@D field <ok> <total>`.
10. With only the hub identified: `mode track`: `@E mode track: too few identified boards
    (scan)`.
11. `setcal <anchor> <its current delay>`: `@C <addr> <result> <delay>`. `setpos <anchor>
    1000 0 0 1`: `@P <addr> <result>`; `setpos <anchor> 0 0 0 4` clears (rerun `field`
    afterwards if it had a real position).
12. `lp`: `@Y idle 1 1000`, then `@Y lp 1 5000 1`. Then `lp anchors off`, `lp tags off`,
    `lp anchors on 2000`, `lp on`, `lp off`. `lp anchors on 100` and `lp foo`: `@E usage: lp
    [anchors|tags|idle] [on|off] [ms] (sync_ms 500-600000)`. During `mode track`, `lp tags
    off`: the tag reports `@Y <addr> sleep 0` at its next poll.
13. **Idle sleep:** `lp idle`, `lp idle on 2000` (`@Y idle 1 2000`), `lp idle on 50`
    (refused). Reset the hub, `lp idle`: still 2000 (stored). `sleep`: `@Y <addr> asleep 1`
    per board, `@Y sleep 2 2`. On the anchor's console: `@L idle 1 2000`. `wake`: `@Y wake
    <ms_left>` each second, `@Y wake done`; the anchor shows `@L idle 0 wake ...`.
    `lp idle on 1000` to restore.
14. **Wake cut short:** `sleep`, then `scan` and `stop` while `@Y wake` lines run. **Expect:**
    `@Y wake stopped`, no scan. The next `scan` sends a full burst and finds both boards.
15. `motion <tag> on`: `@X <addr> gating 1`. `motion all off`. On a tag without an
    accelerometer: `@X <addr> missing`. An unscanned address: `@E <addr> is not an
    identified tag (scan)`. An identified tag that is switched off: `@E motion <addr>: no
    answer`.
16. `scan`, `mode bench`, `mode field`, `mode idle` each broadcast gating off (check
    `motion` on the tag's console).
17. `heartbeat`: `@H 1`; also during `mode track` (tracking continues).
18. `guide 1 -1`, `guide 1 +f`, `guide 1 zz`, `guide <tag> 100`, `guide <hub> 03`, `guide
    <anchor> 03`: each `@E guide: bad arguments`. `guide 1234 03` unscanned: `@E 1234 not
    identified: scan first`. `guide <tag> 03` outside tracking: no answer.
19. **Guidance without a host:** `mode track`, then `guide <tag> 03` about once a second:
    led0 slow pulse. Stop typing: dark 2.5 s after the last byte the tag received (the hub
    re-sends a byte for 2 s). `stop`: dark.
20. **Guidance on a 1 s poll:** `scan`, `motion <tag> on` (wait for `gating 1`), `mode
    track`, keep the tag still (polls once a second after about 2 s), `guide <tag> 03` every
    1-1.5 s. **Expect:** no drop-out between polls. Repeat with `lp tags off` before `mode
    track`. Keep it going 5 minutes: no dark glitch. `mode idle` ends it.
21. During `mode track`, press the tag's button: one `@X <addr> mark 1`.
22. **Bluetooth link:** nRF Connect app, UART view (Nordic UART service), send `mode` (no
    `uwb ` prefix): `@M ...`. Disconnect during `mode track`: the hub stops. Disconnect the
    phone before Part D.

### 3.4 Part D: istcal against the boards

Start with hub + 1 anchor + 1 tag (1D), add anchors for 2D and 3D. Use `--out` unless you
mean to replace the stored calibration. Below, `istcal` means `host\build\istcal.exe`.

#### D1. Connecting

1. USB auto-detect: `istcal status` finds the hub on a J-Link port. `istcal --port COMn
   status`.
2. Bluetooth (phone disconnected): `istcal --ble status`: `connected to <address> (MTU
   247)`. Also `--ble <name>` and `--ble AA:BB:CC:DD:EE:FF`.
3. Phone connected to the hub: `--ble status` fails with `... over Bluetooth: not found`.
4. Another terminal open on the hub's port: `istcal status`: `no hub found on any serial
   port`.
5. `-v status`: every line to and from the hub.

#### D2. Scan and devices

1. `istcal --ble scan`: the roster table and the dimension line.
2. A board switched off: missing from the roster, `devices` shows it offline. `scan --rounds
   5` for a weak board.
3. `devices`: power status (*External - on (heard 2 s ago)*, *External - on at the last
   scan*, *External - off or out of range*; tags battery). Name each board.
4. `log --cmd "mode"`: the raw `@M` line.

#### D3. Track before calibration

1. `track --seconds 20`: ranges only, the tag polling at 100 ms.
2. Tape-measure the anchor: `track --anchor anchor=2.0 --seconds 20`: x within a few cm
   (perhaps off by a constant before bench).
3. `ring`: mean, spread, rx-fp per pair. Block one pair with your body: its rx-fp gap grows.

#### D4. Bench calibration

1. Zig-zag layout (2.5). Dry run: `bench --pos hub=0 --pos anchor1=1,0.5 --pos anchor2=2
   --pos anchor3=3,0.5 --pos tag=4 --rounds 250 --dry-run`: `after` within about 2 cm,
   nothing stored.
2. Misread one mark by 20 cm: that pair stands out (4+ boards).
3. Run without `--dry-run`: `@C` lines; `status` shows the boards calibrated; `scan` fills the
   bench cal column.
4. `track --cal both`: the difference is non-zero. Optional: `bench --clear`, `status`,
   then calibrate again.

#### D5. Field calibration

1. 1D, hub and anchor 3-15 m apart: `field --rounds 100`: pair table, `@P` lines,
   `layout.json`. With a tag on the line, `field --tags-on-line`; a tag on a taped mark:
   "stood at" matches.
2. 2D, hub + 3 anchors at one height: `field --x-anchor anchor1 --y-anchor anchor2` (`--side
   -1` if anchor2 is to your right). Layout within a few cm of the tape, no warnings.
3. Wrong `--side`: mirrored; rerun with the right one.
4. Y anchor within 20 cm of the hub-x line, `--dry-run`: `... is only N cm from the line
   through hub and ...`.
5. Block one fixed pair: flagged `check` / `multipath?`, left out while a spare remains.
6. `--dist hub-anchor1=4.000`, `--fixed-only`, `--dry-run`.
7. 3D: raise anchor3 at least 1 m, `field --layout 3d --z hub=... --z anchor1=...`: anchor3
   above the plane. All boards flat with `--layout 3d`: `the fixed boards are nearly in one
   plane`.
8. After a new bench run, `track` warns `the antenna delays changed since the field
   calibration`; rerun `field`.

#### D6. Tracking

1. `track --seconds 30` with the tag on taped marks, then walked slowly: within a few cm;
   `track.csv`, `track_ranges.csv` written.
2. `--cal both`, `--cal off`. Block one anchor with your body: with the filter the position
   holds; with `--no-ekf` it jumps.
3. 1D: tag 1 m beside the line: x still right. 3D: `--dim 3`, z against the tape. `--dim 2`
   on a 3D layout with `--z` heights.
4. Two tags: both tracked; `--tags tag1` tracks one; the period stretches (`@A`).
5. `--push`, `--every 0`, `--tag-z 1.2`.
6. Ctrl+C: the hub returns to idle. Turn off the PC's Bluetooth mid-run: `the Bluetooth
   link to the hub was lost`, the hub stops.
7. Several tags over Bluetooth: watch for `@W dropped`; if seen, `timing 1500 1000 1000 200`.

#### D7. Low power

1. `lowpower`: both on after a reset, plus the idle sleep setting.
2. `lowpower --anchors off`, `track --seconds 15`: anchors *receiving all the time*.
3. `lowpower --anchors on --sync-ms 2000 --tags on`, `track --seconds 30`: anchors
   *receiving only in the hub's windows*, `@Y <addr> stat ...` every 2 s (verbose), tags
   *radio asleep between polls*. `lowpower --tags off`: *radio idle*.
4. `--sync-ms 100` and `--sync-ms 700000`: refused (500-600000).
5. `track --anchor-lp off --tag-lp on --anchor-sync-ms 3000`: set for the run. Reset the
   hub: both on again.
6. Anchor console during tracking: `@L sync 1 <hub> <epoch>`; after: `@L sync 0 ...`; `uwb
   lp` `@L async` counters rise. Unplug the hub mid-track: within 15 s `@L sync 0 lease
   ...`, and the anchor answers the next scan.
7. An anchor on older firmware or without `CONFIG_TWR_LP_ANCHOR_SYNC`: *receiving all the
   time*, tracking works.

#### D8. Idle sleep (all boards on 1.7)

1. `track --seconds 10`, then the hub's `@Y sleep n n` (verbose) and `@L idle 1 1000` on
   every board's console.
2. Wait 60 s, `uwb lp` on an anchor and a tag: `@L idle` listens about 60, awake_ms /
   (asleep_ms + awake_ms) about 0.9%. Estimated current = that ratio × 130 mA + about 1.1
   mA; pass if 6.5 mA or less.
3. `track`: `@Y wake ...`, `@Y wake done`, every board found, ranges come in, each board
   shows `@L idle 0 wake`. Repeat with `lowpower --idle-ms 10000`: the host does not time
   out.
4. Reset the hub while the boards sleep, then `track`: the first scan sends a burst and finds
   them all.
5. Power-cycle a sleeping tag: it comes back listening and is found.
6. `lowpower --idle off`, `track`, Ctrl+C: no `@Y sleep`, the boards keep listening.
7. A board on 1.6 in the set: never shown asleep, still found by every scan.

#### D9. Motion gating

1. `devices --gating tag1=on`, `track --seconds 60`, tag still: after about 2 s one `@K` per
   second for it, `@X <addr> gating 1`, motion column *still*, positions not stale (1.5 s).
2. Move it: 10 Hz within one period, `@X <addr> moving 1`.
3. `devices --gating tag1=off`: the next `track` sends `motion <addr> off`.
4. Reset the tag during `track` with gating on: `track` resends `motion <addr> on`.
5. After `track`: the tag's `motion` shows gating 0.
6. A tag without an accelerometer: left alone, with a warning.

#### D10. Heartbeat

1. `istcal --ble heartbeat`: `the hub captured a Memfault heartbeat`, chunks collected,
   `uploaded ... (HTTP 202)`; nRF Cloud shows it within minutes.
2. `--ble heartbeat --dry-run`: collected, not uploaded.
3. `heartbeat` in the console during `track`: tracking continues.
4. Over USB: captured only. No internet: `uploading chunk ... failed`, chunks kept.

#### D11. Firmware update from the PC

Only with an image you are prepared to put on that board; prefer a spare board.

1. `istcal ota`: boards in range, strongest first. `ota --device ist-anchor`: slots,
   versions, hashes, software type, hardware version, serial.
2. `ota --device ist-anchor --file dwm1001_twr\dist\ist-anchor-v1.7.1.signed.bin`:
   30-90 s, LEDs dark during the swap, back on the new version and confirmed.
3. `--mode test`, reset the board: back to the old image. `--mode test` again, then `ota
   --device ist-anchor --confirm`: kept.
4. A board with an unconfirmed test image: refused until confirmed or reset.
5. `ota --device ist-hub --cloud --check`, then `--cloud`.
6. Ctrl+C during upload: cancelled, board unchanged. An image signed with another key:
   `... MCUboot did not keep the new image`.

### 3.5 Part E: scenes, guidance and the mark button

Hub and tag on 1.6 or later, hub + 2 anchors or more, bench and field done, x anchor on the
upstage axis, a mark taped on the floor.

#### E1. Recording marks

1. `istcal scenes --new test1 --select test1`.
2. `istcal --ble track --record --scene test1`. Stand the tag on the mark, press once.
   **Expect:** exactly one `@X <addr> mark 1` in `raw.log`, one line `tag1: mark recorded in
   scene 'test1' at x ... y ... m`, one green flash; `scenes.json` has the mark and a
   `frame`.
3. Press again elsewhere: the line says it replaced the mark.
4. Hold 5 s, then 10 s; a bouncing press: one report each, the tag keeps polling.
5. Two presses more than 10 s apart: two reports.
6. Block every anchor from the tag and press: refused (`rests on no accepted range` or `its
   position is stale`), no flash.
7. `scenes --select ""`, press during `track --record`: `no scene is selected`.

#### E2. Track mode and the button latch

1. `track --scene test1` (no `--record`), press: `tag1: button pressed in track mode:
   ignored, nothing recorded`, no flash, `scenes.json` unchanged.
2. No `track` running: press, wait 15 s, start `track --record`: nothing reported. Press
   idle and start `track` within 10 s: nothing (the latch clears at session start).
3. During tracking, take the tag out of range, press, wait over 10 s, bring it back: no
   report.
4. A still, gated tag: press and note whether it arrives at the next 1 s poll (it may
   expire; the button does not wake a gated tag).

#### E3. Guidance

1. Tag about 1.5 m from its mark on +x, `track --scene test1`: led0 (push downstage) quick
   pulse.
2. Walk it in along x: medium inside 1 m, slow inside 25 cm, the pair dark inside 5 cm, each
   change within one poll.
3. Move it on y only: led2 or led3 lights the right way.
4. On the mark: both pairs dark and staying dark for at least 2 minutes; the window's tick
   agrees.
5. Creep off along one axis: it relights only past about 7.5 cm. About 4.5 cm off on both
   axes (6.4 cm diagonal): dark (a box, not a circle).
6. `scenes --tolerance tag1=0.15`, rerun: dark over a wider box. Note whether 5 cm is usable
   against the jitter you see.
7. Block all anchors while guiding: the all-four pip; a real pattern returns when clear.
8. `devices --gating tag1=on`, start off the mark: the host ungates it (10 Hz); on the mark,
   gating follows `devices.json`; knock it off: guidance resumes.
9. `track --no-guide`: no LEDs.
10. **Dark timeout:** with a steady pattern lit, kill `istcal` (Task Manager) or turn off the
    PC's Bluetooth; start the stopwatch. **Expect:** dark between 2.5 s and about 4.5 s, and
    staying dark. Repeat while the pip shows. Switch the hub off mid-run: dark within 3 s.
11. `stop`, then `track` without `--scene` and no scene selected: no LED output.
12. Up to eight tags with a mark each, a long `track --scene`: no flicker, no stack or heap
    messages on the hub console.
13. Rerun `field`, then `track --scene test1`: one warning at the start, guidance goes on.
14. 1D run (hub + 1 anchor): no guidance, capture refused (`this run is one-dimensional`).
15. A 1.5 tag with a 1.6+ hub (if available): tracks, no LEDs.

### 3.6 Part F: istgui against the boards

1. `istgui.exe --ble`; also **USB** with an empty port (search) and **Refresh ports**.
2. Walk 2.3-2.7 in order against the boards: Connect, Scan, name a board, bench (dry run
   first), field, Track with *on/off/both*, Stop, **Hub → Idle**.
3. **Low power** (2.8): the lit buttons follow the hub; Anchors Off/On during a track (takes
   effect at the next re-sync); **Read from hub**; a synced anchor's details show windows,
   polls and drift. **Idle sleep**: Stop puts the boards to *asleep* in the list; Track wakes
   them first.
4. **Motion gating** mid-run: the hub's `motion` goes out at once; the motion column follows.
5. Devices: a board switched off (grey), one quiet since the scan (yellow); forget a board.
6. Map on real data: trails, *ranges*, *uncorrected*, hover, click.
7. Scenes: RECORD during a track, press the tag button: banner, chime, pin, green flash.
   TRACK, press: red banner. **Capture** on a row: same as the button. **Clear**: the LEDs
   snap off; deselect the scene: all snap off. A mark whose tag is off shows *not here*.
   Edit a direction label. Rename the scene during a track (record what happens). After a
   `field` from the console, the red frame warning appears at the next layout read.
8. **Send heartbeat to nRF Cloud**: each step in the console, chunk folder named.
9. **Range check** and **Output**.
10. **Firmware update ...** on a real board, and on the connected hub (the link closes and
    reopens; a running command stops).
11. Console: raw `timing`, `lp`, `mode`; verbose; **Copy**.
12. Double-click `istgui.exe`: `cal_out\` is created under `host\build\`.

### 3.7 Part G: errors and recovery

| Do | Expect |
| --- | --- |
| `track` with only the hub on | `too few identified boards` |
| A hub command to an unscanned board | `@E <addr> not identified: scan first` |
| Hub on 1.3 / 1.4 | `the hub firmware has no mode command` / `... no low power settings (lp)` (a warning, no switches) |
| Phone connected to the hub | `--ble` not found; the OTA list does not show it |
| Many `@F ... 2` | Raise the timing (`timing 2500 1500 1500`) |
| `@F ... 4` for one board | Move the hub or the board |
| Corrupt `scenes.json` | Left alone, nothing saved until fixed |
| `scenes --capture TAG` without coordinates | Refused |
| Build with `-DIST_GUI=OFF` | `istcal` only |
| Wrong role argument at build | `dwm1001_twr role:` line missing or wrong |
| A sleeping board that does not wake | `scan` names it; `wake` or a power-cycle brings it back |

### 3.8 Coverage map

| Feature | Steps |
| --- | --- |
| Roster, identification, refusals | A2, C2-C3, D2 |
| Raw hub commands | C1-C22 |
| Calibration store (`cal`, `setcal`, `setpos`) | B1, C11 |
| Bench calibration | A4, D4 |
| Field calibration 1D/2D/3D, mirroring, warnings | A4, D5 |
| Tracking, `--cal`, filter, push, multi-tag, dim | A3, D6 |
| Low power during tracking | B2, C12, D7, HIL Part 2 |
| Idle sleep between sessions | A8, B2, C13-C14, D8, F3, HIL Part 2 |
| Motion detection and gating | B3, C15-C16, D9, E3.8, HIL Part 1 |
| Heartbeat / Memfault | A10, C17, D10, F8, 1.8 |
| OTA | A9.8, A10, D11, F10, 1.4, 1.9 |
| Devices, names, power status | A5, D2, F5 |
| Scenes store and hand edits | A6 |
| Record / track mode, capture, refusals | A7, E1-E2, F7 |
| Mark button and latch | B5, C21, E1-E2 |
| LED patterns, pip, flash, dark rules | B4, C19-C20, E3 |
| Frame stamp warning | A6.6, A7.6, E3.13, F7 |
| Window, every panel | A9, F |
| Power cost (LEDs, low power, idle sleep) | [HIL plan](../hil/closed-loop-hil-plan.md) |
