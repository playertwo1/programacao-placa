#pragma once
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void ble_bridge_start(void);
void ble_bridge_tick_lvgl(void);
void ble_bridge_pause_for_ap(bool pause);

bool ble_bridge_is_advertising(void);
bool ble_bridge_is_paired(void);

bool ble_bridge_process_json(const char *json, char *reply, size_t rlen);

void ble_notif_ui_open(void);
void ble_notif_ui_close(void);
bool ble_notif_ui_is_open(void);
void ble_notif_set_preview(void);

bool ble_bridge_run_self_test(char *report, size_t len);

#ifdef __cplusplus
}
#endif
