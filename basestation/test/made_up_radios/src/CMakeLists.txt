idf_component_register(SRCS "main.cpp" "../../../common/radio_ear.cpp" INCLUDE_DIRS "." "../../../common"
                       REQUIRES esp_wifi esp_event esp_netif esp_timer esp_driver_gpio esp_driver_usb_serial_jtag)
