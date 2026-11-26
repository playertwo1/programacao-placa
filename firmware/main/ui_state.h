#pragma once

typedef enum {
    UI_PREVIEW_NONE = 0,
    UI_PREVIEW_IDLE,
    UI_PREVIEW_LISTENING,
    UI_PREVIEW_THINKING,
    UI_PREVIEW_SPEAKING,
    UI_PREVIEW_ERR_WIFI,
    UI_PREVIEW_ERR_AI,
    UI_PREVIEW_ERR_LIMIT,
} ui_preview_mode_t;

void ui_set_preview(ui_preview_mode_t mode);
