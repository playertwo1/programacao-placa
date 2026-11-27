#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

void alarms_init(void);
bool alarms_add(int hour, int min, uint8_t days_mask, const char *label);
bool alarms_remove_match(const char *query);
int alarms_count(void);
void alarms_format_for_prompt(char *buf, size_t len);
int alarms_dump_lines(char *buf, size_t len);
void alarms_clear_all(void);
bool alarms_poll_due(time_t now, uint32_t *out_id, char *out_label, size_t len,
                     char *out_repeat, size_t rep_len);
bool alarms_complete_id(uint32_t id);

void alarms_ui_open(void);
void alarms_ui_close(void);
bool alarms_ui_is_open(void);
