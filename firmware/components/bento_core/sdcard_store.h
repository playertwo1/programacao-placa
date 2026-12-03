#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

bool sdcard_store_init(void);
bool sdcard_store_rescan(void);
bool sdcard_format_fat32(void);
bool sdcard_raw_read_sectors(uint32_t lba, uint32_t count, uint8_t *dst_dma);
void sdcard_raw_close(void);

bool sdcard_is_present(void);
bool sdcard_is_mounted(void);
bool sdcard_ocupado(void);
void sdcard_fechar_para_reinicio(void);
const char *sdcard_status_short(void);
void sdcard_get_probe_info(char *fs_out, size_t fs_len, char *name_out, size_t name_len, uint64_t *cap_mb_out);

bool sdcard_store_save_json(const char *name, const char *json);
bool sdcard_store_load_json(const char *name, char *buf, size_t cap);
bool sdcard_store_append_turn(const char *persona, const char *heard, const char *answer);
int sdcard_store_search_turns(const char *query, char *out, size_t out_len);

void sdcard_ui_open(void);
void sdcard_ui_close(void);
bool sdcard_ui_is_open(void);

#ifdef __cplusplus
}
#endif
