#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TASK_SYNC_LUMEN (1u << 0)
#define TASK_SYNC_BLE   (1u << 1)

void tasks_init(void);
int tasks_pending_count(void);
int tasks_total_count(void);
bool tasks_add(const char *title);
bool tasks_add_timed(const char *title, int64_t due_ts);
bool tasks_complete_match(const char *query, char *matched_title, size_t len);
bool tasks_poll_due(int64_t now_ts, uint32_t *out_id, char *out_title, size_t len,
                    int64_t *out_due_ts, bool *out_missed);
bool tasks_snooze(uint32_t id, int snooze_sec);
bool tasks_complete_id(uint32_t id);
bool tasks_upsert_remote(const char *uid, const char *title, bool done, int64_t due_ts, uint8_t origin_flag);
int tasks_collect_sync_json(uint8_t flag, char *buf, size_t len, int max_items, bool only_unsynced);
void tasks_mark_synced(const char *uid, uint8_t flag);
void tasks_format_for_prompt(char *buf, size_t len);
int tasks_dump_lines(char *buf, size_t len);
void tasks_clear_all(void);

void tasks_ui_open(void);
void tasks_ui_close(void);
bool tasks_ui_is_open(void);
void tasks_ui_refresh_if_dirty(void);
