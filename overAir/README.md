# overAir – OTA bootloader app and manual OTA demo (DWM1001-DEV)

overAir is the small app that every DWM1001-DEV board receives **once, by cable**,
together with MCUboot. It carries the [fleet layer](../fleet): the Bluetooth OTA
service (MCUmgr/SMP), the Memfault SDK and the MDS diagnostics relay. After that,
the hub, anchor and tag firmware from [`dwm1001_twr`](../dwm1001_twr) reaches the
board over Bluetooth through nRF Cloud.

Flashing it, and the role images that follow over nRF Cloud, are step by step in the
[ist guide, section 1](../docs/guides/ist-guide.md#1-build-and-flash-the-firmware). This file is the reference
for overAir; the guide links here instead of repeating it.

overAir shows over-the-air (OTA) firmware updates on the **Qorvo/Decawave DWM1001C**
(on the **DWM1001-DEV** board), using **MCUboot** as the bootloader and **MCUmgr (SMP)
over Bluetooth LE** as the update protocol. The DWM1001C's Bluetooth chip is a Nordic
**nRF52832**. The nRF Connect Device Manager phone app acts as the Internet gateway
for this BLE-only device: MDS sends diagnostics and metrics to the cloud, while the
Memfault MCUmgr group supplies the device identity and current version needed for
fleet-targeted OTA releases.

It is a trimmed copy of the Zephyr sample `zephyr/samples/subsys/mgmt/mcumgr/smp_svr`.
Only the Bluetooth transport is kept, and two things are added to make updates easy
to see:

* The firmware version comes from the [`VERSION`](VERSION) file (1.1.0). It is printed
  on the serial console at boot and written into the signed image header, so phone and
  PC tools show it too.
* **The minor version picks which LED blinks**, so you can tell which firmware is
  running without a serial terminal:

  | Version | DWM1001-DEV LED |
  |---------|-----------------|
  | 1.0.0   | red (P0.14)     |
  | 1.1.0   | **green** (P0.30) |
  | 1.2.0   | red (P0.22)     |
  | 1.3.0   | **blue** (P0.31) |

## One build for every board

Every board gets the same cable flash: MCUboot plus the plain overAir build, which reports
Software Type `ist` (procedure: [ist guide, 1.2](../docs/guides/ist-guide.md#12-flash-overair-on-every-board-cable-once)).
The role comes with the first nRF Cloud update, a release of Software Type `ist` activated
for the role's cohort; the role image then reports `ist-hub`, `ist-anchor` or `ist-tag`.

The build log shows `overAir software type: ist`, and so do the console's `software type:`
line and `fleet_info`. `CMakeLists.txt` also accepts `-DoverAir_FLEET_SOFTWARE_TYPE=ist-hub`
(`ist-anchor`, `ist-tag`; without sysbuild `-DFLEET_SOFTWARE_TYPE=...`), which the procedure
does not use; any other value stops the build with `overAir: unknown FLEET_SOFTWARE_TYPE`.
`tools\make_nrfcloud_csv.ps1` prints each port's hardware ID, Software Type and version and
writes `nrfcloud_devices.csv`.

## Target board

| Property | Value |
|---|---|
| Zephyr board target | `decawave_dwm1001_dev` |
| Application slot size | 200 KB |
| Flashing | on-board J-Link OB (`jlink` runner) |
| Serial console | J-Link virtual COM port (*JLink CDC UART Port*), 115200 8N1 |

Its flash partitions come from the fleet board layer,
[`../fleet/boards/decawave_dwm1001_dev.overlay`](../fleet/boards/decawave_dwm1001_dev.overlay);
a board without a layer there stops the build with `fleet: no board layer`.

## How it works

```text
 nRF52832 flash (512 KB), DWM1001-DEV layout
 +---------------------+ 0x00000
 | MCUboot     (48 KB) |  checks the image signature, swaps the slots, can revert
 +---------------------+ 0x0C000
 | slot0      (200 KB) |  the firmware that is running now
 +---------------------+ 0x3E000
 | slot1      (200 KB) |  the new firmware lands here during OTA upload
 +---------------------+ 0x70000
 | settings    (16 KB) |  per-board UWB calibration (fleet layer)
 +---------------------+ 0x74000
 | unused      (24 KB) |  rest of the former MCUboot scratch area
 +---------------------+ 0x7A000
 | diagnostics (24 KB) |  persistent Memfault coredumps
 +---------------------+ 0x80000
```

1. The running app advertises as **`overAir`** and serves the SMP GATT service.
2. A phone or PC uploads a signed image (`zephyr.signed.bin`) into **slot1**.
3. The image is marked **test** (try it once) or **confirm** (keep it permanently).
4. On reset, MCUboot checks the new image's signature and swaps it into slot0.
5. If a *test* image is not confirmed before the next reset, MCUboot **reverts** to the
   old firmware. This protects you from a bad update.

The DWM1001C's UWB radio (DW1000) and accelerometer are not used by overAir. The
ranging firmware, [`dwm1001_twr`](../dwm1001_twr), uses the same fleet layer and
reports real UWB ranges.

## Files

| File | Purpose |
|------|---------|
| `CMakeLists.txt` | Application build file; pulls in `../fleet/fleet.cmake`; reads `FLEET_SOFTWARE_TYPE` (from sysbuild with `zephyr_get`) |
| `prj.conf` | App-only settings: device name, stack size, LEDs |
| `sysbuild.conf` | Tells sysbuild to build MCUboot as well (`SB_CONFIG_BOOTLOADER_MCUBOOT=y`) |
| `VERSION` | Application version, used for the LED, the boot banner and the image header |
| `src/main.c` | Starts BLE advertising, prints the version and Software Type, blinks the version LED |
| `../fleet/` | Shared layer: MCUmgr/BLE SMP, Memfault, coredump partition, size trims, metrics. See [its README](../fleet/README.md) |

## Manual OTA demo and fleet checkoff

The demo (version LEDs, test, confirm and the automatic rollback by hand) is in the
[ist guide, 1.9](../docs/guides/ist-guide.md#19-manual-ota-demo-overair-only); the fleet checkoff (`fleet_info`,
`fleet_sample 4250`, `fleet_heartbeat`, `fleet_crash`) in [1.8](../docs/guides/ist-guide.md#18-fleet-checkoff-memfault).
With `smpmgr` (`pip install smpmgr`), `smpmgr --ble overAir upgrade <file>` uploads, marks
the image for test and resets; confirm it afterwards (`smpmgr image --help`) or it reverts
at the next reset. overAir is USB-powered, so it reports `power_source=1` and
`tracking_active=0`. Upload `overAir\build\overAir\zephyr\zephyr.elf` as a symbol file for
each overAir version you flash. **Leave `VERSION` at 1.1.0**: every role image must be newer.

## Notes

* **Signing key.** Images are signed with MCUboot's public *development* key
  (`bootloader/mcuboot/root-rsa-2048.pem`). That is fine for a demo, but anyone can sign
  images with that key. For a real product, generate your own key and set
  `SB_CONFIG_BOOT_SIGNATURE_KEY_FILE="path/to/key.pem"` in `sysbuild.conf`. MCUboot and
  every update image must be built with the same key.
* **Image size.** The DWM1001 application slot is limited to 200 KB. Fleet management
  reuses space freed by removing LittleFS and MCUmgr file-system commands, but you
  should still check the build's memory report whenever adding UWB features. Keep the
  checkoff shell; after validation, it can be disabled in a production-size build.
* **Every build is different.** `main.c` prints `__DATE__ __TIME__`, so each rebuild
  gives a new image hash, even if the version number stays the same.
* **Same MCUboot for every image.** An update image must match the slot layout and
  signing key of the MCUboot on the device. Every image in this repository does.
* **No security on the BLE link.** The SMP transport is unauthenticated, so anyone in
  range can upload a (correctly signed) image. See the upstream sample's README for
  enabling Bluetooth pairing/permissions.

## Troubleshooting

| Problem | Fix |
|---|---|
| Board missing from **CONNECTED DEVICES**, or **Flash** cannot find J-Link | Install SEGGER J-Link Software, make sure `JLink.exe` is on your `PATH`, and replug the USB cable |
| `fleet: no board layer for '...'` | The build uses a board target without a `fleet/boards/<board>.overlay`. Use `decawave_dwm1001_dev`, or add a board layer for the new board ([fleet → Board layer](../fleet/README.md#board-layer)) |
| `overAir: unknown FLEET_SOFTWARE_TYPE` | An Extra CMake argument with a typo. Remove it (the procedure needs none), then **Pristine Build** |
| `fleet_info` on overAir shows a type other than `ist` | The build carried an `-DoverAir_FLEET_SOFTWARE_TYPE` argument. Remove it, **Pristine Build** and flash again; the first role release (Software Type `ist`) is not offered to such a board |
| No serial output | Open the *JLink CDC UART Port* COM port at 115200 |
| Board does not boot after flashing (no LED) | Erase the chip (`nrfutil device recover`, or J-Link Commander: `erase`), then flash again |
| `overAir` does not appear in the scan | Check the serial console for Bluetooth errors. Disconnect other phones/PCs (only one connection is allowed). Restart Bluetooth on the phone |
| Upload is rejected / fails at the end | Make sure you upload `zephyr.signed.bin`, **not** `zephyr.bin`. The image must be signed with the same key as the MCUboot on the device |
| After the update the old LED still blinks | The image was uploaded with *Test only* and the board was reset twice, or it was never marked test/confirm. Upload again with *Test and Confirm* |
