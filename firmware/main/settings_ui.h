#pragma once
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void settings_ui_init(void);
void settings_ui_open(void);
void settings_ui_close(void);
bool settings_ui_is_open(void);
int settings_get_brightness(void);

#ifdef __cplusplus
}
#endif
