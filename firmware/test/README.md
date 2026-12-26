# PC tests

```sh
bash test/run.sh
```

Builds each test with the firmware sources it covers, with `-Wall -Wextra
-Werror` and the address and undefined-behaviour sanitizers, and runs it.
Needs `g++` (or `CXX`) and `python3`; no board, ESP-IDF or PlatformIO. CI runs
it on every push.

| Test | Covers |
|---|---|
| `test_meter.cpp` | band-power meter and pilot filter (`meter.cpp`) |
| `test_scan_core.cpp` | the scan over the LapRF seats (`scan_core.cpp`) |
| `test_detect.cpp` | pass detection and calibration (`detect.cpp`), with simulated passes through the scan and LapRF cores |
| `test_detect_modes.cpp` | the three detection modes on the same simulated flights (`flights.h`), analogue and HDZero, missed and extra passes and lap errors |
| `test_channel_finder.cpp` | the search for a drone's channel (`channel_finder.cpp`), with simulated analogue and digital transmitters (`wide_video.h`) |
| `test_who_flies.cpp` | who flies (`who_flies.cpp`): drones that come, fly and go, neighbours and Wi-Fi, all simulated |
| `test_detect_json.cpp` | the `detect` JSON and its commands from a form (`detect_json.cpp`) |
| `test_laprf_usb.cpp` | the LapRF endpoint (`laprf_usb.cpp`), finding passes with a plain threshold (`threshold_finder.h`) |
| `test_laprf_outbox.cpp` | LapRF output queue and passing resend (`laprf_outbox.cpp`) |
| `test_laprf_tcp.cpp` | the LapRF server itself (`laprf_tcp.cpp`) with real connections: clients that come and go, send nonsense, never read or are replaced |
| `test_boot_policy.cpp` | keeping a new image, safe mode, restarts (`boot_policy.cpp`) |
| `test_direct_dhcp.cpp` | direct-cable DHCP mode (`direct_dhcp.cpp`) |
| `test_mdns.cpp` | mDNS queries and answers for the timer's name (`mdns.cpp`) |
| `test_lora.cpp` | SX1281 driver against a simulated chip, LoRa packet header (`sx1281.cpp`, `lora_packet.cpp`) |
| `test_lora_task.cpp` | the LoRa task: commands refused with the reason, a chip that stops receiving, update mode without a radio (`lora.cpp`, with `esp_idf_stub.h` for ESP-IDF) |
| `test_gate_link.cpp` | the gate link: polls, pass acks and resends, commands once (`gate_link.cpp`) |
| `test_seal.cpp` | the tags on a pair's packets: sessions, repeated and changed packets (`seal.cpp`) |
| `test_pairing.cpp` | the key exchange, with packets lost, changed and somebody in between (`pairing.cpp`) |
| `test_keeper.cpp` | what a timer hears without an owner, with one, lent and with a damaged record, when it can be paired, and how a pair or a loan ends; random numbers; a POST's origin (`keeper.cpp`, `pair_record.cpp`, `rng.cpp`, `origin.h`) |
| `test_pair_store.cpp` | the stored pairs at both ends when the storage fails, and the seed of the random numbers (`pair_esp.cpp`, `../basestation/station/src/pair_store.cpp`, `rng.cpp`) |
| `test_pair_page.cpp` | `/api/pair` on the timer, that a POST from another site's page is refused, and that the end of an answer in chunks is sent at once (`pair_api.cpp`, `web_handler.cpp`, with `http_stub.h` for ESP-IDF) |
| `test_power_faults.cpp` | the battery cut-off, the charge limits and rest (`power.cpp`, `saving.cpp`, `rest.cpp`) against a model of the charger that is silent, reads wrong or jumps, with cables in and out and starts in the middle (with `power_stub.h` for ESP-IDF) |
| `test_no_ethernet.cpp` | a timer whose W5500 does not start: settings still work, and a hundred tries leave the memory as it was; the same for the time server's task (`eth.cpp`, `webui.cpp`, `ntp.cpp`, with `ethernet_stub.h` for ESP-IDF) |
| `test_gps.cpp` | NMEA parsing, the timer clock against the time pulse, UBX frames and the receiver setup (`gps_nmea.cpp`, `gps_ubx.cpp`) |
| `test_power.cpp` | charger readings and the low-battery cut-off (`power_logic.cpp`) |
| `test_signals.cpp` | what the LEDs and buzzer show (`signals.cpp`) |
| `test_led_wire.cpp` | the LED data line's bit times (`led_wire.h`) |
| `test_hw.cpp` | the `/api/hw` JSON and test requests (`hw_json.cpp`) |
| `test_pass_ring.cpp` | the latest passes for the page: their numbers, and what is left when there are more than room for |
| `test_wall_time.cpp` | the time of day: which source is trusted, for how long, and `/api/time` |
| `test_ntp.cpp` | the time server's answers, when it is asked, and the time held in between (`ntp_logic.cpp`) |
| `test_lap_store.cpp` | the laps on flash (`lap_store.cpp`): power lost at any write, bad blocks, wear, clearing |
| `test_lap_saver.cpp` | when they are written and room is erased (`lap_saver.cpp`), and `/api/laps` (`lap_json.cpp`) |
| `test_lap_log.cpp` | their way from the link to the flash, over 66,000 passes in one start (`lap_log.cpp`) |
| `test_mode_saver.cpp` | the power modes on flash (`mode_saver.cpp`): changes, starts that ended without a word, a flat battery, wear; and `/api/modes` (`mode_json.cpp`) |
| `test_lend.cpp` | the scan stepping aside for the tasks below it (`lend.cpp`), with a task above it coming in at every microsecond |
| `test_race.cpp` | the timer's own race: laps, the end of a round, auto-start (`race_logic.h`) |
| `test_race_tasks.cpp` | the race (`race.cpp`) with another task in it at every place where the lock is free |
| `test_rough_signal.cpp` | the whole pass detection on bad signals: Wi-Fi, readings that jump, stick or are missing, neighbours, slow and very fast passes, seats changed in the middle; missed, false and double passes |
| `test_rough_client.cpp` | LapRF clients that send rubbish, read nothing and vanish, against the core and its queue: each pass comes once or is counted |
| `test_rough_race.cpp` | the race session with everything in any order, against a second count of the laps (`race_logic.h`) |
| `test_rough_air.cpp` | the channel search and who flies on an air of anything, with starts and stops in the middle |
| `test_rough_clock.cpp` | the time of day over weeks, with sources that come, go and lie (`wall_time.cpp`, `ntp_logic.cpp`) |
| `test_rssi_record.py` | recording a timer's signal and replaying it (`tools/rssi_record.py`, `pass_replay.cpp`) |

The `test_rough_` ones go by random numbers that repeat. More of them, from
another start: `.pio/test/test_rough_race 5000 1000`.

## Real laps

`tools/rssi_record.py` records the signal of a timer while drones fly, with
notes on how many passes to expect; it also works on released firmware.
`pass_replay` (built by `run.sh`) runs the recording through the timer's pass
finder:

```sh
python3 tools/rssi_record.py <timer address> laps.txt
.pio/test/pass_replay laps.txt --sens 8
.pio/test/pass_replay laps.txt --sweep
.pio/test/pass_replay laps.txt --mode auto
```

The first shows every pass it finds, the second the missed and extra passes
in mode tuned and manual over their settings, the third what another
detection mode finds.

`led_film.cpp` is no test: it plays the LEDs' moments with `signals.cpp` and
writes the frames, and `tools/led_film.py` draws them as a film.

## Against third-party LapRF clients

`test_laprf_client.py` and `test_laprf_public_clients.py` drive the LapRF
endpoint through `laprf_client_harness.cpp` (built by `run.sh`) with the
unchanged code of real LapRF clients. They are skipped unless the sources
are given:

| Variable | What |
|---|---|
| `LAPRF_REFERENCE` | a checkout of RotorHazard's LapRF-Interface plugin (or its `custom_plugins/interface_laprf` folder) |
| `LAPRF_CSHARP_REFERENCE` | a checkout of ImmersionRC's C# LapRF client (`Shared/LapRFProtocol.cs`, `CRCCalc.cs`, `PassingRecord.cs`) |
| `LAPRF_TRACKSIDE_REFERENCE` | a checkout of FPVTrackside (`Timing/ImmersionRC/...`, the same three files) |
| `LAPRF_DOTNET` | `dotnet` with the .NET 8 SDK, if not on `PATH` |

The first needs only `LAPRF_REFERENCE`; the second needs all of them.
`public_laprf_client/` is the small C# adapter compiled with those files.
