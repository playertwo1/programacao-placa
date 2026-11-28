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

#define MAX_ALARMS 12
#define JSON_MAX   8192

typedef struct {
    uint32_t id;
    int hour;
    int min;
    uint8_t days_mask;
    bool enabled;
    int64_t last_key;
    char label[64];
} alarm_item_t;

static const char *TAG = "alarms";

static EXT_RAM_BSS_ATTR alarm_item_t s_alarms[MAX_ALARMS];
static int s_count = 0;
static uint32_t s_next_id = 1;
static SemaphoreHandle_t s_lock;
static persist_debounce_t s_save_db;
static const persist_legacy_t k_legacy = { .ns = "alarms", .key = "list", .is_blob = false };

static lv_obj_t *s_panel = NULL;

static int s_new_hour = 7;
static int s_new_min = 0;
static lv_obj_t *s_hour_lbl = NULL;
static lv_obj_t *s_min_lbl = NULL;

static void format_repeat(uint8_t days_mask, char *out, size_t len)
{
    if (!out || len == 0) return;
    uint8_t m = days_mask & 0x7F;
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

    static const char *const k_days[7] = {"Dom", "Seg", "Ter", "Qua", "Qui", "Sex", "Sab"};
    size_t pos = 0;
    out[0] = '\0';
    for (int d = 0; d < 7; d++) {
        if (!(m & (1u << d))) continue;
        int n = snprintf(out + pos, len - pos, "%s%s", pos ? " " : "", k_days[d]);
        if (n <= 0 || (size_t)n >= len - pos) break;
        pos += (size_t)n;
    }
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
        cJSON_AddNumberToObject(it, "i", (double)s_alarms[i].id);
        cJSON_AddNumberToObject(it, "h", s_alarms[i].hour);
        cJSON_AddNumberToObject(it, "m", s_alarms[i].min);
        cJSON_AddNumberToObject(it, "d", s_alarms[i].days_mask);
        cJSON_AddNumberToObject(it, "e", s_alarms[i].enabled ? 1 : 0);
        cJSON_AddNumberToObject(it, "k", (double)s_alarms[i].last_key);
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
    persist_debounce_kick(&s_save_db);
}

void alarms_init(void)
{
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    persist_debounce_init(&s_save_db, "alarms_save", on_save_timer);

    s_count = 0;
    s_next_id = 1;

    char *json = persist_load("alarms", JSON_MAX, &k_legacy);
    if (json) {
        cJSON *root = cJSON_Parse(json);
        if (root) {
            cJSON *nxt = cJSON_GetObjectItem(root, "next");
            if (cJSON_IsNumber(nxt) && nxt->valuedouble >= 1) {
                s_next_id = (uint32_t)nxt->valuedouble;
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
                    cJSON *dm = cJSON_GetObjectItem(it, "d");
                    cJSON *en = cJSON_GetObjectItem(it, "e");
                    cJSON *lk = cJSON_GetObjectItem(it, "k");
                    const char *lbl = cJSON_GetStringValue(cJSON_GetObjectItem(it, "l"));

                    uint32_t aid = (cJSON_IsNumber(id) && id->valuedouble >= 1)
                                       ? (uint32_t)id->valuedouble
                                       : s_next_id++;
                    if (aid >= s_next_id) s_next_id = aid + 1;

                    s_alarms[s_count].id = aid;
                    s_alarms[s_count].hour = hour;
                    s_alarms[s_count].min = min;
                    s_alarms[s_count].days_mask = cJSON_IsNumber(dm) ? (uint8_t)(dm->valueint & 0x7F) : 0;
                    s_alarms[s_count].enabled = !cJSON_IsNumber(en) || en->valueint != 0;
                    s_alarms[s_count].last_key = cJSON_IsNumber(lk) ? (int64_t)lk->valuedouble : -1;
                    strlcpy(s_alarms[s_count].label, (lbl && lbl[0]) ? lbl : "Alarme",
                            sizeof(s_alarms[s_count].label));
                    s_count++;
                }
            }
            cJSON_Delete(root);
        }
        free(json);
    }
    ESP_LOGI(TAG, "alarmes carregados: %d", s_count);
}

bool alarms_add(int hour, int min, uint8_t days_mask, const char *label)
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
    s_alarms[s_count].id = s_next_id++;
    s_alarms[s_count].hour = hour;
    s_alarms[s_count].min = min;
    s_alarms[s_count].days_mask = days_mask & 0x7F;
    s_alarms[s_count].enabled = true;
    s_alarms[s_count].last_key = -1;
    strlcpy(s_alarms[s_count].label, clean, sizeof(s_alarms[s_count].label));
    s_count++;
    xSemaphoreGive(s_lock);

    schedule_save();
    return true;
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
        format_repeat(s_alarms[i].days_mask, rep, sizeof(rep));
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
        int n = snprintf(buf + pos, len - pos, "!ALARM %lu %02d:%02d mask=0x%02x en=%d %s\n",
                         (unsigned long)s_alarms[i].id,
                         s_alarms[i].hour,
                         s_alarms[i].min,
                         (unsigned)s_alarms[i].days_mask,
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

bool alarms_poll_due(time_t now, uint32_t *out_id, char *out_label, size_t len,
                     char *out_repeat, size_t rep_len)
{
    if (out_id) *out_id = 0;
    if (out_label && len > 0) out_label[0] = '\0';
    if (out_repeat && rep_len > 0) out_repeat[0] = '\0';
    if (now <= 1700000000 || !s_lock) return false;

    /* janela de recuperacao: minutos em (ultima varredura, agora], max 10 min */
    static time_t s_last_poll;
    int span = 0;
    if (s_last_poll > 0 && now > s_last_poll) {
        span = (int)((now / 60) - (s_last_poll / 60));
        if (span > 10) span = 10;
    }

    bool fired = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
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
            if (a->hour != tm.tm_hour || a->min != tm.tm_min) continue;
            if (a->days_mask != 0 && !(a->days_mask & (1u << tm.tm_wday))) continue;
            if (a->last_key == cur_key) continue;

            a->last_key = cur_key;
            if (out_id) *out_id = a->id;
            if (out_label && len > 0) strlcpy(out_label, a->label, len);
            if (out_repeat && rep_len > 0) format_repeat(a->days_mask, out_repeat, rep_len);
            fired = true;
            break;
        }
    }
    /* so avanca quando nada disparou: outros alarmes da janela ainda sao varridos */
    if (!fired) s_last_poll = now;
    xSemaphoreGive(s_lock);

    if (fired) schedule_save();
    return fired;
}

bool alarms_complete_id(uint32_t id)
{
    if (!s_lock) return false;
    bool found = false;
    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            found = true;
            if (s_alarms[i].days_mask == 0 && s_alarms[i].enabled) {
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

// ---------- UI v2 (faixa: pagina Alarmes; detalhe, confirmacao e criacao fora da faixa) ----------

typedef enum { A_LIST = 0, A_DETAIL, A_CONFIRM, A_CREATE } view_t;

static view_t s_view = A_LIST;
static uint32_t s_detail_id = 0;
static bool s_back_pushed = false;
static bool s_blocked = false;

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

// Sai do detalhe/criacao por botao proprio: solta o bloqueio e a entrada do "voltar".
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

// Chamado por nav.c ao arrastar para a direita (a entrada ja saiu da pilha).
static void detail_back(void)
{
    s_back_pushed = false;
    set_blocked(false);
    s_view = A_LIST;
    s_detail_id = 0;
    if (s_panel) render();
}

static void toggle_enabled(uint32_t id)
{
    bool found = false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < s_count; i++) {
        if (s_alarms[i].id == id) {
            s_alarms[i].enabled = !s_alarms[i].enabled;
            found = true;
            break;
        }
    }
    xSemaphoreGive(s_lock);
    if (found) schedule_save();
}

static void on_toggle_circle(lv_event_t *e)
{
    toggle_enabled((uint32_t)(uintptr_t)lv_event_get_user_data(e));
    render();
}

static void on_open_detail(lv_event_t *e)
{
    s_detail_id = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
    s_view = A_DETAIL;
    push_detail_back();
    render();
}

static void on_detail_toggle(lv_event_t *e)
{
    (void)e;
    toggle_enabled(s_detail_id);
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
    s_new_hour = 7;
    s_new_min = 0;
    s_view = A_CREATE;
    push_detail_back();
    render();
}

static void refresh_create_ui(void)
{
    char buf[4];
    if (s_hour_lbl) {
        snprintf(buf, sizeof(buf), "%02d", s_new_hour);
        lv_label_set_text(s_hour_lbl, buf);
    }
    if (s_min_lbl) {
        snprintf(buf, sizeof(buf), "%02d", s_new_min);
        lv_label_set_text(s_min_lbl, buf);
    }
}

static void on_hour_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    s_new_hour = (s_new_hour + delta + 24) % 24;
    refresh_create_ui();
}

static void on_min_delta(lv_event_t *e)
{
    int delta = (int)(intptr_t)lv_event_get_user_data(e);
    s_new_min = (s_new_min + delta + 60) % 60;
    refresh_create_ui();
}

static void on_create_cancel(lv_event_t *e)
{
    (void)e;
    leave_detail();
    render();
}

static void on_create_save(lv_event_t *e)
{
    (void)e;
    alarms_add(s_new_hour, s_new_min, 0, "Alarme");
    leave_detail();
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

    lv_obj_t *ring = lv_obj_create(row);
    lv_obj_remove_style_all(ring);
    lv_obj_set_size(ring, 30, 30);
    lv_obj_set_pos(ring, 25, 25);
    lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(ring, 2, 0);
    lv_obj_set_style_border_opa(ring, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(ring, lv_color_hex(a->enabled ? COL_AMBER : COL_MUTED), 0);
    lv_obj_set_clickable(ring, false);
    lv_obj_set_scrollable(ring, false);
    if (a->enabled) {
        lv_obj_t *dot = lv_obj_create(ring);
        lv_obj_remove_style_all(dot);
        lv_obj_set_size(dot, 14, 14);
        lv_obj_center(dot);
        lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(dot, lv_color_hex(COL_AMBER), 0);
        lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
        lv_obj_set_clickable(dot, false);
    lv_obj_set_scrollable(dot, false);
    }

    ui_divider(row, 80, 20, 1);

    char ti[96];
    snprintf(ti, sizeof(ti), "%02d:%02d · %s", a->hour, a->min, a->label);
    lv_obj_t *tl = ui_label(row, &font_inter_24, a->enabled ? COL_IVORY : COL_MUTED, ti);
    lv_obj_set_width(tl, 290);
    lv_label_set_long_mode(tl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(tl, lv_font_get_line_height(lv_obj_get_style_text_font(tl, LV_PART_MAIN)));
    lv_obj_set_pos(tl, 97, 14);

    char rep[40];
    format_repeat(a->days_mask, rep, sizeof(rep));
    char st[64];
    snprintf(st, sizeof(st), "%s · %s", a->enabled ? "Ligado" : "Desligado", rep);
    lv_obj_t *sl = ui_label(row, &font_inter_20, COL_MUTED, st);
    lv_obj_set_width(sl, 290);
    lv_label_set_long_mode(sl, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(sl, lv_font_get_line_height(lv_obj_get_style_text_font(sl, LV_PART_MAIN)));
    lv_obj_set_pos(sl, 97, 45);

    lv_obj_t *chev = ui_label(row, &font_inter_20, COL_MUTED, LV_SYMBOL_RIGHT);
    lv_obj_set_pos(chev, 432 - 36, 28);

    make_hit(row, 0, 80, on_toggle_circle, a->id);
    make_hit(row, 80, 352, on_open_detail, a->id);
}

static void render_list(void)
{
    make_header("Alarmes", "Alarmes e lembretes");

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
    nav_dots_create(s_panel, NAV_ALARMES, false);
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

    char rep[40];
    format_repeat(a->days_mask, rep, sizeof(rep));
    lv_obj_t *rl = ui_label(s_panel, &font_inter_24, COL_MUTED, rep);
    lv_obj_set_pos(rl, 24, 249);

    make_btn(24, 376, 208, a->enabled ? "Desligar" : "Ligar", COL_AMBER, on_detail_toggle, NULL);
    make_btn(248, 376, 208, "Apagar", COL_IVORY, on_detail_delete, NULL);
}

static void render_create(void)
{
    make_header("Novo alarme", "Ajuste a hora e os minutos");
    ui_divider(s_panel, 24, 114, 432);

    make_btn(24, 126, 208, LV_SYMBOL_PLUS " Hora", COL_IVORY, on_hour_delta, (void *)(intptr_t)1);
    make_btn(24, 284, 208, LV_SYMBOL_MINUS " Hora", COL_IVORY, on_hour_delta, (void *)(intptr_t)-1);
    make_btn(248, 126, 208, LV_SYMBOL_PLUS " Minuto", COL_IVORY, on_min_delta, (void *)(intptr_t)5);
    make_btn(248, 284, 208, LV_SYMBOL_MINUS " Minuto", COL_IVORY, on_min_delta, (void *)(intptr_t)-5);

    s_hour_lbl = ui_label(s_panel, &font_inter_36, COL_IVORY, "00");
    lv_obj_set_width(s_hour_lbl, 208);
    lv_obj_set_style_text_align(s_hour_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_hour_lbl, 24, 226);

    s_min_lbl = ui_label(s_panel, &font_inter_36, COL_IVORY, "00");
    lv_obj_set_width(s_min_lbl, 208);
    lv_obj_set_style_text_align(s_min_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_pos(s_min_lbl, 248, 226);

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
        leave_detail();  // o alarme sumiu: volta para a lista
    }
    switch (s_view) {
    case A_DETAIL: render_detail(&a, false); break;
    case A_CONFIRM: render_detail(&a, true); break;
    case A_CREATE: render_create(); break;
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
    // Se fechou com detalhe/criacao abertos, solta o bloqueio e a entrada do "voltar".
    leave_detail();
    if (s_panel) lv_obj_delete(s_panel);
    s_panel = NULL;
    s_hour_lbl = s_min_lbl = NULL;
}

bool alarms_ui_is_open(void)
{
    return s_panel != NULL;
}
