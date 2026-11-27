# ist firmware guide

Nov 17, 2026 (updated Nov 26, 2026)

## Overview

Each DWM1001-DEV board needs the cable only once, to receive MCUboot and the small overAir app. After that, the hub, anchor and tag firmware reaches the boards over Bluetooth, through the nRF Cloud (Memfault) project. Everything is built with nRF Connect SDK v3.4.0 for Zephyr board target `decawave_dwm1001_dev`.

| Part | What you do | Result |
| --- | --- | --- |
| 1. Set up nRF Connect for VS Code | Install the extension, SDK, toolchain and J-Link; set the Memfault project key | Ready to build |
| 2. Flash the OTA bootloader and pick roles | Flash every board by cable with the same overAir build (MCUboot + fleet layer); pick each board's role | Every board reports Software Type `ist`, accepts OTA updates and reports to nRF Cloud |
| 3. Build the dwm1001\_twr images | Build hub, anchor and tag with the fleet layer; do **not** flash | Signed OTA images and symbol files in `dwm1001_twr\dist` |
| 4. Deliver them through nRF Cloud | Put each board in its role's cohort (`hubs`, `anchors`, `tags`), upload symbols, create one single-payload release per role and activate it for that role's cohort only, install from Device Manager | Each board runs the role of its cohort and from then on reports its role's Software Type (`ist-hub`, `ist-anchor`, `ist-tag`) |

After Part 4 come command-line builds, links to each component's reference (*Reference: the components*), how to mount a tag (*Mounting a tag: the index mark*) and build troubleshooting. The PC program that does the calibration and position math lives in `host/` ([`host/README.md`](../../host/README.md)); the step-by-step system tests are in the [test guide](../testing/test-guide.md).

## Part 1: Set up nRF Connect for VS Code

Do this once per PC. Every build in this guide uses the **nRF Connect for VS Code** extension with nRF Connect SDK and toolchain **v3.4.0**.

### Install the tools

1. Install [VS Code](https://code.visualstudio.com/) and, from the Extensions view, the **nRF Connect for VS Code Extension Pack** (by Nordic Semiconductor).
2. Open the **nRF Connect** sidebar. On its welcome page, use **Manage toolchains → Install Toolchain** to install **v3.4.0**, then **Manage SDKs → Install SDK** to install **v3.4.0**. The default install location is `C:\ncs`, which gives `C:\ncs\v3.4.0`.
3. Install [SEGGER J-Link Software](https://www.segger.com/downloads/jlink/). The DWM1001-DEV is flashed through its on-board J-Link.
4. **File → Open Folder…** and open the root of this repository. The workspace settings (`.vscode/settings.json`) register `overAir` and `dwm1001_twr` as applications, so both appear in the **APPLICATIONS** view. If they do not, use **Open an existing application** and pick the project folder.
5. On your phone, install **nRF Connect Device Manager** (Android or iOS, free, by Nordic). Part 4 uses it as the boards' link to nRF Cloud.

Keep build directories short and inside the project, as this guide gives them: long Windows paths break the link step.

### Point the firmware at your nRF Cloud project

The project key is compiled into every image, so set it before the first build.

1. Sign in to nRF Cloud and open (or create) the project that has Memfault device management.
2. Copy **Settings → General → Memfault Project Key** (32 characters).
3. In `fleet/fleet.conf`, check that `CONFIG_MEMFAULT_NCS_PROJECT_KEY` holds that key; replace it if it belongs to another project. The project key is the device-side ingestion token; never paste an account password or API token there.

The key lives in the fleet layer, so overAir and all three dwm1001\_twr roles pick it up from that one file.

## Part 2: Flash the OTA bootloader (overAir) and pick roles

Every board gets the **same** cable flash: **MCUboot plus the plain overAir build**, which reports Memfault Software Type `ist`. overAir does not decide a board's role. Its **cohort** in the nRF Cloud project does: Part 4 puts each board in the `hubs`, `anchors` or `tags` cohort, and the first release of each role (Software Type `ist`, so overAir boards are offered it) is activated for that role's cohort only. The role image it installs reports its role's own Software Type, `ist-hub`, `ist-anchor` or `ist-tag`, so `fleet_info`, nRF Cloud and the host program can tell which board runs what, and every later release matches both the cohort and that Software Type. There is no role-specific overAir build, and a role change needs no cable (*Part 4 → 4.9*).

overAir is a small app that carries the fleet layer: the Bluetooth OTA service (MCUmgr/SMP), the Memfault SDK and the diagnostics relay. After this part the cable is needed only to recover a board.

### 2.1 Decide each board's role

The smallest working set is one hub, one anchor and one tag. For your three boards:

| Board | COM port | Role | nRF Cloud cohort (Part 4.2) | overAir build to flash | Name after Part 4 |
| --- | --- | --- | --- | --- | --- |
| 1 | COM7 | hub | `hubs` | `overAir\build` | `ist-hub` |
| 2 | COM8 | anchor | `anchors` | `overAir\build` | `ist-anchor` |
| 3 | COM9 | tag | `tags` | `overAir\build` | `ist-tag` |

The COM-to-role pairing is a suggestion; any board can take any role, and the role can change later (*Part 4 → 4.9*). Exactly one board is the hub. Write down each board's hardware ID (2.4 prints it) next to its role, and label the board: until Part 4, every board advertises as `overAir`.

### 2.2 Build overAir once

1. In the **APPLICATIONS** view, under **overAir**, click **+ Add build configuration**.
2. Fill in the form:

| Field | Value |
| --- | --- |
| SDK / Toolchain | v3.4.0 / v3.4.0 |
| Board target | `decawave_dwm1001_dev` |
| Base configuration files | `prj.conf` |
| Extra Kconfig fragments, Devicetree overlays | empty |
| System build (sysbuild) | **Use sysbuild** |
| Extra CMake arguments | leave empty (the Software Type defaults to `ist`) |
| Build directory name | `build` |

3. Click **Generate and Build**. The first build takes a few minutes; sysbuild builds MCUboot and overAir and signs overAir. This one build serves every board.

From the command line instead (repository root; *Reference: command-line builds*):

```powershell
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir
```

### 2.3 Flash every board

1. In **CONNECTED DEVICES**, expand each J-Link; the virtual COM port listed under it tells you which board it is.
2. Select the overAir `build` configuration.
3. Click **Erase and Flash to Board** in the **ACTIONS** view the first time, or **Flash** for a board that already runs MCUboot. With several boards connected, VS Code asks which device to use: pick the J-Link from step 1. Erasing also clears any stored calibration.
4. Repeat for the other boards.

From the command line, pick the board by its J-Link serial number (shown in **CONNECTED DEVICES**, or by `nrfutil device list`):

```powershell
tools\ncs.cmd west flash -d overAir\build --dev-id <J-Link serial of the board>
```

### 2.4 Confirm each board

1. Close any serial terminal, then run:

```powershell
powershell -ExecutionPolicy Bypass -File tools\make_nrfcloud_csv.ps1
```

2. Check one line per port, for example `COM4: 1dd877a33515cdf3  ist 1.1.0  dwm1001c-rev1`. Each port must show Software Type `ist` and version 1.1.0. Note each hardware ID (the second field) with the board's role from 2.1; Part 4.2 uses it to put the board in its cohort.
3. If a port shows another Software Type, the build carried an old `-DoverAir_FLEET_SOFTWARE_TYPE` argument: remove it, do a **Pristine Build**, and flash that board again.
4. The script also rewrites `nrfcloud_devices.csv`, which Part 4.2 uploads to nRF Cloud.

On a serial console instead (115200 8N1, plug icon next to the COM port in **CONNECTED DEVICES**), the boot line is `*** overAir firmware v1.1.0 (LED2) ... ***`, the green LED blinks, and `fleet_info` prints the same three values.

`overAir/VERSION` is 1.1.0. Each role image must carry a higher version, which every `dwm1001_twr` build (1.X.1, 1.X.2 or 1.X.3, Part 3) already does. The flash layout and the update sequence MCUboot follows are in [`overAir/README.md`, *How it works*](../../overAir/README.md#how-it-works).

## Part 3: Build the dwm1001\_twr images (do not flash)

These are the images nRF Cloud will deliver in Part 4: one per role, each with the fleet layer, signed for MCUboot. Build them here and leave the boards alone.

### Check the version first

Each role has its own version, and the **patch level names the role**:

| Role | `PATCHLEVEL` in `dwm1001_twr/VERSION` | Example |
| --- | --- | --- |
| anchor | `1` | `1.6.1` |
| hub | `2` | `1.6.2` |
| tag | `3` | `1.6.3` |

`VERSION_MAJOR` and `VERSION_MINOR` are the same for all three roles of one release. The first-install releases (4.4) all have Software Type `ist`, so the three roles need three different versions there; the patch level gives them that, and it names the role in nRF Cloud and in `make_nrfcloud_csv.ps1` as well. Each image reports its role's Software Type: `ist-anchor`, `ist-hub` or `ist-tag`.

Before each release, raise `VERSION_MINOR` (or `VERSION_MAJOR`), never only the patch level: the new version must be higher than what **every** board runs (overAir 1.1.0 the first time, the previous release's 1.X.3 after that), because nRF Cloud does not offer downgrades and a board may have changed role (4.9). Leave `VERSION_TWEAK` at 0 and `EXTRAVERSION` empty: the release version in Part 4 must equal the version the image reports, character for character.

### Add one build configuration per role

1. In **APPLICATIONS**, under **dwm1001\_twr**, click **+ Add build configuration**.
2. Fill in the form:

| Field | Value |
| --- | --- |
| SDK | nRF Connect SDK v3.4.0 |
| Toolchain | nRF Connect SDK Toolchain v3.4.0 |
| Board target | `decawave_dwm1001_dev` |
| Base configuration files | `prj.conf` |
| Extra Kconfig fragments, Devicetree overlays | leave empty |
| Extra CMake arguments | the role: `-DCONFIG_TWR_ROLE_HUB=y`, `-DCONFIG_TWR_ROLE_ANCHOR=y` or `-DCONFIG_TWR_ROLE_TAG=y` |
| Build directory name | `build_hub`, `build_anchor` or `build_tag` (matching the role) |
| System build (sysbuild) | **Use sysbuild** (or *Build system default*) |

Keep the repository path short. Windows limits a path to 259 characters, and the build puts memfault object files deep inside the build folder: with the repository at `C:\Users\Alex\git\f26-t12-invisible-spike-tape`, the name `build_anchor` made the longest path 260 characters and the build stopped with `fatal error: opening dependency file ... No such file or directory`. With the clone folder named `f26-t12-ist` the longest path is about 248. If you still get that error (a longer user name or clone folder), move the repository to a shorter path such as `C:\git\ist`.

3. Set `PATCHLEVEL` in `dwm1001_twr/VERSION` for this role (anchor `1`, hub `2`, tag `3`), then click **Generate and Build** (**Pristine Build** for an existing configuration). In the build log, check the CMake line `dwm1001_twr role: hub` (or `anchor`, `tag`), and the `FLASH:` line: the tag and the hub, the largest images, use about 91% of their slot (the hub's RAM is at 96%).
4. Repeat for the other two roles, changing `PATCHLEVEL` before each build. All three build configurations read the same `VERSION` file, so build one role at a time, and do not rebuild a role after you changed `PATCHLEVEL` for another one. **Do not click Flash.** Sysbuild always includes the fleet layer; never add `-DFLEET=OFF` to these configurations, or the boards lose OTA.

After changing `VERSION`, use **Pristine Build** so the new version reaches the image. Never change the role of an existing configuration; add a new one, so each build folder holds exactly one role.

### Collect the files for nRF Cloud

Copy the builds to `dwm1001_twr\dist` under labelled names, without rebuilding. In a PowerShell terminal at the repository root:

```powershell
$env:TWR_COLLECT_ONLY=1
tools\build_twr.cmd
```

(cmd: `set TWR_COLLECT_ONLY=1`.) Collect-only reads each image's version from its own build folder, so the three files get the three role versions. Do **not** leave out the first line here: without it, `tools\build_twr.cmd` rebuilds all three roles from the one `VERSION` file, so all three get the same patch level. To build a role from the command line, set `PATCHLEVEL` first and name the role: `tools\build_twr.cmd tag`.

| Role | OTA image (Part 4 payload) | Symbol file (Part 4) |
| --- | --- | --- |
| hub | `dwm1001_twr\dist\ist-hub-v1.X.2.signed.bin` | `dwm1001_twr\dist\ist-hub-v1.X.2.elf` |
| anchor | `dwm1001_twr\dist\ist-anchor-v1.X.1.signed.bin` | `dwm1001_twr\dist\ist-anchor-v1.X.1.elf` |
| tag | `dwm1001_twr\dist\ist-tag-v1.X.3.signed.bin` | `dwm1001_twr\dist\ist-tag-v1.X.3.elf` |

The version in each name is the one that image reports. Check the table `build_twr` prints: a role with the wrong patch level was built with another role's `PATCHLEVEL` and must be built again.

#### Payload paths in the build folders

`tools\build_twr.cmd` copies the files above from each role's build folder. The originals are listed below, with the `dfu_application.zip` that Part 4 mentions as the alternative payload format. Every build overwrites these files and their names carry no role or version, so upload the labelled copies in `dist` when you can.

| Role | Signed OTA image | Symbol file | DFU zip (alternative payload) |
| --- | --- | --- | --- |
| hub | `dwm1001_twr\build_hub\dwm1001_twr\zephyr\zephyr.signed.bin` | `dwm1001_twr\build_hub\dwm1001_twr\zephyr\zephyr.elf` | `dwm1001_twr\build_hub\dfu_application.zip` |
| anchor | `dwm1001_twr\build_anchor\dwm1001_twr\zephyr\zephyr.signed.bin` | `dwm1001_twr\build_anchor\dwm1001_twr\zephyr\zephyr.elf` | `dwm1001_twr\build_anchor\dfu_application.zip` |
| tag | `dwm1001_twr\build_tag\dwm1001_twr\zephyr\zephyr.signed.bin` | `dwm1001_twr\build_tag\dwm1001_twr\zephyr\zephyr.elf` | `dwm1001_twr\build_tag\dfu_application.zip` |

All paths are relative to the repository root. Never upload `zephyr.bin` from the same folder: it is not signed, and MCUboot rejects it.

## Part 4: Install the builds through nRF Cloud (Memfault)

The Part 3 images reach the boards as nRF Cloud OTA releases, one per role. A board is offered a release only when the release's Software Type, Hardware Version and Software Version match what the board reports and the release is activated for the board's cohort. On overAir every board reports the same Software Type (`ist`), so for the first install the **cohort is what separates the roles**: there is one cohort per role (`hubs`, `anchors`, `tags`), each role's release holds only that role's payload, and it is activated for that role's cohort only. After the first install each board reports its role's Software Type, and later releases match both. nRF Connect Device Manager on a phone does the transfer: it asks nRF Cloud on the board's behalf, downloads the image and uploads it over Bluetooth, and MCUboot then verifies and swaps it.

&#91;embedded content: cloud OTA path · 4 stages, diagnostics back\]

An image only reaches a board when someone connects a phone to it; the dashed line is how nRF Cloud learns the new version afterwards.

**Sources and limits.** Menu and button names come from the Memfault and nRF Cloud documentation (nRF Cloud's device management runs on Memfault), read on 2026-11-13; see *Sources* at the end. The nRF Cloud layout may name a menu slightly differently. None of these steps has been tried against this project yet.

### 4.1 What the boards and images report

| Running on the board | Software Type | Hardware Version | Software Version |
| --- | --- | --- | --- |
| overAir from Part 2 | `ist` | `dwm1001c-rev1` | `1.1.0` (`overAir/VERSION`) |
| Anchor image from Part 3 | `ist-anchor` | `dwm1001c-rev1` | `1.X.1` |
| Hub image from Part 3 | `ist-hub` | `dwm1001c-rev1` | `1.X.2` |
| Tag image from Part 3 | `ist-tag` | `dwm1001c-rev1` | `1.X.3` |

A board on overAir does not report a role; nRF Cloud knows it only from the board's cohort. A board running a role image reports the role in its Software Type, and the patch level of the version says the same. `make_nrfcloud_csv.ps1` prints all of this per port, for example `COM8: 1dd877a33515cdf3  ist-hub 1.6.2  dwm1001c-rev1` for a hub, or `ist 1.1.0` for a board still on overAir (the script marks that line `<- no role`, which is expected before the first install).

The Hardware Version is `dwm1001c-rev1`, set in the firmware. It is **not** the Zephyr board name (`decawave_dwm1001_dev`), which Nordic's generic guides tell you to use. `fleet_info` on a board's serial port prints all three values, and the board's page under **Fleet → Devices** shows what nRF Cloud last received.

### 4.2 Bring the boards into the project and put them in their cohorts

1. On the phone, open **nRF Connect Device Manager** and connect to a board. All of them advertise as `overAir` now; power them one at a time, or compare the serial with the board's label.
2. Open **Diagnostics**. The app relays the board's queued data to nRF Cloud. If nothing is queued, type `fleet_heartbeat` on the board's serial port and reopen Diagnostics.
3. In nRF Cloud, open **Fleet → Devices** and find the board by its hardware ID. Its page should show Software Type `ist` and version 1.1.0. To add all boards at once, or if one does not appear, upload nrfcloud\_devices.csv (from Part 2.4) with **Fleet → Devices → Create Devices using CSV** (`device_serial` = the hardware ID, `hardware_version` = `dwm1001c-rev1`) and repeat step 2.
4. Repeat for every board.
5. Under **Cohorts**, create three cohorts: `hubs`, `anchors` and `tags`.
6. Move each board into its role's cohort from its device page (or select several boards in **Fleet → Devices** and move them together), using the hardware IDs you noted in Part 2.4. Each board is in exactly one cohort; new boards land in **default**, which gets no role release, so a board left there is never offered anything.
7. Check each cohort's page: `hubs` must hold exactly one board.
8. To try a release on one board first, create a test cohort per role (for example `tags-test`), move that board into it, and activate the release there before the role's main cohort (4.5).
9. While setting up, turn on **Server-Side Developer Mode** on each board's device page. A device may check for a release at most 100 times per 24 hours, and developer mode lifts that limit.

### 4.3 Upload the symbol files

Open **Software → Symbol Files** and upload, for this exact version:

- the overAir `.elf`: `overAir\build\overAir\zephyr\zephyr.elf` (decodes crashes and metrics from overAir)
- each role image's `.elf` from Part 3: `dwm1001_twr\dist\ist-anchor-v1.X.1.elf`, `ist-hub-v1.X.2.elf` and `ist-tag-v1.X.3.elf`. Each role has its own version, so each `.elf` is matched to its own role's version.

Without them, coredumps and metrics from that version do not decode.

### 4.4 Create one release per role, with one payload each

1. In the sidebar, open **OTA Releases** (in some layouts **Software → Releases**) and click **Create Release** (top right).
2. On the **Full release** tab, fill in:

| Field | Value |
| --- | --- |
| Software Version | the role's version, exactly as in its `dist` file name: anchor `1.X.1`, hub `1.X.2`, tag `1.X.3` |
| Software Type | what the boards in the cohort report **now**: `ist` for the first install on boards running overAir; the role's type (`ist-anchor`, `ist-hub`, `ist-tag`) for every later release |
| Release notes / name | the role, e.g. `tag 1.X.3` |
| Hardware Version | `dwm1001c-rev1` |
| Must-pass-through | leave off |

3. Save. nRF Cloud opens the release's page on its **Activation** tab.
4. Click **Add OTA payload**, enter Hardware Version `dwm1001c-rev1` (and the release's Software Type, if asked), select the `.signed.bin` whose role and version match this release (for example `ist-tag-v1.X.3.signed.bin` for release `1.X.3`) and click **Add**. Add **only this one payload**: a release is offered whole to the cohorts it is activated for, so a second role's payload in the same release would reach the wrong boards.
5. Repeat steps 1–4 for the other roles: three releases, each with one payload.

The three first-install releases share Software Type `ist` and the Hardware Version; the patch level of the version tells them apart (`.1` anchor, `.2` hub, `.3` tag). Later releases each have their role's Software Type as well.

The `.signed.bin` is what this repository's tools produce. Nordic's Bluetooth quickstart uploads the build's `dfu_application.zip` instead (for example `dwm1001_twr\build_hub\dfu_application.zip`); if the `.bin` is rejected, or Device Manager fails to install it, try the zip.

### 4.5 Activate each release for its role's cohort only

1. On each release's page, click **Activate** (or **Create activation**) in the top right.
2. Pick the cohort of that release's role: `1.X.1` for `anchors`, `1.X.2` for `hubs`, `1.X.3` for `tags` (or the role's test cohort first). Never activate a role release for `default` or for another role's cohort: for the first install every board reports the same Software Type (`ist`), so the cohort is the only thing that keeps a hub image off a tag.
3. Pick **Normal**, which makes it available to every board in the cohort at once. **Staged Rollout** offers it to a percentage of them, which only matters for a larger fleet.
4. Click **Activate** to confirm. If the cohort requires approval, a teammate on the approving team must approve the request first.

### 4.6 Install on each board from Device Manager

Activating does not push anything; each board updates when a phone connects to it and checks.

1. In Device Manager, connect to the board (`overAir`; check the label or serial).
2. Open the **Image** tab and tap **Check for Updates**. The app asks nRF Cloud using the board's serial, Software Type, Hardware Version and current version; nRF Cloud answers with the release activated for the board's cohort.
3. When **OTA Update Available** appears, tap **Download**, then **Start**.
4. Choose **Test and Confirm**. The board tries the new image once and the app confirms it after it boots, so MCUboot can still revert an image that does not start. Nordic's quickstart uses **Confirm Only**, which skips that safety net.
5. Wait for the upload (about 30–90 s for \~190 KB) and the reset. The LEDs are dark while MCUboot swaps the slots.
6. The board now advertises as `ist-hub`, `ist-anchor` or `ist-tag`, matching its cohort, and reports the same name as its Software Type. Connect to it and tap **Check for Updates** again; the app should report that it is up to date.
7. Repeat for every board.

The PC can do the same without the phone: in `host\build\istgui.exe`, **Firmware update ...** (top right), pick the board, choose **nRF Cloud**, **Check nRF Cloud**, then **Start update** with **Test and Confirm**; or `host\build\istcal.exe ota --device <board> --cloud`. See [host/README.md](../../host/README.md#firmware-update-ota).

### 4.7 Check each board

- On the serial console, the boot banner shows the role and version, followed by the identity line:

```text
*** ist hub v1.X.2 ***
@I 6b36 1dd877a33515cdf3 40584058 16445 1500 0 hub 4
```

- The `@I` fields are: UWB address (taken from the hardware ID, so no board needs configuring), hardware ID (the nRF Cloud device serial), factory antenna-delay word from the DW1000 OTP, antenna delay in use, reply delay (UWB µs, the first response slot), calibration ID (0 = not calibrated), role, protocol version (4 since dwm1001\_twr 1.6). `uwb id` prints the line again.
- `fleet_info` prints `software: ist-hub 1.X.2` on the hub (`ist-anchor 1.X.1` on an anchor, `ist-tag 1.X.3` on a tag); the boot banner and the `@I` line show the role too.
- In Device Manager, open **Diagnostics** so the board uploads a heartbeat. Its page under **Fleet → Devices** then shows its role's Software Type and version, and the cohort's page shows how many boards run each version. A board whose Software Type does not match its cohort (`ist-tag` in `anchors`) runs the wrong role.

The boards are now ready for calibration and tracking: [`dwm1001_twr/README.md`, *Testing with three boards*](../../dwm1001_twr/README.md#testing-with-three-boards).

### 4.8 Installing a role image by hand

When a board is not offered its role's release (for example after a role change, 4.9, because the board still reports its old role's Software Type), install it directly: copy the role's `ist-<role>-v1.X.<patch>.signed.bin` to the phone, connect to the board in Device Manager, open **Image**, tap **Select File**, pick the file, tap **Start** and choose **Test and Confirm**. After the reboot it continues from 4.7. Move the board to that role's cohort first; otherwise its next **Check for Updates** offers the release of the cohort it is still in, which may put the old role back.

nRF Cloud can also target one device with a **Release Override** on its device page, but an override bypasses most release protections; the manual upload is simpler for a one-off.

### 4.9 Changing a board's role

A board running a role image reports that role's Software Type, so it is only offered that role's releases. Changing its role takes one manual install, with no cable and no new overAir build:

1. On the board's page under **Fleet → Devices**, move it to the new role's cohort (for example from `tags` to `anchors`). Keep exactly one board in `hubs`.
2. Install the new role's `.signed.bin` by hand as in 4.8 (Device Manager, or `host\build\istcal.exe ota --device <board> --file dwm1001_twr\dist\ist-anchor-v1.X.1.signed.bin`). MCUboot accepts it whatever its version. **Check for Updates** does not offer it, because the board reports the old role's Software Type (`ist-tag`) and the new cohort's releases have the new one (`ist-anchor`).
3. The board now reports the new role's Software Type and is offered that role's later releases in its new cohort.
4. Check the boot banner, `@I` line and `fleet_info` (4.7), then run `scan` on the hub so it picks up the board in its new role. Stored antenna delays survive; an anchor that used to be a tag needs a position (`mode field`).

### 4.10 Later updates

1. Raise `VERSION_MINOR` in `dwm1001_twr/VERSION` (for example 1.5 → 1.6), then repeat Part 3: one Pristine Build per role with its own `PATCHLEVEL`, then collect.
2. Repeat 4.3 to 4.6 with the new versions (`1.6.1`, `1.6.2`, `1.6.3`): one single-payload release per role, with that role's Software Type (`ist-anchor`, `ist-hub`, `ist-tag`), each activated for its own cohort, connecting to `ist-hub`, `ist-anchor` or `ist-tag`. A board still on overAir (a new board) needs a release of Software Type `ist` for its role, as in 4.4.

The hub accepts one Bluetooth connection at a time: disconnect the host program before connecting the phone, and the phone before running the host program. Ranging stops during an upload, because nRF52 flash erases halt the CPU. Stored calibration and positions survive, because they live in the settings partition, outside the image slots.

### 4.11 Fleet monitoring and checkoff

The fleet layer reports health and product data through the same Device Manager link ([`fleet/README.md`](../../fleet/README.md) lists the metrics). No nRF Cloud dashboard for the positions has been set up yet.

#### What is collected

| Requirement | Implementation |
| --- | --- |
| OTA management + version | Existing signed MCUboot/SMP update path plus Memfault MCUmgr metadata (`CONFIG_MEMFAULT_MCUMGR_GRP`) |
| Coredumps | Memfault fatal handler and a persistent 24 KB flash partition |
| Reboot reasons | Memfault's nRF/Zephyr reboot tracking |
| Power status | `power_source`: 0 unknown, 1 external, 2 battery |
| Zephyr defaults | CPU usage, task CPU/stack health, uptime, and BLE connection metrics |
| Critical product data | `tracking_active`, `uwb_range_samples`, `uwb_range_failures`, `last_uwb_range_mm`, motion (`uwb_moving`, `motion_events`), position (`uwb_pos_*`) and calibration (`uwb_ant_delay`, `uwb_cal_id`) |

The OTA demo is USB-powered, so it reports `power_source=1`. When the product gets a battery/power detector, call `fleet_set_power_source(FLEET_POWER_BATTERY)` or `FLEET_POWER_EXTERNAL` from that driver. `dwm1001_twr` already calls `fleet_record_uwb_range_mm()`, `fleet_record_uwb_failure()` and `fleet_set_tracking_active()` from its ranging loop.

#### In-class checkoff

With a serial terminal open at 115200 baud:

```text
fleet_info
fleet_sample 4250
fleet_heartbeat
```

Open Device Manager's Diagnostics page to upload the heartbeat, then verify the device and its `power_source`, `tracking_active`, `uwb_range_samples`, and `last_uwb_range_mm` values in nRF Cloud.

To demonstrate reboot reasons and coredump collection:

```text
fleet_crash
```

The device intentionally faults and reboots. Reconnect Device Manager, open Diagnostics, and verify the reboot event and symbolicated crash under the device timeline / Issues page.

### 4.12 Stopping or rolling back a release

- **Stop it spreading:** on the release page, under **Activation by Cohort**, click **Abort** next to the activation and confirm. Boards that already updated stay on the new version. Each role has its own release, so aborting one role leaves the other cohorts alone.
- **Go back to the old code (recommended):** rebuild the old source with a *higher* minor version and the role's usual patch level (for example the 1.5.3 tag code as 1.7.3), then release that as above.
- **True downgrade:** move the boards to a separate cohort for that role (for example `tags-rollback`), activate the older release of the **same role** there, and turn on **Disable Version Checking** in that cohort's settings. MCUboot itself accepts downgrades.
- **One board, by hand:** upload an older `.signed.bin` directly in Device Manager, as in 4.8. nRF Cloud will offer it the newest active release again on the next check.
- **Delete a release:** abort every activation first, then click **Delete** at the top right of the release page.

### 4.13 nRF Cloud troubleshooting

| Problem | Fix |
| --- | --- |
| **Check for Updates** says the board is up to date, but a release is active | Compare the release's Software Type, Hardware Version and version with `fleet_info` or the device page; a Hardware Version other than `dwm1001c-rev1` is the most common mistake. The Software Type must be `ist` for a board on overAir and the role's type (`ist-hub`, ...) for a board running a role image. Check that the board is in its role's cohort (not `default`), that the role's release is activated for that cohort, and that its version is higher than the board's. After a role change, use 4.8 |
| Some boards are offered the update, others are not | They are in different cohorts; each role's release is activated for its own cohort only. Check that every role's release is activated |
| The same update is offered again after it installed | The release version does not match what the new image reports: a suffix in `EXTRAVERSION`, a build that was not pristine, or a role built with another role's `PATCHLEVEL` |
| A role's file in `dist` has the wrong patch level | It was built after `PATCHLEVEL` was set for another role, or `tools\build_twr.cmd` rebuilt all roles. Set that role's `PATCHLEVEL`, Pristine Build it, collect again |
| Update checks stop working | The board hit 100 checks in 24 hours. Turn on **Server-Side Developer Mode** on its device page |
| A board moved to another role's cohort is offered nothing | Expected: it still reports its old role's Software Type. Install the new role by hand (4.9) |
| A board is not in **Fleet → Devices** | It has never uploaded. Connect in Device Manager and open **Diagnostics** |
| Download works but the upload to the board fails | The payload is not a signed MCUboot image, or was signed with another key. Re-add it as `.signed.bin` (or `dfu_application.zip`), never `zephyr.bin` |
| The phone cannot connect to the hub | The host program holds the hub's only connection. Disconnect it |
| The board runs the wrong role | The board is in the wrong cohort, or a release was activated for the wrong cohort (or for `default`), or holds more than one payload. Move the board to the right cohort and fix the activation; then install its role as in 4.8 (or 4.9) |
| A board in `default` is offered nothing | Expected: no role release is activated for `default`. Move the board to its role's cohort (4.2) |

## Reference: command-line builds

`tools/ncs.cmd` runs any command inside the SDK toolchain, from PowerShell or cmd and from any folder, so every VS Code build in Parts 2 and 3 can also run from a terminal:

```powershell
tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir
```

It uses the `sdk-manager` that ships with nRF Connect for VS Code, so Part 1 is enough. Without VS Code, install [nRF Util](https://www.nordicsemi.com/Products/Development-tools/nRF-Util), then:

```powershell
nrfutil install sdk-manager
nrfutil sdk-manager install v3.4.0
```

Check with `nrfutil sdk-manager list`. It should show `v3.4.0` with both SDK and toolchain `Installed`. The SDK is expected at `C:\ncs\v3.4.0`. If yours is elsewhere, set `ZEPHYR_BASE` to its `zephyr` folder before running `ncs.cmd`. Set `NCS_VERSION` to use a different SDK version.

### All builds

Run from the repository root. `-p always` makes a clean build.

| Build | Command |
| --- | --- |
| overAir, every board (Part 2, also the manual demo) | `tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d overAir\build overAir` |
| dwm1001\_twr, all three roles (Part 3) | `tools\build_twr.cmd` |
| dwm1001\_twr hub | `tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\build_hub dwm1001_twr -- -DCONFIG_TWR_ROLE_HUB=y` |
| dwm1001\_twr anchor | `tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\build_anchor dwm1001_twr -- -DCONFIG_TWR_ROLE_ANCHOR=y` |
| dwm1001\_twr tag | `tools\ncs.cmd west build -p always -b decawave_dwm1001_dev --sysbuild -d dwm1001_twr\build_tag dwm1001_twr -- -DCONFIG_TWR_ROLE_TAG=y` |

These sysbuild builds produce MCUboot plus the signed app. The OTA file is `<build dir>\<project>\zephyr\zephyr.signed.bin`, for example `overAir\build\overAir\zephyr\zephyr.signed.bin`. `tools\build_twr.cmd tag` builds one role; `tools\build_twr.cmd` copies the results to `dwm1001_twr\dist` (Part 3).

**Cable-only development builds** leave out the fleet layer (no MCUboot, OTA or Memfault) and overwrite MCUboot when flashed. Add `-DFLEET=OFF` and use `--no-sysbuild`:

```powershell
tools\ncs.cmd west build -p always --no-sysbuild -b decawave_dwm1001_dev -d dwm1001_twr\b_dev dwm1001_twr -- -DFLEET=OFF -DCONFIG_TWR_ROLE_HUB=y
```

Everything after the second `--` goes to CMake, as with plain `west build`. A board flashed with such a build needs Part 2 again before it takes OTA updates.

### Flashing by cable

Connect one board at a time, then flash from the build folder of the image you want:

```powershell
tools\ncs.cmd west flash -d overAir\build
```

The DWM1001-DEV uses the `jlink` runner by default.

### Without the wrapper

`ncs.cmd` does two things you can do by hand:

1. It sets `ZEPHYR_BASE=C:\ncs\v3.4.0\zephyr`. This repository is not inside the SDK's west workspace, so without it `west` says `unknown command "build"; do you need to run this inside a workspace?`.
2. It runs `nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 -- <command>`.

For an interactive shell instead, use the **nRF Connect terminal** in VS Code, or run `nrfutil sdk-manager toolchain launch --ncs-version v3.4.0 --terminal`, then set `ZEPHYR_BASE` in that window before running `west`.

## Reference: the components

Each component's reference lives next to its code, and this guide does not repeat it:

| Topic | Reference |
| --- | --- |
| The fleet layer: OTA and Memfault, device identity, board layer, calibration storage, flash budget, development builds without fleet | [`fleet/README.md`](../../fleet/README.md) |
| overAir: the flash layout and the update sequence MCUboot follows, the manual OTA demo with the version LEDs, overAir troubleshooting | [`overAir/README.md`](../../overAir/README.md) |
| dwm1001_twr: roles, how a measurement works, the hub's commands and result lines, low power, motion gating, target placement, testing with three boards, implementation notes | [`dwm1001_twr/README.md`](../../dwm1001_twr/README.md) |
| The PC program (`istcal`, `istgui`): calibration, tracking, scenes, firmware updates from the PC | [`host/README.md`](../../host/README.md) |
| Step-by-step tests of the whole system | [`docs/testing/test-guide.md`](../testing/test-guide.md) |

## Mounting a tag: the index mark

A tag carries four LEDs in a column, and a stagehand in a dark changeover reads them to
push a piece onto its mark (host side: [`host/README.md`, *Scenes and target placement*](../../host/README.md#scenes-and-target-placement)).
Two of the four LEDs are red, so the LEDs of the two axes are told apart by **where they
sit in the column, not by colour**. A board read upside down sends a backdrop the wrong
way across the stage. So this is a build requirement, not a nicety:

- **Put a physical index mark on the enclosure's upstage end**: heat-shrink, a paint
  pen, a notch, whatever the build uses, that can be found by touch or in the dark. The
  upstage end is the end that points upstage when the tag is mounted on its piece the
  right way up.
- **Print the legend relative to that mark**, on the enclosure beside the LEDs, never
  relative to "the top of the board".
- If the LEDs end up behind a window, a diffuser with the four positions ruled on it does
  the same job better.
- Mount the tag with the mark toward upstage on every piece, so everyone reads every tag
  the same way. The host's x direction is whichever way the x anchor was put in `field`,
  so put the x anchor on the stage's upstage axis (the window also has editable labels
  for the four directions, which change the words only).

The legend to print, by LED (`led0` to `led3` as the firmware names them):

| LED | Colour | Lit means |
| --- | --- | --- |
| `led0` | red | push downstage |
| `led1` | green | push upstage |
| `led2` | red | push stage right |
| `led3` | blue | push stage left |

**Do not print it yet.** Which physical LED (D9 to D12) each of the four drives, which
end of the column is which, and so where the index mark belongs, have not been checked on
a board; that is the first thing the bench checklist in
[`dwm1001_twr/README.md`](../../dwm1001_twr/README.md#bench-checklist-target-placement-not-yet-run)
settles. The pairs are `led0` with `led1` (downstage and upstage) and `led2` with `led3`
(stage right and left); one LED of a pair is lit at a time, and a pair that is dark is
on its mark.

What the LEDs do, so it can be recognised in the dark:

| What you see | Meaning |
| --- | --- |
| One LED blinking, 2 s period | Push that way: far from the mark on that axis |
| One LED blinking, 600 ms period | Push that way: closer |
| One LED blinking, 300 ms period | Push that way: nearly there |
| A pair dark | That axis is on the mark. Work one axis to dark, then the other |
| Both pairs dark | On the mark |
| **All four LEDs together, a short pip once a second** | The host has no trusted position for this tag (for example the piece blocks an anchor). Not "on the mark": do not read dark as success while the pip is showing |
| One short green flash | The mark was just recorded (record mode) |
| Everything dark while the piece is wrong | No guidance is arriving: the host is stopped, the link is lost, or the tag has no mark in the scene. A tag goes dark by itself 2.5 s after the last byte |

All blinking is 50% duty except the pip (100 ms on, 900 ms off). The rates have not been
judged on a board either.

## Troubleshooting

Build and flashing problems are below. Bluetooth OTA problems are in [`overAir/README.md`, *Troubleshooting*](../../overAir/README.md#troubleshooting), and nRF Cloud release problems in *Part 4 → 4.13*.

| Symptom | Fix |
| --- | --- |
| `fleet: no board layer for '...'` | The build uses a board target without a `fleet/boards/<board>.overlay`. Use `decawave_dwm1001_dev`, or add a board layer for the new board ([`fleet/README.md`, *Board layer*](../../fleet/README.md#board-layer)) |
| `dwm1001_twr: no 'uwb0' devicetree alias` | The board target has no `dwm1001_twr/boards/<board>.overlay`. Use `decawave_dwm1001_dev`, or add an overlay with the `uwb0` alias for the new board |
| Hub image overflows `FLASH` | Build the hub with `-DCONFIG_TWR_HUB_BLE=n` as well, and connect the PC to the hub over USB |
| `UWB unavailable (...)` at boot | The DW1000 did not come up. The board still runs Bluetooth and OTA. Power-cycle it |
| Many `@F ... 2` (no response) | Responses miss their slots. Raise the timing: `uwb timing 2500 1500 1500` |
| `@W dropped` lines during `track` | The link is slower than the results (UART: about 11 KB/s). Track fewer tags, or use a longer period (`uwb timing 1500 1000 1000 200`) |
| VS Code build configuration form has no `decawave_dwm1001_dev` | Switch the board filter in the form to show all boards, not only Nordic kits |
| Board missing from **CONNECTED DEVICES**, or **Flash** cannot find J-Link | Install SEGGER J-Link Software, make sure `JLink.exe` is on your `PATH`, and replug the USB cable |
| `fleet_info` on overAir shows a Software Type other than `ist` | The overAir build carried an `-DoverAir_FLEET_SOFTWARE_TYPE` argument. Remove it, do a Pristine Build and flash again; otherwise nRF Cloud does not offer the board the first-install (`ist`) release. (A role image reports `ist-hub`, `ist-anchor` or `ist-tag`, which is correct) |
| `nrfutil sdk-manager not found` | `nrfutil install sdk-manager`, or install nRF Connect for VS Code |
| `no nRF Connect SDK at ...` | `nrfutil sdk-manager install v3.4.0`, or set `ZEPHYR_BASE` |
| `unknown command "build"` | `west` was run outside the wrapper without `ZEPHYR_BASE` |
| `No such file or directory` while linking, under a long build path | Windows path-length limit: keep build folders short and inside the repository |
| Python errors such as `class must define a '_type_' attribute` | Another Python (for example Git Bash's) is mixed in. Run the build from PowerShell or cmd through `ncs.cmd`, not from Git Bash |

## Sources

- [Nordic Bluetooth Quickstart (nRF52/nRF53/nRF54 Series)](https://docs.memfault.com/docs/mcu/quickstart-nrf5x-ncs), Memfault docs: release, payload, activation and Device Manager steps for Bluetooth boards
- [Over-the-Air Updates (OTA)](https://docs.memfault.com/docs/platform/ota), Memfault docs: releases, cohorts, staged rollout, abort, downgrades, release overrides, version rules
- [New FOTA experience on nRF Cloud](https://docs.memfault.com/docs/nrfcloud/fota-transition), Memfault docs: the three matching fields, check limit, developer mode, troubleshooting
