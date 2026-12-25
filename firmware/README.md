# Timer firmware

The lap timer itself. It scans up to eight pilots' 5.8 GHz video channels and
reports laps to LiveTime as an ImmersionRC LapRF 8-Way over Ethernet (TCP port
5403). The timer also serves a web GUI for the seats, laps, LEDs and its
network name.

It is built on
[liltaket/esp32-c5-laprf-timer](https://github.com/liltaket/esp32-c5-laprf-timer)
(commit `a42d261`), a fork of
[FPVGate C5MK](https://github.com/LouisHitchcock/FPVGateC5MK). What that
firmware does that this board cannot (the FPVGate UART link, the USB console
and the RotorHazard USB node) is removed; see
[docs/PORTING.md](../docs/PORTING.md).

## Before you power it

- **Never connect USB to a computer while PoE is plugged in.** The PoE input is
  not isolated from board ground.
- **The battery cells have no protection board.** The firmware sets the charge
  limits and cuts off at low voltage in every mode, but check polarity, and
  that both cells are at the same voltage, before fitting them.

## Build

```sh
cd firmware
pip install -r requirements-build.txt   # PlatformIO Core 6.1.18
pio run
```

The first build downloads ESP-IDF 5.5.1 and the ESP32-C5 toolchain. The build
fails if static data reaches the SRAM bank the radio's I/Q dumps are written
to (`check_sram.py`). After changing `sdkconfig.defaults`, delete the
generated `sdkconfig.c5laptimer` so the new settings apply.

`web/index.html` is the frame of the web page: each `@@` line in it stands for a file of `web/css/` or
`web/js/`, put in by `tools/page_join.py`. The page goes in without comments and with short names for the script's own
variables (`tools/page_short.py`), so an error in the browser's console names
variables that `web/js/` does not have. `PAGE_AS_WRITTEN=1 pio run`
builds it in as it is written, some 40 kB larger; the same goes for the base
station. Without a board, `webui-dev/mock_server.py` always serves it as it is
written. On a Mac with Apple's own processor the names stay long, and the build
says so: no release is built there.

## First flash, over USB

With **PoE unplugged**:

```sh
pio run -t upload
```

Pick the port with `--upload-port` if several are connected. If the board
does not accept a flash, pull GPIO28 low while pressing reset.

The first flash has to be over USB: it writes the bootloader and the partition
table with the two app slots that updates over Ethernet need. A board already
running the board test firmware (commit `2b05d58`) has the same partition
table and can take this firmware over Ethernet instead.

Without PlatformIO, flash the files of a build (`.pio/build/c5laptimer/`)
with esptool:

```sh
esptool.py --chip esp32c5 write_flash 0x2000 bootloader.bin 0x8000 partitions.bin \
    0xf000 ota_data_initial.bin 0x20000 firmware.bin
```

## Update over Ethernet

Also on PoE, with USB unplugged:

```sh
pio run
./eth-upload.sh <address>          # sends .pio/build/c5laptimer/firmware.bin
# or
curl --data-binary @.pio/build/c5laptimer/firmware.bin http://<address>/update
```

or open `http://<address>/update` in a browser and pick `firmware.bin` (not
the `.elf`). The timer writes the image to its other app slot, checks it and
restarts into it. A new image runs on trial: it is kept once it has an
address and its web server is up again. If it is not online within 3 minutes
of booting (or 2 minutes after the link first came up, whichever is later), or
crashes before, the timer goes back to the previous image
([`src/boot_policy.h`](src/boot_policy.h)).

## Update over the gate link

With no cable, a base station updates the timer over the LoRa link: each
build also writes `.pio/build/c5laptimer/update.c5u`, a package signed with
the key from `tools/ota_package.py keygen` (kept outside the repository)
that holds the whole image and the changes from the last builds. The steps
and the page: [`../basestation/README.md`](../basestation/README.md). There
the new image is kept once the base station hears it run, as the timer has
no network to prove itself on.

## On the network

The timer asks for an address over DHCP and answers to `<name>.local` (mDNS),
`001.local` until a name is set in the web GUI. It also answers to
`timer.local`, the same for every timer: with several on one network one of them
has it, and the others only their own names. On a cable straight to a
computer, with no DHCP answer, it takes 192.168.4.1 and gives the computer an
address: after 3 seconds if that computer is the only device on the cable and
has asked twice, else after 15. It stops as soon as another DHCP server answers
([`src/direct_dhcp.h`](src/direct_dhcp.h)).

| Where | What |
|---|---|
| `http://<address>/` | web GUI |
| `http://<address>/status` | firmware, network, LapRF client, battery, GPS and scan state |
| `http://<address>/api/hw` | the board's peripherals as JSON (the web GUI's System view) |
| `http://<address>/api/pair` | whose this timer is and who uses it now, and removing its owner (see [Pairing](../basestation/README.md#pairing)) |
| `http://<address>/api/laps` | the laps saved on the flash, from every start, and clearing them (see [Saved laps](../basestation/README.md#saved-laps)) |
| `http://<address>/api/modes` | how the timer spent its time: awake, resting, on cable or off, and the battery (see [Power modes](../basestation/README.md#power-modes)) |
| `http://<address>/log` | the log of this run and the ones before, crashes included |
| `http://<address>/update` | firmware update |
| TCP port 5403 | LapRF, one client at a time (LiveTime) |

The battery shows as `timer.power` in `/api/state`, and the GPS in short as
`timer.gps`, the same on the timer and on a base station over LoRa (there
without the PoE, input and system voltages and the TS pin). A full battery
on outside power looks like none to the charger. `battery` is then null
until one has been seen since the timer last lost power. `bat_pct` is an
estimate from the voltage (the charger cannot measure the current out of
the cells): the reading corrected for the current through the cells, on a
typical Li-ion curve with 0 % at the 3.3 V cut-off, smoothed, and held so
it only falls on battery and only rises while charging. Near full it
follows the falling charge current instead, up to the percent of the set
full voltage (about 90 % at 4096 mV) (`src/power_logic.h`,
`BatteryGauge`). Not calibrated on these cells. Charging stops
while the timer's own temperature is below 25 C and starts again above
28 C (`cold`). The chip runs 25-30 C above the room, so this is about 0 C
around the timer: lithium cells must not be charged colder, and the board
has no thermistor at the cells (its TS pin, `ts_pct`, reads a fixed level).
Likewise charging stops above 70 C and starts again below 65 C (`hot`),
about 45 C at the cells. `throttled` is the charger lowering its current
because its own chip is hot. `POST /api/cmd` controls the battery on both:

- `cmd=power&charge=0|1&max_ma=256-1024&full_mv=4000-4208` sets charging,
  with what is left out unchanged, and is saved. The current never goes above
  the 1024 mA the board has always charged with. A lower full voltage makes
  the cells last longer.
- `cmd=restart` restarts the timer after a second, except while a round is
  staged or runs or new firmware comes in. The next start is a normal one,
  also from safe mode. Passes and rounds are kept in RAM, so they are lost.
- `cmd=poweroff`, while the timer runs on its battery, turns it off after
  10-15 s. Plugging in power turns it on again.

On its battery the timer cuts the cells off (ship mode) after about 20 s
under 3.3 V, also across restarts; only PoE or USB power turns it on again
(the board has no button). A reading under 2.5 V counts as no battery, so cells
that empty are not cut off. One wrong reading of the voltage or of the power
source starts the 20 s anew. In tests against a model of the charger with one
answer in five wrong, the cut-off came at 3.29 V on average, and at 3.20 V in
the worst of 400 runs. `/status` counts the readings missed, and the settings
of the charger that two reads in a row did not agree on ("differing"). On
battery with no Ethernet cable for a minute it powers the Ethernet transceiver down (about 60 mA) and powers it up for 6 s
in every 36 s to look for one, so a cable plugged in on battery is found
within about 40 s. While a base station talks to it, it looks only every
5 minutes. PoE powers it up at once.

Also on battery the GPS sleeps, and wakes every 15 minutes to set the time
again (`gps_sleep`). Between them the time of day may be up to 10 ms off. Laps
and splits never use it. What runs by what goes on now is one table,
`src/power_plan.h`. `/api/modes` tells which savings were in use.

On battery with no network cable, no race, and no pass or command for 15
minutes, the timer **rests**: the scan stops and the lights go off (only the
events with a low battery). Four times a second it powers the 5 GHz radio
up for one reading of each seat, and down again. A signal clearly over a
seat's noise (a video transmitter turned on) wakes it, and so do a command,
a race, outside power or a cable. Passes are only timed awake, so a drone
that comes in fast within about a second of being turned on can miss its
first lap.

If two runs in a row end unplanned (a crash, a watchdog) before the timer has
been online or timing for 90 seconds after boot, the next start is **safe
mode**: only Ethernet, the battery guard and the web server run, so `/log` can
be read and a fix uploaded. The first of them alone gives a normal start: it
may have been a dip in the supply. Safe mode always ends by itself, whatever
the cable does: the timer tries a normal start 10 minutes after boot, after it
was first online, or after somebody last opened `/log`, `/status` or `/update`,
and after 30 minutes in any case (an upload that has begun gets 10 more). The
timer's own page left open does not hold it back. A failed update is no reason
for safe mode: if a new
firmware crashes on trial, or the update over the gate link does, the
firmware from before starts normally.

If Ethernet or the web server does not start, the timer tries again after
10 seconds and then ever less often, at least every 10 minutes, but not during
a race. The log gives each reason once. Settings from the base station work all
the same. On PoE the LEDs show no network meanwhile (below).

## LEDs

One thing at a time owns the ring: the first in this list that holds. When it
ends, whatever holds then takes over. The list is `kScenes` in
`src/signals.h`.

| | The ring | Means |
|---|---|---|
| 1 | the lab's colours, or a walk round the ring | `/ledlab`, LED test |
| 2 | dark | power saving |
| 3 | everything fades out | turning off |
| 4 | a cyan light travels round a cyan glow | updating |
| 5 | four colours in turn, dark between them, each with a beep | pairing: compare them with the page |
| 6 | every other segment red, pulsing | the receiver failed: laps are **not** counted |
| 7 | steady red | get ready: a round is staged |
| 8 | the idle colour or 13's, low, breathing | a race runs |
| 9 | one segment amber, pulsing | low battery |
| 10 | an amber swell every 4 s | a cable, but no network |
| 11 | a white swell every 4 s | asked to pair: waits for a base station |
| 12 | every other segment violet, pulsing | pairing was tried and not finished |
| 13 | the owner's colour, steady | whose timer it is, while one of somebody else is near |
| 14 | green up to the battery's charge, breathing | charging |
| 15 | white up to the charge, its top breathing | charging waits: too cold or too hot |
| 16 | white up to the charge | not charging |
| 17 | green all round | full |
| 18 | three violet swells, 4 s apart | the base station went away, after a minute here or more |
| 19 | the idle colour | ready |

Three things show over 6 to 19 for a moment and then give the ring back: a
start (green, on the start itself), a race's end (a white swell) and each pass
(its channel's colour). Passes close together are shown one after the other.
For a minute after a pass, 13 to 19 stay at a low glow.

A timer that charges is calm: over the gauge (14 to 17) lies only what somebody
has to do something about, and 13. A base station that is unplugged, or in use with
another timer, is not that, so 18 comes below the gauge, and is short.
A cable that carries only power gives no 10: that takes a network that gives the
timer no address, or Ethernet that does not start.

The owners' colours are blue, lime, pink, sky blue, coral and purple
(`kOwnerRgb`), given out in that order. Nothing sets them yet: `leds::setWhose()` waits for timers that
hear each other. This board's LEDs have no power on battery, so they show on
PoE and USB alone.

The pairing row shows at full brightness and beeps even with the brightness at 0
and the beep off, since somebody has just asked for it.

## Code

| File | What |
|---|---|
| `src/main.cpp` | boot order, radio start-up check, the scan loop |
| `src/radio.cpp`, `src/dump.cpp`, `src/meter.cpp` | the 5.8 GHz receiver, from FPVGate C5MK |
| `src/scan_core.cpp` | the scan over the seats: retune, dump, filter, RSSI |
| `src/timing.cpp` | scan -> LapRF core -> LapRF over TCP, web GUI and LEDs |
| `src/power_plan.h`, `src/gps_nap.h` | what runs by what goes on now: the table of the savings on battery, and the GPS now and then |
| `src/rest.cpp`, `src/rest_logic.h` | rest on battery: when, the looks that wake it |
| `src/race.cpp`, `src/race_logic.h` | the timer's own race: rounds, their end and auto-start, kept in RAM for the session |
| `src/laprf_usb.cpp` | the LapRF endpoint (transport independent, despite the name) |
| `src/laprf_tcp.cpp`, `src/laprf_outbox.cpp` | LapRF over TCP and its output queue |
| `src/eth.cpp`, `src/eth_power.h`, `src/direct_dhcp.cpp`, `src/netname.cpp`, `src/mdns.cpp`, `src/mdns_socket.cpp` | Ethernet and its power on battery, status, log and update pages, network name |
| `src/webui.cpp`, `../web/index.html` | the web GUI, the same page the base station serves (`tools/page_short.py` takes its comments, indentation and long names out for them; `webui-dev/mock_server.py` serves it without a board, `webui-dev/test_callouts.mjs` tests its spoken callouts, when it sends channels, a stopped practice, the status panel and the sound button in headless Chrome, WebKit and Firefox) |
| `src/wall_time.cpp` | the time of day from the GPS, a time server or the page, for dates; also in the base station |
| `src/ntp.cpp`, `src/ntp_logic.cpp` | asks a time server when the cable has internet |
| `src/weblog.cpp`, `src/crashlog.cpp`, `src/spi_diag.cpp`, `src/boot_policy.cpp` | log, crash report, safe mode and update trial |
| `src/storage.cpp`, `src/restart.cpp` | the settings storage at boot, a restart a user asks for |
| `src/periph.cpp` | one task for the slow peripherals: GPS, charger |
| `src/power.cpp`, `src/power_logic.cpp` | charger and battery guard |
| `src/gps.cpp`, `src/gps_nmea.cpp`, `src/gps_ubx.cpp` | GPS and its time pulse, and the receiver's setup at start |
| `src/lora.cpp`, `src/sx1281.cpp`, `src/lora_packet.cpp` | the 2.4 GHz LoRa radio: receiving, a guarded transmit test |
| `src/gate_link.cpp` | the wireless gate link to a base station ([`../basestation/`](../basestation/README.md)) |
| `src/pairing.cpp`, `src/seal.cpp`, `src/keeper.cpp` | making a pair with a base station, the tags on its packets, and what a paired timer hears |
| `src/timer_end.cpp` | what a packet from a base station does: polls, a pair, an update, and what goes back |
| `src/pair_api.cpp`, `src/pair_esp.cpp`, `src/pair_record.cpp`, `src/rng.cpp` | `/api/pair`, the stored pair, random numbers |
| `src/web_handler.cpp`, `src/origin.h` | registers the web server's pages and refuses a POST from another site's page |
| `src/leds.cpp`, `src/signals.cpp`, `src/daylight.cpp`, `src/led_wire.h` | LEDs and buzzer, what they show, how bright by daylight, and the data line's timing |
| `src/hwapi.cpp`, `src/hw_json.cpp` | `/api/hw` |
| `src/ledlab.cpp` | `/ledlab`: light any LED at any level, with the estimated current and the temperature |
| `src/board_init.cpp` | safe pin states and the shared SPI bus |

Task priorities and how the scan shares the CPU are described in
[`src/c5lt.h`](src/c5lt.h). The PC tests are in [`test/`](test/README.md).

## Licence

The receiver code (`radio.cpp`, `dump.cpp`, `meter.cpp`) and the scan derived
from FPVGate C5MK are CC BY-NC-SA 4.0, copyright Louis Hitchcock; see the
[repository README](../README.md).
