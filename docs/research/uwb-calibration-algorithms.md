# UWB anchor calibration and tag tracking: algorithm options

Research notes for the ist stage tracker (Team XII), written 2026-11-09.

This is a survey to choose an approach from. No firmware and no new Zephyr project
accompany it.

> **Status (2026-11-26).** Most recommendations below were built; sections 3 and
> 11 describe the code base as it was on 2026-11-09 and are kept as written. What
> was adopted:
>
> | Part | Built as |
> | --- | --- |
> | Ranging (section 5) | Broadcast AltDS-TWR, one poll and up to 8 responses, any board can initiate ([`dwm1001_twr`](../../dwm1001_twr/README.md)) |
> | Antenna delay (section 6) | A4 with the factory value as a prior: weighted least squares over tape-measured pairs (`istcal bench`), stored on each board in a settings partition (the "no free flash" problem of section 3 was solved by the fleet layer's 16 KB settings partition) |
> | Range bias (section 7) | Receive and first-path power are logged with every range; no bias curve yet |
> | Anchor positions (section 8) | P2/P4 hybrid: a flat layout placed by convention from the fixed boards' ranges, then robust least squares (`istcal field`); MDS + Levenberg-Marquardt for `--layout 3d`. Stage alignment from marks (8.8) was not built: the frame is the hub's |
> | Tags (section 9) | Identity from the hardware ID; host-assigned slots by the hub's `track` schedule; no tag check-in (T2) |
> | Tracking (section 10) | Constant-velocity Kalman filter on the PC with range gating, from a least-squares first fix |
> | Where the math runs (section 11) | On the PC, as recommended |

- **Hardware:** Qorvo/Decawave DWM1001-DEV (DW1000 UWB radio + nRF52832).
- **Toolchain:** nRF Connect SDK v3.4.0 (Zephyr 4.4.0) at `C:\ncs\v3.4.0`.
- **Goal:** calibrate 4 anchors, then add and calibrate any number of tags, and
  track them to the accuracy in the root [README](../../README.md).

**How to read it.** Section 1 is the recommendation. Sections 5 to 10 each list the
options for one part of the problem with pros, cons and sources. Section 12 turns
the recommendations into a build order, and section 13 lists what the team still
has to decide.

**About the sources.** Qorvo's website refused automated access while this was
written, so the two central application notes (APS014 and APS011) could not be
opened directly. Claims marked **†** come from forum posts quoting those notes or
from memory, and should be checked against the PDF before we rely on the exact
number. Everything unmarked was read directly: the DWM1001 datasheet and system
overview, the forum threads, the papers' abstracts, this repository and the SDK
source.

## Contents

1. [Summary and recommendation](#1-summary-and-recommendation)
2. [What the requirements demand](#2-what-the-requirements-demand)
3. [Where we are starting from](#3-where-we-are-starting-from)
4. [The calibration problem in layers](#4-the-calibration-problem-in-layers)
5. [Ranging protocol options](#5-ranging-protocol-options)
6. [Antenna delay calibration options](#6-antenna-delay-calibration-options)
7. [Range bias and blocked line of sight](#7-range-bias-and-blocked-line-of-sight)
8. [Anchor position calibration options](#8-anchor-position-calibration-options)
9. [Adding and calibrating tags](#9-adding-and-calibrating-tags)
10. [Position solver options](#10-position-solver-options)
11. [Where the math should run](#11-where-the-math-should-run)
12. [Recommended build order](#12-recommended-build-order)
13. [Open questions for the team](#13-open-questions-for-the-team)
14. [References](#14-references)

## Terms used

| Term | Meaning |
|---|---|
| TWR | Two-way ranging: two radios exchange frames and compute distance from the round-trip time. |
| SS-TWR / DS-TWR | Single-sided (2 frames) / double-sided (3 frames) two-way ranging. |
| TDoA | Time difference of arrival: position from the difference in arrival times at several anchors. |
| Antenna delay | Fixed time a signal spends in the board between the DW1000 timestamp point and the antenna. Differs slightly per board. |
| LOS / NLOS | Line of sight / non line of sight (the direct path is blocked). |
| DOP | Dilution of precision: how much the anchor geometry multiplies range error into position error. |
| DTU | DW1000 time unit: 1/(128 × 499.2 MHz) ≈ 15.65 ps, which is 4.69 mm of travel at the speed of light. |
| Stage frame | The coordinate system the operator cares about, for example origin at centre line × plaster line. |

---

## 1. Summary and recommendation

Calibration is not one problem but four, and with only four anchors they have to
be solved separately:

1. **Antenna delay of every board.** A constant offset per board.
2. **Range bias that depends on signal strength**, plus detection of blocked paths.
3. **Anchor positions in stage coordinates.** Redone every time the rig is hung.
4. **Tag onboarding.** Identity, a time slot, and the tag's own antenna delay.

Four anchors give six anchor-to-anchor distances. That is enough to recover the
anchors' layout, or (at known distances) their antenna delays, but not both at
once (section 6.6). So antenna delay is a bench step, and anchor layout is an
installation step.

**Recommended approach**

| Part | Recommendation | Section |
|---|---|---|
| Ranging | Keep the asymmetric DS-TWR that `dwm1001_twr` already implements. Restructure it so a tag sends one poll, all anchors answer in turn, and the tag sends one final, inside fixed time slots. | 5 |
| Antenna delay | Start from the factory value in the DW1000's one-time-programmable memory. Then put all boards at tape-measured positions and solve every board's offset at once with a closed-form least-squares formula. | 6 |
| Range bias | Log signal levels with every range from day one. Calibrate at about 5 m where the bias is near zero. Add a correction curve only if measurements show we need it. | 7 |
| Anchor positions | Anchors range each other, a small least-squares solve recovers the layout using laser-measured mounting heights, then a tag placed on two or three known stage marks aligns the layout to the stage. | 8 |
| New tags | Register the tag by its hardware ID, give it a slot, and calibrate its antenna delay by ranging against the calibrated anchors from a known mark. | 9 |
| Tracking | Extended Kalman filter on the host PC with outlier gating, started from a least-squares fix. | 10 |
| Where the math runs | Firmware produces raw ranges and signal diagnostics. All calibration math and tracking runs on the host. | 11 |

**Capacity.** Time-slotted two-way ranging should support roughly 8 to 15 tags at
10 Hz on this hardware. The stock PANS firmware demonstrates 15 on the same
module. "Any number" beyond that means either a lower rate per tag or a move to
TDoA, which is a much larger project (section 5.6).

**Biggest risks to the 1 ft / 95 % requirement.** Random noise is not the problem;
systematic errors are:

- Antenna delay: the 24-unit gap between the demo's default (16436) and a factory
  value read from a real board (16460) is worth about 22 cm of range on its own.
- Height: anchors hung high and tags worn low turn a wrong tag-height assumption
  into horizontal error.
- Bodies: a performer's body between tag and anchor adds tens of centimetres.

---

## 2. What the requirements demand

| ID | Requirement (from the root README) | Consequence here |
|---|---|---|
| HRS-03 | At least 4 tags at once across 15 m × 15 m | Needs multi-tag scheduling. Ranges reach about 21 m (the diagonal). |
| HRS-04 | Horizontal error ≤ 1 ft (30.5 cm) for 95 % of samples | Sets the error budget below. |
| HRS-05 | Tag runs 4 h on one charge | Tag radio must sleep between exchanges. Rules out always-listening schemes unless the battery grows. |
| HRS-06 | Works in a blackout | Calibration cannot depend on cameras or visible markers. |
| SRS-01 | ≥ 10 position updates per second per tag, with ID, timestamp, stage coordinates; with motion gating on, a still tag may drop to 1 per second (MOT-09) | 100 ms cycle per tag. Output must be in a stage frame, so the anchor layout must be aligned to the stage. |
| SRS-02 | Labelled tags on a calibrated stage map | Needs a tag registry (ID → label) and the alignment step. |
| SRS-03 | Position is stale after 500 ms; with motion gating on, a tag reported still stays valid for the still period + 500 ms (1.5 s), until it reports motion (MOT-09) | Up to about four missed cycles are tolerable. The tracker must carry measurement age and each tag's still flag. |
| System diagram | Up to 15 tags at 10 Hz, 4+ anchors, a listener feeding the MCU over UART | Sets the stretch target and the data path. |

### Error budget

With four anchors at the corners of a square, the geometry multiplier (horizontal
DOP) is about 1.0 at the centre and 1.5 or worse near the edges. For 5 cm of
random range noise, the 95 % error radius at the centre is about 9 cm. The
remaining 20 cm of budget is spent on these:

| Error source | Size if ignored | How it is controlled |
|---|---|---|
| Random range noise, clear path | a few cm per range (datasheet: ranging accuracy within 10 cm) | Filtering (section 10) |
| Antenna delay offset | 5 to 25 cm, constant per board pair | Section 6 |
| Signal-strength range bias | roughly ±10 cm between 2 m and 20 m † | Section 7 |
| Clock offset, uncorrected SS-TWR | metres | Protocol choice (section 5) |
| Anchor position error | passes about 1:1 into tag position | Section 8 |
| Wrong tag height in a 2D solve | about 17 cm per range for a 30 cm height error at 5 m out, 3 m below the anchor | 3D solve or height state (section 10.7) |
| Blocked path, body shadowing | +20 cm to over 1 m, always too long | Detection and gating (sections 7, 10) |
| Geometry near edges | multiplies all of the above by 1.5 to 3 | Anchor placement (section 8.9) |

---

## 3. Where we are starting from

**In this repository**

- [`dwm1001_twr/`](../../dwm1001_twr/README.md) is a two-board asymmetric DS-TWR
  bench demo built on the vendored Decawave driver (version 05.01.00). It uses
  channel 5, 64 MHz PRF, 6.8 Mbps, preamble 128, code 9. Those are the same radio
  settings the factory PANS firmware uses ([DWM1001-SYS]), which matters because
  factory calibration only covers that configuration ([Forum-OTP]).
- Antenna delay is hard-coded to 16436 for TX and RX on every board.
- The reply delay is 6000 UWB microseconds (about 6 ms), with one exchange every
  500 ms. The radio is polled over SPI with no DW1000 interrupt. Only the
  responder learns the distance, and it only prints it.
- TX power is hard-coded (`0x25456585`, smart power on) and not read from the
  factory calibration.
- [`overAir/`](../../overAir/README.md) is the BLE update and fleet-management app.
  Its signed image is about 192 KB of a 200 KB slot. It derives a stable device
  serial from the chip's hardware ID and exposes `fleet_record_uwb_range_mm()`
  for ranging results. It reuses the board's 24 KB storage partition for crash
  dumps, so there is currently no free flash area for settings.

**In the SDK**

- Zephyr's own `decawave,dw1000` driver (`drivers/ieee802154/ieee802154_dw1000.c`)
  is an IEEE 802.15.4 network driver. It writes a fixed antenna delay of 16450 and
  has no ranging protocol. Disabling it and driving the radio through the vendor
  API, as `dwm1001_twr` does, is the practical route.
- CMSIS-DSP ships with the SDK (`modules/lib/cmsis-dsp`) if small matrix math is
  ever needed on the microcontroller.

**About the module** ([DWM1001-DS], [DWM1001-SYS])

- The crystal is trimmed in production to about 3 ppm.
- TX power on DWM1001C modules is calibrated in production and stored in the
  DW1000's one-time-programmable (OTP) memory.
- Antenna delay is pre-calibrated for the stock firmware's radio configuration and
  stored in OTP. Forum users read it at OTP address `0x1C`; one DWM1001-DEV
  returned `0x404C404C`, that is 16460 ([Forum-OTP]).
- Mean current is 134 mA receiving, 82 mA transmitting, 13 mA idle, 12 µA in deep
  sleep.
- The nRF52832 has 64 KB of RAM and a single-precision floating-point unit. The
  demo's `double` arithmetic runs in software.

---

## 4. The calibration problem in layers

| Layer | What is unknown | When it changes | Section |
|---|---|---|---|
| Clock offset between two boards | Different on every exchange | Handled by the ranging protocol | 5 |
| Antenna delay per board | One constant per board, small drift with temperature | Once per board, re-check occasionally | 6 |
| Signal-strength bias and blocked paths | Depends on distance and obstructions | Modelled once, detected continuously | 7 |
| Anchor positions in the stage frame | Per installation | Every time anchors are hung or bumped | 8 |
| Tag onboarding | Identity, slot, tag antenna delay | Whenever a tag is added | 9 |
| Tag position | Continuous | 10 times a second | 10 |

Each layer assumes the ones above it are done. Anchor positions computed from
ranges that still carry a 20 cm antenna-delay error will be wrong by a similar
amount, and no later step can undo that.

---

## 5. Ranging protocol options

All later calibration consumes ranges, so the protocol sets the quality and the
quantity of data everything else gets.

### 5.1 Single-sided two-way ranging (SS-TWR)

A sends a poll. B replies after a known delay and puts its own receive and
transmit times in the reply. A computes `ToF = (T_round − T_reply) / 2`.

The two boards' clocks differ by a few parts per million, which corrupts the
result by about `½ × clock_offset × T_reply`. At 3 ppm and the demo's 6 ms reply
delay that is 9 ns, or 2.8 m. The fix is to measure the clock offset from the
received carrier (`dwt_readcarrierintegrator()`, present in our vendored driver)
and scale `T_reply` by it. The residual is then 1.5 cm per 0.1 ppm of estimation
error per millisecond of reply delay.

- **Pros:** Fewest frames (N + 1 for N anchors). The tag has all ranges
  immediately and can report them in one frame. Shortest tag receive time. The
  stock PANS firmware works this way ([DWM1001-SYS]).
- **Cons:** Accuracy depends on a short, repeatable reply delay and on the quality
  of the clock-offset estimate, which itself shifts with signal power
  ([Sidorenko2019]). With four anchors replying in turn, the last anchor has the
  longest reply delay and the largest residual.
- **Sources:** [APS011], [DWM1001-SYS], [Sidorenko2019].

### 5.2 Symmetric double-sided ranging (SDS-TWR)

Two back-to-back single-sided exchanges, averaged. The clock error cancels only
if both reply delays are equal; the residual grows with their difference.

- **Pros:** Simple arithmetic, no clock-offset measurement.
- **Cons:** Needs equal reply delays, which is impossible when several anchors
  answer one poll in sequence.
- **Verdict:** Superseded by 5.3. Not recommended.
- **Sources:** [APS011], [Sang2019].

### 5.3 Asymmetric double-sided ranging (AltDS-TWR) — what we have

Poll, response, final. The time of flight is
`(Ra × Rb − Da × Db) / (Ra + Rb + Da + Db)`, which is the formula already in
`dwm1001_twr/src/main.c`. The clock error becomes `clock_offset × ToF`, which is
femtoseconds. Reply delays can be long and unequal.

- **Pros:** Tolerant of slow SPI, of BLE activity delaying a reply, and of
  staggered multi-anchor replies. No clock-offset estimate needed. Already
  implemented, with its arithmetic tested for timestamp rollover.
- **Cons:** One more frame per exchange. The side that computes the range is the
  responder (the anchor), so the result must travel back: either one extra report
  frame per anchor in the same slot, or piggybacked on the anchor's next response,
  which makes the range one cycle (100 ms) old.
- **Sources:** [Neirynck2016], [Sang2019] (shows it outperforms the symmetric
  form on DW1000 hardware).

### 5.4 One poll, many anchors

Independent of 5.1 or 5.3: the tag broadcasts one poll, each anchor replies in its
own sub-slot, and (for DS-TWR) the tag broadcasts one final carrying its receive
time for every reply.

| Scheme for 4 anchors | Frames per position fix |
|---|---|
| Four separate DS-TWR exchanges (today's code, repeated) | 12 |
| Broadcast DS-TWR, ranges piggybacked on the next cycle | 6 |
| Broadcast DS-TWR with one report per anchor | 10 |
| Broadcast SS-TWR plus one tag report | 6 |

- **Pros:** Two to three times less airtime per fix. All four ranges are taken
  within a few milliseconds, so a moving performer is measured at effectively one
  instant.
- **Cons:** Needs slot timing shared by all boards, and frame formats with
  addresses.
- **Sources:** [DWM1001-SYS] (PANS "Group Poll"), [Shah2019].

### 5.5 Two-way ranging with one anchor, others overhear

The tag ranges with one anchor. The other anchors only listen to both frames and
derive arrival-time differences relative to the active anchor, which needs no
separate clock synchronisation.

- **Pros:** About 3 frames per fix regardless of anchor count.
- **Cons:** Position quality becomes that of TDoA (worse geometry than ranging).
  Every anchor needs a way to send its timestamps to the host. Antenna delays must
  be known separately for TX and RX.
- **Sources:** [PreciseRanging2024], [Shah2019].

### 5.6 Time difference of arrival (TDoA)

*Uplink:* the tag sends one short blink; synchronised anchors timestamp it.
*Downlink:* anchors transmit on a schedule; tags only listen and locate
themselves, like GPS.

- **Pros:** Scales to hundreds of tags (uplink: one frame per fix) or without
  limit (downlink). Uplink tags are extremely low power.
- **Cons:** Anchors must agree on time to well under a nanosecond (1 ns is 30 cm).
  That needs either a clock cable or a wireless sync protocol with a per-anchor
  clock model. Anchors need a data link to the host. Geometry is weaker than
  ranging, especially near and outside the anchor rectangle, and four anchors
  leave almost no redundancy. Downlink tags keep the receiver on (about 134 mA,
  so roughly 540 mAh for 4 h against roughly 80 mAh for slotted TWR, both
  estimated from datasheet currents) and still need a way to report their
  position.
- **Verdict:** The growth path if we outgrow about 15 tags. Not a first build.
- **Sources:** [McElroy2014], [Tiemann2016], [Bitcraze-LPS], [QorvoAppNotes]
  (APS007), [Hamer2018].

### 5.7 Concurrent ranging

All anchors reply at the same instant and the tag separates them in the channel
impulse response.

- **Pros:** N + 1 frames with no reply scheduling.
- **Cons:** Research-grade. Needs impulse-response processing and is fragile when
  replies overlap.
- **Verdict:** Not recommended.
- **Sources:** [Corbalan2018], [Corbalan2020].

### 5.8 Comparison and recommendation

| Option | Clock error handling | Frames per fix (4 anchors) | Tag count at 10 Hz | Effort from today's code |
|---|---|---|---|---|
| SS-TWR + carrier correction | Estimated, residual depends on reply delay | 6 | about 15 (PANS does this) | Medium |
| AltDS-TWR, broadcast | Cancels | 6 to 10 | about 8 to 15, to be measured | Low to medium |
| Overhearing | Cancels for the active anchor | about 3 | 30+ | High |
| TDoA | Needs anchor sync | 1 (uplink) | 100+ | Very high |

**Recommendation:** broadcast AltDS-TWR (5.3 in the 5.4 form). It reuses tested
code, it forgives the timing jitter that BLE and a busy nRF52832 will introduce,
and its ranges need no clock-offset model, which keeps the calibration data
clean. Keep SS-TWR with carrier correction as the fallback if airtime becomes the
limit.

The same exchange run **anchor to anchor** gives the data for sections 6 and 8, so
the protocol should let any board act as initiator.

Three things in the current demo have to change whichever option is chosen:

- The 6 ms reply delay. PANS fits 15 four-anchor exchanges into 100 ms on this
  module, so a few hundred microseconds to 1 ms per reply is achievable, but it
  has to be measured with our SPI setup. (The board's devicetree uses the
  interrupt-per-byte `nordic,nrf-spi` driver; switching to `nordic,nrf-spim` in an
  overlay is worth testing.)
- Busy-polling. The tag cannot poll the status register in a loop for 4 hours on
  a battery. Tags need the DW1000 interrupt line (P0.19) and radio sleep between
  slots.
- Results only on a console. Ranges must leave the board in a frame or over UART.

---

## 6. Antenna delay calibration options

### 6.1 The model

In two-way ranging only the sum of a board's TX and RX delay matters. If board
`i` is programmed with a total delay that is wrong by `Δa_i`, every range to it is
off by a constant:

```
measured_ij = true_ij + b_i + b_j + noise        with  b_i = (c / 2) × Δa_i
```

Worked example: the demo programs 16436 units each for TX and RX. If a board's
real value is 16460 (the factory number one forum user read), then
`Δa = 48 units = 0.75 ns`, `b = 11.3 cm`, and two such boards read **22.5 cm
long**. That alone is three quarters of the 1 ft budget.

Two consequences of this model:

- The correction is a plain subtraction. It can be applied on the host
  (`range − b_i − b_j`) with every board left at the nominal 16436. No per-board
  firmware build and no on-device storage is needed.
- How the total is split between TX and RX does not matter for TWR. It matters
  only for TDoA.

### 6.2 Option A1 — use the factory value

Read OTP address `0x1C` with `dwt_otpread()` and program it as the delay.

- **Pros:** Free. Per-board. No procedure.
- **Cons:** Forum users report 25 to 30 cm of bias remaining in the plain TWR
  examples even with it applied. Qorvo staff explain that PANS also applies range
  bias and power compensation on top, and that only the 64 MHz PRF, channel 5
  configuration is calibrated. The word layout and whether the number is
  per-direction are not documented; 16460 is within 0.2 % of the 16436 default, so
  it is almost certainly the per-direction value to use for both TX and RX, but
  that should be confirmed with one two-board test at a taped distance.
- **Verdict:** Use as the starting value and as a sanity check on our own result.
  Not sufficient alone.
- **Sources:** [Forum-OTP], [Forum-OTP2], [DWM1001-DS].

### 6.3 Option A2 — two boards at one known distance

Range two boards at a taped distance and adjust until the reading matches.

- **Pros:** Simplest possible procedure. What the datasheet describes.
- **Cons:** One equation, two unknowns. It only gives `b_i + b_j`, so you must
  assume the boards are identical and split it evenly. Any error in the first pair
  is inherited by every board later calibrated against them.
- **Sources:** [DWM1001-DS].

### 6.4 Option A3 — the APS014 three-board method

Place three boards in a triangle with taped sides (the note's example uses about
7.9 m †). Average many ranges per pair to get a measured distance matrix. Search
for the three delays that make the measured matrix match the true one. The note
describes a random search: 1000 candidate delay sets, keep the best quarter,
perturb, repeat for 100 iterations.

- **Pros:** The vendor's reference method. Solves each board individually with no
  "golden" board. Three boards is the minimum that works.
- **Cons:** The random search is unnecessary (see A4). Forum implementers report a
  sign error in the note's formula as written, and results that differ from the
  note's own example. Three boards give no redundancy, so a bad measurement goes
  unnoticed.
- **Sources:** [APS014] †, [Forum-APS014], [svhoy] (an implementation).

### 6.5 Option A4 — closed-form least squares over all boards (recommended)

Because the model in 6.1 is linear, the APS014 problem has an exact solution and
extends to any number of boards. Put N ≥ 3 boards at taped positions, range every
pair, and let `e_ij = mean(measured_ij) − taped_ij`. Then with `S_i` the sum of
`e_ij` over the other boards and `S` the sum of all `S_i`:

```
b_i = ( S_i − S / (2 (N − 1)) ) / (N − 2)
```

For three boards this reduces to `b_1 = (e_12 + e_13 − e_23) / 2`. This derivation
is ours, not from a cited source. It was checked numerically while writing this:
it recovers the offsets exactly from noise-free data for 3, 4, 5 and 8 boards,
and matches an iterative least-squares solve on noisy data.

- **Pros:** No search, no tuning, a dozen lines of code. With our four anchors
  there are 6 equations for 4 unknowns, so the leftover residuals show whether a
  measurement was bad. Adding more boards to the same session (future tags)
  improves every estimate.
- **Cons:** Needs carefully taped geometry with clear line of sight between every
  pair, and bench space of roughly 5 m × 5 m. Signal-strength bias at the chosen
  spacing is absorbed into the result (see the rules below).
- **Sources:** [APS014] † for the measurement setup; [Shalaby2023] for a fuller
  treatment of the same pairwise model.

### 6.6 Option A5 — calibrate against already-calibrated boards

For a new board, range it against one or more calibrated boards at a known
distance. Each range gives `b_new = measured − true − b_known` directly.

- **Pros:** One unknown, so one range is enough and four (against all anchors)
  give a cross-check. This is how tags get added (section 9).
- **Cons:** Inherits whatever error the reference boards have.
- **Sources:** [APS014] † (its reference-device procedure).

### 6.7 Option A6 — estimate delays in place, together with anchor positions

Tempting, because it would remove the bench step. It does not work for four
anchors. Unknowns are the layout (5 numbers in 2D after fixing origin and
rotation) plus 4 delays, total 9, against 6 measured distances.

| Anchors | Distances | Unknowns in 2D (layout + delays) | Solvable? |
|---|---|---|---|
| 4 | 6 | 5 + 4 = 9 | No |
| 5 | 10 | 7 + 5 = 12 | No |
| 6 | 15 | 9 + 6 = 15 | Borderline |
| 7 | 21 | 11 + 7 = 18 | Yes |

Adding tag measurements helps (each tag position adds 4 ranges and 2 unknowns),
but a wrong delay and a slightly different layout explain the data almost equally
well, so the split is poorly determined.

- **Verdict:** Not for four anchors. Do the bench step.
- **Sources:** [Hamer2018], [Ridolfi2021] (survey of self-calibration).

### 6.8 Option A7 — power-aware and learned calibration

Model the range error as antenna delay plus a function of received power, fitted
to data, sometimes with a Gaussian process or a small neural network.

- **Pros:** Captures what a single constant cannot. Reported gains of 40 to 46 %
  in localisation accuracy on DW1000-class hardware. One open-source Python
  library exists.
- **Cons:** Needs ground truth (motion capture in the papers) or a careful
  self-calibration procedure. More machinery than a first build warrants.
- **Verdict:** A later refinement, and only if section 7's logging shows a clear
  power-dependent residual.
- **Sources:** [Shalaby2023] with code [uwb_calibration], [Sidorenko2019],
  [Ledergerber2018], [Zhao2021].

### 6.9 Practical rules for any antenna delay session

- Let boards warm up for 15 minutes first; DW1000 ranges drift during warm-up
  ([Sidorenko-warmup]). Delay also moves with temperature, about 2 mm per °C †.
- Mount every board in the orientation it will be used in. The DWM1001's printed
  antenna is not uniform in all directions.
- Space boards about 5 m apart. Forum posts citing APS011 put the signal level
  with zero range bias at about −77 dBm, which is roughly 5 m for this setup, so
  the calibration then contains little bias ([Sidorenko2019] reports the same
  −80 to −75 dBm zone).
- Keep boards at least 1 m above the floor and away from metal.
- Average 500 to 1000 ranges per pair and use the median.
- Do not write to OTP. It is one-time and already holds the factory values.
- Store results on the host, keyed by the device's hardware ID.

---

## 7. Range bias and blocked line of sight

### 7.1 Bias that depends on signal strength

The DW1000 reads slightly short on strong signals and slightly long on weak ones,
about ±10 cm across the useful range at 64 MHz PRF †. Across our stage, ranges run
from about 2 m to 21 m, so this could swing by 15 cm.

| Option | Pros | Cons |
|---|---|---|
| Ignore it; calibrate antenna delay near 5 m | Zero work | Leaves several cm of distance-dependent error |
| Decawave's lookup table | Vendor data for channel 5 / 64 MHz | Removed from the driver version we vendor (its header says bias values are platform dependent and left to the user), so the table must be re-entered from [APS011]. Tuned to Decawave's reference board. |
| Our own fit: error against distance or estimated receive level | Matches our boards, antennas and TX power | Needs a measurement sweep at 6 to 8 taped distances |
| Learned model (section 6.8) | Best reported accuracy | Needs ground truth; heavy |

**Recommendation:** log receive level and first-path power with every range from
the first firmware build (`dwt_readdiagnostics()` is in the vendored driver). Run
one distance sweep. Fit our own curve only if the sweep shows more than about
5 cm of trend.

TX power affects this bias, so all boards should use the same, factory-calibrated
TX power from OTP and not the hard-coded demo value. That is also what keeps the
module inside its certified emission limit.

**Sources:** [APS011] †, [Forum-OTP], [Sidorenko2019], [FPP-NLOS2024].

### 7.2 Detecting a blocked path

A blocked direct path makes a range too long, never too short.

| Method | How | Pros | Cons |
|---|---|---|---|
| Power difference | Total receive power minus first-path power: under 6 dB suggests clear, over 10 dB suggests blocked (DW1000 User Manual rule) | One register read per frame, no model | Misses some blocked cases; forum users report normal-looking values behind obstacles |
| Absolute first-path power | Thresholds on first-path power alone | Simple | Thresholds are site-specific |
| Solver consistency | Reject a range whose residual is far larger than expected (section 10) | Catches what radio metrics miss | With 4 anchors there is one spare range, so only one bad range at a time can be caught |
| One-sided weighting | Trust ranges that are shorter than predicted more than longer ones | Matches the physics; PANS's solver uses the idea | Needs care to stay stable |

**Recommendation:** use the power difference to down-weight a range and the
solver's consistency check to reject it.

**Sources:** [DW1000] (User Manual section on receive power), [QorvoAppNotes]
(APS006 parts 1 to 3), [FPP-NLOS2024], [DWM1001-SYS] (location engine).

### 7.3 The performer's own body

A body between tag and anchor weakens a 6.5 GHz signal heavily and adds
position-dependent error. Published work finds the error depends on where the tag
is worn and the wearer's heading, with head and upper-body positions doing best.

Implications for us, which no algorithm fully removes:

- Mount anchors high enough to see over people and set pieces.
- Wear the tag high (shoulder, upper back, headset).
- More than four anchors is the real cure, because it lets the solver discard
  shadowed ranges and still have three good ones.

**Sources:** [Otim2019], [DeCock2023].

---

## 8. Anchor position calibration options

Assumes ranges are already corrected for antenna delay (section 6).

### 8.1 How much information four anchors give

| Case | Unknowns after fixing origin and rotation | Distances | Spare equations |
|---|---|---|---|
| 4 anchors, flat (2D) | 5 | 6 | 1 |
| 4 anchors, full 3D | 6 | 6 | 0, and the mirror image fits equally well |
| 4 anchors, heights measured separately | 5 | 6 | 1 |

Two lessons. First, measure the mounting heights directly (a laser distance meter
to the floor takes a minute) and do not ask the radios for them. Second, one spare
equation can reveal that something is inconsistent but cannot say which range is
wrong, so a single bad anchor-to-anchor range (a truss in the way) will distort
the layout. Options P5 to P7 exist to add independent information.

Any layout recovered from distances alone is free to slide, rotate and mirror.
Tying it to the stage is a separate step (8.8).

### 8.2 Option P1 — measure by hand

Tape, laser distance meter or total station; type the coordinates in.

- **Pros:** No algorithm. Directly in stage coordinates. A good total station
  survey is the most accurate option here. Unaffected by radio bias.
- **Cons:** Slow and awkward for anchors on truss or balcony rails. Measures the
  enclosure, not the antenna's electrical centre. Error-prone under time pressure,
  which is exactly a load-in.
- **Verdict:** Keep as the fallback and as the ground truth for testing the other
  options.
- **Sources:** [Pozyx], [Ridolfi2021].

### 8.3 Option P2 — closed-form layout by convention

What the stock PANS "auto-positioning" does in spirit. Anchor 0 is the origin,
anchor 1 defines the +x axis, anchor 2 is placed by intersecting two circles and
taking the side given by a naming convention (anchors numbered anticlockwise),
anchor 3 by trilateration.

- **Pros:** A few lines of arithmetic. No library.
- **Cons:** Ignores the spare equation, so noise in the first distances passes
  straight into every later anchor. The mirror choice depends on the operator
  numbering anchors correctly. Qorvo's own forum advises against relying on
  auto-positioning for larger setups, and users report results off by metres.
- **Sources:** [DWM1001-SYS], [Forum-Autopos].

### 8.4 Option P3 — classical multidimensional scaling (MDS)

Square the distance matrix, double-centre it, take the top two (or three)
eigenvectors. That gives coordinates that best reproduce all distances at once.

- **Pros:** Closed form, uses all six distances together, no starting guess. For
  four anchors it is a 4 × 4 eigenproblem.
- **Cons:** Minimises error in squared distances, which over-weights long ranges.
  Cannot use known heights or per-range confidence. Needs every pair measured.
- **Verdict:** Ideal as the starting guess for P4.
- **Sources:** [Dokmanic2015] (tutorial with code), [Shang2003].

### 8.5 Option P4 — nonlinear least squares refinement

Minimise `Σ w_ij (‖p_i − p_j‖ − d_ij)²` over anchor x and y, with heights fixed to
the laser measurements, starting from P3. Gauss-Newton or Levenberg-Marquardt, or
the SMACOF iteration.

- **Pros:** Statistically the right answer for noisy ranges. Handles known
  heights, missing pairs and per-range weights. Five unknowns, so it converges in
  a few steps and runs anywhere.
- **Cons:** Still only one spare equation. A biased range is not caught.
- **Sources:** [Dokmanic2015], [Krapez2020], [Ridolfi2021].

### 8.6 Option P5 — walk a tag around and solve everything together

Carry a tag through the tracking area while it ranges to all anchors. Solve for
anchor positions and the tag's path at once, the same way structure-from-motion
solves cameras and points. Each tag position adds 4 ranges and 2 unknowns, so
spare equations grow by 2 per position.

- **Pros:** Hundreds of spare equations. Calibrates using the same paths the
  system will track along, so residual biases partly cancel. Works when anchors
  cannot see each other. Exposes a bad anchor-to-anchor range.
- **Cons:** The carrier's body shadows the tag, so it should be held overhead on
  a pole. More software (a sparse least-squares solve, a starting guess from P3 or
  P4). A biased range model can be absorbed into slightly wrong anchor positions
  without any warning. Still floats free of the stage frame.
- **Sources:** [Kuang2013] (when the joint problem is solvable, and solvers that
  need no starting guess), [Hamer2018], [Almansa2020], [Krapez2020],
  [Ridolfi2021].

### 8.7 Option P6 — place a tag on known stage marks

Put a calibrated tag on K marks whose stage coordinates are known (centre line at
the plaster line, stage corners, taped offsets). Each anchor is then located
independently from its K ranges, the reverse of normal tracking.

- **Pros:** Anchors come out directly in stage coordinates, with no alignment
  step. Anchors need not see each other. A fifth anchor is added the same way.
  Error is anchored to the marks the crew already works from. It is literally
  spike tape, used once.
- **Cons:** Needs at least 3 well-spread marks that are not in a line, and their
  coordinates must be right. If the marks cover only a small part of the area the
  anchor positions are poorly determined, so marks should reach toward the stage
  corners. Marks on the floor leave anchor height ambiguous up or down, which is
  harmless because anchors are above the floor. The tag's antenna delay must
  already be calibrated.
- **Sources:** [Krapez2020], [Ridolfi2021].

### 8.8 Aligning a layout to the stage

Needed after P3, P4 or P5. Place the tag on 2 or 3 known marks, locate it in the
anchors' own frame, and find the rotation and shift (and mirror flag) that best
map those points to their stage coordinates. The standard solution is the
Kabsch/Umeyama method, a 2 × 2 singular value decomposition.

A useful by-product: solve for a scale factor as well and check it is within about
0.5 % of 1. A larger deviation means the ranges are biased, pointing back at
section 6 or 7.

**Sources:** [Umeyama1991].

### 8.9 Option P7 — hybrid (recommended), and placement advice

1. Measure each anchor's height above the stage with a laser meter.
2. Anchors range every other anchor for about 10 seconds.
3. P3 for a starting layout, P4 to refine it with the known heights.
4. Tag on 2 or 3 stage marks, then 8.8 to align and to check scale.
5. Tape-measure one diagonal as an independent check.
6. If the P4 residual or the scale check is poor, run P5 as a refinement, or fall
   back to P6.

- **Pros:** About five minutes of operator time. Each step has a pass/fail number.
  Degrades gracefully to P6 or P1.
- **Cons:** Requires line of sight between anchors for step 2.

Placement advice that follows from the analysis:

- Surround the tracked area. Accuracy degrades quickly outside the anchors'
  rectangle.
- Keep clear lines between anchors, at least for calibration.
- Hang all anchors in the same orientation, antenna end up.
- Height is a trade: high sees over people; too high relative to the horizontal
  distance makes horizontal position sensitive to tag height (section 10.7).

### 8.10 Watching for moved anchors

Once calibrated, let anchors re-range each other every few seconds in a spare slot
and compare with the calibrated distances. A sustained change of more than about
5 cm on all of one anchor's links means it was bumped. This costs six exchanges
per sweep and turns a silent accuracy failure into an operator alert.

### 8.11 Comparison

| Option | Operator effort | Needs anchor-to-anchor LOS | Output frame | Robust to one bad range | Software effort |
|---|---|---|---|---|---|
| P1 hand survey | High | No | Stage | n/a | None |
| P2 closed form | Low | Yes | Arbitrary | No | Very low |
| P3 MDS | Low | Yes | Arbitrary | No | Low |
| P4 least squares | Low | Yes (mostly) | Arbitrary | Detects, cannot fix | Low |
| P5 walk-around | Medium | No | Arbitrary | Yes | Medium to high |
| P6 known marks | Medium | No | Stage | Yes, with 4+ marks | Low |
| P7 hybrid | Low to medium | Yes | Stage | Detects, has fallback | Low to medium |

---

## 9. Adding and calibrating tags

"Adding a tag" is three small problems.

### 9.1 Identity and registry

Each nRF52832 has a factory hardware ID, and `overAir` already derives the fleet
serial from it. Using the same ID as the tag's UWB address gives one identity
across ranging, the operator's label (SRS-02) and the device-management cloud
(SRS-04). The host keeps the registry: hardware ID → label, slot, antenna delay
offset, date calibrated.

### 9.2 The tag's antenna delay

| Option | Procedure | Pros | Cons |
|---|---|---|---|
| T1 trust the factory value | None | Zero effort | Leaves the per-board residual from 6.2 |
| T2 check-in on a known mark | Place the tag on a surveyed mark for a few seconds. `b_tag` is the average of `measured − true − b_anchor` over the four anchors (6.6). | One unknown, four equations, so it self-checks. Fits a pre-show routine. | Needs the mark and a clear view of all anchors |
| T3 calibration dock | A fixed cradle at a taped distance from one reference board | Fast, repeatable, can be done off stage | Extra hardware; inherits the reference board's error |
| T4 learn it while moving | Add a constant range offset as an extra unknown while the tag moves around, then freeze it | No procedure at all | Weakens the geometry while it is being estimated; only well determined when the tag is inside the anchor rectangle; a persistent blocked path can be mistaken for delay |

**Recommendation:** T2 as the standard procedure, with T1 as the value used until
check-in happens. T4 is worth adding later as a background consistency check.

### 9.3 Giving the tag a time slot

| Option | How | Pros | Cons |
|---|---|---|---|
| Fixed table | Slot number set per tag at flash or configuration time | Trivial, deterministic | Manual; a duplicated slot means collisions |
| Host-assigned with a join slot | One anchor broadcasts a beacon each cycle listing slot owners. A new tag asks to join in a shared slot and is given the next free one. | Tags are added without reflashing. The host stays in control of labels and rates. Collisions only in the join slot. | Needs beacon, join and assignment frames |
| Self-organising (PANS style) | Tags read slot maps from anchor beacons, pick a free slot, anchors confirm | No central coordinator; scales across many rooms | The most protocol work; far more than one stage needs |
| Random access | Tags transmit at random times and retry on collision | No scheduling at all | Collisions grow quickly with tag count and rate; cannot guarantee 10 Hz |

**Recommendation:** start with the fixed table to get four tags working (HRS-03),
then move to host-assigned slots, which is what "add any number of tags" means in
practice.

### 9.4 How many tags fit

At 10 Hz every tag needs one slot per 100 ms. PANS fits 15 four-anchor
single-sided exchanges plus 30 beacon slots into that window on this module
([DWM1001-SYS]). A double-sided slot carries more frames, so expect 8 to 15 until
measured. Past that limit the choices are a lower rate per tag (which breaks
SRS-01 for those tags), a second radio channel, or TDoA (5.6).

**Sources:** [DWM1001-SYS], [uwb-core] and [uwb-apps] (Decawave's open-source
stack with TDMA and multi-anchor ranging, built for Mynewt), [Bitcraze-LPS].

---

## 10. Position solver options

Input: up to four corrected ranges per tag per cycle, anchor positions, and a
quality figure per range. Output: stage coordinates with a timestamp.

### 10.1 S1 — linear least squares

Subtract one range equation from the others to cancel the squared terms; solve the
resulting linear system.

- **Pros:** Closed form, no starting guess, tiny.
- **Cons:** Squaring amplifies noise and outliers. With all anchors at one height
  it cannot solve height. Not statistically optimal.
- **Use:** The starting guess for S2 and S3.

### 10.2 S2 — nonlinear least squares per cycle

Minimise `Σ w_k (‖p − a_k‖ − r_k)²` by Gauss-Newton or Levenberg-Marquardt,
starting from the last fix or S1. Add a robust loss so one long range does not
drag the answer.

- **Pros:** The best single-cycle estimate. Residuals give a quality number and
  flag a bad range. Three or four iterations of a 2 × 2 or 3 × 3 solve.
- **Cons:** No memory, so output jitters with range noise. Fails or degrades when
  fewer than three ranges arrive.

### 10.3 S3 — extended Kalman filter (recommended)

State is position and velocity. Predict with a constant-velocity model; apply
each range as its own scalar update.

- **Pros:** Smooths noise using motion continuity. Uses whatever ranges arrive,
  including one or two when others are blocked. Each range is tested against its
  prediction before use, which rejects blocked-path outliers. Velocity lets the
  follow-spot aim ahead to cover system latency. Measurement age falls out
  naturally (SRS-03). Light enough to run on the nRF52832 if ever needed.
- **Cons:** Needs tuning of process noise for how performers move. A too-smooth
  setting lags on sudden direction changes. Can lock onto a wrong position after a
  long outage unless reset from S2.
- **Sources:** [Mueller2015], [Bitcraze-KF] (measurement models for a
  DW1000-based system), [Zhao2021] (robust variant).

### 10.4 S4 — unscented or particle filters

- **Pros:** Handle strong nonlinearity and multiple hypotheses.
- **Cons:** More computation and tuning for no clear gain with ranges inside a
  well-surrounded area.
- **Verdict:** Not needed initially.

### 10.5 S5 — subset consistency (the PANS approach)

Solve with each 3-of-4 subset, score each candidate against the measured ranges,
distrust candidates that imply a range shorter than measured, combine the
survivors, then average the last three results.

- **Pros:** Explicitly built for one blocked range among four. No motion model.
- **Cons:** Heuristic. The moving average adds lag. Only meaningful with exactly
  four ranges.
- **Use:** Its one-sided idea is worth borrowing as the weighting in S2 and S3.
- **Sources:** [DWM1001-SYS].

### 10.6 S6 — smoothing over a window

Solve the last second or so of measurements together as a factor graph.

- **Pros:** Most accurate; handles outliers best.
- **Cons:** Adds latency or heavy computation. Overkill for a 10 Hz follow-spot.

### 10.7 Height

The requirement is horizontal accuracy, but ranges are slanted. With an anchor
3 m above the tag and 5 m away horizontally, assuming the tag height wrong by
30 cm (a crouch, a jump, a prop on a table) shifts that range's horizontal
distance by about 17 cm.

| Option | Pros | Cons |
|---|---|---|
| Fixed tag height per tag | Simplest; fine for set pieces | Wrong whenever a performer changes height |
| Solve full 3D each cycle | No assumption | With anchors all at one height, vertical accuracy is poor and noise increases |
| Height as a filter state with a prior per tag (recommended) | Follows real height changes slowly, stays stable | One more parameter to tune |

Mounting the four anchors at two different heights makes vertical position much
better determined.

### 10.8 Comparison

| Solver | Smooths | Rejects outliers | Works with < 3 ranges | Gives velocity | Complexity |
|---|---|---|---|---|---|
| S1 linear | No | No | No | No | Very low |
| S2 nonlinear | No | With robust loss | No | No | Low |
| S3 EKF | Yes | Yes, by gating | Yes, briefly | Yes | Medium |
| S5 subsets | Slightly | Yes, one range | No | No | Low |
| S6 window | Yes | Yes | Yes | Yes | High |

---

## 11. Where the math should run

| Work | Recommended place | Why |
|---|---|---|
| Timestamps → raw range, signal diagnostics | Firmware | Must be on the radio |
| Antenna delay and bias correction | Host | Plain subtraction (6.1); no per-board build or flash storage needed |
| Anchor layout, alignment, tag check-in | Host | Run rarely; needs matrix routines; easy to test in Python |
| Tracking filter | Host | The operator display and DMX output are there anyway |

Reasons to keep the firmware thin:

- The application slot is 200 KB and the BLE + fleet-management image already
  uses about 192 KB. A combined image has little room.
- The storage partition is taken by crash dumps, so there is nowhere on the board
  to keep calibration values today.
- Calibration procedures will change often while we learn; a Python script is
  faster to iterate on than a firmware update over BLE.

The cost is the data path: ranges must reach the host. The system diagram already
has a listener board on UART. Since all anchors are USB-powered, the simplest
listener is one of the anchors plugged into the host.

BLE and UWB share the nRF52832. A BLE radio event can delay a UWB reply past its
scheduled time. Asymmetric DS-TWR tolerates a late reply being rescheduled;
single-sided ranging does not.

---

## 12. Recommended build order

| Step | What | Done when |
|---|---|---|
| 0 | Two-board check: read OTP `0x1C` on every board; range at a taped 5 m with the default delay and with the OTP value | We know each board's factory value and how much it helps |
| 1 | Ranging core: addressed frames, any board can initiate, ranges and diagnostics out over UART, reply delay shortened | One board ranges to three others and a PC logs it |
| 2 | Antenna delay: four boards on a taped square, closed-form solve (A4) | Corrected ranges match tape within about 3 cm on all six pairs |
| 3 | Distance sweep: one pair at 6 to 8 taped distances from 1 m to 20 m | We know whether a bias curve is needed |
| 4 | Anchor layout: all-pairs ranging, MDS + least squares, alignment from stage marks (P7) | Layout matches a hand survey within about 5 cm |
| 5 | One tag tracked: slot schedule, host EKF | Static error on a taped grid meets HRS-04 |
| 6 | Four tags: fixed slot table, tag check-in (T2) | HRS-03 and SRS-01 met together |
| 7 | Any number of tags: host-assigned slots with a join slot | A new tag appears on the map without reflashing anything |
| 8 | Hardening: blocked-path gating, moved-anchor watchdog, body-worn tests | 95 % error still within 1 ft with a person wearing the tag |

**Validating HRS-04.** Tape a grid of points across the 15 m × 15 m area including
its edges and corners. Record a few hundred fixes per point, both with the tag on
a stand and worn by a person turning through all headings. Report the 95th
percentile of horizontal error over all samples. The worn, turning case is the
one that will decide whether the requirement is met.

---

## 13. Open questions for the team

1. **Where can anchors hang, and can they see each other?** Heights and sight
   lines decide between P7 and P6, and drive the height problem in 10.7.
2. **How do ranges reach the host?** One anchor on USB, a separate listener board,
   or BLE.
3. **What is the real tag-count target?** Four (the requirement), 15 (the system
   diagram), or more. Above about 15 changes the protocol family.
4. **Is BLE active during a show**, or only for updates when tracking is stopped?
   This decides how much timing margin the ranging slots need.
5. **Is height an output?** The diagram shows x, y, z; the requirement is
   horizontal only.
6. **Where will tags be worn?** This affects accuracy more than any solver choice.
7. **Will a combined UWB + BLE + fleet image fit in 200 KB?** If not, the options
   are trimming features, or changing the partition layout.

---

## 14. References

**†** in the text marks a detail that could not be confirmed in the primary
document during this research.

### Vendor documents

- **[APS014]** Decawave/Qorvo, *Antenna Delay Calibration of DW1000-Based Products
  and Systems*, v1.3. Not opened directly; details via [Forum-APS014].
- **[APS011]** Decawave/Qorvo, *Sources of Error in DW1000-Based Two-Way Ranging
  (TWR) Schemes*, v1.2. Not opened directly.
- **[QorvoAppNotes]** Qorvo UWB application note index: APS013 (implementing TWR),
  APS006 parts 1 to 3 (channel effects and non line of sight), APS007 (wired
  anchor sync for TDoA), APS017 (maximising range).
- **[DW1000]** Qorvo DW1000 product page: datasheet and User Manual (OTP memory
  map, receive power estimation, range bias).
- **[DWM1001-DS]** Decawave, *DWM1001 Datasheet*, v1.4. Read directly: section 2
  (calibration) and the DC characteristics table.
- **[DWM1001-SYS]** Decawave, *DWM1001 System Overview and Performance*, v2.0,
  2018. Read directly: superframe, ranging scheme, capacity, location engine.
- **[Forum-OTP]** Qorvo forum, "DWM1001 non-PANS questions (accuracy, factory
  calibrated antenna delay etc.)". Staff and user reports on the OTP value.
- **[Forum-OTP2]** Qorvo forum, "Antenna delay OTP value – should be used?".
- **[Forum-APS014]** Qorvo forum, "DWM3000 APS014 calibration". Quotes the APS014
  search parameters and reports the sign issue.
- **[Forum-Autopos]** Qorvo forum, "DWM1001-DEV auto-positioning question".
- **[Pozyx]** Pozyx documentation portal. Its Creator kit offers anchor
  auto-calibration from anchor-to-anchor ranges, a commercial example of
  self-survey. The specific "discover and autocalibrate" page had moved when the
  links were checked, so this points at the portal.

### Open-source code

- **[foldedtoad]** `foldedtoad/dwm1001`: Decawave examples ported to Zephyr; the
  source of our vendored driver.
- **[dwm1001-examples]** `Decawave/dwm1001-examples`: vendor SS-TWR examples for
  this module.
- **[uwb-core]**, **[uwb-apps]** Decawave's open-source UWB stack and example
  apps: TDMA, clock sync, multi-anchor ranging. Built for Mynewt, marked legacy.
- **[uwb_calibration]** `decargroup/uwb_calibration`: Python library for antenna
  delay and power-bias calibration, from [Shalaby2023].
- **[svhoy]** `svhoy/dwm_3000_calibartion_example`: an implementation of the
  APS014 procedure (repository name is spelled this way).
- **[Bitcraze-LPS]** Bitcraze Loco Positioning System overview: a DW1000 system
  with TWR and two TDoA modes.
- **[Bitcraze-KF]** Bitcraze, Kalman measurement models for TWR and TDoA.

### Papers

Ranging and error models

- **[Neirynck2016]** Neirynck, Luk, McLaughlin, "An alternative double-sided
  two-way ranging method", WPNC 2016.
- **[Sang2019]** Sang et al., "Numerical and Experimental Evaluation of Error
  Estimation for Two-Way Ranging Methods", *Sensors* 19(3):616, 2019.
- **[Sidorenko2019]** Sidorenko et al., "Decawave UWB Clock Drift Correction and
  Power Self-Calibration", *Sensors* 19(13):2942, 2019.
- **[Sidorenko-warmup]** Sidorenko et al., "DecaWave Ultra-Wideband Warm-Up Error
  Correction", *IEEE Trans. Aerospace and Electronic Systems*, 2021.
- **[PreciseRanging2024]** "Precise Ranging: Modeling Bias and Variance of
  Double-Sided Two-Way Ranging with TDoA Extraction under Multipath and NLOS
  Effects", arXiv 2410.12826.
- **[Shah2019]** Shah, Demeechai, "Multiple Simultaneous Ranging in IR-UWB
  Networks", *Sensors* 19(24):5415, 2019.
- **[Corbalan2018]** Corbalán, Picco, "Concurrent Ranging in Ultra-wideband
  Radios: Experimental Evidence, Challenges, and Opportunities", EWSN 2018.
- **[Corbalan2020]** Corbalán, Picco, "Ultra-wideband Concurrent Ranging", ACM
  TOSN 2020.

Calibration

- **[Shalaby2023]** Shalaby, Cossette, Forbes, Le Ny, "Calibration and Uncertainty
  Characterization for Ultra-Wideband Two-Way-Ranging Measurements", ICRA 2023.
- **[Ledergerber2018]** Ledergerber, D'Andrea, "Calibrating Away Inaccuracies in
  Ultra Wideband Range Measurements: A Maximum Likelihood Approach", *IEEE
  Access* 6, 2018.
- **[Zhao2021]** Zhao, Panerati, Schoellig, "Learning-based Bias Correction for
  Time Difference of Arrival Ultra-wideband Localization of Resource-constrained
  Mobile Robots", *IEEE RA-L*, 2021.
- **[Ridolfi2021]** Ridolfi et al., "Self-calibration and Collaborative
  Localization for UWB Positioning Systems: A Survey and Future Research
  Directions", *ACM Computing Surveys* 54(4), 2021. The best single overview.
- **[Hamer2018]** Hamer, D'Andrea, "Self-Calibrating Ultra-Wideband Network
  Supporting Multi-Robot Localization", *IEEE Access* 6, 2018.
- **[Krapez2020]** Krapež, Munih, "Anchor Calibration for Real-Time-Measurement
  Localization Systems", *IEEE Trans. Instrumentation and Measurement* 69(12),
  2020.
- **[Almansa2020]** Almansa et al., "Autocalibration of a Mobile UWB Localization
  System for Ad-Hoc Multi-Robot Deployments in GNSS-Denied Environments", arXiv
  2004.06762.
- **[Kuang2013]** Kuang, Burgess, Torstensson, Åström, "A Complete
  Characterization and Solution to the Microphone Position Self-Calibration
  Problem", ICASSP 2013. Same mathematics as anchors plus a moving tag.

Geometry and alignment

- **[Dokmanic2015]** Dokmanić, Parhizkar, Ranieri, Vetterli, "Euclidean Distance
  Matrices: Essential Theory, Algorithms and Applications", *IEEE Signal
  Processing Magazine* 32(6), 2015.
- **[Shang2003]** Shang, Ruml, Zhang, Fromherz, "Localization from Mere
  Connectivity" (MDS-MAP), MobiHoc 2003.
- **[Umeyama1991]** Umeyama, "Least-squares estimation of transformation
  parameters between two point patterns", *IEEE TPAMI* 13(4), 1991.

Tracking, TDoA and the human body

- **[Mueller2015]** Mueller, Hamer, D'Andrea, "Fusing ultra-wideband range
  measurements with accelerometers and rate gyroscopes for quadrocopter state
  estimation", ICRA 2015.
- **[McElroy2014]** McElroy, Neirynck, McLaughlin, "Comparison of wireless clock
  synchronization algorithms for indoor location systems", ICC Workshops 2014.
- **[Tiemann2016]** Tiemann, Eckermann, Wietfeld, "ATLAS – an open-source
  TDOA-based Ultra-wideband localization system", IPIN 2016.
- **[FPP-NLOS2024]** "First path component power based NLOS mitigation in UWB
  positioning system", arXiv 2403.19706.
- **[Otim2019]** Otim et al., "Impact of Body Wearable Sensor Positions on UWB
  Ranging", *IEEE Sensors Journal*, 2019.
- **[DeCock2023]** De Cock et al., "Robust IMU-Based Mitigation of Human Body
  Shadowing in UWB Indoor Positioning", *Sensors*, 2023.

[APS014]: https://www.qorvo.com/products/d/da008449
[APS011]: https://www.qorvo.com/products/d/da008446
[QorvoAppNotes]: https://www.qorvo.com/innovation/ultra-wideband/resources/application-notes
[DW1000]: https://www.qorvo.com/products/p/DW1000
[DWM1001-DS]: https://forum.qorvo.com/uploads/default/original/1X/9aff9bf62daa7a0cc1a0fc737c9f1d48ec01ff3f.pdf
[DWM1001-SYS]: https://forum.qorvo.com/uploads/short-url/s1hGC4tPrjEMpCB3XlS1QTGLmuW.pdf
[Forum-OTP]: https://forum.qorvo.com/t/dwm1001-non-pans-questions-accuracy-factory-calibrated-antenna-delay-etc/8562
[Forum-OTP2]: https://forum.qorvo.com/t/antenna-delay-opt-value-should-be-used/8162
[Forum-APS014]: https://forum.qorvo.com/t/dwm3000-aps014-calibration/15314
[Forum-Autopos]: https://forum.qorvo.com/t/dwm1001-dev-auto-positioning-question/1078
[Pozyx]: https://www.pozyx.io/documentation
[foldedtoad]: https://github.com/foldedtoad/dwm1001
[dwm1001-examples]: https://github.com/Decawave/dwm1001-examples
[uwb-core]: https://github.com/Decawave/uwb-core
[uwb-apps]: https://github.com/Decawave/uwb-apps
[uwb_calibration]: https://github.com/decargroup/uwb_calibration
[svhoy]: https://github.com/svhoy/dwm_3000_calibartion_example
[Bitcraze-LPS]: https://www.bitcraze.io/documentation/system/positioning/loco-positioning-system/
[Bitcraze-KF]: https://www.bitcraze.io/documentation/repository/crazyflie-firmware/master/functional-areas/loco-positioning-system/kalman_measurement_models/
[Neirynck2016]: https://doi.org/10.1109/WPNC.2016.7822844
[Sang2019]: https://doi.org/10.3390/s19030616
[Sidorenko2019]: https://arxiv.org/abs/1902.11085
[Sidorenko-warmup]: https://doi.org/10.1109/TAES.2020.3015323
[PreciseRanging2024]: https://arxiv.org/abs/2410.12826
[Shah2019]: https://doi.org/10.3390/s19245415
[Corbalan2018]: https://ewsn.org/file-repository/ewsn-2018/055_066_corbalan.pdf
[Corbalan2020]: https://arxiv.org/abs/2004.06324
[Shalaby2023]: https://arxiv.org/abs/2210.05888
[Ledergerber2018]: https://doi.org/10.1109/ACCESS.2018.2885195
[Zhao2021]: https://arxiv.org/abs/2103.01885
[Ridolfi2021]: https://doi.org/10.1145/3448303
[Hamer2018]: https://doi.org/10.1109/ACCESS.2018.2829020
[Krapez2020]: https://doi.org/10.1109/TIM.2020.3005258
[Almansa2020]: https://arxiv.org/abs/2004.06762
[Kuang2013]: https://doi.org/10.1109/ICASSP.2013.6638384
[Dokmanic2015]: https://arxiv.org/abs/1502.07541
[Shang2003]: https://doi.org/10.1145/778415.778439
[Umeyama1991]: https://doi.org/10.1109/34.88573
[Mueller2015]: https://doi.org/10.1109/ICRA.2015.7139421
[McElroy2014]: https://doi.org/10.1109/ICCW.2014.6881189
[Tiemann2016]: https://doi.org/10.1109/IPIN.2016.7743707
[FPP-NLOS2024]: https://arxiv.org/abs/2403.19706
[Otim2019]: https://academica-e.unavarra.es/handle/2454/37094
[DeCock2023]: https://www.ncbi.nlm.nih.gov/pmc/articles/PMC10575093/
