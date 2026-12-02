#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
#include "esp_err.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "esp_lv_adapter_input.h"
#define BSP_LCD_H_RES 480
#define BSP_LCD_V_RES 480
#define BSP_SD_MOUNT_POINT "/sdcard"
typedef enum { BSP_DISPLAY_ROTATE_0, BSP_DISPLAY_ROTATE_90, BSP_DISPLAY_ROTATE_180, BSP_DISPLAY_ROTATE_270 } bsp_display_rotation_t;
#define ESP_LV_ADAPTER_ROTATE_0 0
#define ESP_LV_ADAPTER_TEAR_AVOID_MODE_NONE 0
#define ESP_LV_ADAPTER_DEFAULT_CONFIG() {0}
typedef struct { int tick_period_ms; int task_stack_size; bool stack_in_psram; } sim_lv_adapter_cfg_t;
typedef struct { unsigned swap_xy : 1, mirror_x : 1, mirror_y : 1; } sim_touch_flags_t;
typedef struct {
    sim_lv_adapter_cfg_t lv_adapter_cfg;
    int rotation;
    int tear_avoid_mode;
    sim_touch_flags_t touch_flags;
} bsp_display_cfg_t;
#ifdef __cplusplus
extern "C" {
#endif
lv_display_t *bsp_display_start_with_config(const bsp_display_cfg_t *c);
lv_indev_t *bsp_display_get_input_dev(void);
bool bsp_display_lock(int32_t timeout_ms);
void bsp_display_unlock(void);
esp_err_t bsp_display_brightness_set(int percent);
void bsp_display_rotation_set(bsp_display_rotation_t r);
i2c_master_bus_handle_t bsp_i2c_get_handle(void);
esp_err_t esp_lv_adapter_lock(int32_t timeout_ms);
void esp_lv_adapter_unlock(void);
#ifdef __cplusplus
}
#endif
