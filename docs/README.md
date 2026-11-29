# Documentation

Everything about the ist stage tracker that is not the reference of one component.
Each component's reference stays next to its code:
[`dwm1001_twr/`](../dwm1001_twr/README.md) (hub, anchor and tag firmware),
[`host/`](../host/README.md) (`istcal` and `istgui` on the PC),
[`fleet/`](../fleet/README.md) (OTA and Memfault layer) and
[`overAir/`](../overAir/README.md) (the OTA bootloader app). The course write-up is the
root [`README.md`](../README.md).

| Folder | Document | What it is |
| --- | --- | --- |
| [`guides/`](guides/) | [`ist-guide.md`](guides/ist-guide.md) | **The one step-by-step guide:** build and flash the firmware, use the host application (window and terminal), and the test procedures in dependency order |
| [`testing/`](testing/) | [`results/`](testing/results/) | Test results, one file per part and date |
| [`hil/`](hil/) | [`closed-loop-hil-plan.md`](hil/closed-loop-hil-plan.md) | The HIL plan and its steps (assignment 3.7): motion detection with the Saleae, low power with the PPK2; board pinout and wiring |
| | [`saleae-results-2026-11-15.md`](hil/saleae-results-2026-11-15.md) | Part 1 results (captures in `GeneratedFiles/saleae/`) |
| [`low-power/`](low-power/) | [`anchor-low-power-design.md`](low-power/anchor-low-power-design.md), [`anchor-low-power-plan.md`](low-power/anchor-low-power-plan.md) | Anchors that receive only in the hub's scheduled windows (built in 1.5) |
| | [`idle-sleep-design.md`](low-power/idle-sleep-design.md), [`idle-sleep-plan.md`](low-power/idle-sleep-plan.md) | Boards that sleep between sessions and wake on the hub's burst (built in 1.7) |
| [`target-placement/`](target-placement/) | [`target-placement-design.md`](target-placement/target-placement-design.md), [`target-placement-plan.md`](target-placement/target-placement-plan.md) | Scenes, captured marks and tag LED guidance (built in 1.6) |
| [`research/`](research/) | [`uwb-calibration-algorithms.md`](research/uwb-calibration-algorithms.md) | Survey of ranging, calibration and tracking options, and what was adopted |
| | [`self-calibrating-uwb-network.md`](research/self-calibrating-uwb-network.md) | The first design proposal (Nov 8, 2026), with a note on how the built system differs |

Design and plan documents keep their original text and carry a status note at the top;
where they and a component README disagree, the README describes the code.
