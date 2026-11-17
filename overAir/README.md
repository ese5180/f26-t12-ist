# overAir – OTA bootloader app and manual OTA demo (DWM1001-DEV)

overAir is the small app that every DWM1001-DEV board receives **once, by cable**,
together with MCUboot. It carries the [fleet layer](../fleet): the Bluetooth OTA
service (MCUmgr/SMP), the Memfault SDK and the MDS diagnostics relay. After that,
the hub, anchor and tag firmware from [`dwm1001_twr`](../dwm1001_twr) reaches the
board over Bluetooth through nRF Cloud.

The full procedure is in the [firmware guide](../README_USER_GUIDE.md):
**Part 2** builds overAir once and flashes it to every board, **Part 4** installs the
role images through nRF Cloud. This file summarises the overAir side and keeps the
manual OTA demo; it matches the guide's *Reference: overAir and the manual OTA demo*.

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

## One build for every board (guide Part 2)

Every board gets the same cable flash: MCUboot plus the plain overAir build, which
reports Software Type `ist`. The board's role is not in overAir. It comes with the
first nRF Cloud update: that release has Software Type `ist` (so overAir boards are
offered it), is activated for the role's cohort (`hubs`, `anchors`, `tags`), and
holds the role's dwm1001\_twr image. That image reports its role's own Software Type
(`ist-hub`, `ist-anchor` or `ist-tag`), so `fleet_info`, nRF Cloud and the host
program can tell which board runs what, and every later release matches both the
role's cohort and its Software Type (guide Part 4).

In VS Code: **APPLICATIONS → overAir → + Add build configuration**, board target
`decawave_dwm1001_dev`, base configuration `prj.conf`, **Use sysbuild**, no Extra
CMake argument, build directory `build`. From the command line, at the repository
root:

```powershell
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir
```

Check the Software Type in the build log (`overAir software type: ist`), on the serial
console (the `software type:` line after the boot banner), or with `fleet_info`.

`CMakeLists.txt` also accepts `-DoverAir_FLEET_SOFTWARE_TYPE=ist-hub` (`ist-anchor`,
`ist-tag`; without sysbuild `-DFLEET_SOFTWARE_TYPE=...`), which makes overAir report a
role's type from the start. The procedure does not use it. Any other value stops the
build with `overAir: unknown FLEET_SOFTWARE_TYPE`.

Every board advertises as `overAir` and blinks the green LED until its role image is
installed, so label the boards.

Flash each board (**Erase and Flash to Board** the first time; with several boards
connected, pick the J-Link), then confirm all of them at once:

```powershell
powershell -ExecutionPolicy Bypass -File tools\make_nrfcloud_csv.ps1
```

It prints one line per J-Link serial port, for example
`COM7: 1dd877a33515cdf3  ist 1.1.0  dwm1001c-rev1`, and writes
`nrfcloud_devices.csv` at the repository root for nRF Cloud (guide Part 4.2). Close
every serial terminal first. The script marks a plain `ist` line `<- no role`: on a
board that has just been flashed with overAir that is expected, because the role
arrives with the first update. After Part 4 every board shows its role's type and
version, for example `COM8: 1dd877a33515cdf3  ist-hub 1.5.2  dwm1001c-rev1`.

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

## Manual OTA demo

This demo moves one board between overAir versions by hand, without nRF Cloud. It
uses the plain `build` configuration (no Extra CMake argument). Build it in VS Code as
in *One build for every board*, or with
`tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir`.

**1. Build and flash version 1.0.0.** Set `VERSION_MINOR = 0` in `VERSION`, build the
`build` configuration and flash it. Flashing writes both images, MCUboot and the signed
app, over USB/SWD. **This is the only time you need the cable.** After this, every
update goes over Bluetooth.

Result: **the red LED (P0.14) blinks**, and the serial console shows something like:

```text
*** Booting MCUboot ... ***
...
*** Booting Zephyr OS build ... ***
*** overAir firmware v1.0.0 (LED1), built Nov  2 2026 10:00:00 ***
software type: ist
uart:~$
```

**2. Build version 1.1.0, the "new" firmware.** Edit `VERSION` and change the minor
version:

```text
VERSION_MINOR = 1
```

Build it into a **separate** build folder, so the 1.0.0 build stays available for a
downgrade later: add a second build configuration with the same settings but build
directory `build-v1.1`, and click **Generate and Build**. (Command line:
`tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build-v1.1 overAir`.)

**Do not flash this build.** The file you will send over the air is:

```text
overAir\build-v1.1\overAir\zephyr\zephyr.signed.bin
```

Copy it to your phone (e-mail, cloud drive, USB), or keep it on the PC if you use
`smpmgr`. To deliver it through nRF Cloud instead, see guide Part 4.

**3a. OTA update from a phone (nRF Connect Device Manager).**

1. Open **nRF Connect Device Manager** and pick **`overAir`** from the scan list.
2. Open the **Image** tab. The current image shows version **1.0.0** in slot 0.
3. Under *Firmware Upgrade*, tap **Select File** and pick `zephyr.signed.bin` (v1.1.0).
4. Tap **Start** and choose **Test and Confirm**.
5. Watch the progress bar. The upload (~180 KB) takes about 30–90 s, depending on the phone.
6. The app resets the board. MCUboot swaps the images. This takes a few seconds and the
   LEDs are dark while it runs.
7. **The green LED now blinks.** The console shows `overAir firmware v1.1.0 (LED2)`,
   and the Image tab shows 1.1.0 as *active, confirmed*.

**3b. OTA update from a PC (smpmgr).**

```powershell
pip install smpmgr
smpmgr --ble overAir image state-read
smpmgr --ble overAir upgrade overAir\build-v1.1\overAir\zephyr\zephyr.signed.bin
smpmgr --ble overAir image state-read
```

`--ble` takes the advertised name (`overAir`) or the board's Bluetooth address.
`upgrade` uploads the image, marks it for test and resets the board. To keep it
permanently, confirm it afterwards; see `smpmgr image --help`. If you skip this, the
board reverts on the next reset, as shown in step 4.

**4. (Optional) Show the automatic rollback.** A new image that is never confirmed is
thrown away.

1. Change `VERSION` to `VERSION_MINOR = 3` and build it in a third build configuration
   with build directory `build-v1.3` (as in step 2).
2. Upload `build-v1.3\overAir\zephyr\zephyr.signed.bin` with **Test only** (Device
   Manager) or `smpmgr ... upgrade` without confirming.
3. After the reset, **the blue LED blinks**. v1.3.0 is running in *test* mode and is not
   confirmed.
4. Reset the board again (the **RESET** button on the DEV board, or *Reset* in Device
   Manager).
5. MCUboot sees the unconfirmed image and **reverts**. **The green LED blinks again**
   (v1.1.0).

You can also send the original `overAir\build\overAir\zephyr\zephyr.signed.bin`
(v1.0.0) to show a downgrade. MCUboot does not block downgrades by default (nRF Cloud
does; see guide Part 4).

**Put `VERSION` back to 1.1.0 afterwards.** Guide Part 2 expects overAir 1.1.0, and
every dwm1001_twr role image must carry a higher version.

## Fleet monitoring and checkoff

What the fleet layer collects, and the in-class checkoff (`fleet_info`,
`fleet_sample 4250`, `fleet_heartbeat`, `fleet_crash`), are in guide Part 4.11.
overAir is USB-powered, so it reports `power_source=1` and `tracking_active=0`.

Upload `overAir\build\overAir\zephyr\zephyr.elf` under **Software → Symbol
Files** in nRF Cloud for each overAir version you flashed, so its coredumps and
metrics decode (guide Part 4.3).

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
