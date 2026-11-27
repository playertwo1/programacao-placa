#include "memory.h"
#include <ctype.h>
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

#define NVS_NS        "memory"
#define NVS_KEY       "list"
#define NVS_KEY_TURNS "turns"
#define NVS_KEY_TBLOB "turns_v2"

static const char *TAG = "memory";

static EXT_RAM_BSS_ATTR char s_items[MEMORY_MAX_ITEMS][MEMORY_ITEM_MAX];
static int s_mem_count = 0;
static EXT_RAM_BSS_ATTR memory_turn_t s_turns[MEMORY_RECENT_TURNS];
static int s_turn_count = 0;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_save_timer;

static void on_save_timer(void *arg)
{
    (void)arg;
    cJSON *arr = cJSON_CreateArray();
    cJSON *tarr = cJSON_CreateArray();
    if (!arr || !tarr) {
        cJSON_Delete(arr);
        cJSON_Delete(tarr);
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_mem_count; i++) {
        cJSON_AddItemToArray(arr, cJSON_CreateString(s_items[i]));
    }
    for (int i = 0; i < s_turn_count; i++) {
        cJSON *obj = cJSON_CreateObject();
        cJSON_AddStringToObject(obj, "u", s_turns[i].user);
        cJSON_AddStringToObject(obj, "a", s_turns[i].assistant);
        cJSON_AddItemToArray(tarr, obj);
    }
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(arr);
    char *tjson = cJSON_PrintUnformatted(tarr);
    cJSON_Delete(arr);
    cJSON_Delete(tarr);

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (json) nvs_set_str(h, NVS_KEY, json);
        if (tjson) {
            size_t tsz = strlen(tjson) + 1;
            if (nvs_set_blob(h, NVS_KEY_TBLOB, tjson, tsz) != ESP_OK) {
                ESP_LOGW(TAG, "nvs_set_blob turns_v2 falhou (%u bytes)", (unsigned)tsz);
            }
        }
        nvs_commit(h);
        nvs_close(h);
    }
    if (json) {
        sdcard_store_save_json("memory", json);
        free(json);
    }
    if (tjson) {
        sdcard_store_save_json("turns", tjson);
        free(tjson);
    }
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
    s_turn_count = 0;
    char *json = NULL;
    char *tjson = NULL;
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
        size_t tlen = 0;
        if (nvs_get_blob(h, NVS_KEY_TBLOB, NULL, &tlen) == ESP_OK && tlen > 1 && tlen < 16384) {
            tjson = heap_caps_malloc(tlen, MALLOC_CAP_SPIRAM);
            if (tjson && nvs_get_blob(h, NVS_KEY_TBLOB, tjson, &tlen) != ESP_OK) {
                free(tjson);
                tjson = NULL;
            }
        } else if (nvs_get_str(h, NVS_KEY_TURNS, NULL, &tlen) == ESP_OK && tlen > 1 && tlen < 8192) {
            tjson = heap_caps_malloc(tlen, MALLOC_CAP_SPIRAM);
            if (tjson && nvs_get_str(h, NVS_KEY_TURNS, tjson, &tlen) != ESP_OK) {
                free(tjson);
                tjson = NULL;
            }
        }
        nvs_close(h);
    }
    if (!json) {
        char *sd = heap_caps_malloc(4096, MALLOC_CAP_SPIRAM);
        if (sd && sdcard_store_load_json("memory", sd, 4096)) json = sd;
        else free(sd);
    }
    if (!tjson) {
        char *sd = heap_caps_malloc(16384, MALLOC_CAP_SPIRAM);
        if (sd && sdcard_store_load_json("turns", sd, 16384)) tjson = sd;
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
    if (tjson) {
        cJSON *tarr = cJSON_Parse(tjson);
        if (cJSON_IsArray(tarr)) {
            int n = cJSON_GetArraySize(tarr);
            for (int i = 0; i < n && s_turn_count < MEMORY_RECENT_TURNS; i++) {
                cJSON *obj = cJSON_GetArrayItem(tarr, i);
                const char *u = cJSON_GetStringValue(cJSON_GetObjectItem(obj, "u"));
                const char *a = cJSON_GetStringValue(cJSON_GetObjectItem(obj, "a"));
                if (u && u[0] && a && a[0]) {
                    strlcpy(s_turns[s_turn_count].user, u, MEMORY_TURN_U_MAX);
                    strlcpy(s_turns[s_turn_count].assistant, a, MEMORY_TURN_A_MAX);
                    s_turn_count++;
                }
            }
        }
        cJSON_Delete(tarr);
        free(tjson);
    }
    ESP_LOGI(TAG, "memorias carregadas: %d, turnos recentes: %d", s_mem_count, s_turn_count);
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

int memory_search(const char *query, char *out, size_t out_len)
{
    if (!out || out_len == 0) return 0;
    out[0] = '\0';
    if (!query || !query[0]) return 0;

    int found = 0;
    size_t pos = 0;
    if (s_lock) {
        char qcopy[64];
        strlcpy(qcopy, query, sizeof(qcopy));
        const char *tok = strtok(qcopy, " \t\r\n,.;:?!");
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = s_mem_count - 1; i >= 0 && pos + 8 < out_len; i--) {
            if (!tok) break;
            bool match = false;
            for (const char *p = s_items[i]; *p && !match; p++) {
                size_t k = 0;
                while (tok[k] && p[k] &&
                       tolower((unsigned char)p[k]) == tolower((unsigned char)tok[k])) {
                    k++;
                }
                if (!tok[k]) match = true;
            }
            if (match) {
                int n = snprintf(out + pos, out_len - pos, "- %s\n", s_items[i]);
                if (n > 0 && (size_t)n < out_len - pos) {
                    pos += (size_t)n;
                    found++;
                }
            }
        }
        xSemaphoreGive(s_lock);
    }

    if (pos + 24 < out_len) {
        found += sdcard_store_search_turns(query, out + pos, out_len - pos);
    }
    return found;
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

void memory_add_turn(const char *user_text, const char *assistant_text)
{
    if (!user_text || !user_text[0] || !assistant_text || !assistant_text[0] || !s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_turn_count >= MEMORY_RECENT_TURNS) {
        memmove(&s_turns[0], &s_turns[1], (size_t)(MEMORY_RECENT_TURNS - 1) * sizeof(memory_turn_t));
        s_turn_count = MEMORY_RECENT_TURNS - 1;
    }
    strlcpy(s_turns[s_turn_count].user, user_text, MEMORY_TURN_U_MAX);
    strlcpy(s_turns[s_turn_count].assistant, assistant_text, MEMORY_TURN_A_MAX);
    s_turn_count++;
    xSemaphoreGive(s_lock);
    schedule_save();
}

int memory_get_recent_turns(memory_turn_t *out, int max_turns)
{
    if (!out || max_turns <= 0 || !s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_turn_count < max_turns ? s_turn_count : max_turns;
    int start = s_turn_count - n;
    for (int i = 0; i < n; i++) {
        out[i] = s_turns[start + i];
    }
    xSemaphoreGive(s_lock);
    return n;
}

void memory_clear_all(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_mem_count = 0;
    s_turn_count = 0;
    xSemaphoreGive(s_lock);
    schedule_save();
}
