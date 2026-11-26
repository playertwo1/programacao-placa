idf_component_register(
    SRCS "main.c" "audio.c" "battery.c" "net.c" "ai.c" "wifi_ui.c" "harness.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_driver_i2c
                  esp_driver_usb_serial_jtag fatfs sdmmc esp_http_client esp-tls mbedtls esp_timer)
