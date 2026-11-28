# host – identify, calibrate and track from the PC (istcal)

The ist project builds small tracked tags for the stage: fixed to a prop, a tag
reports where the prop stands, so its placement can be checked during rehearsals
or a live show without visible spike tape on the floor.

`istcal` (`host\build\istcal.exe`) is the PC side of that system. It connects to the hub board, normally
**wirelessly over Bluetooth**, tells it which mode to run, shows what the hub
reports on the command line, and does all the math the boards leave out: antenna
delays, the positions of the fixed boards, and the positions of the tags.

| Board | Count | Job |
| --- | --- | --- |
| **hub** | 1 | Fixed board at the origin. Takes commands from the PC, runs the radio exchanges, forwards the raw ranges. |
| **anchor** | 1 or more | Fixed board. Ranges when the hub asks. |
| **tag** | 1 or more | The tracked board. |

All three run the `dwm1001_twr` firmware ([`../dwm1001_twr`](../dwm1001_twr/README.md)).
The hub, the anchors and the tags need version **1.4.0** or later, and **1.5** for the
low power switches ([Low power](#low-power-anchors-and-tags)) and **1.6** for scenes and
guidance ([Scenes and target placement](#scenes-and-target-placement)).

## Dimensions: one per anchor

The hub and the anchors are the fixed boards. The smallest system is one hub, one
anchor and one tag, which calibrates and tracks along a line. Each further anchor
adds a dimension, up to three.

| Fixed boards | Calibrates and tracks in | Frame |
| --- | --- | --- |
| hub + 1 anchor | **1D**: position along the hub–anchor line | hub at 0, anchor on +x |
| hub + 2 anchors | **2D**: position in a plane | second anchor on the +y side |
| hub + 3 anchors | **3D**: position in space | third anchor above the plane of the first three boards |
| hub + 4 or more | 3D, with spare ranges | as above |

`--dim` forces a lower number, for example `--dim 2` when four fixed boards hang at
the same height and cannot tell up from down.

In every case a tag is ranged by one more board than there are dimensions, so each
fix has one spare range, which shows up as the fit error.

## Setup

`istcal` is a C++20 program with no dependencies beyond the operating system:
Bluetooth goes through the Windows Runtime (Windows 10 or later), USB through the
Win32 serial API. `istgui`, its window (see *The window* below), adds
[Dear ImGui](https://github.com/ocornut/imgui), which CMake downloads at the first
build (pinned to v1.91.9b and checked by hash; `-DIST_IMGUI_DIR=...` uses a local
copy instead, `-DIST_GUI=OFF` skips the window). Both need the **Visual Studio
2022 Build Tools** with the C++ workload, plus CMake and Ninja:

```powershell
winget install Microsoft.VisualStudio.2022.BuildTools --override "--passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
```

Build it, and run the tests, from any PowerShell or cmd prompt (`build.cmd` sets up
the Visual Studio environment itself):

```powershell
host\build.cmd test
```

```powershell
host\build\istcal.exe --help
```

```powershell
host\build\istgui.exe
```

Both programs are for Windows 10 or later and build with MSVC only (CMake stops with
any other compiler): Bluetooth and HTTPS go through WinRT, USB through the Win32 serial
API and the window through Win32 and Direct3D 11.

## The window: istgui

`istgui` runs the same commands as `istcal`, on one connection, with buttons and a
map. The terminal program is unchanged, and the window has the same console built
in.

```powershell
host\build\istgui.exe                     # pick the link in the window
host\build\istgui.exe --ble               # connect to ist-hub at start
host\build\istgui.exe --sim 2,1 --demo    # no hardware: field calibration, then tracking
```

| Area | What it does |
| --- | --- |
| Top bar | The link (Bluetooth name or address, USB port, or the simulator), Connect/Disconnect, the hub's mode, the running command and **Stop** (Ctrl+C in the terminal); at the right, **Firmware update ...** (see [Firmware update (OTA)](#firmware-update-ota)) |
| Left | **Low power** (anchors and tags on or off, the anchors' re-sync time, **Read from hub**), **Track** with its options (`--cal on/off/both`, time, tag height, filter, `--push`, tape-measured `--anchor` positions), **Scan / Status / Idle**, **Send heartbeat to nRF Cloud**, **bench** calibration with a position table per board, **field** calibration (mirror conventions, heights, dry run), **range check** (`ring`), and a field for any further options |
| Map | The hub, anchors and tags in an **isometric** view: hub at the origin, x and y on the floor grid, z up, each board on a stem over its floor shadow. Drag to pan, wheel to zoom, **Turn left/right** in quarter turns (it stays isometric), **Fit**. Tags leave a trail; *ranges* draws each tag's ranges as circles around the fixed boards (always, when they have no positions); *uncorrected* adds the position without the calibration corrections (`--cal both`). Hover a board for its details, click it to select it in the device list |
| Scenes (left) | The **Record / Track** switch, the scene list with New, Rename and Delete, a row per tag with its mark, its tolerance (editable), its offset, a tick when it is on the mark, **Capture** and **Clear**, and the four direction labels. The map draws the selected scene (see [Scenes and target placement](#scenes-and-target-placement)) |
| Console | Everything `istcal` prints, and an `ist>` line that takes exactly what `istcal console` takes (Up/Down for history). Every button shows the command line it ran, so the terminal equivalent is always in view |
| Devices | Every hub and anchor this PC has identified (tick *tags too* for the tags), whether or not it is on now, with its **status** and **power status**. Select one for its hardware ID, address, firmware, antenna delay, stored position and sightings, and to **name** it or forget it |
| Tags | Each tag's latest position, fix method and age |

**Pane sizes.** Drag the bars between the panes to resize them: the left and right columns
sideways, the console and the tag table up or down. The mouse cursor changes over a bar;
double-click a bar to put that split back to its default. Each pane keeps a minimum size, and
the split lasts until the window is closed.

Every button runs a console line, so the window writes the same `cal_out\` folders
(`raw.log`, CSV and JSON) as the terminal.

### Building the window

`istgui` is built by the same command as `istcal`; nothing extra to install on
Windows. From the repository root, in a plain PowerShell or cmd prompt:

```powershell
host\build.cmd test
```

1. `build.cmd` finds Visual Studio 2022 (or its Build Tools) through `vswhere` and
   sets up its environment, so no Developer Prompt is needed.
2. The first run configures CMake (Ninja, Release) into `host\build\` and downloads
   Dear ImGui v1.91.9b into `host\build\_deps\` (checked by SHA-256). This needs
   internet access once. Offline, point CMake at a local copy instead:
   `cmake -S host -B host\build -G Ninja -DIST_IMGUI_DIR=C:\src\imgui`.
3. It builds `host\build\istcal.exe`, `host\build\istgui.exe` and
   `host\build\ist_tests.exe`, then (with `test`) runs the tests, which include
   the window's controller against the simulator. Expect `197 passed, 0 failed`.

Later runs only rebuild what changed. To start over, delete `host\build\`.
`-DIST_GUI=OFF` builds only the terminal program.

From WSL, call the same script through Windows: `cmd.exe /c "host\build.cmd test"`.

### Starting the window

```powershell
host\build\istgui.exe [--ble [NAME] | --port PORT | --sim ANCHORS,TAGS] [--out DIR] [--demo]
```

| Option | Effect |
| --- | --- |
| *(none)* | Opens unconnected; pick the link in the top bar |
| `--ble [NAME]` | Connect over Bluetooth at start (default `ist-hub`, or a name or address) |
| `--port COM7` | Connect over USB at start |
| `--sim 2,1` | Connect to the simulated hub at start (anchors, tags) |
| `--out DIR` | Output folder (default `cal_out`, shared with `istcal`; relative to the folder it was started from) |
| `--demo` | After connecting: a field calibration, then tracking |
| `--screenshot FILE [--after S]` | Save the window as a `.bmp` after S seconds (default 6) and quit; for documentation and checks |
| `--help` | Usage (printed in the terminal it was started from, otherwise a message box) |

`istgui.exe` can also be started by double-clicking it; it then writes `cal_out\`
next to the working folder Explorer gives it (`host\build\`). Start it from the
repository root to share `cal_out\` with `istcal`.

### Using the window, step by step

Try it first without boards: `host\build\istgui.exe --sim 2,1 --demo` shows a
simulated 2D system calibrating and then tracking a tag.

With the boards:

1. **Power the hub, anchors and tags.** Only the hub must be in Bluetooth range of
   the PC; disconnect any phone from it first.
2. **Connect.** In the top bar choose *Bluetooth* (name `ist-hub`), *USB* (pick the
   port, or leave it empty to search; *Refresh ports* lists them again) or
   *Simulator* (`anchors,tags`), and press **Connect**. The green dot and the
   text beside it show what you are connected to; the hub's mode follows.
3. **Scan.** *Hub ▸ Scan* identifies the boards. They appear in **Devices** (tick
   *tags too* for tags) and the line under the buttons says how many anchors and
   tags there are and the dimension that gives. Select a device to see its details
   and give it a name (**Save name**); names work in every field that takes a
   board name.
4. **Bench calibration** (once per set of boards). Open *Bench calibration
   (antenna delays)* and follow the numbered steps there (also in [bench](#bench)):
   boards flat along a tape in a zig-zag, each board ticked with its mark
   (*along*) and its offset to the left (*left*, 0 or 0.5). Then **Run bench
   calibration**. Tick *dry run* to solve without storing. *Clear stored delays*
   undoes it.
5. **Field calibration** (each time the hub or anchors are set up or moved). Open
   *Field calibration (anchor positions)*. Leave *flat* selected if the hub and
   anchors lie in one plane. Pick the **anchor on +x** and the **y anchor** (any
   other anchor, off the line from the hub to the x anchor), and say whether the y
   anchor is on the **+y (left)** or **-y (right)** side, seen from the hub facing
   the x anchor. Press **Run field calibration**. The map redraws with the solved
   layout. Choose *3D* only for anchors at different heights.
6. **Track.** Choose the calibration corrections (*on*, *off*, or *both* to see
   what the calibration is worth), a duration (0 runs until **Stop**), and the tag
   height, then press **Track**. Tags move on the map with a trail, and the
   **Tags** table lists each position, fix method and age. Without a field
   calibration, tick *tape-measured fixed-board positions* and enter them, or the
   map shows range circles only.
7. **Stop** (left panel or top bar) ends the running command, like Ctrl+C in the
   terminal. *Hub ▸ Idle* also stops the hub's mode.

*Hub ▸ Send heartbeat to nRF Cloud* runs [`heartbeat`](#heartbeat-memfault-heartbeat-to-nrf-cloud):
the hub captures a Memfault heartbeat now and, over Bluetooth, the window uploads
it to nRF Cloud. The console shows each step and where the chunks were kept.

While a command runs, the other buttons wait for it. *Range check* ranges every
pair without solving, to check line of sight. *Output* shows the folder the last
run wrote to.

**The map.** Drag to pan, scroll to zoom (around the mouse pointer), **Turn
left/right** to rotate a quarter turn, **Fit** to frame all boards. *ranges* draws
each tag's ranges as circles around the fixed boards, *uncorrected* adds the
position without the calibration corrections, *Clear trails* starts the trails
again. Hover a board for its details; click it to select it in **Devices**.

**The console** at the bottom takes everything `istcal console` takes: this
program's commands (`track --cal both --seconds 30`, `field --dry-run`, ...) and
raw hub commands (`mode`, `timing ...`), with Up/Down for history. Each button
prints the command line it ran, so whatever you do in the window can be repeated
with `istcal`. *Show every hub line (verbose)* shows the raw `@` lines; **Copy**
puts the console on the clipboard.

### Devices, names and power status

Every scan, from either program, adds the boards it finds to
`cal_out\devices.json`, keyed by hardware ID, so a board stays in the list when it
is off. A name you give a board works wherever a board name is taken
(`--pos stage-left=2.0`, `--anchor`, `--boards`, ...), except inside `--dist A-B=M`,
which splits on `-`: there use the roster name.

```powershell
host\build\istcal.exe devices                                  # the list (no hub needed)
host\build\istcal.exe devices --name anchor1=stage-left        # name one (anchor1= removes it)
host\build\istcal.exe devices --forget 612e7696                # by name, address or hardware ID
host\build\istcal.exe devices --gating tag1=on                 # motion gating for a tag (all=on|off: every tag)
```

| Status | Meaning |
| --- | --- |
| online (green) | The hub: the link is up. Anchors and tags: heard (a scan answer or a range) in the last 30 s |
| identified (yellow) | Answered the last scan, quiet since |
| offline (grey) | Not in the last scan, or not connected |

Power status: the boards do not report a battery level or supply voltage over
UWB, so the host cannot show one. What it shows is the power source of the
board's role (hub and anchors external, tags battery; the firmware reports the
same to Memfault as `power_source`) together with the status above: *External -
on (heard 2 s ago)*, *External - on at the last scan*, *External - off or out of
range*.

### Motion gating (tags)

With motion gating on, a still tag polls once a second instead of ten times
(saves battery) and goes back to full rate as soon as it moves (dwm1001\_twr
MOT-09). Turn it on or off per tag with the **Motion gating** checkbox in the
window's device details, or `devices --gating TAG=on|off` (`all=on|off` for every
tag). The setting is kept in `devices.json`, and only applies while tracking runs.
The firmware turns gating off at every boot, when tracking stops, and when scan,
bench, field or idle starts (MOT-06..08). So `track` sends the hub's
`motion <addr> on|off` each time a tag shows up with a different setting,
including after a tag reboots or when you change the checkbox mid-run.

The hub's reports (`@X <addr> moving|gating 0|1`) appear in the Tags table's
*motion* column and under the checkbox. A tag the hub reports no motion detection
for (no accelerometer, or firmware built with `-DCONFIG_TWR_MOTION=n`) is left
alone, with a warning. A position is stale after 0.5 s; for a still tag with
gating on, after 1.5 s (SRS-03), so its once-a-second updates don't show as stale.

### Low power (anchors and tags)

While tracking, the boards can save power in two ways, both switched by the hub and both
on by default (dwm1001\_twr 1.5 or later):

| Switch | What the boards do |
| --- | --- |
| **Anchors** | The hub sends the anchors a schedule of the tag slots; each anchor keeps its radio asleep and receives only in those slots, re-syncing to the hub every few seconds (default 5 s) instead of receiving all the time |
| **Tags** | Each tag keeps its radio in deep sleep between its polls, instead of idle |

In the window, the **Low power** section has an **On** and an **Off** button per board
type (the hub's current setting is lit), the anchors' re-sync time (sent with
**Anchors On**) and **Read from hub**. In the terminal:

```powershell
host\build\istcal.exe --ble lowpower                                   # show the hub's setting
host\build\istcal.exe --ble lowpower --anchors off                     # anchors receive all the time
host\build\istcal.exe --ble lowpower --anchors on --sync-ms 2000 --tags on
host\build\istcal.exe --ble track --anchor-lp off --tag-lp on          # set it for this run
```

`--sync-ms` (and `track --anchor-sync-ms`) takes 500 to 600000 ms. The hub keeps the
setting until it restarts (then both are on again). A change while tracking runs (the
window's buttons) reaches the tags at their next poll and the anchors at their next
re-sync; a new re-sync time waits for the next tracking session. `track` prints each
board's state as the hub reports it (`@Y` lines): an anchor *receiving only in the hub's
windows* or *receiving all the time*, a tag *radio asleep between polls* or *radio idle*.
The device details in the window show the same, with a synced anchor's window and poll
counts and its clock drift. An anchor built without anchor low power
(`CONFIG_TWR_LP_ANCHOR_SYNC=n`), or with older firmware, keeps receiving all the time,
and tracking works as before. A hub without the `lp` command (before 1.5) gets a warning
and no switches.

#### Idle sleep between sessions (dwm1001\_twr 1.7)

When tracking stops (**Stop** in the window, Ctrl+C, or the end of `--seconds`), the hub
puts every identified anchor and tag to sleep. A sleeping board keeps its radio in deep
sleep and listens for the hub for 2 ms once per interval (default 1000 ms). The next scan
(which **Track** starts with), mode, `pair`, `ring`, `setcal`, `setpos` or `motion` first
sends a wake-up that lasts a little longer than one interval, so pressing **Track** takes
up to one interval longer. The hub prints `@Y <addr> asleep 1` and `@Y sleep <acked>
<listed>` when the boards go to sleep, and `@Y wake <ms left>` every second, then
`@Y wake done`, while it wakes them. The board list shows *asleep* for those boards.
The hub keeps a record in flash that it put boards to sleep, so it still wakes them after
a restart. If boards that were asleep do not answer anyway (another hub, for example),
`scan` and `track` send a wake-up themselves and scan once more. Expected average draw while asleep: about 1.5 mA at 1 s, against about 130 mA
when receiving all the time (an estimate; nothing has been measured yet).

The window's **Low power** section has an **Idle sleep** row (On/Off) and the
*idle listen interval (ms)* (sent with **Idle sleep On**). In the terminal:

```powershell
host\build\istcal.exe --ble lowpower --idle off                 # boards keep listening after tracking
host\build\istcal.exe --ble lowpower --idle on --idle-ms 2000   # listen every 2 s (100-10000)
host\build\istcal.exe --ble sleep                               # put the boards to sleep now
host\build\istcal.exe --ble wake                                # wake them now
```

Unlike the other switches, the hub stores the idle setting in flash. A board with
firmware older than 1.7 never confirms the sleep, so it keeps listening and is not shown
as asleep. If a board that was asleep does not answer the scan after the wake-up, `scan`
and `track` name it.

### Connecting

| Option | Link |
| --- | --- |
| `--ble` | Bluetooth, to the board advertising as `ist-hub`. `--ble NAME` or `--ble AA:BB:CC:DD:EE:FF` picks another. |
| *(none)* | USB: the hub is found on the J-Link serial ports. `--port COM7` picks one. |
| `--sim 1,1` | No hardware: a simulated hub with 1 anchor and 1 tag, all flat (`2,1` and `3,1` are 2D; `3,1,3d` raises the third anchor, for 3D). |

Bluetooth notes:

- The hub serves one Bluetooth connection at a time and stops advertising while
  connected. Disconnect nRF Connect Device Manager on the phone first.
- No pairing is needed. The link is unauthenticated, like the OTA service it shares
  the connection with: anyone in range can command the hub.
- Only the hub needs to be in Bluetooth range of the PC. Anchors and tags only need
  power; the hub talks to them over UWB.
- If the PC disconnects, the hub stops the mode it was running.

## Quick start: the three-board test setup over Bluetooth

Power the hub, one anchor and one tag. Then open the console, which keeps one
connection and takes commands until `quit`:

```powershell
host\build\istcal.exe --ble console
```

```text
connecting to ist-hub over Bluetooth ...
connected to F3:5A:11:22:33:44 (MTU 247)
3 boards identified:
  name      addr  role    hardware id        delay factory  bench cal  field position (mm)
  hub       3265  hub     c386bbc4cd613e30   16436   16460          -  -
  anchor    17c7  anchor  612e7696a6cecc1b   16436   16460          -  -
  tag       1be7  tag     e4b06ce60741c7a8   16436   16470          -  -
  1 anchor(s), 1 tag(s): calibration and tracking in 1D (a line)

hub mode: idle   (hub firmware reports 1 dimension(s), 1 anchor(s), 1 tag(s))
bench calibration (antenna delays): 0 of 3 boards; not calibrated: hub, anchor, tag
field calibration (anchor positions): none
ist> track
```

Typical session, in the order that makes sense for new boards:

| Type | What happens |
| --- | --- |
| `scan` | The hub identifies the boards in range. |
| `track` | Tracking mode. Before any calibration it shows the ranges only. Ctrl+C stops. |
| `track --anchor anchor=2.0` | Tracking with a tape-measured anchor position instead of a field calibration. |
| `bench --pos hub=0 --pos anchor=1,0.5 --pos tag=2` | Bench calibration mode: antenna delays, boards flat along a tape measure. |
| `field --x-anchor anchor1 --y-anchor anchor2 --side -1` | Field calibration mode: where the hub and anchors are (hub at the origin, anchor1 on +x, anchor2 on the -y side). |
| `track --cal both` | Tracking, each position with and without the calibration corrections. |
| `lowpower --anchors on --tags on` | Low power on the anchors and tags while tracking (on is the hub's default). |
| `mode track` | Anything that is not a command of this program goes to the hub as typed; its raw lines are shown. |
| `verbose on` | Show every line sent to and received from the hub. |
| `quit` | Leave (the hub stops its mode when the connection closes). |

Every command also works on its own, one connection per command:

```powershell
host\build\istcal.exe --ble scan
```

```powershell
host\build\istcal.exe --ble track --seconds 30
```

Rehearse all of it without boards:

```powershell
host\build\istcal.exe --sim 1,1 all --pos hub=0 --pos anchor=4 --pos tag=1.2
```

## Identification comes first

The hub only works with boards it has identified. `scan` makes it broadcast a
discovery frame; every listening anchor and tag answers with its role, hardware ID,
antenna delay and stored position, and the hub keeps that roster until the next
scan or a reboot. A board that is not in it is refused: `@E 1a2b not identified:
scan first`.

`track`, `bench`, `field`, `ring` and `status` scan before they do anything else,
so the roster always matches what is powered and in range, and the PC always
knows each board's current antenna delay. Boards are named `hub`, `anchor` /
`anchor1..` and `tag` / `tag1..` in address order; the names are what `--pos`,
`--anchor`, `--z` and `--order` take.

## The three modes

The hub is in one mode at a time. None of them depends on a board being
calibrated.

| Mode | Command here | Hub command | What the hub does | What the PC does with it |
| --- | --- | --- | --- | --- |
| **tracking** | `track` | `mode track [cycles]` | Every identified tag ranges to the hub and every anchor, once per period (100 ms) | Tag positions |
| **bench calibration** | `bench` | `mode bench [rounds]` | Every identified board ranges every other | Each board's antenna delay |
| **field calibration** | `field` | `mode field [rounds]` | Hub and anchors range each other, then each tag ranges to them | Positions of the hub and anchors |
| idle | `idle` | `mode idle` | Nothing | |

A new mode replaces the running one. Without a count a mode runs until `mode idle`
or `stop`. `mode` alone answers `@M <mode> <dimensions> <anchors> <tags>`.

### track

```powershell
host\build\istcal.exe --ble track
```

Runs until Ctrl+C (`--seconds 30` for a fixed time) and prints each tag's position
once a second (`--every 0` prints every cycle; all of them go to `track.csv`).

```text
tracking mode: tag against hub, anchor, until Ctrl+C
  positions in 1D (a line), with and without the calibration corrections; fixed-board positions from field calibration
      0.0 s  tag    x   3.632 m  | uncorrected x   3.798 m (differs 16.6 cm)  (2 ranges, fix)
      1.0 s  tag    x   3.155 m  | uncorrected x   3.293 m (differs 13.9 cm)  (2 ranges, ekf 1/1)
```

What it shows depends on what is known about the fixed boards:

| State | Result |
| --- | --- |
| No field calibration, no `--anchor` | Ranges only: `tag  hub 1.234 m  anchor 2.345 m`. The radio side of tracking is fully exercised. |
| `--anchor NAME=X[,Y[,Z]]` (metres, repeat per board) | Positions from tape-measured positions. The hub is the origin unless given. |
| Field calibration done | Positions from the solved layout. |

**With or without calibration corrections** (`--cal`):

| `--cal` | Ranges | Fixed-board positions |
| --- | --- | --- |
| `on` (default) | As measured with the boards' stored antenna delays | Field calibration |
| `off` | With the delay corrections taken out again | Field calibration solved from uncorrected ranges |
| `both` | Both, side by side, with the difference | Both |

`off` is what a system that was never bench-calibrated would report, so `both`
shows directly what the calibration is worth. The correction is exact arithmetic
on the PC, so no board is touched:

```text
uncorrected = range + 4.69 mm × ((delay_i − 16436) + (delay_j − 16436))
```

Without a bench calibration there is nothing to take out, and the tool says so.

How a position is computed:

- **1D:** x is the foot of the perpendicular from the tag onto the hub–anchor
  line. It comes from the difference of the squared ranges, so a tag beside the
  line still gets the right x.
- **2D, fixed boards in one level plane** (a flat field layout, or `--anchor`
  positions all at one height): least squares for x, y and the tag's height above
  or below that plane, the height then dropped. Each range is
  √(dx² + dy² + h²), and h² is the same in all of them, so it cancels out between
  the ranges and does not pull x or y. A tag carried 1 m above floor-level boards,
  or hanging below ceiling-level ones, reads the same x and y as it would in the
  plane. `--tag-z` is not used. The height's sign cannot be told, so `track.csv`
  gives it as above the plane. Three boards fit exactly; a fourth adds the check
  the filter needs to reject a blocked range.
- **2D, boards at different heights** (`--layout 3d` with `--dim 2`): least squares
  for x and y with the tag held at height `--tag-z` (and the boards at their `--z`
  heights from the field calibration).
- **3D:** least squares for x, y and z. If the fixed boards lie in one plane, both
  mirror images fit; the one nearer the last fix, or else nearer `--tag-z`, is used.
- A constant-velocity Kalman filter smooths the fixes and, in 2D and 3D, tests each
  range against its prediction, so a blocked path (which reads long) is rejected.
  `--no-ekf` gives independent fixes.
- The position shown (console and window), the one the LEDs steer by and the one a
  mark captures is the mean of the last second of fixes, so a tag standing still does
  not jitter by centimetres. It trails a moving tag by about half the window.
  `--average 0.5` shortens the window, `--average 0` turns it off. A jump of more than
  0.5 m starts the average over, and `track.csv` always has every fix as it came.

Other options: `--tags tag1 tag2` tracks only those; `--push` sends each tag its
position, which it reports to nRF Cloud; `--dim` forces fewer dimensions;
`--anchor-lp on|off`, `--tag-lp on|off` and `--anchor-sync-ms MS` set low power for the
run ([Low power](#low-power-anchors-and-tags)); `--scene NAME` guides each tag to its mark in
that scene (and saves the selection), `--record` starts the run in record mode, `--no-guide`
lights no LEDs ([Scenes and target placement](#scenes-and-target-placement)).

### bench

Antenna delay is a constant per board that makes every range to it read a few
centimetres long or short. It belongs to the board, so it is calibrated once, on a
bench, and stored on the board. Do it before the field step.

**Layout.** One tape measure and every board, in a zig-zag so that no board lies
between two others:

1. Lay a tape on the floor or a long table. Put the hub flat at the 0 mark.
2. Put the other boards flat at marks about 1 m apart (1, 2, 3, ...), every other
   one 0.5 m to the left of the tape, measured square from it.
3. Keep every board the same way up, as they will lie in the field (the delay
   depends a little on how the antenna faces).
4. Give each board's mark and offset: `--pos NAME=ALONG[,LEFT]` in metres.

```
0.5 m left       anchor1                 anchor3
                    :                       :
 tape -hub-------------------anchor2-------------------tag------
       0 m         1 m         2 m         3 m         4 m
```

```powershell
host\build\istcal.exe --ble bench --pos hub=0 --pos anchor1=1,0.5 --pos anchor2=2 --pos anchor3=3,0.5 --pos tag=4
```

**Distances.** The DW1000 reads slightly short on a strong signal (boards close
together) and slightly long on a weak one (far apart). Whatever bias the bench
pairs carry is stored in the delays and added to every range later. The bias is
about zero near −77 dBm, roughly 5 m for these boards
([section 6.9](../docs/research/uwb-calibration-algorithms.md#69-practical-rules-for-any-antenna-delay-session)),
so most pairs should be near that distance.

| Bench | Optimal | Viable | Avoid |
| --- | --- | --- | --- |
| Distance between a pair of boards | 3 – 6 m, centred on about 5 m (in theory, see below) | 0.3 – 10 m: bench calibration has worked on these boards with boards 0.3 – 0.7 m apart | Under 0.3 m. Over 10 m indoors: weak signal, more spread and reflections |
| Height above the floor | 1 m or more (table or boxes) | 0.3 – 1 m, or flat on the floor if the boards will lie on the floor in the field | Next to metal, or with anything between two boards |
| Sideways offset in the zig-zag | 0.5 m | 0.3 m or more | Under 0.3 m: the middle board shadows the outer pair |
| Ranges per pair | 500 – 1000 (`--rounds 250` or more) | 100 or more (`--rounds 50`) | Under 50 |

The optimal range comes from the Decawave application notes and published
measurements. The short spacing of the grid above is what has worked in practice.
If tracking ranges in the field read a few cm long or short, the short-range bias
may be in the delays. A sweep at 6 to 8 taped distances, comparing `ring` ranges
against the tape, would show the real trend.

Every pair of boards with a `--pos` gets a known distance (5 boards: 10 distances
for 5 unknowns). Each one is one equation `measured − true = b_i + b_j` in the
boards' range offsets b. A weighted least-squares solve, with the factory delay as
a prior, gives every board's offset, and its new delay is `delay + b / 4.69 mm`.
Noisy links (spread above 10 cm) and links that disagree with the rest (above 3σ)
are dropped while enough equations remain.

**Outliers.** `bench` and `field` discard bad data at two levels before anything is
stored:

1. *Single ranges*, in every pair's mean (the `out` column of the pair table). A
   range whose receive power is more than 10 dB above its first-path power had its
   direct path blocked and reads long; it is left out, as long as at least half of
   the pair's ranges are clear (the count in brackets). Then any range more than 4
   robust standard deviations (1.4826 × MAD) from the pair's median is dropped as a
   multipath spike. A pair that is mostly blocked keeps all its ranges and is judged
   as a whole in step 2; its `rx-fp dB` shows it and the table marks it `multipath?`.
2. *Whole links*, in the solve. With a tape (`--pos`, `--dist`), the noisy and >3σ
   links above. In the layout solves (`field`, `bench --self`) a link more than 4σ
   off the fit is left out when that one link explains the misfit: without it every
   other link fits within 4σ (or the misfit falls to a quarter), at least two spare
   links still check the rest, and each of its boards keeps enough links to be
   placed. The links left out are named in a warning.

A layout with fewer spare links keeps every link, because then a dropped link mostly
takes geometry with it. Add a tag in range or a tape distance for more checks.

The result is a table, one line per pair:

```
  pair                  tape (m)    now (m)  after (m)  off (cm)
  hub-anchor1              1.118      1.161      1.120      +0.2
```

`tape` is the true distance, `now` the measured range with the old delays, and
`after` the range with the new ones. `after` should be within about 2 cm of `tape`.
A pair far off is a misread mark or a blocked path: fix it and run again.

| Boards with `--pos` | Result |
| --- | --- |
| 3 | Exact solve (3 equations, 3 unknowns): no check |
| 4 or more | Over-determined: the table shows a wrong mark or a blocked path |
| Some boards left out | Those keep their factory delay; the tool names them |
| None (no `--pos` or `--dist`) | Refused, with these instructions. `--self` solves the positions and delays together, but needs about 7 boards in 2D and is far less certain |

`--dist hub-anchor=2.000` gives one distance directly. `--prior-sigma M` sets how far
(as a range, default 0.05 m) the solve may move a board from its factory delay.
`--dry-run` solves without storing. `--clear` removes the stored delays, back to uncalibrated. Run `field`
again after a new bench calibration.

### field

Where the hub and anchors are is a property of the installation, so this runs
each time the fixed boards are set up or moved. The hub and every anchor range
every other one (both directions, `--rounds` times), so the host has the distance
between every pair of fixed boards. Those distances alone give the layout up to
sliding, turning and mirroring. You pin those down by choosing the axes:

| Board | Position | Option |
| --- | --- | --- |
| hub | The origin | |
| x anchor | On the +x axis | `--x-anchor NAME` (default: the lowest address) |
| y anchor | Anywhere off the x axis, on the +y side, or −y with `--side -1` | `--y-anchor NAME` (default: the next anchor) |
| every other anchor | Wherever its ranges put it | |

+y is to your left when you stand at the hub facing the x anchor. The y anchor
does not have to be on the y axis. It only decides which way +y points, so pick
one well off the hub-to-x-anchor line.

**Distances.** The anchors go where they will stay, so the tracking area sets the
spacing. Spread them around that area rather than bunching them on one side: tags
are tracked best inside the shape the fixed boards make. With the hub and three
anchors, a rough rectangle or square with the hub at one corner is good. Every
fixed board must range every other one with clear line of sight, because the
layout comes from those pairs only.

| Field | Optimal | Viable | Avoid |
| --- | --- | --- | --- |
| Distance between any two fixed boards | 3 – 15 m | 2 – 20 m (the range this project plans for) | Under 2 m: more strong-signal bias, and the angles between boards are poorly set. Over 20 m, or any blocked pair: weak or missing ranges, and a pair the fit has to leave out |
| y anchor's distance off the hub-to-x-anchor line | A third of the hub-to-x distance or more (x anchor 6 m away: 2 m or more off the line) | 1 m or more | Under 20 cm, or under a tenth of the hub-to-x distance: the tool warns that the y direction is poorly defined |
| Any further anchor's distance off the line between the two boards it is placed from | 1 m or more | 0.5 m or more | Closer: it could be its own mirror image, and the tool says so |
| Height above the floor | 1 m or more, all fixed boards at one height | Flat on the floor, all at one height | Mixed heights with `--layout flat`: use `--layout 3d` |
| Ranges per pair | `--rounds 100` or more | `--rounds 50` (default) | Under 20 |

The code itself refuses only two boards closer than 5 cm. Everything else in the
table is guidance, and the pair table and warnings show when a layout falls
outside it.

```powershell
host\build\istcal.exe --ble field --x-anchor anchor2 --y-anchor anchor3 --side -1
```

**Flat layout (the default, `--layout flat`).** The hub and anchors lie in one
plane, for example flat on the floor. The solve is:

1. The hub at (0, 0), the x anchor at (d, 0), d being their range.
2. The y anchor from its ranges to the hub and the x anchor: two mirror-image
   points. The `--side` you gave picks one.
3. Every other anchor the same way, from the two placed boards it ranges to that
   are farthest apart. Its ranges to the other placed boards pick the mirror image.
4. All positions refined together by robust weighted least squares over every pair.
5. A range far off the others (blocked or reflected) is left out, while a spare
   range remains to check the rest. Each anchor is then tried mirrored across the
   line it was placed from. The tool warns if both fit about equally.

The result is a table of every pair: measured range, the same distance in the
layout, and the difference. Warnings name a pair that is off, a y anchor too close
to the x axis, or ranges that do not fit a flat layout. Tags do not move the
layout. A tag standing still in range gets a "stood at" position as a check (put
it on a known mark). Tracking is in 2D (each tag's height off the plane solved and
ignored, see `track`), or in
3D with `--dim 3` (three or more anchors; tags assumed above the plane).

| Hub + anchors | Ranges | Unknowns | Spare |
| --- | --- | --- | --- |
| hub + 1 | 1 | 1 | 0 |
| hub + 2 | 3 | 3 | 0 |
| hub + 3 | 6 | 5 | 1 |
| hub + 4 | 10 | 7 | 3 |

**3D layout (`--layout 3d`).** For anchors at different heights (three or more
anchors). The third anchor in the order is above the plane of the first three
(`--up -1`: below); `--order a b c` sets all three. Heights `--z NAME=M` for
every fixed board give a level, floor-aligned frame. Do not use it for boards
lying flat: their heights cannot be solved, and the error spills into x and y. The
tool warns when the fixed boards are nearly in one plane. A blocked link is left out
as described under *Outliers* in `bench`.

`--dist hub-anchor1=4.000` holds a tape-measured distance in the fit. The result
is stored on the fixed boards and in `layout.json`, with the layout solved from
uncorrected ranges (for `track --cal off`), the layout type and the x and y
anchors. `--fixed-only` ranges only the hub and anchors. In 1D, `--tags-on-line` uses
the tags' ranges as well, for tags standing on the hub-anchor line. `--dry-run` solves
without storing. `--clear` removes the stored positions.

## Scenes and target placement

The point of the system is to put a prop where it belongs without spike tape. Version 1.6
closes the loop: the PC stores, per **scene**, where each tag should stand, and the tag's
own four LEDs tell whoever is pushing the piece which way to push and when to stop. The
LEDs sit on the back of the piece, out of the audience's sight, and go **dark once the
piece is on its mark**, so a correctly set stage shows no light at all. It is a
two-operator job: one person at the computer, others on the stage with the pieces, talking.

Guidance is 2D, x and y on the floor; height is ignored. Coordinates are in the same hub
and field-calibration frame as everything else, with no stage origin or rotation: put the
x anchor on the stage's upstage axis when you set up `field`, and the four direction names
(*upstage, downstage, stage left, stage right* by default) will be right.

**Nothing in this section has been run on a board.** The host side is tested against the
simulated hub (see *Status*); the firmware side builds but has not been flashed. Treat the
LED behaviour below as the design, not as something seen.

### The workflow

1. Calibrate as usual: `scan`, `bench`, `field`. Marks are positions in that frame.
2. Make a scene and select it: `istcal scenes --new act1-sc2 --select act1-sc2`.
3. Record marks. Start tracking in record mode, stand each piece where it belongs and press
   the button on its tag:

   ```powershell
   host\build\istcal.exe --ble track --record --scene act1-sc2
   ```

   Each press prints a line (`tag1: mark recorded in scene 'act1-sc2' at x 2.100  y -1.350 m`),
   the tag flashes green once, and in the window a banner, a chime and a magenta pin on the
   map say where the mark landed. The pin stays up for 6 s and the banner for 4 s. A press that
   is refused (see below) prints why and shows a red banner, and the tag does not flash.
4. Guide. Run `track` without `--record` (track mode is the default):

   ```powershell
   host\build\istcal.exe --ble track --scene act1-sc2
   ```

   Every tag with a mark in the scene lights its LEDs. `--no-guide` tracks without lighting
   anything. `--scene NAME` also **saves the selection** to `scenes.json`, so the next
   `track` guides to the same scene without it; `scenes --select ""` selects none.

### Record mode and track mode

| | Track mode (default) | Record mode |
| --- | --- | --- |
| A tag's button | Ignored, and reported: `tag1: button pressed in track mode: ignored, nothing recorded` | Records that tag's current fix as its mark in the selected scene |
| Tags | Guided to their marks | Guided too |
| Meant for | Performance, changeovers: a knock against a button cannot move a mark | Rehearsal and set-up |

The mode belongs to the host, not the firmware, so a lost link cannot leave a tag able to
record. How to switch it:

- **In the window**, the **TRACK / RECORD** switch at the head of the Scenes panel; in
  record mode a red *RECORD ARMED* strip shows under it. It switches **live, while a
  `track` is running**. This is the only way to change mode mid-run.
- **In the terminal**, `track --record` starts one run in record mode and puts the mode
  back afterwards. In the console, `record on|off` sets the mode **for the next `track`,
  not the running one**: a running `track` owns the console, so there is nothing to type
  at, and the command says so (`record mode from the next track on ...`).

### What the LEDs say

The column of four reads as two pairs, one per axis, and **the lit LED is the way to push**.
Two LEDs are red, so the pairs are told apart by position in the column: the tag carries a
physical index mark on its upstage end and a legend printed relative to it (build
requirement; [firmware guide, *Mounting a tag*](../docs/guides/firmware-guide.md#mounting-a-tag-the-index-mark)).

| LED | Colour | Lit means |
| --- | --- | --- |
| `led0` | red | push downstage (-x) |
| `led1` | green | push upstage (+x) |
| `led2` | red | push stage right (-y) |
| `led3` | blue | push stage left (+y) |

| What you see | Meaning |
| --- | --- |
| One LED of a pair pulsing quickly (400 ms) | Push that way: more than 20 tolerances out on that axis (1 m at the default 5 cm) |
| Medium (1 s) | Between 5 and 20 tolerances (25 cm to 1 m) |
| Pulsing slowly (2 s) | Within 5 tolerances (25 cm): nearly there |
| A pair dark | That axis is within tolerance |
| Both pairs dark | On the mark |
| **All four together, a 100 ms pip once a second** | No trusted fix: the position is older than 0.5 s (1.5 s on a gated, still tag) or rests on no accepted range, as when the piece blocks an anchor. Dark must never also mean "I cannot see you" |
| One short green flash | The mark was recorded |

Each pulse fades up and down (PWM) and slows as the piece closes in; the pip (10%) snaps on
and off instead, which is how it is told from the medium rate through a single visible LED. A tag goes dark by itself 2.5 s after the last byte, so a lost
link never leaves it blinking at a piece that is already set. A tag is also dark at boot, and
when its target is cleared or the scene deselected (the host sends `00` twice so the LEDs
snap off).

**On the mark is a box, not a circle.** The test is per axis, so ±5 cm on each axis (7.1 cm
at the corner). An axis goes dark at the tolerance and lights again only at 1.5 times it
(7.5 cm by default), so range jitter does not make it chatter at the boundary. The error is
target minus the filtered fix, and the window's tick uses the same test as the tag. Expect
to loosen a tolerance per tag on hardware, with `scenes --tolerance` or the window's
tolerance fields: the default is tight against roughly 3 cm of range jitter.

While a scene is selected, the host turns motion gating **off** for a tag that has a mark
and is off it (placement needs 10 Hz), and leaves it as `devices.json` has it once the tag
is on its mark, so a piece that is knocked wakes itself up again.

### Capturing, and when it is refused

A press in record mode (or **Capture** on a tag's row, which does exactly what the button
does and obeys the same mode) writes the tag's current fix into the selected scene. It is
refused, with the reason in the console and a red banner, when:

| Console says | Why |
| --- | --- |
| `no scene is selected` | `scenes --select NAME`, or `--scene NAME` |
| `no current position for it` | Not tracking with positions for the fixed boards |
| `its position is stale` / `rests on no accepted range` | Not a fix the system believes; the same test as the all-four pip |
| `this run is one-dimensional` | A hub and one anchor give a line; there is no y to record |
| `the scenes file could not be read, so nothing can be saved to it` | Fix or move `scenes.json` first |

A press can also be lost on the way: the tag's button reaches the hub in its next POLL, the
press is dropped after 10 s, and a press made while no `track` runs is never delivered. A
lost press shows as no flash and no console line.

### The `scenes` command

Works without a hub, like `devices`.

```powershell
host\build\istcal.exe scenes                                      # list every scene and mark
host\build\istcal.exe scenes --new act1-sc2 --select act1-sc2
host\build\istcal.exe scenes --capture backdrop-sl=2.10,-1.35     # a mark by hand, TAG=X,Y in metres
host\build\istcal.exe scenes --tolerance backdrop-sl=0.10         # default 0.05, at least 0.01
host\build\istcal.exe scenes --clear backdrop-sl
host\build\istcal.exe scenes --rename act1-sc2=act1-scene2
host\build\istcal.exe scenes --delete act1-sc2                    # and its marks
```

`--capture` takes `TAG=X,Y`, not a bare tag: with no hub there is no position to read. A
mark typed by hand **carries no calibration frame stamp**, and it does not stamp the file.
`--new`, `--rename`, `--delete`, `--capture`, `--clear` and `--tolerance` repeat. `--capture`,
`--clear` and `--tolerance` act on the selected scene. The list shows each mark's tag,
hardware ID, x, y, tolerance and whether the tag is `seen`, `not seen` or `never seen`.

### scenes.json

`cal_out\scenes.json`, next to `devices.json`: the store, and a file you may edit by hand.
It is written atomically (to `scenes.json.tmp`, then renamed), because it is written live
during rehearsal captures. Marks are keyed by **hardware ID**, so a mark follows a board
through reboots and rescans.

```json
{
  "version": 1,
  "selected": "act1-sc2",
  "frame": { "cal_id": 20261116, "layout_time": "2026-11-22T14:03:11Z", "rms_m": 0.021 },
  "direction_labels": ["upstage", "downstage", "stage left", "stage right"],
  "scenes": [
    {
      "name": "act1-sc2",
      "targets": [
        { "hwid": "e4b06ce60741c7a8", "name": "backdrop-sl", "x": 2.10, "y": -1.35 },
        { "name": "rostrum", "x": 0.00, "y": 3.40, "tolerance": 0.15 }
      ]
    }
  ]
}
```

| Key | Meaning |
| --- | --- |
| `selected` | The scene `track` guides to. Written by `scenes --select`, `track --scene` and the window |
| `frame` | Optional. The calibration the marks were captured against (`cal_id`, `layout_time`, `rms_m`). A file without it is a hand-written one. The first mark **captured by a tag's button or the Capture button** stamps it; one typed with `scenes --capture` does not |
| `direction_labels` | Optional top-level key. Four names, in the order **+x, -x, +y, -y** (upstage, downstage, stage left, stage right by default). Used for the push hints in the window (*push upstage 0.40 m*); edit them under **Direction labels** in the Scenes panel, or here. Wording only: there is no transform. Exactly four, or the file is refused as unreadable |
| `targets[].hwid` | The key. Wins over `name` if both are present and disagree |
| `targets[].name` | A device's name from `devices.json`. A target with only a name is resolved through it. The program always writes both |
| `targets[].x`, `y` | Metres in the hub frame. `z` is accepted and ignored |
| `targets[].tolerance` | Optional, metres, default 0.05, raised to 0.01 if smaller |

A name that matches no device is kept, skipped for guidance, and warned about (`no device
is named '...'; that target is kept but ignored`), so a hand edit is never silently
dropped. A file that cannot be read is left untouched and nothing is saved to it until it is
fixed.

**The calibration frame.** Marks are only good in the frame they were captured in:
re-running `field`, moving an anchor or re-running `bench` redefines it underneath them. The
file stamps the frame, and the host compares the stamp with the layout in use (the hub's
`cal_id` and the field calibration's time). When they differ it **warns and still guides**:
`track` prints one warning as the run starts with a scene selected (not one per cycle), and
the window shows the same in red under the scene list while a scene is selected and the
frames differ, as of the window's last read of the layout (connect, any command other than
`track`, a track starting): a `field` run from the console leaves it stale until the next read. A file without a `frame` is a hand-written one, so nothing is compared and
nothing is said. The comparison tells you the frame changed, not by how much, and it only
sees a change that went through `field` or `bench`: a knocked anchor that was never
recalibrated is not caught. `scenes --select` with no hub compares only the layout time (the calibration id needs the
hub) and says so: it warns on a difference, and when the times agree it still prints that the
calibration id was not checked, so a quiet line is never read as a full check. After any `field` or `bench` run, or if an anchor was knocked,
re-check a mark by standing a piece on it and reading the tick before a show.

### In the window

The **Scenes** section (left) holds the TRACK / RECORD switch, the scene list with New,
Rename and Delete, a row per tag and the direction labels. A row shows the tag's mark, a
tick when it is on the mark (hollow while placing, a dash with no mark), its offset as a push
hint, and **Capture** and **Clear**. A mark whose tag is off or has been forgotten is kept
and listed as *not here*.

**Tolerance.** Each mark's row has an *on it within ±* field in centimetres: type a value or
use **-** / **+** (1 cm; Ctrl-click for 5 cm). *On the mark within ±*, above the rows, sets
every mark in the scene at once. A value is saved to `scenes.json` when you leave the field
(below 1 cm is raised to it), the box on the map follows at once, and a running track steers
the LEDs by it from its next cycle. It is the same value as `scenes --tolerance`. The map draws the selected scene's marks as **tolerance boxes**
with a line from each tag to its box, and the capture pins.

### What the LEDs cost

The tag's LEDs are lit only while someone is placing a piece, so the duty cycle is low, but
they are not free: while any pattern is lit the 20 ms LED timer and the PWM keep the CPU and its clock awake, and it
stops when everything is dark. **The PPK2 measurement has not been taken**: the tag's
current while guiding (worst case, both pairs lit at the fast rate) against the same tag on
its mark with the LEDs dark. It needs the rig in
[`docs/hil/closed-loop-hil-plan.md`](../docs/hil/closed-loop-hil-plan.md). Until it is, the battery
cost of guidance is unknown and no number is given here. The firmware's
[bench checklist](../dwm1001_twr/README.md#bench-checklist-target-placement-not-yet-run)
(item 24) lists it.

## heartbeat: Memfault heartbeat to nRF Cloud

Every fleet board sends nRF Cloud a Memfault heartbeat once an hour: power source,
whether it is tracking, range counts, the last range, its stored position and its
calibration. `heartbeat` asks the hub for one **now** and sends it, so you can see
the current state in nRF Cloud without waiting or picking up the phone.

```powershell
host\build\istcal.exe --ble heartbeat
```

```text
the hub captured a Memfault heartbeat
collected 2 Memfault chunk(s), 318 bytes, from device c386bbc4cd613e30
uploaded 2 chunk(s) to https://chunks.memfault.com/api/v0/chunks/c386bbc4cd613e30 (HTTP 202); nRF Cloud shows the heartbeat under device c386bbc4cd613e30 once Memfault has processed it, usually within a few minutes
```

How it gets there: the boards have no internet connection, so a Bluetooth
*gateway* collects their Memfault data over the Memfault diagnostic service (MDS)
and posts it to Memfault, which nRF Cloud shows. Normally the gateway is the
nRF Connect Device Manager app on a phone. The hub serves one Bluetooth connection
at a time, so while this program is connected, it is the gateway:

1. The hub's `heartbeat` command captures the heartbeat (`@H 1`).
2. The PC turns on the MDS export on the same connection and collects the hub's
   pending Memfault chunks: the heartbeat, and anything else waiting (reboots,
   a coredump).
3. Each chunk is POSTed over HTTPS to the URI the hub reports, with the
   project-key header the hub reports. The PC needs internet access.

| Link | What happens |
| --- | --- |
| `--ble` | Captured, collected and uploaded |
| USB | Captured only: the link has no MDS. The heartbeat waits on the hub until the next Bluetooth gateway (`istcal --ble heartbeat`, or the phone) collects it |
| `--sim` | The whole flow with simulated chunks; nothing is sent |

- It works while a mode runs (tracking keeps going), and from the console.
- `--dry-run` collects the chunks but uploads nothing. `--seconds N` is how long to
  wait for the chunks (default 10).
- Only the hub. Anchors and tags send theirs when a phone connects to them.
- The chunks are kept in `cal_out\<run>\chunks\` (`chunk-000.bin`, ...,
  `mds.json`). MDS hands each chunk over once, so if an upload fails, these files
  are the only copy.
- The hub needs dwm1001_twr **1.4.0** or later for the `heartbeat` command.

## Firmware update (OTA)

The boards are updated over Bluetooth the way nRF Connect Device Manager does it,
and this program can do the same from the PC: in the window with **Firmware
update ...** (top right), or in the terminal with `istcal ota`. Like the phone, it
talks to the board itself (MCUmgr/SMP over Bluetooth), not through the hub, so it
updates any board: hub, anchor, tag, or one still on `overAir`.

### In the window

```powershell
host\build\istgui.exe            # then Firmware update ... at the top right
host\build\istgui.exe --ota      # open it at start
```

1. **Board.** The list shows the boards advertising the firmware update service,
   strongest first (**Scan** looks again for 5 s). Click one, or type a name or
   address, and press **Read** (or double-click) to see what it runs: each slot's
   version, hash and state, and its software type, hardware version and serial.
   The hub the main window is connected to over Bluetooth is listed as
   *(hub link)*; it does not advertise while connected.
2. **Firmware.** Either:
   - **File:** **Browse ...** (or type the path and press **Load**) for a
     `.signed.bin` (`dwm1001_twr\dist\ist-<role>-v<version>.signed.bin`) or a
     build's `dfu_application.zip` (`dwm1001_twr\build_<role>\dfu_application.zip`).
     The image is checked (MCUboot header, hash, signature present) and its version
     and hash shown, with a warning if the board already runs it or it is older.
   - **nRF Cloud:** **Check nRF Cloud** reads the board's identity and project key
     and asks nRF Cloud (Memfault) for the newest release activated for its
     software type, hardware version and current version, exactly as the phone's
     **Check for Updates** does, and downloads it. The PC needs internet access.
3. **Update.** Pick the mode and press **Start update**:

   | Mode | What happens | When |
   | --- | --- | --- |
   | **Test and Confirm** (default) | The board runs the new image once; after it has started, this program confirms it. If it does not start, MCUboot goes back to the old image | Always, unless there is a reason not to |
   | Confirm only | The new image is kept at once; no way back if it does not start | Nordic's quickstart; not recommended |
   | Test only | The board runs the new image until its next reset, then goes back. **Confirm running image** keeps it | Trying an image |

   The steps light up as they pass (connect, upload, mark, reset, restart,
   verify, confirm) and the bar shows bytes, speed and time left. The upload takes
   about 30 to 90 s for 190 KB; the board then swaps the slots with its LEDs dark,
   comes back and is checked. **Cancel** works until the image is marked; while
   the board restarts it becomes **Stop waiting** (the board finishes by itself).

Updating the hub the window is connected to closes the hub link for the update
(the hub serves one Bluetooth connection) and opens it again afterwards; a running
command stops. Everything also goes to the console with the prefix `ota:`.

With **Simulator** selected as the hub link, the window works on three simulated
boards on 1.3.0 and a simulated nRF Cloud offering 1.4.0, so the whole flow can be
tried without hardware (`istgui --sim 1,1 --ota`). Real `.signed.bin` files work
there too.

### In the terminal

`ota` makes its own Bluetooth connection, so no hub link is opened:

```powershell
host\build\istcal.exe ota                                                # list the boards in range
host\build\istcal.exe ota --device ist-anchor                            # what it runs
host\build\istcal.exe ota --device ist-anchor --file dwm1001_twr\dist\ist-anchor-v1.6.1.signed.bin
host\build\istcal.exe ota --device ist-hub --cloud --check               # is there a newer release?
host\build\istcal.exe ota --device ist-hub --cloud                       # install it
host\build\istcal.exe ota --device ist-tag --file app.signed.bin --mode test
host\build\istcal.exe ota --device ist-tag --confirm                     # keep the test image
host\build\istcal.exe --sim 1 ota --device ist-hub --cloud               # simulated boards
```

`--mode` is `test-confirm` (default), `confirm` or `test`. Ctrl+C cancels the upload.

### Good to know

- Close nRF Connect Device Manager on the phone first: a board takes one
  connection and stops advertising while connected.
- The board is found again after the restart by its Bluetooth address, so a
  board whose name changes with the update (`overAir` to `ist-anchor`) is fine.
- A board that runs an unconfirmed test image is not updated: confirm it, or reset
  it to go back, first. Otherwise the upload would overwrite the image it reverts to.
- An image already in the board's second slot is not uploaded again; a pending
  image there is erased first.
- MCUboot only boots images signed with its key. If the board comes back on the
  old version, the image was signed with another key, or it did not start and was
  reverted; the tool says so.

## Watching the hub

- `-v` (or `verbose on` in the console) prints every line to and from the hub.
- In the console, or with `log --cmd "mode track"`, a hub command is sent as typed
  and its lines are shown until it ends or Ctrl+C.
- Every run keeps all of it in `raw.log`.

| Line | Meaning |
| --- | --- |
| `@I addr hwid otp delay reply_uus cal_id role proto` | The hub's identity |
| `@N addr hwid otp delay cal_id role has_pos x y z version proto` | A board identified by `scan` |
| `@S round count`, `@D scan <boards>` | Scan progress and end |
| `@M mode dim anchors tags` | The hub's mode, at its start and end and on `mode` |
| `@R seq init resp mm fp1 fp2 fp3 cir pacc` | One range in mm, with the responder's signal diagnostics |
| `@F seq init resp reason` | A failed range: 1 no poll, 2 no response, 3 no final, 4 no report, 5 bad timestamps |
| `@A period_ms anchors`, `@K cycle tag ok n`, `@T cycles` | Tracking: start, end of one tag's cycle, end |
| `@D ring ok total`, `@D field ok total` | End of bench or field ranging |
| `@C addr result delay`, `@P addr result` | A delay or position was stored |
| `@H 1` | A Memfault heartbeat was captured (`@H 0`: the hub was built without the fleet layer) |
| `@X addr moving 0\|1`, `@X addr gating 0\|1`, `@X addr missing` | A tag's motion state, its motion gating, or no accelerometer |
| `@Y lp anchors sync_ms tags` | The hub's low power setting |
| `@Y addr sync 0\|1`, `@Y addr stat windows polls drift_us wake_fail lease_exp` | An anchor follows the hub's receive-window schedule (1) or receives all the time (0); a synced anchor's counters at each re-sync |
| `@Y addr sleep 0\|1` | A tracked tag's radio sleeps between polls (1) or idles (0) |
| `@E text`, `@W dropped n lines` | Error; the link was slower than the results |

Other hub commands (`pair`, `ring`, `track` with explicit lists, `setcal`, `setpos`,
`timing`, `raw`, `motion`, `lp`) are listed in [`../dwm1001_twr/README.md`](../dwm1001_twr/README.md).

## Commands

| Command | Purpose |
| --- | --- |
| `scan` | Identify the boards; prints the roster and the dimension |
| `status` | The hub's mode and what is calibrated |
| `track` | Tracking mode |
| `bench` (old name `delay`) | Bench calibration mode |
| `field` (old name `layout`) | Field calibration mode |
| `ring [--boards ...]` | Range all pairs and print statistics (mean, spread, receive minus first-path power) without solving |
| `idle` | Stop the running mode |
| `lowpower [--anchors on\|off] [--tags on\|off] [--sync-ms MS]` | Show or set low power on the anchors and tags (kept by the hub until it restarts) |
| `heartbeat` | Capture a Memfault heartbeat on the hub now and upload it to nRF Cloud |
| `ota [--device B] [--file F \| --cloud] [--mode M]` | Firmware update over Bluetooth, straight to a board (no hub link); without `--device`, list the boards |
| `log --cmd "..."` | Send one hub command and show its lines |
| `console` | Interactive session on one connection |
| `scenes [--new S] [--select S] [--capture TAG=X,Y] [--clear TAG] [--tolerance TAG=M] [--rename OLD=NEW] [--delete S]` | Where each tag should stand, per scene; works without a hub. In the console, `record on\|off` sets whether a tag's button records during the next `track` |
| `devices [--name BOARD=NAME] [--forget BOARD] [--gating TAG=on\|off]` | Every board ever identified, its name, power, last sighting and (tags) motion gating; works without a hub |
| `all` | `scan`, `bench`, `field` and `track` in one go (10 s of tracking unless `--seconds`) |

`bench` and `field` also take `--rounds N` (default 50; each pair is ranged twice
per round) and `--data ranges.csv` to solve again from an earlier run. Repeat
`--data` for sessions between which the tags were moved: fixed boards keep one
position, tags get a new one per session.

## Output

Every command writes `cal_out\<date>-<time>-<command>\`:

| File | Content |
| --- | --- |
| `raw.log` | Every line sent and received, with a timestamp |
| `roster.json` | The identified boards |
| `ranges.csv` | Every range of `bench`, `field` or `ring`: time, sequence, initiator, responder, mm, first-path and receive power |
| `calibration.json` | `bench`: each board's offset, uncertainty and new delay |
| `devices.json` | (in `cal_out\` only) every board ever identified, with the names given to them |
| `scenes.json` | (in `cal_out\` only) the scenes, each tag's mark, the selected scene, the calibration frame and the four direction labels; see [scenes.json](#scenesjson) |
| `layout.json` | `field`: dimension, fit error, each fixed board's position with and without corrections, the delays it was solved with |
| `track.csv` | Per tag cycle: time, tag, `cal` (on/off), x, y, z, ranges used, fit error, method. In 1D also `off_line_m`, the tag's apparent distance from the line; near the line a few centimetres of range noise show up as decimetres there, so only a large value means something |
| `track_ranges.csv` | The ranges behind `track.csv` |
| `chunks\` | `heartbeat`: the Memfault chunks collected from the hub, and `mds.json` (device, upload URI) |

The latest `roster.json`, `calibration.json` and `layout.json` are also kept in
`cal_out\` itself, where the next command reads them. `cal_out\` is not committed.

## Where the math runs

The firmware produces raw ranges and signal diagnostics; this program does every
solve. Reasons, for this hardware (nRF52832: 64 KB RAM, 512 KB flash):

- **Flash.** The hub image uses 91% of its 196 KB slot and 96% of its RAM. A least-squares
  solver, an eigen-solver and the matrices would not fit.
- **Iteration.** Calibration procedures change while we learn; a rebuild of this
  program needs no OTA update of every board.
- **Power.** A solve is under a second of CPU, once. The DW1000 draws 134 mA whenever
  it receives, so what saves battery is the radio schedule, and that is in the
  firmware: one poll collects all the responses, and a tag sleeps between its polls.

The cost is that tracking needs the PC connected to the hub. If the system ever has
to run without one, the position filter is small enough to move onto the hub;
calibration should stay here.

## Status

- The host program is tested against the simulated hub: `host\build.cmd test`
  (197 tests: parser, a port of the firmware's integer range math, the solvers in 1D,
  2D and 3D, the whole flow with 1, 2, 3 and 4 anchors, the device list, the
  window's controller and isometric projection, motion gating, low power, `heartbeat`,
  firmware updates, and scenes: the store, the guidance byte and its hysteresis, record
  and track mode, mark capture, and the Scenes panel's controller). Run a subset by name:
  `host\build.cmd test field`.
- `istgui` has been run against the simulator (MSVC, Direct3D 11).
- The Bluetooth link's line handling is tested against a stand-in transport. The
  WinRT transport scans, but has **not yet connected to a real hub**.
- The USB serial link has **not yet been run against a real hub** either.
- On hardware (dwm1001\_twr 1.5, one hub, three anchors and one tag on a floor):
  `scan`, bench and field calibration and 2D tracking work.
- **Scenes, guidance and the mark button (dwm1001_twr 1.6): bench checks have only
  started.** On 2026-11-26 a hub, an anchor and a tag were flashed with 1.6.1 by cable;
  they boot with protocol 4 and the tag's motion detection works (test guide Part B, in
  progress). The host side runs against the simulator, which accepts `guide` and can
  inject a button press. Not yet seen on a board: the LEDs themselves (which physical LED
  is which, whether the three rates read in the dark, whether the pip is told from the
  medium rate), the 2.5 s dark timeout, one press giving exactly one report, and any of
  the window's banner, chime and pins against a real tag. The ordered list is in
  [`dwm1001_twr/README.md`](../dwm1001_twr/README.md#bench-checklist-target-placement-not-yet-run).
  The PPK2 measurement of what the LEDs cost has not been taken. The warning when the layout has
  changed since the marks were captured (see *The calibration frame*) is tested against
  the simulator only. The hub image has the least headroom in the project: RAM 96.41% and
  91.01% of its slot.
- Firmware updates (`ota`, the window's **Firmware update**) are tested against
  simulated boards that answer SMP and boot like MCUboot (test, confirm, revert),
  a simulated nRF Cloud, and the real 1.4.0 `.signed.bin` and `dfu_application.zip`
  files, which load and verify. The WinRT SMP transport and the nRF Cloud release
  lookup have **not yet been run against a real board or nRF Cloud**.
- `heartbeat` is tested against the simulator and a stand-in Bluetooth transport.
  Its MDS collection (WinRT) and HTTPS upload have **not yet been run against a real
  hub or Memfault**. The hub image with the `heartbeat` command fits its slot (1.6:
  178,628 B of the 196,272 B slot).

## Files

| File | Purpose |
| --- | --- |
| `CMakeLists.txt`, `build.cmd` | Build (MSVC on Windows only) |
| `src/main.cpp` | Entry point of `istcal` |
| `src/app.*` | The session, the commands, the console and the output files |
| `src/cli.*` | The command line (global options, commands and their options, help) |
| `src/protocol.*` | Parsing of the hub's `@` lines; radio constants and signal-power formulas |
| `src/solve.*` | Delay least squares; layout (MDS, Levenberg–Marquardt), position fixes and Kalman filter in 1D, 2D and 3D |
| `src/link.*` | Link base, simulator link, Bluetooth line handling, finding the hub's serial port |
| `src/link_serial.cpp` | USB serial (Win32) and the COM port list |
| `src/link_ble.cpp` | Bluetooth LE through WinRT (Nordic UART service, Memfault diagnostic service) |
| `src/upload.*` | HTTPS (WinRT): Memfault chunk upload, release lookup and download |
| `src/ota.*` | Firmware update flow: read a board, upload, mark, reset, verify, confirm; nRF Cloud releases |
| `src/smp.*`, `src/smp_ble.cpp` | SMP (MCUmgr) client; its Bluetooth transport through WinRT |
| `src/smp_sim.*` | Simulated boards (MCUmgr and MCUboot) and nRF Cloud, for the tests and the simulator |
| `src/mcuboot.*`, `src/sha256.*`, `src/cbor.*` | MCUboot images (`.signed.bin`, stored `dfu_application.zip`), SHA-256, CBOR |
| `gui/ota_worker.*`, `gui/ota_window.*` | The firmware update window: its worker (tested) and its drawing |
| `src/sim.*` | Simulated hub and boards: true positions and delays, noise, multipath outliers, the roster and modes |
| `src/generator.hpp` | A small C++20 coroutine generator: the simulated hub produces its lines lazily, like the real one |
| `src/json.*`, `src/util.*` | JSON for the result files; output, Ctrl+C, string helpers |
| `src/devices.*` | The list of every board ever identified (`devices.json`), names, power source |
| `src/scenes.*` | The scene store (`scenes.json`): marks keyed by hardware ID, the frame stamp, direction labels, atomic saves; the guidance byte and the on-mark test |
| `gui/controller.*` | The window's worker: one session on a background thread, fed console lines; the state the window draws |
| `gui/iso.hpp` | The isometric projection of the map |
| `gui/ui.*` | The window (Dear ImGui) |
| `gui/main_win32.cpp` | Window and graphics setup: Win32 + Direct3D 11 |
| `tests/` | See *Status* |

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| `could not connect to 'ist-hub' over Bluetooth: not found` | Hub off or out of range, PC Bluetooth off, or a phone is connected to the hub (it then stops advertising) |
| `build.cmd: Visual Studio not found` | Install the Build Tools (see *Setup*) |
| `the Bluetooth link to the hub was lost` | Move closer and run the command again; the hub stopped its mode by itself |
| `the hub firmware has no mode command` | Update the hub, anchors and tags to dwm1001_twr 1.4.0 or later |
| `the hub firmware has no low power settings (lp)` | Update the hub, anchors and tags to dwm1001_twr 1.5 or later |
| An anchor shows *receiving all the time* with anchor low power on | It runs older firmware or was built without `CONFIG_TWR_LP_ANCHOR_SYNC`; it still works. Otherwise it missed the hub's schedule: check its line of sight to the hub |
| `no hub found on any serial port` | Use `--ble`, or close other serial terminals and give `--port` |
| `hub: ... not identified: scan first` | The board did not answer the last scan: check its power, then `scan` |
| `hub: mode ...: too few identified boards` | Tracking needs an anchor and a tag, field calibration an anchor |
| `scan` misses a board | It is off, out of range, or still tracking. `scan --rounds 5` |
| The hub is busy | A mode is still running; the commands stop it themselves, or run `idle` |
| `no positions for the fixed boards, so only ranges are shown` | Run `field`, or give `--anchor` |
| Positions off by a constant, `--cal both` shows no difference | The boards are not bench-calibrated: run `bench` |
| `the antenna delays changed since the field calibration` | Run `field` again |
| `fits 0.9 m off the line (or the ranges read long)` in 1D | The tag is beside the line (harmless), or the boards are uncalibrated |
| `the fixed boards are nearly in one plane` | Raise or lower one anchor, or use `--dim 2` with `--z` heights |
| Layout mirrored | The y anchor is on the other side: `field --side -1` (or `--side 1`). In the GUI, *+y (left)* or *-y (right)* |
| Anchors after the y anchor in the wrong place | Was `--layout 3d` used with flat boards? Use the default flat layout. Otherwise read the pair table: a pair marked `check` is blocked or reflected |
| `... is only N cm from the line through hub and ...` | The y anchor is almost on the x axis: pick another `--y-anchor` |
| `bench calibration needs tape-measured positions` | Give every board's mark: see [bench](#bench) |
| Pairs flagged `multipath?` | Clear the line of sight, raise the boards 1 m off the floor, or move them |
| `heartbeat`: `the hub firmware has no heartbeat command` | Update the hub, anchors and tags to dwm1001_twr 1.4.0 or later |
| `heartbeat`: `the hub sent no Memfault data` | Another gateway (the phone) collected it first, or the hub has no MDS: check that the hub runs a fleet build |
| `heartbeat`: `uploading chunk ... failed` | No internet, or the hub's project key is wrong (`CONFIG_MEMFAULT_NCS_PROJECT_KEY` in `fleet/fleet.conf`). The chunks are in `cal_out\<run>\chunks\` |
| Firmware update: the board is not in the list | It is connected to something else (phone, `istcal --ble`) or off. The hub the window is connected to is listed as *(hub link)* |
| Firmware update: `the board still runs ...: MCUboot did not keep the new image` | The image was signed with another key (another build machine's MCUboot), or it did not start and was reverted |
| Firmware update: `runs a test image that is not confirmed yet` | **Confirm running image** (or `ota --confirm`), or reset the board to go back |
| Firmware update: `nRF Cloud does not know this board ... (HTTP 404)` | The board has never uploaded (send a heartbeat), or no release is activated for its software type and cohort |
| `@W dropped` lines while tracking | The link is slower than the results: track fewer tags, or lengthen the period (`timing 1500 1000 1000 200` in the console) |
| Marks are off by a constant after `field`, `bench` or a moved anchor | The marks were captured in the old frame. The file's `frame` stamp records which, and `track` and the window warn when it differs from the layout in use, but guidance carries on: capture the marks again, or restore the old layout. A knocked anchor that was never recalibrated gives no warning |
| `scenes.json: scene '...': no device is named '...'; that target is kept but ignored` | A hand-written target names a board `devices.json` does not know: fix the name or give its `hwid`. Run `devices` to see the names |
| `no scene named '...'` | `track --scene` or `scenes --select` was given a scene that is not in `scenes.json`: `scenes` lists them |
| A tag stays on the all-four pip (0xFF) | The host has no trusted fix for it: its position is older than 0.5 s (1.5 s gated and still) or rests on no accepted range. Look at the tag's row in **Tags** for age and ranges; clear the line of sight to the anchors. In a 1D run there is no y to guide |
| A tag's LEDs never light | It has no mark in the selected scene (`scenes`), `--no-guide` was given, no scene is selected, or the hub or tag runs firmware older than 1.6 |
| `tag1: mark not recorded: ...` | The press was refused: the reason follows the colon (table in *Capturing, and when it is refused*) |
| `tag1: button pressed in track mode: ignored` | The host is in track mode. Use `track --record`, or the window's RECORD switch |
| `record mode from the next track on ...` | `record on\|off` in the console does not change a running `track`; use the window's switch for that |
| `the scenes file ... could not be read, so it is left alone` | `scenes.json` is damaged, or `direction_labels` does not have four names. Fix it by hand; nothing is saved to it until it loads |
