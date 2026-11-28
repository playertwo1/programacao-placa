#pragma once

#include "sdkconfig.h"
#include <stdbool.h>

typedef enum {
    UI_PREVIEW_NONE = 0,
    UI_PREVIEW_IDLE,
    UI_PREVIEW_LISTENING,
    UI_PREVIEW_THINKING,
    UI_PREVIEW_SPEAKING,
    UI_PREVIEW_ERR_WIFI,
    UI_PREVIEW_ERR_AI,
    UI_PREVIEW_ERR_LIMIT,
    UI_PREVIEW_TASK_ADDED,
    UI_PREVIEW_REMINDER,
} ui_preview_mode_t;

#ifdef CONFIG_APP_DEV_TOOLS
void ui_set_preview(ui_preview_mode_t mode);
#endif
bool ui_alert_active(void);
