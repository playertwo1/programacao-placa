#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

void sdcard_store_set_mounted(bool mounted, esp_err_t mount_err);
bool sdcard_is_mounted(void);

bool sdcard_store_save_json(const char *name, const char *json);
bool sdcard_store_load_json(const char *name, char *buf, size_t cap);
bool sdcard_store_append_turn(const char *persona, const char *heard, const char *answer);

void sdcard_ui_open(void);
void sdcard_ui_close(void);
bool sdcard_ui_is_open(void);

#ifdef __cplusplus
}
#endif
