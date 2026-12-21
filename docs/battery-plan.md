# Battery life while timing: plan

Planned work to make the timer last longer on its battery while it is
timing. Nothing here is built yet. Hardware facts and the sleep budget are in
[hardware-review.md](hardware-review.md).

The board cannot measure what it draws from its battery (hardware-review.md,
item 10). Every mA figure below is an estimate from data sheets, so measure
before and after each step once an INA219 or a meter in the battery lead is
available.

## Where the current goes today

Estimated draw on battery with no cable, while timing: about 190 mA. That
gives about 7 h on today's cells (2× 900 mAh) and about 13 h on 2× 1600 mAh.

| Part | Estimate | Why |
|---|---|---|
| 5.8 GHz scan | ~110 mA | The Wi-Fi receiver is on all the time, and the CPU runs a busy loop at 240 MHz |
| LoRa | ~40 mA | During a race, and for 5 min after a pass or 1 min after a command, the base polls back to back (`kPollGapMs = 10`), so the timer transmits about half the time |
| W5500 | ~22 mA | 13 mA powered down, plus a 6 s look for a cable every 36 s |
| GPS | ~12 mA | Tracking all the time; only rest puts it to sleep |
| Rest | ~5 mA | Power LED, charger, buck |

## Decisions

- On battery the GPS may sleep. `timer.utc` is kept from occasional fixes.
- About 0.5 s more latency before a lap shows at the base station and in
  LiveTime is acceptable.
- Lap times themselves stay exact, and a pass is never lost.
- No separate "training mode": once race mode has the steps below, relaxing
  the timing would gain only about 20 mA more.

## Steps, in order

### 1. LoRa race pacing (base station only)

During a race and its tails the base waits `kRaceGapMs = 500` ms after each
reply instead of 10 ms. One rule, in one place in `base_link.cpp`: the base
polls again at once (`kPollGapMs`) while it has anything left to ask. New
fetches then inherit it. Today that covers:

- queued commands;
- passes waiting at the timer. `kTypeGatePasses` does not carry the waiting
  count, so a full reply (`kPassesPerReply`) counts as more waiting;
- race pages fetched after a `raceSum` change;
- slot pages after a timer boot;
- OTA.

A session read at 500 ms per page would crawl, so paging must not wait for
the gap.

Other changes:

- `kBusyAfterPassMs` drops from 5 min to 60 s.
- `kBusyAfterCmdMs` drops from 60 s to 15 s.
- `linkUp()` allows `4 × kRaceGapMs` more while racing. Otherwise two or three
  lost polls would drop the link.

This needs no timer update and no wire change.

- **Latency** (simulated from `lora_air.*`, no loss): crossing to base,
  mean 252 → 492 ms, worst 455 → 945 ms. Timestamps are unchanged, and the
  LapRF bridge sends each pass at its own time.
- **Saves** about 11–17 mA during races and tails.
- **Tests** (`basestation/test/test_base_link.cpp`). Derive every time
  window from the constants (`kRaceGapMs`, the `linkUp()` allowance), never
  from literal ms: `testBridgePasses` (its 2 s outage) and the older-timer
  cases already depend on poll timing. New tests:
  - the race cycle is the exchange plus `kRaceGapMs`;
  - 8 passes at once are drained by immediate follow-ups;
  - a queued command shrinks the gap at once;
  - 3 lost polls keep the link up and 5 drop it;
  - the tails end at 60 s and 15 s;
  - race and slot pages are fetched without the gap;
  - OTA steps still finish promptly (`test_ota_link.cpp`).
- **Hardware:**
  - an 8-pilot race with LiveTime gives the same lap times;
  - start and stop still act at once;
  - the link-lost LED still works;
  - the timer's base-lost check (`kPolledUs`, 6 s) and its deep-sleep "no
    base heard" logic still see the base, with polls every 0.5–0.6 s and
    some lost;
  - a delta update and a full update over the link still work.

### 2. GPS asleep on battery

With `gps_sleep` set and on battery, the GPS sleeps while timing too, not only
at rest. It wakes for about 10 s every 5–10 min for a fix.

- `PpsClock` (gps_nmea.*) gets a holdover state. While the GPS is asleep on
  purpose, the anchor and the measured `ppm_` stay valid for up to 30 min
  instead of `kHoldUs = 3 s`.
- With the drift already corrected, holdover error is about 0.3–1.5 ms
  after 5 min (±1–5 ppm residual).
- On a cold start it stays awake until locked, or sleeps after 5 min
  without a fix (indoors).
- `leds.cpp` `sun()` should take `gps::toUtcUs()` so daylight dimming stays
  right.
- **Saves** about 11.5 mA (12 → about 0.3–0.5 mA on average).
- **Tests:** holdover, re-anchor and the cold-start timeout in
  `test_gps.cpp`.
- **Hardware:**
  - the hot-start time after 5, 15 and 30 min of standby;
  - the UTC error found at each wake, including the board moving between
    shade and sun;
  - whether the receiver keeps its signal settings through standby. If it
    does, skip resending `kSignals` on wake, since that restarts tracking.

### 3. Fewer cable looks while racing

While a race runs on battery, or a base station is polling, use
`eth::setSlowLooks(true)`: a look every 5 min instead of every 36 s. PoE
still powers the PHY at once.

- **Saves** about 8 mA.
- **Tests:** in `test_eth_power.cpp` (already covered by `kDeepAsleepUs`).

### 4. CPU clock

The scan's time per sample:

- PLL hop with `libphy` from flash: roughly 60–90 µs;
- capture: 3.2 µs;
- `powerPeriodic`: 8–20 µs at 240 MHz.

Only part of each sample therefore scales with the clock.

- **Static 160 MHz first, then 80 MHz.** `dump.cpp` `kPollCycles` is
  hard-coded for 240 MHz and must come from `esp_rom_get_cpu_ticks_per_us()`.
  It is the only cycle counter in the code. SPI, RMT, LEDC, `esp_timer` and
  the FreeRTOS tick do not depend on the CPU clock.
- **Dynamic 80 ↔ 240 MHz** with `rtc_clk_cpu_freq_set_config_fast()`:
  - stay on PLL_F240M with divider 1 or 3, so no clock source switch (that
    avoids IDF-11064 on revision ≤ 101);
  - 240 MHz while a seat is near its threshold, in update mode, and on
    waking from rest;
  - no IRAM cost, since it is already linked.
- Do not use `esp_pm` DFS: it needs IRAM that is not there (4.8 KB left
  under the dump bank).
- **No undervolting.** ESP-IDF sets the core voltage once at boot and does
  not lower it with the clock. Lowering it by hand is not characterised.
- **Saves** about 4–6 mA at 160 MHz and 10–14 mA at 80 MHz, from the
  ESP32-C5 data sheet's modem-sleep table. The 5 GHz receiver itself does
  not scale.
- **Hardware:**
  - samples per second, `dump::stats()` and the boot radio check at 240,
    160 and 80 MHz;
  - that the SPI clocks to the SX1281 and W5500 and the LED timing
    (`RMT_CLK_SRC_DEFAULT`, 10 MHz) stay the same: on the C5 they come from
    the PLL, not the CPU clock, but check with a scope or logic analyser;
  - 20 passes at each against 240 MHz;
  - LED flicker, LoRa, Ethernet load and OTA time;
  - the chip revision.

### 5. Slotted LoRa receive (base station and timer, after step 1)

Each poll tells the timer when the next one comes (`nextSlotMs`, counted
from the end of the poll). Between polls the timer puts the SX1281 to sleep
(`SetSleep`, not yet in `sx1281.cpp`) with RXEN low. It wakes 15 ms early,
listens for the poll and answers. A missed slot means continuous receive
until the next poll arrives.

- `nextSlotMs = 0` keeps receive continuous whenever the base has anything
  left to ask (the rule from step 1), and through OTA.
- **No pass waits longer than one slot.** Every reply carries the timer's
  waiting count, passes replies included (today only the status has it). The
  new poll type is the version change that allows this.
- **Noise floor:** `lora.cpp` reads it with the receiver on between polls.
  While slotted, read it in the wake window, before the poll arrives.
- **Versioning:** a new poll type that old timers ignore. The base falls
  back to today's poll after one unanswered probe. `kTypeGateStatus` cannot
  grow, because old bases accept only exact lengths.
- **Drift and jitter:**
  - drift between the two crystals is at most about 0.1 ms per second;
  - jitter on the base is far larger: `web.handleClient()` runs in the
    same loop as the poll, then the UART and the modem.
  - The base should send polls from its own task, and that task also runs
    the OTA fast-mode sequence, or the jitter returns during updates.
- **Commands** wait for the next slot: up to about 0.75 s while racing and
  2.2 s idle.
- **Deep sleep** stays as it is. With no base heard there is no schedule,
  and the receiver stays on so a base can wake the timer.
- **Saves** about 10–15 mA on top of step 1 while racing, and 13–20 mA
  idle. Without step 1 it saves nothing, since the timer is busy 96 % of
  the time.
- **Hardware:**
  - the AT2401C LNA current with RXEN high and low;
  - SX1281 sleep current and wake time;
  - base jitter during web page loads and uploads;
  - a 4 h soak at 10 % packet loss with resync and no lost passes;
  - old and new firmware paired both ways.

### 6. Adaptive scan rate (largest gain, most testing)

While no seat is within about 10 dB of its threshold (160 RSSI counts), the
scan looks at each seat about 67 times a second and powers the 5.8 GHz PHY
down in between (`radio::sleep()` / `radio::wake()`, about 1.3 ms to wake,
measured). As soon as any seat comes within 10 dB, it scans at full rate
until all seats have been well below again for 250 ms.

- **Estimated saving:** 35–65 mA with 2–4 seats, less with 8. It depends on
  how long a wake and a look at every seat take.

#### Hardware test plan

- **Reference:** two timers side by side, same mount, seats and thresholds.
  One is unmodified at full rate. The test timer logs every change of rate
  (seat, RSSI, time) and `dump::stats()`. Use a repeatable rig first: a
  swung or rail-mounted VTX, or an attenuator and splitter feeding both.
- **Passes:**
  - 15, 25, 35 and 45 m/s;
  - 0.5, 1.5, 3 and 4 m from the gate;
  - 25, 200 and 400+ mW VTX;
  - at least 50 passes per condition, 200 or more in all.
  - At 45 m/s a drone covers 0.68 m in 15 ms: check that the 10 dB margin
    always leaves the filter (median of 3, EMA 0.3) time to settle.
- **VTX switched on** at 1, 3 and 10 m while the scan runs slowly, then
  carried through the gate.
- **5 GHz Wi-Fi** busy on an overlapping channel: count the needless
  switches to full rate.
- **8 seats,** 8 VTX on, several passing within 2 s: time the full look,
  waking included.
- **The first dumps after a wake** (1st, 2nd, 3rd, 10th) against steady
  state on a fixed carrier.
- **Soak:** 6 h or more on battery with 8 seats, about 1.45 million wakes.
  Log `dump::stats()`, heap, temperature and the reset reason every 5 min;
  three power cycles; LoRa and Ethernet traffic running.

#### Pass criteria

| Metric | Pass |
|---|---|
| Missed passes against the reference | 0 of all passes |
| False passes (idle, VTX switched on, Wi-Fi) | none the reference does not also see |
| Pass time against the reference | p99 within 20 ms, mean within 5 ms, none over 35 ms |
| First dump after a wake | within 0.5 dB of steady state, no gain mismatch |
| VTX switched on to full rate | 45 ms or less |
| Full look at 8 seats, wake included | under 7.5 ms |
| 6 h soak | no incomplete dumps, no timeouts, no crash, no heap loss |
| Measured saving | at least 15 mA, else not worth it |

## Expected result

| After | Estimate while timing |
|---|---|
| Today | ~190 mA |
| Steps 1–3 | ~155 mA |
| Steps 1–5 | ~130–140 mA |
| Step 6 as well | ~70–100 mA |
