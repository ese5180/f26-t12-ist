# ESE5180: IoT Venture

**Team Number: 12**

**Team Name: \#XII**


| Team Member Name | Email Address                 |
| ------------------ | ------------------------------- |
| Ben Sirota       | sirotab@engineering.upenn.edu |
| Alexander Yu     | ayu2126@engineering.upenn.edu |
| Bowen Wang       | wangbw@engineering.upenn.edu  |

**GitHub Repository URL: https://github.com/ese5180/Team_XII**

**GitHub Pages URL: https://ese5180.github.io/f26-t12-ist/**

## Concept Development

### Product Function

Our product will provide a way to track performers, props, set pieces, and other items on a stage, and utilize that information for various purposes. Some planned integrations:

- Automated Follow Spotlight
- Long-distance directional microphones
- A system to help stage crew ensure that set pieces are in the correct position

### Target Market & Demographics

Our target user is technical designers for theater. The purchasers would be producers/production managers in theaters.
Our product will be deployed in theaters or other performance spaces.
The earned income of broadway + non-profit theaters in the US in 2026 is 3.75 billion ([Statista](https://www.statista.com/topics/1299/theatre-and-broadway))
I expect that we can capture only a small part of the market, maybe 1% or less. Many small theaters would not want to invest in a system like this, and many larger theaters would use a different system. The goal is to create a system that will not break the bank, but still be useful for smaller theaters.
There are a decent number of competitors in the space, such as [BlackTrax](https://cast-soft.com/blacktrax/), [Martin Audio](https://martin-audio.com/products/electronics/stagetracker-ii), and [Follow Me](https://follow-me.com/).

### Stakeholders

We have communicated with:

- Kyle Amick, Director of Production, Temple University School of Theater, Film and Media Arts
- Megan Lampron, Assistant Production Manager, Walnut Street Theater

### System-Level Diagrams

![1790560825286](image/README/1790560825286.png)![1790560840461](image/README/1790560840461.png)

### Security Requirements Specification


| ID     | Requirement                                                               |
| -------- | --------------------------------------------------------------------------- |
| SEC-01 | User data shall not be easily tracked from transactions.                  |
| SEC-02 | User identifiable data collect shall not be tampered with or intercepted. |
| SEC-03 | Messages from tampered systems shall be ignored.                          |
| SEC-04 | All key information shall be stored in a secure hardware region.          |

### Hardware Requirements Specification


| ID     | Requirement                                                                                                                                                |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| HRS-01 | Any wireless link should operate in an environment heavily congested by cell phones (Avoid WiFi, Bluetooth, and cellular bands).                           |
| HRS-02 | Any wireless link should not transmit on any frequencies commonly used by wireless microphones, such as 470-608 MHz, 614-616 MHz, and 653-657 MHz.         |
| HRS-03 | The tracking hardware shall support simultaneous operation of at least four uniquely identified mobile tags throughout the defined 15 m by 15 m test area. |
| HRS-04 | The installed tracking system shall achieve horizontal position error of at most 1 ft for at least 95% of samples.                                         |
| HRS-05 | Each mobile tag shall operate for at least four hours on one battery set or charge.                                                                        |
| HRS-06 | The system shall work in a dark/blackout environment.                                                                                                      |
| HRS-07 | Any external on-the-fly control should follow the DMX512 specification.                                                                                    |

### Software Requirements Specification


| ID     | Requirement                                                                                                                                                                                                                                                                                                                                                                                                    |
| -------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| SRS-01 | The local application shall publish at least 10 distinct position updates per second per tag, including device ID, measurement timestamp, and stage coordinates. Exception (MOT-09): while the hub's motion gating is on, a still tag may report once per second, returning to 10 per second within one second of moving.                                                                                      |
| SRS-02 | The operator interface shall display each tag's assigned label and current position on a calibrated stage map.                                                                                                                                                                                                                                                                                                 |
| SRS-03 | The application shall mark a tag's position as stale within 100 ms after its measurement age exceeds 500 ms and exclude stale positions from any automated-control output. Exception (MOT-09): while the hub's motion gating is on and the tag's last report flags it as still, the limit is the still polling period plus 500 ms (1.5 s by default); a motion report from the tag ends the exception at once. |
| SRS-04 | The system shall report each embedded device's ID, firmware version, and uptime to the selected device-management platform at least once every 60 seconds while internet access is available, without requiring internet access for local tracking.                                                                                                                                                            |

(3.5.1) Draw and describe your bootloading process. Answer the following questions:

![1793681289071](image/README/1793681289071.png)
● How large is your bootloader?

48 KB
● How large is your existing application code?

The application slot is 200 KB (196,272 bytes usable for the image). Our signed firmware images (dwm1001_twr 1.6) are 171–180 KB: tag 179,568 B, hub 178,964 B, anchor 171,280 B; the overAir bootloader app is 170,568 B ([flash budget](fleet/README.md#flash-budget))
● Does the bootloader or application code handle the firmware image download?

The application handles the firmware download. The downloaded image is written to Slot 1. After a reset, MCUboot verifies the image and performs the firmware update.
● What wireless communication is used to download the images to your device?

We use Bluetooth to download firmware images, because the DWM1001 supports Bluetooth, and it allows firmware updates directly from a smartphone using nRF Connect Device Manager without additional network.
○ If you have multiple wireless communications at your disposal, why did you choose this
method?
● Where are the downloaded firmware images stored?

The downloaded firmware images are stored in Slot 1
● What features have you enabled to handle firmware update failures?
○ Failures can include, but are not limited to, invalid signatures, faulty code with a valid
signature, and corrupted firmware downloads.

MCUboot verifies the signature of firmware image before booting it.

The Test and Confirm mechanism allows the device to temporarily boot the new firmware

(3.4.1) Commit the updated code to your GitHub repository and provide the URL

[https://github.com/ese5180/f26-t12-invisible-spike-tape.git](https://github.com/ese5180/f26-t12-invisible-spike-tape.git)

<<<<<<< HEAD
(3.11.3) Submit a PDF of your current GitHub README to Gradescope
=================================================================

## 3.7 Closing the Loop: HIL Testing + AI

### Why this feature

Every DWM1001 already carries an ST LIS2DH12 accelerometer, so we added **motion detection** to the tag with no extra parts. It helps the product in two ways:

- **Calibration quality:** bench and field calibration assume every board is still. A tag that reports "moving" lets the PC throw out samples taken while someone bumped it.
- **Power:** a still tag (a prop on its mark, a performer waiting) can range less often. When the hub turns **motion gating** on, a still tag polls once a second instead of ten times, and returns to full rate as soon as it moves.

Gating must never get in the way of calibration, so it is **off at every boot** and only an explicit hub command turns it on.

### How we set up the development and test loop

One Claude Code session (run through Hapimatic) wrote the firmware, built and flashed it, ran the tests and fixed what the tests found, then repeated:

1. **Build** all three roles (`tools\ncs.cmd west build ...`) and check each image fits its 196 KB slot.
2. **Flash** the tag over J-Link (`west flash --dev-id <J-Link serial>`, no `--erase`, so stored calibration survives).
3. **Drive the boards** over their USB consoles (`GeneratedFiles/hil/serial.ps1`, and `check_e.ps1`, which sends hub and tag commands on a timed schedule and logs both).
4. **Measure** with a Saleae Logic 8 that Claude controls through the Logic 2 MCP server: the accelerometer's I2C bus on J7 pins 5/6 and three firmware marker pins (interrupt, `moving`, DW1000 awake) on J7 pins 4/7/8.
5. **Analyse** the exported CSVs with small scripts (`GeneratedFiles/hil/i2c_txn.py`, `edges.py`, `check_c.py`, `check_e.py`) that print PASS/FAIL per requirement. On a failure, Claude reads the capture, fixes the firmware and goes back to step 1.

Most checks run unattended: the accelerometer's built-in **self-test** moves its proof mass electrostatically, so the whole interrupt chain can be exercised 50 times without anyone touching the board. For the one check that needs real motion, Claude arms the Saleae and asks a person to wiggle the board. The loop found and fixed four real defects (sensor missing at boot, an I2C interrupt storm that could disable detection, a marginal 400 kHz bus, and a low-power tag losing its radio after a reboot). The plan is [`docs/hil/closed-loop-hil-plan.md`](docs/hil/closed-loop-hil-plan.md); the results are in [`docs/hil/saleae-results-2026-11-15.md`](docs/hil/saleae-results-2026-11-15.md), and every capture is in `GeneratedFiles/saleae/`. All project documentation is indexed in [`docs/README.md`](docs/README.md).

### How the feature works

Everything is under `CONFIG_TWR_MOTION` (`dwm1001_twr/Kconfig`, on for tags and the hub).

**Board layer:** [`dwm1001_twr/boards/decawave_dwm1001_dev.overlay`](dwm1001_twr/boards/decawave_dwm1001_dev.overlay) points the `accel0` alias at the LIS2DH12, routes its any-motion interrupt to INT1 (not latched, rising edge), runs the I2C bus at 100 kHz and declares the three Saleae marker pins (`twr-mark-gpios`: P0.27, P0.23, P0.13).

**Tag, sensor side:** [`dwm1001_twr/src/motion.c`](dwm1001_twr/src/motion.c)

- `main()` (`src/main.c`) calls `motion_init()`, which reads WHO_AM_I with `i2c_reg_read_byte_dt()` (retrying, since the first transfer after boot is NACKed), starts Zephyr's LIS2DH driver with `device_init()`, and in `configure()` sets the high-pass filter, the 250 mg threshold and duration with `sensor_attr_set()`, then arms the interrupt with `sensor_trigger_set(SENSOR_TRIG_DELTA, on_motion)`. It prints `@X ok` or `@X missing`; a missing sensor does not stop ranging.
- From then on the CPU never polls the sensor. When the LIS2DH12 raises INT1, `int1_isr()` pulses the CH2 marker, and the driver reads INT1_SRC and calls `on_motion()`. That sets `moving` (CH3 marker, `@X 1`, `fleet_set_moving()` for the Memfault heartbeat) and gives a semaphore that wakes a sleeping tag early.
- `hold_expired()` clears `moving` (`@X 0`) 2 s after INT1 was last seen high. `rearm_check()` re-arms the trigger if the driver ever fails a read, so detection cannot silently stop.
- `motion_flags()` packs sensor / moving / gated into one byte; `motion_set_gating()` is the only way gating changes, and is only called for hub commands or to turn it off. `motion selftest [ms]` (shell) drives the self-test.

**Tag, radio side:** [`dwm1001_twr/src/uwb_node.c`](dwm1001_twr/src/uwb_node.c)

- Every POLL, RESP and HELLO the tag sends carries `motion_flags()`, so the hub always knows whether the tag is moving.
- `tag_track()` runs hub-scheduled tracking. The hub's response carries a GATE field (`parse_resp_extra()`), which is how gating is switched while tracking. If gating is on and the tag is still, the tag marks its POLL "still" and `tag_wait()` / `still_wait()` skip the next nine 100 ms slots, waiting on `motion_wait()` so an interrupt brings it back in the next reachable slot. When the session ends, gating turns off.
- `handle_motion()` handles the hub's MOTION frame when the tag is not tracking and acknowledges it with `send_ack()`.

**Hub:** [`dwm1001_twr/src/hub.c`](dwm1001_twr/src/hub.c)

- `cmd_motion()` implements `motion <addr|all> on|off`: a MOTION frame per tag with `motion_send()` / `send_and_ack()`, or, while tracking, the state that `trk_poll()` puts into each response. `note_motion()` prints `@X <addr> moving|gating <0|1>` whenever a tag's reported state changes, so the PC can drop samples taken while a board moved.
- `motion_all_off()` broadcasts "gating off" whenever `cmd_scan()` or `cmd_mode()` starts a scan, bench, field or idle mode.
- `trk_miss()` stays silent for the slots a still tag agreed to skip (`skip_left`), so a gated tag produces no false misses.

**Shared:** [`dwm1001_twr/src/uwb_radio.h`](dwm1001_twr/src/uwb_radio.h) defines the frame type `UWB_MOTION` and the `UWB_MF_*` / `UWB_RESP_GATE` flags; `uwb_sleep()` / `uwb_wake()` in `uwb_radio.c` drive the DW1000-awake marker, and `uwb_radio_init()` wakes a DW1000 left asleep by a reboot. `fleet/src/fleet_management.c` reports `uwb_moving` and `motion_events` in the Memfault heartbeat.

## 3.8 Concept Refinement

Let’s take your IoT Venture concept further and explore more implementation details and product pricing.

### Concept Review & Refresh

Read through your Concept Development submission.

(3.8.1) Update your concept as needed in the following sections (if no changes, paste your prior work):

### Description

Our product, is a wireless positioning system designed to help theater staff accurately place stage props and set pieces. Our system will track the positions of stage props and provide the real time positioning through a graphical interface.  This will help the people to locate the tagged stage props in real time, minimize the impact of the visible floor markings on the stage and reduce the setup time. Our system is formed by the multiple DWM1001 devices. Four DWM1001 devices will be used as the anchors, and they will be fixed around the stage to provide positioning references. One DWM1001 device will be used as UWB listener, and it will collects positioning data for display. The multiple DWM1001 devices will be used as tags, and it will be attached to stage props for positioning.

### Product Function

Our product will provide a way to track props on a stage:

- Anchors: Four fixed anchors around the stage to provide positioning references.
- Tags: Attached to stage props for positioning.
- UWB Listener: Collects positioning data for displa
- User Interface: Show the current position of the piece relative to ideal on a bluetooth device.
- Multiple APIs: OSC (Open Sound Control), PSN (PosiStageNet), Art-Net, sACN (ANSI E1.31), Custom Integrations (Available Upon Request)

### Target Market & Demographics

Our target user is technical designers for theater. The purchasers would be producers/production managers in theaters.
Our product will be deployed in theaters or other performance spaces.
The earned income of broadway + non-profit theaters in the US in 2026 is 3.75 billion ([Statista](https://www.statista.com/topics/1299/theatre-and-broadway))
I expect that we can capture only a small part of the market, maybe 1% or less. Many small theaters would not want to invest in a system like this, and many larger theaters would use a different system. The goal is to create a system that will not break the bank, but still be useful for smaller theaters.
There are a decent number of competitors in the space, such as [BlackTrax](https://cast-soft.com/blacktrax/), [Martin Audio](https://martin-audio.com/products/electronics/stagetracker-ii), and [Follow Me](https://follow-me.com/).

### Stakeholders

We have communicated with:

- Kyle Amick, Director of Production, Temple University School of Theater, Film and Media Arts
- Megan Lampron, Assistant Production Manager, Walnut Street Theater

### System-Level Diagrams

![1795231418553](image/README/1795231418553.png)![1795231421385](image/README/1795231421385.png)

### Security Requirements Specification


| ID     | Requirement                                                               |
| -------- | --------------------------------------------------------------------------- |
| SEC-01 | User data shall not be easily tracked from transactions.                  |
| SEC-02 | User identifiable data collect shall not be tampered with or intercepted. |
| SEC-03 | Messages from tampered systems shall be ignored.                          |
| SEC-04 | All key information shall be stored in a secure hardware region.          |

### Hardware Requirements Specification


| ID     | Requirement                                                                                                                                                |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| HRS-01 | Any wireless link should operate in an environment heavily congested by cell phones (Avoid WiFi, Bluetooth, and cellular bands).                           |
| HRS-02 | Any wireless link should not transmit on any frequencies commonly used by wireless microphones, such as 470-608 MHz, 614-616 MHz, and 653-657 MHz.         |
| HRS-03 | The tracking hardware shall support simultaneous operation of at least four uniquely identified mobile tags throughout the defined 15 m by 15 m test area. |
| HRS-04 | The installed tracking system shall achieve horizontal position error of at most 1 ft for at least 95% of samples.                                         |
| HRS-05 | Each mobile tag shall operate for at least four hours on one battery set or charge.                                                                        |
| HRS-06 | The system shall work in a dark/blackout environment.                                                                                                      |
| HRS-07 | Any external on-the-fly control should follow the DMX512 specification.                                                                                    |

### Software Requirements Specification


| ID     | Requirement                                                                                                                                                                                                                                                                                                                                                                                                    |
| -------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| SRS-01 | The local application shall publish at least 10 distinct position updates per second per tag, including device ID, measurement timestamp, and stage coordinates. Exception (MOT-09): while the hub's motion gating is on, a still tag may report once per second, returning to 10 per second within one second of moving.                                                                                      |
| SRS-02 | The operator interface shall display each tag's assigned label and current position on a calibrated stage map.                                                                                                                                                                                                                                                                                                 |
| SRS-03 | The application shall mark a tag's position as stale within 100 ms after its measurement age exceeds 500 ms and exclude stale positions from any automated-control output. Exception (MOT-09): while the hub's motion gating is on and the tag's last report flags it as still, the limit is the still polling period plus 500 ms (1.5 s by default); a motion report from the tag ends the exception at once. |
| SRS-04 | The system shall report each embedded device's ID, firmware version, and uptime to the selected device-management platform at least once every 60 seconds while internet access is available, without requiring internet access for local tracking.                                                                                                                                                            |

### Power Budget

(3.8.2) Create a rough power budget for your end device.

[https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid=2020998309](https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid=2020998309)

(3.8.3) Create a detailed Bill of Materials for the physical elements of your product.

[https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid=2020998309](https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid=2020998309)

(3.8.4) Estimate the software costs of operation in your product.

[https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid=2020998309](https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid=2020998309)

(3.8.5) Complete your product’s financial model, including a pricing strategy and sale price.

[https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid#gid=2020998309](https://docs.google.com/spreadsheets/d/1q_c8UjJ-GOsbpDtIWRV2_fU-aJskCVIiGIXV05UGJcc/edit?gid=2020998309#gid=2020998309)

>>>>>>> PC-host-GUI-application
>>>>>>>
>>>>>>
>>>>>
>>>>
>>>
>>

3.13 Final Report (Website)
It’s time for a retrospective (sometimes called a post-mortem). Reflect on and respond to the following questions
to gain a deeper understanding of your successes and failures.
(3.13.1) Create a website & list your GitHub Website URL
(3.13.2) SRS Validation:


| ID     | Requirement                                                                                                                                                                                                                                                                                                                                                                                                    |  |
| -------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | -- |
| SRS-01 | The local application shall publish at least 10 distinct position updates per second per tag, including device ID, measurement timestamp, and stage coordinates. Exception (MOT-09): while the hub's motion gating is on, a still tag may report once per second, returning to 10 per second within one second of moving.                                                                                      |  |
| SRS-02 | The operator interface shall display each tag's assigned label and current position on a calibrated stage map.                                                                                                                                                                                                                                                                                                 |  |
| SRS-03 | The application shall mark a tag's position as stale within 100 ms after its measurement age exceeds 500 ms and exclude stale positions from any automated-control output. Exception (MOT-09): while the hub's motion gating is on and the tag's last report flags it as still, the limit is the still polling period plus 500 ms (1.5 s by default); a motion report from the tag ends the exception at once. |  |
| SRS-04 | The system shall report each embedded device's ID, firmware version, and uptime to the selected device-management platform at least once every 60 seconds while internet access is available, without requiring internet access for local tracking.                                                                                                                                                            |  |

● Based on your quantified system performance, comment on how you achieved or fell short of your
expected software requirements.
● Validate at least three software requirements, showing how you tested and your proof of work (videos,
images, logic analyzer/oscilloscope captures, etc.).

### (3.13.3) HRS Validation


| ID     | Requirement                                                                                                                                                |  |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ | -- |
| HRS-01 | Any wireless link should operate in an environment heavily congested by cell phones (Avoid WiFi, Bluetooth, and cellular bands).                           |  |
| HRS-02 | Any wireless link should not transmit on any frequencies commonly used by wireless microphones, such as 470-608 MHz, 614-616 MHz, and 653-657 MHz.         |  |
| HRS-03 | The tracking hardware shall support simultaneous operation of at least four uniquely identified mobile tags throughout the defined 15 m by 15 m test area. |  |
| HRS-04 | The installed tracking system shall achieve horizontal position error of at most 1 ft for at least 95% of samples.                                         |  |
| HRS-05 | Each mobile tag shall operate for at least four hours on one battery set or charge.                                                                        |  |
| HRS-06 | The system shall work in a dark/blackout environment.                                                                                                      |  |
| HRS-07 | Any external on-the-fly control should follow the DMX512 specification.                                                                                    |  |

● Based on your quantified system performance, comment on how you achieved or fell short of your
expected hardware requirements.
● Validate at least three hardware requirements, showing how you tested and your proof of work (videos,
images, logic analyzer/oscilloscope captures, etc.).
(3.13.4) What parts of your project would you consider a success? Why?
(3.13.5) What parts of your project didn’t go well? Why?
(3.13.6) If you had to do it again, how might you change your development approach given the finite time and
money resources?
(3.13.7) Would you change your system design after this development cycle? For example:
● Was your wireless communication protocol the correct choice?
● Would other sensors or actuators work better?
● Did your target market want something different?
27

In addition to these questions, include evidence of your product working.
(3.13.8) Images of your final product hardware implementation

<p align="center">
  <img src="image/README/1797076796424.jpg" width="45%">
  <img src="image/README/1797077232711.jpg" width="45%">
</p>

<p align="center">
  <img src="image/README/1797077285375.jpg" width="45%">
  <img src="image/README/1797076807958.jpg" width="45%">
</p>

<p align="center">
  <img src="image/README/1797076850130.jpg" width="45%">
  <img src="image/README/1797076853726.jpg" width="45%">
</p>

<p align="center">
  <img src="image/README/1797076893151.jpg" width="45%">
  <img src="image/README/1797076984981.jpg" width="45%">
</p>

<p align="center">
  <img src="image/README/1797076954870.jpg" width="45%">
  <img src="image/README/1797076970301.jpg" width="45%">
</p>

● Remember, we have a light box in the Detkin Lab for taking nicer photos with good lighting.
● You might not want a sterile environment for these photos - consider taking the photos where your
device would be operating!
(3.13.9) A <=5 minute video demonstrating:
● A brief introduction to your product
● Your product’s hardware is operating as designed (sensors collect data, actuators perform operations,
algorithms manipulate data, etc.)
● Memfault and/or AWS IoT integration features for device management and data collection
● And… anything else you think is critical!
(3.13.10) Ensure your source code for all firmware and software is uploaded into this repository.
(3.13.11) AI Disclosure: How did you leverage AI throughout this project?
