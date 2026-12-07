cmake_minimum_required(VERSION 3.20)
project(simulador_firmware LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(RAIZ ${CMAKE_CURRENT_LIST_DIR}/../..)
set(FW ${RAIZ}/firmware/main)
set(CORE ${RAIZ}/firmware/components/bento_core)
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
# Núcleo comum (bento_core) e partes do produto (main), como no firmware.
set(CORE_C ui_common.c nav.c settings_ui.c tasks_ui.c alarms.c descanso_eco.c notif_ui.c util.c produto.c troca.c)
set(MAIN_C main.c extras.c memory.c wifi_ui.c produto_ganchos.c)
if(NOT "${PRODUTO}" STREQUAL "trabalho")
    list(APPEND CORE_C agenda_ui.c)
    list(APPEND MAIN_C hub.c clawd.c clawd_quadros.c historico_agentes.c)
endif()
if(NOT "${PRODUTO}" STREQUAL "programacao")
    list(APPEND MAIN_C orbit.c orbit_json.c orbit_resp.c trabalho_ui.c trabalho_msg.c trabalho_agenda.c trabalho_revisar.c)
endif()
list(TRANSFORM CORE_C PREPEND ${CORE}/)
list(TRANSFORM MAIN_C PREPEND ${FW}/)
set(FIRMWARE_C ${CORE_C} ${MAIN_C})


add_executable(simulador
    src/sim_main.c src/sim_rtos.c src/sim_stubs.c src/sim_fixtures.c
    ${FIRMWARE_C}
    ${CORE}/bento/bento_ui.cpp
    ${CORE}/fonts/font_inter_20.c ${CORE}/fonts/font_inter_24.c
    ${CORE}/fonts/font_inter_36.c ${CORE}/fonts/font_inter_80.c
    ${RAIZ}/firmware/managed_components/espressif__cjson/cJSON/cJSON.c)
target_include_directories(simulador PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/compat ${FW} ${CORE} ${CORE}/fonts ${CORE}/bento
    ${RAIZ}/firmware/managed_components/espressif__cjson/cJSON)
# O app_main do firmware vira firmware_app_main; o main() é do simulador.
set_source_files_properties(${FW}/main.c PROPERTIES COMPILE_DEFINITIONS "app_main=firmware_app_main")
target_compile_definitions(simulador PRIVATE SIMULADOR=1)
target_compile_options(simulador PRIVATE -include ${CMAKE_CURRENT_LIST_DIR}/compat/sdkconfig.h
    -Wno-unused-function -Wno-unused-variable -Wno-format-truncation -Wno-stringop-truncation)
# -DPRODUTO=trabalho ou programacao compila o main.c como o respectivo alvo do firmware (F0.2).
if("${PRODUTO}" STREQUAL "trabalho")
    target_compile_definitions(simulador PRIVATE CONFIG_APP_TRABALHO=1 CONFIG_APP_PRODUTO="trabalho")
elseif("${PRODUTO}" STREQUAL "programacao")
    target_compile_definitions(simulador PRIVATE CONFIG_APP_PROGRAMACAO=1 CONFIG_APP_PRODUTO="programacao")
endif()
target_link_libraries(simulador PRIVATE lvgl PkgConfig::SDL2 z)
