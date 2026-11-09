# fleet – shared OTA + Memfault layer

Everything an image needs to be part of the fleet, shared by [`overAir`](../overAir)
and [`dwm1001_twr`](../dwm1001_twr):

* MCUboot image format and the MCUmgr (SMP) Bluetooth transport that receives the
  **next** OTA update
* Memfault SDK, device identity, MDS diagnostics relay over BLE
* Persistent coredump partition (the 24 KB `storage_partition` at `0x7A000`)
* Product metrics: `power_source`, `tracking_active`, `uwb_range_samples`,
  `uwb_range_failures`, `last_uwb_range_mm`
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
| `fleet.overlay` | Coredump partition (works for the DWM1001-DEV and the nRF52 DK) |
| `include/fleet_management.h` | App API. Without `FLEET` every call compiles to nothing |
| `src/fleet_management.c` | Device info, heartbeat metrics, shell commands |
| `src/fleet_bluetooth.c` | Advertising for SMP and MDS: `fleet_bt_start()` |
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

```powershell
west build -p always --no-sysbuild -b decawave_dwm1001_dev -d build_dev . -- -DFLEET=OFF
```

This makes a plain image linked at address 0. Flashing it with the cable **overwrites
MCUboot**. Flash a normal (sysbuild) build again before testing OTA. `-DFLEET` only
works with `--no-sysbuild`; sysbuild builds always include fleet.

## Flash budget

The DWM1001 app slot holds 196,272 bytes. Sizes on NCS 3.4.0 (Nov 2026):

| Image | Flash used | Free |
|---|---|---|
| overAir | 166,500 B (85%) | 29.1 KB |
| dwm1001_twr initiator | 174,620 B (89%) | 21.2 KB |
| dwm1001_twr responder | 177,364 B (90%) | 18.5 KB |

Asserts stay enabled, but their strings are stripped (`CONFIG_ASSERT_NO_*_INFO`).
Without that, the responder overflows by 4.9 KB. Check the `FLASH:` line after every
feature you add.

## Requirements

Needs **nRF Connect SDK 3.4.x**, which provides the Memfault SDK, `CONFIG_BT_MDS` and the
`CONFIG_MEMFAULT_NCS_*` options. A plain upstream Zephyr workspace stops at Kconfig with
"undefined symbol MEMFAULT…".
