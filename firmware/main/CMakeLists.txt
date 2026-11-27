idf_component_register(
    SRCS "main.c" "audio.c" "battery.c" "net.c" "ai.c" "wifi_ui.c" "tasks_ui.c" "memory.c" "alarms.c" "weather.c" "portal.c" "sdcard_store.c" "hub.c" "extras.c" "ble_bridge.c" "settings_ui.c" "harness.c"
         "fonts/font_inter_20.c" "fonts/font_inter_24.c"
         "fonts/font_inter_36.c" "fonts/font_inter_80.c"
         "mochi/Animator.cpp" "mochi/Character.cpp" "mochi/Input.cpp"
         "mochi/Mascot.cpp" "mochi/Motion.cpp" "mochi/Renderer.cpp"
         "mochi/Surface.cpp" "mochi/mochi_ui.cpp"
    INCLUDE_DIRS "." "fonts" "mochi"
    PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_driver_i2c
                  esp_driver_usb_serial_jtag fatfs sdmmc esp_http_client esp_http_server esp-tls mbedtls esp_timer bt)
