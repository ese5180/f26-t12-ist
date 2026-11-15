# ESE5180: IoT Venture

**Team Number: 12**

**Team Name: \#XII**

| Team Member Name | Email Address                 |
| ---------------- | ----------------------------- |
| Ben Sirota       | sirotab@engineering.upenn.edu |
| Alexander Yu     | ayu2126@engineering.upenn.edu |
| Bowen Wang       | wangbw@engineering.upenn.edu  |

**GitHub Repository URL: https://github.com/ese5180/Team_XII**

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
| ------ | ------------------------------------------------------------------------- |
| SEC-01 | User data shall not be easily tracked from transactions.                  |
| SEC-02 | User identifiable data collect shall not be tampered with or intercepted. |
| SEC-03 | Messages from tampered systems shall be ignored.                          |
| SEC-04 | All key information shall be stored in a secure hardware region.          |

### Hardware Requirements Specification

| ID     | Requirement                                                                                                                                                |
| ------ | ---------------------------------------------------------------------------------------------------------------------------------------------------------- |
| HRS-01 | Any wireless link should operate in an environment heavily congested by cell phones (Avoid WiFi, Bluetooth, and cellular bands).                           |
| HRS-02 | Any wireless link should not transmit on any frequencies commonly used by wireless microphones, such as 470-608 MHz, 614-616 MHz, and 653-657 MHz.         |
| HRS-03 | The tracking hardware shall support simultaneous operation of at least four uniquely identified mobile tags throughout the defined 15 m by 15 m test area. |
| HRS-04 | The installed tracking system shall achieve horizontal position error of at most 1 ft for at least 95% of samples.                                         |
| HRS-05 | Each mobile tag shall operate for at least four hours on one battery set or charge.                                                                        |
| HRS-06 | The system shall work in a dark/blackout environment.                                                                                                      |
| HRS-07 | Any external on-the-fly control should follow the DMX512 specification.                                                                                    |

### Software Requirements Specification

| ID     | Requirement                                                                                                                                                                                                                                         |
| ------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| SRS-01 | The local application shall publish at least 10 distinct position updates per second per tag, including device ID, measurement timestamp, and stage coordinates.                                                                                    |
| SRS-02 | The operator interface shall display each tag's assigned label and current position on a calibrated stage map.                                                                                                                                      |
| SRS-03 | The application shall mark a tag's position as stale within 100 ms after its measurement age exceeds 500 ms and exclude stale positions from any automated-control output. Exception (MOT-09): while the hub's motion gating is on and the tag's last report flags it as still, the limit is the still polling period plus 500 ms (1.5 s by default); a motion report from the tag ends the exception at once. |
| SRS-04 | The system shall report each embedded device's ID, firmware version, and uptime to the selected device-management platform at least once every 60 seconds while internet access is available, without requiring internet access for local tracking. |

(3.5.1) Draw and describe your bootloading process. Answer the following questions:

![1793681289071](image/README/1793681289071.png)
● How large is your bootloader?

48 KB
● How large is your existing application code?

The application has a 200 KB. Our signed firmware image is 192 KB
● Does the bootloader or application code handle the firmware image download?

The application handles the firmware download. The downloaded image is written to Slot 1. After a reset, MCUboot verifies the image and performs the firmware update.
● What wireless communication is used to download the images to your device?

We use Bluetooth to download firmware images, because the DWM1001 supportsBluetooth, and it allows firmware updates directly from a smartphone using nRF Connect Device Manager without additional network.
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
