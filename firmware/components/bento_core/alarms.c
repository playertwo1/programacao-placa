#include "ui_common.h"
#include "alarms.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "nav.h"
#include "persist.h"

#define MAX_ALARMS 16
#define JSON_MAX   16384
#define MAX_SNOOZE_COUNT 5

typedef struct {
    uint32_t id;
    int hour;
    int min;
    alarm_repeat_mode_t rep_mode;
    uint8_t days_mask;    // bit 0=Dom..bit 6=Sab
    uint8_t month_day;    // 1..31
    int8_t pos_week;      // 1=1ª, 2=2ª, 3=3ª, 4=4ª, -1=última
    uint8_t pos_wday;     // 0=Dom..6=Sab
    bool enabled;
    int64_t last_key;
    int snooze_count;     // adiamentos nesta ocorrência (máx 5)
    int64_t snooze_until; // timestamp até o qual está adiado
    uint32_t orbit_id;    // >0 = sincronizado do Orbit
    char label[64];
} alarm_item_t;

static const char *TAG = "alarms";

static EXT_RAM_BSS_ATTR alarm_item_t s_alarms[MAX_ALARMS];
static int s_count = 0;
static uint32_t s_next_id = 1;
static uint32_t s_versao = 0;
static SemaphoreHandle_t s_lock;
static persist_debounce_t s_save_db;
static const persist_legacy_t k_legacy = { .ns = "alarms", .key = "list", .is_blob = false };

// Preferência persistida de duração do Snooze em segundos (padrão 600s = 10 min)
static int s_snooze_duration_sec = 600;

// Ocorrências perdidas enquanto o Bento estava desligado (fila pequena, devolvida por alarms_take_missed)
#define MAX_MISSED 4
typedef struct {
    uint32_t id;
    int64_t when_ts;
    char label[64];
} missed_item_t;

static time_t s_last_saved_time = 0;   // último "saved_time" persistido (lido no boot)
static bool s_missed_scanned = false;  // varredura já feita (só roda uma vez, com a hora válida)
static missed_item_t s_missed[MAX_MISSED];
static int s_missed_n = 0;
static int s_missed_pos = 0;

static lv_obj_t *s_panel = NULL;

static int days_in_month(int year, int mon_1_to_12)
{
    static const int k_days[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (mon_1_to_12 < 1 || mon_1_to_12 > 12) return 30;
    int d = k_days[mon_1_to_12 - 1];
    if (mon_1_to_12 == 2) {
        bool leap = (year % 4 == 0 && (year % 100 != 0 || year % 400 == 0));
        if (leap) d = 29;
    }
    return d;
}

// Verifica se a data atual bate com a posição semanal do mês (ex: 1ª segunda, última sexta)
static bool match_monthly_pos(const struct tm *tm, int8_t pos_week, uint8_t target_wday)
{
    if (tm->tm_wday != (int)target_wday) return false;
    int mday = tm->tm_mday;
    int max_days = days_in_month(tm->tm_year + 1900, tm->tm_mon + 1);

    if (pos_week == -1) {
        // Última ocorrência desse dia da semana no mês se somar 7 passar do fim do mês
        return (mday + 7 > max_days);
    } else if (pos_week >= 1 && pos_week <= 4) {
        int nth = (mday - 1) / 7 + 1;
        return (nth == pos_week);
    }
    return false;
}

static void format_repeat(const alarm_item_t *a, char *out, size_t len)
{
    if (!out || len == 0) return;
    static const char *const k_days[7] = {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sáb"};

    switch (a->rep_mode) {
    case ALARM_REP_ONCE:
        strlcpy(out, "Uma vez", len);
        break;
    case ALARM_REP_DAILY:
        strlcpy(out, "Todos os dias", len);
        break;
    case ALARM_REP_WEEKDAYS:
        strlcpy(out, "Seg a Sex", len);
        break;
    case ALARM_REP_WEEKENDS:
        strlcpy(out, "Fim de semana", len);
        break;
    case ALARM_REP_WEEKLY_DAY:
        if (a->pos_wday < 7) {
            snprintf(out, len, "Toda %s", k_days[a->pos_wday]);
        } else {
            strlcpy(out, "Semanal", len);
        }
        break;
    case ALARM_REP_MONTHLY_DAY:
        snprintf(out, len, "Todo dia %d", a->month_day ? a->month_day : 1);
        break;
    case ALARM_REP_MONTHLY_POS: {
        const char *wstr = (a->pos_week == -1) ? "Última" :
                           (a->pos_week == 1) ? "1ª" :
                           (a->pos_week == 2) ? "2ª" :
                           (a->pos_week == 3) ? "3ª" : "4ª";
        snprintf(out, len, "%s %s do mês", wstr, (a->pos_wday < 7) ? k_days[a->pos_wday] : "feira");
        break;
    }
    case ALARM_REP_CUSTOM_DAYS:
    default: {
        uint8_t m = a->days_mask & 0x7F;
        if (m == 0) {
            strlcpy(out, "Uma vez", len);
            return;
        }
        if (m == 0x7F) {
            strlcpy(out, "Todos os dias", len);
            return;
        }
        if (m == 0x3E) {
            strlcpy(out, "Seg a Sex", len);
            return;
        }
        if (m == 0x41) {
            strlcpy(out, "Fim de semana", len);
            return;
        }
        size_t pos = 0;
        out[0] = '\0';
        for (int d = 0; d < 7; d++) {
            if (!(m & (1u << d))) continue;
            int n = snprintf(out + pos, len - pos, "%s%s", pos ? " " : "", k_days[d]);
            if (n <= 0 || (size_t)n >= len - pos) break;
            pos += (size_t)n;
        }
        break;
    }
    }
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
    cJSON_AddNumberToObject(root, "snooze_sec", s_snooze_duration_sec);
    // Sem hora válida (relógio ainda não sincronizado), preserva o saved_time anterior em vez de gravar lixo
    time_t save_now = time(NULL);
    if (save_now <= 1700000000) save_now = s_last_saved_time;
    cJSON_AddNumberToObject(root, "saved_time", (double)save_now);

    cJSON *arr = cJSON_AddArrayToObject(root, "items");
    for (int i = 0; i < s_count; i++) {
        cJSON *it = cJSON_CreateObject();
        cJSON_AddNumberToObject(it, "i", (double)s_alarms[i].id);
        cJSON_AddNumberToObject(it, "h", s_alarms[i].hour);
        cJSON_AddNumberToObject(it, "m", s_alarms[i].min);
        cJSON_AddNumberToObject(it, "rm", (int)s_alarms[i].rep_mode);
        cJSON_AddNumberToObject(it, "d", s_alarms[i].days_mask);
        cJSON_AddNumberToObject(it, "mday", s_alarms[i].month_day);
        cJSON_AddNumberToObject(it, "pweek", s_alarms[i].pos_week);
        cJSON_AddNumberToObject(it, "pwday", s_alarms[i].pos_wday);
        cJSON_AddNumberToObject(it, "e", s_alarms[i].enabled ? 1 : 0);
        cJSON_AddNumberToObject(it, "k", (double)s_alarms[i].last_key);
        cJSON_AddNumberToObject(it, "snzc", s_alarms[i].snooze_count);
        if (s_alarms[i].snooze_until > 0) cJSON_AddNumberToObject(it, "snzu", (double)s_alarms[i].snooze_until);
        if (s_alarms[i].orbit_id > 0) cJSON_AddNumberToObject(it, "orb", (double)s_alarms[i].orbit_id);
        cJSON_AddStringToObject(it, "l", s_alarms[i].label);
        cJSON_AddItemToArray(arr, it);
    }
    xSemaphoreGive(s_lock);

    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return;

    if (persist_save("alarms", json)) persist_drop_legacy(&k_legacy);
    else ESP_LOGW(TAG, "falha ao salvar alarmes");
    free(json);
}

static void schedule_save(void)
{
    s_versao++;
    persist_debounce_kick(&s_save_db);
}

void alarms_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    persist_debounce_init(&s_save_db, "alarms_save", on_save_timer);

    s_count = 0;
    s_next_id = 1;
    s_last_saved_time = 0;
    s_missed_scanned = false;
    s_missed_n = 0;
    s_missed_pos = 0;

    char *json = persist_load("alarms", JSON_MAX, &k_legacy);
    if (json) {
        cJSON *root = cJSON_Parse(json);
        if (root) {
            cJSON *ver = cJSON_GetObjectItem(root, "v");
            s_formato_novo = cJSON_IsNumber(ver) && ver->valueint > PERSIST_FORMATO;
            if (s_formato_novo) ESP_LOGW(TAG, "alarms.json é do formato %d (este firmware entende %d): leitura só", ver->valueint, PERSIST_FORMATO);
            cJSON *nxt = cJSON_GetObjectItem(root, "next");
            if (cJSON_IsNumber(nxt) && nxt->valuedouble >= 1) {
                s_next_id = (uint32_t)nxt->valuedouble;
            }
            cJSON *snz = cJSON_GetObjectItem(root, "snooze_sec");
            if (cJSON_IsNumber(snz) && snz->valueint >= 60 && snz->valueint <= 3600) {
                s_snooze_duration_sec = snz->valueint;
            }
            cJSON *stm = cJSON_GetObjectItem(root, "saved_time");
            if (cJSON_IsNumber(stm) && stm->valuedouble > 1700000000) {
                s_last_saved_time = (time_t)stm->valuedouble;
            }

            cJSON *arr = cJSON_GetObjectItem(root, "items");
            if (cJSON_IsArray(arr)) {
                int n = cJSON_GetArraySize(arr);
                for (int i = 0; i < n && s_count < MAX_ALARMS; i++) {
                    cJSON *it = cJSON_GetArrayItem(arr, i);
                    cJSON *hr = cJSON_GetObjectItem(it, "h");
                    cJSON *mn = cJSON_GetObjectItem(it, "m");
                    if (!cJSON_IsNumber(hr) || !cJSON_IsNumber(mn)) continue;
                    int hour = hr->valueint;
                    int min = mn->valueint;
                    if (hour < 0 || hour > 23 || min < 0 || min > 59) continue;

                    cJSON *id = cJSON_GetObjectItem(it, "i");
                    cJSON *rm = cJSON_GetObjectItem(it, "rm");
                    cJSON *dm = cJSON_GetObjectItem(it, "d");
                    cJSON *mday = cJSON_GetObjectItem(it, "mday");
                    cJSON *pweek = cJSON_GetObjectItem(it, "pweek");
                    cJSON *pwday = cJSON_GetObjectItem(it, "pwday");
                    cJSON *en = cJSON_GetObjectItem(it, "e");
                    cJSON *lk = cJSON_GetObjectItem(it, "k");
                    cJSON *snzc = cJSON_GetObjectItem(it, "snzc");
                    cJSON *snzu = cJSON_GetObjectItem(it, "snzu");
                    cJSON *orb = cJSON_GetObjectItem(it, "orb");
                    const char *lbl = cJSON_GetStringValue(cJSON_GetObjectItem(it, "l"));

                    uint32_t aid = (cJSON_IsNumber(id) && id->valuedouble >= 1)
                                       ? (uint32_t)id->valuedouble
                                       : s_next_id++;
                    if (aid >= s_next_id) s_next_id = aid + 1;

                    alarm_item_t *a = &s_alarms[s_count];
                    a->id = aid;
                    a->hour = hour;
                    a->min = min;
                    a->days_mask = cJSON_IsNumber(dm) ? (uint8_t)(dm->valueint & 0x7F) : 0;
                    if (cJSON_IsNumber(rm)) {
                        a->rep_mode = (alarm_repeat_mode_t)rm->valueint;
                    } else {
                        // Compatibilidade retroativa com legacy days_mask
                        if (a->days_mask == 0) a->rep_mode = ALARM_REP_ONCE;
                        else if (a->days_mask == 0x7F) a->rep_mode = ALARM_REP_DAILY;
                        else if (a->days_mask == 0x3E) a->rep_mode = ALARM_REP_WEEKDAYS;
                        else if (a->days_mask == 0x41) a->rep_mode = ALARM_REP_WEEKENDS;
                        else a->rep_mode = ALARM_REP_CUSTOM_DAYS;
                    }
                    a->month_day = cJSON_IsNumber(mday) ? (uint8_t)mday->valueint : 1;
                    a->pos_week = cJSON_IsNumber(pweek) ? (int8_t)pweek->valueint : 1;
                    a->pos_wday = cJSON_IsNumber(pwday) ? (uint8_t)pwday->valueint : 1;
                    a->enabled = !cJSON_IsNumber(en) || en->valueint != 0;
                    a->last_key = cJSON_IsNumber(lk) ? (int64_t)lk->valuedouble : -1;
                    a->snooze_count = cJSON_IsNumber(snzc) ? snzc->valueint : 0;
                    a->snooze_until = (cJSON_IsNumber(snzu) && snzu->valuedouble > 0)
                                          ? (int64_t)snzu->valuedouble : 0;
                    a->orbit_id = (cJSON_IsNumber(orb) && orb->valuedouble >= 1)
                                      ? (uint32_t)orb->valuedouble : 0;
                    strlcpy(a->label, (lbl && lbl[0]) ? lbl : "Alarme", sizeof(a->label));
                    s_count++;
                }
            }
            cJSON_Delete(root);
        }
        free(json);
    }

    // A detecção de ocorrências perdidas é preguiçosa (alarms_take_missed): aqui a hora costuma estar inválida
    ESP_LOGI(TAG, "alarmes carregados: %d", s_count);
}

int alarms_get_snooze_duration_sec(void)
{
    return s_snooze_duration_sec;
}

void alarms_set_snooze_duration_sec(int sec)
{
    if (sec < 60) sec = 60;
    if (sec > 3600) sec = 3600;
    s_snooze_duration_sec = sec;
    schedule_save();
}

bool alarms_add_full(int hour, int min, alarm_repeat_mode_t mode, uint8_t days_mask,
                     uint8_t month_day, int8_t pos_week, uint8_t pos_wday, const char *label)
{
    if (!s_lock) return false;
    if (hour < 0 || hour > 23 || min < 0 || min > 59) return false;

    const char *clean = label;
    if (clean) {
        while (*clean == ' ' || *clean == '\t' || *clean == '\r' || *clean == '\n') clean++;
    }
    if (!clean || !clean[0]) clean = "Alarme";

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count >= MAX_ALARMS) {
        xSemaphoreGive(s_lock);
        return false;
    }
    alarm_item_t *a = &s_alarms[s_count];
    memset(a, 0, sizeof *a);
    a->id = s_next_id++;
    a->hour = hour;
    a->min = min;
    a->rep_mode = mode;
    a->days_mask = days_mask & 0x7F;
    a->month_day = month_day ? month_day : 1;
    a->pos_week = pos_week;
    a->pos_wday = pos_wday;
    a->enabled = true;
    a->last_key = -1;
    a->snooze_count = 0;
    a->snooze_until = 0;
    strlcpy(a->label, clean, sizeof(a->label));
    s_count++;
    xSemaphoreGive(s_lock);

    schedule_save();
    return true;
}

bool alarms_add(int hour, int min, uint8_t days_mask, const char *label)
{
    alarm_repeat_mode_t mode = ALARM_REP_ONCE;
    uint8_t m = days_mask & 0x7F;
    if (m == 0x7F) mode = ALARM_REP_DAILY;
    else if (m == 0x3E) mode = ALARM_REP_WEEKDAYS;
    else if (m == 0x41) mode = ALARM_REP_WEEKENDS;
    else if (m != 0) mode = ALARM_REP_CUSTOM_DAYS;

    return alarms_add_full(hour, min, mode, m, 1, 1, 1, label);
}

bool alarms_update(uint32_t id, int hour, int min, alarm_repeat_mode_t mode, uint8_t days_mask,
                   uint8_t month_day, int8_t pos_week, uint8_t pos_wday, const char *label)
{
    if (!s_lock) return false;
    if (hour < 0 || hour > 23 || min < 0 || min > 59) return false;

    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            s_alarms[i].hour = hour;
            s_alarms[i].min = min;
            s_alarms[i].rep_mode = mode;
            s_alarms[i].days_mask = days_mask & 0x7F;
            s_alarms[i].month_day = month_day ? month_day : 1;
            s_alarms[i].pos_week = pos_week;
            s_alarms[i].pos_wday = pos_wday;
            if (label && label[0]) strlcpy(s_alarms[i].label, label, sizeof(s_alarms[i].label));
            s_alarms[i].snooze_count = 0;
            s_alarms[i].snooze_until = 0;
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

bool alarms_remove_match(const char *query)
{
    if (!query || !query[0] || !s_lock) return false;

    char qnorm[64];
    normalize_pt(query, qnorm, sizeof(qnorm));
    if (!qnorm[0]) return false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int hit = -1;
    if (is_digits_only(qnorm)) {
        int idx = atoi(qnorm) - 1;
        if (idx >= 0 && idx < s_count) hit = idx;
    }
    if (hit < 0) {
        char lnorm[64];
        char hhmm[8];
        for (int i = 0; i < s_count; i++) {
            normalize_pt(s_alarms[i].label, lnorm, sizeof(lnorm));
            snprintf(hhmm, sizeof(hhmm), "%02d:%02d", s_alarms[i].hour, s_alarms[i].min);
            if (strstr(lnorm, qnorm) != NULL || strstr(hhmm, qnorm) != NULL) {
                hit = i;
                break;
            }
        }
    }
    if (hit >= 0) {
        if (hit < s_count - 1) {
            memmove(&s_alarms[hit], &s_alarms[hit + 1],
                    (size_t)(s_count - 1 - hit) * sizeof(alarm_item_t));
        }
        s_count--;
    }
    xSemaphoreGive(s_lock);

    if (hit >= 0) schedule_save();
    return hit >= 0;
}

int alarms_count(void)
{
    if (!s_lock) return s_count;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int c = s_count;
    xSemaphoreGive(s_lock);
    return c;
}

void alarms_format_for_prompt(char *buf, size_t len)
{
    if (!buf || len == 0) return;
    buf[0] = '\0';
    if (!s_lock) return;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_count == 0) {
        strlcpy(buf, "Nenhum alarme cadastrado.", len);
        xSemaphoreGive(s_lock);
        return;
    }
    size_t pos = 0;
    for (int i = 0; i < s_count && pos + 24 < len; i++) {
        char rep[40];
        format_repeat(&s_alarms[i], rep, sizeof(rep));
        int n = snprintf(buf + pos, len - pos, "%s%d. %02d:%02d (%s, %s) - %s",
                         pos ? "\n" : "", i + 1,
                         s_alarms[i].hour, s_alarms[i].min,
                         rep, s_alarms[i].enabled ? "ativo" : "desativado",
                         s_alarms[i].label);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    xSemaphoreGive(s_lock);
}

int alarms_dump_lines(char *buf, size_t len)
{
    if (!buf || len == 0) return 0;
    buf[0] = '\0';
    if (!s_lock) return 0;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t pos = 0;
    for (int i = 0; i < s_count && pos + 16 < len; i++) {
        int n = snprintf(buf + pos, len - pos, "!ALARM %lu %02d:%02d rep=%d en=%d %s\n",
                         (unsigned long)s_alarms[i].id,
                         s_alarms[i].hour,
                         s_alarms[i].min,
                         (int)s_alarms[i].rep_mode,
                         s_alarms[i].enabled ? 1 : 0,
                         s_alarms[i].label);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
    int tot = s_count;
    xSemaphoreGive(s_lock);
    return tot;
}

void alarms_clear_all(void)
{
    if (!s_lock) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_count = 0;
    s_next_id = 1;
    xSemaphoreGive(s_lock);
    schedule_save();
}

static bool check_repeat_match(const alarm_item_t *a, const struct tm *tm)
{
    switch (a->rep_mode) {
    case ALARM_REP_ONCE:
        return true;
    case ALARM_REP_DAILY:
        return true;
    case ALARM_REP_WEEKDAYS:
        return (tm->tm_wday >= 1 && tm->tm_wday <= 5);
    case ALARM_REP_WEEKENDS:
        return (tm->tm_wday == 0 || tm->tm_wday == 6);
    case ALARM_REP_WEEKLY_DAY:
        return (tm->tm_wday == (int)a->pos_wday);
    case ALARM_REP_MONTHLY_DAY: {
        int target = a->month_day;
        int max_days = days_in_month(tm->tm_year + 1900, tm->tm_mon + 1);
        if (target > max_days) target = max_days; // Em meses sem o dia escolhido (ex: 31 em fev), tocar no último dia
        return (tm->tm_mday == target);
    }
    case ALARM_REP_MONTHLY_POS:
        return match_monthly_pos(tm, a->pos_week, a->pos_wday);
    case ALARM_REP_CUSTOM_DAYS:
    default:
        return (a->days_mask & (1u << tm->tm_wday)) != 0;
    }
}

// Próxima ocorrência do alarme depois de `now` (conta adiado); 0 se não houver em 32 dias.
static time_t proxima_ocorrencia(const alarm_item_t *a, time_t now)
{
    if (a->snooze_until > now) return (time_t)a->snooze_until;
    for (int d = 0; d < 32; d++) {
        struct tm tm;
        time_t dia = now + (time_t)d * 86400;
        localtime_r(&dia, &tm);
        tm.tm_hour = a->hour; tm.tm_min = a->min; tm.tm_sec = 0; tm.tm_isdst = -1;
        time_t t = mktime(&tm);
        if (t > now && check_repeat_match(a, &tm)) return t;
    }
    return 0;
}

int alarms_proximos(time_t now, alarm_proximo_t *out, int max)
{
    if (!s_lock || now <= 1700000000 || !out || max <= 0) return 0;
    int n = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        const alarm_item_t *a = &s_alarms[i];
        if (!a->enabled) continue;
        time_t t = proxima_ocorrencia(a, now);
        if (!t) continue;
        int k;
        if (n < max) k = n++;
        else if (t < out[max - 1].quando) k = max - 1;
        else continue;
        while (k > 0 && out[k - 1].quando > t) { out[k] = out[k - 1]; k--; }
        out[k].quando = t;
        snprintf(out[k].rotulo, sizeof out[k].rotulo, "%s", a->label);
    }
    xSemaphoreGive(s_lock);
    return n;
}

bool alarms_next(time_t now, time_t *when, char *label, size_t len)
{
    alarm_proximo_t p;
    if (alarms_proximos(now, &p, 1) < 1) return false;
    if (when) *when = p.quando;
    if (label && len) snprintf(label, len, "%s", p.rotulo);
    return true;
}

bool alarms_poll_due(time_t now, uint32_t *out_id, char *out_label, size_t len,
                     char *out_repeat, size_t rep_len)
{
    if (out_id) *out_id = 0;
    if (out_label && len > 0) out_label[0] = '\0';
    if (out_repeat && rep_len > 0) out_repeat[0] = '\0';
    if (now <= 1700000000 || !s_lock) return false;

    static time_t s_last_poll;
    bool fired = false;
    bool fired_dirty = false; // mudou estado persistido sem disparar (ex.: snooze limpo)
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int span = 0;
    if (s_last_poll > 0 && now > s_last_poll) {
        span = (int)((now / 60) - (s_last_poll / 60));
        if (span > 10) span = 10;
    }
    for (int k = span; k >= 0 && !fired; k--) {
        time_t t = now - (time_t)k * 60;
        struct tm tm;
        localtime_r(&t, &tm);
        int64_t cur_key = (int64_t)(tm.tm_year + 1900) * 1000000LL
                          + (int64_t)tm.tm_yday * 1440LL
                          + (int64_t)tm.tm_hour * 60LL
                          + (int64_t)tm.tm_min;
        for (int i = 0; i < s_count; i++) {
            alarm_item_t *a = &s_alarms[i];
            if (!a->enabled) continue;

            // Se está adiado por snooze, verifica se o snooze venceu
            if (a->snooze_until > 0) {
                // Relógio voltou para trás: um adiamento muito além da duração configurada não pode travar o alarme
                if (a->snooze_until > (int64_t)now + s_snooze_duration_sec + 60) {
                    a->snooze_until = (int64_t)now; // toca agora, na mesma passada
                    fired_dirty = true;
                }
                if (now >= a->snooze_until) {
                    a->snooze_until = 0;
                    a->last_key = cur_key;
                    if (out_id) *out_id = a->id;
                    if (out_label && len > 0) strlcpy(out_label, a->label, len);
                    if (out_repeat && rep_len > 0) format_repeat(a, out_repeat, rep_len);
                    fired = true;
                    break;
                }
                continue;
            }

            if (a->hour != tm.tm_hour || a->min != tm.tm_min) continue;
            if (!check_repeat_match(a, &tm)) continue;
            if (a->last_key == cur_key) continue;

            a->last_key = cur_key;
            a->snooze_count = 0; // nova ocorrência original zera contador de snooze
            if (out_id) *out_id = a->id;
            if (out_label && len > 0) strlcpy(out_label, a->label, len);
            if (out_repeat && rep_len > 0) format_repeat(a, out_repeat, rep_len);
            fired = true;
            break;
        }
    }
    if (!fired) s_last_poll = now;
    xSemaphoreGive(s_lock);

    if (fired || fired_dirty) schedule_save();
    return fired;
}

// Chave de ocorrência (mesma fórmula de alarms_poll_due)
static int64_t occurrence_key(const struct tm *tm)
{
    return (int64_t)(tm->tm_year + 1900) * 1000000LL
           + (int64_t)tm->tm_yday * 1440LL
           + (int64_t)tm->tm_hour * 60LL
           + (int64_t)tm->tm_min;
}

// Varre (saved_time, now-60], no máximo 7 dias, atrás de ocorrências que não tocaram. Chamar com s_lock tomado.
static void scan_missed_locked(time_t now)
{
    time_t from = s_last_saved_time;
    time_t to = now - 60;
    if (from < now - 7 * 86400) from = now - 7 * 86400;
    s_missed_n = 0;
    s_missed_pos = 0;
    if (to <= from) return;

    for (int i = 0; i < s_count; i++) {
        alarm_item_t *a = &s_alarms[i];
        if (!a->enabled) continue;
        if (a->snooze_until > 0) continue; // adiado: já tem ocorrência em andamento

        struct tm base;
        localtime_r(&from, &base);
        for (int d = 0; d <= 8; d++) {
            struct tm tm = base;
            tm.tm_mday += d;
            tm.tm_hour = a->hour;
            tm.tm_min = a->min;
            tm.tm_sec = 0;
            tm.tm_isdst = -1;
            time_t occ = mktime(&tm); // normaliza e recalcula wday/yday
            if (occ == (time_t)-1) continue;
            if (occ <= from || occ > to) continue;
            if (tm.tm_hour != a->hour || tm.tm_min != a->min) continue; // hora inexistente (salto de DST)
            if (!check_repeat_match(a, &tm)) continue;
            int64_t key = occurrence_key(&tm);
            if (a->last_key >= key) continue;

            // Insere ordenado por horário; se a fila encher, descarta a mais antiga
            missed_item_t it = { .id = a->id, .when_ts = (int64_t)occ };
            strlcpy(it.label, a->label, sizeof(it.label));
            if (s_missed_n == MAX_MISSED) {
                if (it.when_ts <= s_missed[0].when_ts) continue;
                memmove(&s_missed[0], &s_missed[1], sizeof(s_missed[0]) * (MAX_MISSED - 1));
                s_missed_n--;
            }
            int pos = s_missed_n;
            while (pos > 0 && s_missed[pos - 1].when_ts > it.when_ts) {
                s_missed[pos] = s_missed[pos - 1];
                pos--;
            }
            s_missed[pos] = it;
            s_missed_n++;
        }
    }
}

bool alarms_take_missed(uint32_t *out_id, char *out_label, size_t len, int64_t *out_when_ts)
{
    if (out_id) *out_id = 0;
    if (out_label && len > 0) out_label[0] = '\0';
    if (out_when_ts) *out_when_ts = 0;
    if (!s_lock) return false;

    bool got = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!s_missed_scanned) {
        time_t now = time(NULL);
        if (now <= 1700000000) { // hora ainda inválida: tenta de novo mais tarde
            xSemaphoreGive(s_lock);
            return false;
        }
        s_missed_scanned = true;
        if (s_last_saved_time > 1700000000) scan_missed_locked(now);
    }
    if (s_missed_pos < s_missed_n) {
        missed_item_t *m = &s_missed[s_missed_pos++];
        if (out_id) *out_id = m->id;
        if (out_label && len > 0) strlcpy(out_label, m->label, len);
        if (out_when_ts) *out_when_ts = m->when_ts;
        // Marca como já reportada (evita repetir); ONCE continua habilitado até a UI chamar alarms_complete_id
        for (int i = 0; i < s_count; i++) {
            if (s_alarms[i].id == m->id) {
                struct tm tm;
                time_t occ = (time_t)m->when_ts;
                localtime_r(&occ, &tm);
                int64_t key = occurrence_key(&tm);
                if (s_alarms[i].last_key < key) s_alarms[i].last_key = key;
                break;
            }
        }
        got = true;
    }
    xSemaphoreGive(s_lock);

    if (got) schedule_save();
    return got;
}

// Concluir/Parar alarme: desliga se 'Uma vez', zera snooze e preserva ocorrências futuras se repetitivo
bool alarms_complete_id(uint32_t id)
{
    if (!s_lock) return false;
    bool found = false;
    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            found = true;
            s_alarms[i].snooze_count = 0;
            s_alarms[i].snooze_until = 0;
            if (s_alarms[i].rep_mode == ALARM_REP_ONCE && s_alarms[i].enabled) {
                s_alarms[i].enabled = false;
                changed = true;
            }
            break;
        }
    }
    xSemaphoreGive(s_lock);

    if (changed) schedule_save();
    return found;
}

// Adiar (snooze): adia até 5 vezes por ocorrência; no 5º adiamento, silencia o toque atual e preserva ocorrências futuras
bool alarms_snooze_occurrence(uint32_t id, bool *out_limit_reached)
{
    if (!s_lock) return false;
    bool hit = false;
    if (out_limit_reached) *out_limit_reached = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            hit = true;
            if (s_alarms[i].snooze_count >= MAX_SNOOZE_COUNT) {
                // Limite atingido: silencia o toque atual e preserva ocorrências futuras
                if (out_limit_reached) *out_limit_reached = true;
                s_alarms[i].snooze_until = 0;
                s_alarms[i].snooze_count = 0;
                if (s_alarms[i].rep_mode == ALARM_REP_ONCE) {
                    s_alarms[i].enabled = false;
                }
            } else {
                s_alarms[i].snooze_count++;
                s_alarms[i].snooze_until = (int64_t)time(NULL) + s_snooze_duration_sec;
                if (s_alarms[i].snooze_count >= MAX_SNOOZE_COUNT && out_limit_reached) {
                    *out_limit_reached = true;
                }
            }
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (hit) schedule_save();
    return hit;
}

bool alarms_set_enabled(uint32_t id, bool enabled)
{
    if (!s_lock) return false;
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            s_alarms[i].enabled = enabled;
            s_alarms[i].snooze_count = 0;
            s_alarms[i].snooze_until = 0;
            found = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (found) schedule_save();
    return found;
}

bool alarms_toggle_enabled(uint32_t id)
{
    if (!s_lock) return false;
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            s_alarms[i].enabled = !s_alarms[i].enabled;
            s_alarms[i].snooze_count = 0;
            s_alarms[i].snooze_until = 0;
            found = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (found) schedule_save();
    return found;
}

// ---------- UI v2 (faixa: pagina Alarmes) ----------

typedef enum { A_LIST = 0, A_DETAIL, A_CONFIRM, A_CREATE_EDIT } view_t;

static view_t s_view = A_LIST;
static uint32_t s_detail_id = 0;
static bool s_back_pushed = false;
static bool s_blocked = false;

// Estado da criação/edição
static int s_edit_hour = 7;
static int s_edit_min = 0;
static alarm_repeat_mode_t s_edit_mode = ALARM_REP_ONCE;
static uint8_t s_edit_days_mask = 0x7F;
static uint8_t s_edit_month_day = 1;
static int8_t s_edit_pos_week = 1;
static uint8_t s_edit_pos_wday = 1;
static char s_edit_label[64] = "Alarme";

static lv_obj_t *s_hour_lbl = NULL;
static lv_obj_t *s_min_lbl = NULL;

static void render(void);
static void detail_back(void);

static bool copy_alarm(uint32_t id, alarm_item_t *out)
{
    bool hit = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            *out = s_alarms[i];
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
    s_view = A_LIST;
    s_detail_id = 0;
}

static void detail_back(void)
{
    s_back_pushed = false;
    set_blocked(false);
    s_view = A_LIST;
    s_detail_id = 0;
    if (s_panel) render();
}

// Na lista, o interruptor liga ou desliga o alarme sem abrir detalhes
static void on_toggle_switch(lv_event_t *e)
{
    uint32_t id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    alarms_toggle_enabled(id);
    render();
}

// Tocar no cartão abre detalhes para editar nome, horário e repetição
static void on_open_detail(lv_event_t *e)
{
    s_detail_id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_view = A_DETAIL;
    push_detail_back();
    render();
}

static void on_detail_delete(lv_event_t *e)
{
    (void)e;
    s_view = A_CONFIRM;
    set_blocked(true);
    render();
}

static void on_confirm_cancel(lv_event_t *e)
{
    (void)e;
    set_blocked(false);
    s_view = A_DETAIL;
    render();
}

static void on_confirm_delete(lv_event_t *e)
{
    (void)e;
    bool removed = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == s_detail_id) {
            if (i < s_count - 1) {
                memmove(&s_alarms[i], &s_alarms[i + 1],
                        (size_t)(s_count - 1 - i) * sizeof(alarm_item_t));
            }
            s_count--;
            removed = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (removed) schedule_save();
    leave_detail();
    render();
}

static void on_new_btn(lv_event_t *e)
{
    (void)e;
    s_detail_id = 0;
    s_edit_hour = 7;
    s_edit_min = 0;
    s_edit_mode = ALARM_REP_DAILY;
    s_edit_days_mask = 0x7F;
    s_edit_month_day = 1;
    s_edit_pos_week = 1;
    s_edit_pos_wday = 1;
    strlcpy(s_edit_label, "Alarme", sizeof(s_edit_label));
    s_view = A_CREATE_EDIT;
    push_detail_back();
    render();
}

static void on_edit_btn(lv_event_t *e)
{
    (void)e;
    alarm_item_t a;
    if (copy_alarm(s_detail_id, &a)) {
        s_edit_hour = a.hour;
        s_edit_min = a.min;
        s_edit_mode = a.rep_mode;
        s_edit_days_mask = a.days_mask;
        s_edit_month_day = a.month_day;
        s_edit_pos_week = a.pos_week;
        s_edit_pos_wday = a.pos_wday;
        strlcpy(s_edit_label, a.label, sizeof(s_edit_label));
        s_view = A_CREATE_EDIT;
        render();
    }
}

static void refresh_create_ui(void)
{
    char buf[4];
    if (s_hour_lbl) {
        snprintf(buf, sizeof(buf), "%02d", s_edit_hour);
        lv_label_set_text(s_hour_lbl, buf);
    }
    if (s_min_lbl) {
        snprintf(buf, sizeof(buf), "%02d", s_edit_min);
        lv_label_set_text(s_min_lbl, buf);
    }
}

static void on_hour_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    s_edit_hour = (s_edit_hour + delta + 24) % 24;
    refresh_create_ui();
}

static void on_min_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    s_edit_min = (s_edit_min + delta + 60) % 60;
    refresh_create_ui();
}

static void on_cycle_mode(lv_event_t *e)
{
    (void)e;
    s_edit_mode = (alarm_repeat_mode_t)((s_edit_mode + 1) % 8);
    render();
}

static void on_create_cancel(lv_event_t *e)
{
    (void)e;
    if (s_detail_id != 0) {
        s_view = A_DETAIL;
        render();
    } else {
        leave_detail();
        render();
    }
}

static void on_create_save(lv_event_t *e)
{
    (void)e;
    if (s_detail_id == 0) {
        alarms_add_full(s_edit_hour, s_edit_min, s_edit_mode, s_edit_days_mask,
                        s_edit_month_day, s_edit_pos_week, s_edit_pos_wday, s_edit_label);
        leave_detail();
    } else {
        alarms_update(s_detail_id, s_edit_hour, s_edit_min, s_edit_mode, s_edit_days_mask,
                      s_edit_month_day, s_edit_pos_week, s_edit_pos_wday, s_edit_label);
        s_view = A_DETAIL;
    }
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

static void make_btn(int x, int y, int w, const char *text, uint32_t col, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = ui_button(s_panel, w, 80, 15, COL_SURFACE, COL_DIVIDER, 1, &font_inter_24, col, text, cb, ud);
    lv_obj_set_pos(b, x, y);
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

static void build_row(lv_obj_t *list, const alarm_item_t *a)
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
    lv_obj_set_style_border_color(card, lv_color_hex(COL_DIVIDER), 0);
    lv_obj_set_style_border_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_clickable(card, false);
    lv_obj_set_scrollable(card, false);

    // Interruptor na lista: liga ou desliga o alarme sem abrir detalhes
    lv_obj_t *sw = lv_obj_create(row);
    lv_obj_remove_style_all(sw);
    lv_obj_set_size(sw, 44, 26);
    lv_obj_set_pos(sw, 18, 27);
    lv_obj_set_style_radius(sw, 13, 0);
    lv_obj_set_style_bg_color(sw, lv_color_hex(a->enabled ? COL_AMBER : COL_DIVIDER), 0);
    lv_obj_set_style_bg_opa(sw, LV_OPA_COVER, 0);
    lv_obj_set_clickable(sw, false);
    lv_obj_set_scrollable(sw, false);

    lv_obj_t *knob = lv_obj_create(sw);
    lv_obj_remove_style_all(knob);
    lv_obj_set_size(knob, 20, 20);
    lv_obj_set_pos(knob, a->enabled ? 21 : 3, 3);
    lv_obj_set_style_radius(knob, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(knob, lv_color_hex(COL_IVORY), 0);
    lv_obj_set_style_bg_opa(knob, LV_OPA_COVER, 0);
    lv_obj_set_clickable(knob, false);
    lv_obj_set_scrollable(knob, false);

    ui_divider(row, 80, 20, 1);

    char ti[96];
    snprintf(ti, sizeof(ti), "%02d:%02d · %s", a->hour, a->min, a->label);
    lv_obj_t *tl = ui_label(row, &font_inter_24, a->enabled ? COL_IVORY : COL_MUTED, ti);
    lv_obj_set_width(tl, 290);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(tl, lv_font_get_line_height(lv_obj_get_style_text_font(tl, LV_PART_MAIN)));
    lv_obj_set_pos(tl, 97, 14);

    char rep[48];
    format_repeat(a, rep, sizeof(rep));
    char st[80];
    snprintf(st, sizeof(st), "%s · %s", a->enabled ? "Ligado" : "Desligado", rep);
    lv_obj_t *sl = ui_label(row, &font_inter_20, COL_MUTED, st);
    lv_obj_set_width(sl, 290);
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(sl, lv_font_get_line_height(lv_obj_get_style_text_font(sl, LV_PART_MAIN)));
    lv_obj_set_pos(sl, 97, 45);

    lv_obj_t *chev = ui_label(row, &font_inter_20, COL_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_set_pos(chev, 432 - 36, 28);

    // O interruptor (esquerda) liga/desliga; o cartão (direita) abre detalhes
    make_hit(row, 0, 80, on_toggle_switch, a->id);
    make_hit(row, 80, 352, on_open_detail, a->id);
}

static void render_list(void)
{
    const char *sub = "Alarmes e lembretes";
    make_header("Alarmes", sub);

    uint32_t ids[MAX_ALARMS];
    int cnt = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) ids[cnt++] = s_alarms[i].id;
    xSemaphoreGive(s_lock);

    if (cnt == 0) {
        lv_obj_t *e1 = ui_label(s_panel, &font_inter_24, COL_IVORY, "Nenhum alarme");
        lv_obj_set_width(e1, 432);
        lv_obj_set_style_text_align(e1, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(e1, 24, 170);
        lv_obj_t *e2 = ui_label(s_panel, &font_inter_20, COL_MUTED, "Toque em Novo alarme");
        lv_obj_set_width(e2, 432);
        lv_obj_set_style_text_align(e2, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(e2, 24, 208);
    } else {
        lv_obj_t *list = lv_obj_create(s_panel);
        lv_obj_remove_style_all(list);
        lv_obj_set_size(list, 432, 230);
        lv_obj_set_pos(list, 24, 116);
        lv_obj_set_scroll_dir(list, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_row(list, 0, 0);
        for (int i = 0; i < cnt; i++) {
            alarm_item_t a;
            if (copy_alarm(ids[i], &a)) build_row(list, &a);
        }
    }

    make_btn(128, 354, 224, "Novo alarme", COL_IVORY, on_new_btn, NULL);
#ifndef CONFIG_APP_PROGRAMACAO
    nav_dots_create(s_panel, NAV_ALARMES, false);
#endif
}

static void render_detail(const alarm_item_t *a, bool confirm)
{
    char hhmm[8];
    snprintf(hhmm, sizeof(hhmm), "%02d:%02d", a->hour, a->min);
    char sub[96];

    if (confirm) {
        snprintf(sub, sizeof(sub), "%s · %s", hhmm, a->label);
        make_header("Apagar alarme?", sub);
        ui_divider(s_panel, 24, 114, 432);
        lv_obj_t *body = ui_label(s_panel, &font_inter_24, COL_IVORY, "Este alarme será removido da placa.");
        lv_obj_set_width(body, 432);
        lv_label_set_long_mode(body, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_pos(body, 24, 142);
        make_btn(24, 376, 208, "Cancelar", COL_IVORY, on_confirm_cancel, NULL);
        make_btn(248, 376, 208, "Apagar", COL_RED, on_confirm_delete, NULL);
        return;
    }

    snprintf(sub, sizeof(sub), "%s · %s", a->enabled ? "Ligado" : "Desligado", a->label);
    make_header("Alarme", sub);

    lv_obj_t *big = ui_label(s_panel, &font_inter_80, a->enabled ? COL_IVORY : COL_MUTED, hhmm);
    lv_obj_set_pos(big, 24, 130);

    char rep[48];
    format_repeat(a, rep, sizeof(rep));
    lv_obj_t *rl = ui_label(s_panel, &font_inter_24, COL_MUTED, rep);
    lv_obj_set_pos(rl, 24, 240);

    char snz_info[64];
    snprintf(snz_info, sizeof(snz_info), "Adiar: %d min · Máx 5x", s_snooze_duration_sec / 60);
    lv_obj_t *si = ui_label(s_panel, &font_inter_20, COL_MUTED, snz_info);
    lv_obj_set_pos(si, 24, 280);

    make_btn(24, 376, 208, LV_SYMBOL_EDIT " Editar", COL_AMBER, on_edit_btn, NULL);
    make_btn(248, 376, 208, "Apagar", COL_RED, on_detail_delete, NULL);
}

static void render_create_edit(void)
{
    make_header(s_detail_id == 0 ? "Novo alarme" : "Editar alarme", "Horário e repetição");
    ui_divider(s_panel, 24, 114, 432);

    make_btn(24, 126, 208, LV_SYMBOL_PLUS " Hora", COL_IVORY, on_hour_delta, (void *)(intptr_t)1);
    make_btn(24, 260, 208, LV_SYMBOL_MINUS " Hora", COL_IVORY, on_hour_delta, (void *)(intptr_t)-1);
    make_btn(248, 126, 208, LV_SYMBOL_PLUS " Minuto", COL_IVORY, on_min_delta, (void *)(intptr_t)5);
    make_btn(248, 260, 208, LV_SYMBOL_MINUS " Minuto", COL_IVORY, on_min_delta, (void *)(intptr_t)-5);

    s_hour_lbl = ui_label(s_panel, &font_inter_36, COL_IVORY, "00");
    lv_obj_set_width(s_hour_lbl, 208);
    lv_obj_set_style_text_align(s_hour_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_hour_lbl, 24, 214);

    s_min_lbl = ui_label(s_panel, &font_inter_36, COL_IVORY, "00");
    lv_obj_set_width(s_min_lbl, 208);
    lv_obj_set_style_text_align(s_min_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_min_lbl, 248, 214);

    // Botão de ciclo de repetição
    alarm_item_t tmp = { .rep_mode = s_edit_mode, .days_mask = s_edit_days_mask,
                         .month_day = s_edit_month_day, .pos_week = s_edit_pos_week,
                         .pos_wday = s_edit_pos_wday };
    char rstr[64];
    format_repeat(&tmp, rstr, sizeof(rstr));
    char btn_rep[80];
    snprintf(btn_rep, sizeof(btn_rep), "Repetir: %s", rstr);
    ui_button(s_panel, 432, 44, 12, COL_SURFACE, COL_DIVIDER, 1, &font_inter_20, COL_IVORY,
              btn_rep, on_cycle_mode, NULL);

    make_btn(24, 376, 208, "Cancelar", COL_IVORY, on_create_cancel, NULL);
    make_btn(248, 376, 208, "Salvar", COL_AMBER, on_create_save, NULL);
    refresh_create_ui();
}

static void render(void)
{
    if (!s_panel) return;
    lv_obj_clean(s_panel);
    s_hour_lbl = s_min_lbl = NULL;

    alarm_item_t a = {0};
    if ((s_view == A_DETAIL || s_view == A_CONFIRM) && !copy_alarm(s_detail_id, &a)) {
        leave_detail();
    }
    switch (s_view) {
    case A_DETAIL: render_detail(&a, false); break;
    case A_CONFIRM: render_detail(&a, true); break;
    case A_CREATE_EDIT: render_create_edit(); break;
    default: render_list(); break;
    }
}

void alarms_ui_open(void)
{
    if (s_panel) return;

    s_panel = ui_panel_fullscreen(lv_layer_top());
    lv_obj_set_clickable(s_panel, true);
    lv_obj_set_scrollable(s_panel, false);
    s_view = A_LIST;
    s_detail_id = 0;
    render();
}

void alarms_ui_close(void)
{
    leave_detail();
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_hour_lbl = s_min_lbl = NULL;
}

bool alarms_ui_is_open(void)
{
    return s_panel != NULL;
}

bool alarms_pronto(void)
{
    return s_lock != NULL;
}

bool alarms_tem_em_breve(time_t now, int margem_seg)
{
    if (!s_lock || now <= 1700000000 || margem_seg <= 0) return false;
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    int64_t cur_key = occurrence_key(&tm_now);
    bool breve = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        const alarm_item_t *a = &s_alarms[i];
        if (!a->enabled) continue;
        if (a->snooze_until > 0) {
            if (a->snooze_until <= (int64_t)now + margem_seg) {
                breve = true;
                break;
            }
            continue;
        }
        if (a->hour == tm_now.tm_hour && a->min == tm_now.tm_min &&
            check_repeat_match(a, &tm_now) && a->last_key != cur_key) {
            breve = true;
            break;
        }
        time_t prox = proxima_ocorrencia(a, now);
        if (prox > 0 && prox <= now + margem_seg) {
            breve = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    return breve;
}

void alarms_preparar_reinicio(void)
{
    persist_debounce_cancelar(&s_save_db);
    if (!s_lock || s_formato_novo) return;
    on_save_timer();
}

uint32_t alarms_versao(void)
{
    if (!s_lock) return s_versao;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint32_t v = s_versao;
    xSemaphoreGive(s_lock);
    return v;
}

void alarms_sync_orbit(const alarm_orbit_entry_t *entries, int count, time_t now)
{
    if (!s_lock || now <= 1700000000) return;
    if (count < 0) count = 0;
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    int now_min = tm_now.tm_hour * 60 + tm_now.tm_min;
    int64_t cur_key = occurrence_key(&tm_now);
    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; ) {
        if (s_alarms[i].orbit_id == 0) { i++; continue; }
        bool keep = false;
        for (int j = 0; j < count; j++) {
            if (entries && entries[j].orbit_id == s_alarms[i].orbit_id) { keep = true; break; }
        }
        if (!keep) {
            if (i < s_count - 1) {
                memmove(&s_alarms[i], &s_alarms[i + 1], (size_t)(s_count - 1 - i) * sizeof(alarm_item_t));
            }
            s_count--;
            changed = true;
            continue;
        }
        i++;
    }

    for (int j = 0; entries && j < count; j++) {
        const alarm_orbit_entry_t *e = &entries[j];
        if (e->orbit_id == 0 || e->hour < 0 || e->hour > 23 || e->min < 0 || e->min > 59) continue;
        const char *lbl = e->label[0] ? e->label : "Alarme Orbit";
        int idx = -1;
        for (int i = 0; i < s_count; i++) {
            if (s_alarms[i].orbit_id == e->orbit_id) { idx = i; break; }
        }
        bool future = (e->hour * 60 + e->min) > now_min;
        if (idx >= 0) {
            alarm_item_t *a = &s_alarms[idx];
            if (strcmp(a->label, lbl) != 0) {
                strlcpy(a->label, lbl, sizeof a->label);
                changed = true;
            }
            if (a->hour != e->hour || a->min != e->min) {
                a->hour = e->hour;
                a->min = e->min;
                a->snooze_count = 0;
                a->snooze_until = 0;
                a->enabled = future;
                a->last_key = future ? -1 : cur_key;
                changed = true;
            }
        } else {
            bool dup_local = false;
            for (int i = 0; i < s_count; i++) {
                if (s_alarms[i].orbit_id == 0 && s_alarms[i].hour == e->hour &&
                    s_alarms[i].min == e->min && strcmp(s_alarms[i].label, lbl) == 0) {
                    dup_local = true;
                    break;
                }
            }
            if (!dup_local && s_count < MAX_ALARMS) {
                alarm_item_t *a = &s_alarms[s_count++];
                memset(a, 0, sizeof *a);
                a->id = s_next_id++;
                a->orbit_id = e->orbit_id;
                a->hour = e->hour;
                a->min = e->min;
                a->rep_mode = ALARM_REP_ONCE;
                a->month_day = 1;
                a->pos_week = 1;
                a->pos_wday = 1;
                a->enabled = future;
                a->last_key = future ? -1 : cur_key;
                strlcpy(a->label, lbl, sizeof a->label);
                changed = true;
            }
        }
    }
    xSemaphoreGive(s_lock);
    if (changed) schedule_save();
}
