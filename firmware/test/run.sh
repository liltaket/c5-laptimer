#!/usr/bin/env bash
# PC tests for the portable parts of the firmware (meter, filter, framing),
# the RF-node link protocol, the LapRF endpoint, and the board's boot policy
# and direct-cable DHCP mode.
# The fork's S3 host library and browser timer tests are not part of this
# board's firmware.
# No hardware needed.
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p .pio/test
FLAGS="-std=c++14 -O1 -Wall -Wextra -I src"
g++ $FLAGS src/meter.cpp src/frame.cpp test/test_mp.cpp -o .pio/test/test_mp.exe
g++ $FLAGS src/meter.cpp src/node_core.cpp test/test_node.cpp -o .pio/test/test_node.exe
g++ $FLAGS src/rh_usb.cpp test/test_rh_usb.cpp -o .pio/test/test_rh_usb.exe
g++ $FLAGS -I test/stubs src/link.cpp src/frame.cpp src/rh_usb.cpp test/test_link.cpp -o .pio/test/test_link.exe
g++ $FLAGS src/laprf_usb.cpp test/test_laprf_usb.cpp -o .pio/test/test_laprf_usb.exe
g++ $FLAGS src/boot_policy.cpp test/test_boot_policy.cpp -o .pio/test/test_boot_policy.exe
g++ $FLAGS src/direct_dhcp.cpp test/test_direct_dhcp.cpp -o .pio/test/test_direct_dhcp.exe
g++ $FLAGS src/laprf_usb.cpp src/laprf_outbox.cpp test/test_laprf_outbox.cpp -o .pio/test/test_laprf_outbox.exe
# Board peripherals (LoRa, GPS, power, LEDs, /api/hw):
PFLAGS="$FLAGS -Werror -fsanitize=address,undefined"
g++ $PFLAGS src/sx1281.cpp src/lora_packet.cpp test/test_lora.cpp -o .pio/test/test_lora.exe
g++ $PFLAGS src/gps_nmea.cpp test/test_gps.cpp -o .pio/test/test_gps.exe
g++ $PFLAGS src/power_logic.cpp test/test_power.cpp -o .pio/test/test_power.exe
g++ $PFLAGS src/signals.cpp test/test_signals.cpp -o .pio/test/test_signals.exe
g++ $PFLAGS src/hw_json.cpp test/test_hw.cpp -o .pio/test/test_hw.exe
./.pio/test/test_mp.exe
./.pio/test/test_node.exe
./.pio/test/test_rh_usb.exe
./.pio/test/test_link.exe
./.pio/test/test_laprf_usb.exe
./.pio/test/test_boot_policy.exe
./.pio/test/test_direct_dhcp.exe
./.pio/test/test_laprf_outbox.exe
./.pio/test/test_lora.exe
./.pio/test/test_gps.exe
./.pio/test/test_power.exe
./.pio/test/test_signals.exe
./.pio/test/test_hw.exe
