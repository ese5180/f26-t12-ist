# fleet – shared OTA + Memfault layer

Everything an image needs to be part of the fleet, shared by [`overAir`](../overAir)
and [`dwm1001_twr`](../dwm1001_twr). The layer targets the **DWM1001-DEV** only
(board target `decawave_dwm1001_dev`): its partitions and size trims assume that
board's flash layout, and `fleet_add_to_app()` stops the build for any other board.

* MCUboot image format and the MCUmgr (SMP) Bluetooth transport that receives the
  **next** OTA update
* Memfault SDK, device identity, MDS diagnostics relay over BLE
* Persistent coredump partition (the 24 KB `storage_partition` at `0x7A000`)
* Per-board UWB calibration in a 16 KB settings partition at `0x70000` (see below)
* Product metrics: `power_source`, `tracking_active`, `uwb_range_samples`,
  `uwb_range_failures`, `last_uwb_range_mm`, the board position in the hub
  anchor's frame (`uwb_pos_valid`, `uwb_pos_x_mm`, `uwb_pos_y_mm`,
  `uwb_pos_z_mm`) and the calibration state (`uwb_ant_delay`, `uwb_cal_id`).
  [docs/nrf-cloud-setup.md](../docs/nrf-cloud-setup.md) shows how to chart them
* Checkoff shell commands: `fleet_info`, `fleet_sample`, `fleet_heartbeat`, `fleet_crash`

**Every image that is sent over the air must include this layer.** MCUboot boots any
correctly signed image, so an image without it still runs, but the device can then no
longer be updated over BLE and reports nothing to nRF Cloud. Recovering it needs the
SWD cable.

## Files

| File | Purpose |
|------|---------|
| `fleet.cmake` | Adds the files below to an app; `FLEET` option |
| `fleet.conf` | Kconfig for MCUmgr, BLE, Memfault and the 200 KB-slot size trims. Holds the **Memfault project key** |
| `fleet.overlay` | Coredump and settings partitions in the DWM1001-DEV flash layout |
| `include/fleet_management.h` | App API. Without `FLEET` every call compiles to nothing |
| `src/fleet_management.c` | Device info, heartbeat metrics, shell commands. Values shared between threads are plain `volatile` words: the nRF52832 is single-core and reads or writes an aligned word in one instruction, so no atomics are needed |
| `src/fleet_bluetooth.c` | Advertising for SMP and MDS: `fleet_bt_start()` |
| `src/fleet_calibration.c` | Stored antenna delay and position: `fleet_cal_get/set/clear()`, `fleet_cal_*_position()`, `cal` shell command |
| `config/` | Memfault metric definitions and platform config |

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
([BUILDING.md](../BUILDING.md)):

```powershell
..\tools\ncs.cmd west build -p always --no-sysbuild -b decawave_dwm1001_dev -d build_dev . -- -DFLEET=OFF
```

This makes a plain image linked at address 0. Flashing it with the cable **overwrites
MCUboot**. Flash a normal (sysbuild) build again before testing OTA. `-DFLEET` only
works with `--no-sysbuild`; sysbuild builds always include fleet.

## Flash budget

The DWM1001 app slot holds 196,272 bytes. Sizes on NCS 3.4.0 (Nov 2026), with
calibration storage (about 8.5 KB: settings, NVS, the MCUmgr settings group):

| Image | Flash used | Free |
|---|---|---|
| overAir | 174,992 B (89%) | 20.8 KB |
| dwm1001_twr hub | 191,636 B (98%) | 4.5 KB |
| dwm1001_twr anchor | 186,332 B (95%) | 9.7 KB |
| dwm1001_twr tag | 186,396 B (95%) | 9.6 KB |

The hub figure is from the current source. The anchor and tag figures were
measured just before a 4-byte change to the discovery frame, and the overAir
figure before position storage and the position metrics were added, so
expect each to differ by a few hundred bytes after the next build.

The hub is the tight one. It carries the host command set and the Nordic UART
service on top of what the other roles have.

Asserts stay enabled, but their strings are stripped (`CONFIG_ASSERT_NO_*_INFO`).
Without that the ranging images do not fit. Check the `FLASH:` line after every
feature you add.

## Calibration storage

Each board keeps its UWB antenna delay in Zephyr settings (NVS) in a 16 KB
`settings_partition` at `0x70000`, carved out of the 40 KB MCUboot scratch area
by `fleet.overlay`. It survives OTA updates and reflashing of the image slots.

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

* **UWB, from the PC** (normal path): `host/istcal.py` sends each result to
  the hub over Bluetooth, and the hub passes it to the board over UWB. The
  `delay` step writes the antenna delay, the `layout` step the position. See
  [`host`](../host/README.md).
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

Needs **nRF Connect SDK 3.4.x**, which provides the Memfault SDK, `CONFIG_BT_MDS` and the
`CONFIG_MEMFAULT_NCS_*` options. A plain upstream Zephyr workspace stops at Kconfig with
"undefined symbol MEMFAULT…".
