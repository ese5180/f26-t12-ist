# fleet – shared OTA + Memfault layer

The fleet layer is everything an image needs to be part of the fleet, and both
[`overAir`](../overAir) and [`dwm1001_twr`](../dwm1001_twr) use it. Board specifics
are kept in a devicetree board layer (below); the code assumes only a single-core
SoC. The board in use is the **DWM1001-DEV** (`decawave_dwm1001_dev`).

The step-by-step workflow (set-up, flashing overAir, building the role images,
releasing them through nRF Cloud) is in the
[firmware guide](../docs/guides/firmware-guide.md). This file is the reference for
the layer itself; the guide links here instead of repeating it.

* MCUboot image format and the MCUmgr (SMP) Bluetooth transport that receives the
  **next** OTA update
* Memfault SDK, device identity, MDS diagnostics relay over BLE
* Persistent coredump partition (the 24 KB `storage_partition` at `0x7A000`)
* Per-board UWB calibration in a 16 KB settings partition at `0x70000` (see
  *Calibration storage*)
* Product metrics: `power_source`, `tracking_active`, `uwb_range_samples`,
  `uwb_range_failures`, `last_uwb_range_mm`, motion (`uwb_moving`,
  `motion_events`; tags with the accelerometer, 0 elsewhere), the board position in
  the hub anchor's frame (`uwb_pos_valid`, `uwb_pos_x_mm`, `uwb_pos_y_mm`,
  `uwb_pos_z_mm`) and the calibration state (`uwb_ant_delay`, `uwb_cal_id`)
* Checkoff shell commands: `fleet_info`, `fleet_sample`, `fleet_heartbeat`, `fleet_crash`

**Every image that is sent over the air must include this layer.** MCUboot boots any
correctly signed image, so an image without it still runs, but the device can then no
longer be updated over BLE and reports nothing to nRF Cloud. Recovering it needs the
SWD cable.

## Device identity

What every fleet image reports to nRF Cloud, and what `fleet_info` prints:

| Field | Value | Set by |
|---|---|---|
| Device serial | the nRF52832 factory hardware ID, lowercase hex | `src/fleet_management.c` |
| Software Type | `FLEET_SOFTWARE_TYPE` (default `ist`) | the app's CMakeLists.txt or the command line |
| Software Version | `APP_VERSION_STRING` from the app's `VERSION` file | Zephyr |
| Hardware Version | `dwm1001c-rev1` (not the Zephyr board name) | `src/fleet_management.c` |

```text
uart:~$ fleet_info
device: 1dd877a33515cdf3
software: ist-hub 1.6.2
hardware: dwm1001c-rev1
```

nRF Cloud only offers a release to a board whose Software Type, Hardware Version
and (lower) Software Version match it, so the Software Type is the board's update
track. The CMake log prints it as `fleet: software type ...`.

`dwm1001_twr` sets it from its role (`ist-hub`, `ist-anchor`, `ist-tag`), so
`fleet_info`, nRF Cloud and the host program can tell which board runs which role.
overAir keeps the default, `ist`: every board is flashed with the same overAir build,
and the first nRF Cloud update (a release of Software Type `ist`, activated for the
role's cohort) installs the role image, which from then on reports its role's type
(guide Parts 2 and 4). overAir can also take a role's type from the command line
(under sysbuild with the image-name prefix, `-DoverAir_FLEET_SOFTWARE_TYPE=ist-hub`),
but the procedure does not use it.

## Files

| File | Purpose |
|------|---------|
| `fleet.cmake` | Adds the files below to an app; `FLEET` option; finds the board layer |
| `fleet.conf` | Kconfig for MCUmgr, BLE, Memfault and the 200 KB-slot size trims. Holds the **Memfault project key** |
| `fleet.overlay` | Board-independent devicetree: points the Memfault coredump and settings `chosen` nodes at the board layer's partitions |
| `boards/<board>.overlay` | Board layer: the coredump and settings partitions for that board's flash layout. `boards/decawave_dwm1001_dev.overlay` is the DWM1001-DEV |
| `include/fleet_management.h` | App API. Without `FLEET` every call compiles to nothing |
| `src/fleet_management.c` | Device info, heartbeat metrics, shell commands. Values shared between threads are plain `volatile` words: the nRF52832 is single-core and reads or writes an aligned word in one instruction, so no atomics are needed. The position (three words) is written and read with interrupts locked, so a heartbeat never mixes two positions |
| `src/fleet_bluetooth.c` | Advertising for SMP and MDS: `fleet_bt_start()` |
| `src/fleet_calibration.c` | Stored antenna delay and position: `fleet_cal_get/set/clear()`, `fleet_cal_*_position()`, `cal` shell command |
| `config/` | Memfault metric definitions and platform config |

## Memfault project key

The key is compiled into every image. Set `CONFIG_MEMFAULT_NCS_PROJECT_KEY` in
[`fleet.conf`](fleet.conf) to the 32-character key from nRF Cloud
**Settings → General → Memfault Project Key** before the first build (guide
Part 1). It is the device-side ingestion token; never paste an account password
or API token there. overAir and all three dwm1001_twr roles pick it up from this
one file.

## Board layer

`fleet.cmake` applies `boards/<board>.overlay` for the board being built, named
like Zephyr's own `boards/` overlays (`decawave_dwm1001_dev.overlay`, or with
qualifiers, `decawave_dwm1001_dev_nrf52832.overlay`), followed by `fleet.overlay`.
A board layer defines two partitions under fixed labels, both outside the MCUboot
image slots:

| Label | Use |
|---|---|
| `memfault_coredump_partition` | Persistent Memfault coredumps |
| `settings_partition` | Zephyr settings: the per-board UWB calibration |

A board without a layer stops the build with `fleet: no board layer for ...`.
Builds with `-DFLEET=OFF` need no layer.

The code itself is board-independent but assumes a **single-core SoC**: values
shared between threads are plain `volatile` words, with no atomics, and the one
multi-word value (the position) is copied with interrupts locked.
`fleet_management.h` enforces this with `BUILD_ASSERT(CONFIG_MP_MAX_NUM_CPUS == 1)`.
The size trims in `fleet.conf` are sized for the DWM1001-DEV's 200 KB image slot.

## Adding it to an app

```cmake
cmake_minimum_required(VERSION 3.20.0)
include(${CMAKE_CURRENT_LIST_DIR}/../fleet/fleet.cmake)   # before find_package
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(my_app)
set(FLEET_SOFTWARE_TYPE "my-app")                         # optional release track
target_sources(app PRIVATE src/main.c)
fleet_add_to_app()
```

The app also needs:

* a `sysbuild.conf` with `SB_CONFIG_BOOTLOADER_MCUBOOT=y`
* a `VERSION` file (it becomes the MCUboot and Memfault version)
* `CONFIG_BT_DEVICE_NAME` in its `prj.conf` or Kconfig
* a call to `fleet_bt_start()` early in `main()`, before any hardware init that might fail

`fleet.conf` is merged **after** the app's `prj.conf`, so its values win. Keep
app-specific settings (stack sizes, drivers, device name) in the app and out of
`fleet.conf`.

## Development builds without fleet

In VS Code, add a build configuration to the app as described in its README, with
these differences:

| Field | Value |
|---|---|
| System build (sysbuild) | **No sysbuild** |
| Extra CMake arguments | `-DFLEET=OFF` (for `dwm1001_twr`, followed by the role, e.g. `-DFLEET=OFF -DCONFIG_TWR_ROLE_HUB=y`) |
| Build directory name | `build_dev` |

From the command line, in the app's folder, using the nRF Connect SDK toolchain
(guide, *Reference: command-line builds*):

```powershell
..\tools\ncs.cmd west build -p always --no-sysbuild -b decawave_dwm1001_dev -d build_dev . -- -DFLEET=OFF
```

This makes a plain image linked at address 0. Flashing it with the cable **overwrites
MCUboot**. Flash a normal (sysbuild) build again before testing OTA (guide Part 2).
`-DFLEET` only works with `--no-sysbuild`; sysbuild builds always include fleet.

## Flash budget

The DWM1001 app slot holds 196,272 bytes. Signed image sizes of the dwm1001\_twr 1.6
builds (NCS 3.4.0, 2026-11-26, with calibration storage, motion detection, low power
and target placement):

| Image | Signed image | Free in the slot | RAM |
|---|---|---|---|
| dwm1001\_twr tag | 179,568 B (91%) | 16.3 KB | 87.8% |
| dwm1001\_twr hub | 178,964 B (91%) | 16.9 KB | **96.4%** |
| dwm1001\_twr anchor | 171,280 B (87%) | 24.4 KB | 86.8% |
| overAir 1.1.0 | 170,568 B (87%) | 25.1 KB | |

The tag carries the LED renderer and the mark button; the hub carries the PC command
set and the Nordic UART service (about 2 KB, `CONFIG_TWR_HUB_BLE`) and has the least
RAM left. Check the `FLASH:` and `RAM:` lines after every build and every feature you
add.

Asserts stay enabled, but their strings are stripped (`CONFIG_ASSERT_NO_*_INFO`).
Without that the ranging images do not fit.

## Calibration storage

Each board keeps its UWB antenna delay in Zephyr settings (NVS) in a 16 KB
`settings_partition` at `0x70000`, carved out of the 40 KB MCUboot scratch area
by the board layer (`boards/decawave_dwm1001_dev.overlay`). It survives OTA
updates and reflashing of the image slots.

**Why this ships over the air:** the installed MCUboot uses swap-using-move,
which never opens the scratch partition (MCUboot only touches it in
swap-using-scratch mode). The bootloader and the slot layout are unchanged, so
an ordinary OTA update of an image built with this layer is enough. Never
switch MCUboot to swap-using-scratch while boards hold calibration, because it
would overwrite the settings. `0x74000`-`0x79FFF` (24 KB) is still unused.

On the first boot after the update the area holds whatever was left in
scratch. If it does not mount as settings, it is erased once and formatted.

| Key | Type | Meaning |
|---|---|---|
| `cal/ant_dly` | uint16 LE | Per-direction DW1000 antenna delay, used for both TX and RX (15000-18000) |
| `cal/id` | uint32 LE | Calibration session ID, e.g. the date `20261109` |
| `cal/pos` | 3 × int32 LE | Board position x, y, z in millimetres in the hub anchor's frame. Fixed boards only (hub, anchors); a tag's position is never stored |

Three ways to write it:

* **UWB, from the PC** (normal path): `host/build/istcal.exe` sends each result to the
  hub over USB or Bluetooth, and the hub passes it to the board over UWB
  (`setcal`, `setpos`). The `bench` step writes the antenna delay, the `field`
  step the position. See [`host`](../host/README.md).
* **Shell** on the board's USB serial port: `cal show`, `cal set <delay> [id]`,
  `cal clear` (erases the delay and the position).
* **BLE**, with any SMP client that supports the MCUmgr settings group
  (group 3): write `cal/ant_dly` (2 bytes, little-endian) and `cal/id`
  (4 bytes), then send *save*. A write alone changes only RAM until the next
  reboot. nRF Connect Device Manager has no settings screen, so this needs a
  scripted client. No host script for it exists in this repository yet.

Apps call `fleet_cal_get()` at startup and `fleet_cal_take_change()` in their
radio loop, and reprogram the DW1000 when it returns true. `dwm1001_twr` does
this in every role. overAir does not range, but it carries the storage and
the upload paths, so a board running it can take a calibration before it is
switched to ranging firmware. Without `FLEET` the calls compile to stubs:
there is no stored value, and storing returns `-ENOTSUP`.

## Requirements

The fleet layer needs **nRF Connect SDK 3.4.x**, which provides the Memfault SDK,
`CONFIG_BT_MDS` and the `CONFIG_MEMFAULT_NCS_*` options. A plain upstream Zephyr
workspace stops at Kconfig with "undefined symbol MEMFAULT…".
