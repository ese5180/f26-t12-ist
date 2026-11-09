# overAir – Bluetooth OTA and fleet management (DWM1001C / nRF52832)

This project shows over-the-air (OTA) firmware updates on the **Qorvo/Decawave
DWM1001C** (on the **DWM1001-DEV** board) using **MCUboot** as the bootloader and
**MCUmgr (SMP) over Bluetooth LE** as the update protocol. The DWM1001C's Bluetooth chip
is a Nordic **nRF52832**, so the same project also builds for the **nRF52 DK**.

It also integrates **Memfault / nRF Cloud fleet management**. The nRF Connect Device
Manager phone app acts as the Internet gateway for this BLE-only device: MDS sends
diagnostics and metrics to the cloud, while the Memfault MCUmgr group supplies the
device identity and current version needed for fleet-targeted OTA releases.

It is a trimmed copy of the Zephyr sample `zephyr/samples/subsys/mgmt/mcumgr/smp_svr`.
Only the Bluetooth transport is kept, and two things are added to make updates easy to see:

* The firmware version comes from the [`VERSION`](VERSION) file. It is printed on the
  serial console at boot and written into the signed image header, so phone and PC tools
  show it too.
* **The minor version picks which LED blinks**, so you can tell which firmware is running
  without a serial terminal:

  | Version | DWM1001-DEV          | nRF52 DK |
  |---------|----------------------|----------|
  | 1.0.0   | red LED (P0.14)      | LED1     |
  | 1.1.0   | **green** LED (P0.30)| LED2     |
  | 1.2.0   | red LED (P0.22)      | LED3     |
  | 1.3.0   | **blue** LED (P0.31) | LED4     |

## Supported boards

| | DWM1001-DEV (DWM1001C) | nRF52 DK |
|---|---|---|
| Zephyr board name | `decawave_dwm1001_dev` | `nrf52dk/nrf52832` |
| Board config in this project | `boards/decawave_dwm1001_dev.conf` | `boards/nrf52dk_nrf52832.conf` |
| Application slot size | 200 KB | 220 KB |
| Default `west flash` runner | `jlink` (on-board J-Link OB) | `nrfutil` |
| Serial console | J-Link virtual COM port, 115200 8N1 | J-Link virtual COM port, 115200 8N1 |

The commands below use the DWM1001-DEV. For the nRF52 DK, replace
`-b decawave_dwm1001_dev` with `-b nrf52dk/nrf52832`.

### Using a bare DWM1001C module (not on the DEV board)

The module alone has **no LEDs, no USB and no programmer**. You need:

* An external SWD programmer (e.g. a J-Link) on module pins **2 (SWD_CLK)** and
  **3 (SWD_DIO)**, plus GND and VCC (2.8–3.6 V).
* For the serial console: a USB-UART adapter on pins **18 (UART_RX, P0.11)** and
  **20 (UART_TX, P0.05)**.
* To see the version LEDs: LEDs on module GPIO pins **7 (P0.14)**, **8 (P0.22)**,
  **9 (P0.31)** and **10 (P0.30)**, wired **active low** (to VCC through a resistor),
  like the DEV board. Without them the demo still works; check the version on the serial
  console or in the OTA app instead.

Modules labelled **DWM1001C** ship blank. Modules labelled **DWM1001** (no "C") ship with
Decawave's PANS firmware, and flashing this project **replaces PANS**.

## How it works

```
 nRF52832 flash (512 KB), DWM1001-DEV layout
 +------------------+ 0x00000
 | MCUboot  (48 KB) |  checks the image signature, swaps the slots, can revert
 +------------------+ 0x0C000
 | slot0   (200 KB) |  the firmware that is running now
 +------------------+ 0x3E000
 | slot1   (200 KB) |  the new firmware lands here during OTA upload
 +------------------+ 0x70000
 | scratch  (40 KB) |  defined by the board, not used in swap-using-offset mode
 +------------------+ 0x7A000
 | diagnostics (24 KB) | persistent Memfault coredumps
 +------------------+ 0x80000
```

(The nRF52 DK has no scratch partition, so its slots are 220 KB.)

1. The running app advertises as **`overAir`** and serves the SMP GATT service.
2. A phone or PC uploads a signed image (`zephyr.signed.bin`) into **slot1**.
3. The image is marked **test** (try it once) or **confirm** (keep it permanently).
4. On reset, MCUboot checks the new image's signature and swaps it into slot0
   (swap-using-offset mode).
5. If a *test* image is not confirmed before the next reset, MCUboot **reverts** to the
   old firmware. This protects you from a bad update.

The DWM1001C's UWB radio (DW1000) and accelerometer are not used directly by this
demo. `fleet_record_uwb_range_mm()` is the integration point for the ranging firmware.

## Files

| File | Purpose |
|------|---------|
| `CMakeLists.txt` | Application build file |
| `prj.conf` | MCUmgr, image management and Bluetooth SMP transport (upstream `prj.conf` + `bt.conf` merged) |
| `boards/decawave_dwm1001_dev.conf` | Shrinks the image to fit the DWM1001 slots and turns off the board's default RTT console |
| `boards/nrf52dk_nrf52832.conf` | Shrinks the image for the nRF52 DK |
| `sysbuild.conf` | Tells sysbuild to build MCUboot as well (`SB_CONFIG_BOOTLOADER_MCUBOOT=y`) |
| `VERSION` | Application version, used for the LED, the boot banner and the image header |
| `src/main.c` | Starts BLE advertising, prints the version, blinks the version LED |
| `src/bluetooth.c` | Advertising and connection handling for the SMP service |
| `src/fleet_management.c` | Unique device identity, fleet metadata, power status and UWB metrics |
| `config/` | Memfault custom metrics and platform settings |
| `boards/*.overlay` | Reassigns the old 24 KB file-system area to persistent coredumps |

## Fleet-management setup

This project targets **nRF Connect SDK 3.4.x**. Its workspace already contains the
Memfault SDK and Nordic's MDS service; a plain upstream Zephyr workspace does not
provide the `CONFIG_MEMFAULT_NCS_*` integration options used here.

1. Create or open the project in nRF Cloud and copy **Settings → General → Memfault
   Project Key**.
2. Set the empty `CONFIG_MEMFAULT_NCS_PROJECT_KEY` value in [`prj.conf`](prj.conf).
   The project key is the device-side ingestion/routing token; do not paste an account
   password or API access token.
3. Build and flash normally with sysbuild:

   ```powershell
   west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir/build overAir
   west flash -d overAir/build
   ```

4. In nRF Cloud, upload `overAir/build/overAir/zephyr/zephyr.elf` under **Software →
   Symbol Files**. Symbols must match the exact firmware version for coredumps and
   metrics to decode.
5. In nRF Connect Device Manager, connect to **overAir** and open **Diagnostics** (or
   **Logs and Stats**). The app automatically relays queued MDS chunks to nRF Cloud.

Each chip derives a stable device serial from its factory hardware ID. Fleet metadata
uses software type `invisible-spike-tape`, hardware version `dwm1001c-rev1`, and the
software version from [`VERSION`](VERSION), so the MCUboot image and cloud record stay
on the same version.

### What is collected

| Requirement | Implementation |
|---|---|
| OTA management + version | Existing signed MCUboot/SMP update path plus Memfault MCUmgr metadata (`CONFIG_MEMFAULT_MCUMGR_GRP`) |
| Coredumps | Memfault fatal handler and a persistent 24 KB flash partition |
| Reboot reasons | Memfault's nRF/Zephyr reboot tracking |
| Power status | `power_source`: 0 unknown, 1 external, 2 battery |
| Zephyr defaults | CPU usage, task CPU/stack health, uptime, and BLE connection metrics |
| Critical product data | `tracking_active`, `uwb_range_samples`, and `last_uwb_range_mm` |

The OTA demo is USB-powered, so it reports `power_source=1`. When the product gets a
battery/power detector, call `fleet_set_power_source(FLEET_POWER_BATTERY)` or
`FLEET_POWER_EXTERNAL` from that driver. Call `fleet_record_uwb_range_mm(range_mm)`
after every valid ranging exchange and set tracking state with
`fleet_set_tracking_active()`.

### In-class checkoff

With a serial terminal open at 115200 baud:

```text
fleet_info
fleet_sample 4250
fleet_heartbeat
```

Open Device Manager's Diagnostics page to upload the heartbeat, then verify the device
and its `power_source`, `tracking_active`, `uwb_range_samples`, and
`last_uwb_range_mm` values in nRF Cloud.

To demonstrate reboot reasons and coredump collection:

```text
fleet_crash
```

The device intentionally faults and reboots. Reconnect Device Manager, open
Diagnostics, and verify the reboot event and symbolicated crash under the device
timeline / Issues page.

For fleet OTA, create a release whose version exactly matches the updated `VERSION`,
attach that build's `zephyr.signed.bin` and `zephyr.elf`, activate it for the device's
cohort, then use **Image → Check for Updates** in Device Manager. The downloaded image
still passes through MCUboot signature verification and test/confirm rollback.

## What you need

* A DWM1001-DEV board and a micro-USB cable (or a bare module wired up as described above)
* This Zephyr workspace with the Zephyr SDK (already set up in `C:\Users\Alex\zephyrproject`)
* A flash tool for `west flash`:
  * DWM1001-DEV: [SEGGER J-Link Software](https://www.segger.com/downloads/jlink/),
    which talks to the DEV board's on-board J-Link.
  * nRF52 DK: [nRF Util](https://www.nordicsemi.com/Products/Development-tools/nRF-Util)
    with `nrfutil install device`, or J-Link with `--runner jlink`.
* An OTA client. Either:
  * **nRF Connect Device Manager** (Android/iOS, free, by Nordic). This is the easiest. Or:
  * A PC with Bluetooth LE and [`smpmgr`](https://github.com/intercreate/smpmgr)
    (`pip install smpmgr`). It works on Windows, macOS and Linux.
* Optional: a serial terminal (PuTTY, Tera Term, VS Code Serial Monitor) at
  **115200 8N1** on the J-Link virtual COM port (*JLink CDC UART Port* in Device Manager).

Run all commands below from the workspace root with the virtual environment active:

```powershell
cd C:\Users\Alex\zephyrproject
.venv\Scripts\Activate.ps1
```

## Demo

### 1. Build and flash version 1.0.0

Check that `VERSION` contains `VERSION_MINOR = 0`, then run:

```powershell
west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir/build overAir
west flash -d overAir/build
```

`--sysbuild` builds two images, MCUboot and the app, and signs the app.
`west flash` writes both images over USB/SWD. **This is the only time you need the
cable.** After this, every update goes over Bluetooth.

Result:

* **The red LED (P0.14) blinks.**
* The serial console shows something like:

  ```
  *** Booting MCUboot ... ***
  ...
  *** Booting Zephyr OS build ... ***
  *** overAir firmware v1.0.0 (LED1), built Nov  2 2026 10:00:00 ***
  uart:~$
  ```

### 2. Build version 1.1.0, the "new" firmware

Edit [`VERSION`](VERSION) and change the minor version:

```
VERSION_MINOR = 1
```

Build it into a **separate** build folder. That way the 1.0.0 build stays available for a
downgrade later:

```powershell
west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir/build-v1.1 overAir
```

**Do not flash this build.** The file you will send over the air is:

```
overAir\build-v1.1\overAir\zephyr\zephyr.signed.bin
```

Copy it to your phone (e-mail, cloud drive, USB), or keep it on the PC if you use `smpmgr`.

### 3a. OTA update from a phone (nRF Connect Device Manager)

1. Open **nRF Connect Device Manager** and pick **`overAir`** from the scan list.
2. Open the **Image** tab. The current image shows version **1.0.0** in slot 0.
3. Under *Firmware Upgrade*, tap **Select File** and pick `zephyr.signed.bin` (v1.1.0).
4. Tap **Start** and choose **Test and Confirm**.
5. Watch the progress bar. The upload (~180 KB) takes about 30–90 s, depending on the phone.
6. The app resets the board. MCUboot swaps the images. This takes a few seconds and the
   LEDs are dark while it runs.
7. **The green LED now blinks.** The console shows `overAir firmware v1.1.0 (LED2)`, and
   the Image tab shows 1.1.0 as *active, confirmed*.

### 3b. OTA update from a PC (smpmgr)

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

### 4. (Optional) Show the automatic rollback

This step shows the safety net: a new image that is never confirmed is thrown away.

1. Change `VERSION` to `VERSION_MINOR = 3` and build into `overAir/build-v1.3`
   (same command as step 2, with a different `-d`).
2. Upload `build-v1.3\overAir\zephyr\zephyr.signed.bin` with **Test only**
   (Device Manager) or `smpmgr ... upgrade` without confirming.
3. After the reset, **the blue LED blinks**. v1.3.0 is running in *test* mode and is not
   confirmed.
4. Reset the board again (the **RESET** button on the DEV board, or *Reset* in Device
   Manager).
5. MCUboot sees the unconfirmed image and **reverts**. **The green LED blinks again**
   (v1.1.0).

You can also send the original `overAir\build\overAir\zephyr\zephyr.signed.bin`
(v1.0.0) to show a downgrade. MCUboot does not block downgrades by default.

## Notes

* **Signing key.** Images are signed with MCUboot's public *development* key
  (`bootloader/mcuboot/root-rsa-2048.pem`). That is fine for a demo, but anyone can sign
  images with that key. For a real product, generate your own key and set
  `SB_CONFIG_BOOT_SIGNATURE_KEY_FILE="path/to/key.pem"` in `sysbuild.conf`. MCUboot and
  every update image must be built with the same key.
* **Image size.** The DWM1001 application slot is limited to 200 KB. Fleet management
  reuses space freed by removing LittleFS and MCUmgr file-system commands, but you should
  still check the build's memory report whenever adding UWB features. Keep the Memfault
  shell for checkoff; after validation, it can be disabled in a production-size build.
* **Every build is different.** `main.c` prints `__DATE__ __TIME__`, so each rebuild gives
  a new image hash, even if the version number stays the same.
* **Same board for every image.** An update image must be built for the same board as the
  MCUboot that is on the device. The DWM1001 and nRF52 DK have different slot layouts.
* **No security on the BLE link.** The SMP transport is unauthenticated, so anyone in
  range can upload a (correctly signed) image. See the upstream sample's README for
  enabling Bluetooth pairing/permissions.

## Troubleshooting

| Problem | Fix |
|---------|-----|
| `west flash` cannot find J-Link (DWM1001-DEV) | Install SEGGER J-Link Software and make sure `JLink.exe` is on your `PATH`, or pass `--runner pyocd` if you use pyOCD |
| `west flash` says `nrfutil` was not found (nRF52 DK) | Install nRF Util and run `nrfutil install device`, or use `--runner jlink` |
| No serial output | Open the *JLink CDC UART Port* COM port at 115200. On a bare module, check the RX/TX wiring (module pin 18 = RX, 20 = TX) |
| Board does not boot after flashing (no LED) | Erase the chip (`nrfutil device recover`, or J-Link Commander: `erase`), then flash step 1 again |
| `overAir` does not appear in the scan | Check the serial console for Bluetooth errors. Disconnect other phones/PCs (only one connection is allowed). Restart Bluetooth on the phone |
| Upload is rejected / fails at the end | Make sure you upload `zephyr.signed.bin`, **not** `zephyr.bin`. The image must be signed with the same key and built for the same board as the MCUboot on the device |
| After the update the old LED still blinks | The image was uploaded with *Test only* and the board was reset twice, or it was never marked test/confirm. Upload again with *Test and Confirm* |
