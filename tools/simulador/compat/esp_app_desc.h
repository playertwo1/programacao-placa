#pragma once
#include <stdint.h>
#define ESP_APP_DESC_MAGIC_WORD 0xABCD5432u
typedef struct {
    uint32_t magic_word;
    char version[32];
    char project_name[32];
    char date[16];
    char time[16];
} esp_app_desc_t;
const esp_app_desc_t *esp_app_get_description(void);
