#pragma once
#include <stdint.h>
#include "esp_err.h"
static inline esp_err_t esp_vfs_fat_info(const char *p, uint64_t *t, uint64_t *f) { (void)p; *t = 0; *f = 0; return ESP_OK; }
