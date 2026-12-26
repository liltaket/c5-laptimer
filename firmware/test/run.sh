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

detect=(detect.cpp auto_finder.cpp pass_shape.cpp)
tests=(test_meter test_scan_core test_detect test_detect_modes test_detect_json test_channel_finder test_who_flies test_laprf_usb test_laprf_outbox test_laprf_tcp test_boot_policy test_direct_dhcp test_mdns
       test_lora test_seal test_pairing test_keeper test_pair_store test_pair_page test_lora_task test_gate_link test_gps test_power test_signals test_led_wire test_daylight test_hw test_eth_power test_rest test_power_plan
       test_ota test_race test_race_tasks test_pass_ring test_wall_time test_ntp test_lap_store test_lap_saver test_lap_log test_mode_saver test_no_ethernet test_lend test_power_faults
       test_rough_signal test_rough_client test_rough_race test_rough_clock test_rough_air)
build test_meter meter.cpp
build test_scan_core meter.cpp scan_core.cpp
build test_detect "${detect[@]}" laprf_usb.cpp meter.cpp scan_core.cpp
build test_detect_modes "${detect[@]}" laprf_usb.cpp meter.cpp scan_core.cpp
build test_detect_json detect_json.cpp "${detect[@]}" laprf_usb.cpp form.cpp
build test_channel_finder channel_finder.cpp form.cpp meter.cpp
build test_who_flies who_flies.cpp channel_finder.cpp form.cpp meter.cpp
build test_laprf_usb laprf_usb.cpp
build test_laprf_outbox laprf_usb.cpp laprf_outbox.cpp
build test_boot_policy boot_policy.cpp
build test_direct_dhcp direct_dhcp.cpp
build test_mdns mdns.cpp
build test_lora sx1281.cpp lora_air.cpp lora_packet.cpp
build test_pairing pairing.cpp gate_link.cpp ota_proto.cpp power_logic.cpp seal.cpp lora_packet.cpp lora_air.cpp third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
build test_keeper keeper.cpp pairing.cpp pair_record.cpp rng.cpp seal.cpp gate_link.cpp ota_proto.cpp power_logic.cpp lora_packet.cpp lora_air.cpp third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
build test_seal seal.cpp lora_packet.cpp third_party/monocypher/monocypher.c third_party/monocypher/monocypher-ed25519.c
build test_gate_link lap_store.cpp lora_packet.cpp gate_link.cpp power_logic.cpp ota_proto.cpp lora_air.cpp
build test_gps gps_nmea.cpp gps_ubx.cpp
build test_power power_logic.cpp
build test_signals signals.cpp
build test_led_wire
build test_daylight daylight.cpp gps_nmea.cpp gps_ubx.cpp
build test_hw hw_json.cpp
build test_eth_power
build test_rest
build test_power_plan gps_nmea.cpp gps_ubx.cpp
build test_lap_store lap_store.cpp
build test_lap_saver lap_store.cpp lap_saver.cpp lap_json.cpp wall_time.cpp form.cpp
build test_mode_saver lap_store.cpp lap_saver.cpp mode_record.cpp mode_saver.cpp mode_json.cpp wall_time.cpp form.cpp
build test_race race_json.cpp form.cpp
build test_pass_ring
build test_wall_time wall_time.cpp form.cpp
build test_ntp ntp_logic.cpp
build test_rough_signal "${detect[@]}" laprf_usb.cpp meter.cpp scan_core.cpp
build test_rough_client laprf_usb.cpp laprf_outbox.cpp
build test_rough_race
build test_rough_air who_flies.cpp channel_finder.cpp form.cpp
build test_rough_clock wall_time.cpp ntp_logic.cpp form.cpp
# The update code against the ROM's inflater, here a copy of it (test/third_party/miniz).
"$CXX" "${flags[@]}" -I test/third_party/miniz src/ota_manifest.cpp src/ota_proto.cpp src/ota_unpack.cpp \
    src/ota_device.cpp src/gate_link.cpp src/lora_packet.cpp src/lora_air.cpp src/power_logic.cpp \
    src/third_party/monocypher/monocypher.c src/third_party/monocypher/monocypher-ed25519.c \
    test/third_party/miniz/miniz_tinfl.c test/test_ota.cpp -o "$out/test_ota"
# The scan stepping aside, on a scheduler of the test's own (test/lend_stub.h).
for h in esp_err.h esp_http_server.h esp_task.h esp_timer.h freertos/FreeRTOS.h freertos/task.h; do
    mkdir -p "$(dirname "$out/lend/$h")"
    echo '#include "lend_stub.h"' > "$out/lend/$h"
done
"$CXX" "${flags[@]}" -I "$out/lend" -I test src/lend.cpp test/test_lend.cpp -o "$out/test_lend"
# The LoRa task with ESP-IDF's headers replaced (test/esp_idf_stub.h).
for h in driver/gpio.h driver/spi_master.h esp_heap_caps.h esp_http_server.h esp_log.h esp_rom_gpio.h esp_rom_sys.h \
         esp_system.h esp_task_wdt.h esp_timer.h freertos/FreeRTOS.h freertos/semphr.h freertos/task.h; do
    mkdir -p "$(dirname "$out/stub/$h")"
    echo '#include "esp_idf_stub.h"' > "$out/stub/$h"
done
"$CXX" "${flags[@]}" -I "$out/stub" -I test -I test/third_party/miniz src/sx1281.cpp src/gate_link.cpp src/hw_json.cpp \
    src/timer_end.cpp src/lora_packet.cpp src/seal.cpp src/pairing.cpp src/pair_record.cpp src/keeper.cpp src/rng.cpp src/lora_air.cpp src/power_logic.cpp src/ota_manifest.cpp src/ota_proto.cpp src/ota_unpack.cpp \
    src/ota_device.cpp src/lap_store.cpp src/third_party/monocypher/monocypher.c src/third_party/monocypher/monocypher-ed25519.c \
    test/third_party/miniz/miniz_tinfl.c test/test_lora_task.cpp -o "$out/test_lora_task"
# The saved laps' way to the flash, with the same headers.
echo '#include "esp_idf_stub.h"' > "$out/stub/esp_random.h"
"$CXX" "${flags[@]}" -I "$out/stub" -I test src/lap_log.cpp src/lap_saver.cpp src/lap_store.cpp src/wall_time.cpp src/form.cpp src/gate_link.cpp src/ota_proto.cpp src/power_logic.cpp \
    src/lora_packet.cpp src/lora_air.cpp test/test_lap_log.cpp -o "$out/test_lap_log"
# The LapRF server over real sockets (test/tcp_stub.h).
for h in esp_heap_caps.h esp_log.h esp_timer.h freertos/FreeRTOS.h freertos/stream_buffer.h freertos/task.h lwip/sockets.h; do
    mkdir -p "$(dirname "$out/tcp/$h")"
    echo '#include "tcp_stub.h"' > "$out/tcp/$h"
done
"$CXX" "${flags[@]}" -I "$out/tcp" -I test src/laprf_tcp.cpp src/laprf_outbox.cpp src/laprf_usb.cpp test/test_laprf_tcp.cpp -lpthread -o "$out/test_laprf_tcp"
# The race with two tasks in it (test/race_stub.h).
for h in esp_log.h esp_random.h esp_timer.h freertos/FreeRTOS.h nvs.h; do
    mkdir -p "$(dirname "$out/race/$h")"
    echo '#include "race_stub.h"' > "$out/race/$h"
done
"$CXX" "${flags[@]}" -I "$out/race" -I test src/race.cpp test/test_race_tasks.cpp -o "$out/test_race_tasks"
# A pair in the settings storage, at both ends (test/nvs_stub.h).
for h in bootloader_random.h esp_log.h esp_mac.h esp_random.h esp_rom_sys.h nvs.h; do
    mkdir -p "$out/nvs"
    echo '#include "nvs_stub.h"' > "$out/nvs/$h"
done
"$CXX" "${flags[@]}" -I "$out/nvs" -I test -I ../basestation/common src/pair_esp.cpp ../basestation/station/src/pair_store.cpp src/rng.cpp \
    src/third_party/monocypher/monocypher.c src/third_party/monocypher/monocypher-ed25519.c test/test_pair_store.cpp -o "$out/test_pair_store"
# The timer's page about its pair (test/http_stub.h).
for h in esp_http_server.h esp_log.h lwip/sockets.h; do
    mkdir -p "$out/http/lwip"
    echo '#include "http_stub.h"' > "$out/http/$h"
done
"$CXX" "${flags[@]}" -I "$out/http" -I test src/pair_api.cpp src/web_handler.cpp src/form.cpp src/pairing.cpp src/seal.cpp src/gate_link.cpp src/ota_proto.cpp src/power_logic.cpp src/lora_packet.cpp src/lora_air.cpp \
    src/third_party/monocypher/monocypher.c src/third_party/monocypher/monocypher-ed25519.c test/test_pair_page.cpp -o "$out/test_pair_page"
# The battery guard, the charge limits and rest with a charger that misbehaves
# (test/power_stub.h).
for h in driver/i2c_master.h driver/temperature_sensor.h esp_adc/adc_cali.h esp_adc/adc_cali_scheme.h esp_adc/adc_oneshot.h esp_attr.h esp_http_server.h esp_log.h esp_timer.h freertos/FreeRTOS.h freertos/semphr.h freertos/task.h nvs.h; do
    mkdir -p "$(dirname "$out/power/$h")"
    echo '#include "power_stub.h"' > "$out/power/$h"
done
"$CXX" "${flags[@]}" -I "$out/power" -I test src/power.cpp src/power_logic.cpp src/saving.cpp src/rest.cpp src/scan_core.cpp src/meter.cpp src/laprf_usb.cpp \
    src/who_flies.cpp src/channel_finder.cpp src/form.cpp test/test_power_faults.cpp -o "$out/test_power_faults"
# A timer whose Ethernet does not start (test/ethernet_stub.h).
for h in driver/gpio.h driver/spi_master.h esp_app_desc.h esp_eth.h esp_event.h esp_heap_caps.h esp_http_server.h esp_log.h esp_mac.h esp_netif.h \
         esp_netif_ip_addr.h esp_ota_ops.h esp_random.h esp_sntp.h esp_system.h esp_task_wdt.h esp_timer.h freertos/FreeRTOS.h freertos/queue.h freertos/task.h \
         lwip/netdb.h lwip/sockets.h; do
    mkdir -p "$(dirname "$out/ethernet/$h")"
    echo '#include "ethernet_stub.h"' > "$out/ethernet/$h"
done
printf 'constexpr char kWebuiPageEtag[] = "x";\nconstexpr unsigned char kWebuiPage[] = {0};\nconstexpr unsigned kWebuiPageSize = 1;\n' > "$out/ethernet/webui_page.h"
"$CXX" "${flags[@]}" -I "$out/ethernet" -I test "${detect[@]/#/src/}" src/laprf_usb.cpp src/detect_json.cpp src/form.cpp src/race_json.cpp src/lap_json.cpp src/lap_store.cpp src/wall_time.cpp \
    src/hw_json.cpp src/power_logic.cpp src/channel_finder.cpp src/who_flies.cpp src/meter.cpp src/direct_dhcp.cpp src/boot_policy.cpp src/ntp_logic.cpp src/web_handler.cpp \
    src/gate_link.cpp src/lora_packet.cpp src/lora_air.cpp src/ota_proto.cpp test/test_no_ethernet.cpp -o "$out/test_no_ethernet"
for t in "${tests[@]}"; do
    "$out/$t"
done

# The LapRF endpoint against third-party LapRF clients. They skip unless
# their reference sources are given (README.md); the harness is always built.
build laprf_client_harness laprf_usb.cpp
LAPRF_HARNESS="$PWD/$out/laprf_client_harness" python3 -B -m unittest discover -s test -p 'test_laprf_*.py'

# Recording a timer's signal (tools/rssi_record.py) and replaying it.
build pass_replay "${detect[@]}" laprf_usb.cpp
LAPRF_HARNESS="$PWD/$out/laprf_client_harness" PASS_REPLAY="$PWD/$out/pass_replay" \
    python3 -B -m unittest discover -s test -p 'test_rssi_record.py'

# The laps' area on flash against the partitions (tools/lap_area.py).
python3 -B -m unittest discover -s test -p 'test_lap_*.py'

# The update tools' image handling (tools/ota_package.py).
python3 -B -m unittest discover -s test -p 'test_ota_*.py'
