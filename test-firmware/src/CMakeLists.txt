idf_component_register(
    SRCS "main.cpp" "leds_buzzer.cpp" "power.cpp" "gps.cpp" "eth.cpp" "lora.cpp" "sx1281.cpp" "rf58.cpp" "ota.cpp"
         "rf5800/radio.cpp" "rf5800/dump.cpp" "rf5800/meter.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES esp_wifi esp_phy nvs_flash esp_event esp_timer heap esp_netif esp_eth esp_http_server lwip app_update
                  spi_flash esp_adc esp_driver_gpio esp_driver_spi esp_driver_i2c esp_driver_uart esp_driver_rmt
                  esp_driver_ledc esp_driver_usb_serial_jtag vfs)
