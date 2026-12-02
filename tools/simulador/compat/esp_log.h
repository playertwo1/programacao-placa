#pragma once
#include <stdio.h>
#ifdef __cplusplus
extern "C"
#endif
void sim_log(char nivel, const char *tag, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
#define ESP_LOGE(t, f, ...) sim_log('E', t, f, ##__VA_ARGS__)
#define ESP_LOGW(t, f, ...) sim_log('W', t, f, ##__VA_ARGS__)
#define ESP_LOGI(t, f, ...) sim_log('I', t, f, ##__VA_ARGS__)
#define ESP_LOGD(t, f, ...) ((void)0)
#define ESP_LOGV(t, f, ...) ((void)0)
#define esp_log_level_set(a, b) ((void)0)
