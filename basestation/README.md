# Wireless gate base station

A base station that controls the timer and collects its passes over the
timer's 2.4 GHz LoRa radio, so the timer can stand at the gate without a
network cable. It serves a web page with a practice and a race view to the
computer or tablet it is plugged into.

**State:** in daily use on the hardware below. The radio link carries passes
over the air, and those flown while the timer was out of reach for some twelve
minutes all came once it was back. How far the link reaches is not measured.

## Hardware

| Part | What |
|---|---|
| ESP32-S3 board, 4 MB flash | the base station (`station/`): web page over USB, lap times to goggles |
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
`link.timer_bad` counts what the timer's own radio could not read since the
base station first heard it after its start, packets with a bad CRC and with
a bad header: noise or another
transmitter at the timer's end shows there.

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
  answer at all the base station polls once a second, and a paired one also
  looks for it at 2482.0 MHz.
- Neither end counts its time on the air: Sweden sets no limit on it here.
- The timer keeps the last 256 passes until the base station confirms them,
  so a minute or more without the link loses none. What it had to drop is
  counted (`link.lost_passes` in `/api/state`).
- A base station that starts again reads the race session first, then gets
  the passes the timer still keeps once more: the newest first, and new laps
  before the older ones, which follow five at a time. Older timer firmware
  sends the oldest first, during a race only the race's; the rest then follow
  once no race runs and no pass has come for a minute.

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

## Pairing

A timer fresh from the bench answers every base station, and anyone near can
start its races. Paired, it hears one base station only, and that one only
the timers it is paired with. The first base station a timer is paired with
owns it. Any other uses it as a guest, until its owner takes it back or somebody
else takes it over.

- **The first pairing.** Plug the timer's cable in, for its lights.
  `POST /api/pair do=find` lists the timers near, for 30 s. `do=blink&id=`
  picks four colours (red, yellow, blue, white), shown in `GET /api/pair` and
  on that timer's ring. If they are the same, `do=add` within 20 s makes the
  two a pair, but not before the ring has shown all four once, 5 s. Somebody
  in between would show as other colours, all but 1 time in 256. A try that
  nobody could compare holds the next one off for 90 s.
- **A friend uses it.** `GET /api/timers` lists the timers of others near, and
  `do=guest&id=` uses one at once, without colours. It goes to whoever asked
  last: also while its owner's base station is there, and from one friend to
  the next. Only a round, an update, or an owner who keeps it to themselves
  stands in the way. A guest runs rounds and sets free seats. The name,
  updates, power, detection and clearing laps stay the owner's.
- **Taking it back.** `do=take` on the owner's base station takes it back, or
  waits for the friend's round to end. `do=stop` ends that round. Meanwhile
  `guest` says who has it. A timer with a guest listens for its owner 0.8 s in
  every ten, so it takes about 10 s, up to a few minutes on a poor link. It also
  goes back when it starts again, or ten minutes after the last word from its
  guest. Nothing of a guest is stored at either end.
- **Whose laps.** The owner's seats stay on, and their passes are kept: the
  owner gets the newest 256 that the timer holds once it is back. A guest gets
  the laps and rounds flown since they took it.
- **Only my own timers.** `do=only&on=1` keeps a base station to its own timers,
  and these to it: they are told so when they answer, and one that has a guest
  is taken back after the round.
- **Over USB only.** So is everything else here: the base station has no
  network of its own and joins none, so only the computer it is plugged into
  reaches it.
- **The timer's cable is its whole network.** Whoever can open the timer's own page
  can remove its owner (`POST /api/pair do=remove` on the timer). On a shared
  network that is everybody on it.
- **Several timers.** A base station holds eight, its own and friends', and
  follows the one chosen with `do=use&id=`. `do=name&id=&name=` says what it
  calls one. `take` and `forget` also take an `id`: the first goes on with
  that timer, the second goes back to the one before. A new timer becomes the
  one in use only if there is none, or that one had no link when the pairing
  began.
- **The key.** Both ends make it together (`../firmware/src/pairing.h`:
  X25519), and it is in no log and no answer. Every packet has a tag made with
  it (`../firmware/src/seal.h`), so nobody else can send a command, change one
  or repeat an old one. The packets are not secret: laps and settings can be
  read by whoever listens. Pieces of an update have no tag, as the image
  itself is signed.
- **Channels.** A pair moves to the quietest of 2481.4, 2482.6 and
  2483.2 MHz, chosen once. Unpaired timers, pairing and updates use
  2482.0 MHz.
- **Sharing a channel.** Base stations in range of each other take turns, in
  an order each works out from what it hears (`common/turns.h`). Up to four
  sets and eight timers on a channel work well, just slower. Base stations
  that cannot hear each other, but share a channel, lose more. A base station
  with firmware from before pairing takes no turns. While timers
  answer another one's search a base station keeps quiet, except in a round,
  during an update and for a command.
- **Commands** wait up to 15 s for the timer, a race start 5 s. The page shows
  what is on its way, and what was not confirmed (`cmd` in `/api/state`).
- **The owner's name.** `do=owner&name=` gives the timer a name of up to 24
  bytes, "" for none. It is sent openly: whoever searches sees whose timer it is.
- `do=forget` ends the pair at both ends. `alone=1` ends it here only, for a
  timer that is gone.
- **A base station that is gone.** Its owner is removed on the timer's own page.
- **Add without an answer.** The base station keeps the key as `pending`,
  since the timer may have stored it, and nobody else has it. No timer is
  paired meanwhile. `do=add` tries again, and `do=cancel&alone=1` gives it
  up. The same if the base station could not store the pair at the end.
- **Pairing one again.** A new pair would take the place of the old key, so one
  that is held is refused: forget it here first, with
  `do=forget&id=&alone=1`. That goes for a timer whose storage was erased too.
  The search may well list it as free, but anybody near could have said so.
- **Older firmware.** A timer from before pairing, or one that went back to
  such firmware, does not hear a paired base station and answers no search.
  `do=find` asks for one at the end, for up to eight seconds, and says
  `"older":true` if there may be one near. It can miss one, or take another
  base station's timer for one. To update it, set the timer in use aside with
  `do=aside`: the pair is kept, and the link works as before pairing. The timer
  in use is back by itself once the update is done, after five minutes
  without one, or when the base station starts. `do=use&id=` brings it back at
  once. The older timer can then be paired as well, also while the other one
  waits: that one is in use again after it. The other way is to update
  it over its cable. A paired timer is silent to an older base station until
  that one is updated.
- No pairing during a round, during an update (or for two minutes after a
  timer fell silent in one) or while either end's new
  image is on trial.
- A search beside a base station that polls its timer without pause, as for five
  minutes after a pass, costs that one some polls: the timer answers the search
  instead. Laps come up to a few seconds later meanwhile.

Tested on a PC with the code of both ends, not on the hardware yet.

## Using it

- **On a computer or tablet over USB:** the base station is also a USB
  network adapter (CDC-NCM, built into macOS, iPadOS, Linux and Windows 11),
  listed as "Lap timer - laptimer.local", so that the address can be found
  there ("C5 Gate" with the simulator's controller, as games may know that by
  the name). A Mac with Apple silicon asks once whether to allow
  the accessory. Plug it in and open <http://laptimer.local>
  or <http://192.168.7.1>. Its DHCP server gives
  the computer 192.168.7.2 and up with no router and no DNS server, so the
  computer keeps using its own internet connection. An iPhone with iOS 26 asks
  the adapter for more than the core's TinyUSB answers, and often gets no address
  then; the base station answers it itself (`common/ncm_requests.h`), which has
  not been tried on an iPhone. Tested on macOS: one
  page polling four times a second answers within 60 ms. Under heavy
  parallel load (five clients and the serial port at once) the USB
  controller's driver can still stop sending now and then; the base station
  then restarts by itself (a few seconds offline) and counts it under
  `usb_repairs` in `/api/station`. So it does when the network has been
  silent for 3 s while the computer keeps sending; `registers` there are the
  controller's just before the last such restart. `start` says why it last started
  and where it last crashed, if it has; its `fault` is what both cores were
  doing at the last crash or watchdog restart, kept without power too. Its `unused_called` is empty, or names
  what was called of the library parts the image leaves out
  (`station/src/unused_parts.cpp`): worth a bug report. Its `heap_free` is the
  memory free now, `heap_low` the least there has been since the start, and
  `heap_low_at_s` when after the start it got that low. `GET /api/station?stacks=1`
  also has `heap_largest`, the largest piece of memory free now, and
  `stacks`: how many bytes of each task's stack have never been used.
  Not to be asked for all the time: everything else waits while they are read.
- **With more than one base station in a computer:** all have the same address,
  so the computer reaches only one of them. Give the others a number of their
  own, one at a time, with only that one plugged in:
  `curl -d number=2 http://192.168.7.1/api/address`. It restarts and is then
  <http://laptimer-2.local> and 192.168.72.1, listed as "Lap timer -
  laptimer-2.local"; LiveTime finds it there too. The numbers go to 9
  (192.168.79.1), and number 1 is as without one. `GET /api/address` has the
  `number` it runs with, its `address` and `name`, and the same for every
  number in `choices`. Refused, with the reason in `error`, while the simulator
  is on or for what it is refused for (below); if one of these begins just
  before the restart, `refused` in the next `GET` says so. What a browser has
  saved for the page stays at the old address. Tested on a PC, not on a base
  station yet.
- **In LiveTime or another LapRF program:** the base station answers as a
  LapRF 8-Way on TCP port 5403, at 192.168.7.1 (one client at a time). Its
  passes are the timer's, with the timer's own times, every pass made since
  the program connected, also
  those the link brings late after an outage. A program that was away (its
  connection dropped, or the base station or the timer restarted) also gets
  the passes it missed, up to a minute old. Those it should have had and
  cannot get are counted: `laprf.lost` in `/api/station`. Frequencies and trigger levels
  set there are sent to the timer until it has them, also when it was off or
  restarted meanwhile, and changes made elsewhere reach the
  program the next time it reads the seats. While the program runs a race,
  the timer stays awake and takes no update, and the page shows it and
  starts no round of its own. The live signal levels are not passed on yet.
- **On a computer where <http://192.168.7.1> does not answer,** over the USB
  serial port: run `python3 host/gate_bridge.py`, which serves the page at
  <http://localhost:8080> (needs pyserial; `--port`
  if more than one USB serial port is present). It takes a POST from its own
  page only. To the base station all of it comes over
  USB: with `--listen 0.0.0.0:8080` everybody on the computer's network can
  pair and forget timers.

On a charger or power bank it keeps the link to the timer and sends lap times
to goggles, but nobody can open its page.

The page is [`web/index.html`](../web/index.html) with its parts, the same page the timer
serves on its own Ethernet address: there it also shows the timer's own
settings and hardware. Its Signal view shows each channel's 5.8 GHz level
against its trigger level, and the link button in the header rates the gate
link as strong, good, weak or no link. The picture of the timer where one is
paired is in [`web/timer/`](../web/timer/), which only the base station serves:
the page loads it when there are timers to show, and draws a plain one without
it (`firmware/tools/page_files.py`).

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

## Saved laps

The timer saves each pass on its own flash (`../firmware/src/lap_store.h`):
some 6,000 to 8,000, over restarts and power losses. The base station copies
the newest of them, at least 1,250, so they are there when the timer is not
(`common/lap_copy.h`).

- It reads them newest first, up to four with each poll of the idle pace. Never
  in a round, nor within five minutes of a pass, and no poll comes sooner
  for it. 600 laps take about six minutes with one set on the channel.
- `GET /api/laps` says how many are here, and whether that is `all` the timer
  has. `?before=0` gives the newest 40, `?before=<at>` those before that one.
  `{"gap":true}` between two says that laps are missing there.
- `timer_id` says whose they are. The base station keeps that with them, so a
  timer's laps are here also when it does not answer. Laps from before it did
  that belong to nobody (`"area":0`, none told) until their timer answers.
- There is room for the laps of twelve timers, or starts anew of one. After
  that, those that have gone longest without a new lap make room, but never
  a paired timer's. The log says so, or that there was no room.
- Each pass says the channel its seat was on (`mhz`, 0 if not known).
- The laps of one start of the timer (`boot`) are dated by the last `utc` of that
  `boot`, and `from` says whose time it is. A timer with neither GPS nor a time
  server gets it from the page (`"page"`), over the link too. Without any there
  is no date.
- `POST /api/laps` with `clear=<newest>&area=<area>&timer=<timer_id>`, as `GET`
  told them, forgets every lap up to that one, on the timer first and then
  here. `clearing` stays true until they are overwritten in both. With another
  timer in use by then nothing is forgotten.
- A saved lap never comes as a new one: not in `/api/state`, not to LiveTime
  and not to the voice.
- The laps saved on a friend's timer are its owner's: they are neither given nor
  cleared.

## Power modes

The timer writes down how it spends its time: awake, resting, on outside power
or off (`../firmware/src/mode_record.h`), each change at once and the battery
every ten minutes. It holds about 20 days, in 56 kB of flash of its own. The
base station copies the newest of it, two to five days (`common/lap_copy.h`),
at the pace and in the moments of the saved laps and after them.

- `GET /api/modes?before=0` gives the newest 40 items, `?before=<at>` those
  before that one. `../firmware/src/mode_json.h` has the fields. The timer
  answers the same on its own page, from all it has.
- `why` says what changed it: a video signal and on which seat, a race, a
  command, the cable, power, or the time without any.
- `saving`, with each battery reading, says what was turned down to save the
  battery: `"gps"` and `"cable"` (`../firmware/src/power_plan.h`).
- `for_ms` is how long it was so. The clock stops while the timer is off, so
  the length of that comes from the dates before and after, and is null
  without both.
- A start that ended without a word, by a restart, a crash or a power loss, is
  followed by `"unknown"`. It is never counted as rest or awake. After a power
  loss it begins at the last thing written down, up to ten minutes before.
- More than 60 changes in an hour, as with a loose plug, are not written down:
  that is `"unknown"` too.
- The last item has `seen_ms`: how long it is known to have gone on. The base
  station asks for newer ones once a minute, and when the timer's status shows
  a change.
- The log of a friend's timer is its owner's.

The copy lies in the last 16 KiB of the S3's `coredump` partition
(`0x3FC000..0x400000`). A crash record that is so long that it needs them
is left alone, and there is no copy until a shorter one takes its place.

## Several timers

A base station follows up to four of its own timers at once (`common/crew.h`).

- The one in use works as if it were alone. The others are asked in turn with it.
- A timer needs nothing new for this, but for the faster speed below.
- All must be on the same radio channel, and a new one gets that of the others.
  One from before is maybe on another, told with `"why":"channel"`. The one in
  use is moved to where more of the others are, by itself: after 20 s of a good
  link with nothing going on, and five minutes after the last pass. It does not
  leave one that answers for a channel where none has answered for half an
  hour. With three or more, use each one that is alone for a moment.
  One that has been silent for long is looked for on every channel of a pair,
  and its channel is stored where it answers. An older timer cannot be
  moved: update it, or forget it and add it again. Nor is a friend's, whose
  owner's base station has the last word: use it anew, then it gets the channel
  of the others.
- More can be held than there is room for. One that is off gives its place to
  the next, and is asked again when it is its turn.
- One that is off is asked seldom, so that it takes little time from the others:
  the one in use every 2 s, the others every 15 s or so. While another timer
  answers on the channel the one in use is asked every 5 s, and is back in 5 to
  10 s most often. It has taken 50 s (simulated).
- When all of them have a good signal, two or more go to a faster speed (SF8)
  together during a round or practice. A pass is then here in a third of the
  time. All go back to the usual speed when one loses its signal, when another
  set is heard, or when nobody flies. This part needs new firmware on the
  timers: with an older one among them all stay at the usual speed.
  For now no timer offers it (`gateState()` in `firmware/src/lora.cpp`), as the
  radio of one heard nothing more after it.
- `/api/timers` lists them, with how much of each one's passes is here, its
  battery, its signal and how old that is.
- Taking another one of them in use loses none of the links: both go on where
  they are.
- `/api/state?timer=<id>` and `/api/cmd?timer=<id>` are for that one. The other
  calls are for the one in use: with the `timer=<id>` of another one they are
  refused (`"other_timer":true`). Clearing the saved laps and starting an
  update need it.
- While a round runs on any of them the radio is not taken away: no pairing, no
  update, no simulator.
  `timer_id` in `/api/state`, `/api/laps` and `/api/splits` tells whose the
  answer is: two timers can have the same `boot`.
- Each timer beside the one in use takes about 9 kB of memory. One more is not
  followed when less than 40,000 bytes would be left, and is told with
  `"why":"memory"`. The laps of the others go on.

## Splits and speeds

Beta. A course is the lap timer and one to four other timers, in the order they
are flown past (`common/splits.h`). From each to the next is a stretch with a
time of its own, and the last one goes back to the lap timer. With its length in
metres a stretch also gives the average speed: a speed trap is two timers and a
length.

- `/api/course` sets it, and `/api/splits` gives the laps and their stretches
  (`common/course_board.h`).
- The lap timer alone makes laps. Exactly one pass at another timer inside a lap
  counts. None or several, and the answer says which, never a guess.
- Pilots are told apart by channel, so the timers' seats need not be the same.
- A pass that comes late corrects the laps it belongs to, and the page is told.
- A speed is told with how far off it may be. That is a distance, whatever the
  speed: 2.5 m for two timers in Auto, 4 m in Manual with a drop of 10 dB or more
  and a peak at most 10 dB over the threshold. Otherwise nobody knows, and the
  speed is not good enough to be told. It must be at most 10 % of the length, and
  5 % for a best speed: 50 m in Auto. These numbers are simulated.
- Its passes and laps take 11.6 kB of memory, only while there is a course. If
  that much is not free, the course is refused and all else goes on.
- The timers of a course must be among those the base station follows
  (Several timers, above). A stretch to one that is not stays `waiting`.
- A pass keeps the channel it was told with, also when the timer was away and
  is read again. After a start of the base station it is not so: only the timer
  in use has its saved laps copied, with their channels. What the others saw
  before that start comes without one, and those stretches stay `unknown`.

## Lap times in goggles

HDZero goggles with an ExpressLRS Backpack (1.3.0 or newer) can show a pilot's
laps for five seconds after each one. Each pilot chooses up to three of: lap
number, last lap, gap to the best, best lap, best three in a row. At first it
is the last lap and the gap, `12.34 +0.35`.
The base station sends them with its own Wi-Fi radio, which has no network. It
works out the laps itself, so no page has to be open.

Each pilot needs their goggles' UID: the six numbers on the goggles'
Connections page, or the binding phrase, from which the base station makes
the same six numbers. It keeps only the UID, and never shows it again.
Until a pilot has one, nothing is sent and this part of the radio is off.

- `/api/goggles` sets it (`common/goggles.h`): a UID or phrase for a pilot,
  who flies on which seat, the row the text is on, and the shortest and
  longest lap outside rounds, and what a pilot sees. A seat without a named
  pilot gets nothing. The answer has the line last sent to each pilot, or an
  example.
- A lap the timer doubts has a number but is no best. The base station cannot
  know of laps taken away, put back or given to another pilot: the page tells
  it how the pilot stands then (`so_far`).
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
by, with 23 dB of margin. Not tried yet: a weak link, and more than 14
characters in real goggles.

### Which channel a pilot is on

A pilot's ExpressLRS radio with VTX Admin on tells their goggles which channel
it has set, when the drone connects. The base station hears that with the same
Wi-Fi radio (`common/radio_ear.h`) and only counts it: nobody is moved, and the
page shows nothing of it. It is there to learn how much of it is heard, and how
long the drone takes to follow.

- It listens while a pilot has goggles, but not while the simulator is on. It
  sends nothing and never asks: a question could change somebody's channel.
- `/api/ear` has the count (`common/ear_news.h`) and the last eight channels:
  the frequency, how often it was heard, how strong and when, by the base
  station's clock and by the timer's. Beside that stands when the timer began
  to hear somebody on the new channel, and when it last did on the old one.
- Neither the answer nor the log says whose radio it was. Of radios that no
  pilot here has there is one number for all, and never their channel.
- POST `on=0` to `/api/ear` turns it off, `on=1` on again. That is kept over a
  restart.

Tried with made-up radios on a loose board (`test/made_up_radios/`): all of 150
channels were heard, 90 % of the packets the first time they were sent, and the
link lost no poll of 1,649. All of it lay close together. Not tried: a real
radio, and goggles that answer while it listens. Until then `radio.answered` in
`/api/goggles` is not known to be right while it listens.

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
goes on by itself, and once the simulator is off the base station is back on
the pair's channel and fetches the passes and rounds it missed.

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
- **A Mac holds the whole dongle back when it first meets the controller**
  while it is locked, or until the question about the accessory is answered:
  then the network and the page are gone too. Keep it unlocked and press
  Allow. If the page does not come back within some seconds, plug the dongle
  in again.
- **It stays on until it is turned off or the power is cut.** After a restart
  that nobody asked for, a crash or one that repairs the USB, the base
  station goes back to the same pilot by itself, and `came_back` counts it.
  After more than three with less than a minute between them it gives up:
  it is back at the timer, and `refused` says so. A dongle plugged in
  again is a lap timer.
- Nothing is sent to goggles meanwhile: they are on the sticks' band. That
  comes back when the mode ends. Unplugging it is always a way out.
- The receiver board has no binding mode and no Wi-Fi to fall into. If it
  restarts, it gets its order again by itself.
- What it needs of memory, 9 kB, is taken at the start, while the controller
  is in the USB device, so a round never lacks it. If it was not to be had,
  `refused` says so, and asking for the mode again starts the base station again.
- It is refused, with the reason in `error`, while a race or round runs or is
  about to on a timer that answers, while a timer is being paired, forgotten
  or taken back, during an update of either device, while a new firmware is
  on trial, and when the receiver board's firmware is too old. If one of
  these begins just before the restart or at it, `refused` in the next `GET`
  says so.
- While it is on, `/api/state`, `/api/cmd`, changing a pair, starting an
  update and clearing the saved laps answer 503 with `"sim":true`, goggles get nothing, and a LapRF client sees what it sees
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
| `came_back` | restarts nobody asked for that it came back from since it was turned on; why the last one was is `start` in `/api/station` |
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
it is under **Settings → Timer firmware** (<http://192.168.7.1/update> leads
there). When the computer or tablet showing the page has internet, it looks up the newest published firmware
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
one with deltas (`delta_package`) and sends the station the part its timer
needs. A page from before alpha.18 sends all of it, and takes `package` when
that is more than the station keeps. It replaces the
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
the page uses, not over the gate link: Settings →
Firmware → **Base station**. Each station build writes a signed
`station/.pio/build/s3/station.c5u` (whole image, same key), and
`ota_publish.py --station --station-notes "…"` publishes it beside the
timer's. The station writes it to its other app slot and restarts into it.
It keeps the new firmware once it has run 30 s and set up the modem's radio.
One that does not get that far is undone by the bootloader at its next
restart, except the first one the base station makes to repair its USB: after
that the new firmware gets its 30 s once more. It refuses an upload while a
race runs, also one that starts during the upload. The modem is not updated
this way.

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
| `0x100000..0x134000` | 208 KiB (212,992 B) | `/voice/pack.mp3` (`GET` / `PUT`) |
| `0x134000..0x13C000` | 32 KiB | the copy of the timers' saved laps (below) |
| `0x13C000..0x13F000` | 12 KiB (12,288 B) | `/voice/pack.json` (`GET` / `PUT`) |
| `0x13F000..0x140000` | 4 KiB | `voice_store` header (`C5VP` v1: slot sizes, FNV-1a hashes, MIME types) |
| `0x140000..0x158000` | 6 × 16 KiB (16,384 B each) | `/api/voice/pilot/<0..5>` (`GET` / `PUT` / `DELETE`) |
| `0x158000..0x160000` | 2 × 16 KiB | `/api/kept`: the pilots and the settings of the page, two copies (`common/kept.h`) |

0.1.0-alpha.9 split the partition at `0x0E0000`. A station that updates
itself from it keeps the recorded pilot clips (they have not moved) and loses
the voice pack and any stored timer package; the page puts the pack back.
`GET /api/station` says how large a package it keeps (`package_room`).

Until 0.1.0-alpha.19 the pack had 240 KiB. A larger one is dropped at the
first start after the update, and the page puts it back. The clips of the last
two channels, which had a place until then, are dropped as well; the browser
that recorded them still has them.

The page speaks with the browser's own voice. The pack is the backup for a
browser that cannot speak: the page puts the English one on a station that does
not have it (downloaded from GitHub, not during a race or a timer update). A pack can
also be uploaded and verified by hand while the station is running:

```sh
python3 host/upload_voice.py --host http://192.168.7.1 --voice en
```

The script uploads
`firmware/webui-dev/voice-pack/voice_<voice>.{mp3,json}` via HTTP
`PUT`, reads both back with `GET` to check exact length and bytes, and
confirms `304 Not Modified` against the returned `ETag`. A `PUT` or a `GET`
of a clip or a pack takes 4 kB of memory while it goes on, and answers 503 when
that is not free.

## Building and flashing

```sh
bash test/run.sh                    # PC tests: link logic, pairing and updates against the timer's code, UART frames, lap times in goggles, what radios say of their channel, the simulator receiver, gate_bridge.py's check of a page
bash test/run.sh sets 32            # the middle and the worst of what several timers on one channel take, over so many sets of random numbers
bash test/run.sh takeovers 32       # who has the timer, whoever presses when: must hold with every set of random numbers
bash test/lwip/run.sh              # the network without the parts of lwIP that are left out of the image, over a virtual cable to Linux; needs the ESP-IDF of a timer firmware build
cd station && pio run               # ESP32-S3; PlatformIO as in ../firmware/requirements-build.txt
cd modem && pio run                 # ESP8285: the modem, which can also follow a handset
cd test/made_up_radios && pio run   # ESP32-C5: a loose board that tells channels as pilots' radios do, for measuring; never for a timer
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

Do not cut the power while it writes. If writing fails, leave the power on and run the script again: esptool's
loader should still wait for an image. I have only read that in the code, not
tried it. A half-written image does not start, so once the power has been off,
only the receiver's button gets the modem back into its bootloader.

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
