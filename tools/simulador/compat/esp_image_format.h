#pragma once
#include "esp_err.h"
#include "esp_partition.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    ESP_IMAGE_VERIFY = 0,
} esp_image_verify_mode_t;

typedef struct {
    uint32_t image_len;
} esp_image_metadata_t;

esp_err_t esp_image_verify(esp_image_verify_mode_t mode, const esp_partition_pos_t *part,
                           esp_image_metadata_t *data);
#ifdef __cplusplus
}
#endif
