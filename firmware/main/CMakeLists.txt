set(fontes_dev "")
if(CONFIG_APP_DEV_TOOLS)
    list(APPEND fontes_dev "harness.c")
endif()

idf_component_register(
    SRCS "main.c" "ui_common.c" "audio.c" "battery.c" "net.c" "ai.c" "wifi_ui.c" "tasks_ui.c" "memory.c" "alarms.c" "weather.c" "portal.c" "sdcard_store.c" "hub.c" "extras.c" "notif_ui.c" "settings_ui.c" ${fontes_dev} "persist.c" "http_util.c" "util.c" "crypto_box.c" "mqtt_link.c" "nav.c" "agenda_ui.c" "descanso_eco.c" "orbit.c" "trabalho_ui.c" "habitat.c" "casa_ui.c" "historico_agentes.c" "lv_mem_psram.c"
         "fonts/font_inter_20.c" "fonts/font_inter_24.c"
         "fonts/font_inter_36.c" "fonts/font_inter_80.c"
         "bento/bento_ui.cpp"
    INCLUDE_DIRS "." "fonts" "bento"
    PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_driver_i2c
                  esp_driver_usb_serial_jtag fatfs wear_levelling sdmmc esp_http_client esp_http_server esp-tls mbedtls esp_timer mqtt esp_app_format)

# O LVGL (outro componente) chama o alocador definido em lv_mem_psram.c; sem -u o linker
# nao puxa esse objeto da libmain e o link falha.
foreach(sym lv_mem_init lv_mem_deinit lv_malloc_core lv_realloc_core lv_free_core
            lv_mem_add_pool lv_mem_remove_pool lv_mem_monitor_core lv_mem_test_core)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ${sym}")
endforeach()
