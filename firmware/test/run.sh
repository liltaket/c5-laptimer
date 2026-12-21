#!/usr/bin/env bash
# Builds and runs the PC tests of the timer firmware (see README.md here):
# each test against the production sources it covers, with warnings as
# errors and the address and undefined-behaviour sanitizers. No hardware,
# ESP-IDF or PlatformIO needed.
set -euo pipefail
cd "$(dirname "$0")/.."
out=.pio/test
mkdir -p "$out"
CXX=${CXX:-g++}
flags=(-std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I src)

# build <test> <sources under src/...>
build() {
    local name=$1
    shift
    "$CXX" "${flags[@]}" "${@/#/src/}" "test/$name.cpp" -o "$out/$name"
}

tests=(test_meter test_scan_core test_laprf_usb test_laprf_outbox test_boot_policy test_direct_dhcp test_mdns
       test_lora test_gate_link test_gps test_power test_signals test_daylight test_hw test_eth_power test_rest)
build test_meter meter.cpp
build test_scan_core meter.cpp scan_core.cpp
build test_laprf_usb laprf_usb.cpp
build test_laprf_outbox laprf_usb.cpp laprf_outbox.cpp
build test_boot_policy boot_policy.cpp
build test_direct_dhcp direct_dhcp.cpp
build test_mdns mdns.cpp
build test_lora sx1281.cpp lora_air.cpp lora_packet.cpp
build test_gate_link lora_packet.cpp gate_link.cpp power_logic.cpp
build test_gps gps_nmea.cpp gps_ubx.cpp
build test_power power_logic.cpp
build test_signals signals.cpp
build test_daylight daylight.cpp
build test_hw hw_json.cpp
build test_eth_power
build test_rest
for t in "${tests[@]}"; do
    "$out/$t"
done

# The LapRF endpoint against third-party LapRF clients. They skip unless
# their reference sources are given (README.md); the harness is always built.
build laprf_client_harness laprf_usb.cpp
LAPRF_HARNESS="$PWD/$out/laprf_client_harness" python3 -B -m unittest discover -s test -p 'test_laprf_*.py'
