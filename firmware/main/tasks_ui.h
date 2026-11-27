#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void tasks_init(void);
int tasks_pending_count(void);
int tasks_total_count(void);
bool tasks_add(const char *title);
bool tasks_complete_match(const char *query, char *matched_title, size_t len);
void tasks_format_for_prompt(char *buf, size_t len);
int tasks_dump_lines(char *buf, size_t len);
void tasks_clear_all(void);

void tasks_ui_open(void);
void tasks_ui_close(void);
bool tasks_ui_is_open(void);
void tasks_ui_refresh_if_dirty(void);
