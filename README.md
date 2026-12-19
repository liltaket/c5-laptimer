# C5 lap timer

Firmware for a single-board 5.8 GHz FPV lap timer built around an ESP32-C5,
with Ethernet and PoE, GPS, a 2.4 GHz LoRa radio, 17 status LEDs, a buzzer and
a battery charger.

| Folder | What | State |
|---|---|---|
| [`test-firmware/`](test-firmware/) | Checks every part of a new board; can be updated over Ethernet | builds; **not yet run on a board** |
| [`firmware/`](firmware/) | The timer: laps to LiveTime as a LapRF over Ethernet, web GUI; updated over Ethernet | runs on a board; **not yet timed with a quad** |

The timer firmware is built on
[liltaket/esp32-c5-laprf-timer](https://github.com/liltaket/esp32-c5-laprf-timer),
a fork of [FPVGate C5MK](https://github.com/LouisHitchcock/FPVGateC5MK).
Do not flash that fork itself on this board: its default pins drive the
2.4 GHz amplifier ([docs/PORTING.md](docs/PORTING.md)).

## Licence

[CC BY-NC-SA 4.0](LICENSE), the licence of FPVGate C5MK, whose 5.8 GHz receive
code both firmwares reuse (copyright Louis Hitchcock, from commit `a42d261` of
the fork): unchanged in `test-firmware/src/rf5800/`, and in `firmware/src/`
as `radio.cpp`, `dump.cpp`, `meter.cpp` and the scan in `scan_core.cpp`.
Non-commercial use only. The board design is not part of this repository.
