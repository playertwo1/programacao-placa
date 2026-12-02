#pragma once
#include <stdint.h>
#include "esp_err.h"
typedef struct sim_touch *esp_lcd_touch_handle_t;
typedef struct { uint16_t x, y, strength; uint8_t track_id; } esp_lcd_touch_point_data_t;
static inline esp_err_t esp_lcd_touch_read_data(esp_lcd_touch_handle_t t) { (void)t; return ESP_OK; }
static inline esp_err_t esp_lcd_touch_get_data(esp_lcd_touch_handle_t t, esp_lcd_touch_point_data_t *p, uint8_t *n, uint8_t max) { (void)t; (void)p; (void)max; *n = 0; return ESP_OK; }
