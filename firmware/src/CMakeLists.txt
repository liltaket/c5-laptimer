set(C5MK_SOURCES "main.cpp" "dump.cpp" "radio.cpp" "meter.cpp" "frame.cpp" "link.cpp" "node.cpp" "node_core.cpp" "rh_usb.cpp")
if(C5MK_LAPRF_USB)
    list(APPEND C5MK_SOURCES "laprf_usb.cpp")
endif()
# C5 lap timer board: Ethernet, LapRF over TCP, charger, log.
if(C5MK_BOARD_C5LAPTIMER)
    list(APPEND C5MK_SOURCES "board_init.cpp" "boot_policy.cpp" "crashlog.cpp" "direct_dhcp.cpp" "spi_diag.cpp" "weblog.cpp" "eth.cpp" "netname.cpp" "laprf_tcp.cpp" "laprf_outbox.cpp" "power.cpp" "gps.cpp"
         "periph.cpp" "power_logic.cpp" "gps_nmea.cpp" "sx1281.cpp" "lora_packet.cpp" "lora.cpp" "hw_json.cpp" "hwapi.cpp")
    if(C5MK_LEDS)
        list(APPEND C5MK_SOURCES "leds.cpp" "signals.cpp")
    endif()
    if(C5MK_WEBUI)
        list(APPEND C5MK_SOURCES "webui.cpp")
    endif()
    set(C5MK_BOARD_REQUIRES esp_eth esp_netif esp_http_server lwip esp_driver_spi esp_driver_i2c esp_adc esp_driver_uart esp_driver_rmt esp_driver_ledc)
endif()

idf_component_register(
    SRCS ${C5MK_SOURCES}
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_phy nvs_flash esp_event esp_timer heap esp_driver_usb_serial_jtag esp_driver_uart
                  app_update esp_app_format mbedtls esp_driver_gpio ${C5MK_BOARD_REQUIRES})

# The web GUI page is gzipped into webui_page.h by tools/webui_header.py
# (a PlatformIO pre script) and served by webui.cpp.

if(C5MK_EXTERNAL_ANTENNA)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_EXTERNAL_ANTENNA=1)
endif()

if(C5MK_LAPRF_USB)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_LAPRF_USB=1)
endif()
if(DEFINED C5MK_LAPRF_STARTUP_MHZ)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_LAPRF_STARTUP_MHZ=${C5MK_LAPRF_STARTUP_MHZ})
endif()
if(DEFINED C5MK_LAPRF_STARTUP_THRESHOLD)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_LAPRF_STARTUP_THRESHOLD=${C5MK_LAPRF_STARTUP_THRESHOLD})
endif()
if(C5MK_BOARD_C5LAPTIMER)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_BOARD_C5LAPTIMER=1)
    # spi_diag.cpp: log why a W5500 transfer failed. crashlog.cpp: why the
    # last run crashed.
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=spi_device_polling_transmit"
                          "-Wl,--wrap=esp_panic_handler")
endif()
if(C5MK_BOARD_C5LAPTIMER)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_LEDS=$<BOOL:${C5MK_LEDS}> C5MK_WEBUI=$<BOOL:${C5MK_WEBUI}>)
endif()
if(C5MK_LAPRF_TCP)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_LAPRF_TCP=1)
endif()
if(C5MK_LAPRF_LIVETIME)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE C5MK_LAPRF_LIVETIME=1)
endif()

# Per-board FPVGate link pins (platformio.ini board_build.cmake_extra_args);
# PlatformIO's build_flags don't reach these sources in an ESP-IDF build.
foreach(pin NODE_UART_TX_PIN NODE_UART_RX_PIN)
    if(DEFINED ${pin})
        target_compile_definitions(${COMPONENT_LIB} PRIVATE ${pin}=${${pin}})
    endif()
endforeach()
