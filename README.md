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

Our product, Invisible Cue, will provide a way for stage crew in a theater to accurately position sets and props on a stage without the need for brightly visible spike tape. We use Ultra Wideband positioning to save and recall locations so that the items can be positioned the same way every time.

In addition, we also will include APIs for OSC, PSN, Art-Net, and sACN to be able to interface with any modern lighting/sound console so that our product can be used for any kind of automation that you could think of, including:

- Automated Follow Spotlight
- Long-distance directional microphones

### Target Market & Demographics

Our target user is technical designers for theater. The purchasers would be producers/production managers in theaters.
Our product will be deployed in theaters or other performance spaces.
The earned income of broadway + non-profit theaters in the US in 2026 is 3.75 billion ([Statista](https://www.statista.com/topics/1299/theatre-and-broadway))
We expect that we can capture only a small part of the market, maybe 1% or less. Many small theaters would not want to invest in a system like this, and many larger theaters would use a different system. The goal is to create a system that will not break the bank, but still be useful for smaller theaters.
There are a decent number of competitors in the space, such as [BlackTrax](https://cast-soft.com/blacktrax/), [Martin Audio](https://martin-audio.com/products/electronics/stagetracker-ii), and [Follow Me](https://follow-me.com/).

### Stakeholders

We have communicated with:

- Kyle Amick, Director of Production, Temple University School of Theater, Film and Media Arts
- Megan Lampron, Assistant Production Manager, Walnut Street Theater

### System-Level Diagram

![alt text](image/diagram_final.png)

### Pricing

- $1000: Starter kit including 1x Hub, 3x Anchors, and 4x Tags
- $300:  Expansion kit including 2x additional tags
- $8 / day: Access to additional lighting and sound automation interfaces

### Security Requirements Specification


| ID     | Requirement                                                               |
| -------- | --------------------------------------------------------------------------- |
| SEC-01 | User data shall not be easily tracked from transactions.                  |
| SEC-02 | User identifiable data collect shall not be tampered with or intercepted. |
| SEC-03 | Messages from tampered systems shall be ignored.                          |
| SEC-04 | All key information shall be stored in a secure hardware region.          |

### Hardware Requirements Specification


| ID     | Requirement                                                                                                                                                | Completed?                                                               | Validation                                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------ | -------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| HRS-01 | Any wireless link should operate in an environment heavily congested by cell phones (Avoid WiFi, Bluetooth, and cellular bands).                           | ✅ (We use Bluetooth but provide USB as an alternate form of connection) | ![1797113357092](image/README/1797113357092.png)<br /> USB connection                                                                                                                                                                                                                                                                                                                                                                                           |
| HRS-02 | Any wireless link should not transmit on any frequencies commonly used by wireless microphones, such as 470-608 MHz, 614-616 MHz, and 653-657 MHz.         | ✅                                                                       | According to the DWM1001 datasheet, the UWB operates within a frequency range of 6240–6739.2 MHz.<br />Bluetooth operate in the 2.4 GHz                                                                                                                                                                                                                                                                                                                       |
| HRS-03 | The tracking hardware shall support simultaneous operation of at least four uniquely identified mobile tags throughout the defined 15 m by 15 m test area. | ✅                                                                       | ![1797114084797](image/README/1797114084797.png)<br />Tracking tags                                                                                                                                                                                                                                                                                                                                                                                            |
| HRS-04 | The installed tracking system shall achieve horizontal position error of at most 1 ft for at least 95% of samples.                                         | ✅                                                                       | Through manual measurements, the horizontal position error is less than 1 ft .                                                                                                                                                                                                                                                                                                                                                                              |
| HRS-05 | Each mobile tag shall operate for at least four hours on one battery set or charge.                                                                        | ✅                                                                       | ![1797116059955](image/README/1797116059955.png) <br />Current was measured using the PPK2 under different operating conditions.<br />Each tag uses a battery with a capacity of 2000 mAh. <br />The measured average current consumption is 4.46 mA in tracking mode with low power enabled, 17.10 mA with low power disabled, and 134.17 mA in searching mode. Even in searching mode,  the 2000 mAh battery can provide an operating time of over 10 hours |
| HRS-06 | The system shall work in a dark/blackout environment.                                                                                                      | ✅                                                                       | ![1797114405391](image/README/1797114405391.png)<br />The LED indicators are visible in the dark environment, allowing users to use the device without additional lighting.                                                                                                                                                                                                                                                                                    |
| HRS-07 | Any external on-the-fly control should follow the DMX512 specification.                                                                                    | N/A                                                                      |                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |

### Software Requirements Specification


| ID     | Requirement                                                                                                                                                                                                                                                                                                                                                                                           | Completed? | Validation                                                                                                                                                                                                                   |
| -------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- | ------------ | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| SRS-01 | The local application shall publish at least 10 distinct position updates per second per tag, including device ID, measurement timestamp, and stage coordinates. Exception: while the hub's motion gating is on, a still tag may report once per second, returning to 10 per second within one second of moving.                                                                                      | ✅         | ![1797118231801](image/README/1797118231801.png)<br />The logic analyzer shows that the wake-up frequency decreases from 10 Hz to 1 Hz when the mobile tag remains stationary and returns to 10 Hz when motion is detected. |
| SRS-02 | The operator interface shall display each tag's assigned label and current position on a calibrated stage map.                                                                                                                                                                                                                                                                                        | ✅         | ![1797117252921](image/README/1797117252921.png)<br />labeled tag and current position on a calibrated stage map.                                                                                                            |
| SRS-03 | The application shall mark a tag's position as stale within 100 ms after its measurement age exceeds 500 ms and exclude stale positions from any automated-control output. Exception: while the hub's motion gating is on and the tag's last report flags it as still, the limit is the still polling period plus 500 ms (1.5 s by default); a motion report from the tag ends the exception at once. | ✅         |                                                                                                                                                                                                                              |
| SRS-04 | The system shall be able to report each embedded device's ID, firmware version, and uptime to the selected device-management platform while internet access is available, without requiring internet access for local tracking.                                                                                                                                                                       | ✅         | ![1797120329291](image/README/1797120329291.png)<br />All eight devices are registered on the memfault for remote device management and monitoring.                                                                        |

We were able to meet all of our hardware and software requirements (other than external on-the-fly controls, which we did not implement, this would mostly be for if we created a spotlight or other lighting fixture to go with our product). Most of our requirements were more to do with the architecture rather than performance, so they are a simple yes or no checkoff (for example using certain frequencies or how the operator interface looks). For the others, we left them intentionally non-restrictive, mostly so as to help keep the costs down. This also had a side effect of making them easier to complete than if we optimized everything perfectly.

#### What parts of your project would you consider a success? Why?

The ease of use of our product is a big success. Apart from the factory tuning, which only needs to be done once, the calibration and tracking all happen automatically without any intensive setup process.

#### What parts of your project didn’t go well? Why?

The user interface wasn't as easy to read as we would have liked. The board we used only had a few LEDs in a linear position, which doesn't allow a lot of flexibility in how the information is presented. We also originally wanted to have a separate display or phone app, but we ended up not having the time to implement it.

#### If you had to do it again, how might you change your development approach given the finite time and money resources?

The biggest thing we would change is integrating the battery/charger earlier. Since we implemented the battery so late, we didn't realize that there wasn't an on-board battery charger, and we had to hack together a solution.

#### Would you change your system design after this development cycle?

I think the biggest change we would make would be to re-target the automated follow spots as our main integration. Based on talking to more people, it seems like an actually affordable way to replace manual follow spots for smaller non-IATSE theaters would be more useful.

### Images of our final product hardware implementation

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

### Video intro to our project

[Link to demonstration of our project working](https://drive.google.com/file/d/1XCdCrS766E07myB76WUH7N5G3zLnbCaI/view?usp=sharing)

### AI Disclosure: How did you leverage AI throughout this project?

We used AI to help us write code for our project, especially on the user interface side. We used AI to help us figure out the locationing algorithms, as well as debugging.
