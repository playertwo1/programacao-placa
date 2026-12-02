cmake_minimum_required(VERSION 3.20)
project(simulador_firmware LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(RAIZ ${CMAKE_CURRENT_LIST_DIR}/../..)
set(FW ${RAIZ}/firmware/main)
set(LVGL_SOURCE_DIR ${RAIZ}/firmware/managed_components/lvgl__lvgl)

set(LV_BUILD_CONF_PATH ${CMAKE_CURRENT_LIST_DIR}/lv_conf.h CACHE PATH "" FORCE)
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_USE_THORVG_INTERNAL OFF CACHE BOOL "" FORCE)

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
add_subdirectory(${LVGL_SOURCE_DIR} ${CMAKE_BINARY_DIR}/lvgl)
target_link_libraries(lvgl PUBLIC PkgConfig::SDL2)

# Telas e lógica reais do firmware.
set(FIRMWARE_C
    main.c ui_common.c nav.c settings_ui.c tasks_ui.c alarms.c agenda_ui.c hub.c
    descanso_eco.c orbit.c trabalho_ui.c habitat.c casa_ui.c notif_ui.c historico_agentes.c extras.c memory.c util.c wifi_ui.c)
list(TRANSFORM FIRMWARE_C PREPEND ${FW}/)

add_executable(simulador
    src/sim_main.c src/sim_rtos.c src/sim_stubs.c src/sim_fixtures.c
    ${FIRMWARE_C}
    ${FW}/bento/bento_ui.cpp
    ${FW}/fonts/font_inter_20.c ${FW}/fonts/font_inter_24.c
    ${FW}/fonts/font_inter_36.c ${FW}/fonts/font_inter_80.c
    ${RAIZ}/firmware/managed_components/espressif__cjson/cJSON/cJSON.c)
target_include_directories(simulador PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/compat ${FW} ${FW}/fonts ${FW}/bento
    ${RAIZ}/firmware/managed_components/espressif__cjson/cJSON)
# O app_main do firmware vira firmware_app_main; o main() é do simulador.
set_source_files_properties(${FW}/main.c PROPERTIES COMPILE_DEFINITIONS "app_main=firmware_app_main")
target_compile_options(simulador PRIVATE -include ${CMAKE_CURRENT_LIST_DIR}/compat/sdkconfig.h
    -Wno-unused-function -Wno-unused-variable -Wno-format-truncation -Wno-stringop-truncation)
# -DPRODUTO=trabalho compila o main.c como o alvo trabalho do firmware (F0.2): sem voz e com a tela Trabalho de início.
if("${PRODUTO}" STREQUAL "trabalho")
    target_compile_definitions(simulador PRIVATE CONFIG_APP_TRABALHO=1 CONFIG_APP_PRODUTO="trabalho")
endif()
target_link_libraries(simulador PRIVATE lvgl PkgConfig::SDL2)
