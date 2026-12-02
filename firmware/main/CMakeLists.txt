set(fontes_dev "")
if(CONFIG_APP_DEV_TOOLS)
    list(APPEND fontes_dev "harness.c")
endif()

idf_component_register(
    SRCS "main.c" "ai.c" "wifi_ui.c" "memory.c" "weather.c" "portal.c" "hub.c" "extras.c" ${fontes_dev}
         "mqtt_link.c" "orbit.c" "trabalho_ui.c" "habitat.c" "casa_ui.c" "casa_artes.c" "casa_artes_dados.c"
         "historico_agentes.c" "lv_mem_psram.c" "produto_ganchos.c"
    INCLUDE_DIRS "."
    REQUIRES bento_core
    PRIV_REQUIRES nvs_flash esp_wifi esp_netif esp_event esp_driver_i2c
                  esp_driver_usb_serial_jtag fatfs wear_levelling sdmmc esp_http_client esp_http_server esp-tls mbedtls esp_timer mqtt esp_app_format espressif__zlib)

# O LVGL (outro componente) chama o alocador definido em lv_mem_psram.c; sem -u o linker
# nao puxa esse objeto da libmain e o link falha.
foreach(sym lv_mem_init lv_mem_deinit lv_malloc_core lv_realloc_core lv_free_core
            lv_mem_add_pool lv_mem_remove_pool lv_mem_monitor_core lv_mem_test_core)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-u ${sym}")
endforeach()
