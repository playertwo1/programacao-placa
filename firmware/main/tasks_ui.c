#include "tasks_ui.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "nvs.h"
#include "sdcard_store.h"

#define MAX_TASKS 32
#define NVS_NS    "tasks"
#define NVS_KEY   "list"

typedef struct {
    uint32_t id;
    char uid[24];
    char title[96];
    bool done;
    int64_t due_ts;
    bool notified;
    uint8_t sync_flags;
} task_item_t;

static const char *TAG = "tasks";

static EXT_RAM_BSS_ATTR task_item_t s_tasks[MAX_TASKS];
static int s_count = 0;
static uint32_t s_next_id = 1;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_save_timer;
static volatile bool s_ui_dirty = false;

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_sub = NULL;
static lv_obj_t *s_list = NULL;

static void make_uid(char *out, size_t len)
{
    snprintf(out, len, "esp-%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
}

static void on_save_timer(void *arg)
{
    (void)arg;
    cJSON *root = cJSON_CreateObject();
    if (!root) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_AddNumberToObject(root, "next", (double)s_next_id);
    cJSON *arr = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < s_count; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "i", (double)s_tasks[i].id);
        cJSON_AddStringToObject(it, "u", s_tasks[i].uid);
        cJSON_AddNumberToObject(it, "d", s_tasks[i].done ? 1 : 0);
        if (s_tasks[i].due_ts > 0) cJSON_AddNumberToObject(it, "due", (double)s_tasks[i].due_ts);
        if (s_tasks[i].notified) cJSON_AddNumberToObject(it, "not", 1);
        if (s_tasks[i].sync_flags) cJSON_AddNumberToObject(it, "sf", s_tasks[i].sync_flags);
        cJSON_AddStringToObject(it, "t", s_tasks[i].title);
        cJSON_AddItemToArray(arr, it);
    }
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return;

    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_str(h, NVS_KEY, json);
        nvs_commit(h);
        nvs_close(h);
    }
    sdcard_store_save_json("tasks", json);
    free(json);
}

static void schedule_save(void)
{
    if (s_save_timer) {
        (void)esp_timer_stop(s_save_timer);
        esp_timer_start_once(s_save_timer, 80000);
    }
}

static lv_obj_t *make_label(lv_obj_t *parent, const lv_font_t *font, uint32_t hex, const char *text)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(hex), 0);
    lv_label_set_text(l, text);
    return l;
}

static void update_subtitle(void)
{
    if (!s_sub) return;
    int pending = tasks_pending_count();
    if (pending == 0) {
        lv_label_set_text(s_sub, "Tudo em dia");
    } else if (pending == 1) {
        lv_label_set_text(s_sub, "1 pendente");
    } else {
        char buf[32];
        snprintf(buf, sizeof(buf), "%d pendentes", pending);
        lv_label_set_text(s_sub, buf);
    }
}

static void apply_row_state(lv_obj_t *box, lv_obj_t *check, lv_obj_t *lbl, bool done)
{
    if (done) {
        lv_obj_set_style_bg_color(box, lv_color_hex(0xE99A3D), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(0xE99A3D), 0);
        lv_label_set_text(check, LV_SYMBOL_OK);
        lv_obj_center(check);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xAAA6A0), 0);
    } else {
        lv_obj_set_style_bg_color(box, lv_color_black(), 0);
        lv_obj_set_style_border_color(box, lv_color_hex(0xAAA6A0), 0);
        lv_label_set_text(check, "");
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xF3EEE6), 0);
    }
}

static void on_back(lv_event_t *e)
{
    (void)e;
    tasks_ui_close();
}

static void on_row_click(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    bool done_now = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (i < 0 || i >= s_count) {
        xSemaphoreGive(s_lock);
        return;
    }
    s_tasks[i].done = !s_tasks[i].done;
    s_tasks[i].sync_flags = 0;
    done_now = s_tasks[i].done;
    xSemaphoreGive(s_lock);
    schedule_save();

    lv_obj_t *row = lv_event_get_current_target(e);
    lv_obj_t *box = lv_obj_get_child(row, 0);
    lv_obj_t *check = lv_obj_get_child(box, 0);
    lv_obj_t *lbl = lv_obj_get_child(row, 1);
    apply_row_state(box, check, lbl, done_now);
    update_subtitle();
}

static void load_tasks_json(const char *json, bool *need_save)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return;
    cJSON *nxt = cJSON_GetObjectItem(root, "next");
    if (cJSON_IsNumber(nxt) && nxt->valuedouble >= 1) {
        s_next_id = (uint32_t)nxt->valuedouble;
    }
    cJSON *arr = cJSON_GetObjectItem(root, "items");
    if (cJSON_IsArray(arr)) {
        int n = cJSON_GetArraySize(arr);
        for (int i = 0; i < n && s_count < MAX_TASKS; i++) {
            cJSON *it = cJSON_GetArrayItem(arr, i);
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(it, "t"));
            const char *uid = cJSON_GetStringValue(cJSON_GetObjectItem(it, "u"));
            cJSON *d = cJSON_GetObjectItem(it, "d");
            cJSON *id = cJSON_GetObjectItem(it, "i");
            cJSON *due = cJSON_GetObjectItem(it, "due");
            cJSON *ntf = cJSON_GetObjectItem(it, "not");
            cJSON *sf = cJSON_GetObjectItem(it, "sf");
            if (t && t[0]) {
                uint32_t tid = (cJSON_IsNumber(id) && id->valuedouble >= 1)
                                   ? (uint32_t)id->valuedouble
                                   : s_next_id++;
                if (tid >= s_next_id) s_next_id = tid + 1;
                s_tasks[s_count].id = tid;
                if (uid && uid[0]) {
                    strlcpy(s_tasks[s_count].uid, uid, sizeof(s_tasks[s_count].uid));
                } else {
                    make_uid(s_tasks[s_count].uid, sizeof(s_tasks[s_count].uid));
                    *need_save = true;
                }
                s_tasks[s_count].done = cJSON_IsNumber(d) && d->valueint != 0;
                s_tasks[s_count].due_ts = (cJSON_IsNumber(due) && due->valuedouble > 0)
                                              ? (int64_t)due->valuedouble : 0;
                s_tasks[s_count].notified = cJSON_IsNumber(ntf) && ntf->valueint != 0;
                s_tasks[s_count].sync_flags = cJSON_IsNumber(sf) ? (uint8_t)sf->valueint : 0;
                strlcpy(s_tasks[s_count].title, t, sizeof(s_tasks[s_count].title));
                s_count++;
            }
        }
    }
    cJSON_Delete(root);
}

void tasks_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    if (!s_save_timer) {
        const esp_timer_create_args_t args = {
            .callback = on_save_timer,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "tasks_save",
            .skip_unhandled_events = false,
        };
        esp_timer_create(&args, &s_save_timer);
    }

    s_count = 0;
    s_next_id = 1;

    char *json = NULL;
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = 0;
        if (nvs_get_str(h, NVS_KEY, NULL, &len) == ESP_OK && len > 1 && len < 8192) {
            json = heap_caps_malloc(len, MALLOC_CAP_SPIRAM);
            if (json && nvs_get_str(h, NVS_KEY, json, &len) != ESP_OK) {
                free(json);
                json = NULL;
            }
        }
        nvs_close(h);
    }
    if (!json) {
        char *sd = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM);
        if (sd && sdcard_store_load_json("tasks", sd, 8192)) json = sd;
        else free(sd);
    }
    bool need_save = false;
    if (json) {
        load_tasks_json(json, &need_save);
        free(json);
    }
    if (need_save) schedule_save();
    ESP_LOGI(TAG, "tarefas carregadas: %d (pendentes %d)", s_count, tasks_pending_count());
}

int tasks_pending_count(void)
{
    if (!s_lock) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int pending = 0;
    for (int i = 0; i < s_count; i++) {
        if (!s_tasks[i].done) pending++;
    }
    xSemaphoreGive(s_lock);
    return pending;
}

int tasks_total_count(void)
{
    if (!s_lock) return s_count;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int tot = s_count;
    xSemaphoreGive(s_lock);
    return tot;
}

bool tasks_add_timed(const char *title, int64_t due_ts)
{
    if (!title || !title[0] || !s_lock) return false;
    while (*title == ' ') title++;
    if (!*title) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count >= MAX_TASKS) {
        xSemaphoreGive(s_lock);
        return false;
    }
    s_tasks[s_count].id = s_next_id++;
    make_uid(s_tasks[s_count].uid, sizeof(s_tasks[s_count].uid));
    s_tasks[s_count].done = false;
    s_tasks[s_count].due_ts = due_ts > 0 ? due_ts : 0;
    s_tasks[s_count].notified = false;
    s_tasks[s_count].sync_flags = 0;
    strlcpy(s_tasks[s_count].title, title, sizeof(s_tasks[s_count].title));
    s_count++;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
    return true;
}

bool tasks_add(const char *title)
{
    return tasks_add_timed(title, 0);
}

static void normalize_pt(const char *in, char *out, size_t out_sz)
{
    size_t j = 0;
    bool prev_sp = true;
    for (size_t i = 0; in[i] && j + 1 < out_sz; i++) {
        unsigned char c = (unsigned char)in[i];
        char ch = 0;
        if (c == 0xC3 && in[i + 1]) {
            unsigned char n = (unsigned char)in[++i];
            if ((n >= 0xA0 && n <= 0xA5) || (n >= 0x80 && n <= 0x85)) ch = 'a';
            else if (n == 0xA7 || n == 0x87) ch = 'c';
            else if ((n >= 0xA8 && n <= 0xAB) || (n >= 0x88 && n <= 0x8B)) ch = 'e';
            else if ((n >= 0xAC && n <= 0xAF) || (n >= 0x8C && n <= 0x8F)) ch = 'i';
            else if ((n >= 0xB2 && n <= 0xB6) || (n >= 0x92 && n <= 0x96)) ch = 'o';
            else if ((n >= 0xB9 && n <= 0xBC) || (n >= 0x99 && n <= 0x9C)) ch = 'u';
        } else if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            if (!prev_sp) {
                out[j++] = ' ';
                prev_sp = true;
            }
            continue;
        } else {
            ch = (char)tolower(c);
        }
        if (ch) {
            out[j++] = ch;
            prev_sp = false;
        }
    }
    if (j > 0 && out[j - 1] == ' ') j--;
    out[j] = '\0';
}

static bool is_digits_only(const char *s)
{
    if (!s || !*s) return false;
    for (; *s; s++) {
        if (*s < '0' || *s > '9') return false;
    }
    return true;
}

bool tasks_complete_match(const char *query, char *matched_title, size_t len)
{
    if (matched_title && len > 0) matched_title[0] = '\0';
    if (!query || !query[0] || !s_lock) return false;

    char qnorm[96];
    normalize_pt(query, qnorm, sizeof(qnorm));
    if (!qnorm[0]) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int hit = -1;
    if (is_digits_only(qnorm)) {
        int idx = atoi(qnorm) - 1;
        if (idx >= 0 && idx < s_count) hit = idx;
    }
    if (hit < 0) {
        char tnorm[96];
        for (int pass = 0; pass < 2 && hit < 0; pass++) {
            for (int i = 0; i < s_count; i++) {
                if (pass == 0 && s_tasks[i].done) continue;
                normalize_pt(s_tasks[i].title, tnorm, sizeof(tnorm));
                if (strstr(tnorm, qnorm) != NULL) {
                    hit = i;
                    break;
                }
            }
        }
    }
    if (hit >= 0) {
        s_tasks[hit].done = true;
        s_tasks[hit].sync_flags = 0;
        if (matched_title && len > 0) strlcpy(matched_title, s_tasks[hit].title, len);
        s_ui_dirty = true;
    }
    xSemaphoreGive(s_lock);
    if (hit >= 0) schedule_save();
    return hit >= 0;
}

static void format_hhmm(int64_t ts, char *out, size_t len)
{
    time_t t = (time_t)ts;
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, len, "%02d:%02d", tm.tm_hour, tm.tm_min);
}

bool tasks_poll_due(int64_t now_ts, uint32_t *out_id, char *out_title, size_t len,
                    int64_t *out_due_ts, bool *out_missed)
{
    if (now_ts <= 1700000000 || !s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (!s_tasks[i].done && s_tasks[i].due_ts > 0 && !s_tasks[i].notified &&
            s_tasks[i].due_ts <= now_ts) {
            s_tasks[i].notified = true;
            if (out_id) *out_id = s_tasks[i].id;
            if (out_title && len > 0) strlcpy(out_title, s_tasks[i].title, len);
            if (out_due_ts) *out_due_ts = s_tasks[i].due_ts;
            if (out_missed) *out_missed = (now_ts - s_tasks[i].due_ts) > 90;
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool tasks_snooze(uint32_t id, int snooze_sec)
{
    if (!s_lock || snooze_sec <= 0) return false;
    bool hit = false;
    int64_t next_ts = (int64_t)time(NULL) + snooze_sec;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id == id) {
            s_tasks[i].due_ts = next_ts;
            s_tasks[i].notified = false;
            s_tasks[i].done = false;
            s_tasks[i].sync_flags = 0;
            s_ui_dirty = true;
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool tasks_complete_id(uint32_t id)
{
    if (!s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id == id) {
            s_tasks[i].done = true;
            s_tasks[i].notified = true;
            s_tasks[i].sync_flags = 0;
            s_ui_dirty = true;
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool tasks_upsert_remote(const char *uid, const char *title, bool done, int64_t due_ts, uint8_t origin_flag)
{
    if (!s_lock || !title || !title[0]) return false;
    while (*title == ' ') title++;
    if (!*title) return false;

    char norm_new[96];
    normalize_pt(title, norm_new, sizeof(norm_new));

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    if (uid && uid[0]) {
        for (int i = 0; i < s_count; i++) {
            if (strcmp(s_tasks[i].uid, uid) == 0) {
                idx = i;
                break;
            }
        }
    }
    if (idx < 0 && norm_new[0]) {
        char norm_cur[96];
        for (int i = 0; i < s_count; i++) {
            normalize_pt(s_tasks[i].title, norm_cur, sizeof(norm_cur));
            if (strcmp(norm_cur, norm_new) == 0) {
                idx = i;
                break;
            }
        }
    }

    if (idx >= 0) {
        if (uid && uid[0] && strncmp(s_tasks[idx].uid, "esp-", 4) == 0 && strcmp(s_tasks[idx].uid, uid) != 0) {
            strlcpy(s_tasks[idx].uid, uid, sizeof(s_tasks[idx].uid));
        }
        strlcpy(s_tasks[idx].title, title, sizeof(s_tasks[idx].title));
        s_tasks[idx].done = done;
        if (due_ts > 0) s_tasks[idx].due_ts = due_ts;
        if (done) s_tasks[idx].notified = true;
        s_tasks[idx].sync_flags |= origin_flag;
        s_ui_dirty = true;
        xSemaphoreGive(s_lock);
        schedule_save();
        return true;
    }

    if (s_count >= MAX_TASKS) {
        xSemaphoreGive(s_lock);
        return false;
    }
    s_tasks[s_count].id = s_next_id++;
    if (uid && uid[0]) strlcpy(s_tasks[s_count].uid, uid, sizeof(s_tasks[s_count].uid));
    else make_uid(s_tasks[s_count].uid, sizeof(s_tasks[s_count].uid));
    strlcpy(s_tasks[s_count].title, title, sizeof(s_tasks[s_count].title));
    s_tasks[s_count].done = done;
    s_tasks[s_count].due_ts = due_ts > 0 ? due_ts : 0;
    s_tasks[s_count].notified = done;
    s_tasks[s_count].sync_flags = origin_flag;
    s_count++;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
    return true;
}

int tasks_collect_sync_json(uint8_t flag, char *buf, size_t len, int max_items, bool only_unsynced)
{
    if (!buf || len < 4) return 0;
    buf[0] = '\0';
    if (!s_lock || max_items <= 0) {
        strlcpy(buf, "[]", len);
        return 0;
    }

    cJSON *arr = cJSON_CreateArray();
    if (!arr) return 0;
    int added = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count && added < max_items; i++) {
        if (only_unsynced && (s_tasks[i].sync_flags & flag)) continue;
        cJSON *env = cJSON_CreateObject();
        cJSON_AddNumberToObject(env, "contract_version", 1);
        cJSON_AddStringToObject(env, "entity_type", "todo");
        cJSON_AddStringToObject(env, "entity_id", s_tasks[i].uid);
        cJSON_AddStringToObject(env, "origin_role", "esp32");
        cJSON_AddNumberToObject(env, "updated_at", (double)time(NULL));
        cJSON *pl = cJSON_AddObjectToObject(env, "payload");
        cJSON_AddStringToObject(pl, "id", s_tasks[i].uid);
        cJSON_AddStringToObject(pl, "text", s_tasks[i].title);
        cJSON_AddBoolToObject(pl, "done", s_tasks[i].done);
        if (s_tasks[i].due_ts > 0) cJSON_AddNumberToObject(pl, "due_ts", (double)s_tasks[i].due_ts);
        cJSON_AddItemToArray(arr, env);
        added++;
    }
    xSemaphoreGive(s_lock);

    char *out = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    if (out) {
        strlcpy(buf, out, len);
        free(out);
    } else {
        strlcpy(buf, "[]", len);
        added = 0;
    }
    return added;
}

void tasks_mark_synced(const char *uid, uint8_t flag)
{
    if (!s_lock || !uid || !uid[0]) return;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            if ((s_tasks[i].sync_flags & flag) == 0) {
                s_tasks[i].sync_flags |= flag;
                hit = true;
            }
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
}

void tasks_format_for_prompt(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    buf[0] = '\0';
    if (!s_lock) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count == 0) {
        strlcpy(buf, "Nenhuma tarefa cadastrada.", len);
        xSemaphoreGive(s_lock);
        return;
    }
    size_t pos = 0;
    for (int i = 0; i < s_count && pos + 16 < len; i++) {
        char hm[12] = "";
        if (s_tasks[i].due_ts > 0) {
            char tstr[8];
            format_hhmm(s_tasks[i].due_ts, tstr, sizeof(tstr));
            snprintf(hm, sizeof(hm), "%s · ", tstr);
        }
        int n = snprintf(buf + pos, len - pos, "%s%d. [%c] %s%s",
                         pos ? "\n" : "", i + 1,
                         s_tasks[i].done ? 'x' : ' ', hm, s_tasks[i].title);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    xSemaphoreGive(s_lock);
}

int tasks_dump_lines(char *buf, size_t len)
{
    if (!buf || len == 0) return 0;
    buf[0] = '\0';
    if (!s_lock) return 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t pos = 0;
    for (int i = 0; i < s_count && pos + 16 < len; i++) {
        char hm[16] = "";
        if (s_tasks[i].due_ts > 0) {
            char tstr[8];
            format_hhmm(s_tasks[i].due_ts, tstr, sizeof(tstr));
            snprintf(hm, sizeof(hm), "%s · ", tstr);
        }
        int n = snprintf(buf + pos, len - pos, "!TASK %lu %d %s%s\n",
                         (unsigned long)s_tasks[i].id,
                         s_tasks[i].done ? 1 : 0, hm, s_tasks[i].title);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    int tot = s_count;
    xSemaphoreGive(s_lock);
    return tot;
}

void tasks_clear_all(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_count = 0;
    s_next_id = 1;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
}

void tasks_ui_open(void)
{
    if (s_panel) return;

    s_panel = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_panel);
    lv_obj_set_size(s_panel, 480, 480);
    lv_obj_set_style_bg_color(s_panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_panel, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_panel, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(s_panel, &font_inter_36, 0xF3EEE6, "Tarefas");
    lv_obj_set_pos(title, 28, 18);

    s_sub = make_label(s_panel, &font_inter_20, 0xAAA6A0, "");
    lv_obj_set_pos(s_sub, 28, 64);
    update_subtitle();

    lv_obj_t *back = lv_button_create(s_panel);
    lv_obj_set_size(back, 116, 52);
    lv_obj_align(back, LV_ALIGN_TOP_RIGHT, -20, 20);
    lv_obj_set_style_bg_color(back, lv_color_hex(0x1C1B19), 0);
    lv_obj_set_style_bg_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(back, 1, 0);
    lv_obj_set_style_border_color(back, lv_color_hex(0x33312E), 0);
    lv_obj_set_style_border_opa(back, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(back, 26, 0);
    lv_obj_set_style_shadow_width(back, 0, 0);
    lv_obj_add_event_cb(back, on_back, LV_EVENT_CLICKED, NULL);
    lv_obj_t *back_lbl = make_label(back, &font_inter_20, 0xE99A3D, "Voltar");
    lv_obj_center(back_lbl);

    s_list = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_size(s_list, 436, 364);
    lv_obj_set_pos(s_list, 22, 102);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_list, 0, 0);

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = s_count;
    if (n == 0) {
        xSemaphoreGive(s_lock);
        lv_obj_set_flex_align(s_list, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *e1 = make_label(s_list, &font_inter_24, 0xF3EEE6, "Nenhuma tarefa pendente");
        lv_obj_set_style_pad_bottom(e1, 8, 0);
        make_label(s_list, &font_inter_20, 0xAAA6A0, "Diga: anota comprar leite");
        return;
    }

    for (int i = 0; i < n; i++) {
        char title_copy[120];
        bool done_copy = s_tasks[i].done;
        if (s_tasks[i].due_ts > 0) {
            char hm[8];
            format_hhmm(s_tasks[i].due_ts, hm, sizeof(hm));
            snprintf(title_copy, sizeof(title_copy), "%s · %s", hm, s_tasks[i].title);
        } else {
            strlcpy(title_copy, s_tasks[i].title, sizeof(title_copy));
        }
        xSemaphoreGive(s_lock);

        lv_obj_t *row = lv_obj_create(s_list);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, 432, LV_SIZE_CONTENT);
        lv_obj_set_style_min_height(row, 74, 0);
        lv_obj_set_style_pad_top(row, 14, 0);
        lv_obj_set_style_pad_bottom(row, 14, 0);
        lv_obj_set_style_pad_left(row, 8, 0);
        lv_obj_set_style_pad_right(row, 8, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
        lv_obj_set_style_border_width(row, 1, LV_PART_MAIN);
        lv_obj_set_style_border_color(row, lv_color_hex(0x33312E), LV_PART_MAIN);
        lv_obj_set_style_border_opa(row, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_border_side(row, LV_BORDER_SIDE_BOTTOM, LV_PART_MAIN);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, 14, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_event_cb(row, on_row_click, LV_EVENT_CLICKED, (void *)(intptr_t)i);

        lv_obj_t *box = lv_obj_create(row);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 24, 24);
        lv_obj_set_style_radius(box, 6, 0);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_border_opa(box, LV_OPA_COVER, 0);
        lv_obj_remove_flag(box, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t *check = lv_label_create(box);
        lv_obj_set_style_text_font(check, &font_inter_20, 0);
        lv_obj_set_style_text_color(check, lv_color_black(), 0);

        lv_obj_t *lbl = make_label(row, &font_inter_24, 0xF3EEE6, title_copy);
        lv_obj_set_width(lbl, 370);
        lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_WRAP);

        apply_row_state(box, check, lbl, done_copy);
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    xSemaphoreGive(s_lock);
}

void tasks_ui_close(void)
{
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_sub = NULL;
    s_list = NULL;
}

bool tasks_ui_is_open(void)
{
    return s_panel != NULL;
}

void tasks_ui_refresh_if_dirty(void)
{
    if (!s_ui_dirty) return;
    s_ui_dirty = false;
    if (s_panel) {
        tasks_ui_close();
        tasks_ui_open();
    }
}
