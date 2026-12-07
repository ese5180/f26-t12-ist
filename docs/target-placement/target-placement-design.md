# Target placement: scenes, captured marks and tag LED guidance

Design, 2026-11-22. Implementation plan: [`target-placement-plan.md`](target-placement-plan.md).

**Status (2026-11-26): built in dwm1001_twr 1.6 (protocol 4) and the host.** The host
side passes its tests against the simulated hub; the firmware builds for all three
roles, and the bench checks on real boards started on 2026-11-26 (test guide Part B).
*As built* at the end lists where the code differs from this design. The current
reference is [`host/README.md`](../../host/README.md#scenes-and-target-placement) and
[`dwm1001_twr/README.md`](../../dwm1001_twr/README.md#target-placement-leds-and-the-mark-button-tags).

## Intent

The ist system exists so a prop can be put where it belongs without spike tape on
the floor ([`host/README.md`](../../host/README.md)). Today it only *reports*:
the host shows a tag's position on the map, and a person has to read the map and
work out which way to push. That is fine at a rehearsal table and useless to the
stagehand behind a 12 m backdrop in a dark changeover.

This feature closes that loop. The host stores, per **scene**, where each tag
should stand, and the tag's own four LEDs tell whoever is pushing the prop which
way to push and when to stop. The marks are captured the way spike tape is laid:
stand the piece where it belongs and press the button on its tag.

This is a two-operator job: one person at the host computer, others out on the
stage with the pieces, talking to each other. That is why the tag needs no
acknowledgement of its own — the host operator sees the capture land and says so.

Used both in rehearsal (checking and recording placements) and live (dark
changeovers between scenes). The LEDs are mounted on the back of the piece, out of
the audience's sight, and go **dark once the piece is on its mark**, so a correctly
set stage shows no light at all.

## Goals

- **TGT-01** Per scene, each tag has at most one target point; the same tag appears
  in as many scenes as it is used in.
- **TGT-02** A target is captured by pressing the button on that tag, which records
  that tag's current fix into the selected scene. The host's Scenes panel has the
  same capture per row.
- **TGT-08** The host is in **record mode** or **track mode**. The tag buttons are
  live only in record mode; in track mode a press is locked out and reported, so a
  knock against a button during a performance cannot redefine a mark.
- **TGT-09** Every capture is reported to the host operator twice: a console line,
  and a pin dropped on the GUI map where the mark was taken.
- **TGT-03** `scenes.json` is both the store and the file a user may hand-edit to
  author scenes outside the program.
- **TGT-04** Selecting a scene in the host switches the whole target set at once.
- **TGT-05** While a scene is selected and tracking runs, each tag's four LEDs show
  which way to push and how far, and go dark on the mark.
- **TGT-06** A tag shows nothing unless the host is actively guiding it: dark at
  boot, dark within 2.5 s of losing the hub, dark when it has no target.
- **TGT-07** The host's map draws the selected scene's targets, their tolerance
  boxes, and each tag's offset from its mark.

## Non-goals

- **Height.** Guidance is 2D, x and y on the floor. Nobody adjusts a backdrop's
  height by pushing it, so z is ignored in the comparison and may be absent from a
  target.
- **Importing a ground plan or CAD set drawing.** Coordinates are in the same
  hub/field-calibration frame as everything else in the project. No designer's
  frame, no stage origin, no rotation transform. (Explicitly deferred; see
  *Stage frame* under Constraints for the one cosmetic concession.)
- **Dynamic props.** Tables and chairs do not need centimetre placement. This is
  for backdrops and set pieces.
- **Cueing.** The host does not advance scenes on a timer or from a lighting desk.
  A person selects the scene.
- **Several tags on one piece** (a long flat with a tag at each end, averaged or
  shown as a rotation). One tag, one point.

## Anti-goals

Things that would make this a failure even if it worked:

- **Light visible to the audience.** A lit LED on stage is the thing spike tape was
  removed to avoid. Dark must be the resting state in every code path, including
  every failure path: no hub, no fix, no target, no scene, tag rebooted.
- **A tag that blinks at a piece already standing on its mark.** Chatter at the
  tolerance boundary is the likely cause, and it would train the crew to ignore the
  LEDs.
- **Firmware that has to be re-flashed to retune the scheme.** Tuning blink rates,
  tolerance or hysteresis across a fleet of tags over the air is not acceptable for
  something that will be adjusted during a tech week.

## Constraints

- **A tag never knows where it is.** The PC solves positions
  (`host/src/solve.cpp`); the board does no floating point. Anything the tag shows
  has to be computed on the PC and sent to it.
- **A tag never knows which way it faces.** The LIS2DH12 is an accelerometer, not a
  magnetometer. Direction can therefore only be expressed in the *stage's* frame,
  not relative to the person — which is fine, because crew know upstage from
  downstage, and it is why the axis-pad scheme works at all.
- **Hardware.** Four LEDs on the DWM1001-DEV, all active-low, none used by the
  firmware today: `led0_red` P0.14, `led1_green` P0.30, `led2_red` P0.22,
  `led3_blue` P0.31. One button, `sw0` P0.2, pull-up, active-low, also unused. None
  of these pins clash with the Saleae markers (P0.27, P0.23, P0.13). They are a
  **column of four** on the board.
  - *Open, cheap to settle:* which physical LED (D9..D12) each pin drives has not
    been confirmed on the bench. The colour code below assumes the Zephyr alias
    order. Confirm before the legend is printed for the crew.
- **Battery.** Tags run on a battery and version 1.5 went to some trouble to keep
  the radio asleep between polls. LEDs are only ever lit while someone is actively
  placing a piece, and dark the rest of the time, so the duty cycle is low — but
  the blink duty cycle (50%) and current per LED should be measured with the PPK2
  rig once, not assumed.
- **Accuracy.** The chosen 5 cm tolerance is tight against roughly 3 cm of range
  jitter. The on-mark decision depends on the Kalman filter having settled, and
  hysteresis is what keeps it from chattering. Expect to loosen per target on
  hardware; the per-target override exists for that.
- **Stage frame.** `field` puts +x toward whichever anchor was chosen as the x
  anchor, which need not be a stage axis. The install rule is to put the x anchor
  on the stage's upstage axis. The one concession in software: the window carries
  **editable labels for the four directions** (default "upstage / downstage / stage
  left / stage right") so the legend reads correctly however the frame ended up.
  Cosmetic only; no transform.
- **Protocol.** The tag is only reachable with new data while tracking runs: a tag
  in tracking does not hear SETPOS, SETCAL or MOTION frames, so guidance has to
  ride in the hub's response, the way positions, gating and the low-power switch
  already do.

## Approaches

Three were considered. The user chose 1.

### 1. Host computes, tag renders (chosen)

The host works out each tag's error, applies tolerance and hysteresis, decides what
each LED should do, and sends **one byte** of LED state in the hub's response to
that tag. The tag drives four pins from that byte and nothing else.

- Keeps every decision on the PC, matching how the project already splits work
  ("no floating point on the boards"; the host README's *Where the math runs*).
- Retuning the scheme — blink rates, tolerance, hysteresis, the whole mapping — is
  a host rebuild. No OTA to every tag. This is what kills the alternatives during a
  tech week.
- Costs one RESP flag and a protocol bump, 3 → 4.

### 2. Host sends the target, tag compares

The tag is told its target once and compares it against the position the host
pushes it each cycle. Fewer bytes on air. Rejected: it puts tolerance, hysteresis
and blink policy into firmware on every tag, and buys no independence, because the
tag still cannot do anything without the host's position arriving each cycle.

### 3. Screen only, no firmware change

Targets, boxes and offsets on the GUI map; the tags are never touched. Much less
work and no protocol risk. Rejected: it fails the case the feature exists for — a
stagehand pushing a flat in a dark changeover cannot watch a laptop.

## The LED scheme: axis pad

Chosen from three animated mockups
(`GeneratedFiles/led-mockup/led-schemes.html`, kept for reference). The others were
a countdown bar (distance only, no direction) and hot/cold (green while closing,
red while opening — direction without needing a stage frame, but useless standing
still).

The column of four reads as two pairs, one per axis. **The lit LED is the way to
push.**

| LED | Pin | Means |
| --- | --- | --- |
| led0 red | P0.14 | push downstage (−x) |
| led1 green | P0.30 | push upstage (+x) |
| led2 red | P0.22 | push stage right (−y) |
| led3 blue | P0.31 | push stage left (+y) |

- At most one LED of each pair is lit: the sign of that axis's error.
- **Pulse rate carries distance on that axis.** Quick far out, slower as it closes
  (reversed from the first design on 2026-11-26: a calm pulse for the fine last
  centimetres; the pulse fades on the PWM rather than blinking).
- An axis within tolerance goes dark. **Both pairs dark = on the mark.**
- The crew work one axis to dark, then the other.

### "Wait, I've lost you"

Dark means *on the mark*, so dark must never also mean *the host cannot see you*.
The filter keeps producing a position even on a cycle where every range was
rejected — which is exactly what happens when the flat being pushed blocks an
anchor — and a crew reading dark as success would leave that flat 40 cm out.

So an untrusted fix gets a pattern of its own: **all four LEDs pulsing slowly
together, about 1 Hz**, which cannot be confused with the axis pad, where the two
LEDs of a pair are never lit at once. The byte value **0xFF is reserved** for it
(both LEDs of both pairs at "fast" is otherwise illegal).

The host sends it whenever a tag has a target in the selected scene and the latest
fix is not trustworthy: older than the SRS-03 stale threshold, or produced with no
accepted ranges this cycle. It is a fault indication, so it does put light on stage
— that is the accepted trade against a wrongly placed piece.

### "Mark recorded"

A stagehand who presses the button and sees nothing presses it again. So a capture
that lands gets **one 100 ms flash of the green LED**, byte **0xFE**, after which
the tag goes back to whatever the next byte says.

**The host holds 0xFE for three cycles (~250 ms), and the tag flashes on the edge
into it.** One packet carrying 0xFE can be dropped, and the hub caches only the
latest byte per tag, so the next cycle's guidance byte 100 ms later would overwrite
a flash that never arrived. Repeating it covers the loss; making the flash
edge-triggered — fired on the transition into 0xFE, not on each byte — stops the
repeat from becoming a stutter of three flashes. The two rules together are what
make the confirmation reliable; neither works alone.

It is sent by the host, not produced locally on the press, for two reasons. The
tag does not know whether the host is in record mode — deliberately, so that a
lost link can never leave a tag able to record — so a local flash would confirm
only that the button works, which is the one thing nobody is in doubt about. And
the round trip is one poll, about 100 ms: indistinguishable from instant to a
person, and it means the flash says *the mark is in the file*, which is what they
actually want to know. A press that is refused — wrong mode, no fix, no scene —
produces no flash, and the operator at the desk says why.

Two of the four LEDs are red, so the pairs are told apart by position in the
column, not colour. That is a real hazard: a stagehand reading the board upside
down confuses −x (red) with −y (red) and sends a backdrop the wrong way across the
stage. The printed legend is not enough on its own, so the enclosure carries a
**physical index mark** — heat-shrink, a paint pen, a notch, whatever the build
uses — on its upstage end, and the legend is printed relative to that mark. If the
LEDs end up behind a window, a diffuser with the four positions ruled on it does
the same job better. This is a build requirement, not a nicety.

### Tolerance and hysteresis

- Default **5 cm**, per target, overridable per target in `scenes.json`.
- An axis goes dark at the tolerance and lights again at **1.5 ×** the tolerance
  (7.5 cm by default). Without this, jitter chatters at the boundary — visible in
  the mockup with its noise switch on.
- **On the mark is a box, not a circle.** The rule is per axis, so the accepted
  region is ±5 cm on each axis — 7.1 cm at the corner. The map therefore draws a
  **tolerance box**, not a ring, and the panel's on-mark tick uses the same test
  the tag does, so the three never disagree.

### What the tag does on its own

Only two rules, and both of them end in darkness:

- No guidance byte for **2.5 s**: all LEDs dark.
- At boot: all LEDs dark.

So a tag that loses the hub, or whose session ends, never sits blinking at a piece
that is already set.

The 2.5 s is set by motion gating, not picked freely. A gated tag that has been
still for 2 s drops to one poll per second, and guidance only rides in the hub's
answer to a poll — so the guidance interval becomes ~1 s exactly when the crew stop
pushing to read the LEDs. SRS-03 already allows a gated still tag 1.5 s before its
position counts as stale; 2.5 s clears that with margin and stops the LEDs timing
out, going dark and lighting again between polls.

### Guidance and motion gating

- While a scene is selected, the host turns gating **off** for any tag that has a
  target and is **off its mark**, through the hub's existing `motion <addr> off`.
  Placement needs the full 10 Hz.
- A tag that is **on its mark** keeps gating as `devices.json` has it. Its LEDs are
  dark, so a slow poll costs nothing — and if someone knocks the piece, the
  accelerometer puts the tag back to full rate by itself, which is exactly when
  guidance should wake up again.
- This keeps the project's standing rule that gating is only ever switched by a hub
  command, never by a local event on the tag.

## Firmware (dwm1001_twr)

Protocol version **3 → 4** (`UWB_PROTO_VERSION`). Version bump to 1.6, patch level
per role as usual (anchor 1.6.1, hub 1.6.2, tag 1.6.3).

**Guidance, hub → tag.** A new RESP flag; 0x20, 0x40 and 0x80 are free.

```
#define UWB_RESP_GUIDE 0x20   /* u8 LED state follows: 2 bits per LED,
                               * 0 off, 1 far, 2 medium, 3 near.
                               * 0xFF is reserved: "no trusted fix",
                               * all four pulsing together at about 1 Hz.
                               * 0xFE is reserved: "mark recorded", one
                               * 100 ms flash of led1_green on the edge into
                               * this value (the host repeats it for about
                               * 250 ms), then back to the next byte */
```

Appended to the hub's response to a tracking tag in the existing field order
(`src/hub.c` ~line 1172 builds the flags and fields; `src/uwb_node.c` ~line 104
parses them). The hub is a pass-through here: the host hands it the byte, it
forwards it. A tag built without the feature ignores an unknown flag's field —
check that the existing parser skips cleanly, and if it cannot, that is a reason
the protocol bump is not optional.

**The hub's cache has its own expiry.** The hub holds the latest byte per tag and
appends it to that tag's next response. It must **clear the cache when the session
ends, and drop any byte the host has not refreshed within 2 s**, appending nothing
after that. Otherwise a host that crashes, disconnects or simply stops tracking
leaves the hub cheerfully re-sending a stale "push upstage" to a tag that has
already been placed, and the tag's own dark timeout never fires because the bytes
keep arriving.

**Button, tag → hub.** A spare motion-flag bit in the POLL, so no new frame and it
works mid-tracking:

```
#define UWB_MF_MARK 0x20      /* POLL only: the button was pressed since the last poll */
```

The tag latches the press and clears the bit once it has been sent. The hub reports
it to the PC as a new line, `@X <addr> mark 1`, alongside the existing `@X` lines.

**The latch expires after 10 s, and is cleared when a tracking session starts.** A
tag only polls while tracking, so without this a press made while the system is
idle would be delivered on the first poll of the next session — minutes later,
after the piece has moved, writing the wrong place into whatever scene happens to
be selected then.

**New source.** `src/leds.c` / `.h`: claims the four `gpio-leds` nodes, renders the
state byte, and runs the blink — never from the radio thread, which owns strict UWB
slot timing.

**One master tick for all four LEDs.** A single `k_timer` at 50 ms drives
everything, and slow / medium / fast are whole multiples of it. Four independent
timers would let the pairs drift against each other into unreadable strobing on a
board the size of a matchbox, and would let the 0xFF pattern — whose whole meaning
is *all four together* — fall out of step. Phase alignment is the feature, not an
implementation detail: reset the phase whenever the state byte changes, so a new
pattern always starts on a clean edge.

`src/main.c` adds the button, setting the latch an ISR-safe way (an atomic, the way
`src/motion.c` already handles its state across threads).

**Kconfig.** `CONFIG_TWR_GUIDE` (default y on tags, n elsewhere) and
`CONFIG_TWR_GUIDE_MARK_BUTTON` (default y on tags). A board built without them
behaves exactly as 1.5 does.

**Shell.** `uwb guide <byte>` on a tag, to drive the LEDs by hand while bringing
this up without a host.

## Host (istcal / istgui)

**New store, `src/scenes.*`,** modelled on `src/devices.*` (same load/save/mutex
shape; a missing file is an empty store, an unreadable one warns).

- `cal_out/scenes.json`, written next to `devices.json`.
- **Written atomically**: to `scenes.json.tmp`, then `rename()` over the real file.
  This file is written live during rehearsal captures, and a crash or a power cut
  mid-write would otherwise lose a whole act's marks. `devices.json` should be
  given the same treatment while the helper is being written.
- Targets are keyed by **hardware ID**, not UWB address, so a target follows a
  board through reboots and rescans, the way device names already do.
- Hand-editable: a list of scenes, each a list of devices with coordinates.

```json
{
  "version": 1,
  "selected": "act1-sc2",
  "frame": { "cal_id": 20261116, "layout_time": "2026-11-22T14:03:11Z", "rms_m": 0.021 },
  "scenes": [
    {
      "name": "act1-sc2",
      "targets": [
        { "hwid": "e4b06ce60741c7a8", "name": "backdrop-sl", "x": 2.10, "y": -1.35 },
        { "hwid": "612e7696a6cecc1b", "name": "rostrum", "x": 0.00, "y": 3.40, "tolerance": 0.15 }
      ]
    }
  ]
}
```

`tolerance` is optional, in metres, default 0.05. `z` is accepted and ignored by
the comparison.

**Keys.** `hwid` is the real key, but nobody hand-writes `e4b06ce60741c7a8`, so the
program always writes the device's `name` beside it and accepts a target that
carries **only** a name, resolving it through `devices.json`. `hwid` wins if both
are present and disagree; a name that resolves to nothing is kept, skipped for
guidance, and warned about, so hand-edits are never silently dropped.

**Frame stamp.** Targets are coordinates in the hub + field-calibration frame, and
re-running `field`, moving an anchor or re-running `bench` redefines that frame
underneath them. The file therefore stamps the layout it was captured against, and
the host **warns loudly, but still guides**, when the current layout does not match
— refusing would be worse on a show night, and the host already warns the same way
when the antenna delays change.

`frame` is an **optional top-level object**. A file without one is a hand-written
file, and is loaded and guided against with no warning, because there is nothing to
compare. The first capture into such a file **stamps it with the frame in use at
that moment**, after which mismatches are checked as normal. The stamp is per file,
not per scene: all the scenes of a production are surveyed against one layout.

**Guidance in the track loop** (`src/app.cpp`). Each tag cycle, when a scene is
selected and that tag has a target: take the error as **target minus the filtered
fix** in x and y — the vector the prop must be pushed along, so that the lit LED
is literally the way to push — apply tolerance and hysteresis per axis (hysteresis
state is per tag per axis and lives with the run), map each axis's absolute error
to a blink rate, pack the byte, and send it to the hub.

**Switching a tag off promptly.** The 2.5 s dark rule is a safety net for a lost
link, not the way guidance normally ends. When a tag loses its target — cleared
from the scene, or the scene deselected — the host sends an explicit **0x00 for two
cycles** and then stops sending. The LEDs snap off at once instead of blinking fast
at a stagehand for two and a half seconds, and the timeout still covers the case
where the host cannot say anything at all.

**Record mode and track mode.** The host is in one of the two, shown in the top bar
beside the hub's mode, and **track mode is the default at start**. Record mode arms
the tag buttons; track mode locks them. The mode is the host's, not the hub's: the
host simply ignores a `mark` in track mode, reports it on the console
(*"tag1 pressed its button; the host is in track mode, so no mark was recorded"*)
and leaves the scene alone. Nothing about this reaches the firmware, so a tag
cannot be tricked into recording by a lost link.

**Capture.** In record mode, on `@X <addr> mark 1`, write that tag's current fix
into the selected scene. Report it to the host operator two ways (TGT-09):

- a console line naming the tag, the scene, the coordinates, and whether it
  replaced an existing mark;
- a **pin on the map** at the captured point, which stays up for a few seconds and
  is distinct from the scene's target boxes, so the operator sees *where* the mark
  landed and can call it back to the person on stage.

The operator is not necessarily looking at the window when a mark lands, so the
capture also raises a **high-contrast banner** across the top of the window for a
few seconds, and plays a short chime. The same banner, in a different colour,
reports a refused press. The tag gets its own confirmation flash (0xFE above);
these two are for the desk.

Refuse with a clear message, in both places, if there is no selected scene, no
current fix for that tag, or the fix is not trustworthy (the same test that drives
the 0xFF pattern) — capturing a mark from a fix the system does not believe is how
a bad mark gets baked into a scene.

**New hub command path.** The host needs a way to hand the hub a guidance byte for
a tag. Follow `motion` and `lp`: a hub command (`guide <addr> <byte>`) whose value
rides in the hub's next response to that tag. The builder decides whether the host
sends it per cycle or only on change; on change is far cheaper on a link that
already drops lines under load (`@W dropped`), and the tag's 2.5 s dark rule means a
keepalive is needed at least every ~1.0 s regardless.

**CLI** (`src/cli.*`, `src/app.cpp`): a `scenes` command mirroring `devices` —
list, `--new`, `--rename`, `--delete`, `--select`, `--capture TAG`,
`--clear TAG`, `--tolerance TAG=M`. Works without a hub, like `devices`.
`track` gains `--scene NAME` (guide against this scene for the run), `--record`
(start the run in record mode; the default is track mode) and `--no-guide`. In the
console, `record on|off` switches the mode mid-run, which is how a rehearsal
actually goes.

**GUI** (`gui/ui.cpp`, `gui/controller.*`): a **Scenes** panel in the left column.
At its head, the **Record / Track** mode switch, worded so the armed state is
obvious at a glance across a production desk. Then the scene list with New /
Rename / Delete; the selected scene is the live one. Below it, a row per tag in the
scene: its target, its current offset, a tick when on the mark, and **Capture** and
**Clear** (Capture does exactly what the tag's button does, and obeys the same
mode). The map draws the selected scene's targets as **tolerance boxes**, with a
line from each tag to its box, plus the capture pins of TGT-09. The four direction
labels are editable here, and stored with the scenes file.

**Simulator** (`src/sim.*`): accept the guidance byte and report it per tag so the
tests can assert on it, and provide a way to inject a button press
(`@X <addr> mark 1`) so the capture path runs with no hardware.

## Tests

The project's bar was the 130 tests passing then, all against the simulator. Add
to `host/tests/`:

- `test_scenes.cpp`: load, save, round-trip, a missing file, a corrupt file,
  hand-edited files with absent optional fields, the same device in several scenes,
  and the hardware-ID keying surviving a change of address.
- The error-to-byte mapping as a pure function, including both hysteresis
  directions, the exact tolerance boundary, an axis in tolerance with the other out,
  and on-mark producing a zero byte.
- `test_end_to_end.cpp`: a tracking run against the simulator with a scene
  selected, asserting the bytes a tag receives as it is walked onto its mark, and
  that the byte is zero at the end.
- The capture path end to end: a simulated button press in record mode writes the
  fix into the selected scene; the same press in track mode changes nothing and is
  reported; a press with an untrusted fix is refused.
- The 0xFF path: a tag whose fix goes stale or loses all its ranges mid-run gets
  0xFF, and gets a real byte again when the fix comes back.
- The 0xFE path: a successful capture sends it for three cycles and a refused press
  sends none; the tag flashes once across those three, and once more only after the
  byte has gone away and come back.
- Snap-off: clearing a target or deselecting the scene sends 0x00 twice and then
  nothing.
- An interrupted save leaves the previous `scenes.json` intact and readable.
- `test_gui.cpp`: the controller's scene selection, capture and the snapshot the
  map draws from.

On hardware, the checks that matter are: the LEDs go dark on the mark and stay
dark; a tag that loses the hub goes dark within 2.5 s; and a PPK2 measurement of
what the LEDs cost while guiding.

## Second review round

A review by the user on 2026-11-22 added: the 2.5 s timeout propagated to every
reference, `frame` made explicitly optional with first-capture stamping, explicit
0x00 snap-off, hub-side cache expiry, one master tick for LED phase alignment, a
physical index mark on the enclosure, atomic writes, a GUI banner and chime, and
the flash-footprint rule for the button driver. A follow-up pass added the 0xFE
repeat and its edge-triggered flash, and fixed the last stale timeout and
"tolerance ring" wordings.

One of its suggestions was changed in the taking. A local green flash fired by the
tag on each press, *only in record mode*, cannot work as described: the tag does
not know the mode, and giving it that knowledge would undo the reason the mode is
host-only. The confirmation flash is therefore host-driven (0xFE, *"Mark
recorded"*), which arrives a poll later — about 100 ms, imperceptible — and has
the advantage of confirming the thing the stagehand actually cares about, that the
mark reached the file, rather than that the switch closed.

## Calls made in review, not asked about

A builder read this document before it was handed over. Five of its questions are
settled above on my judgement, and are flagged here so they can be overridden:

1. **Dark timeout 2.5 s, not 1 s**, and the host turns gating off for an off-mark
   tag — otherwise a gated still tag's 1 s polls make the LEDs flicker exactly when
   someone is reading them (*What the tag does on its own*).
2. **On the mark is a ±5 cm box, not a 5 cm circle**, and the map draws a box, so
   the tag, the tick and the map agree (*Tolerance and hysteresis*).
3. **`scenes.json` accepts a device name instead of a hardware ID** and always
   writes both, because TGT-03's hand-editing is not credible with 16 hex digits
   (*Keys*).
4. **The file stamps the calibration frame and warns on a mismatch rather than
   refusing**, because a refusal on a show night is worse than a wrong-looking mark
   (*Frame stamp*).
5. **The button latch expires after 10 s** and is cleared when a session starts, so
   a press made while idle cannot be delivered into a later scene (*Button*).

## Left to the builder

- Whether the button is read through the `gpio-keys` driver or a raw GPIO
  interrupt. Decided by measurement, with the default set: build both and take
  `gpio-keys` **only if `CONFIG_INPUT` costs under 2 KB**. The tag image is at
  178 KB of a 196 KB slot, and OTA slot margin is worth more than a driver here —
  a raw GPIO callback with a `k_work_delayable` debounce is about thirty lines and
  pulls in no subsystem.
- Whether the host sends the guidance byte every cycle or only on change, given the
  tag's 2.5 s dark rule and the link's known line-drop behaviour under load.
- The exact error-to-blink-rate curve. The mockup used a period from 900 ms far out
  to 110 ms on the doorstep, linear in distance; it looked right in a browser and
  should be confirmed by eye on a real board.
- Debounce time for the button, and whether a press while no scene is selected is
  dropped silently or reported.
- How the Scenes panel behaves while a scene is being renamed mid-track.
- Whether `scenes.json` holds the direction labels or they belong in `devices.json`
  (this design puts them in `scenes.json`).

## As built (dwm1001_twr 1.6, host as of 2026-11-26)

Where the code differs from the design above, or settles what was left open:

- **"No trusted fix" (0xFF)** is a **100 ms pip of all four LEDs once a second** (10% duty),
  not a slow even pulse, so that through a single visible LED it cannot be taken for the
  medium axis rate.
- **Rates.** Slow 2 s, medium 600 ms, fast 300 ms, all 50% duty, off one 50 ms timer. The
  host picks slow beyond 20 tolerances (1 m at 5 cm), fast within 5 (25 cm), medium in
  between (`GUIDE_SLOW_ABOVE_TOL`, `GUIDE_FAST_BELOW_TOL` in `host/src/scenes.hpp`).
- **Sending.** The host sends a byte when it changes and at least every 1.0 s; the hub
  appends it to the tag's RESPs for 2 s after the last one and clears it when the session
  ends. The hub's `guide` code is not behind `CONFIG_TWR_GUIDE` (it is inert until a host
  sends `guide`); a line for a tag that is not tracked is dropped without an answer.
- **Button.** A raw GPIO interrupt with a 30 ms delayable debounce, polled every 150 ms
  while held, latched in one atomic. `gpio-keys` was not used: `CONFIG_INPUT` cost 1.6 KB
  of flash and 1.5 KB of RAM.
- **Record / track mode.** The window's switch changes the mode live. In the terminal,
  `track --record` arms one run; the console's `record on|off` applies to the next
  `track`, because a running `track` owns the console.
- **`scenes --capture TAG=X,Y`** types a mark by hand. Such a mark carries no frame stamp
  and does not stamp the file; only a button press or the window's **Capture** does.
- **Refusals** added beyond the design: a one-dimensional run (no y), a run with
  `--cal off` (uncorrected positions), a non-finite fix, and a scenes file that cannot
  be written.
- **Versions.** The repository's `VERSION` is 1.6 with the patch level set per role at
  build time (anchor 1, hub 2, tag 3). The boards on the bench on 2026-11-26 were flashed
  by cable with one 1.6.1 build per role.
- **Still open:** which physical LED (D9 to D12) each alias drives, whether the rates read
  in the dark, and the PPK2 cost of the LEDs: the
  [ist guide's tests](../guides/ist-guide.md#3-test-procedures) (B4, C18-C21, Part E) and the
  [HIL plan](../hil/closed-loop-hil-plan.md) (the LED cost).
