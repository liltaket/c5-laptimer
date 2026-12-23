# Wireless gate base station

A base station that controls the timer and collects its passes over the
timer's 2.4 GHz LoRa radio, so the timer can stand at the gate without a
network cable. It serves a web page with a practice and a race view on its
own Wi-Fi, and the same page on a computer or tablet through USB.

**State:** the firmware runs on the hardware below and the link logic is
tested on a PC. The radio link has not yet carried passes over the air: the
first test had the timer's antenna inside a metal enclosure.

## Hardware

| Part | What |
|---|---|
| ESP32-S3 board, 4 MB flash | the base station (`station/`): Wi-Fi, web page, USB |
| BETAFPV 2.4 GHz Nano receiver (ESP8285, SX1280 with amplifier) | the LoRa modem (`modem/`), on the S3's GPIO4 (RX) and GPIO5 (TX), 420000 baud; on trial, also the receiver for [flying a simulator](#flying-a-simulator) |

The modem uses the same LoRa settings as the timer (`firmware/src/sx1281.cpp`):
SF10, 406.25 kHz, CR 4/5, 12 symbol preamble, explicit header, CRC on, at
2482 MHz, above the Wi-Fi channels most access points use and clear of
Bluetooth's advertising channel at 2480 MHz (`firmware/src/sx1281.h`). The
base station sends it the frequency and its power when it starts.

Both ends radiate at most 25 mW e.i.r.p., what Sweden allows a
fixed-frequency transmitter this narrow at 2.4 GHz (PTSFS 2025:1, 3 kap.
186 §; `firmware/src/lora_air.h`), allowing 2 dBi for the antenna: the modem's
SX1280 at -8 dBm, about +12 dBm out of the receiver's amplifier, and the
timer's at -10 dBm into its front end, also about +12 dBm out. For a bigger
antenna, set `air::kAntennaDbi` to its gain and both ends turn down to match.

The modem also reports its receiver's noise every half second while it only
listens; `/api/state` shows it as `link.from_timer.noise` (mean) and
`noise_peak` (highest reading). A computer's USB 3 port or Wi-Fi next to the
modem shows up there, and costs the timer's packets that much margin.

## How the link works

A slow, narrow modulation (`firmware/src/lora_air.h`) buys range, and the
link is built so that it still feels immediate:

- The base station polls without pause: the next poll goes 10 ms after an
  answer, or once the answer is overdue. The timer only answers, so the two
  never talk over each other.
- A pass waits at most for one poll and its answer, about a third of a
  second. Passes carry the timer's own times.
- With no race, no pass for 5 minutes and no command for a minute, the base
  station polls every 2 s instead (`link.idle` in `/api/state`): every poll
  and answer keeps the timer's transmitter on, which costs its battery. The
  first pass then waits up to 2 s, and the pace is fast again.
- A command (race start and stop, seat, charging and power saving
  settings) goes in the next poll, at once even when idle; a race start goes ahead of seat reads already
  waiting.
- With nothing happening the timer answers with a short packet; its status
  comes every fourth time or right after it changed. While it does not
  answer at all the base station polls once a second.
- Neither end counts its time on the air: Sweden sets no limit on it here.
- The timer keeps the last 256 passes until the base station confirms them,
  so a minute or more without the link loses none. What it had to drop is
  counted (`link.lost_passes` in `/api/state`).
- A base station that starts again reads the race session first, then gets
  the passes the timer still keeps once more. During a race it gets only the
  race's first, so new laps do not wait behind old ones; the rest follow once
  no race runs and no pass has come for a minute.

Each answer carries the timer's race state and, by priority, the seat
settings that were asked for, up to five passes not yet confirmed, its
status (clock, race start, seats on, the poll's signal level, the battery),
or nothing more. The next poll confirms the passes it got; lost answers are asked for
again, and a pass is never counted twice. Commands (race start and stop, seat
settings, charging, turning off) ride in
the polls with a sequence number and are carried out once; one the timer has
not confirmed within 5 s is given up and reported, as a late race start is
worse than none. One the timer refuses is reported with the reason, from
the status after it. After a seat change the base station reads the seats back;
the timer answers that only once its scan has applied the change. The status
also carries a checksum of all seats, so a change made at the timer itself
(on its own page, or by a LapRF client there) is read within a poll or two.

Measured through two walls with the timer on the ground and both ends
turned down further than now (timer -18 dBm, modem -10 dBm): at the earlier
SF7, 812.5 kHz 17 % of the answers were lost, at SF10, 406.25 kHz none,
12.7 dB above the lowest SNR it decodes. Lost answers are asked for again.

The formats are in [`firmware/src/gate_link.h`](../firmware/src/gate_link.h)
(shared by both ends), the base station's side and its JSON API in
[`common/base_link.h`](common/base_link.h), and the UART frames to the modem
in [`common/modem_frame.h`](common/modem_frame.h).

There is no authentication yet: anyone who sends polls with the network id
can start races and change the timer's seats.

## Using it

- **On a computer or tablet over USB:** the base station is also a USB
  network adapter (CDC-NCM, built into macOS, iPadOS, Linux and Windows 11),
  listed as "C5 Gate". A Mac with Apple silicon asks once whether to allow
  the accessory. Plug it in and open <http://192.168.7.1>. Its DHCP server gives
  the computer 192.168.7.2 and up with no router and no DNS server, so the
  computer keeps using its own internet connection. Tested on macOS: one
  page polling four times a second answers within 60 ms. Under heavy
  parallel load (five clients and the serial port at once) the USB
  controller's driver can still stop sending now and then; the base station
  then restarts by itself (a few seconds offline) and counts it under
  `usb_repairs` in `/api/station`. `start` there says why it last started
  and where it last crashed, if it has.
- **In LiveTime or another LapRF program:** the base station answers as a
  LapRF 8-Way on TCP port 5403, at 192.168.7.1 over USB or 192.168.4.1 on
  its Wi-Fi (one client at a time). Its passes are the timer's, with the
  timer's own times, every pass made since the program connected, also
  those the link brings late after an outage. A program that was away (its
  connection dropped, or the base station restarted) also gets the passes
  it missed, up to a minute old. Frequencies and trigger levels
  set there are sent to the timer until it has them, also when it was off or
  restarted meanwhile, and changes made elsewhere reach the
  program the next time it reads the seats. While the program runs a race,
  the timer stays awake and takes no update, and the page shows it and
  starts no round of its own. The live signal levels are not passed on yet.
- **On a computer, over the USB serial port:** run
  `python3 host/gate_bridge.py`, which serves the page at
  <http://localhost:8080> over the USB serial port (needs pyserial; `--port`
  if more than one USB serial port is present). No Wi-Fi is involved.
- **On a charger or power bank:** the base station opens its own Wi-Fi
  network, `C5-Gate-XXXX` (password `c5laptimer`, only there to stop
  accidental joins). Any phone or tablet then opens <http://192.168.4.1>.

Settings → Base station Wi-Fi chooses when the network is on: Auto (the
default: off while a computer that is awake has the USB port, on 3 s after
none has),
Always, or Off (USB only). The choice is kept in the base station.

The page is [`web/index.html`](../web/index.html), the same page the timer
serves on its own Ethernet address: there it also shows the timer's own
settings and hardware. Its Signal view shows each channel's 5.8 GHz level
against its trigger level, and the link button in the header rates the gate
link as strong, good, weak or no link.

The page keeps the pilots in the browser: their names, who is here today, the
channel each has in Practice (up to eight, the rest wait for one), and the
heats and channels of the race. It also keeps who flew each round, so results
follow the pilot when a heat changes later.

Practice and the race can use different channels. The page sends Practice's
when a pilot or their channel is changed and when Practice is opened after a
race, and the race's at Start, which waits until the timer has them. It sends
none during a round, and none because it was only opened. Another device has
its own pilots and heats, and a start or a change there sends that device's
channels: run the race from one device, and read the results there.

The seats (on, frequency, trigger level) and the race session (its format and
rounds, `firmware/src/race_logic.h`) are the timer's own and are set over the
link.
The base station reads the session in pages whenever the timer's status
says it changed. Lap times come from the timer's clock, not from when
packets arrive; `timer.utc` gives the time of day.

**Update the timer first, then the base station.** The timer keeps its new
firmware only once the base station has heard it run, and goes back to the
old one by itself otherwise. The base station can always be reached over
USB. The other way round only for a release whose timer needs a newer base
station (`min_station_protocol` in `latest.json`), and for a base station
from before the race session: it refuses the newer timer's status, so its
page loses the timer's battery, GPS and race state.

## The time of day

Exports have dates, so the base station and the timer need UTC. It comes from
the timer's GPS while that is locked, from a time server when the timer's cable
has internet, and otherwise from the computer or phone with the page
(`/api/time`, `../firmware/src/wall_time.h`). `timer.utc_from` says which. It is
not kept over a restart, and is null until a source has it. Laps and rounds
never use it.

The timer asks the time server its router names over DHCP, else
`time.cloudflare.com`, every half hour and never during a round
(`../firmware/src/ntp_logic.h`). The base station has no internet of its own and
gets the time over the link.

## Lap times in goggles

HDZero goggles with an ExpressLRS Backpack (1.3.0 or newer) can show a pilot's
last lap and its difference to their best, for five seconds after each pass.
The base station sends them with its own Wi-Fi radio. It works out the laps
itself, so no page has to be open.

Each pilot needs their goggles' UID: the six numbers on the goggles'
Connections page, or the binding phrase, from which the base station makes
the same six numbers. It keeps only the UID, and never shows it again.
Until a pilot has one, nothing is sent and this part of the radio is off.

- `/api/goggles` sets it (`common/goggles.h`): a UID or phrase for a pilot,
  who flies on which seat, the row the text is on, and the shortest and
  longest lap outside rounds. A seat without a named pilot gets nothing.
- The goggles' clock is set too, for the dates of their recordings. Backpack
  1.5.9 and older ignore this. It needs one with ExpressLRS/Backpack#231,
  which is not merged.
- The flight controller's own text covers ours, so pick a row it leaves
  empty (0 to 17).
- A Backpack acknowledges a packet, but so does a transmitter's Backpack
  with the same phrase. `radio.answered` is therefore no proof that the
  goggles showed anything.
- The packets go out while the modem sends a poll, when it cannot hear the
  timer anyway (`station/src/goggle_radio.h`).

Tried on the base station without goggles: with 20 packets a second offered
for half a minute, one went out in each poll, and the link lost none of 113
polls. It lost none either with packets at any time, but the timer was close
by, with 23 dB of margin. Not tried yet: goggles, and a weak link.

## Flying a simulator

**On trial.** What has run on the hardware is an earlier build of it, where each
change took a flash and a restart, without a handset. The sticks, their
delay, this build's USB device and Windows are untested.

The base station can follow the pilot's own ExpressLRS handset and be the
computer's game controller, so a simulator is flown with the same handset
and nothing plugged into it. It only listens: nothing is sent while it does,
and the handset is not bound or changed in any way. The handset must run
ExpressLRS 4 at LoRa 500 Hz ([`../docs/elrs-air-facts.md`](../docs/elrs-air-facts.md)
has what is sent on the air). The receiver board needs `c5-gate-modem 7` or
later.

Turn the mode on before arming, and with the quad off. The handset is found
by its sync packets: with no quad answering it takes 0.3 s on average and
0.65 s at most (simulated), with a quad connected up to 5.6 s, and an armed
handset sends none, so it is not found until it is disarmed.

**Meanwhile the timer is out of reach:** the board has one radio. The timer
goes on by itself, and once the simulator is off the base station fetches
the passes and rounds it missed.

`/api/sim` turns the mode on and off (`common/sim_mode.h`):

```sh
curl http://192.168.7.1/api/sim
curl -d 'on=1&pilot=p1&rate=lora500' http://192.168.7.1/api/sim
curl -d 'reset=1' http://192.168.7.1/api/sim     # the numbers start again
curl -d 'on=0' http://192.168.7.1/api/sim
curl -d 'controller=0' http://192.168.7.1/api/sim   # no controller any more
```

- `pilot` is one that `/api/goggles` has a UID for; the handset must have the
  same binding phrase. `rate` may be left out: `lora500` is the only one yet.
  While the mode is on, `on=1` changes the pilot at once.
- **The first `on=1` puts the controller into the USB device,** and that is
  stored. It takes one restart, as the computer must see another device: the
  answer says `"restarting":true`, and the mode is on after it. Until then a
  computer sees no controller. From then on it is always there, and the
  mode comes and goes without a restart: the page, the network and the serial
  port stay. `controller=0` takes it away again with another restart
  (`controller=1` puts it in without turning the mode on). With the
  controller the USB product id is 0x4005 instead of 0x0002, so Windows
  gives the serial port a new COM number.
- The mode itself is not stored: any restart or power cut ends it.
- It is refused, with the reason in `error`, while a race or round runs or is
  about to, during an update of either device, while a new firmware is on
  trial, and when the receiver board's firmware is too old. If one of
  these begins just before the restart, `refused` in the next `GET` says so.
- While it is on, `/api/state`, `/api/cmd` and starting an update answer 503
  with `"sim":true`, goggles get nothing, and a LapRF client sees what it sees
  when the timer is out of reach. `GET /api/station` has `sim`.
  `flash_modem.py` ends the mode by itself.

The controller has eight axes, channels 1 to 8 (the sticks first), and eight
buttons, channels 5 to 12 (the arm switch first). It never keeps old sticks:
when no packet has come for 100 ms, and at once when the mode is turned off,
it goes to rest, with the sticks in the middle, the throttle (channel 3) at
its bottom and every switch off. `resting` is then true.

`GET /api/sim` gives `on`, `controller` (it is in the USB device), `restarting`,
`refused` and the receiver board's firmware (`receiver`, with `can_follow`), and
while the mode is on:

| Field | What |
|---|---|
| `state`, `text` | `no_receiver`, `no_radio`, `starting`; `nothing`: no handset heard; `unmatched`: one is heard but nothing passes, so another binding phrase or version (or it is armed and sends no sync packets); `following`; `lost`; `other_rate`: it announced the rate in `handset.other_rate` and went there; `following` again by itself once it is back at ours |
| `usb`, `resting`, `channels` | whether a computer has the controller, whether it rests, and the 12 channels (172 to 1811) |
| `first_us` | from the request (after a restart: from the start) until the computer fetched the first sticks |
| `uart` | the speed to the receiver board and the frames that came in broken. It is 2,000,000 baud while the board follows, and 420,000 as the modem's when the board does not answer at that or frames break |
| `handset` | how it sends its switches, how often a slot is silent, its crystal against ours in ppm |
| `by_rate` | what depends on the packet rate: slot length and air time, packets `expected`, `received` and `lost` (without silent slots and the sync channel, one hop in 80, where a missing packet does not say what it was), `gaps` of more than two slots, the longest gap, `times_lost` |
| `delay_us` | each packet's way, which does not depend on the rate: `held` (end of the packet to the start of its frame on the UART), `wire` (worked out from the frame's length), `to_usb` (last byte here to report given), `to_computer` (given to fetched by the computer, which asks once a millisecond), and `total`; mean, 99th percentile and largest |

A packet's time on the air (`air_us`) and the simulator's own delay come on
top of `total`.

`host/sim_soak.py` checks the network, the serial port and the controller at
once while it turns the mode on and off, and gives the times of each change.

## Updating the timer over the link

The base station can update the timer's firmware over the gate link, so a
timer at the gate needs no cable for it either. On the base station's page
it is under **Settings → Timer firmware** (<http://192.168.7.1/update>, or
`192.168.4.1/update` on its Wi-Fi, leads there). When the computer or tablet
showing the page has internet, it looks up the newest published firmware
on GitHub, says when the timer runs an older one (in the status panel too),
and **Download and update** does the rest. Without internet, pick
`update.c5u` from the timer's build
(`firmware/.pio/build/c5laptimer/update.c5u`) under **Use a file instead**,
then **Update the timer**. The page shows each step as it is done, the
progress, the speed and the time left:

1. **Check the timer:** the link is up, no race is staged or running (its
   own or a LapRF client's), no passes wait, the battery reads 3.7 V or more
   and is not low (or the timer is on outside power), and the base station's modem
   is `c5-gate-modem 6` or later. The base station picks the part of the
   package that fits: the changes only, if the timer runs one of the last
   builds, else the whole firmware.
2. **Start update mode:** the timer checks the package's signature and
   restarts into a mode that runs only its radio and its battery guard.
3. **Prepare:** it erases its spare firmware slot and, for changes only,
   checks that it runs exactly the build they were made from.
4. **Switch to the fast link:** both radios go to SF6 at 1625 kHz (then SF7
   at 812.5 kHz if that fails), the same power and frequency as the link.
   Neither end loses the link: each goes back to the link's setting after
   3 s without hearing the other.
5. **Send:** the firmware in pieces of 240 bytes, in bursts the timer
   acknowledges; lost pieces are sent again. If the fast link drops, the
   base station goes back, switches again and goes on where it was. If the
   link stays away the update fails, but the timer waits in update mode for a
   minute, unless a race starts: started again by then, it goes on with the pieces it still lacks.
6. **Check:** the timer checks the new firmware's hash against the signed
   one and that it is a valid image for its chip.
7. **Start the new firmware,** which runs on trial.
8. **Keep it:** once it runs and answers over the link, the base station
   tells it to keep it. If it does not get that far, the timer goes back to
   the old firmware by itself after 3 minutes (`firmware/src/boot_policy.h`).

A base station that restarts during an update tells the timer to leave update
mode; the update then starts over.

On the air, with the base station next to the timer, the changes from
one build to the next (13 KB) took 27 s in all, most of it the restarts and
the 15 s the new firmware runs before it is kept, and the whole firmware
(773 KB) 133 s, at 26 ms a piece (17 ms on the air, the rest the UART to
the modem), with 12 % of the pieces sent again. The log's last line for
the send says what the timer counted: the pieces it heard, the packets
its radio got with a bad CRC, and the pieces lost otherwise. Keep the base station within a few metres of the timer: SF6 at
1625 kHz needs about 19 dB more signal than the link's SF10 (-103 against
-122 dBm), and it is only tried at about a metre so far.

Publishing a version, on the machine that has the signing key, from a
clean checkout whose commit is pushed:

```sh
cd firmware
python3 tools/ota_publish.py --notes "what changed" --push
python3 tools/ota_publish.py --check   # reads it back as the page does
```

It builds the firmware itself, so an older build on the disk is never
published as the new version, and signs a package with deltas from the versions published before (and
from this machine's last builds), so a timer on any published version gets
only the changes. An alpha.9 base station keeps less than that can take:
then `latest.json`'s `package` is the whole image alone, and the page takes the
one with deltas (`delta_package`) on a station with the room. It replaces the
branch `firmware-updates`: `latest.json`
and the last four packages under `packages/`, named by build, which the
page reads from raw.githubusercontent.com (GitHub's release downloads
cannot be fetched by a page, and raw files may be up to five minutes old).
Without `--push` it only shows what it would publish. When the changes from
every version do not fit, the newest go first; `--delta-first <build>` puts
another version first, and publishes nothing if its changes do not fit.

The firmware build signs the package with a private key kept outside the
repository (`~/.config/c5-laptimer/ota-signing-key`, or `C5LT_OTA_KEY`);
the timer only takes packages signed with it
([`firmware/tools/ota_package.py`](../firmware/tools/ota_package.py)).
Without the key the build makes no package and says so. The package keeps
deltas from the last 8 builds made on that machine.

**Back the key up** (it is one line of text: keep a copy in a password
manager or offline). There is no way around it: a lost key means no more
updates over the link until each timer has been flashed over Ethernet or
USB with firmware carrying a new key (`ota_package.py keygen --force`).
Anyone who has it can sign firmware the timers take, so keep it private.

### Updating the base station itself

The board's RGB LED (Waveshare ESP32-S3-Zero, GPIO21) blinks cyan while it,
or the timer, is being updated.

The log of the timer's last update is kept in the station's flash: after a
restart, or a power cut mid-update, the page still shows it.

The base station takes its own firmware the same way, over the connection
the page uses (USB or its Wi-Fi), not over the gate link: Settings →
Firmware → **Base station**. Each station build writes a signed
`station/.pio/build/s3/station.c5u` (whole image, same key), and
`ota_publish.py --station --station-notes "…"` publishes it beside the
timer's. The station writes it to its other app slot and restarts into it.
It keeps the new firmware once it has run 30 s and set up the modem's radio.
One that does not get that far is
undone by the bootloader at its next restart. It refuses an upload while a
race runs, also one that starts during the upload. The modem is not updated this way.

Writing it takes about 20 s (18.5 s measured), about as long as the timer
needs once it has every piece. So the base station takes its own firmware
from the timer's **Check** step on (not before: each flash erase holds its
radio up for tens of ms), and restarts into it only once the timer's new
firmware is kept. If that fails, or a race has started by then, it drops its
own and stays as it is (`common/self_turn.h`). A power cut while it waits
changes nothing either: it starts its old firmware. In `GET /api/station`,
under `firmware`, `beside` says it can do this, `waits` that a written image
waits for the timer, and `refused` why the last one was dropped.

## Offline voice pack and pilot clips (shared `spiffs` partition)

The S3's `default.csv` `spiffs` data partition (`0x290000`, size `0x160000` =
1,408 KiB) is shared directly as raw flash without a filesystem driver:

| Offset (in `spiffs`) | Size | Owner / slot |
|---|---|---|
| `0x000000..0x100000` | 1 MiB (1020 KiB payload) | `ota_store`: timer update package (`C5PK` header + payload) |
| `0x100000..0x13C000` | 240 KiB (245,760 B) | `/voice/pack.mp3` (`GET` / `PUT`) |
| `0x13C000..0x13F000` | 12 KiB (12,288 B) | `/voice/pack.json` (`GET` / `PUT`) |
| `0x13F000..0x140000` | 4 KiB | `voice_store` header (`C5VP` v1: slot sizes, FNV-1a hashes, MIME types) |
| `0x140000..0x160000` | 8 × 16 KiB (16,384 B each) | `/api/voice/pilot/<0..7>` (`GET` / `PUT` / `DELETE`) |

0.1.0-alpha.9 split the partition at `0x0E0000`. A station that updates
itself from it keeps the recorded pilot clips (they have not moved) and loses
the voice pack and any stored timer package; the page puts the pack back.
`GET /api/station` says how large a package it keeps (`package_room`).

The page speaks with the browser's own voice. The pack is the backup for a
browser that cannot speak: the page puts the English one on a station that does
not have it (downloaded from GitHub, not during a race or a timer update). A pack can
also be uploaded and verified by hand while the station is running:

```sh
python3 host/upload_voice.py --host http://192.168.7.1 --voice en
```

(Or over the station's Wi-Fi at `--host http://192.168.4.1`.) The script
uploads `firmware/webui-dev/voice-pack/voice_<voice>.{mp3,json}` via HTTP
`PUT`, reads both back with `GET` to check exact length and bytes, and
confirms `304 Not Modified` against the returned `ETag`.

## Building and flashing

```sh
bash test/run.sh                    # PC tests: link logic and updates against the timer's code, UART frames, Wi-Fi policy, lap times in goggles, the simulator receiver
cd station && pio run               # ESP32-S3; PlatformIO as in ../firmware/requirements-build.txt
cd modem && pio run                 # ESP8285: the modem, which can also follow a handset
```

The S3 is flashed over its USB port as usual (`pio run -t upload`). After an
update from the page it may run from its second app slot: an esptool flash
by hand must then also write `boot_app0.bin` at `0xe000`, or the image at
`0x10000` is written but the old one keeps running. The modem is flashed
through the base station:

```sh
python3 host/flash_modem.py --port /dev/cu.usbmodemXXXX modem/.pio/build/nano_rx/firmware.bin
```

This switches the base station to passthrough, sends the modem ExpressLRS's
bootloader command (the modem firmware obeys it too), writes the image with
esptool and restarts the base station. The first time, while the receiver
still runs ExpressLRS, the command must reach it in its first two minutes
after power-up (before ExpressLRS starts its Wi-Fi): power the base station
up and run the script at once.

The base station gives the modem its frequency and power, so flash the two
together: a modem older than `c5-gate-modem 2` ignores them and stays on
the old 2440 MHz. `GET /api/station` shows under `radio` whether the modem
confirmed its settings. They are sent again when the modem fails to send
five packets in a row, and every minute while no timer is heard.

### Putting ExpressLRS back

Before the first flash, save the receiver's whole flash (2 MB) with esptool
`read_flash` through the same passthrough, twice, and compare the two. The
dump holds the receiver's binding, so keep it private. To go back, give the
dump to `flash_modem.py` instead of the modem image: the receiver comes back
bound as it was.
