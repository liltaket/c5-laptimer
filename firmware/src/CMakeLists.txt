idf_component_register(
    SRCS "main.cpp" "lend.cpp" "radio.cpp" "dump.cpp" "meter.cpp" "scan_core.cpp" "channel_finder.cpp" "who_flies.cpp" "detect.cpp" "auto_finder.cpp" "pass_shape.cpp" "detect_json.cpp" "timing.cpp" "rest.cpp" "saving.cpp"
         "laprf_usb.cpp" "laprf_outbox.cpp" "laprf_tcp.cpp" "webui.cpp"
         "board_init.cpp" "boot_policy.cpp" "crashlog.cpp" "direct_dhcp.cpp" "spi_diag.cpp" "weblog.cpp"
         "eth.cpp" "netname.cpp" "mdns.cpp" "mdns_socket.cpp" "power.cpp" "gps.cpp" "leds.cpp"
         "periph.cpp" "lap_store.cpp" "lap_saver.cpp" "lap_json.cpp" "lap_flash.cpp" "lap_log.cpp" "mode_record.cpp" "mode_saver.cpp" "mode_json.cpp" "mode_log.cpp" "power_logic.cpp" "gps_nmea.cpp" "gps_ubx.cpp" "sx1281.cpp" "lora_air.cpp" "lora_packet.cpp" "seal.cpp" "pairing.cpp" "pair_record.cpp" "keeper.cpp" "rng.cpp" "pair_esp.cpp" "pair_api.cpp" "web_handler.cpp" "gate_link.cpp" "timer_end.cpp" "lora.cpp" "hw_json.cpp"
         "hwapi.cpp" "ledlab.cpp" "signals.cpp" "daylight.cpp" "race.cpp" "race_json.cpp" "form.cpp" "wall_time.cpp" "ntp.cpp" "ntp_logic.cpp"
         "storage.cpp" "restart.cpp"
         "ota_proto.cpp" "ota_manifest.cpp" "ota_key.cpp" "ota_unpack.cpp" "ota_device.cpp" "ota_esp.cpp"
         "third_party/monocypher/monocypher.c" "third_party/monocypher/monocypher-ed25519.c"
    INCLUDE_DIRS "."
    LDFRAGMENTS "linker.lf"
    PRIV_REQUIRES esp_rom esp_wifi esp_phy nvs_flash esp_event esp_timer heap app_update esp_app_format
                  esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_tsens esp_driver_uart esp_driver_parlio
                  esp_driver_ledc esp_adc esp_eth esp_netif esp_http_server lwip)

# The web GUI page is gzipped into webui_page.h by tools/webui_header.py
# (a PlatformIO pre script) and served by webui.cpp.

# spi_diag.cpp: log why a W5500 transfer failed. crashlog.cpp: why the last
# run crashed.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=spi_device_polling_transmit"
                      "-Wl,--wrap=esp_panic_handler")

# ntp.cpp looks up one short name, and nothing else does: lwIP's own table, 4
# names of 256 bytes, would take 1 kB of the static data below the dump bank.
idf_component_get_property(lwip_lib lwip COMPONENT_LIB)
target_compile_definitions(${lwip_lib} PRIVATE DNS_TABLE_SIZE=1 DNS_MAX_NAME_LENGTH=32)

# The scan's code lies side by side in the flash, for the cache's sake.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--section-ordering-file=${CMAKE_CURRENT_SOURCE_DIR}/hot_code.ld")
