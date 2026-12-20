#!/usr/bin/env bash
# Builds and runs the PC tests of the base station: its link logic against
# the timer's own gate link code, the modem's UART frames and when the
# Wi-Fi is on. Warnings are errors; address and undefined-behaviour
# sanitizers on.
set -euo pipefail
cd "$(dirname "$0")/.."
out=.pio/test
mkdir -p "$out"
CXX=${CXX:-g++}
flags=(-std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
       -I common)

"$CXX" "${flags[@]}" common/modem_frame.cpp test/test_modem_frame.cpp -o "$out/test_modem_frame"
"$CXX" "${flags[@]}" common/base_link.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp \
    test/test_base_link.cpp -o "$out/test_base_link"
"$CXX" "${flags[@]}" common/wifi_policy.cpp test/test_wifi_policy.cpp -o "$out/test_wifi_policy"
"$out/test_modem_frame"
"$out/test_base_link"
"$out/test_wifi_policy"
