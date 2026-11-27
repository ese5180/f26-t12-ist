# Self-Calibrating DWM1001 UWB Network on Zephyr

Nov 8, 2026

> **Status (2026-11-26): research notes, kept as written.** This was the first
> design proposal. The system that was built differs from it in several places;
> where they disagree, the component READMEs are right:
>
> | This note proposes | What was built |
> | --- | --- |
> | 8 boards, relay anchor A0 solves calibration and tag positions on the nRF52832 | Any number of anchors and tags; the **hub** (A0) only runs the exchanges and forwards raw ranges; every solve runs on the PC ([`host/`](../../host/README.md), *Where the math runs*) |
> | Discovery and commands over BLE advertising | Discovery over UWB (`scan`: DISCOVER / HELLO); only the hub has a BLE connection, to the PC (Nordic UART service) or a USB cable |
> | ALADIn round-robin broadcast ranging | One-poll, many-responses asymmetric DS-TWR, with the hub overhearing every exchange ([`dwm1001_twr/`](../../dwm1001_twr/README.md), *How a measurement works*) |
> | Joint solve of positions and delays with no known geometry | Antenna delays on a bench from tape-measured positions (`istcal bench`); `bench --self` does the joint solve but needs about 7 boards; anchor layout in place from the fixed boards' ranges and an axis convention (`istcal field`) |
> | EKF on A0 | Constant-velocity Kalman filter on the PC |
> | Anchor watchdog during tracking | Not built yet |
>
> The option survey that led to these choices is
> [`uwb-calibration-algorithms.md`](uwb-calibration-algorithms.md).

## Summary

Calibrate with all-to-all UWB ranging among the 8 boards while they sit still: once on a bench for each board's antenna delay, then in place for anchor positions. The relay anchor solves both and keeps checking them during tracking. No external tools are strictly required: each DWM1001's factory antenna delay (stored in OTP) acts as a prior, and one tape-measured distance makes the result far more robust.

Recommended pipeline:

1. **Discover (BLE).** Every board advertises its ID, role and status. The relay anchor A0 builds the roster, assigns UWB slots and starts calibration.
2. **Range all-to-all (UWB).** All 8 boards run a round-robin broadcast ranging protocol (ALADIn-style). That yields all 28 pairwise distances, each averaged over hundreds of rounds with its variance kept.
3. **Correct each measurement.** Cancel clock drift with asymmetric double-sided TWR and apply the DW1000 RX-power range-bias correction.
4. **Solve geometry and delays on A0.** Classical MDS gives a starting layout; Levenberg–Marquardt then refines positions plus one delay offset per board, with a prior toward the factory values and down-weighting of high-variance (multipath) links.
5. **Fix the frame.** A0 is the origin, A1 sets +x, A2 sets the +y half-plane, A3 sets +z (or solve in 2D if the anchors are coplanar).
6. **Track.** Tags range to the 4 anchors every superframe; A0 solves tag positions (Gauss–Newton plus a filter) and streams them to the host over a BLE GATT connection.
7. **Monitor.** Anchors range each other in spare slots; a jump in residuals flags a moved anchor and triggers re-calibration.

What to expect: on DWM1001 hardware, delay calibration brings mean pairwise error to roughly 4–7 cm in published tests, and MDS-based anchor self-localization lands within tens of centimetres even in large, partly NLOS testbeds. A small, fully meshed, line-of-sight setup like yours should do at least as well, but verify it (see Validation).

## System architecture

Four anchors sit around the tracking area and four tags move inside it. Every board ranges over UWB; only A0, the relay anchor, holds a BLE connection, and that connection goes to the host.

&#91;embedded content: system architecture · 4 anchors, 4 tags, 1 host\]

All board-to-board data travels inside UWB frames A0 already hears, so A0's BLE radio serves just one link. The counter-clockwise anchor order is the install convention that fixes the mirror ambiguity.

## What needs calibrating

Antenna delay is the dominant per-board error; anchor positions and the coordinate frame are the per-installation unknowns. Everything else is corrected per measurement or kept stable by design.

| Error source | Size on DWM1001 | Fixed by | When |
| --- | --- | --- | --- |
| Antenna delay (TX + RX, per board) | about 30 cm uncalibrated, about 4.5 cm with factory calibration | one delay offset per board, least squares | once; store in flash |
| Clock drift between crystals | grows with reply time | asymmetric DS-TWR, or carrier-offset correction | every exchange |
| RX-power range bias | strong signals timestamp early | Decawave range-bias table vs RX level | every exchange |
| Temperature and supply voltage | 2.15 mm/°C and 5.35 cm/V | stable supply; re-run if conditions shift | periodic |
| Antenna orientation | not captured by a delay model | mount every board the same way up | at install |
| Multipath / NLOS links | heavy tails, can exceed 1 m | variance-based exclusion, robust loss | every solve |
| Anchor positions | unknown | MDS, then nonlinear least squares | at install, re-checked |
| Frame (translation, rotation, mirror) | arbitrary | a fixed convention or 1–2 user inputs | at install |

The factory delay is already in each module's OTP memory, so the self-calibration estimates small corrections around it rather than absolute delays. Sources: [APS014 antenna delay calibration](https://www.qorvo.com/products/d/da008449), [ALADIn (EWSN 2023)](https://ewsn.org/file-repository/ewsn2023/EWSN2023-final9466.pdf), [Corbalán et al. 2023](https://iris.unitn.it/retrieve/d456d2da-9eee-487f-8df1-e7ed63addf23/access23.pdf).

## Ranging primitive: asymmetric DS-TWR

Use asymmetric double-sided two-way ranging (Poll → Response → Final) for everything: it cancels crystal drift without requiring equal reply times, which matters because BLE interrupts on the nRF52832 will make reply delays jitter.

With A's round trip R\_a and reply delay D\_a, and B's round trip R\_b and reply delay D\_b, all measured in each board's own clock:

```latex
\hat{T}_{\mathrm{ToF}} = \frac{R_a R_b - D_a D_b}{R_a + R_b + D_a + D_b}
```

For calibration, what matters is that antenna delays enter this estimate linearly. Averaged over many exchanges, the measured flight time between boards i and j is the true flight time plus half the sum of their combined delays:

```latex
2\,\bar{T}_{ij} = 2\,T_{ij} + C_i + C_j + \varepsilon_{ij}
```

That linearity is what lets the delay solve run on the device as plain least squares (next section).

Practical notes:

- One DW1000 timestamp tick is 15.65 ps, about 0.47 cm of flight distance.
- Configure every board with the same nominal TX and RX antenna delay register values during calibration (Zephyr's upstream DW1000 driver defaults to 16450 ticks each), then write the corrected values back once solved.
- For tracking, single-sided TWR with carrier-frequency-offset drift correction is a lighter alternative: it needs two messages instead of three and is reported to reach accuracy close to DS-TWR.
- Keep the full 40-bit timestamps in every frame; truncating them breaks the delay math.

Sources: [ALADIn](https://ewsn.org/file-repository/ewsn2023/EWSN2023-final9466.pdf) (linear model, tick size), [Corbalán et al.](https://iris.unitn.it/retrieve/d456d2da-9eee-487f-8df1-e7ed63addf23/access23.pdf) (DS-TWR vs CFO-corrected SS-TWR).

## Antenna-delay self-calibration

Use ALADIn's linear least-squares method: it is the only published approach built for DWM1001 on Zephyr, runs on the board itself, and matches heavier nonlinear solvers in accuracy. Its one requirement is known inter-node distances, which you get either from a one-time bench layout or from the joint solve in the next-but-one section.

| Method | Needs known geometry | Solver | Fit here |
| --- | --- | --- | --- |
| [ALADIn](https://ewsn.org/file-repository/ewsn2023/EWSN2023-final9466.pdf) (Rathje & Landsiedel, 2023) | Yes, all pairwise distances | Linear least squares, on device, Zephyr | Best for the delay step |
| [Piavanini et al.](https://re.public.polimi.it/handle/11311/1221088) (2022) | No; positions solved jointly | Gauss–Newton over delays and positions | Basis for the joint solve |
| [Shah et al., MSR node calibration](https://www.ncbi.nlm.nih.gov/pmc/articles/PMC8840514/) (2022) | Mobile node at known points | Nonlinear LS with Taylor series | Option if you can walk a tag to marks |
| [Shah et al.](https://ieeexplore.ieee.org/abstract/document/9415638) (2021) | Yes, 3 nodes | Passive third node isolates delays | Sequential, one board at a time |
| [Gui et al.](https://pure.bit.edu.cn/zh/publications/a-new-calibration-method-of-uwb-antenna-delay-based-on-the-ads-tw) (2018) | Yes | Particle swarm over ADS-TWR model | Heavy for a Cortex-M4 |
| [APS014](https://www.qorvo.com/products/d/da008449) (Decawave) | Yes, equilateral triangle | Iterative candidate search | Bench reference only |

### How the ALADIn solve works

1. Each board broadcasts in turn; its frame carries its own TX timestamp and the RX timestamps of every frame heard since its last turn. Every listener can then compute all 28 pairwise DS-TWR estimates per round.
2. Each board keeps a running mean and variance per pair (Welford), so memory stays fixed however many rounds run.
3. Build one equation per pair: the measured minus true round-trip flight time equals C\_i + C\_j. With 8 boards that is 28 equations in 8 unknowns.
4. Solve by (weighted) least squares, weights = 1 / variance. Drop pairs whose standard deviation exceeds about 10 cm; in ALADIn's tests those were multipath links.
5. Because the design matrix depends only on which pairs exist, its pseudo-inverse can be precomputed; the solve is then one matrix-vector product.

### Published numbers to plan with

- Seven DWM1001 nodes (CLOVES testbed): mean absolute pairwise error fell from 10.7 cm uncalibrated to 6.7 cm, beating factory delays at 8.1 cm.
- Simulated delay error roughly halves for every 4× more rounds: about 3.4 cm RMSE at 16 rounds, 0.4 cm at 1024.
- A 14-node round took about 35 ms; ALADIn ran 200 warm-up rounds, then 1000 measured rounds.

Caveat: estimated delays differed from factory values by about 9 cm on average, which the authors attribute partly to fitting the specific layout and antenna orientations. Calibrate with the boards oriented as they will be used, and prefer the factory value as a prior over a free fit.

## Anchor self-localization

With every anchor in range of every other, use classical MDS for a closed-form starting layout, then refine with weighted nonlinear least squares. Distances alone fix shape and size but never the mirror image, so handedness must come from an installation convention.

| Algorithm | How it works | Strength | Weakness |
| --- | --- | --- | --- |
| Classical MDS | Double-centre the squared distance matrix, keep the top 2 or 3 eigenvectors | Closed form, all nodes at once, no initial guess | Needs a full matrix; not least-squares optimal under noise |
| Weighted MDS / SMACOF | Iterative majorization of the weighted stress | Handles missing links and per-link weights | Local minima; needs good starts |
| Sequential trilateration | A0 at origin, A1 on +x, A2 and A3 from closed-form geometry, rest by NLS | Simple; what Decawave's PANS auto-positioning does | First few links dominate; their errors propagate |
| Levenberg–Marquardt refinement | Minimise the sum of w\_ij (d̂\_ij − ‖x\_i − x\_j‖)² | Optimal under Gaussian noise; can add delay unknowns | Needs an initial guess (MDS provides it) |

The refinement objective, with w\_ij the inverse variance of each averaged link:

```latex
\min_{x_1,\dots,x_N} \; \sum_{i<j} w_{ij}\,\bigl(\hat{d}_{ij} - \lVert x_i - x_j \rVert\bigr)^2
```

### Fixing the frame

- **Translation:** A0 = (0, 0, 0).
- **Rotation:** A1 on the +x axis; A2 in the xy-plane with y > 0.
- **Mirror:** A3 has z > 0 in 3D. In 2D the mirror is resolved only by convention, for example "place A0 → A1 → A2 counter-clockwise seen from above" (PANS imposes the same rule).
- **Up direction (optional):** each DWM1001 has an onboard accelerometer; gravity can confirm which way is up and detect an anchor that has been bumped.

### 2D or 3D

Four anchors at the same height are coplanar: solve in 2D and give tags a fixed height, or a tag's z will have a mirror ambiguity above and below the anchor plane. For 3D tracking, mount at least one anchor clearly higher or lower than the others. Vertical resolution stays weaker than horizontal, so a tape-measured anchor height is a cheap, useful constraint.

### Expected accuracy

In large multi-hop testbeds with NLOS links and only 4 known anchors, Corbalán et al. measured mean anchor errors of 24–44 cm. In simulation, with 15 cm ranging noise and reference anchors on the boundary, the mean error was 10 cm. Your network is small, fully meshed and mostly line-of-sight, so it should sit at the better end, especially with all 8 boards in the solve (next section).

Sources: [Corbalán et al. 2023](https://iris.unitn.it/retrieve/d456d2da-9eee-487f-8df1-e7ed63addf23/access23.pdf), [PANS auto-positioning (Qorvo forum)](https://forum.qorvo.com/t/dwm-1001-custom-auto-positioning/4441), [Land & Localize: MDS on a UWB swarm](https://arxiv.org/pdf/2307.10255).

## Joint calibration with all 8 boards

During calibration, treat the 4 tags as extra static nodes: that turns 6 anchor-to-anchor links into 28, enough to solve positions and per-board delay offsets together with no known geometry. This is the step that makes the system genuinely self-calibrating.

### Model and objective

Work in metres. Let β\_i be board i's delay correction relative to its factory OTP value, expressed as range. Each averaged link then obeys d̂\_ij = ‖x\_i − x\_j‖ + β\_i + β\_j + noise. Solve:

```latex
\min_{x,\,\beta}\; \sum_{i<j} \rho\!\left(\frac{\hat{d}_{ij} - \lVert x_i - x_j\rVert - \beta_i - \beta_j}{\sigma_{ij}}\right) + \sum_i \left(\frac{\beta_i}{\sigma_\beta}\right)^2
```

- ρ is a robust loss. Shalaby et al. found a Cauchy loss, log(1 + x²/2), pulled the mode of the residual bias to zero despite positive multipath outliers.
- σ\_ij is each link's measured standard deviation; links above about 10 cm are dropped first.
- σ\_β is the prior spread of the correction around the factory value. Start around 5 cm, in line with the factory-calibration accuracy.
- Solve with Levenberg–Marquardt, starting from MDS on the raw distances with all β = 0, then apply the frame convention.

### Why the prior matters

Adding the same offset to every board stretches every link by the same amount, which a geometry change can partly mimic. The fit can only separate the two weakly, so pin the common mode in one of three ways, cheapest first:

1. **Factory prior** (above): no user effort.
2. **One tape-measured distance**, such as A0–A1, held fixed in the solve.
3. **Zero-mean constraint** on β, if you trust the factory values on average.

### Count the redundancy

| Layout during calibration | Links | Unknowns | Spare equations |
| --- | --- | --- | --- |
| 8 boards, flat (2D) | 28 | 13 positions + 8 offsets = 21 | 7 |
| 8 boards, 3D | 28 | 18 positions + 8 offsets = 26 | 2 |
| 3D, tags moved to a 2nd spot | 50 | 38 | 12 |
| 3D, tags moved to a 3rd spot | 72 | 50 | 22 |

In 3D a single static session is barely overdetermined. Moving the four tags to a few new spots between sessions is the cheap fix: each placement adds 22 links (16 tag–anchor, 6 tag–tag) for 12 new unknowns, while the anchors and offsets stay shared.

### Keep it calibrated during tracking

- **Anchor watchdog:** reserve slots for anchor-to-anchor ranging every few seconds. If an anchor's residual exceeds about 3σ for several checks in a row, re-solve geometry with offsets held fixed. The onboard accelerometer can trigger the same check when an anchor is bumped.
- **Power-dependent bias (optional):** after delay calibration, fit the leftover bias against received first-path power, shared by all boards of the same design. Shalaby et al. removed up to 10 cm of bias this way, and the fitted spread (about 2.5 cm at strong signal, about 17 cm mid-range) doubles as a per-measurement weight.
- **Moving-tag refinement (optional):** a sliding-window or factor-graph solve over anchor and tag positions can keep tightening anchor estimates from normal tracking data.

Sources: [Piavanini et al. 2022](https://www.ncbi.nlm.nih.gov/pmc/articles/PMC9738763/), [Shalaby et al. 2022](https://arxiv.org/pdf/2210.05888v1) (code: [uwb\_calibration](https://github.com/decarsg/uwb_calibration)), [Liu & Cao 2025, factor-graph anchor calibration](https://arxiv.org/html/2503.22272v2).

## Tag positioning

Each tag runs one-to-many DS-TWR with all four anchors per superframe, and A0 feeds the ranges into an extended Kalman filter that uses ranges directly as measurements. That gives 4 ranges from 6 frames instead of 12, and gates outliers per range rather than per fix.

### Exchange per tag

1. Tag broadcasts **Poll**.
2. A0, A1, A2, A3 each send **Response** in a fixed sub-slot.
3. Tag broadcasts one **Final** carrying the RX timestamps of all four Responses.
4. Each anchor computes its own DS-TWR range from Final.

Getting ranges to A0 costs no extra airtime: A1–A3 put the range from the previous round into their next Response frame, and A0 overhears it (all anchors are already in range of each other). Latency is one superframe.

### Solver on A0

- **First fix:** linearise by subtracting one range equation from the others and solve the small linear system; refine with 2–3 Gauss–Newton steps.
- **Tracking:** EKF with a constant-velocity state; each range is a scalar update ‖p − a\_k‖. Reject a range when its normalised innovation squared fails a chi-squared test at 95%, the approach Shalaby et al. validate.
- **Weights:** use each range's variance, from the power-dependent curve if you fitted one, otherwise a fixed value from calibration residuals.
- **Dimension:** 4 anchors leave only one redundant range in 3D, so outlier rejection is weak. Tracking in 2D with a fixed tag height leaves two spares and is noticeably more robust.
- **Stillness (optional):** the tag's accelerometer can flag "not moving" so the filter shrinks process noise and the reported position stops jittering.

A0's nRF52832 has a Cortex-M4F with hardware single-precision floats, which is ample for four 3- or 6-state filters at tens of hertz. If you would rather keep firmware simple, A0 can stream raw ranges and the host runs the filter.

## UWB scheduling

Use two schedules on one TDMA timeline: a round-robin broadcast round for calibration, and a superframe with one slot per tag for tracking. A0 owns the clock and sends a beacon at the start of each superframe.

&#91;embedded content: UWB TDMA schedule · calibration and tracking phases\]

At ALADIn's measured 2.5 ms per board, one 8-board calibration round should take about 20 ms, so 200 warm-up plus 1,000 measured rounds finish in under half a minute. The tracking update rate per tag is one fix per superframe; measure the real slot time on your boards with BLE active before fixing the superframe length.

## Bluetooth's role

Carry board-to-board data over UWB and keep BLE for discovery, commands and the single uplink from A0 to the host. Decawave's own guidance for the DWM1001 is to use BLE mainly for deployment, because the BLE link layer runs at the highest interrupt priority and badly timed interrupts break UWB timing.

### Three ways to get data to A0

| Option | Board → A0 path | BLE load on A0 | Verdict |
| --- | --- | --- | --- |
| A. UWB piggyback | Ranges and status ride in Response, Final and calibration frames A0 already hears | One host connection | Recommended |
| B. BLE advertising | Each board puts summaries in extended advertising; A0 scans | Host connection plus continuous scanning | Workable fallback; best-effort delivery |
| C. BLE connections | A0 is central to 7 boards and peripheral to the host | 8 connections | Avoid: RAM and radio-time pressure on a 64 KB nRF52832 |

### What BLE does in option A

- **Discovery:** at power-up every board advertises its ID, role, battery, firmware version and a "calibrated" flag. A0 scans, builds the roster and assigns UWB slot numbers.
- **Commands:** A0 advertises short command packets (start calibration, enter tracking, re-solve). Other boards scan only in short, scheduled windows, never during their UWB slots.
- **Fallback:** if a board drops off UWB, its advertisements still show A0 it is alive.
- **Uplink:** A0 runs a custom GATT service for the host:
  - positions: notify, per tag, with a quality figure
  - raw ranges: notify, optional, for host-side filtering and debugging
  - calibration report: per-pair mean, variance and RX power; positions; delay offsets
  - control point: write, to start calibration or change modes

### Link budget

Positions for 4 tags at 20 Hz, about 16 bytes each, are roughly 1.3 kB/s; the full calibration report is well under 1 kB. Plain notifications handle this easily. Request 2M PHY and a 247-byte MTU when the host supports them. The nRF52832 supports 2M PHY and extended advertising but not Coded PHY (long range), so keep the host within ordinary BLE range of A0.

Sources: [Decawave on BLE vs UWB timing (Qorvo forum)](https://forum.qorvo.com/t/getting-to-grips-with-dwm1001-various-questions/4708/8), [nRF52832 BLE 5 feature support (Nordic DevZone)](https://devzone.nordicsemi.com/f/nordic-q-a/66627/which-generation-mobile-phone-will-be-able-to-get-all-the-benefits-of-ble5-for-the-nrf52832).

## Zephyr implementation notes

Build on a Zephyr port of Decawave's DW1000 API rather than Zephyr's upstream DW1000 driver, and treat the UWB reply path as the one hard real-time job on each board.

### Starting points

| Codebase | What it gives you | Notes |
| --- | --- | --- |
| [foldedtoad/dwm1001](https://github.com/foldedtoad/dwm1001/blob/master/README.md) | Decawave driver ported to Zephyr; SS-TWR, DS-TWR and a DS-TWR responder with BLE | Targets Zephyr 3.6; defines its own nrf52\_dwm1001 board |
| [ALADIn](https://ewsn.org/file-repository/ewsn2023/EWSN2023-final9466.pdf) (ds-kiel/aladin-uwb on GitHub) | All-to-all ranging and on-device delay least squares on DWM1001 | Closest match to the calibration phase |
| Upstream Zephyr `decawave_dwm1001_dev` board | Board files, pinout, BLE | Its DW1000 driver is an IEEE 802.15.4 network driver; timestamp readout and delayed TX were [added only for testing](https://pigweed.googlesource.com/third_party/github/zephyrproject-rtos/zephyr/+/8f983c3654e5e2700ce95b27cb0a23493f055b9d) |
| Decawave PANS firmware | Ready-made RTLS with auto-positioning | Closed source, at most 4 ranges per tag; not usable for this design |

### Timing and coexistence

- **Let the DW1000 time transmissions.** Send every Response and Final as a delayed TX at an absolute DW1000 time, so CPU latency affects only whether you meet the deadline, never the timestamp.
- **Size the reply delay with margin.** BLE controller interrupts preempt your DW1000 handler. Measure worst-case latency with GPIO toggles and a logic analyser, then add margin; asymmetric DS-TWR tolerates long, unequal reply delays, so margin costs update rate, not accuracy.
- **Guard against silent failures.** Users report that a delayed TX scheduled too close to the minimum can fail without a TX-done interrupt. Add a timeout that resets the radio state if no interrupt arrives.
- **Quiet BLE on the other 7 boards** during tracking: advertise and scan only in scheduled gaps between their UWB slots.
- **On A0,** use a long-ish BLE connection interval and keep the time-critical part of the DW1000 interrupt short: read timestamps, schedule TX, defer the rest to a thread.

### Resources and numerics

- The nRF52832 has 64 KB RAM and 512 KB flash. Keep `CONFIG_BT_MAX_CONN=1` on A0 and use broadcaster/observer roles only on the other boards.
- DW1000 timestamps are 40-bit. Do interval arithmetic in 64-bit integers and convert only small differences to float; the M4F's FPU is single precision.
- ALADIn's 14-node solve took about 205 ms and 37.75 KB when building matrices on the fly, and a few KB with a cached pseudo-inverse. Eight nodes is far smaller.
- Store per-board delay offsets and A0's solved geometry with Zephyr's settings subsystem on NVS so they survive reboots.

A starting `prj.conf` for A0 (check option names against your Zephyr version):

```text
CONFIG_SPI=y
CONFIG_GPIO=y
CONFIG_FPU=y
CONFIG_BT=y
CONFIG_BT_PERIPHERAL=y
CONFIG_BT_OBSERVER=y
CONFIG_BT_EXT_ADV=y
CONFIG_BT_MAX_CONN=1
CONFIG_BT_CTLR_PHY_2M=y
CONFIG_BT_L2CAP_TX_MTU=247
CONFIG_FLASH=y
CONFIG_FLASH_MAP=y
CONFIG_NVS=y
CONFIG_SETTINGS=y
CONFIG_SETTINGS_NVS=y
```

The other boards drop `BT_PERIPHERAL`, set `CONFIG_BT_BROADCASTER=y`, and set `CONFIG_BT_MAX_CONN` as low as your controller allows.

## Procedure, validation and risks

Split calibration into a one-time bench session for antenna delays and an in-place session for anchor geometry. Delays belong to the boards; geometry belongs to the installation.

### Recommended procedure

1. **Bench session, once per set of boards.** Lay all 8 boards flat on a floor or table, 1.5–4 m apart, same orientation, clear line of sight. Run the joint 2D solve (7 spare equations) and store each board's delay offset in its flash. Tape-measure one pair if you can.
2. **Install the anchors** around the tracking area, not in a line, with at least one at a different height if you need 3D.
3. **In-place session.** Put the 4 tags at 2–3 different spots in turn while all 8 boards range. Solve anchor geometry with delays fixed, or re-estimated only under a tight prior.
4. **Track,** with the anchor watchdog running.

### Validation checks

- [ ] Hold-out distances: tape-measure 2–3 anchor-to-anchor distances not used in the solve and compare.
- [ ] Static tag: leave a tag on a measured spot for 60 s; record mean error and spread.
- [ ] Residuals: list each link's residual after the solve; investigate any above 3σ.
- [ ] Repeatability: run the bench session twice. Shalaby et al. saw delay estimates from sessions a month apart agree within 0.03 ns, under 1 cm.
- [ ] Handedness: confirm the map is not mirrored by walking a tag around the anchors.

### Risks

| Risk | Symptom | Mitigation |
| --- | --- | --- |
| A multipath link during calibration | One link with high spread; delays pulled off | Drop links above about 10 cm SD, robust loss, move the board |
| Delays overfit to the bench layout | Good bench numbers, worse in the field | Factory prior, same orientation as in use, in-place refinement |
| Weak anchor geometry (collinear or flat) | Large error along one axis | Spread anchors; track in 2D with fixed height |
| Mirror-image map | Tracks reflected | Counter-clockwise install convention, or a flip toggle on the host |
| BLE interrupts delay UWB replies | Missed responses, ranging dropouts | Larger reply delay, scheduled BLE windows, watchdog |
| Temperature or supply drift | Slow bias over hours | Stable supply; periodic watchdog re-solve |

### Open choices

- 2D or 3D tracking (decides anchor heights and how much redundancy you have).
- Positions solved on A0, or raw ranges streamed to the host.
- Host type, phone or PC, which sets what BLE PHY and MTU you can count on.
- Update rate needed per tag, which sets the superframe length.

## Sources

Papers

- [ALADIn: Autonomous Linear Antenna Delay Inference on Resource-Constrained UWB Devices](https://ewsn.org/file-repository/ewsn2023/EWSN2023-final9466.pdf), Rathje & Landsiedel, EWSN 2023
- [Self-Localization of Ultra-Wideband Anchors: From Theory to Practice](https://iris.unitn.it/retrieve/d456d2da-9eee-487f-8df1-e7ed63addf23/access23.pdf), Corbalán et al., IEEE Access 2023
- [Calibration and Uncertainty Characterization for UWB Two-Way-Ranging Measurements](https://arxiv.org/pdf/2210.05888v1), Shalaby et al., 2022
- [A Self-Calibrating Localization Solution for Sport Applications with UWB Technology](https://www.ncbi.nlm.nih.gov/pmc/articles/PMC9738763/), Piavanini et al., Sensors 2022
- [A Calibration Method for Antenna Delay Estimation and Anchor Self-Localization in UWB Systems](https://re.public.polimi.it/handle/11311/1221088), Piavanini et al., MetroInd4.0&IoT 2022
- [Node Calibration in UWB-Based RTLSs Using Multiple Simultaneous Ranging](https://www.ncbi.nlm.nih.gov/pmc/articles/PMC8840514/), Shah et al., Sensors 2022
- [Antenna Delay Calibration of UWB Nodes](https://ieeexplore.ieee.org/abstract/document/9415638), Shah et al., IEEE Access 2021
- [A New Calibration Method of UWB Antenna Delay Based on the ADS-TWR](https://pure.bit.edu.cn/zh/publications/a-new-calibration-method-of-uwb-antenna-delay-based-on-the-ads-tw), Gui et al., CCC 2018
- [Robust Simultaneous UWB-Anchor Calibration and Robot Localization for Emergency Situations](https://arxiv.org/html/2503.22272v2), Liu & Cao, 2025
- [Land & Localize: Nano-Drone Swarm with UWB-based Localization](https://arxiv.org/pdf/2307.10255), 2023

Vendor and code

- [APS014: Antenna Delay Calibration of DW1000-Based Products and Systems](https://www.qorvo.com/products/d/da008449), Qorvo / Decawave
- [foldedtoad/dwm1001: Decawave examples on Zephyr](https://github.com/foldedtoad/dwm1001/blob/master/README.md)
- [Zephyr decawave\_dwm1001\_dev board](https://codex.ac6.fr/Zephyr/xref/Zephyr-latest/boards/qorvo/decawave_dwm1001_dev/doc/index.rst)
- [Zephyr DW1000 driver commit](https://pigweed.googlesource.com/third_party/github/zephyrproject-rtos/zephyr/+/8f983c3654e5e2700ce95b27cb0a23493f055b9d)
- [uwb\_calibration Python library](https://github.com/decarsg/uwb_calibration), Shalaby et al.

Forums

- [PANS custom auto-positioning](https://forum.qorvo.com/t/dwm-1001-custom-auto-positioning/4441), Qorvo forum
- [BLE and UWB timing on DWM1001](https://forum.qorvo.com/t/getting-to-grips-with-dwm1001-various-questions/4708/8), Qorvo forum
- [Delayed TX too close to minimum stops interrupts](https://forum.qorvo.com/t/interrupt-stops-triggering-on-dwm1001/3595), Qorvo forum
- [nRF52832 Bluetooth 5 feature support](https://devzone.nordicsemi.com/f/nordic-q-a/66627/which-generation-mobile-phone-will-be-able-to-get-all-the-benefits-of-ble5-for-the-nrf52832), Nordic DevZone
