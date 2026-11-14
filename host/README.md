# host – calibration and tracking on the PC (istcal)

`istcal.py` talks to the hub board (dwm1001_twr, role hub) and does all the math the
boards leave out: antenna-delay calibration, the layout of the fixed boards, and tag
positions. Every run is logged, so calibration and tracking sessions can be analysed
or solved again later.

It needs Python 3.8+ and **pyserial** for the USB link; nothing else (the math is plain
Python). The Bluetooth link also needs **bleak**.

```powershell
pip install pyserial            # once; add bleak for --ble
python host\istcal.py --help
```

Without a Python of your own, the nRF Connect toolchain's works (it has pyserial):
`tools\ncs.cmd python host\istcal.py scan`.

## Steps

With the role images installed (guide Part 4), boards powered, and the hub on USB:

| Step | Command | What it does |
| --- | --- | --- |
| 1 | `python host\istcal.py scan` | Finds every board; names them `hub`, `anchor`/`anchor1..`, `tag`/`tag1..` (by address) |
| 2 | `python host\istcal.py delay --dist hub-anchor=2.000 --dist hub-tag=1.500 --dist anchor-tag=1.800` | Ranges every pair, solves each board's antenna delay and stores it on the board |
| 3 | `python host\istcal.py layout` | Ranges again, solves the hub and anchor positions and stores them on those boards |
| 4 | `python host\istcal.py track --seconds 30` | Tracks the tags and writes their positions |

`python host\istcal.py --sim 3 all` runs the same flow against a simulated hub (any
number of boards from 3: `--sim 8`).

The hub is found automatically on the J-Link serial ports; give `--port COM7` to pick
one, or `--ble` to use Bluetooth (the phone must not be connected to the hub then).

### delay

All boards range all others (`--rounds 50`: each pair about 100 times). Each pair with a
tape-measured distance gives one equation `measured − tape = b_i + b_j` in the boards'
range offsets b; a weighted least-squares solve with the factory (OTP) delay as a prior
gives every board's offset, and its new delay is `delay + b / 4.69 mm`. Links that are
noisy (spread above 10 cm, multipath) or disagree with the rest (above 3σ) are dropped
while enough equations remain.

| Boards and distances | Result |
| --- | --- |
| hub, anchor, tag, all three sides taped | Exact solve (3 equations, 3 unknowns) |
| Fewer distances than boards | Boards without a taped link keep their factory delay; the tool says so |
| 4 or more boards, all sides taped | Over-determined: residuals show a bad tape measure or a blocked path, which is dropped |
| No `--dist` | Self-calibration: positions and delays solved together, with the factory prior. Needs about 7 boards in 2D to be determined; with fewer the tool warns and the result stays close to the factory values |

More boards always help: add every anchor and tag you have to the same session. With
tags moved to new spots between two runs (`--data run1\ranges.csv --data run2\ranges.csv`),
the self-calibration gains equations, because fixed boards keep one position and the tags
get a new one per session.

`--dry-run` solves without storing. Results go to `calibration.json`.

### layout

Solves the hub and anchor positions from the ranges (classical MDS for a start, then
Cauchy-weighted Levenberg–Marquardt) and stores them on the boards (`setpos ... 1`). Tags
take part as extra static boards, which adds links (`--fixed-only` leaves them out).
Convention: the hub is the origin, `anchor`/`anchor1` lies on +x, the next anchor on the
+y side (`--side -1`: −y). With one anchor the fixed boards form a line, and tags are
placed on the +y side. `--z name=1.8` gives a board's height; `--dist` pins the scale with
a tape-measured distance. Results go to `layout.json`.

### track

Starts `track` on the hub with every tag (or `--tags tag1 tag2`) against the hub and every
anchor with a known position. Each tag cycle's ranges give a position: two fixed boards give
a fix on the `--side` of the hub–anchor line, three or more a least-squares fix; a Kalman
filter (constant velocity, each range gated against its prediction, so a blocked path is
rejected) smooths them unless `--no-ekf`. `--push` sends each position back to its tag,
which reports it to nRF Cloud. Ctrl+C stops early.

### log and ring

`ring [--rounds N] [--boards ...]` ranges and prints per-pair statistics (mean, spread,
receive minus first-path power) without solving. `log --cmd "pair 1a2b 3c4d 100"
--seconds 10` sends any hub command and logs the answers.

## Output

Every run writes `cal_out\<date>-<time>-<command>\`:

| File | Content |
| --- | --- |
| `raw.log` | Every line sent and received, with a timestamp |
| `ranges.csv` | Every range: time, sequence, initiator, responder, mm, first-path and receive power, their difference (and the raw intervals in raw mode) |
| `calibration.json`, `layout.json`, `roster.json` | Results of `delay`, `layout`, `scan` |
| `track.csv`, `track_ranges.csv` | Tag positions per cycle, and the ranges behind them |

The latest `roster.json`, `calibration.json` and `layout.json` are also kept in `cal_out\`
itself, where the next step reads them. `cal_out\` is not committed.

## Where the math runs: boards or PC

The firmware produces raw ranges and signal diagnostics; this program does every solve.
Evaluated for this hardware (nRF52832: 64 KB RAM, 512 KB flash, one 200 KB image slot
already about 95 % full; the hub is USB-powered, tags are on batteries):

**Memory: clearly better on the PC.**

- The boards do integer math only (one 64-bit division per range). The previous firmware
  computed ranges in `double`, which the Cortex-M4F does in software; that code is gone.
- On-board calibration would need the per-pair statistics, a least-squares or
  Levenberg–Marquardt solver, an eigen-solver for the starting layout and the matrices:
  for 8 boards in 2D, 21 unknowns (about 2 KB of matrices), for 16 boards about 45 (8 KB),
  plus several KB of code. ALADIn reports 37.75 KB of RAM for 14 nodes when building
  its matrices on the fly. The hub image had about 4.5 KB of flash to spare, so this
  would not fit.
- On the PC there is no limit, and calibration procedures can change without an OTA
  update of every board.

**Power: about the same either way. What saves power is the radio schedule.**

- A full calibration solve is about 10⁶–10⁷ floating-point operations: under a second
  of CPU at a few mA, once. The DW1000 draws 134 mA whenever it receives, so computation
  is not where the energy goes.
- Tags compute nothing in either design. Positions are solved on the hub or the PC, and
  both are USB-powered.
- Sending raw ranges costs the hub more link traffic than sending positions: about 45
  bytes per range against about 16 per position. For 4 tags × 4 anchors at 10 Hz that is
  about 7 KB/s, within the USB serial port (about 11 KB/s) and Bluetooth. The hub is
  USB-powered, so the extra traffic costs no battery.
- The real saving is in the protocol, and it is in the firmware now. One poll gets all
  the anchors' responses: 2n + 2 frames per fix instead of 3n. Tags sleep between polls
  on the hub's schedule. With four anchors at 10 Hz a tag's radio receives about 6 % of
  the time, roughly 20 mA average instead of 134 mA. That is about 85 mAh for the 4-hour
  target instead of 540 mAh, from datasheet currents and not yet measured. DW1000 deep
  sleep between polls would save most of the rest.

**Trade-off:** tracking needs the PC (or another host) connected to the hub. If the
system ever has to run without one, the position filter is small enough to move onto
the hub later (about 4 states per tag); calibration should stay on the PC.

## Files

| File | Purpose |
| --- | --- |
| `istcal.py` | Entry point |
| `ist/app.py` | The commands and the output files |
| `ist/protocol.py` | Parsing of the hub's `@` lines; radio constants and signal-power formulas |
| `ist/solve.py` | Delay least squares, MDS, layout/self-calibration (Levenberg–Marquardt), position fixes, Kalman filter |
| `ist/link.py` | USB serial, Bluetooth (Nordic UART service) and simulator links |
| `ist/sim.py` | Simulated hub and boards: true positions and delays, noise, multipath outliers |
| `tests/` | `python -m pytest host/tests`: parser, a port of the firmware's integer range math, solvers, and the full flow against the simulator with 3 and 7 boards |

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| `no hub found on any serial port` | Close other serial terminals (one program per port), check the hub is powered and runs the hub image, or give `--port` |
| `no answer from the hub for ... s` | The hub is busy or not running the hub image. Check `uwb id` in a terminal |
| `hub: busy` | A command is still running on the hub (for example tracking started elsewhere): `stop` |
| Pairs flagged `multipath?` | Clear the line of sight, raise the boards 1 m off the floor, or move them |
| `links for ... unknowns` warning in `delay` | Not enough data for self-calibration: give tape-measured distances (`--dist`) |
| Layout mirrored | Run `layout` again with `--side -1` |
| `could not connect ... over Bluetooth` | Disconnect the phone (the hub serves one connection), or use USB |
