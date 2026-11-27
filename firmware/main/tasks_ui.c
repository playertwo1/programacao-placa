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
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "persist.h"

#define MAX_TASKS 32
#define JSON_MAX  8192

typedef struct {
    uint32_t id;
    char uid[40];  // cabe UUID do app (36)
    char title[96];
    bool done;
    int64_t due_ts;
    int64_t updated_at;  // s Unix da ultima mudanca de conteudo (LWW)
    bool notified;
    uint8_t sync_flags;
    bool seen;  // so RAM: veio retida nesta conexao
} task_item_t;

static const char *TAG = "tasks";

static EXT_RAM_BSS_ATTR task_item_t s_tasks[MAX_TASKS];
static int s_count = 0;
static uint32_t s_next_id = 1;
static SemaphoreHandle_t s_lock;
static persist_debounce_t s_save_db;
static const persist_legacy_t k_legacy = { .ns = "tasks", .key = "list", .is_blob = false };
static volatile bool s_ui_dirty = false;

// Tarefas apagadas aqui e ainda nao avisadas ao broker (so em RAM).
static char s_tomb[16][40];
static int s_tomb_n = 0;

static void touch(task_item_t *t)
{
    t->updated_at = (int64_t)time(NULL);
    t->sync_flags &= ~TASK_SYNC_MQTT;  // PUBLISHED continua
}

static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_sub = NULL;
static lv_obj_t *s_list = NULL;

static void make_uid(char *out, size_t len)
{
    snprintf(out, len, "esp-%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
}

static void on_save_timer(void)
{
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
        if (s_tasks[i].updated_at > 0) cJSON_AddNumberToObject(it, "ua", (double)s_tasks[i].updated_at);
        if (s_tasks[i].notified) cJSON_AddNumberToObject(it, "not", 1);
        if (s_tasks[i].sync_flags) cJSON_AddNumberToObject(it, "sf", s_tasks[i].sync_flags);
        cJSON_AddStringToObject(it, "t", s_tasks[i].title);
        cJSON_AddItemToArray(arr, it);
    }
    cJSON *tb = cJSON_AddArrayToObject(root, "tomb");
    for (int i = 0; i < s_tomb_n; i++) cJSON_AddItemToArray(tb, cJSON_CreateString(s_tomb[i]));
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return;

    if (persist_save("tasks", json)) persist_drop_legacy(&k_legacy);
    else ESP_LOGW(TAG, "falha ao salvar tarefas");
    free(json);
}

static void schedule_save(void)
{
    persist_debounce_kick(&s_save_db);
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
    touch(&s_tasks[i]);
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
            cJSON *ua = cJSON_GetObjectItem(it, "ua");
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
                s_tasks[s_count].updated_at = cJSON_IsNumber(ua) ? (int64_t)ua->valuedouble : 0;
                s_tasks[s_count].notified = cJSON_IsNumber(ntf) && ntf->valueint != 0;
                s_tasks[s_count].sync_flags = cJSON_IsNumber(sf) ? (uint8_t)sf->valueint & (TASK_SYNC_MQTT | TASK_PUBLISHED) : 0;
                strlcpy(s_tasks[s_count].title, t, sizeof(s_tasks[s_count].title));
                s_count++;
            }
        }
    }
    cJSON *tb = cJSON_GetObjectItem(root, "tomb");
    int tn = cJSON_IsArray(tb) ? cJSON_GetArraySize(tb) : 0;
    for (int i = 0; i < tn && s_tomb_n < 16; i++) {
        const char *u = cJSON_GetStringValue(cJSON_GetArrayItem(tb, i));
        if (u && u[0]) strlcpy(s_tomb[s_tomb_n++], u, sizeof(s_tomb[0]));
    }
    cJSON_Delete(root);
}

void tasks_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    persist_debounce_init(&s_save_db, "tasks_save", on_save_timer);

    s_count = 0;
    s_next_id = 1;

    char *json = persist_load("tasks", JSON_MAX, &k_legacy);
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
    strlcpy(s_tasks[s_count].title, title, sizeof(s_tasks[s_count].title));
    touch(&s_tasks[s_count]);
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
        touch(&s_tasks[hit]);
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
            touch(&s_tasks[i]);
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
            touch(&s_tasks[i]);
            s_ui_dirty = true;
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool tasks_upsert_remote(const char *uid, const char *title, bool done, int64_t due_ts, int64_t updated_at)
{
    if (!s_lock || !uid || !uid[0] || !title || !title[0]) return false;
    while (*title == ' ') title++;
    if (!*title) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }
    if (idx >= 0) {
        task_item_t *t = &s_tasks[idx];
        if (updated_at <= t->updated_at) {  // empate ou mais velho: fica o local
            xSemaphoreGive(s_lock);
            return false;
        }
        strlcpy(t->title, title, sizeof(t->title));
        t->done = done;
        t->due_ts = due_ts > 0 ? due_ts : 0;
        if (done) t->notified = true;
        else if (t->due_ts > (int64_t)time(NULL)) t->notified = false;
    } else {
        if (s_count >= MAX_TASKS) {
            xSemaphoreGive(s_lock);
            return false;
        }
        task_item_t *t = &s_tasks[s_count++];
        t->id = s_next_id++;
        strlcpy(t->uid, uid, sizeof(t->uid));
        strlcpy(t->title, title, sizeof(t->title));
        t->done = done;
        t->due_ts = due_ts > 0 ? due_ts : 0;
        t->notified = done;
        idx = s_count - 1;
    }
    s_tasks[idx].updated_at = updated_at;
    s_tasks[idx].sync_flags = TASK_SYNC_MQTT | TASK_PUBLISHED;  // veio do broker: nao devolve o eco
    s_tasks[idx].seen = true;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
    return true;
}

bool tasks_delete_remote(const char *uid)
{
    if (!s_lock || !uid || !uid[0]) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            memmove(&s_tasks[i], &s_tasks[i + 1], (size_t)(s_count - i - 1) * sizeof(task_item_t));
            s_count--;
            s_ui_dirty = true;
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool tasks_pop_unsynced_json(char *uid, size_t ulen, char *json, size_t jlen)
{
    if (!s_lock || !uid || !json) return false;
    bool ok = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        task_item_t *t = &s_tasks[i];
        if (t->sync_flags & TASK_SYNC_MQTT) continue;
        if (t->updated_at <= 0) t->updated_at = (int64_t)time(NULL);  // tarefa antiga, sem carimbo
        cJSON *env = cJSON_CreateObject();
        cJSON_AddNumberToObject(env, "contract_version", 1);
        cJSON_AddStringToObject(env, "entity_type", "todo");
        cJSON_AddStringToObject(env, "entity_id", t->uid);
        cJSON_AddStringToObject(env, "origin_role", "esp32");
        cJSON_AddNumberToObject(env, "updated_at", (double)t->updated_at);
        cJSON *pl = cJSON_AddObjectToObject(env, "payload");
        cJSON_AddStringToObject(pl, "id", t->uid);
        cJSON_AddStringToObject(pl, "text", t->title);
        cJSON_AddBoolToObject(pl, "done", t->done);
        if (t->due_ts > 0) cJSON_AddNumberToObject(pl, "due_ts", (double)t->due_ts);
        char *out = cJSON_PrintUnformatted(env);
        cJSON_Delete(env);
        if (out && strlen(out) < jlen) {
            strlcpy(json, out, jlen);
            strlcpy(uid, t->uid, ulen);
            t->sync_flags |= TASK_SYNC_MQTT;  // quem falhar o envio chama tasks_mark_unsynced
            ok = true;
        }
        free(out);
        break;
    }
    xSemaphoreGive(s_lock);
    return ok;
}

void tasks_mark_unsynced(const char *uid)
{
    if (!s_lock || !uid) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            s_tasks[i].sync_flags &= ~TASK_SYNC_MQTT;
            break;
        }
    }
    xSemaphoreGive(s_lock);
}

int tasks_unsynced_count(bool mark_all)
{
    if (!s_lock) return 0;
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (mark_all) s_tasks[i].sync_flags &= ~TASK_SYNC_MQTT;
        if (!(s_tasks[i].sync_flags & TASK_SYNC_MQTT)) n++;
    }
    xSemaphoreGive(s_lock);
    return n;
}

bool tasks_peek_tombstone(char *uid, size_t len)
{
    if (!s_lock || !uid) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_tomb_n > 0) {
        strlcpy(uid, s_tomb[s_tomb_n - 1], len);
        hit = true;
    }
    xSemaphoreGive(s_lock);
    return hit;
}

void tasks_tombstone_done(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_tomb_n > 0) s_tomb_n--;
    xSemaphoreGive(s_lock);
    schedule_save();
}

// Chamado ao receber a retida de tarefas/<uid>: vale como "ainda existe no broker".
void tasks_mark_seen(const char *uid)
{
    if (!s_lock || !uid) return;
    bool chg = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            s_tasks[i].seen = true;
            if (!(s_tasks[i].sync_flags & TASK_PUBLISHED)) {
                s_tasks[i].sync_flags |= TASK_PUBLISHED;
                chg = true;
            }
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (chg) schedule_save();
}

void tasks_mark_published(const char *uid)
{
    if (!s_lock || !uid) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            s_tasks[i].sync_flags |= TASK_PUBLISHED;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    schedule_save();
}

void tasks_clear_seen(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) s_tasks[i].seen = false;
    xSemaphoreGive(s_lock);
}

// Ja publicada/recebida antes e sem retida nesta conexao = apagada em outro aparelho.
int tasks_prune_unseen(void)
{
    if (!s_lock) return 0;
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    // Trava: se nenhuma retida chegou, ou se sumiria mais da metade da lista (e mais de 3),
    // o mais provável é o broker ter perdido as retidas, não apagamentos reais.
    // Nesse caso não apaga nada e republica as tarefas para restaurar o estado no broker.
    int cand = 0, seen = 0;
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].seen) seen++;
        else if (s_tasks[i].sync_flags & TASK_PUBLISHED) cand++;
    }
    if (cand > 0 && (seen == 0 || (cand > 3 && cand * 2 > s_count))) {
        for (int i = 0; i < s_count; i++) {
            if (!s_tasks[i].seen) s_tasks[i].sync_flags &= (uint8_t)~TASK_SYNC_MQTT;
        }
        xSemaphoreGive(s_lock);
        ESP_LOGW(TAG, "limpeza cancelada: %d sem retida e %d vistas de %d; republicando", cand, seen, s_count);
        return 0;
    }
    for (int i = 0; i < s_count;) {
        if ((s_tasks[i].sync_flags & TASK_PUBLISHED) && !s_tasks[i].seen) {
            memmove(&s_tasks[i], &s_tasks[i + 1], (size_t)(s_count - i - 1) * sizeof(task_item_t));
            s_count--;
            n++;
        } else {
            i++;
        }
    }
    if (n) s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    if (n) schedule_save();
    return n;
}

int tasks_tombstone_count(void) { return s_tomb_n; }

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
    for (int i = 0; i < s_count && s_tomb_n < 16; i++) {
        strlcpy(s_tomb[s_tomb_n++], s_tasks[i].uid, sizeof(s_tomb[0]));
    }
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
