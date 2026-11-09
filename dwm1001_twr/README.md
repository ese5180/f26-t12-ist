# DWM1001-DEV DS-TWR for Zephyr

Two-board double-sided ranging starter for Ben's nRF Connect SDK v3.4.0
(Zephyr v4.4.0-bf801e4e3d19), Windows, and the upstream
`decawave_dwm1001_dev` board. The SPI probe has already worked on both boards.
This package has NOT been built with that SDK or tested over the air.

## Build and flash

Extract this folder separately from your working `dwm1001_test` project.
Use the same nRF Connect SDK terminal that successfully built the SPI probe.
Change into this folder (the one containing CMakeLists.txt).

Both roles include the shared [`../fleet`](../fleet) layer (MCUboot, BLE OTA,
Memfault), exactly like `overAir`. Build both roles in separate directories:

```powershell
west build -p always -b decawave_dwm1001_dev --sysbuild -d build_init .
west build -p always -b decawave_dwm1001_dev --sysbuild -d build_resp . -- -DCONFIG_TWR_ROLE_RESPONDER=y
```

The role is a Kconfig choice (`CONFIG_TWR_ROLE_INITIATOR` is the default), so it reaches
the app under sysbuild. The old `-DTWR_ROLE=` CMake variable is gone; under sysbuild
it never reached the app.

| | Initiator | Responder |
|---|---|---|
| BLE name (Device Manager) | `twr-init` | `twr-resp` |
| Memfault software type | `invisible-spike-tape-initiator` | `invisible-spike-tape-responder` |
| Metrics | `tracking_active`, `uwb_range_failures` | also `uwb_range_samples`, `last_uwb_range_mm` |

Separate software types give each role its own Memfault release track, so a fleet
OTA never sends a responder image to an initiator. The version comes from
[`VERSION`](VERSION). It starts at 2.0.0 so it is clearly newer than the overAir
1.x demo images.

After the first cable flash, update with `build_*/dwm1001_twr/zephyr/zephyr.signed.bin`
through nRF Connect Device Manager, as in the overAir README. To move a board that runs
overAir to ranging, upload that file to the `overAir` device. It works because both
use the same MCUboot, layout and key.

Quick cable-only iteration without fleet (this **overwrites MCUboot**; flash a sysbuild
build again before using OTA):

```powershell
west build -p always --no-sysbuild -b decawave_dwm1001_dev -d build_dev . -- -DFLEET=OFF -DCONFIG_TWR_ROLE_RESPONDER=y
```

Connect ONLY board A, then:

```powershell
west flash -d build_init --runner jlink
```

Disconnect A. Connect ONLY board B, then:

```powershell
west flash -d build_resp --runner jlink
```

Power both boards. Keep antennas 1–2 m apart with clear line of sight,
away from large metal objects. Open board B's serial port at 115200 8N1,
no flow control. Reset B if you missed its startup output.

Expected startup (illustrative):

```text
DWM1001 DS-TWR / RESPONDER
DW1000 ID: 0xdeca0130
Ready: channel 5, PRF64, 6.8 Mbps; antenna delay uncalibrated
seq=0 distance=1.234 m
```

The last line illustrates formatting, not a tested reading or promised accuracy.
The responder prints distance; the initiator prints `final sent`.
That initiator message confirms its own final transmission only, not receipt
by the responder. There is no fourth result/acknowledgement packet.
Ranging repeats approximately twice per second. The initiator logs failed
exchanges while the responder is absent. An idle responder stays quiet.

## Implementation

- Poll -> response -> final, using DW1000 hardware timestamps and delayed TX.
- Channel 5, PRF 64 MHz, 6.8 Mbps, preamble 128, PAC8, code 9, standard SFD.
- 6000 UWB microseconds from poll reception to response transmission and
  from response reception to final transmission. One UWB microsecond is
  approximately 1.026 actual microseconds.
- RX starts 300 UWB microseconds after TX; response/final RX timeout 15000 UUS.
- Hardware scheduling provides timestamps; Zephyr uptime only bounds waits.
- The final frame carries three low-32-bit timestamps. Unsigned subtraction
  handles rollover; all exchange intervals must remain below about 67 ms.
- Each exchange uses one sequence number, echoed by the responder and checked
  in the final frame. Exact frame lengths and expected headers are checked.
- Single radio-owning thread, polling, no IRQ callback. BLE (OTA/diagnostics) runs
  in its own threads and never touches the DW1000. Polls sleep 100 us instead of
  spinning so lower-priority threads (shell, Memfault upload) still get CPU time.
- Ranging stalls during an OTA upload: nRF52 flash erases halt the CPU. Expect
  failed exchanges (`uwb_range_failures`) while an image is being written.
- SPI2 uses the board's existing pinctrl and GPIO definitions. Startup at
  2 MHz; after LDE microcode initialization, 8 MHz. Reset is released to input,
  never actively driven high. RX reset and bounded waits recover failed rounds.
- Default antenna delay is 16436 for TX and RX on both boards. This is a starting
  value, not calibration. A stable distance offset or small negative readings at
  close range may require antenna-delay calibration. Multipath also affects range.
- TX settings are nominal channel-5/PRF64 values, not calibrated RF settings.
- `app.overlay` disables the native network driver's device; this app owns the
  radio using the vendor register API. Do not run both drivers together.
- Critical-section hooks intentionally do nothing because all radio operations
  are in one thread and no DW1000 interrupt handler exists. They must be redesigned
  if adding another radio thread or IRQ driver. CPU interrupts remain enabled
  during synchronous SPI operations.

## Troubleshooting

- Build failure: capture the first error and its nearby lines, not just the final
  Ninja failure. Verify you are in the nRF Connect SDK terminal used for the probe.
- ID other than 0xdeca0130: return to the working probe to distinguish project
  configuration from board/cable problems.
- `exchange failed`: verify one initiator and one responder, both powered,
  and built from this package. Read the responder console too.
- `Late response TX` or error -ETIME: delayed TX was not armed before its deadline.
  Keep logging, BLE, debugging breakpoints, and other work out of the exchange.
- `Final missing/invalid`: response was scheduled but no valid matching final
  arrived. Compare both consoles and check positioning/role pairing.
- Stationary offset: obtain several measurements at known separations before
  adjusting antenna delay; do not tune it to a single noisy measurement.

## Source and validation

Bundled driver copied from https://github.com/foldedtoad/dwm1001
commit 9c652504a0bd4794786e56f00b5408d8c45a411d, directory decadriver.
Vendor source files are unchanged and retain original notices. See LICENSE
and vendor/disclaimer.txt. Main protocol code adapts that repository's
Decawave/RTLOC examples 05a/05b, with a new Zephyr platform port.

Checks performed before delivery:
- Host C syntax checks of both application roles against the actual vendor API
  headers, using minimal Zephyr declarations (not a Zephyr build).
- Host compilation of the vendor driver to inspect its external dependencies.
- 45 synthetic DS-TWR calculations with 32/40-bit timestamp rollover and
  +/-20 ppm clock skew; numerical error below 1 cm. This tests arithmetic only,
  not achievable radio accuracy.

Still required: build/link with your NCS toolchain, then the two-board RF test.
This is a bench demonstration, not a calibrated or production ranging stack.
