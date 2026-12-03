#include "ui_common.h"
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
#include "nav.h"
#include "net.h"
#include "persist.h"

#define MAX_TASKS 32
#define JSON_MAX  24576  // limite de leitura

typedef struct {
    uint32_t id;
    char uid[40];  // cabe UUID do app (36)
    char title[96];
    char desc[128];
    bool done;
    int64_t due_ts;
    int64_t updated_at;  // s Unix da ultima mudanca de conteudo (LWW)
    int64_t synced_at;   // updated_at da ultima versao sincronizada com o broker (base de conflito)
    bool reminder;     // lembrete ativo quando tem data/hora
    task_repeat_t rep;  // regra de recorrência
    bool conflict;      // em conflito de versão sincronizada
    bool notified;      // já tocou nesta ocorrência
    uint8_t sync_flags;
    bool seen;          // so RAM: veio retida nesta conexao
} task_item_t;

static const char *TAG = "tasks";

static EXT_RAM_BSS_ATTR task_item_t s_tasks[MAX_TASKS];
static int s_count = 0;
static uint32_t s_next_id = 1;
static SemaphoreHandle_t s_lock;
static persist_debounce_t s_save_db;
static const persist_legacy_t k_legacy = { .ns = "tasks", .key = "list", .is_blob = false };
static volatile bool s_ui_dirty = false;

// Estado da seção Concluídas (começa recolhida)
static bool s_completed_expanded = false;

// Tarefas apagadas aqui e ainda nao avisadas ao broker (so em RAM).
#define TOMB_MAX MAX_TASKS  // "apagar todas" cria uma lapide por tarefa
static char s_tomb[TOMB_MAX][40];
static int s_tomb_n = 0;

static bool tomb_has(const char *uid)
{
    for (int i = 0; i < s_tomb_n; i++) {
        if (strcmp(s_tomb[i], uid) == 0) return true;
    }
    return false;
}

static void tomb_add(const char *uid)
{
    if (tomb_has(uid)) return;
    if (s_tomb_n >= TOMB_MAX) {
        ESP_LOGW(TAG, "lapides cheias: descartando a mais antiga");
        memmove(&s_tomb[0], &s_tomb[1], (size_t)(TOMB_MAX - 1) * sizeof(s_tomb[0]));
        s_tomb_n--;
    }
    strlcpy(s_tomb[s_tomb_n++], uid, sizeof(s_tomb[0]));
}

static void touch(task_item_t *t)
{
    t->updated_at = net_time_synced() ? (int64_t)time(NULL) : 0;  // sem hora (1970): carimba ao enviar
    t->sync_flags &= ~TASK_SYNC_MQTT;  // PUBLISHED continua
}

static void make_uid(char *out, size_t len)
{
    snprintf(out, len, "esp-%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
}

static bool s_formato_novo = false;  // arquivo de versão maior: não gravar por cima (F1.1)

static void on_save_timer(void)
{
    if (s_formato_novo) return;
    cJSON *root = cJSON_CreateObject();
    if (!root) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    cJSON_AddNumberToObject(root, "v", PERSIST_FORMATO);
    cJSON_AddNumberToObject(root, "next", (double)s_next_id);
    cJSON *arr = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < s_count; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "i", (double)s_tasks[i].id);
        cJSON_AddStringToObject(it, "u", s_tasks[i].uid);
        cJSON_AddNumberToObject(it, "d", s_tasks[i].done ? 1 : 0);
        if (s_tasks[i].due_ts > 0) cJSON_AddNumberToObject(it, "due", (double)s_tasks[i].due_ts);
        if (s_tasks[i].updated_at > 0) cJSON_AddNumberToObject(it, "ua", (double)s_tasks[i].updated_at);
        if (s_tasks[i].synced_at > 0) cJSON_AddNumberToObject(it, "sa", (double)s_tasks[i].synced_at);
        if (s_tasks[i].notified) cJSON_AddNumberToObject(it, "not", 1);
        if (s_tasks[i].reminder) cJSON_AddNumberToObject(it, "rem", 1);
        if (s_tasks[i].rep != TASK_REC_NONE) cJSON_AddNumberToObject(it, "rep", (int)s_tasks[i].rep);
        if (s_tasks[i].conflict) cJSON_AddNumberToObject(it, "cnf", 1);
        if (s_tasks[i].sync_flags) cJSON_AddNumberToObject(it, "sf", s_tasks[i].sync_flags);
        cJSON_AddStringToObject(it, "t", s_tasks[i].title);
        if (s_tasks[i].desc[0]) cJSON_AddStringToObject(it, "dsc", s_tasks[i].desc);
        cJSON_AddItemToArray(arr, it);
    }
    cJSON *tb = cJSON_AddArrayToObject(root, "tomb");
    for (int i = 0; i < s_tomb_n; i++) cJSON_AddItemToArray(tb, cJSON_CreateString(s_tomb[i]));
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return;

    if (strlen(json) >= JSON_MAX) ESP_LOGE(TAG, "tarefas passam de %d bytes", JSON_MAX);
    if (persist_save("tasks", json)) persist_drop_legacy(&k_legacy);
    else ESP_LOGW(TAG, "falha ao salvar tarefas");
    free(json);
}

static void schedule_save(void)
{
    persist_debounce_kick(&s_save_db);
}

void tasks_preparar_reinicio(void)
{
    persist_debounce_cancelar(&s_save_db);
    if (!s_lock || s_formato_novo) return;
    on_save_timer();
}

static void load_tasks_json(const char *json, bool *need_save)
{
    cJSON *root = cJSON_Parse(json);
    if (!root) return;
    cJSON *ver = cJSON_GetObjectItem(root, "v");
    s_formato_novo = cJSON_IsNumber(ver) && ver->valueint > PERSIST_FORMATO;
    if (s_formato_novo) ESP_LOGW(TAG, "tasks.json é do formato %d (este firmware entende %d): leitura só", ver->valueint, PERSIST_FORMATO);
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
            const char *dsc = cJSON_GetStringValue(cJSON_GetObjectItem(it, "dsc"));
            cJSON *d = cJSON_GetObjectItem(it, "d");
            cJSON *id = cJSON_GetObjectItem(it, "i");
            cJSON *due = cJSON_GetObjectItem(it, "due");
            cJSON *ntf = cJSON_GetObjectItem(it, "not");
            cJSON *rem = cJSON_GetObjectItem(it, "rem");
            cJSON *rep = cJSON_GetObjectItem(it, "rep");
            cJSON *cnf = cJSON_GetObjectItem(it, "cnf");
            cJSON *sf = cJSON_GetObjectItem(it, "sf");
            cJSON *ua = cJSON_GetObjectItem(it, "ua");
            cJSON *sa = cJSON_GetObjectItem(it, "sa");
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
                // Por padrão, se tem due_ts, lembrete toca a não ser que desativado explicitamente
                if (cJSON_IsNumber(rem)) {
                    s_tasks[s_count].reminder = rem->valueint != 0;
                } else {
                    s_tasks[s_count].reminder = (s_tasks[s_count].due_ts > 0);
                }
                s_tasks[s_count].rep = cJSON_IsNumber(rep) ? (task_repeat_t)rep->valueint : TASK_REC_NONE;
                s_tasks[s_count].conflict = cJSON_IsNumber(cnf) && cnf->valueint != 0;
                s_tasks[s_count].sync_flags = cJSON_IsNumber(sf) ? (uint8_t)sf->valueint & (TASK_SYNC_MQTT | TASK_PUBLISHED) : 0;
                if (cJSON_IsNumber(sa)) s_tasks[s_count].synced_at = (int64_t)sa->valuedouble;
                else if (s_tasks[s_count].sync_flags & TASK_SYNC_MQTT) s_tasks[s_count].synced_at = s_tasks[s_count].updated_at;  // gravado antes da base existir
                else s_tasks[s_count].synced_at = 0;
                strlcpy(s_tasks[s_count].title, t, sizeof(s_tasks[s_count].title));
                if (dsc) {
                    strlcpy(s_tasks[s_count].desc, dsc, sizeof(s_tasks[s_count].desc));
                } else {
                    s_tasks[s_count].desc[0] = '\0';
                }
                s_count++;
            }
        }
    }
    cJSON *tb = cJSON_GetObjectItem(root, "tomb");
    int tn = cJSON_IsArray(tb) ? cJSON_GetArraySize(tb) : 0;
    for (int i = 0; i < tn; i++) {
        const char *u = cJSON_GetStringValue(cJSON_GetArrayItem(tb, i));
        if (u && u[0]) tomb_add(u);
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

bool tasks_add_full(const char *title, const char *desc, int64_t due_ts, bool reminder, task_repeat_t rep)
{
    if (!title || !title[0] || !s_lock) return false;
    while (*title == ' ') title++;
    if (!*title) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count >= MAX_TASKS) {
        xSemaphoreGive(s_lock);
        return false;
    }
    task_item_t *t = &s_tasks[s_count];
    t->id = s_next_id++;
    make_uid(t->uid, sizeof(t->uid));
    t->done = false;
    t->due_ts = due_ts > 0 ? due_ts : 0;
    t->reminder = due_ts > 0 ? reminder : false;
    t->rep = rep;
    t->conflict = false;
    t->notified = false;
    strlcpy(t->title, title, sizeof(t->title));
    if (desc) strlcpy(t->desc, desc, sizeof(t->desc));
    else t->desc[0] = '\0';
    touch(t);
    s_count++;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
    return true;
}

bool tasks_add_timed(const char *title, int64_t due_ts)
{
    return tasks_add_full(title, NULL, due_ts, (due_ts > 0), TASK_REC_NONE);
}

bool tasks_add(const char *title)
{
    return tasks_add_timed(title, 0);
}

bool tasks_update(uint32_t id, const char *title, const char *desc, int64_t due_ts, bool reminder, task_repeat_t rep)
{
    if (!s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id == id) {
            if (title && title[0]) strlcpy(s_tasks[i].title, title, sizeof(s_tasks[i].title));
            if (desc) strlcpy(s_tasks[i].desc, desc, sizeof(s_tasks[i].desc));
            s_tasks[i].due_ts = due_ts > 0 ? due_ts : 0;
            s_tasks[i].reminder = due_ts > 0 ? reminder : false;
            s_tasks[i].rep = rep;
            s_tasks[i].notified = false;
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

static int days_in_month(int year, int mon)  // year = tm_year, mon = 0..11
{
    static const int dim[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int y = year + 1900;
    if (mon == 1 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
    return dim[mon];
}

// Próxima ocorrência estritamente depois de max(due, now), mantendo hora:minuto locais. 0 se falhar.
static int64_t next_due_ts(int64_t due, task_repeat_t rep, int64_t now)
{
    int64_t base = due > now ? due : now;
    time_t t0 = (time_t)due;
    struct tm src;
    localtime_r(&t0, &src);
    int step = (rep == TASK_REC_WEEKLY) ? 7 : 1;
    int first = 0, last = 16;
    if (rep == TASK_REC_MONTHLY) {
        last = 1200;
    } else if (base > due) {
        first = (int)((base - due) / 86400 / step) - 1;  // pula os períodos já vencidos
        if (first < 0) first = 0;
        last = first + 16;
    }
    for (int n = first; n < last; n++) {
        struct tm c = src;
        if (rep == TASK_REC_MONTHLY) {
            int m = src.tm_mon + n + 1;
            c.tm_year = src.tm_year + m / 12;
            c.tm_mon = m % 12;
            int dim = days_in_month(c.tm_year, c.tm_mon);
            c.tm_mday = src.tm_mday > dim ? dim : src.tm_mday;
        } else {
            c.tm_mday = src.tm_mday + (n + 1) * step;
        }
        c.tm_isdst = -1;
        time_t ct = mktime(&c);  // normaliza (também tm_wday)
        if (ct == (time_t)-1 || (int64_t)ct <= base) continue;
        if (rep == TASK_REC_WEEKDAYS && (c.tm_wday == 0 || c.tm_wday == 6)) continue;
        if (rep == TASK_REC_WEEKENDS && c.tm_wday != 0 && c.tm_wday != 6) continue;
        return (int64_t)ct;
    }
    return 0;
}

// Tarefa recorrente concluída: a atual fica como histórico (sem repetição) e nasce uma nova pendente.
// Chamar com s_lock tomado, logo depois de marcar t->done.
static void spawn_next_recurrence(task_item_t *t)
{
    if (t->rep == TASK_REC_NONE || t->due_ts <= 0) return;
    if (s_count >= MAX_TASKS) {
        ESP_LOGW(TAG, "tarefas cheias: recorrência de '%s' não gerou a próxima", t->title);
        return;
    }
    int64_t next = next_due_ts(t->due_ts, t->rep, (int64_t)time(NULL));
    if (next <= 0) {
        ESP_LOGW(TAG, "recorrência de '%s': sem próxima data", t->title);
        return;
    }
    task_item_t *n = &s_tasks[s_count];
    memset(n, 0, sizeof(*n));
    n->id = s_next_id++;
    make_uid(n->uid, sizeof(n->uid));
    strlcpy(n->title, t->title, sizeof(n->title));
    strlcpy(n->desc, t->desc, sizeof(n->desc));
    n->due_ts = next;
    n->reminder = t->reminder;
    n->rep = t->rep;
    touch(n);
    s_count++;
    t->rep = TASK_REC_NONE;
    touch(t);
}

int tasks_list_due(int64_t from_ts, int64_t to_ts, task_brief_t *out, int max)
{
    if (!s_lock || !out || max <= 0) return 0;
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        const task_item_t *t = &s_tasks[i];
        if (t->done || t->due_ts <= 0 || t->due_ts < from_ts || t->due_ts > to_ts) continue;
        int pos = n;  // inserção ordenada por due_ts (estável)
        while (pos > 0 && out[pos - 1].due_ts > t->due_ts) pos--;
        if (pos >= max) continue;
        int last = (n < max) ? n : max - 1;
        for (int k = last; k > pos; k--) out[k] = out[k - 1];
        out[pos].id = t->id;
        strlcpy(out[pos].title, t->title, sizeof(out[pos].title));
        out[pos].due_ts = t->due_ts;
        out[pos].reminder = t->reminder;
        if (n < max) n++;
    }
    xSemaphoreGive(s_lock);
    return n;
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
        bool was_done = s_tasks[hit].done;
        s_tasks[hit].done = true;
        touch(&s_tasks[hit]);
        if (!was_done) spawn_next_recurrence(&s_tasks[hit]);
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

static void format_date_short(int64_t ts, char *out, size_t len)
{
    time_t t = (time_t)ts;
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(out, len, "%02d/%02d", tm.tm_mday, tm.tm_mon + 1);
}

bool tasks_poll_due(int64_t now_ts, uint32_t *out_id, char *out_title, size_t len,
                    int64_t *out_due_ts, bool *out_missed)
{
    if (now_ts <= 1700000000 || !s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        // Toca automaticamente quando a tarefa tem dia e hora, lembrete ativo e não concluída
        if (!s_tasks[i].done && s_tasks[i].due_ts > 0 && s_tasks[i].reminder &&
            !s_tasks[i].notified && s_tasks[i].due_ts <= now_ts) {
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

// Dispensar aviso: mantém a tarefa pendente, mas silencia/marca que o aviso foi dispensado
bool tasks_dismiss(uint32_t id)
{
    if (!s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id == id) {
            s_tasks[i].notified = true;  // não repete o alarme de hoje
            // done permanece false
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
            bool was_done = s_tasks[i].done;
            s_tasks[i].done = true;
            s_tasks[i].notified = true;
            touch(&s_tasks[i]);
            if (!was_done) spawn_next_recurrence(&s_tasks[i]);
            s_ui_dirty = true;
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool tasks_reopen_id(uint32_t id)
{
    if (!s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id == id) {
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

// Copia a versão remota para a tarefa; campo ausente (desc NULL, reminder/rep -1) mantém o valor local.
static void apply_remote_fields(task_item_t *t, const char *title, const char *desc, bool done,
                                int64_t due_ts, int reminder, int rep)
{
    strlcpy(t->title, title, sizeof(t->title));
    if (desc) strlcpy(t->desc, desc, sizeof(t->desc));
    t->done = done;
    t->due_ts = due_ts > 0 ? due_ts : 0;
    if (reminder >= 0) t->reminder = reminder != 0;
    if (rep >= 0) t->rep = (rep <= (int)TASK_REC_MONTHLY) ? (task_repeat_t)rep : TASK_REC_NONE;
}

bool tasks_upsert_remote_full(const char *uid, const char *title, const char *desc, bool done,
                              int64_t due_ts, int reminder, int rep, int64_t updated_at, bool has_conflict)
{
    if (!s_lock || !uid || !uid[0] || !title || !title[0]) return false;
    while (*title == ' ') title++;
    if (!*title) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (tomb_has(uid)) {
        xSemaphoreGive(s_lock);
        return false;
    }
    int idx = -1;
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            idx = i;
            break;
        }
    }
    if (idx >= 0) {
        task_item_t *t = &s_tasks[idx];
        // Edição local pendente de envio, com base sincronizada conhecida:
        //  - remota <= base: o broker reentregou a versão retida antiga; ignora e mantém a edição local;
        //  - remota > base: edição concorrente real; marca conflito e mantém a versão mais recente (Bento).
        // Sem base (nunca sincronizou) cai no LWW padrão abaixo, sem conflito.
        bool local_pending = !(t->sync_flags & TASK_SYNC_MQTT);
        if (local_pending && t->synced_at > 0) {
            if (updated_at <= t->synced_at) {
                xSemaphoreGive(s_lock);
                return false;
            }
            if (updated_at != t->updated_at) {
                t->conflict = true;
                if (updated_at > t->updated_at) {
                    apply_remote_fields(t, title, desc, done, due_ts, reminder, rep);
                    t->updated_at = updated_at;
                    t->synced_at = updated_at;
                    t->sync_flags = TASK_SYNC_MQTT | TASK_PUBLISHED;
                }
                s_ui_dirty = true;
                xSemaphoreGive(s_lock);
                schedule_save();
                return true;
            }
        }

        // Sem conflito concorrente: regra LWW padrão
        if (updated_at <= t->updated_at || (t->updated_at == 0 && !(t->sync_flags & TASK_SYNC_MQTT))) {
            if (updated_at < t->updated_at && t->updated_at > 0)
                t->sync_flags &= ~TASK_SYNC_MQTT;
            xSemaphoreGive(s_lock);
            return false;
        }
        apply_remote_fields(t, title, desc, done, due_ts, reminder, rep);
        t->conflict = has_conflict;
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
        t->desc[0] = '\0';
        t->reminder = due_ts > 0;
        t->rep = TASK_REC_NONE;
        apply_remote_fields(t, title, desc, done, due_ts, reminder, rep);
        t->conflict = has_conflict;
        t->notified = done;
        idx = s_count - 1;
    }
    s_tasks[idx].updated_at = updated_at;
    s_tasks[idx].synced_at = updated_at;
    s_tasks[idx].sync_flags = TASK_SYNC_MQTT | TASK_PUBLISHED;
    s_tasks[idx].seen = true;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
    return true;
}

bool tasks_delete_remote(const char *uid)
{
    if (!s_lock || !uid) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_tasks[i].uid, uid) == 0) {
            memmove(&s_tasks[i], &s_tasks[i + 1], (size_t)(s_count - i - 1) * sizeof(task_item_t));
            s_count--;
            memset(&s_tasks[s_count], 0, sizeof(task_item_t));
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
        if (t->updated_at <= 0) {
            if (!net_time_synced()) continue;
            t->updated_at = (int64_t)time(NULL);
        }
        cJSON *env = cJSON_CreateObject();
        cJSON_AddNumberToObject(env, "contract_version", 1);
        cJSON_AddStringToObject(env, "entity_type", "todo");
        cJSON_AddStringToObject(env, "entity_id", t->uid);
        cJSON_AddStringToObject(env, "origin_role", "esp32");
        cJSON_AddNumberToObject(env, "updated_at", (double)t->updated_at);
        cJSON *pl = cJSON_AddObjectToObject(env, "payload");
        cJSON_AddStringToObject(pl, "id", t->uid);
        cJSON_AddStringToObject(pl, "text", t->title);
        if (t->desc[0]) cJSON_AddStringToObject(pl, "description", t->desc);
        cJSON_AddBoolToObject(pl, "done", t->done);
        if (t->due_ts > 0) cJSON_AddNumberToObject(pl, "due_ts", (double)t->due_ts);
        if (t->reminder) cJSON_AddBoolToObject(pl, "reminder", true);
        if (t->rep != TASK_REC_NONE) cJSON_AddNumberToObject(pl, "repeat", (int)t->rep);
        if (t->conflict) cJSON_AddBoolToObject(pl, "conflict", true);
        char *out = cJSON_PrintUnformatted(env);
        cJSON_Delete(env);
        if (out && strlen(out) < jlen) {
            strlcpy(json, out, jlen);
            strlcpy(uid, t->uid, ulen);
            t->sync_flags |= TASK_SYNC_MQTT;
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
    int unsynced = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (mark_all) s_tasks[i].sync_flags &= ~TASK_SYNC_MQTT;
        if (!(s_tasks[i].sync_flags & TASK_SYNC_MQTT)) unsynced++;
    }
    xSemaphoreGive(s_lock);
    return unsynced;
}

bool tasks_peek_tombstone(char *uid, size_t len)
{
    if (!s_lock || !uid || len == 0) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_tomb_n > 0) {
        strlcpy(uid, s_tomb[0], len);
        hit = true;
    }
    xSemaphoreGive(s_lock);
    return hit;
}

void tasks_tombstone_done(const char *uid)
{
    if (!s_lock || !uid) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_tomb_n; i++) {
        if (strcmp(s_tomb[i], uid) == 0) {
            memmove(s_tomb[i], s_tomb[i + 1], (size_t)(s_tomb_n - i - 1) * sizeof(s_tomb[0]));
            s_tomb_n--;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    schedule_save();
}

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
            // só vira base se não foi editada depois de ser enviada (touch() limpa TASK_SYNC_MQTT)
            if (s_tasks[i].sync_flags & TASK_SYNC_MQTT) {
                s_tasks[i].synced_at = s_tasks[i].updated_at;  // a versão publicada vira a base
            }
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

int tasks_prune_unseen(void)
{
    if (!s_lock) return 0;
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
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
            memset(&s_tasks[s_count], 0, sizeof(task_item_t));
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
        int n = snprintf(buf + pos, len - pos, "%s%d. [%c] %s%s%s",
                         pos ? "\n" : "", i + 1,
                         s_tasks[i].done ? 'x' : ' ', hm, s_tasks[i].title,
                         s_tasks[i].conflict ? " (conflito)" : "");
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
    for (int i = 0; i < s_count; i++) tomb_add(s_tasks[i].uid);
    memset(s_tasks, 0, sizeof(s_tasks));
    s_count = 0;
    s_next_id = 1;
    s_ui_dirty = true;
    xSemaphoreGive(s_lock);
    schedule_save();
}

bool tasks_delete_id(uint32_t id)
{
    if (!s_lock) return false;
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id != id) continue;
        tomb_add(s_tasks[i].uid);
        memmove(&s_tasks[i], &s_tasks[i + 1], (size_t)(s_count - i - 1) * sizeof(task_item_t));
        s_count--;
        memset(&s_tasks[s_count], 0, sizeof(task_item_t));
        s_ui_dirty = true;
        hit = true;
        break;
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

// ---------- UI v2 Refinada ----------

typedef enum { V_LIST = 0, V_DETAIL, V_CONFIRM, V_EDIT } view_t;

static lv_obj_t *s_panel = NULL;
static view_t s_view = V_LIST;
static uint32_t s_detail_id = 0;
static bool s_back_pushed = false;
static bool s_blocked = false;

// Estado temporário da edição de tarefa
static char s_edit_title[96];
static char s_edit_desc[128];
static int64_t s_edit_due_ts;
static bool s_edit_reminder;
static task_repeat_t s_edit_rep;

static void render(void);
static void detail_back(void);

static bool copy_task(uint32_t id, task_item_t *out)
{
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_tasks[i].id == id) {
            *out = s_tasks[i];
            hit = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    return hit;
}

static void set_blocked(bool on)
{
    if (on == s_blocked) return;
    s_blocked = on;
    nav_block(on);
}

static void push_detail_back(void)
{
    if (s_back_pushed) return;
    s_back_pushed = true;
    nav_push_back(detail_back);
}

static void leave_detail(void)
{
    set_blocked(false);
    if (s_back_pushed) {
        s_back_pushed = false;
        nav_pop_back(detail_back);
    }
    s_view = V_LIST;
    s_detail_id = 0;
}

static void detail_back(void)
{
    s_back_pushed = false;
    set_blocked(false);
    s_view = V_LIST;
    s_detail_id = 0;
    if (s_panel) render();
}

static void on_toggle_circle(lv_event_t *e)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    task_item_t t;
    if (copy_task(id, &t)) {
        if (t.done) tasks_reopen_id(id);
        else tasks_complete_id(id);
    }
    s_ui_dirty = false;
    render();
}

static void on_open_detail(lv_event_t *e)
{
    s_detail_id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_view = V_DETAIL;
    push_detail_back();
    render();
}

static void on_toggle_completed_section(lv_event_t *e)
{
    (void)e;
    s_completed_expanded = !s_completed_expanded;
    render();
}

static void on_detail_reopen_or_complete(lv_event_t *e)
{
    (void)e;
    task_item_t t;
    if (copy_task(s_detail_id, &t)) {
        if (t.done) tasks_reopen_id(s_detail_id);
        else tasks_complete_id(s_detail_id);
    }
    s_ui_dirty = false;
    leave_detail();
    render();
}

static void on_detail_delete(lv_event_t *e)
{
    (void)e;
    s_view = V_CONFIRM;
    set_blocked(true);
    render();
}

static void on_detail_edit_open(lv_event_t *e)
{
    (void)e;
    task_item_t t;
    if (copy_task(s_detail_id, &t)) {
        strlcpy(s_edit_title, t.title, sizeof(s_edit_title));
        strlcpy(s_edit_desc, t.desc, sizeof(s_edit_desc));
        s_edit_due_ts = t.due_ts;
        s_edit_reminder = t.reminder;
        s_edit_rep = t.rep;
        s_view = V_EDIT;
        render();
    }
}

static void on_confirm_cancel(lv_event_t *e)
{
    (void)e;
    set_blocked(false);
    s_view = V_DETAIL;
    render();
}

static void on_confirm_delete(lv_event_t *e)
{
    (void)e;
    tasks_delete_id(s_detail_id);
    s_ui_dirty = false;
    leave_detail();
    render();
}

static void on_edit_toggle_reminder(lv_event_t *e)
{
    (void)e;
    s_edit_reminder = !s_edit_reminder;
    render();
}

static void on_edit_cycle_rep(lv_event_t *e)
{
    (void)e;
    s_edit_rep = (task_repeat_t)((s_edit_rep + 1) % 6);
    render();
}

static void on_edit_save(lv_event_t *e)
{
    (void)e;
    tasks_update(s_detail_id, s_edit_title, s_edit_desc, s_edit_due_ts, s_edit_reminder, s_edit_rep);
    s_view = V_DETAIL;
    render();
}

static void on_edit_cancel(lv_event_t *e)
{
    (void)e;
    s_view = V_DETAIL;
    render();
}

static void make_header(const char *title, const char *sub)
{
    lv_obj_t *t = ui_label(s_panel, &font_inter_36, COL_IVORY, title);
    lv_obj_set_pos(t, 24, 26);
    lv_obj_t *s = ui_label(s_panel, &font_inter_20, COL_MUTED, sub);
    lv_obj_set_width(s, 432);
    lv_label_set_long_mode(s, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s, lv_font_get_line_height(lv_obj_get_style_text_font(s, LV_PART_MAIN)));
    lv_obj_set_pos(s, 24, 77);
}

static void make_hit(lv_obj_t *parent, int x, int w, lv_event_cb_t cb, uint32_t id)
{
    lv_obj_t *h = lv_obj_create(parent);
    lv_obj_remove_style_all(h);
    lv_obj_set_size(h, w, 80);
    lv_obj_set_pos(h, x, 0);
    lv_obj_set_clickable(h, true);
    lv_obj_set_scrollable(h, false);
    lv_obj_set_style_bg_color(h, lv_color_hex(COL_IVORY), 0);
    lv_obj_set_style_bg_opa(h, 28, LV_STATE_PRESSED);
    lv_obj_set_style_radius(h, 15, 0);
    lv_obj_add_event_cb(h, cb, LV_EVENT_CLICKED, (void *)(uintptr_t)id);
}

static void build_row(lv_obj_t *list, const task_item_t *t)
{
    lv_obj_t *row = lv_obj_create(list);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, 432, 80);
    lv_obj_set_clickable(row, false);
    lv_obj_set_scrollable(row, false);

    lv_obj_t *card = lv_obj_create(row);
    lv_obj_remove_style_all(card);
    lv_obj_set_size(card, 432, 74);
    lv_obj_set_pos(card, 0, 3);
    lv_obj_set_style_radius(card, 15, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_SURFACE), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(t->conflict ? COL_AMBER : COL_DIVIDER), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_clickable(card, false);
    lv_obj_set_scrollable(card, false);

    // Bolinha de conclusão
    lv_obj_t *ring = lv_obj_create(row);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 30, 30);
    lv_obj_set_pos(ring, 25, 25);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(t->done ? COL_AMBER : COL_MUTED), 0);
    lv_obj_set_clickable(ring, false);
    lv_obj_set_scrollable(ring, false);
    if (t->done) {
        lv_obj_t *ck = ui_label(ring, &font_inter_20, COL_AMBER, LV_SYMBOL_OK);
        lv_obj_center(ck);
    }

    ui_divider(row, 80, 20, 1);

    lv_obj_t *ti = ui_label(row, &font_inter_24, t->done ? COL_MUTED : COL_IVORY, t->title);
    lv_obj_set_width(ti, 290);
    lv_label_set_long_mode(ti, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(ti, lv_font_get_line_height(lv_obj_get_style_text_font(ti, LV_PART_MAIN)));
    lv_obj_set_pos(ti, 97, 14);

    char sub[96];
    if (t->conflict) {
        strlcpy(sub, "Revisar no Segunda Mente ou Lumen", sizeof(sub));
    } else {
        const char *tail = (t->sync_flags & TASK_SYNC_MQTT) ? "" : " · Aguardando envio";
        if (t->done) {
            snprintf(sub, sizeof(sub), "Concluída%s", tail);
        } else if (t->due_ts > 0) {
            char dstr[16], hm[8];
            format_date_short(t->due_ts, dstr, sizeof(dstr));
            format_hhmm(t->due_ts, hm, sizeof(hm));
            const char *bell = t->reminder ? " · " LV_SYMBOL_BELL : "";
            snprintf(sub, sizeof(sub), "Pendente · %s %s%s%s", dstr, hm, bell, tail);
        } else {
            snprintf(sub, sizeof(sub), "Pendente%s", tail);
        }
    }
    lv_obj_t *su = ui_label(row, &font_inter_20, t->conflict ? COL_AMBER : COL_MUTED, sub);
    lv_obj_set_width(su, 290);
    lv_label_set_long_mode(su, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(su, lv_font_get_line_height(lv_obj_get_style_text_font(su, LV_PART_MAIN)));
    lv_obj_set_pos(su, 97, 45);

    lv_obj_t *chev = ui_label(row, &font_inter_20, COL_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_set_pos(chev, 432 - 36, 28);

    // Bolinha conclui a tarefa; tocar no cartão abre detalhes
    make_hit(row, 0, 80, on_toggle_circle, t->id);
    make_hit(row, 80, 352, on_open_detail, t->id);
}

static void render_list(void)
{
    int total = tasks_total_count();
    int pending = tasks_pending_count();
    int done = total - pending;

    char sub[64];
    int n = snprintf(sub, sizeof(sub), "%d pendente%s", pending, pending == 1 ? "" : "s");
    if (done > 0) snprintf(sub + n, sizeof(sub) - (size_t)n, " · %d concluída%s", done, done == 1 ? "" : "s");
    make_header("Tarefas", sub);

    if (total == 0) {
        lv_obj_t *e1 = ui_label(s_panel, &font_inter_24, COL_IVORY, "Nenhuma pendente");
        lv_obj_set_width(e1, 432);
        lv_obj_set_style_text_align(e1, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(e1, 24, 297);
#if defined(CONFIG_APP_PROGRAMACAO) || defined(CONFIG_APP_TRABALHO)
        const char *dica = "Nenhuma tarefa na placa";
#else
        const char *dica = "Diga “anota…”";
#endif
        lv_obj_t *e2 = ui_label(s_panel, &font_inter_24, COL_MUTED, dica);
        lv_obj_set_width(e2, 432);
        lv_obj_set_style_text_align(e2, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(e2, 24, 335);
    } else {
        lv_obj_t *list = lv_obj_create(s_panel);
        lv_obj_remove_style_all(list);
        lv_obj_set_size(list, 432, 280);
        lv_obj_set_pos(list, 24, 116);
        lv_obj_set_scroll_dir(list, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list, 0, 0);

        uint32_t pend_ids[MAX_TASKS];
        uint32_t done_ids[MAX_TASKS];
        int pend_cnt = 0, done_cnt = 0;

        xSemaphoreTake(s_lock, portMAX_DELAY);
        for (int i = 0; i < s_count; i++) {
            if (s_tasks[i].done) done_ids[done_cnt++] = s_tasks[i].id;
            else pend_ids[pend_cnt++] = s_tasks[i].id;
        }
        xSemaphoreGive(s_lock);

        // Renderiza pendentes
        for (int i = 0; i < pend_cnt; i++) {
            task_item_t t;
            if (copy_task(pend_ids[i], &t)) build_row(list, &t);
        }

        // Seção "Concluídas (n)" - começa recolhida
        if (done_cnt > 0) {
            lv_obj_t *hdr = lv_obj_create(list);
            lv_obj_remove_style_all(hdr);
            lv_obj_set_size(hdr, 432, 48);
            lv_obj_set_clickable(hdr, true);
            lv_obj_add_event_cb(hdr, on_toggle_completed_section, LV_EVENT_CLICKED, NULL);

            char htitle[48];
            snprintf(htitle, sizeof(htitle), "%s Concluídas (%d)",
                     s_completed_expanded ? LV_SYMBOL_DOWN : LV_SYMBOL_RIGHT, done_cnt);
            lv_obj_t *hl = ui_label(hdr, &font_inter_20, COL_MUTED, htitle);
            lv_obj_set_pos(hl, 8, 12);

            if (s_completed_expanded) {
                for (int i = 0; i < done_cnt; i++) {
                    task_item_t t;
                    if (copy_task(done_ids[i], &t)) build_row(list, &t);
                }
            }
        }
    }

    int unsynced = tasks_unsynced_count(false);
    if (unsynced > 0) {
        char buf[48];
        snprintf(buf, sizeof(buf), "%d %s aguardando envio", unsynced,
                 unsynced == 1 ? "alteração" : "alterações");
        lv_obj_t *u = ui_label(s_panel, &font_inter_20, COL_MUTED, buf);
        lv_obj_set_width(u, 432);
        lv_obj_set_style_text_align(u, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(u, 24, 408);
    }

#ifndef CONFIG_APP_PROGRAMACAO
    nav_dots_create(s_panel, NAV_TAREFAS, false);
#endif
}

static void format_updated(int64_t ts, char *out, size_t len)
{
    if (ts <= 1700000000) {
        out[0] = '\0';
        return;
    }
    time_t now = time(NULL);
    struct tm a, b;
    time_t tt = (time_t)ts;
    localtime_r(&tt, &a);
    localtime_r(&now, &b);
    if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) {
        strlcpy(out, "Atualizada hoje", len);
    } else if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday - 1) {
        strlcpy(out, "Atualizada ontem", len);
    } else {
        snprintf(out, len, "Atualizada em %02d/%02d", a.tm_mday, a.tm_mon + 1);
    }
}

static const char *repeat_str(task_repeat_t rep)
{
    switch (rep) {
    case TASK_REC_DAILY: return "Todos os dias";
    case TASK_REC_WEEKDAYS: return "Dias úteis";
    case TASK_REC_WEEKENDS: return "Fim de semana";
    case TASK_REC_WEEKLY: return "Semanal";
    case TASK_REC_MONTHLY: return "Mensal";
    default: return "Não repete";
    }
}

static void make_action(int x, const char *text, uint32_t col, lv_event_cb_t cb)
{
    lv_obj_t *b = ui_button(s_panel, 208, 80, 15, COL_SURFACE, COL_DIVIDER, 1, &font_inter_24, col, text, cb, NULL);
    lv_obj_set_pos(b, x, 376);
}

static void render_detail(const task_item_t *t, bool confirm)
{
    if (confirm) {
        make_header("Apagar tarefa?", t->title);
    } else {
        char sub[128];
        char upd[32];
        format_updated(t->updated_at, upd, sizeof(upd));
        char hm[48] = "";
        if (t->due_ts > 0) {
            char dstr[16], h[8];
            format_date_short(t->due_ts, dstr, sizeof(dstr));
            format_hhmm(t->due_ts, h, sizeof(h));
            snprintf(hm, sizeof(hm), " · %s %s", dstr, h);
        }
        snprintf(sub, sizeof(sub), "%s%s%s%s", t->done ? "Concluída" : "Pendente", hm,
                 upd[0] ? " · " : "", upd);
        make_header("Tarefa", sub);
    }
    ui_divider(s_panel, 24, 114, 432);

    if (confirm) {
        lv_obj_t *body = ui_label(s_panel, &font_inter_24, COL_IVORY,
                                  "Some também no Lumen e no celular quando sincronizar.");
        lv_obj_set_width(body, 432);
        lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_line_space(body, 14, 0);
        lv_obj_set_pos(body, 24, 142);

        make_action(24, "Cancelar", COL_IVORY, on_confirm_cancel);
        make_action(248, "Apagar", COL_RED, on_confirm_delete);
        return;
    }

    // Detalhes da tarefa com campos de título, descrição, dia/hora, lembrete e aviso de conflito
    lv_obj_t *box = lv_obj_create(s_panel);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 432, 230);
    lv_obj_set_pos(box, 24, 126);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box, 10, 0);

    if (t->conflict) {
        lv_obj_t *cbadge = ui_label(box, &font_inter_20, COL_AMBER,
                                    LV_SYMBOL_WARNING " Conflito: Revisar no Segunda Mente ou Lumen");
        lv_obj_set_width(cbadge, 432);
        lv_label_set_long_mode(cbadge, LV_LABEL_LONG_MODE_WRAP);
    }

    lv_obj_t *tlbl = ui_label(box, &font_inter_24, COL_IVORY, t->title);
    lv_obj_set_width(tlbl, 432);
    lv_label_set_long_mode(tlbl, LV_LABEL_LONG_MODE_WRAP);

    if (t->desc[0]) {
        lv_obj_t *dlbl = ui_label(box, &font_inter_20, COL_MUTED, t->desc);
        lv_obj_set_width(dlbl, 432);
        lv_label_set_long_mode(dlbl, LV_LABEL_LONG_MODE_WRAP);
    }

    if (t->due_ts > 0) {
        char dstr[16], hm[8], lmb[64];
        format_date_short(t->due_ts, dstr, sizeof(dstr));
        format_hhmm(t->due_ts, hm, sizeof(hm));
        snprintf(lmb, sizeof(lmb), "%s %s · Lembrete: %s", dstr, hm, t->reminder ? "Ativado" : "Desligado");
        lv_obj_t *lbl_due = ui_label(box, &font_inter_20, COL_MUTED, lmb);
        lv_obj_set_width(lbl_due, 432);
    }

    if (t->rep != TASK_REC_NONE) {
        char rstr[48];
        snprintf(rstr, sizeof(rstr), "Repetição: %s", repeat_str(t->rep));
        lv_obj_t *rlbl = ui_label(box, &font_inter_20, COL_MUTED, rstr);
        lv_obj_set_width(rlbl, 432);
    }

    // Botão de editar para abrir formulário de edição
    lv_obj_t *bedit = ui_button(box, 432, 48, 12, COL_SURFACE, COL_DIVIDER, 1,
                                &font_inter_20, COL_IVORY, LV_SYMBOL_EDIT " Editar detalhes",
                                on_detail_edit_open, NULL);
    (void)bedit;

    make_action(24, "Apagar", COL_RED, on_detail_delete);
    make_action(248, t->done ? "Reabrir" : "Concluir", COL_AMBER, on_detail_reopen_or_complete);
}

static void render_edit(void)
{
    make_header("Editar Tarefa", s_edit_title);
    ui_divider(s_panel, 24, 114, 432);

    lv_obj_t *box = lv_obj_create(s_panel);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, 432, 240);
    lv_obj_set_pos(box, 24, 126);
    lv_obj_set_scroll_dir(box, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box, 12, 0);

    lv_obj_t *t_title = ui_label(box, &font_inter_24, COL_IVORY, s_edit_title);
    lv_obj_set_width(t_title, 432);

    if (s_edit_desc[0]) {
        lv_obj_t *t_desc = ui_label(box, &font_inter_20, COL_MUTED, s_edit_desc);
        lv_obj_set_width(t_desc, 432);
    }

    // Lembrete toggle
    char rem_txt[64];
    snprintf(rem_txt, sizeof(rem_txt), "Lembrete: %s", s_edit_reminder ? "Ligado" : "Desligado");
    ui_button(box, 432, 54, 12, COL_SURFACE, COL_DIVIDER, 1, &font_inter_20,
              s_edit_reminder ? COL_AMBER : COL_MUTED, rem_txt, on_edit_toggle_reminder, NULL);

    // Recorrência cycle
    char rep_txt[64];
    snprintf(rep_txt, sizeof(rep_txt), "Repetir: %s", repeat_str(s_edit_rep));
    ui_button(box, 432, 54, 12, COL_SURFACE, COL_DIVIDER, 1, &font_inter_20,
              COL_IVORY, rep_txt, on_edit_cycle_rep, NULL);

    make_action(24, "Cancelar", COL_IVORY, on_edit_cancel);
    make_action(248, "Salvar", COL_AMBER, on_edit_save);
}

static void render(void)
{
    if (!s_panel) return;
    lv_obj_clean(s_panel);

    task_item_t t = {0};
    if (s_view != V_LIST && !copy_task(s_detail_id, &t)) {
        leave_detail();
    }
    switch (s_view) {
    case V_DETAIL: render_detail(&t, false); break;
    case V_CONFIRM: render_detail(&t, true); break;
    case V_EDIT: render_edit(); break;
    default: render_list(); break;
    }
}

void tasks_ui_open(void)
{
    if (s_panel) return;

    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_panel, true);
    lv_obj_set_scrollable(s_panel, false);
    s_view = V_LIST;
    s_detail_id = 0;
    s_completed_expanded = false;
    s_ui_dirty = false;
    render();
}

void tasks_ui_close(void)
{
    leave_detail();
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
}

bool tasks_ui_is_open(void)
{
    return s_panel != NULL;
}

void tasks_ui_refresh_if_dirty(void)
{
    if (!s_ui_dirty) return;
    s_ui_dirty = false;
    if (s_panel) render();
}
