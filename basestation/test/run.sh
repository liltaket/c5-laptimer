#!/usr/bin/env bash
# Builds and runs the PC tests of the base station: its link logic against
# the timer's own gate link code, paired and not, and many of them on one
# channel, a scoring program with everything on the way going wrong, the modem's UART frames, its own update, lap times for goggles,
# what pilots' radios say of their channel, splits and speeds on a course,
# the web server's silent connections and its
# held answers, how a stuck USB endpoint looks, what the USB
# network adapter answers, its number and address, and the simulator receiver:
# its radio protocol against the vectors in elrs_vectors/, its clock, the game
# controller, and the receiver board's whole program on a virtual board.
# Warnings are errors; address and undefined-behaviour sanitizers on.
set -euo pipefail
cd "$(dirname "$0")/.."
out=.pio/test
mkdir -p "$out"
CXX=${CXX:-g++}
flags=(-std=c++17 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all
       -I common -I ../firmware/src)
# Sealed packets, and the cryptography under them.
seal=(../firmware/src/seal.cpp ../firmware/src/third_party/monocypher/monocypher.c ../firmware/src/third_party/monocypher/monocypher-ed25519.c)
# The saved laps, and their copy here.
laps=(common/lap_copy.cpp ../firmware/src/lap_store.cpp ../firmware/src/lap_json.cpp ../firmware/src/mode_record.cpp ../firmware/src/mode_json.cpp)
# Both ends of pairing.
pair=(../firmware/src/pairing.cpp ../firmware/src/pair_record.cpp ../firmware/src/keeper.cpp)
# What the station's requests go through, and what a timer hears.
ends=(common/gate_api.cpp common/ota_update.cpp common/pairs.cpp common/crew.cpp "${pair[@]}" ../firmware/src/timer_end.cpp ../firmware/src/ota_device.cpp
      ../firmware/src/ota_manifest.cpp ../firmware/src/ota_unpack.cpp ../firmware/test/third_party/miniz/miniz_tinfl.c)

# test_pairs: base stations with several timers each.
course=(-I ../firmware/test/third_party/miniz "${ends[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp ../firmware/src/ota_proto.cpp
       ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp
       ../firmware/src/laprf_usb.cpp ../firmware/src/laprf_outbox.cpp common/course_board.cpp common/splits.cpp common/goggles.cpp test/test_pairs.cpp)
# run.sh sets [how many]: only what test_pairs measures, over so many sets of random numbers. 32 take four minutes, four at a time.
# run.sh takeovers [how many]: only the tests of who has the timer, which must hold with all of them. 32 take three minutes.
if [[ ${1:-} == sets || ${1:-} == takeovers ]]; then
    "$CXX" -std=c++17 -O2 -Wall -Wextra -Werror -I common -I ../firmware/src "${course[@]}" -o "$out/test_pairs_sets"
    exec python3 -B test/over_sets.py "$out/test_pairs_sets" "${2:-32}" $([[ $1 == sets ]] || echo "$1")
fi
"$CXX" "${flags[@]}" common/modem_frame.cpp ../firmware/src/lora_air.cpp test/test_modem_frame.cpp -o "$out/test_modem_frame"
"$CXX" "${flags[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp ../firmware/src/ota_proto.cpp \
    ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp ../firmware/src/laprf_outbox.cpp test/test_base_link.cpp -o "$out/test_base_link"
"$CXX" "${flags[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp ../firmware/src/ota_proto.cpp \
    ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp ../firmware/src/laprf_outbox.cpp test/test_rough_bridge.cpp -o "$out/test_rough_bridge"
"$CXX" "${flags[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp ../firmware/src/ota_proto.cpp \
    ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp ../firmware/src/laprf_outbox.cpp test/test_paired_link.cpp -o "$out/test_paired_link"
"$CXX" "${flags[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp ../firmware/src/ota_proto.cpp \
    ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp ../firmware/src/laprf_outbox.cpp test/test_shared_air.cpp -o "$out/test_shared_air"
"$CXX" "${flags[@]}" "${course[@]}" -o "$out/test_pairs"
"$CXX" "${flags[@]}" -I ../firmware/test/third_party/miniz "${ends[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp ../firmware/src/ota_proto.cpp \
    ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp ../firmware/src/laprf_outbox.cpp test/test_ota_link.cpp -o "$out/test_ota_link"
"$CXX" "${flags[@]}" -I ../firmware/test/third_party/miniz common/self_update.cpp \
    ../firmware/src/ota_manifest.cpp ../firmware/src/ota_unpack.cpp ../firmware/src/ota_proto.cpp ../firmware/src/lora_packet.cpp ../firmware/src/lora_air.cpp \
    ../firmware/src/third_party/monocypher/monocypher.c ../firmware/src/third_party/monocypher/monocypher-ed25519.c \
    ../firmware/test/third_party/miniz/miniz_tinfl.c test/test_self_update.cpp -Wl,--wrap=malloc -o "$out/test_self_update"
"$CXX" "${flags[@]}" common/goggles.cpp common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp \
    ../firmware/src/ota_proto.cpp ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp test/test_goggles.cpp -o "$out/test_goggles"
"$CXX" "${flags[@]}" common/goggles.cpp common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp \
    ../firmware/src/ota_proto.cpp ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp test/test_goggles_page.cpp -o "$out/test_goggles_page"
"$CXX" "${flags[@]}" common/radio_ear.cpp common/ear_news.cpp test/test_radio_ear.cpp -o "$out/test_radio_ear"
"$CXX" "${flags[@]}" common/splits.cpp test/test_rough_course.cpp -o "$out/test_rough_course"
"$CXX" "${flags[@]}" common/splits.cpp test/test_splits.cpp -o "$out/test_splits"
"$CXX" "${flags[@]}" common/course_board.cpp common/splits.cpp "${pair[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp \
    ../firmware/src/ota_proto.cpp ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp test/test_course.cpp -o "$out/test_course"
"$CXX" "${flags[@]}" common/course_board.cpp common/splits.cpp "${pair[@]}" common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp \
    ../firmware/src/ota_proto.cpp ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp test/test_rough_board.cpp -o "$out/test_rough_board"
"$CXX" "${flags[@]}" "${laps[@]}" ../firmware/src/lap_saver.cpp ../firmware/src/mode_saver.cpp ../firmware/src/wall_time.cpp ../firmware/src/form.cpp test/test_lap_copy.cpp -o "$out/test_lap_copy"
"$CXX" "${flags[@]}" test/test_erase_ahead.cpp -o "$out/test_erase_ahead"
"$CXX" "${flags[@]}" test/test_silent_clients.cpp -o "$out/test_silent_clients"
"$CXX" "${flags[@]}" test/test_held_answers.cpp -o "$out/test_held_answers"
"$CXX" "${flags[@]}" common/usb_stuck.cpp test/test_usb_stuck.cpp -o "$out/test_usb_stuck"
"$CXX" "${flags[@]}" common/ncm_requests.cpp test/test_ncm_requests.cpp -o "$out/test_ncm_requests"
"$CXX" "${flags[@]}" common/dongle_number.cpp ../firmware/src/form.cpp test/test_dongle_number.cpp -o "$out/test_dongle_number"
"$CXX" "${flags[@]}" common/kept.cpp test/test_kept.cpp -Wl,--wrap=malloc,--wrap=realloc,--wrap=free -o "$out/test_kept"
"$CXX" "${flags[@]}" common/voice_flash.cpp test/test_voice_store.cpp -o "$out/test_voice_store"
"$CXX" "${flags[@]}" common/elrs_air.cpp common/elrs_follow.cpp test/test_elrs.cpp -o "$out/test_elrs"
"$CXX" "${flags[@]}" common/sim_mode.cpp common/sim_pad.cpp common/sim_frame.cpp common/sim_talk.cpp common/elrs_air.cpp common/modem_frame.cpp \
    common/goggles.cpp common/base_link.cpp common/base_api.cpp "${laps[@]}" common/turns.cpp ../firmware/src/gate_link.cpp ../firmware/src/lora_packet.cpp "${seal[@]}" ../firmware/src/lora_air.cpp \
    ../firmware/src/ota_proto.cpp ../firmware/src/power_logic.cpp ../firmware/src/hw_json.cpp ../firmware/src/race_json.cpp ../firmware/src/form.cpp ../firmware/src/channel_finder.cpp ../firmware/src/who_flies.cpp ../firmware/src/detect.cpp ../firmware/src/auto_finder.cpp ../firmware/src/pass_shape.cpp ../firmware/src/detect_json.cpp ../firmware/src/wall_time.cpp \
    ../firmware/src/laprf_usb.cpp test/test_sim.cpp -o "$out/test_sim"
"$CXX" "${flags[@]}" -I test/fake_receiver test/fake_receiver/program_begin.cpp modem/src/main.cpp modem/src/follow_mode.cpp modem/src/sx1280_rx.cpp \
    test/fake_receiver/program_end.cpp test/fake_receiver/receiver_board.cpp common/modem_frame.cpp common/sim_frame.cpp common/sim_talk.cpp \
    common/elrs_air.cpp common/elrs_follow.cpp ../firmware/src/lora_air.cpp test/test_receiver.cpp -o "$out/test_receiver"
"$out/test_modem_frame"
"$out/test_base_link"
"$out/test_rough_bridge"
"$out/test_paired_link"
"$out/test_shared_air"
"$out/test_pairs"
"$out/test_ota_link"
"$out/test_self_update"
"$out/test_lap_copy"
"$out/test_erase_ahead"
"$out/test_goggles"
node --expose-internals test/test_goggles_page.mjs "$out/test_goggles_page"
"$out/test_radio_ear"
"$out/test_splits"
"$out/test_course"
"$out/test_rough_course"
"$out/test_rough_board"
"$out/test_silent_clients"
"$out/test_held_answers"
"$out/test_usb_stuck"
"$out/test_ncm_requests"
"$out/test_dongle_number"
"$out/test_kept"
"$out/test_voice_store"
"$out/test_elrs"
"$out/test_sim"
"$out/test_receiver"
python3 -B -m unittest discover -s test -p 'test_gate_bridge.py'
python3 -B test/test_mock.py
