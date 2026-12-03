# Núcleo comum dos dois firmwares (F0.1): tela e toque (BSP/LVGL), ui_common, relógio e rede, alarmes, tarefas,
# agenda, persistência, microSD, bateria, navegação, Configurações, descanso e áudio (bipe).
# Não conhece Habitat, Orbit, portal nem Wi-Fi do produto: o main registra o que o núcleo precisa (produto.h).
set(fontes_core "ui_common.c" "audio.c" "battery.c" "net.c" "tasks_ui.c" "alarms.c" "sdcard_store.c" "notif_ui.c"
                "settings_ui.c" "persist.c" "http_util.c" "util.c" "crypto_box.c" "nav.c"
                "descanso_eco.c" "produto.c" "troca.c"
                "fonts/font_inter_20.c" "fonts/font_inter_24.c" "fonts/font_inter_36.c" "fonts/font_inter_80.c"
                "bento/bento_ui.cpp")
if(NOT CONFIG_APP_TRABALHO)
    list(APPEND fontes_core "agenda_ui.c")
endif()

idf_component_register(
    SRCS ${fontes_core}
    INCLUDE_DIRS "." "fonts" "bento"
    REQUIRES lvgl__lvgl espressif__cjson waveshare__esp32_s3_touch_amoled_2_16 esp_driver_i2c
    PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_driver_usb_serial_jtag fatfs wear_levelling sdmmc
                  esp_http_client esp-tls mbedtls esp_timer esp_app_format app_update bootloader_support esp_partition esp_hw_support)
