#!/usr/bin/env bash
# PC tests for the portable parts of the firmware: meter and filter, scan
# core, LapRF endpoint and output queue, boot policy, direct-cable DHCP and the
# mDNS name responder.
# No hardware needed.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .pio/test
FLAGS="-std=c++14 -O1 -Wall -Wextra -I src"
g++ $FLAGS src/meter.cpp test/test_meter.cpp -o .pio/test/test_meter.exe
g++ $FLAGS src/meter.cpp src/scan_core.cpp test/test_scan_core.cpp -o .pio/test/test_scan_core.exe
g++ $FLAGS src/laprf_usb.cpp test/test_laprf_usb.cpp -o .pio/test/test_laprf_usb.exe
g++ $FLAGS src/boot_policy.cpp test/test_boot_policy.cpp -o .pio/test/test_boot_policy.exe
g++ $FLAGS src/direct_dhcp.cpp test/test_direct_dhcp.cpp -o .pio/test/test_direct_dhcp.exe
g++ $FLAGS src/laprf_usb.cpp src/laprf_outbox.cpp test/test_laprf_outbox.cpp -o .pio/test/test_laprf_outbox.exe
g++ $FLAGS src/mdns.cpp test/test_mdns.cpp -o .pio/test/test_mdns.exe
# Board peripherals (LoRa, GPS, power, LEDs, /api/hw):
PFLAGS="$FLAGS -Werror -fsanitize=address,undefined"
g++ $PFLAGS src/sx1281.cpp src/lora_packet.cpp test/test_lora.cpp -o .pio/test/test_lora.exe
g++ $PFLAGS src/gps_nmea.cpp test/test_gps.cpp -o .pio/test/test_gps.exe
g++ $PFLAGS src/power_logic.cpp test/test_power.cpp -o .pio/test/test_power.exe
g++ $PFLAGS src/signals.cpp test/test_signals.cpp -o .pio/test/test_signals.exe
g++ $PFLAGS src/hw_json.cpp test/test_hw.cpp -o .pio/test/test_hw.exe
./.pio/test/test_meter.exe
./.pio/test/test_scan_core.exe
./.pio/test/test_laprf_usb.exe
./.pio/test/test_boot_policy.exe
./.pio/test/test_direct_dhcp.exe
./.pio/test/test_laprf_outbox.exe
./.pio/test/test_lora.exe
./.pio/test/test_gps.exe
./.pio/test/test_power.exe
./.pio/test/test_signals.exe
./.pio/test/test_hw.exe
./.pio/test/test_mdns.exe
