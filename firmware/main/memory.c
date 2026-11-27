#include "memory.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "sdcard_store.h"

#define NVS_NS  "memory"
#define NVS_KEY "list"

static const char *TAG = "memory";

static EXT_RAM_BSS_ATTR char s_items[MEMORY_MAX_ITEMS][MEMORY_ITEM_MAX];
static int s_mem_count = 0;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_save_timer;

static void on_save_timer(void *arg)
{
    (void)arg;
    cJSON *arr = cJSON_CreateArray();
    if (!arr) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_mem_count; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(s_items[i]));
    }
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (!json) return;

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY, json);
        nvs_commit(h);
        nvs_close(h);
    }
    sdcard_store_save_json("memory", json);
    free(json);
}

static void schedule_save(void)
{
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 80000);
    }
}

void memory_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "mem_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }

    s_mem_count = 0;
    char *json = NULL;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = 0;
        if (nvs_get_str(h, NVS_KEY, NULL, &len) == ESP_OK && len > 1 && len < 4096) {
            json = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
            if (json && nvs_get_str(h, NVS_KEY, json, &len) != ESP_OK) {
                free(json);
                json = NULL;
            }
        }
        nvs_close(h);
    }
    if (!json) {
        char *sd = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
        if (sd && sdcard_store_load_json("memory", sd, 4096)) json = sd;
        else free(sd);
    }
    if (json) {
        cJSON *arr = cJSON_Parse(json);
        if (cJSON_IsArray(arr)) {
            int n = cJSON_GetArraySize(arr);
            for (int i = 0; i < n && s_mem_count < MEMORY_MAX_ITEMS; i++) {
                const char *s = cJSON_GetStringValue(cJSON_GetArrayItem(arr, i));
                if (s && s[0]) {
                    strlcpy(s_items[s_mem_count++], s, MEMORY_ITEM_MAX);
                }
            }
        }
        cJSON_Delete(arr);
        free(json);
    }
    ESP_LOGI(TAG, "memorias carregadas: %d", s_mem_count);
}

const char *persona_card_for(int char_idx)
{
    switch (char_idx) {
    case 1:
        return "Você é Sprout, companheiro curioso, leve e encorajador da mesa do usuário (estilo Segunda Mente). "
               "Ajuda a tirar ideias e tarefas do papel com energia tranquila e objetiva.";
    case 2:
        return "Você é Peach, companheiro gentil, atento e prático da mesa do usuário (estilo Segunda Mente). "
               "Cuida das prioridades do dia com clareza calorosa e simples.";
    case 3:
        return "Você é Nimbus, companheiro sereno, observador e conciso da mesa do usuário (estilo Segunda Mente). "
               "Prefere respostas enxutas, calmas e precisas.";
    case 0:
    default:
        return "Você é Mochi, companheiro calmo, acolhedor e direto da mesa do usuário (estilo Segunda Mente). "
               "Organiza ideias sem pressa e fala sem enrolação.";
    }
}

int memory_count(void)
{
    if (!s_lock) return s_mem_count;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int c = s_mem_count;
    xSemaphoreGive(s_lock);
    return c;
}

static void drop_oldest_locked(void)
{
    if (s_mem_count <= 0) return;
    if (s_mem_count > 1) {
        memmove(s_items[0], s_items[1], (size_t)(s_mem_count - 1) * MEMORY_ITEM_MAX);
    }
    s_mem_count--;
}

bool memory_add(const char *summary)
{
    if (!summary || !summary[0] || !s_lock) return false;
    while (*summary == ' ' || *summary == '\n' || *summary == '\r') summary++;
    if (!*summary) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    while (s_mem_count >= MEMORY_MAX_ITEMS) {
        drop_oldest_locked();
        ESP_LOGI(TAG, "limite de itens atingido: resumo antigo removido, total=%d", s_mem_count);
    }
    strlcpy(s_items[s_mem_count], summary, MEMORY_ITEM_MAX);
    s_mem_count++;

    // Garante tambem que o contexto total nao ultrapasse MEMORY_CTX_MAX.
    for (;;) {
        size_t total_chars = 0;
        for (int i = 0; i < s_mem_count; i++) total_chars += strlen(s_items[i]) + 3;
        if (total_chars <= MEMORY_CTX_MAX - 16 || s_mem_count <= 1) break;
        drop_oldest_locked();
        ESP_LOGI(TAG, "limite de tamanho atingido: resumo antigo removido, total=%d", s_mem_count);
    }
    xSemaphoreGive(s_lock);
    schedule_save();
    return true;
}

void memory_format_for_prompt(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    buf[0] = '\0';
    if (!s_lock) return;

    size_t cap = len < MEMORY_CTX_MAX ? len : MEMORY_CTX_MAX;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_mem_count == 0) {
        strlcpy(buf, "Nenhuma.", cap);
        xSemaphoreGive(s_lock);
        return;
    }
    int start = 0;
    for (;;) {
        size_t need = 1;
        for (int i = start; i < s_mem_count; i++) need += strlen(s_items[i]) + 3;
        if (need <= cap || start >= s_mem_count - 1) break;
        start++;
    }
    size_t pos = 0;
    for (int i = start; i < s_mem_count && pos + 4 < cap; i++) {
        int n = snprintf(buf + pos, cap - pos, "%s- %s", pos ? "\n" : "", s_items[i]);
        if (n <= 0 || (size_t)n >= cap - pos) break;
        pos += (size_t)n;
    }
    xSemaphoreGive(s_lock);
}

int memory_dump_lines(char *buf, size_t len)
{
    if (!buf || len == 0) return 0;
    buf[0] = '\0';
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t pos = 0;
    for (int i = 0; i < s_mem_count && pos + 8 < len; i++) {
        int n = snprintf(buf + pos, len - pos, "!MEM %d %s\n", i + 1, s_items[i]);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    int c = s_mem_count;
    xSemaphoreGive(s_lock);
    return c;
}

void memory_clear_all(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_mem_count = 0;
    xSemaphoreGive(s_lock);
    schedule_save();
}
