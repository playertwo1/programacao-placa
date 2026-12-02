#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t StackType_t;
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS 1
#define pdFAIL 0
#define portMAX_DELAY 0xFFFFFFFFu
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define portTICK_PERIOD_MS 1
#define tskNO_AFFINITY 0x7FFFFFFF
typedef struct { int dummy; } portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED {0}
#define taskENTER_CRITICAL(m) sim_critical_enter()
#define taskEXIT_CRITICAL(m) sim_critical_exit()
#define portENTER_CRITICAL(m) sim_critical_enter()
#define portEXIT_CRITICAL(m) sim_critical_exit()
#ifdef __cplusplus
extern "C" {
#endif
void sim_critical_enter(void);
void sim_critical_exit(void);
#ifdef __cplusplus
}
#endif
