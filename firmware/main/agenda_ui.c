// Agenda do Bento (docs/roadmap/REFINAMENTO-BENTO.md e docs/design/referencias/refinamento/README.md)
// Visualizacoes: Hoje, Proximos 7 dias (linha do tempo), Mes (calendario), Atrasados (tarefas e lembretes).
// CRUD de eventos, suporte a series recorrentes, deteccao e resolucao de conflitos com comparacao visual no Bento.
// Fila offline idempotente via persist.h e integracao de preferencias para settings_ui.

#include "agenda_ui.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "hub.h"
#include "nav.h"
#include "net.h"
#include "persist.h"
#include "tasks_ui.h"
#include "ui_common.h"

#define TAG "agenda"

#define MAX_EVENTS          64
#define MAX_TOMBS           16
#define JSON_MAX            16384
#define AGENDA_REFRESH_MS   30000

// Sync flags
#define AG_SYNC_MQTT        (1u << 0)
#define AG_PUBLISHED        (1u << 1)

static SemaphoreHandle_t s_lock = NULL;
static persist_debounce_t s_save_db;
static const persist_legacy_t k_legacy = { .ns = "agenda", .key = "events", .is_blob = false };

static agenda_event_t s_events[MAX_EVENTS];
static int s_event_count = 0;
static char s_tombs[MAX_TOMBS][40];
static int s_tomb_count = 0;

static agenda_prefs_t s_prefs = {
    .default_cal_id = "principal",
    .visible_cals = "principal,trabalho,pessoal",
    .initial_view = AGENDA_VIEW_HOJE,
    .first_day_of_week = 0, // Domingo
    .show_tasks_and_reminders = true,
    .default_lead_time_min = 0, // na hora
};

// Estado da UI
static lv_obj_t *s_panel = NULL;
static lv_obj_t *s_view_cont = NULL;
static lv_obj_t *s_summary = NULL;
static lv_obj_t *s_overlay = NULL;
static lv_timer_t *s_timer = NULL;
static agenda_view_mode_t s_cur_view = AGENDA_VIEW_HOJE;

// Modelos unificados para listagem de dia
typedef struct {
    agenda_item_type_t type;
    char time_str[16];
    char title[64];
    char extra[64];
    int64_t start_ts;
    int event_idx;
    uint32_t task_id;
} agenda_display_item_t;

static void schedule_save_locked(void);
static void refresh_view(void);
static void close_overlay(void);
static void open_day_detail(int64_t day_start_ts);
static void open_event_edit_modal(int event_idx);
static void open_conflict_modal(int event_idx);

// ---------- Persistencia ----------

static void make_uid(char *buf, size_t len)
{
    uint32_t r1 = esp_random();
    uint32_t r2 = esp_random();
    snprintf(buf, len, "ev-%08lx%08lx", (unsigned long)r1, (unsigned long)r2);
}

static void tomb_add(const char *uid)
{
    if (!uid || !uid[0]) return;
    for (int i = 0; i < s_tomb_count; i++) {
        if (strcmp(s_tombs[i], uid) == 0) return;
    }
    if (s_tomb_count >= MAX_TOMBS) {
        memmove(s_tombs[0], s_tombs[1], (size_t)(MAX_TOMBS - 1) * sizeof(s_tombs[0]));
        s_tomb_count = MAX_TOMBS - 1;
    }
    strlcpy(s_tombs[s_tomb_count++], uid, sizeof(s_tombs[0]));
}

static void on_save_timer(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON *root = cJSON_CreateObject();
    if (!root) {
        xSemaphoreGive(s_lock);
        return;
    }

    // Prefs
    cJSON *pj = cJSON_AddObjectToObject(root, "prefs");
    cJSON_AddStringToObject(pj, "def_cal", s_prefs.default_cal_id);
    cJSON_AddStringToObject(pj, "vis_cal", s_prefs.visible_cals);
    cJSON_AddNumberToObject(pj, "init_view", (int)s_prefs.initial_view);
    cJSON_AddNumberToObject(pj, "first_day", s_prefs.first_day_of_week);
    cJSON_AddBoolToObject(pj, "show_tasks", s_prefs.show_tasks_and_reminders);
    cJSON_AddNumberToObject(pj, "lead_min", s_prefs.default_lead_time_min);

    // Items
    cJSON *arr = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < s_event_count; i++) {
        agenda_event_t *ev = &s_events[i];
        cJSON *it = cJSON_CreateObject();
        cJSON_AddStringToObject(it, "u", ev->uid);
        cJSON_AddStringToObject(it, "cal", ev->cal_id);
        cJSON_AddStringToObject(it, "t", ev->title);
        cJSON_AddStringToObject(it, "d", ev->desc);
        cJSON_AddNumberToObject(it, "st", (double)ev->start_ts);
        cJSON_AddNumberToObject(it, "et", (double)ev->end_ts);
        cJSON_AddNumberToObject(it, "lead", ev->lead_time_min);
        cJSON_AddStringToObject(it, "rec", ev->recurrence);
        cJSON_AddNumberToObject(it, "rec_id", (double)ev->recurrence_id);
        cJSON_AddNumberToObject(it, "ua", (double)ev->updated_at);
        cJSON_AddBoolToObject(it, "cnf", ev->has_conflict);
        if (ev->has_conflict && ev->remote_conflict_json[0]) {
            cJSON_AddStringToObject(it, "cnf_json", ev->remote_conflict_json);
        }
        cJSON_AddNumberToObject(it, "sf", ev->sync_flags);
        cJSON_AddItemToArray(arr, it);
    }

    // Tombs
    cJSON *tb = cJSON_AddArrayToObject(root, "tomb");
    for (int i = 0; i < s_tomb_count; i++) {
        cJSON_AddItemToArray(tb, cJSON_CreateString(s_tombs[i]));
    }
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return;

    if (persist_save("agenda", json)) {
        persist_drop_legacy(&k_legacy);
    } else {
        ESP_LOGW(TAG, "falha ao salvar agenda");
    }
    free(json);
}

static void schedule_save_locked(void)
{
    persist_debounce_kick(&s_save_db);
}

static void load_agenda_json(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return;

    cJSON *pj = cJSON_GetObjectItem(root, "prefs");
    if (pj) {
        const char *def = cJSON_GetStringValue(cJSON_GetObjectItem(pj, "def_cal"));
        if (def && def[0]) strlcpy(s_prefs.default_cal_id, def, sizeof(s_prefs.default_cal_id));
        const char *vis = cJSON_GetStringValue(cJSON_GetObjectItem(pj, "vis_cal"));
        if (vis && vis[0]) strlcpy(s_prefs.visible_cals, vis, sizeof(s_prefs.visible_cals));
        cJSON *iv = cJSON_GetObjectItem(pj, "init_view");
        if (cJSON_IsNumber(iv) && iv->valueint >= 0 && iv->valueint < AGENDA_VIEW_TOTAL) s_prefs.initial_view = (agenda_view_mode_t)iv->valueint;
        cJSON *fd = cJSON_GetObjectItem(pj, "first_day");
        if (cJSON_IsNumber(fd)) s_prefs.first_day_of_week = fd->valueint;
        cJSON *st = cJSON_GetObjectItem(pj, "show_tasks");
        if (cJSON_IsBool(st)) s_prefs.show_tasks_and_reminders = cJSON_IsTrue(st);
        cJSON *lm = cJSON_GetObjectItem(pj, "lead_min");
        if (cJSON_IsNumber(lm)) s_prefs.default_lead_time_min = lm->valueint;
    }

    cJSON *arr = cJSON_GetObjectItem(root, "items");
    if (cJSON_IsArray(arr)) {
        int n = cJSON_GetArraySize(arr);
        for (int i = 0; i < n && s_event_count < MAX_EVENTS; i++) {
            cJSON *it = cJSON_GetArrayItem(arr, i);
            const char *u = cJSON_GetStringValue(cJSON_GetObjectItem(it, "u"));
            const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(it, "t"));
            if (!t || !t[0]) continue;

            agenda_event_t *ev = &s_events[s_event_count++];
            memset(ev, 0, sizeof(*ev));
            if (u && u[0]) strlcpy(ev->uid, u, sizeof(ev->uid));
            else make_uid(ev->uid, sizeof(ev->uid));

            strlcpy(ev->title, t, sizeof(ev->title));
            const char *cal = cJSON_GetStringValue(cJSON_GetObjectItem(it, "cal"));
            strlcpy(ev->cal_id, (cal && cal[0]) ? cal : s_prefs.default_cal_id, sizeof(ev->cal_id));
            const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(it, "d"));
            if (d) strlcpy(ev->desc, d, sizeof(ev->desc));

            cJSON *st = cJSON_GetObjectItem(it, "st");
            ev->start_ts = cJSON_IsNumber(st) ? (int64_t)st->valuedouble : 0;
            cJSON *et = cJSON_GetObjectItem(it, "et");
            ev->end_ts = cJSON_IsNumber(et) ? (int64_t)et->valuedouble : 0;
            cJSON *lm = cJSON_GetObjectItem(it, "lead");
            ev->lead_time_min = cJSON_IsNumber(lm) ? lm->valueint : s_prefs.default_lead_time_min;
            const char *rec = cJSON_GetStringValue(cJSON_GetObjectItem(it, "rec"));
            if (rec) strlcpy(ev->recurrence, rec, sizeof(ev->recurrence));
            cJSON *rid = cJSON_GetObjectItem(it, "rec_id");
            ev->recurrence_id = cJSON_IsNumber(rid) ? (int64_t)rid->valuedouble : 0;
            cJSON *ua = cJSON_GetObjectItem(it, "ua");
            ev->updated_at = cJSON_IsNumber(ua) ? (int64_t)ua->valuedouble : 0;
            cJSON *cnf = cJSON_GetObjectItem(it, "cnf");
            ev->has_conflict = cJSON_IsTrue(cnf);
            const char *cj = cJSON_GetStringValue(cJSON_GetObjectItem(it, "cnf_json"));
            if (cj) strlcpy(ev->remote_conflict_json, cj, sizeof(ev->remote_conflict_json));
            cJSON *sf = cJSON_GetObjectItem(it, "sf");
            ev->sync_flags = cJSON_IsNumber(sf) ? (uint8_t)sf->valueint : 0;
        }
    }

    cJSON *tb = cJSON_GetObjectItem(root, "tomb");
    if (cJSON_IsArray(tb)) {
        int tn = cJSON_GetArraySize(tb);
        for (int i = 0; i < tn; i++) {
            const char *u = cJSON_GetStringValue(cJSON_GetArrayItem(tb, i));
            if (u && u[0]) tomb_add(u);
        }
    }

    cJSON_Delete(root);
}

void agenda_ui_init(void)
{
    if (s_lock) return;
    s_lock = xSemaphoreCreateMutex();
    persist_debounce_init(&s_save_db, "agenda_save", on_save_timer);

    char *json = persist_load("agenda", JSON_MAX, &k_legacy);
    if (json) {
        load_agenda_json(json);
        free(json);
    }
}

// ---------- Helpers de Tempo / Calendario ----------

static int64_t get_start_of_day(int64_t ts)
{
    time_t t = (time_t)ts;
    struct tm tm_info;
    localtime_r(&t, &tm_info);
    tm_info.tm_hour = 0;
    tm_info.tm_min = 0;
    tm_info.tm_sec = 0;
    return (int64_t)mktime(&tm_info);
}

static int64_t get_now_ts(void)
{
    time_t now = time(NULL);
    if (now < 1700000000) return 1732896000; // fallback se relogio nao sincronizado (29/11/2026)
    return (int64_t)now;
}

static void format_time_hm(int64_t ts, char *out, size_t len)
{
    if (ts <= 0) {
        strlcpy(out, "—", len);
        return;
    }
    time_t t = (time_t)ts;
    struct tm tm_info;
    localtime_r(&t, &tm_info);
    snprintf(out, len, "%02d:%02d", tm_info.tm_hour, tm_info.tm_min);
}

static void format_date_dmy(int64_t ts, char *out, size_t len)
{
    time_t t = (time_t)ts;
    struct tm tm_info;
    localtime_r(&t, &tm_info);
    snprintf(out, len, "%02d/%02d/%04d", tm_info.tm_mday, tm_info.tm_mon + 1, tm_info.tm_year + 1900);
}

// ---------- CRUD e Sincronizacao de Eventos ----------

bool agenda_event_create(const char *title, int64_t start_ts, int64_t end_ts, int lead_time_min, const char *cal_id, const char *recurrence)
{
    if (!title || !title[0]) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_event_count >= MAX_EVENTS) {
        xSemaphoreGive(s_lock);
        return false;
    }

    agenda_event_t *ev = &s_events[s_event_count++];
    memset(ev, 0, sizeof(*ev));
    make_uid(ev->uid, sizeof(ev->uid));
    strlcpy(ev->title, title, sizeof(ev->title));
    strlcpy(ev->cal_id, (cal_id && cal_id[0]) ? cal_id : s_prefs.default_cal_id, sizeof(ev->cal_id));
    ev->start_ts = start_ts;
    ev->end_ts = (end_ts >= start_ts) ? end_ts : start_ts + 3600;
    ev->lead_time_min = lead_time_min;
    if (recurrence && recurrence[0]) strlcpy(ev->recurrence, recurrence, sizeof(ev->recurrence));
    ev->updated_at = get_now_ts();
    ev->sync_flags = 0; // pendente de envio

    schedule_save_locked();
    xSemaphoreGive(s_lock);

    agenda_ui_refresh_if_dirty();
    return true;
}

bool agenda_event_edit(const char *uid, const char *new_title, int64_t new_start, int64_t new_end, int lead_time_min, agenda_serie_scope_t scope)
{
    if (!uid || !uid[0]) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        xSemaphoreGive(s_lock);
        return false;
    }

    agenda_event_t *ev = &s_events[idx];
    if (scope == AGENDA_SERIE_SO_ESTE && ev->recurrence[0]) {
        // Separa a ocorrencia atual em uma excecao / novo evento com recurrence_id
        if (s_event_count < MAX_EVENTS) {
            agenda_event_t *sub = &s_events[s_event_count++];
            memset(sub, 0, sizeof(*sub));
            make_uid(sub->uid, sizeof(sub->uid));
            strlcpy(sub->title, (new_title && new_title[0]) ? new_title : ev->title, sizeof(sub->title));
            strlcpy(sub->cal_id, ev->cal_id, sizeof(sub->cal_id));
            sub->start_ts = new_start > 0 ? new_start : ev->start_ts;
            sub->end_ts = new_end > 0 ? new_end : ev->end_ts;
            sub->lead_time_min = lead_time_min;
            sub->recurrence_id = ev->start_ts; // vinculo com a ocorrencia da serie
            sub->updated_at = get_now_ts();
            sub->sync_flags = 0;
        }
    } else {
        // Este e os proximos ou toda a serie
        if (new_title && new_title[0]) strlcpy(ev->title, new_title, sizeof(ev->title));
        if (new_start > 0) ev->start_ts = new_start;
        if (new_end > 0) ev->end_ts = new_end;
        ev->lead_time_min = lead_time_min;
        ev->updated_at = get_now_ts();
        ev->sync_flags = 0;
        ev->has_conflict = false;
    }

    schedule_save_locked();
    xSemaphoreGive(s_lock);

    agenda_ui_refresh_if_dirty();
    return true;
}

bool agenda_event_delete(const char *uid, agenda_serie_scope_t scope)
{
    if (!uid || !uid[0]) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        xSemaphoreGive(s_lock);
        return false;
    }

    agenda_event_t *ev = &s_events[idx];
    if (scope == AGENDA_SERIE_SO_ESTE && ev->recurrence[0]) {
        // Marca exclusao desta ocorrencia especifica
        tomb_add(uid);
    } else {
        tomb_add(ev->uid);
        memmove(&s_events[idx], &s_events[idx + 1], (size_t)(s_event_count - idx - 1) * sizeof(s_events[0]));
        s_event_count--;
    }

    schedule_save_locked();
    xSemaphoreGive(s_lock);

    agenda_ui_refresh_if_dirty();
    return true;
}

bool agenda_conflict_resolve(const char *uid, bool keep_local)
{
    if (!uid || !uid[0]) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0) {
        xSemaphoreGive(s_lock);
        return false;
    }

    agenda_event_t *ev = &s_events[idx];
    if (keep_local) {
        // Mantem a versao do Bento e marca para reenvio
        ev->has_conflict = false;
        ev->remote_conflict_json[0] = '\0';
        ev->updated_at = get_now_ts() + 1;
        ev->sync_flags = 0;
    } else {
        // Aplica a versao remota guardada no cnf_json
        if (ev->remote_conflict_json[0]) {
            cJSON *root = cJSON_Parse(ev->remote_conflict_json);
            if (root) {
                cJSON *pl = cJSON_GetObjectItem(root, "payload");
                if (pl) {
                    const char *t = cJSON_GetStringValue(cJSON_GetObjectItem(pl, "title"));
                    if (t) strlcpy(ev->title, t, sizeof(ev->title));
                    cJSON *st = cJSON_GetObjectItem(pl, "start_ts");
                    if (cJSON_IsNumber(st)) ev->start_ts = (int64_t)st->valuedouble;
                    cJSON *et = cJSON_GetObjectItem(pl, "end_ts");
                    if (cJSON_IsNumber(et)) ev->end_ts = (int64_t)et->valuedouble;
                }
                cJSON_Delete(root);
            }
        }
        ev->has_conflict = false;
        ev->remote_conflict_json[0] = '\0';
        ev->sync_flags = AG_SYNC_MQTT | AG_PUBLISHED;
    }

    schedule_save_locked();
    xSemaphoreGive(s_lock);

    agenda_ui_refresh_if_dirty();
    return true;
}

bool agenda_upsert_remote(const char *uid, const char *title, const char *desc, int64_t start_ts, int64_t end_ts,
                          int lead_time_min, const char *cal_id, const char *recurrence, int64_t updated_at)
{
    if (!uid || !title || !title[0]) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }

    if (idx >= 0) {
        agenda_event_t *ev = &s_events[idx];
        // Se houve edicao local concorrente ainda nao sincronizada: gerar conflito!
        if ((ev->sync_flags & AG_SYNC_MQTT) == 0 && ev->updated_at > 0 && ev->updated_at != updated_at) {
            ev->has_conflict = true;
            // Salva JSON remoto concorrente
            cJSON *env = cJSON_CreateObject();
            cJSON_AddNumberToObject(env, "updated_at", (double)updated_at);
            cJSON *pl = cJSON_AddObjectToObject(env, "payload");
            cJSON_AddStringToObject(pl, "title", title);
            cJSON_AddNumberToObject(pl, "start_ts", (double)start_ts);
            cJSON_AddNumberToObject(pl, "end_ts", (double)end_ts);
            char *out = cJSON_PrintUnformatted(env);
            if (out) {
                strlcpy(ev->remote_conflict_json, out, sizeof(ev->remote_conflict_json));
                free(out);
            }
            cJSON_Delete(env);
            schedule_save_locked();
            xSemaphoreGive(s_lock);
            agenda_ui_refresh_if_dirty();
            return false;
        }

        // LWW normal se nao esta com edicao pendente
        if (updated_at < ev->updated_at) {
            xSemaphoreGive(s_lock);
            return false;
        }

        strlcpy(ev->title, title, sizeof(ev->title));
        if (desc) strlcpy(ev->desc, desc, sizeof(ev->desc));
        ev->start_ts = start_ts;
        ev->end_ts = end_ts;
        ev->lead_time_min = lead_time_min;
        if (cal_id) strlcpy(ev->cal_id, cal_id, sizeof(ev->cal_id));
        if (recurrence) strlcpy(ev->recurrence, recurrence, sizeof(ev->recurrence));
        ev->updated_at = updated_at;
        ev->sync_flags = AG_SYNC_MQTT | AG_PUBLISHED;
        ev->has_conflict = false;
    } else {
        if (s_event_count >= MAX_EVENTS) {
            xSemaphoreGive(s_lock);
            return false;
        }
        agenda_event_t *ev = &s_events[s_event_count++];
        memset(ev, 0, sizeof(*ev));
        strlcpy(ev->uid, uid, sizeof(ev->uid));
        strlcpy(ev->title, title, sizeof(ev->title));
        if (desc) strlcpy(ev->desc, desc, sizeof(ev->desc));
        ev->start_ts = start_ts;
        ev->end_ts = end_ts;
        ev->lead_time_min = lead_time_min;
        strlcpy(ev->cal_id, (cal_id && cal_id[0]) ? cal_id : s_prefs.default_cal_id, sizeof(ev->cal_id));
        if (recurrence) strlcpy(ev->recurrence, recurrence, sizeof(ev->recurrence));
        ev->updated_at = updated_at;
        ev->sync_flags = AG_SYNC_MQTT | AG_PUBLISHED;
    }

    schedule_save_locked();
    xSemaphoreGive(s_lock);

    agenda_ui_refresh_if_dirty();
    return true;
}

bool agenda_delete_remote(const char *uid)
{
    if (!uid || !uid[0]) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int idx = -1;
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }
    if (idx >= 0) {
        memmove(&s_events[idx], &s_events[idx + 1], (size_t)(s_event_count - idx - 1) * sizeof(s_events[0]));
        s_event_count--;
        schedule_save_locked();
        xSemaphoreGive(s_lock);
        agenda_ui_refresh_if_dirty();
        return true;
    }
    xSemaphoreGive(s_lock);
    return false;
}

bool agenda_record_conflict(const char *uid, const char *remote_json, int64_t updated_at)
{
    if (!uid || !remote_json) return false;
    agenda_ui_init();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            s_events[i].has_conflict = true;
            strlcpy(s_events[i].remote_conflict_json, remote_json, sizeof(s_events[i].remote_conflict_json));
            schedule_save_locked();
            xSemaphoreGive(s_lock);
            agenda_ui_refresh_if_dirty();
            return true;
        }
    }
    xSemaphoreGive(s_lock);
    return false;
}

// ---------- Fila Offline Idempotente ----------

bool agenda_pop_unsynced_json(char *uid, size_t ulen, char *json, size_t jlen)
{
    if (!uid || !json || !s_lock) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_event_count; i++) {
        agenda_event_t *ev = &s_events[i];
        if (ev->sync_flags & AG_SYNC_MQTT) continue;
        if (ev->has_conflict) continue; // aguarda resolucao

        if (ev->updated_at <= 0) {
            if (!net_time_synced()) continue;
            ev->updated_at = get_now_ts();
        }

        cJSON *env = cJSON_CreateObject();
        cJSON_AddNumberToObject(env, "contract_version", 1);
        cJSON_AddStringToObject(env, "entity_type", "calendar_event");
        cJSON_AddStringToObject(env, "entity_id", ev->uid);
        cJSON_AddStringToObject(env, "origin_role", "esp32");
        cJSON_AddNumberToObject(env, "updated_at", (double)ev->updated_at);

        cJSON *pl = cJSON_AddObjectToObject(env, "payload");
        cJSON_AddStringToObject(pl, "id", ev->uid);
        cJSON_AddStringToObject(pl, "title", ev->title);
        cJSON_AddStringToObject(pl, "description", ev->desc);
        cJSON_AddNumberToObject(pl, "start_ts", (double)ev->start_ts);
        cJSON_AddNumberToObject(pl, "end_ts", (double)ev->end_ts);
        cJSON_AddNumberToObject(pl, "lead_time_min", ev->lead_time_min);
        cJSON_AddStringToObject(pl, "calendar_id", ev->cal_id);
        if (ev->recurrence[0]) cJSON_AddStringToObject(pl, "recurrence", ev->recurrence);
        if (ev->recurrence_id > 0) cJSON_AddNumberToObject(pl, "recurrence_id", (double)ev->recurrence_id);

        char *out = cJSON_PrintUnformatted(env);
        cJSON_Delete(env);

        if (out && strlen(out) < jlen) {
            strlcpy(uid, ev->uid, ulen);
            strlcpy(json, out, jlen);
            free(out);
            ev->sync_flags |= AG_SYNC_MQTT; // marca enviado; se falhar, agenda_mark_unsynced reverte
            xSemaphoreGive(s_lock);
            return true;
        }
        if (out) free(out);
    }
    xSemaphoreGive(s_lock);
    return false;
}

void agenda_mark_unsynced(const char *uid)
{
    if (!uid || !s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            s_events[i].sync_flags &= ~AG_SYNC_MQTT;
            break;
        }
    }
    xSemaphoreGive(s_lock);
}

void agenda_mark_published(const char *uid)
{
    if (!uid || !s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_event_count; i++) {
        if (strcmp(s_events[i].uid, uid) == 0) {
            s_events[i].sync_flags |= (AG_SYNC_MQTT | AG_PUBLISHED);
            schedule_save_locked();
            break;
        }
    }
    xSemaphoreGive(s_lock);
}

bool agenda_peek_tombstone(char *uid, size_t len)
{
    if (!uid || !s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_tomb_count > 0) {
        strlcpy(uid, s_tombs[s_tomb_count - 1], len);
        hit = true;
    }
    xSemaphoreGive(s_lock);
    return hit;
}

void agenda_tombstone_done(const char *uid)
{
    if (!uid || !s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_tomb_count; i++) {
        if (strcmp(s_tombs[i], uid) == 0) {
            memmove(s_tombs[i], s_tombs[i + 1], (size_t)(s_tomb_count - i - 1) * sizeof(s_tombs[0]));
            s_tomb_count--;
            schedule_save_locked();
            break;
        }
    }
    xSemaphoreGive(s_lock);
}

int agenda_unsynced_count(bool mark_all)
{
    if (!s_lock) return 0;
    int unsynced = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_event_count; i++) {
        if (mark_all) {
            s_events[i].sync_flags &= ~AG_SYNC_MQTT;
            unsynced++;
        } else if (!(s_events[i].sync_flags & AG_SYNC_MQTT)) {
            unsynced++;
        }
    }
    if (mark_all) schedule_save_locked();
    xSemaphoreGive(s_lock);
    return unsynced;
}

// ---------- Preferencias ----------

void agenda_prefs_get(agenda_prefs_t *out)
{
    if (!out) return;
    agenda_ui_init();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_prefs;
    xSemaphoreGive(s_lock);
}

void agenda_prefs_set(const agenda_prefs_t *in)
{
    if (!in) return;
    agenda_ui_init();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_prefs = *in;
    schedule_save_locked();
    xSemaphoreGive(s_lock);
    agenda_ui_refresh_if_dirty();
}

// ---------- Callbacks de Eventos C LVGL ----------

static void on_view_btn(lv_event_t *e)
{
    agenda_view_mode_t v = (agenda_view_mode_t)(intptr_t)lv_event_get_user_data(e);
    s_cur_view = v;
    refresh_view();
}

static void on_nav_back(void)
{
    close_overlay();
}

static void close_overlay(void)
{
    if (s_overlay) {
        nav_pop_back(on_nav_back);
        lv_obj_delete(s_overlay);
        s_overlay = NULL;
    }
}

static void on_card_item_click(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    open_event_edit_modal(idx);
}

static void on_edit_so_este(lv_event_t *e)
{
    agenda_event_t *ev_ptr = (agenda_event_t *)lv_event_get_user_data(e);
    if (ev_ptr) agenda_event_edit(ev_ptr->uid, ev_ptr->title, ev_ptr->start_ts, ev_ptr->end_ts, ev_ptr->lead_time_min, AGENDA_SERIE_SO_ESTE);
    close_overlay();
}

static void on_edit_este_e_prox(lv_event_t *e)
{
    agenda_event_t *ev_ptr = (agenda_event_t *)lv_event_get_user_data(e);
    if (ev_ptr) agenda_event_edit(ev_ptr->uid, ev_ptr->title, ev_ptr->start_ts, ev_ptr->end_ts, ev_ptr->lead_time_min, AGENDA_SERIE_ESTE_E_PROXIMOS);
    close_overlay();
}

static void on_del_serie(lv_event_t *e)
{
    agenda_event_t *ev_ptr = (agenda_event_t *)lv_event_get_user_data(e);
    if (ev_ptr) agenda_event_delete(ev_ptr->uid, AGENDA_SERIE_TODA_SERIE);
    close_overlay();
}

static void on_del_single(lv_event_t *e)
{
    agenda_event_t *ev_ptr = (agenda_event_t *)lv_event_get_user_data(e);
    if (ev_ptr) agenda_event_delete(ev_ptr->uid, AGENDA_SERIE_SO_ESTE);
    close_overlay();
}

static void on_conflict_keep_local(lv_event_t *e)
{
    agenda_event_t *ev_ptr = (agenda_event_t *)lv_event_get_user_data(e);
    if (ev_ptr) agenda_conflict_resolve(ev_ptr->uid, true);
    close_overlay();
}

static void on_conflict_keep_remote(lv_event_t *e)
{
    agenda_event_t *ev_ptr = (agenda_event_t *)lv_event_get_user_data(e);
    if (ev_ptr) agenda_conflict_resolve(ev_ptr->uid, false);
    close_overlay();
}

static void on_select_day_click(lv_event_t *e)
{
    int64_t ts = (int64_t)(intptr_t)lv_event_get_user_data(e);
    open_day_detail(ts);
}

static void on_select_month_day_click(lv_event_t *e)
{
    int day_num = (int)(intptr_t)lv_event_get_user_data(e);
    time_t n = (time_t)get_now_ts();
    struct tm t;
    localtime_r(&n, &t);
    t.tm_mday = day_num;
    t.tm_hour = 0; t.tm_min = 0; t.tm_sec = 0;
    int64_t target_ts = (int64_t)mktime(&t);
    open_day_detail(target_ts);
}

// Monta lista unificada de um dia especifico (ordem cronologica com icones)
static void open_day_detail(int64_t day_start_ts)
{
    close_overlay();
    s_overlay = ui_panel_fullscreen(lv_layer_top());
    nav_push_back(on_nav_back);

    char dstr[32];
    format_date_dmy(day_start_ts, dstr, sizeof(dstr));

    char header[64];
    int64_t hoje_ts = get_start_of_day(get_now_ts());
    if (day_start_ts == hoje_ts) snprintf(header, sizeof(header), "Hoje · %s", dstr);
    else if (day_start_ts == hoje_ts + 86400) snprintf(header, sizeof(header), "Amanhã · %s", dstr);
    else if (day_start_ts < hoje_ts) snprintf(header, sizeof(header), "Passado · %s", dstr);
    else snprintf(header, sizeof(header), "%s", dstr);

    lv_obj_t *title = ui_label(s_overlay, &font_inter_36, COL_IVORY, header);
    lv_obj_set_pos(title, 24, 28);

    lv_obj_t *sub = ui_label(s_overlay, &font_inter_20, COL_MUTED, "Eventos, tarefas e lembretes");
    lv_obj_set_pos(sub, 24, 76);

    ui_divider(s_overlay, 24, 108, 432);

    lv_obj_t *lista = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 480, 360);
    lv_obj_set_pos(lista, 0, 115);
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);

    // Coleta itens deste dia
    agenda_display_item_t items[32];
    int count = 0;

    int64_t day_end_ts = day_start_ts + 86399;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_event_count && count < 24; i++) {
        agenda_event_t *ev = &s_events[i];
        if (ev->start_ts >= day_start_ts && ev->start_ts <= day_end_ts) {
            agenda_display_item_t *di = &items[count++];
            di->type = AGENDA_ITEM_EVENTO;
            format_time_hm(ev->start_ts, di->time_str, sizeof(di->time_str));
            strlcpy(di->title, ev->title, sizeof(di->title));
            snprintf(di->extra, sizeof(di->extra), "Cal: %s%s", ev->cal_id, ev->has_conflict ? " · CONFLITO!" : "");
            di->start_ts = ev->start_ts;
            di->event_idx = i;
        }
    }
    xSemaphoreGive(s_lock);

    // Se tarefas ativas, consulta tasks_ui
    if (s_prefs.show_tasks_and_reminders) {
        uint32_t tid = 0;
        char t_title[64];
        int64_t t_due = 0;
        bool missed = false;
        if (tasks_poll_due(day_end_ts, &tid, t_title, sizeof(t_title), &t_due, &missed) && count < 30) {
            agenda_display_item_t *di = &items[count++];
            di->type = AGENDA_ITEM_LEMBRETE;
            format_time_hm(t_due, di->time_str, sizeof(di->time_str));
            strlcpy(di->title, t_title, sizeof(di->title));
            strlcpy(di->extra, "Lembrete de Tarefa", sizeof(di->extra));
            di->start_ts = t_due;
            di->task_id = tid;
        }
    }

    if (count == 0) {
        lv_obj_t *empty = ui_label(lista, &font_inter_24, COL_MUTED, "Nenhum compromisso neste dia");
        lv_obj_set_width(empty, 432);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(empty, 24, 80);
        return;
    }

    // Ordena itens por horario
    for (int i = 0; i < count - 1; i++) {
        for (int j = i + 1; j < count; j++) {
            if (items[j].start_ts < items[i].start_ts) {
                agenda_display_item_t tmp = items[i];
                items[i] = items[j];
                items[j] = tmp;
            }
        }
    }

    for (int i = 0; i < count; i++) {
        int y = i * 78;
        lv_obj_t *card = lv_obj_create(lista);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, 432, 70);
        lv_obj_set_pos(card, 24, y);
        lv_obj_set_style_radius(card, 12, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_clickable(card, true);

        // Icone por tipo
        uint32_t cor_ico = COL_IVORY;
        if (items[i].type == AGENDA_ITEM_EVENTO) {
            cor_ico = COL_AMBER;
        } else if (items[i].type == AGENDA_ITEM_LEMBRETE) {
            cor_ico = COL_CODEX;
        } else {
            cor_ico = COL_MUTED;
        }

        lv_obj_t *hora = ui_label(card, &font_inter_20, cor_ico, items[i].time_str);
        lv_obj_set_pos(hora, 16, 14);

        lv_obj_t *tit = ui_label(card, &font_inter_24, COL_IVORY, items[i].title);
        lv_obj_set_pos(tit, 90, 10);
        lv_obj_set_width(tit, 300);
        lv_label_set_long_mode(tit, LV_LABEL_LONG_MODE_DOTS);

        lv_obj_t *ext = ui_label(card, &font_inter_20, COL_MUTED, items[i].extra);
        lv_obj_set_pos(ext, 90, 38);

        if (items[i].type == AGENDA_ITEM_EVENTO) {
            int ev_i = items[i].event_idx;
            lv_obj_add_event_cb(card, on_card_item_click, LV_EVENT_CLICKED, (void *)(intptr_t)ev_i);
        }
    }
}

// Modal de edicao / exclusao de evento (com serie recorrente e conflito)
static void open_event_edit_modal(int event_idx)
{
    if (event_idx < 0 || event_idx >= s_event_count) return;
    agenda_event_t ev = s_events[event_idx];

    if (ev.has_conflict) {
        open_conflict_modal(event_idx);
        return;
    }

    close_overlay();
    s_overlay = ui_panel_fullscreen(lv_layer_top());
    nav_push_back(on_nav_back);

    lv_obj_t *t = ui_label(s_overlay, &font_inter_36, COL_IVORY, "Editar Evento");
    lv_obj_set_pos(t, 24, 28);
    lv_obj_t *st = ui_label(s_overlay, &font_inter_20, COL_MUTED, ev.cal_id);
    lv_obj_set_pos(st, 24, 76);

    ui_divider(s_overlay, 24, 108, 432);

    lv_obj_t *card = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 432, 90);
    lv_obj_set_pos(card, 24, 120);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);

    lv_obj_t *tit = ui_label(card, &font_inter_24, COL_IVORY, ev.title);
    lv_obj_set_pos(tit, 16, 12);
    lv_obj_set_width(tit, 400);

    char hstr[64];
    char s_h[16], e_h[16];
    format_time_hm(ev.start_ts, s_h, sizeof(s_h));
    format_time_hm(ev.end_ts, e_h, sizeof(e_h));
    snprintf(hstr, sizeof(hstr), "%s até %s · Aviso: %s", s_h, e_h,
             ev.lead_time_min == -1 ? "Desligado" : (ev.lead_time_min == 0 ? "Na hora" : "15m antes"));
    lv_obj_t *subh = ui_label(card, &font_inter_20, COL_MUTED, hstr);
    lv_obj_set_pos(subh, 16, 48);

    bool recorrente = ev.recurrence[0] != '\0';

    if (recorrente) {
        lv_obj_t *lbl_rec = ui_label(s_overlay, &font_inter_20, COL_AMBER, "Evento Recorrente: escolha o escopo");
        lv_obj_set_pos(lbl_rec, 24, 224);

        lv_obj_t *b1 = ui_button(s_overlay, 432, 48, 10, COL_SURFACE, COL_DIVIDER, 1,
                                 &font_inter_20, COL_IVORY, "Alterar: Só este", on_edit_so_este, &s_events[event_idx]);
        lv_obj_set_pos(b1, 24, 256);

        lv_obj_t *b2 = ui_button(s_overlay, 432, 48, 10, COL_SURFACE, COL_DIVIDER, 1,
                                 &font_inter_20, COL_IVORY, "Alterar: Este e os próximos", on_edit_este_e_prox, &s_events[event_idx]);
        lv_obj_set_pos(b2, 24, 312);

        lv_obj_t *b_del = ui_button(s_overlay, 432, 48, 10, COL_SURFACE, COL_RED, 1,
                                    &font_inter_20, COL_RED, "Apagar toda a série", on_del_serie, &s_events[event_idx]);
        lv_obj_set_pos(b_del, 24, 368);
    } else {
        lv_obj_t *b_del = ui_button(s_overlay, 432, 60, 12, COL_SURFACE, COL_RED, 1,
                                    &font_inter_24, COL_RED, "Apagar Evento", on_del_single, &s_events[event_idx]);
        lv_obj_set_pos(b_del, 24, 280);
    }
}

// Modal de Resolucao de Conflito no Bento
static void open_conflict_modal(int event_idx)
{
    if (event_idx < 0 || event_idx >= s_event_count) return;
    agenda_event_t ev = s_events[event_idx];

    close_overlay();
    s_overlay = ui_panel_fullscreen(lv_layer_top());
    nav_push_back(on_nav_back);

    lv_obj_t *t = ui_label(s_overlay, &font_inter_36, COL_AMBER, "Conflito na Agenda");
    lv_obj_set_pos(t, 24, 24);
    lv_obj_t *st = ui_label(s_overlay, &font_inter_20, COL_MUTED, "Alterado neste Bento e no Google Agenda/Lumen");
    lv_obj_set_pos(st, 24, 70);

    // Versao Bento (Local)
    lv_obj_t *c1 = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(c1);
    lv_obj_set_size(c1, 432, 90);
    lv_obj_set_pos(c1, 24, 110);
    lv_obj_set_style_radius(c1, 12, 0);
    lv_obj_set_style_bg_color(c1, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_border_width(c1, 1, 0);
    lv_obj_set_style_border_color(c1, lv_color_hex(COL_AMBER), 0);

    lv_obj_t *lbl_l = ui_label(c1, &font_inter_20, COL_AMBER, "Versão deste Bento:");
    lv_obj_set_pos(lbl_l, 12, 10);
    lv_obj_t *tit_l = ui_label(c1, &font_inter_24, COL_IVORY, ev.title);
    lv_obj_set_pos(tit_l, 12, 36);

    // Versao Externa (Remota)
    char r_title[64] = "Versão Externa";
    if (ev.remote_conflict_json[0]) {
        cJSON *root = cJSON_Parse(ev.remote_conflict_json);
        if (root) {
            cJSON *pl = cJSON_GetObjectItem(root, "payload");
            if (pl) {
                const char *rt = cJSON_GetStringValue(cJSON_GetObjectItem(pl, "title"));
                if (rt) strlcpy(r_title, rt, sizeof(r_title));
            }
            cJSON_Delete(root);
        }
    }

    lv_obj_t *c2 = lv_obj_create(s_overlay);
    lv_obj_remove_style_all(c2);
    lv_obj_set_size(c2, 432, 90);
    lv_obj_set_pos(c2, 24, 215);
    lv_obj_set_style_radius(c2, 12, 0);
    lv_obj_set_style_bg_color(c2, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_border_width(c2, 1, 0);
    lv_obj_set_style_border_color(c2, lv_color_hex(COL_CODEX), 0);

    lv_obj_t *lbl_r = ui_label(c2, &font_inter_20, COL_CODEX, "Versão Externa / Google Agenda:");
    lv_obj_set_pos(lbl_r, 12, 10);
    lv_obj_t *tit_r = ui_label(c2, &font_inter_24, COL_IVORY, r_title);
    lv_obj_set_pos(tit_r, 12, 36);

    // Botoes de Decisao
    lv_obj_t *btn_k_local = ui_button(s_overlay, 208, 64, 12, COL_SURFACE, COL_AMBER, 1,
                                      &font_inter_20, COL_IVORY, "Manter do Bento", on_conflict_keep_local, &s_events[event_idx]);
    lv_obj_set_pos(btn_k_local, 24, 325);

    lv_obj_t *btn_k_remote = ui_button(s_overlay, 208, 64, 12, COL_SURFACE, COL_CODEX, 1,
                                       &font_inter_20, COL_IVORY, "Manter Externa", on_conflict_keep_remote, &s_events[event_idx]);
    lv_obj_set_pos(btn_k_remote, 248, 325);
}

// 1. View: Hoje
static void build_view_hoje(lv_obj_t *parent)
{
    int64_t hoje = get_start_of_day(get_now_ts());
    open_day_detail(hoje);
}

// 2. View: Proximos 7 Dias (Linha do Tempo)
static void build_view_7dias(lv_obj_t *parent)
{
    lv_obj_t *lista = lv_obj_create(parent);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 480, 340);
    lv_obj_set_pos(lista, 0, 115);
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);

    int64_t hoje = get_start_of_day(get_now_ts());

    for (int day = 0; day < 7; day++) {
        int64_t day_ts = hoje + day * 86400;
        char dstr[32];
        format_date_dmy(day_ts, dstr, sizeof(dstr));

        char rotulo[48];
        if (day == 0) snprintf(rotulo, sizeof(rotulo), "Hoje · %s", dstr);
        else if (day == 1) snprintf(rotulo, sizeof(rotulo), "Amanhã · %s", dstr);
        else snprintf(rotulo, sizeof(rotulo), "+%d dias · %s", day, dstr);

        // Conta eventos neste dia
        int ev_count = 0;
        int64_t d_end = day_ts + 86399;
        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < s_event_count; i++) {
            if (s_events[i].start_ts >= day_ts && s_events[i].start_ts <= d_end) ev_count++;
        }
        xSemaphoreGive(s_lock);

        lv_obj_t *card = lv_obj_create(lista);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, 432, 64);
        lv_obj_set_pos(card, 24, day * 72);
        lv_obj_set_style_radius(card, 12, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
        lv_obj_set_clickable(card, true);

        lv_obj_t *lbl = ui_label(card, &font_inter_24, (day == 0) ? COL_AMBER : COL_IVORY, rotulo);
        lv_obj_set_pos(lbl, 16, 16);

        char cnt_str[24];
        snprintf(cnt_str, sizeof(cnt_str), "%d %s", ev_count, ev_count == 1 ? "evento" : "eventos");
        lv_obj_t *cnt = ui_label(card, &font_inter_20, COL_MUTED, cnt_str);
        lv_obj_set_pos(cnt, 320, 20);

        lv_obj_add_event_cb(card, on_select_day_click, LV_EVENT_CLICKED, (void *)(intptr_t)day_ts);
    }
}

// 3. View: Mes (Calendario em Grade)
static void build_view_mes(lv_obj_t *parent)
{
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_remove_style_all(cont);
    lv_obj_set_size(cont, 480, 340);
    lv_obj_set_pos(cont, 0, 115);

    time_t now = (time_t)get_now_ts();
    struct tm tm_now;
    localtime_r(&now, &tm_now);

    char m_title[48];
    const char *meses[] = {"Janeiro", "Fevereiro", "Março", "Abril", "Maio", "Junho",
                           "Julho", "Agosto", "Setembro", "Outubro", "Novembro", "Dezembro"};
    snprintf(m_title, sizeof(m_title), "%s de %d", meses[tm_now.tm_mon], tm_now.tm_year + 1900);

    lv_obj_t *lbl_m = ui_label(cont, &font_inter_24, COL_AMBER, m_title);
    lv_obj_set_pos(lbl_m, 24, 10);

    // Cabecalho dos dias da semana (Dom Seg Ter Qua Qui Sex Sab ou Seg..Dom)
    const char *sem_dom[] = {"D", "S", "T", "Q", "Q", "S", "S"};
    for (int i = 0; i < 7; i++) {
        lv_obj_t *w = ui_label(cont, &font_inter_20, COL_MUTED, sem_dom[(i + s_prefs.first_day_of_week) % 7]);
        lv_obj_set_pos(w, 36 + i * 60, 48);
    }

    // Calcula dia da semana do dia 1 do mes
    struct tm tm_d1 = tm_now;
    tm_d1.tm_mday = 1;
    tm_d1.tm_hour = 0;
    tm_d1.tm_min = 0;
    tm_d1.tm_sec = 0;
    mktime(&tm_d1);

    int start_wday = (tm_d1.tm_wday - s_prefs.first_day_of_week + 7) % 7;

    // Dias do mes
    int days_in_month = 31;
    if (tm_now.tm_mon == 1) days_in_month = 28; // fev
    else if (tm_now.tm_mon == 3 || tm_now.tm_mon == 5 || tm_now.tm_mon == 8 || tm_now.tm_mon == 10) days_in_month = 30;

    for (int d = 1; d <= days_in_month; d++) {
        int pos = start_wday + (d - 1);
        int col = pos % 7;
        int row = pos / 7;

        char num_str[8];
        snprintf(num_str, sizeof(num_str), "%d", d);

        bool is_today = (d == tm_now.tm_mday);

        lv_obj_t *btn = ui_button(cont, 52, 42, 8,
                                  is_today ? COL_DIVIDER : COL_SURFACE,
                                  is_today ? COL_AMBER : COL_DIVIDER,
                                  is_today ? 2 : 1,
                                  &font_inter_20, is_today ? COL_AMBER : COL_IVORY,
                                  num_str, on_select_month_day_click, (void *)(intptr_t)d);

        lv_obj_set_pos(btn, 24 + col * 61, 80 + row * 48);
    }
}

// 4. View: Atrasados (somente tarefas e lembretes pendentes)
static void build_view_atrasados(lv_obj_t *parent)
{
    lv_obj_t *lista = lv_obj_create(parent);
    lv_obj_remove_style_all(lista);
    lv_obj_set_size(lista, 480, 340);
    lv_obj_set_pos(lista, 0, 115);
    lv_obj_set_scroll_dir(lista, LV_DIR_VER);

    int64_t agora = get_now_ts();

    // Consulta tarefas atrasadas via tasks_poll_due
    uint32_t tid = 0;
    char title[64];
    int64_t due_ts = 0;
    bool missed = false;

    int count = 0;
    while (tasks_poll_due(agora, &tid, title, sizeof(title), &due_ts, &missed) && count < 10) {
        lv_obj_t *card = lv_obj_create(lista);
        lv_obj_remove_style_all(card);
        lv_obj_set_size(card, 432, 70);
        lv_obj_set_pos(card, 24, count * 76);
        lv_obj_set_style_radius(card, 12, 0);
        lv_obj_set_style_bg_color(card, lv_color_hex(COL_SURFACE), 0);
        lv_obj_set_style_border_width(card, 1, 0);
        lv_obj_set_style_border_color(card, lv_color_hex(COL_RED), 0);

        char tstr[32];
        format_date_dmy(due_ts, tstr, sizeof(tstr));
        lv_obj_t *dt = ui_label(card, &font_inter_20, COL_RED, tstr);
        lv_obj_set_pos(dt, 16, 12);

        lv_obj_t *tit = ui_label(card, &font_inter_24, COL_IVORY, title);
        lv_obj_set_pos(tit, 16, 36);
        lv_obj_set_width(tit, 300);

        count++;
    }

    if (count == 0) {
        lv_obj_t *empty = ui_label(lista, &font_inter_24, COL_MUTED, "Nenhuma tarefa ou lembrete atrasado");
        lv_obj_set_width(empty, 432);
        lv_obj_set_style_text_align(empty, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(empty, 24, 80);
    }
}

static void refresh_view(void)
{
    if (!s_panel) return;
    if (s_view_cont) {
        lv_obj_delete(s_view_cont);
        s_view_cont = NULL;
    }
    s_view_cont = lv_obj_create(s_panel);
    lv_obj_remove_style_all(s_view_cont);
    lv_obj_set_size(s_view_cont, 480, 480);
    lv_obj_set_pos(s_view_cont, 0, 0);

    // Abas de selecao no topo (Hoje, 7 Dias, Mês, Atrasados)
    const char *tabs[] = {"Hoje", "7 Dias", "Mês", "Atrasados"};
    for (int i = 0; i < AGENDA_VIEW_TOTAL; i++) {
        bool sel = (s_cur_view == (agenda_view_mode_t)i);
        lv_obj_t *b = ui_button(s_view_cont, 102, 38, 8,
                                sel ? COL_DIVIDER : COL_SURFACE,
                                sel ? COL_AMBER : COL_DIVIDER,
                                sel ? 2 : 1,
                                &font_inter_20, sel ? COL_AMBER : COL_MUTED,
                                tabs[i], on_view_btn, (void *)(intptr_t)i);
        lv_obj_set_pos(b, 24 + i * 110, 68);
    }

    switch (s_cur_view) {
    case AGENDA_VIEW_HOJE:
        build_view_hoje(s_view_cont);
        break;
    case AGENDA_VIEW_7DIAS:
        build_view_7dias(s_view_cont);
        break;
    case AGENDA_VIEW_MES:
        build_view_mes(s_view_cont);
        break;
    case AGENDA_VIEW_ATRASADOS:
        build_view_atrasados(s_view_cont);
        break;
    default:
        break;
    }

    lv_obj_move_background(s_view_cont);
}

void agenda_ui_refresh_if_dirty(void)
{
    if (s_panel) refresh_view();
}

static void timer_cb(lv_timer_t *t)
{
    (void)t;
    if (s_panel) refresh_view();
}

void agenda_ui_open(void)
{
    if (s_panel) return;
    agenda_ui_init();

    s_cur_view = s_prefs.initial_view;

    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_t *titulo = ui_label(s_panel, &font_inter_36, COL_IVORY, "Agenda");
    lv_obj_set_pos(titulo, 24, 20);

    refresh_view();

    nav_dots_create(s_panel, NAV_AGENDA, false);
    s_timer = lv_timer_create(timer_cb, AGENDA_REFRESH_MS, NULL);
}

void agenda_ui_close(void)
{
    close_overlay();
    if (s_timer) {
        lv_timer_delete(s_timer);
        s_timer = NULL;
    }
    if (s_panel) {
        lv_obj_delete(s_panel);
        s_panel = NULL;
    }
    s_view_cont = NULL;
    s_summary = NULL;
}

bool agenda_ui_is_open(void)
{
    return s_panel != NULL;
}
