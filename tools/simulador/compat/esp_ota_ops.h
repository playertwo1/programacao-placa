#pragma once
#include "esp_app_desc.h"
#include "esp_err.h"
#include "esp_partition.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    ESP_OTA_IMG_NEW = 0,
    ESP_OTA_IMG_PENDING_VERIFY = 1,
    ESP_OTA_IMG_VALID = 2,
    ESP_OTA_IMG_INVALID = 3,
    ESP_OTA_IMG_ABORTED = 4,
    ESP_OTA_IMG_UNDEFINED = 0xFFFFFFFFu,
} esp_ota_img_states_t;

const esp_partition_t *esp_ota_get_running_partition(void);
esp_err_t esp_ota_get_partition_description(const esp_partition_t *partition, esp_app_desc_t *app_desc);
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *partition);
esp_err_t esp_ota_get_state_partition(const esp_partition_t *partition, esp_ota_img_states_t *ota_state);
esp_err_t esp_ota_mark_app_valid_cancel_rollback(void);
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot(void);

// Hooks de teste no simulador.
void sim_ota_reset(void);
void sim_ota_set_modo(int modo); // 0=OK, 1=slot invalido, 2=produto errado, 3=slot ausente, 4=pending_verify
int sim_ota_reinicios(void);
int sim_ota_boot_subtipo(void);
int sim_ota_validados(void);
int sim_ota_rollbacks(void);
#ifdef __cplusplus
}
#endif
