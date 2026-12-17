#pragma once
#ifndef LVGL_MOCK_ACTIVE
#include <stdint.h>

typedef struct lv_obj_t lv_obj_t;
typedef struct lv_font_t lv_font_t;
typedef int32_t lv_coord_t;
typedef uint32_t lv_color_t;
typedef uint8_t lv_align_t;
typedef struct lv_event_t lv_event_t;
typedef void (*lv_event_cb_t)(lv_event_t *e);
#endif
