#pragma once
#include <stdbool.h>

void tasks_init(void);
int tasks_pending_count(void);
int tasks_total_count(void);
bool tasks_add(const char *title);
void tasks_ui_open(void);
void tasks_ui_close(void);
bool tasks_ui_is_open(void);
