# C5 lap timer

Firmware for a single-board 5.8 GHz FPV lap timer built around an ESP32-C5,
with Ethernet and PoE, GPS, a 2.4 GHz LoRa radio, 17 status LEDs, a buzzer and
a battery charger.

| Folder | What | State |
|---|---|---|
| [`firmware/`](firmware/) | The timer: laps to LiveTime as a LapRF over Ethernet, web GUI; updated over Ethernet | runs on a board; **not yet timed with a quad** |
| [`basestation/`](basestation/) | Wireless gate: a base station that controls the timer and collects its laps over LoRa, with its own web page | runs on hardware; **the radio link is not yet proven over the air** |
| [`cloud/`](cloud/) | Live links for friends, and pack reports: a small server the pilot's browser sends laps to | runs on a computer; **not deployed, and not yet part of the timer's page** |

The timer firmware is built on
[liltaket/esp32-c5-laprf-timer](https://github.com/liltaket/esp32-c5-laprf-timer),
a fork of [FPVGate C5MK](https://github.com/LouisHitchcock/FPVGateC5MK).
Do not flash that fork itself on this board: its default pins drive the
2.4 GHz amplifier ([docs/PORTING.md](docs/PORTING.md)).

## Licence

[CC BY-NC-SA 4.0](LICENSE), the licence of FPVGate C5MK, whose 5.8 GHz receive
code the timer firmware reuses (copyright Louis Hitchcock, from commit `a42d261`
of the fork) in `firmware/src/` as `radio.cpp`, `dump.cpp`, `meter.cpp` and the
scan in `scan_core.cpp`. The board test firmware that used to be here is in this
repository's history, commit [`2b05d58`](https://github.com/liltaket/c5-laptimer/tree/2b05d58/test-firmware).
Non-commercial use only. The board design is not part of this repository.
